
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

    TransferManager::TransferManager(vk::Device device, vk::Queue graphics_queue, vk::Queue transfer_queue, vma::Allocator allocator)
        : m_Device(device)
        , m_GraphicsQueue(graphics_queue)
        , m_TransferQueue(transfer_queue)
        , m_Allocator(allocator)
        , m_GraphicsStagingBufferPool(device, allocator, EnablePreallocatedTransferBuffers)
        , m_GraphicsCommandBufferRing(device, GGraphicsQueueIndex)
        , m_TransferStagingBufferPool(device, allocator, false)
        , m_TransferCommandBufferRing(device, GTransferQueueIndex)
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
        if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
        {
            m_WorkerThread = std::thread(&TransferManager::TransferThreadMain, this);
        }
    }

    TransferManager::~TransferManager() noexcept
    {
        if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
        {
            if (m_WorkerThread.joinable())
            {
                m_TransferWakeSignal.Shutdown();
                m_WorkerThread.join();
            }
        }
    }

    TransferManagerResult TransferManager::RecordTransferWorkForGraphicsQueue(
            vk::Semaphore graphics_semaphore,
            std::uint64_t pending_graphics_timeline_value,
            std::uint64_t completed_graphics_timeline_value) noexcept
    {
        std::uint64_t waited_semaphore_value = m_GraphicsCommandBufferRing.WaitForSemaphore(graphics_semaphore);
        if (waited_semaphore_value == std::numeric_limits<std::uint64_t>::max())
        {
            return {};
        }

        completed_graphics_timeline_value = std::max(completed_graphics_timeline_value, waited_semaphore_value);
        m_LastGraphicsTimelineValue.store(completed_graphics_timeline_value);

        vk::CommandBuffer command_buffer = m_GraphicsCommandBufferRing.GetNextCommandBuffer(
            completed_graphics_timeline_value);

        if (command_buffer == nullptr)
        {
            return {};
        }

        m_GraphicsStagingBufferPool.Trim(completed_graphics_timeline_value);

        TransferWork transfer_work;
        ProcessGraphicsLane(transfer_work);

        std::uint64_t transfer_timeline_value = 0;
        if (m_TransferManagerMode == TransferManagerMode::GraphicsQueueOnly)
        {
            m_LastTransferTimelineValue.store(completed_graphics_timeline_value, std::memory_order_relaxed);
            m_TransferStagingBufferPool.Trim(completed_graphics_timeline_value);
            ProcessTransferLane(transfer_work);
        }
        else if (m_TransferManagerMode == TransferManagerMode::SingleQueueFamily)
        {
            transfer_timeline_value = RunTransferQueueWork();
        }

        FinalizeTransferWork(transfer_work, pending_graphics_timeline_value,
            [&](ImageTransferRequest & image_transfer_request)
            {
                transfer_work.m_PreTransferImageBarriers.emplace_back(
                    image_transfer_request.m_TargetImage->TransitionToLayout(ImageLayout::TransferDest));

                transfer_work.m_PostTransferImageBarriers.emplace_back(
                    image_transfer_request.m_TargetImage->TransitionToLayout(ImageLayout::ShaderRead));
            },
            [&](BufferTransferRequest &)
            {
                if (!transfer_work.m_AddedBufferMemoryBarrier)
                {
                    transfer_work.m_AddedBufferMemoryBarrier = true;
                    transfer_work.m_BufferMemoryBarriers.emplace_back(StaticBuffer::GetSingleQueueMemoryBarrier());
                }
            });

        transfer_work.m_TransferTimelineValue = std::max(transfer_work.m_TransferTimelineValue, transfer_timeline_value);

        if (!IsTransferWorkEmpty(transfer_work) && RecordTransferWork(transfer_work, command_buffer))
        {
            return TransferManagerResult
            {
                .m_CommandBuffer = command_buffer,
                .m_WaitSemaphore = transfer_work.m_TransferTimelineValue != 0 ? m_TransferSemaphore.get() : vk::Semaphore{},
                .m_WaitSemaphoreValue = transfer_work.m_TransferTimelineValue
            };
        }

        return {};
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
            transfer_work.m_UploadInfos = m_PendingImmediateUploads.DrainLocked();
        });

        std::uint64_t current_transfer_semaphore_value = 0;

        if (m_TransferManagerMode == TransferManagerMode::GraphicsQueueOnly)
        {
            current_transfer_semaphore_value = m_LastGraphicsTimelineValue;
        }
        else
        {
            vk::Result result = m_Device.getSemaphoreCounterValue(m_TransferSemaphore.get(), &current_transfer_semaphore_value);

            if (result != vk::Result::eSuccess)
            {
                return;
            }
        }

        if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
        {
            m_TransferToGraphicsImageQueue.WithLock([&]()
            {
                std::erase_if(m_TransferToGraphicsImageQueue.GetVector(), [&](ImageQueueTransfer & transfer)
                {
                    if (transfer.m_SemaphoreValue <= current_transfer_semaphore_value)
                    {
                        transfer_work.m_PostTransferImageBarriers.emplace_back(transfer.m_PipelineBarrier);
                        transfer_work.m_TransferTimelineValue = std::max(transfer_work.m_TransferTimelineValue, transfer.m_SemaphoreValue);

                        transfer.m_BlockGuard.SetCompletionValue(transfer.m_SemaphoreValue);
                        return true;
                    }

                    return false;
                });
            });

            m_TransferToGraphicsBufferQueue.WithLock([&]()
            {
                std::erase_if(m_TransferToGraphicsBufferQueue.GetVector(), [&](BufferQueueTransfer & transfer)
                {
                    if (transfer.m_SemaphoreValue <= current_transfer_semaphore_value)
                    {
                        transfer_work.m_TransferTimelineValue = std::max(transfer_work.m_TransferTimelineValue, transfer.m_SemaphoreValue);

                        transfer.m_BlockGuard.SetCompletionValue(transfer.m_SemaphoreValue);
                        return true;
                    }

                    return false;
                });
            });
        }

        std::erase_if(m_PendingCompletions, [&](const PendingCompletion & completion)
        {
            if (completion.m_SemaphoreValue <= current_transfer_semaphore_value)
            {
                return true;
            }

            return false;
        });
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

        if (m_TransferManagerMode == TransferManagerMode::GraphicsQueueOnly)
        {
            while (UploadInfo * upload_info = GetNextPendingUpload())
            {
                transfer_work.m_UploadInfos.emplace_back(std::move(*upload_info));
            }
        }
        else
        {
            while (UploadInfo * upload_info = GetNextPendingUpload())
            {
                transfer_work.m_UploadInfos.emplace_back(std::move(*upload_info));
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

        std::uint64_t waited_semaphore_value = m_TransferCommandBufferRing.WaitForSemaphore(m_TransferSemaphore.get());
        if (waited_semaphore_value == std::numeric_limits<std::uint64_t>::max())
        {
            return 0;
        }
        completed_transfer_timeline_value = std::max(completed_transfer_timeline_value, waited_semaphore_value);

        m_LastTransferTimelineValue.store(completed_transfer_timeline_value, std::memory_order_relaxed);

        // Free any allocations we've been holding on to if their GPU usage is done
        std::erase_if(m_AllocationHolds, [&](const AllocationHold & allocation_hold)
        {
            return allocation_hold.m_SemaphoreValue <= completed_transfer_timeline_value;
        });

        vk::CommandBuffer command_buffer = m_TransferCommandBufferRing.GetNextCommandBuffer(completed_transfer_timeline_value);
        if (command_buffer == nullptr)
        {
            return 0;
        }

        m_TransferStagingBufferPool.Trim(completed_transfer_timeline_value);

        TransferWork transfer_work;
        ProcessTransferLane(transfer_work);

        FinalizeTransferWork(transfer_work, 0,
            [&](ImageTransferRequest & image_transfer_request)
            {
                transfer_work.m_PreTransferImageBarriers.emplace_back(
                    image_transfer_request.m_TargetImage->TransitionToLayout(ImageLayout::TransferDest));

                if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
                {
                    ImageBuffer::OwnerTransitionInfo transition_info =
                        image_transfer_request.m_TargetImage->TransitionToOwner(ImageOwner::Graphics, ImageOwner::Transfer);

                    contract_assert(transition_info.m_ReleaseBarrier.has_value());
                    contract_assert(transition_info.m_AcquireBarrier.has_value());

                    transfer_work.m_PostTransferImageBarriers.emplace_back(
                        transition_info.m_ReleaseBarrier.value());

                    m_TransferToGraphicsImageQueue.Emplace(ImageQueueTransfer{
                        .m_TargetImage = image_transfer_request.m_TargetImage,
                        .m_PipelineBarrier = transition_info.m_AcquireBarrier.value(),
                        .m_SemaphoreValue = m_NextTransferTimelineValue,
                        .m_BlockGuard = image_transfer_request.m_TargetImage->GetUsageRecord().CreateBlockGuard(GPUQueueType::Transfer)
                    });
                }
                else
                {
                    if (m_TransferManagerMode == TransferManagerMode::SingleQueueFamily)
                    {
                        m_PendingCompletions.emplace_back(PendingCompletion
                            {
                                .m_Target = image_transfer_request.m_TargetImage,
                                .m_SemaphoreValue = m_NextTransferTimelineValue,
                                .m_BlockGuard = GPUQueueBlockGuard(image_transfer_request.m_TargetImage->GetUsageRecord(), GPUQueueType::Transfer)
                            });

                        m_PendingCompletions.back().m_BlockGuard.SetCompletionValue(m_NextTransferTimelineValue);
                    }

                    transfer_work.m_PostTransferImageBarriers.emplace_back(
                        image_transfer_request.m_TargetImage->TransitionToLayout(ImageLayout::ShaderRead));
                }
            },
            [&](BufferTransferRequest & buffer_transfer_request)
            {
                if (m_TransferManagerMode == TransferManagerMode::MultithreadedTransfer)
                {
                    m_TransferToGraphicsBufferQueue.Emplace(BufferQueueTransfer{
                        .m_TargetBuffer = buffer_transfer_request.m_TargetBuffer,
                        .m_SemaphoreValue = m_NextTransferTimelineValue,
                        .m_BlockGuard = buffer_transfer_request.m_TargetBuffer->GetUsageRecord().CreateBlockGuard(GPUQueueType::Transfer)
                    });
                }
                else if (m_TransferManagerMode == TransferManagerMode::SingleQueueFamily)
                {
                    m_PendingCompletions.emplace_back(PendingCompletion
                        {
                            .m_Target = buffer_transfer_request.m_TargetBuffer,
                            .m_SemaphoreValue = m_NextTransferTimelineValue,
                            .m_BlockGuard = GPUQueueBlockGuard(buffer_transfer_request.m_TargetBuffer->GetUsageRecord(), GPUQueueType::Transfer)
                        });

                    m_PendingCompletions.back().m_BlockGuard.SetCompletionValue(m_NextTransferTimelineValue);
                }
            });

        if (!IsTransferWorkEmpty(transfer_work))
        {
            if (!RecordTransferWork(transfer_work, command_buffer))
            {
                FatalPrint("Recording failed");
                return 0;
            }

            for (UploadInfo & upload_info : transfer_work.m_UploadInfos)
            {
                // Steal the allocation so it survives until the frame when we release the data
                m_AllocationHolds.emplace_back(AllocationHold
                    {
                        .m_Allocation = std::move(upload_info.m_Allocation),
                        .m_SemaphoreValue = m_NextTransferTimelineValue,
                    });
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

        return 0;
    }

    bool TransferManager::CopyMeritsAsync(std::size_t size) noexcept
    {
        return size > 64 * 64 * 4;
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

    bool TransferManager::IsTransferWorkEmpty(const TransferWork & transfer_work) noexcept
    {
        if (transfer_work.m_PostTransferImageBarriers.empty() && transfer_work.m_PreTransferImageBarriers.empty() &&
            transfer_work.m_UploadInfos.empty() && transfer_work.m_BufferMemoryBarriers.empty())
        {
            return true;
        }

        return false;
    }

    template <std::invocable<ImageTransferRequest &> ImageHandler, std::invocable<BufferTransferRequest &> BufferHandler>
    void TransferManager::FinalizeTransferWork(TransferWork & transfer_work, std::uint64_t guard_completion_value,
        ImageHandler && image_handler, BufferHandler && buffer_handler) noexcept
    {
        Vector<vk::Image> processed_images;
        Vector<vk::Buffer> processed_buffers;

        for (UploadInfo & upload_info : transfer_work.m_UploadInfos)
        {
            if (guard_completion_value != 0)
            {
                upload_info.m_BlockGuard.SetCompletionValue(guard_completion_value);
            }

            if (ImageTransferRequest * image_transfer_request = std::get_if<ImageTransferRequest>(&upload_info.m_Request))
            {
                if (std::ranges::contains(processed_images, image_transfer_request->m_TargetImage->GetImage()))
                {
                    continue;
                }

                processed_images.emplace_back(image_transfer_request->m_TargetImage->GetImage());
                image_handler(*image_transfer_request);
            }
            else if (BufferTransferRequest * buffer_transfer_request = std::get_if<BufferTransferRequest>(&upload_info.m_Request))
            {
                if (std::ranges::contains(processed_buffers, buffer_transfer_request->m_TargetBuffer->GetBuffer()))
                {
                    continue;
                }

                processed_buffers.emplace_back(buffer_transfer_request->m_TargetBuffer->GetBuffer());
                buffer_handler(*buffer_transfer_request);
            }
        }
    }

    bool TransferManager::RecordTransferWork(const TransferWork & work, vk::CommandBuffer command_buffer) noexcept
    {
        try
        {
            if (!work.m_PreTransferImageBarriers.empty())
            {
                vk::DependencyInfo pre_dep_info;
                pre_dep_info.setImageMemoryBarriers(work.m_PreTransferImageBarriers);
                command_buffer.pipelineBarrier2(pre_dep_info);
            }

            for (const UploadInfo & upload_info : work.m_UploadInfos)
            {
                const StagingBufferAllocation & allocation = upload_info.m_Allocation;
                if (const ImageTransferRequest * image_copy_info = std::get_if<ImageTransferRequest>(&upload_info.m_Request))
                {
                    vk::CopyBufferToImageInfo2 copy_buffer_info;
                    copy_buffer_info.setSrcBuffer(allocation.GetBuffer());
                    copy_buffer_info.setDstImage(image_copy_info->m_TargetImage->GetImage());
                    copy_buffer_info.setDstImageLayout(vk::ImageLayout::eTransferDstOptimal);

                    vk::BufferImageCopy2 region;
                    region.setBufferOffset(allocation.GetOffset());
                    region.setImageOffset(vk::Offset3D(image_copy_info->m_DestX, image_copy_info->m_DestY));
                    region.setImageExtent(vk::Extent3D(image_copy_info->m_SrcWidth, image_copy_info->m_SrcHeight, 1));
                    region.imageSubresource.setAspectMask(vk::ImageAspectFlagBits::eColor);
                    region.imageSubresource.setMipLevel(image_copy_info->m_MipLevel);
                    region.imageSubresource.setBaseArrayLayer(image_copy_info->m_Layer);
                    region.imageSubresource.setLayerCount(1);
                    copy_buffer_info.setRegions(region);

                    command_buffer.copyBufferToImage2(&copy_buffer_info);
                }
                else if (const BufferTransferRequest * buffer_copy_info = std::get_if<BufferTransferRequest>(&upload_info.m_Request))
                {
                    vk::CopyBufferInfo2 copy_buffer_info;
                    copy_buffer_info.setSrcBuffer(allocation.GetBuffer());
                    copy_buffer_info.setDstBuffer(buffer_copy_info->m_TargetBuffer->GetBuffer());

                    vk::BufferCopy2 region;
                    region.setSrcOffset(allocation.GetOffset());
                    region.setDstOffset(buffer_copy_info->m_DestBufferOffset);
                    region.setSize(buffer_copy_info->m_Size);

                    copy_buffer_info.setRegions(region);
                    command_buffer.copyBuffer2(copy_buffer_info);
                }
            }

            if (!work.m_PostTransferImageBarriers.empty() || !work.m_BufferMemoryBarriers.empty())
            {
                vk::DependencyInfo post_dep_info;
                post_dep_info.setImageMemoryBarriers(work.m_PostTransferImageBarriers);
                post_dep_info.setMemoryBarriers(work.m_BufferMemoryBarriers);
                command_buffer.pipelineBarrier2(post_dep_info);
            }

            command_buffer.end();
        }
        catch (...)
        {
            FatalPrint("Failed to record transfer work");
            return false;
        }
        return true;
    }
}
