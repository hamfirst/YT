
module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:TransferManagerImpl;

import std;
import vulkan;

import :RenderTypes;
import :OpaqueBuffer;
import :ImageBuffer;
import :TransferManager;
import :Coroutine;

namespace YT
{
    static constexpr bool EnablePreallocatedTransferBuffers = true;
    static constexpr double TransferQueueBandwidth = 4.0 * 1024 * 1024 * 1024;
    static constexpr std::uint64_t GraphicsQueueMaxBytesPerFrame = 4 * 1024 * 1024;

    TransferManager::TransferManager(vk::Device device, vk::Queue graphics_queue, vk::Queue transfer_queue, vma::Allocator allocator)
        : m_Device(device)
        , m_GraphicsQueue(graphics_queue)
        , m_TransferQueue(transfer_queue)
        , m_Allocator(allocator)
        , m_GraphicsStagingBufferPool(device, allocator, EnablePreallocatedTransferBuffers)
        , m_GraphicsCommandBufferRing(device, GGraphicsQueueIndex)
        , m_TransferStagingBufferPool(device, allocator, false)
        , m_TransferCommandBufferRing(device, GTransferQueueIndex)
        , m_TransferLimiter(TransferQueueBandwidth)
    {
        if (graphics_queue == transfer_queue)
        {
            m_TransferManagerMode = TransferManagerMode::GraphicsQueueOnly;
        }
        else if (GGraphicsQueueIndex == GTransferQueueIndex)
        {
            m_TransferManagerMode = TransferManagerMode::SingleQueueFamily;
        }
        else
        {
            m_TransferManagerMode = TransferManagerMode::MultithreadedTransfer;
        }

        vk::SemaphoreTypeCreateInfo semaphore_type_create_info;
        semaphore_type_create_info.setSemaphoreType(vk::SemaphoreType::eTimeline);

        vk::SemaphoreCreateInfo semaphore_create_info;
        semaphore_create_info.pNext = &semaphore_type_create_info;

        m_TransferSemaphore = m_Device.createSemaphoreUnique(semaphore_create_info);

        if (m_TransferManagerMode != TransferManagerMode::GraphicsQueueOnly)
        {
            m_Handoff = MakeUnique<TransferHandoff>(m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer);
        }

        if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
        {
            Vector<InterruptThreadSemaphoreInfo> semaphore_infos;
            semaphore_infos.emplace_back(InterruptThreadSemaphoreInfo{
                .m_Semaphore = m_TransferSemaphore.get(),
                .m_WakeSignal = &m_TransferWakeSignal,
                .m_WakeInterval = std::chrono::milliseconds(20),
                .m_StartState = false
            });
            m_InterruptThread = MakeUnique<InterruptThread>(m_Device, std::move(semaphore_infos));

            m_WorkerThread = std::thread(&TransferManager::TransferThreadMain, this);
        }
    }

    TransferManager::~TransferManager() noexcept
    {
        if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
        {
            m_TransferWakeSignal.Shutdown();
            m_WorkerThread.join();
        }

        m_InterruptThread.reset();
    }

    TransferManagerResult TransferManager::RecordTransferWorkForGraphicsQueue(
            vk::Semaphore graphics_semaphore,
            std::uint64_t pending_graphics_timeline_value,
            std::uint64_t completed_graphics_timeline_value) noexcept
    {
        m_LastGraphicsTimelineValue.store(completed_graphics_timeline_value);

        m_GraphicsStagingBufferPool.Trim(completed_graphics_timeline_value);

        m_GraphicsTransferBytesThisFrame = 0;

        TransferWork transfer_work;
        ProcessGraphicsLane(transfer_work);

        if (m_TransferManagerMode == TransferManagerMode::GraphicsQueueOnly)
        {
            m_LastTransferTimelineValue.store(completed_graphics_timeline_value, std::memory_order_relaxed);
            m_TransferStagingBufferPool.Trim(completed_graphics_timeline_value);
            ProcessTransferLane(transfer_work);
        }
        else if (m_TransferManagerMode == TransferManagerMode::SingleQueueFamily)
        {
            RunTransferQueueWork();
        }

        transfer_work.SetGuardCompletionValues(pending_graphics_timeline_value);
        transfer_work.ForEachUniqueTarget(
            [&](ImageTransferRequest & image_transfer_request)
            {
                transfer_work.AddPreTransferBarrier(
                    image_transfer_request.m_TargetImage->TransitionToLayout(ImageLayout::TransferDest));

                transfer_work.AddPostTransferBarrier(
                    image_transfer_request.m_TargetImage->TransitionToLayout(ImageLayout::ShaderRead));
            },
            [&](BufferTransferRequest &)
            {
                transfer_work.AddBufferMemoryBarrier();
            });

        if (transfer_work.IsEmpty())
        {
            return {};
        }

        std::uint64_t waited_semaphore_value = m_GraphicsCommandBufferRing.WaitForSemaphore(graphics_semaphore);
        if (waited_semaphore_value == std::numeric_limits<std::uint64_t>::max())
        {
            return {};
        }

        vk::CommandBuffer command_buffer = m_GraphicsCommandBufferRing.GetNextCommandBuffer(
            std::max(completed_graphics_timeline_value, waited_semaphore_value));

        if (command_buffer == nullptr)
        {
            return {};
        }

        if (!transfer_work.Record(command_buffer))
        {
            return {};
        }

        return TransferManagerResult
        {
            .m_CommandBuffer = command_buffer,
            .m_WaitSemaphore = transfer_work.GetTransferWaitValue() != 0 ? m_TransferSemaphore.get() : vk::Semaphore{},
            .m_WaitSemaphoreValue = transfer_work.GetTransferWaitValue()
        };
    }

