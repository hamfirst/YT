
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
    static constexpr int NumPreallocateTransferBuffers = 3;

    static constexpr std::size_t DefaultStreamingBufferSize = 64 * 1024 * 1024;

    TransferManager::TransferManager(vk::Device device, vk::Queue upload_queue, vma::Allocator allocator, bool enable_worker_thread)
        : m_Device(device)
        , m_TransferQueue(upload_queue)
        , m_Allocator(allocator)
        , m_StagingBufferPool(device, allocator)
        , m_ThreadSemaphore{0}
    {
        vk::CommandPoolCreateInfo pool_info;
        pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
        pool_info.queueFamilyIndex = GTransferQueueIndex;
        m_CommandPool = m_Device.createCommandPoolUnique(pool_info);

        vk::SemaphoreTypeCreateInfo semaphore_type_create_info;
        semaphore_type_create_info.setSemaphoreType(vk::SemaphoreType::eTimeline);
        semaphore_type_create_info.setInitialValue(m_TransferSemaphoreValue);

        vk::SemaphoreCreateInfo semaphore_create_info;
        semaphore_create_info.pNext = &semaphore_type_create_info;

        m_TransferSemaphore = m_Device.createSemaphoreUnique(semaphore_create_info);

        if (enable_worker_thread)
        {
            m_WorkerThread = std::thread(&TransferManager::Run, this);
        }

        PreallocateTransferBuffers();
    }

    TransferManager::~TransferManager() noexcept
    {
        if (m_WorkerThread.joinable())
        {
            m_Running = false;
            m_ThreadSemaphore.release();
            m_WorkerThread.join();
        }
    }

    bool TransferManager::CopyMeritsAsyncThread(std::size_t size)
    {
        return size > 64 * 64 * 4;
    }

    bool TransferManager::TransferMeritsAsyncThread(std::size_t size)
    {
        return size > 512 * 512 * 4;
    }

    void TransferManager::Update([[maybe_unused]] vk::Queue graphics_queue) noexcept
    {
        if (m_GraphicsToTransferWork.has_value())
        {

        }
    }

    void TransferManager::PreallocateTransferBuffers() noexcept
    {

    }

    std::byte * TransferManager::AllocateStagingBufferMemory([[maybe_unused]] std::size_t size) noexcept
    {

    }

    void TransferManager::Run() noexcept
    {
        while (m_Running)
        {
            m_ThreadSemaphore.acquire();
        }
    }

    void TransferManager::SubmitWork(const TransferWork & work, vk::CommandBuffer & command_buffer, vk::Queue queue) noexcept
    {
        try
        {
            vk::DependencyInfo pre_dep_info;
            pre_dep_info.setImageMemoryBarriers(work.m_PreTransferBarriers);;
            command_buffer.pipelineBarrier2(pre_dep_info);

            for (const ImageCopyInfo & image_copy_info : work.m_ImageCopyInfos)
            {
                vk::CopyBufferToImageInfo2 copy_buffer_info;
                copy_buffer_info.setSrcBuffer(image_copy_info.m_StagingBuffer->GetBuffer());
                copy_buffer_info.setDstImage(image_copy_info.m_ImageBuffer->GetImage());
                copy_buffer_info.setDstImageLayout(vk::ImageLayout::eTransferDstOptimal);

                vk::BufferImageCopy2 region;
                region.setBufferOffset(image_copy_info.m_SourceBufferOffset);
                region.setImageOffset(vk::Offset3D(image_copy_info.m_DestinationX, image_copy_info.m_DestinationY));
                region.setImageExtent(vk::Extent3D(image_copy_info.m_SourceWidth, image_copy_info.m_SourceHeight));
                region.imageSubresource.setAspectMask(vk::ImageAspectFlagBits::eColor);
                region.imageSubresource.setMipLevel(0);
                region.imageSubresource.setBaseArrayLayer(0);
                region.imageSubresource.setLayerCount(1);
                copy_buffer_info.setRegions(region);

                command_buffer.copyBufferToImage2(&copy_buffer_info);
            }

            for (const BufferCopyInfo & buffer_copy_info : work.m_BufferCopyInfos)
            {
                vk::CopyBufferInfo2 copy_buffer_info;
                copy_buffer_info.setSrcBuffer(buffer_copy_info.m_StagingBuffer->GetBuffer());
                copy_buffer_info.setDstBuffer(buffer_copy_info.m_Buffer->GetBuffer());

                vk::BufferCopy2 region;
                region.setSrcOffset(buffer_copy_info.m_SourceBufferOffset);
                region.setDstOffset(buffer_copy_info.m_DestinationBufferOffset);
                region.setSize(buffer_copy_info.m_Size);

                copy_buffer_info.setRegions(region);
                command_buffer.copyBuffer2(copy_buffer_info);
            }

            vk::DependencyInfo post_dep_info;
            post_dep_info.setImageMemoryBarriers(work.m_PostTransferBarriers);;
            command_buffer.pipelineBarrier2(post_dep_info);

            Vector<vk::SemaphoreSubmitInfo> wait_submit_infos;
            Vector<vk::SemaphoreSubmitInfo> signal_submit_infos;

            if (work.m_WaitSemaphoreValue != 0)
            {
                wait_submit_infos.emplace_back(
                    m_TransferSemaphore.get(), work.m_WaitSemaphoreValue, vk::PipelineStageFlagBits2::eTransfer);
            }

            if (work.m_SignalSemaphoreValue != 0)
            {
                signal_submit_infos.emplace_back(
                    m_TransferSemaphore.get(), work.m_SignalSemaphoreValue, vk::PipelineStageFlagBits2::eTransfer);
            }

            vk::CommandBufferSubmitInfo command_buffer_submit_info;
            command_buffer_submit_info.setCommandBuffer(command_buffer);

            std::array command_buffer_submit_infos{ command_buffer_submit_info };

            vk::SubmitInfo2 submit_info;
            submit_info.setCommandBufferInfos(command_buffer_submit_infos);
            submit_info.setWaitSemaphoreInfos(wait_submit_infos);
            submit_info.setSignalSemaphoreInfos(signal_submit_infos);

            m_TransferQueue.submit2(1, &submit_info, vk::Fence{});
        }
        catch (...)
        {

        }
    }

    vk::UniqueCommandBuffer TransferManager::AllocatePrimaryUploadCommandBuffer()
    {
        vk::CommandBufferAllocateInfo allocate_info;
        allocate_info.commandPool = m_CommandPool.get();
        allocate_info.level = vk::CommandBufferLevel::ePrimary;
        allocate_info.commandBufferCount = 1;

        auto buffer_list = m_Device.allocateCommandBuffersUnique(allocate_info);
        return std::move(buffer_list.front());
    }

    vk::Result TransferManager::SubmitToUploadQueue(vk::CommandBuffer command_buffer, vk::Fence fence)
    {
        vk::CommandBufferSubmitInfo command_buffer_submit_info;
        command_buffer_submit_info.setCommandBuffer(command_buffer);

        std::array command_buffer_submit_infos{ command_buffer_submit_info };

        vk::SubmitInfo2 submit_info;
        submit_info.setCommandBufferInfos(command_buffer_submit_infos);

        return m_TransferQueue.submit2(1, &submit_info, fence);
    }

    BackgroundTask<void> TransferManager::Copy(const OpaqueBuffer &src_buffer, void *dst)
    {
        std::memcpy(dst, src_buffer.GetData(), src_buffer.GetSize());
        co_return;
    }
}
