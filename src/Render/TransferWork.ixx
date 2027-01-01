module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>

module YT:TransferWork;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :GPUTimeline;
import :ImageBuffer;
import :StaticBuffer;
import :OpaqueBuffer;
import :StagingBufferAllocation;

namespace YT
{
    struct ImageTransferRequest
    {
        ImageBuffer * m_TargetImage;
        OpaqueBuffer m_SrcBuffer;

        std::int32_t m_DestX = 0;
        std::int32_t m_DestY = 0;
        std::uint32_t m_SrcWidth = 0;
        std::uint32_t m_SrcHeight = 0;

        std::uint32_t m_MipLevel = 0;
        std::uint32_t m_Layer = 0;
    };

    struct BufferTransferRequest
    {
        StaticBuffer * m_TargetBuffer;
        OpaqueBuffer m_SrcBuffer;

        std::uint64_t m_DestBufferOffset = 0;
        std::uint64_t m_Size = 0;
    };

    using GenericTransferRequest = std::variant<ImageTransferRequest, BufferTransferRequest>;

    struct UploadInfo
    {
        GenericTransferRequest m_Request;
        StagingBufferAllocation m_Allocation;
        GPUQueueBlockGuard m_BlockGuard;
    };

    class TransferWork
    {
    public:
        TransferWork() = default;
        TransferWork(const TransferWork &) = delete;
        TransferWork(TransferWork &&) = default;
        TransferWork & operator=(const TransferWork &) = delete;
        TransferWork & operator=(TransferWork &&) = default;
        ~TransferWork() = default;

        void AddUploads(Vector<UploadInfo> && uploads);
        void AddUpload(UploadInfo && upload);

        void AddPreTransferBarrier(const vk::ImageMemoryBarrier2 & barrier);
        void AddPostTransferBarrier(const vk::ImageMemoryBarrier2 & barrier);
        void AddBufferMemoryBarrier();

        void WaitForTransferValue(std::uint64_t timeline_value) noexcept;
        [[nodiscard]] std::uint64_t GetTransferWaitValue() const noexcept;

        void SetGuardCompletionValues(std::uint64_t timeline_value) noexcept;

        template <std::invocable<ImageTransferRequest &> ImageHandler, std::invocable<BufferTransferRequest &> BufferHandler>
        void ForEachUniqueTarget(ImageHandler && image_handler, BufferHandler && buffer_handler)
        {
            Vector<vk::Image> processed_images;
            Vector<vk::Buffer> processed_buffers;

            for (UploadInfo & upload_info : m_UploadInfos)
            {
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

        [[nodiscard]] Span<UploadInfo> GetUploads() noexcept;

        [[nodiscard]] Span<const vk::ImageMemoryBarrier2> GetPreTransferImageBarriers() const noexcept;
        [[nodiscard]] Span<const vk::ImageMemoryBarrier2> GetPostTransferImageBarriers() const noexcept;
        [[nodiscard]] Span<const vk::MemoryBarrier2> GetBufferMemoryBarriers() const noexcept;

        [[nodiscard]] bool IsEmpty() const noexcept;
        [[nodiscard]] bool Record(vk::CommandBuffer command_buffer) const noexcept;

    private:
        Vector<vk::ImageMemoryBarrier2> m_PreTransferImageBarriers;
        Vector<vk::ImageMemoryBarrier2> m_PostTransferImageBarriers;
        Vector<vk::MemoryBarrier2> m_BufferMemoryBarriers;

        bool m_AddedBufferMemoryBarrier = false;

        std::uint64_t m_TransferWaitValue = 0;

        Vector<UploadInfo> m_UploadInfos;
    };
}