    void TransferManager::NotifyGraphicsSubmitted(std::uint64_t submitted_graphics_timeline_value)
    {
        m_GraphicsCommandBufferRing.FinalizeSubmit(submitted_graphics_timeline_value);
        m_GraphicsStagingBufferPool.Retire(submitted_graphics_timeline_value);

        if (m_TransferManagerMode == TransferManagerMode::GraphicsQueueOnly)
        {
            m_TransferStagingBufferPool.Retire(submitted_graphics_timeline_value);
        }
    }

    bool TransferManager::RequestImmediateTransfer(ImageTransferRequest && request) noexcept
    {
        return PushUpload(GenericTransferRequest(std::forward<ImageTransferRequest>(request)),
            m_PendingImmediateUploads, nullptr, nullptr, m_GraphicsStagingBufferPool,m_LastGraphicsTimelineValue);
    }

    bool TransferManager::RequestImmediateTransfer(BufferTransferRequest &&request) noexcept
    {
        return PushUpload(GenericTransferRequest(std::forward<BufferTransferRequest>(request)),
            m_PendingImmediateUploads, nullptr, nullptr, m_GraphicsStagingBufferPool,m_LastGraphicsTimelineValue);
    }

    bool TransferManager::RequestAsyncTransfer(GPUQueueBlockGuard block_guard, ImageTransferRequest && request) noexcept
    {
        contract_assert(block_guard.IsValid() && block_guard.GetQueueType() == GPUQueueType::Graphics &&
            block_guard.MatchesRecord(request.m_TargetImage->GetUsageRecord()));
        if (!CopyMeritsAsync(request.m_SrcBuffer.GetDataSize()))
        {
            return PushUpload(GenericTransferRequest(std::forward<ImageTransferRequest>(request)),
                m_PendingImmediateUploads, &block_guard, nullptr, m_GraphicsStagingBufferPool,m_LastGraphicsTimelineValue);
        }

        return PushUpload(GenericTransferRequest(std::forward<ImageTransferRequest>(request)),
            m_PendingAsyncUploads, &block_guard, &m_TransferWakeSignal, m_TransferStagingBufferPool,m_LastTransferTimelineValue);
    }

    bool TransferManager::RequestAsyncTransfer(GPUQueueBlockGuard block_guard, BufferTransferRequest &&request) noexcept
    {
        contract_assert(block_guard.IsValid() && block_guard.GetQueueType() == GPUQueueType::Graphics &&
            block_guard.MatchesRecord(request.m_TargetBuffer->GetUsageRecord()));

        if (!CopyMeritsAsync(request.m_SrcBuffer.GetDataSize()))
        {
            return PushUpload(GenericTransferRequest(std::forward<BufferTransferRequest>(request)),
                m_PendingImmediateUploads, &block_guard, nullptr, m_GraphicsStagingBufferPool,m_LastGraphicsTimelineValue);
        }

        return PushUpload(GenericTransferRequest(std::forward<BufferTransferRequest>(request)),
            m_PendingAsyncUploads, &block_guard, &m_TransferWakeSignal, m_TransferStagingBufferPool, m_LastTransferTimelineValue);
    }

    std::uint64_t TransferManager::GetCompletedTransferSemaphoreValue() const noexcept
    {
        if (m_TransferManagerMode == TransferManagerMode::GraphicsQueueOnly)
        {
            return 0;
        }

        try
        {
            std::uint64_t current_transfer_semaphore_value = 0;
            vk::Result result = m_Device.getSemaphoreCounterValue(m_TransferSemaphore.get(), &current_transfer_semaphore_value);

            if (result != vk::Result::eSuccess)
            {
                return 0;
            }

            return current_transfer_semaphore_value;
        }
        catch (...)
        {
            FatalPrint("Failed to read semaphore value");
            return 0;
        }
    }

