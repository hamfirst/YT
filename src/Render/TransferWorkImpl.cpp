module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>

module YT:TransferWorkImpl;

import std;
import vulkan;

import :Types;
import :TransferWork;

namespace YT
{
    void TransferWork::AddUploads(Vector<UploadInfo> && uploads)
    {
        if (m_UploadInfos.empty())
        {
            m_UploadInfos = std::move(uploads);
            return;
        }

        m_UploadInfos.append_range(uploads | std::views::as_rvalue);
        uploads.clear();
    }

    void TransferWork::AddUpload(UploadInfo && upload)
    {
        m_UploadInfos.emplace_back(std::move(upload));
    }

    void TransferWork::AddPreTransferBarrier(const vk::ImageMemoryBarrier2 & barrier)
    {
        m_PreTransferImageBarriers.emplace_back(barrier);
    }

    void TransferWork::AddPostTransferBarrier(const vk::ImageMemoryBarrier2 & barrier)
    {
        m_PostTransferImageBarriers.emplace_back(barrier);
    }

    void TransferWork::AddBufferMemoryBarrier()
    {
        if (m_AddedBufferMemoryBarrier)
        {
            return;
        }

        m_AddedBufferMemoryBarrier = true;
        m_BufferMemoryBarriers.emplace_back(StaticBuffer::GetSingleQueueMemoryBarrier());
    }

    void TransferWork::WaitForTransferValue(std::uint64_t timeline_value) noexcept
    {
        m_TransferWaitValue = std::max(m_TransferWaitValue, timeline_value);
    }

    std::uint64_t TransferWork::GetTransferWaitValue() const noexcept
    {
        return m_TransferWaitValue;
    }

    void TransferWork::SetGuardCompletionValues(std::uint64_t timeline_value) noexcept
    {
        for (UploadInfo & upload_info : m_UploadInfos)
        {
            upload_info.m_BlockGuard.SetCompletionValue(timeline_value);
        }
    }

    Span<UploadInfo> TransferWork::GetUploads() noexcept
    {
        return m_UploadInfos;
    }

    Span<const vk::ImageMemoryBarrier2> TransferWork::GetPreTransferImageBarriers() const noexcept
    {
        return m_PreTransferImageBarriers;
    }

    Span<const vk::ImageMemoryBarrier2> TransferWork::GetPostTransferImageBarriers() const noexcept
    {
        return m_PostTransferImageBarriers;
    }

    Span<const vk::MemoryBarrier2> TransferWork::GetBufferMemoryBarriers() const noexcept
    {
        return m_BufferMemoryBarriers;
    }

    bool TransferWork::IsEmpty() const noexcept
    {
        return m_PreTransferImageBarriers.empty() && m_PostTransferImageBarriers.empty() &&
            m_UploadInfos.empty() && m_BufferMemoryBarriers.empty() && m_TransferWaitValue == 0;
    }

    bool TransferWork::Record(vk::CommandBuffer command_buffer) const noexcept
    {
        try
        {
            vk::CommandBufferBeginInfo begin_info;
            begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
            command_buffer.begin(begin_info);

            if (!m_PreTransferImageBarriers.empty())
            {
                vk::DependencyInfo pre_dep_info;
                pre_dep_info.setImageMemoryBarriers(m_PreTransferImageBarriers);
                command_buffer.pipelineBarrier2(pre_dep_info);
            }

            for (const UploadInfo & upload_info : m_UploadInfos)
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

            if (!m_PostTransferImageBarriers.empty() || !m_BufferMemoryBarriers.empty())
            {
                vk::DependencyInfo post_dep_info;
                post_dep_info.setImageMemoryBarriers(m_PostTransferImageBarriers);
                post_dep_info.setMemoryBarriers(m_BufferMemoryBarriers);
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