    void TransferManager::TransferThreadMain() noexcept
    {
        while (true)
        {
            m_TransferWakeSignal.WaitUnless([&]
            {
                return !m_PendingAsyncUploads.IsEmpty();
            });

            if (m_TransferWakeSignal.IsShutdown())
            {
                break;
            }

            RunTransferQueueWork();
        }
    }

    void TransferManager::ProcessGraphicsLane(TransferWork & transfer_work) noexcept
    {
        m_PendingImmediateUploads.WithLock([&]
        {
            transfer_work.AddUploads(m_PendingImmediateUploads.DrainLocked());
        });

        for (const UploadInfo & upload_info : transfer_work.GetUploads())
        {
            m_GraphicsTransferBytesThisFrame += upload_info.m_Allocation.GetSize();
        }

        if (!m_Handoff)
        {
            return;
        }

        std::uint64_t completed_transfer_semaphore_value = 0;
        vk::Result result = m_Device.getSemaphoreCounterValue(m_TransferSemaphore.get(), &completed_transfer_semaphore_value);
        if (result != vk::Result::eSuccess)
        {
            return;
        }

        m_Handoff->CompleteHandoffs(completed_transfer_semaphore_value, transfer_work);
    }

    void TransferManager::ProcessTransferLane(TransferWork & transfer_work) noexcept
    {
        Vector<UploadInfo> pending_uploads = m_PendingAsyncUploads.Drain();

        std::size_t queued_upload_index = 0;
        std::size_t pending_upload_index = 0;

        auto GetNextPendingUpload = [&]() -> OptionalPtr<UploadInfo>
        {
            if (queued_upload_index < m_QueuedTransferLaneUploads.size())
            {
                return &m_QueuedTransferLaneUploads[queued_upload_index++];
            }

            if (pending_upload_index < pending_uploads.size())
            {
                return &pending_uploads[pending_upload_index++];
            }

            return nullptr;
        };

        auto ReturnPendingUpload = [&]
        {
            if (pending_upload_index > 0)
            {
                pending_upload_index--;
            }
            else if (queued_upload_index > 0)
            {
                queued_upload_index--;
            }
        };

        if (m_TransferManagerMode == TransferManagerMode::GraphicsQueueOnly)
        {
            while (UploadInfo * upload_info = GetNextPendingUpload())
            {
                std::uint64_t upload_size = upload_info->m_Allocation.GetSize();

                if (m_GraphicsTransferBytesThisFrame != 0 &&
                    m_GraphicsTransferBytesThisFrame + upload_size > GraphicsQueueMaxBytesPerFrame)
                {
                    ReturnPendingUpload();
                    break;
                }

                transfer_work.AddUpload(std::move(*upload_info));
                m_GraphicsTransferBytesThisFrame += upload_size;
            }
        }
        else
        {
            bool has_backlog = !m_QueuedTransferLaneUploads.empty();

            m_TransferLimiter.Snapshot();
            if (!has_backlog)
            {
                m_TransferLimiter.ExpireCredits();
            }

            while (UploadInfo * upload_info = GetNextPendingUpload())
            {
                std::uint64_t upload_size = upload_info->m_Allocation.GetSize();

                if (!m_TransferLimiter.HasBandwidth(static_cast<double>(upload_size)))
                {
                    ReturnPendingUpload();
                    break;
                }

                transfer_work.AddUpload(std::move(*upload_info));

                m_TransferLimiter.AllocateBandwidth(static_cast<double>(upload_size));
            }
        }

        if (queued_upload_index > 0)
        {
            m_QueuedTransferLaneUploads.erase(
                m_QueuedTransferLaneUploads.begin(), m_QueuedTransferLaneUploads.begin() + queued_upload_index);
        }

        if (pending_upload_index < pending_uploads.size())
        {
            m_QueuedTransferLaneUploads.append_range(
                std::ranges::subrange(pending_uploads.begin() + pending_upload_index, pending_uploads.end()) | std::views::as_rvalue);
        }

        if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
        {
            bool has_queued_transfer_work = !m_QueuedTransferLaneUploads.empty();
            if (has_queued_transfer_work != m_HasQueuedTransfers)
            {
                m_HasQueuedTransfers = has_queued_transfer_work;
                m_InterruptThread->SetIntervalEnabled(m_TransferSemaphore.get(), has_queued_transfer_work);
            }
        }
    }

    std::uint64_t TransferManager::RunTransferQueueWork() noexcept
    {
        std::uint64_t completed_transfer_timeline_value = 0;
        vk::Result result = m_Device.getSemaphoreCounterValue(m_TransferSemaphore.get(), &completed_transfer_timeline_value);
        if (result != vk::Result::eSuccess)
        {
            FatalPrint("Failed to get transfer semaphore counter value");
            return 0;
        }

        m_LastTransferTimelineValue.store(completed_transfer_timeline_value, std::memory_order_relaxed);

        // Free any allocations we've been holding on to if their GPU usage is done
        m_AllocationHolds.DrainCompleted(completed_transfer_timeline_value);

        m_TransferStagingBufferPool.Trim(completed_transfer_timeline_value);

        TransferWork transfer_work;
        ProcessTransferLane(transfer_work);

        transfer_work.ForEachUniqueTarget(
            [&](ImageTransferRequest & image_transfer_request)
            {
                transfer_work.AddPreTransferBarrier(
                    image_transfer_request.m_TargetImage->TransitionToLayout(ImageLayout::TransferDest));

                m_Handoff->BeginImageHandoff(*image_transfer_request.m_TargetImage, m_NextTransferTimelineValue, transfer_work);
            },
            [&](BufferTransferRequest & buffer_transfer_request)
            {
                m_Handoff->BeginBufferHandoff(buffer_transfer_request.m_TargetBuffer->GetUsageRecord(), m_NextTransferTimelineValue);
            });

        if (transfer_work.IsEmpty())
        {
            return 0;
        }

        std::uint64_t waited_semaphore_value = m_TransferCommandBufferRing.WaitForSemaphore(m_TransferSemaphore.get());
        if (waited_semaphore_value == std::numeric_limits<std::uint64_t>::max())
        {
            return 0;
        }

        vk::CommandBuffer command_buffer = m_TransferCommandBufferRing.GetNextCommandBuffer(
            std::max(completed_transfer_timeline_value, waited_semaphore_value));
        if (command_buffer == nullptr)
        {
            return 0;
        }

        if (!transfer_work.Record(command_buffer))
        {
            FatalPrint("Recording failed");
            return 0;
        }

        for (UploadInfo & upload_info : transfer_work.GetUploads())
        {
            // Steal the allocation so it survives until the frame when we release the data
            m_AllocationHolds.Emplace(m_NextTransferTimelineValue, std::move(upload_info.m_Allocation));
        }

        vk::CommandBufferSubmitInfo command_buffer_submit_info;
        command_buffer_submit_info.setCommandBuffer(command_buffer);

        vk::SemaphoreSubmitInfo semaphore_trigger_info;
        semaphore_trigger_info.semaphore = m_TransferSemaphore.get();
        semaphore_trigger_info.value = m_NextTransferTimelineValue;
        semaphore_trigger_info.stageMask = vk::PipelineStageFlagBits2::eAllCommands;

        vk::SubmitInfo2 submit_info;
        submit_info.setCommandBufferInfos(command_buffer_submit_info);
        submit_info.setSignalSemaphoreInfos(semaphore_trigger_info);

        try
        {
            if (m_TransferQueue.submit2(1, &submit_info, vk::Fence{}) != vk::Result::eSuccess)
            {
                FatalPrint("Failed to submit command buffer for transfer thread");
                return 0;
            }
        }
        catch (...)
        {
            FatalPrint("Failed to submit command buffer for transfer thread");
            return 0;
        }

        m_TransferCommandBufferRing.FinalizeSubmit(m_NextTransferTimelineValue);
        m_TransferStagingBufferPool.Retire(m_NextTransferTimelineValue);

        return m_NextTransferTimelineValue++;
    }

    bool TransferManager::CopyMeritsAsync(std::size_t size) noexcept
    {
        return size > 256 * 256 * 4;
    }

    bool TransferManager::PushUpload(GenericTransferRequest && request, LockingVector<UploadInfo> & upload_list,
         OptionalPtr<GPUQueueBlockGuard> block_guard, OptionalPtr<WakeSignal> wake_signal, StagingBufferPool & pool,
         std::uint64_t last_timeline_value) noexcept
    {
        OpaqueBuffer * buffer = nullptr;
        if (ImageTransferRequest * image_transfer_request = std::get_if<ImageTransferRequest>(&request))
        {
            buffer = &image_transfer_request->m_SrcBuffer;
        }
        else if (BufferTransferRequest * buffer_transfer_request = std::get_if<BufferTransferRequest>(&request))
        {
            buffer = &buffer_transfer_request->m_SrcBuffer;
        }

        contract_assert(buffer != nullptr);

        StagingBufferAllocation allocation =
            pool.AllocateStagingMemory(buffer->GetDataSize(), last_timeline_value);

        if (!allocation)
        {
            FatalPrint("staging allocation failed");
            return false;
        }

        allocation.WriteToBuffer(buffer->GetData());

        upload_list.Emplace(UploadInfo{
            .m_Request = std::move(request),
            .m_Allocation = std::move(allocation),
            .m_BlockGuard = block_guard ? std::move(*block_guard) : GPUQueueBlockGuard{},
        });

        if (wake_signal)
        {
            wake_signal->Signal();
        }

        return true;
    }
}
