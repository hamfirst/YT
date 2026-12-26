module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:StagingBuffer;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :StagingBufferAllocation;

namespace YT
{
    class StagingBuffer
    {
    public:

        StagingBuffer(vk::Device device, vma::Allocator allocator, std::size_t buffer_size)
            : m_Device(device), m_Allocator(allocator), m_AllocationSize(buffer_size)
        {
            vk::BufferCreateInfo buffer_create_info;
            buffer_create_info.size = buffer_size;
            buffer_create_info.usage = vk::BufferUsageFlagBits::eTransferSrc;

            if (GGraphicsQueueIndex != GTransferQueueIndex)
            {
                std::array queue_families = { GGraphicsQueueIndex, GTransferQueueIndex };
                buffer_create_info.sharingMode = vk::SharingMode::eConcurrent;
                buffer_create_info.setQueueFamilyIndices(queue_families);
            }

            vma::AllocationCreateInfo allocation_create_info;
            allocation_create_info.flags = vma::AllocationCreateFlagBits::eMapped |
                vma::AllocationCreateFlagBits::eHostAccessSequentialWrite;
            allocation_create_info.usage = vma::MemoryUsage::eAutoPreferHost;

            auto [allocation, buffer] =
                allocator.createBufferUnique(buffer_create_info, allocation_create_info);

            m_Buffer = std::move(buffer);
            m_Allocation = std::move(allocation);
        }

        StagingBuffer(vk::Device device, vma::Allocator allocator, const Span<const std::byte> & data)
            : StagingBuffer{device, allocator, data.size()}
        {
            if (Lock())
            {
                std::memcpy(m_LockedPtr, data.data(), data.size());
                m_Size = data.size();
            }
            else
            {
                throw Exception("StagingBuffer::StagingBuffer(): Failed to lock");
            }
            Unlock();
        }

        StagingBuffer(const StagingBuffer&) = delete;
        StagingBuffer(StagingBuffer&&) noexcept = delete;
        StagingBuffer& operator=(const StagingBuffer&) = delete;
        StagingBuffer& operator=(StagingBuffer&&) noexcept = delete;

        ~StagingBuffer() noexcept
        {
            if (m_Buffer.get() && m_IsLocked)
            {
                Unlock();
            }
        }

        [[nodiscard]] vk::Buffer GetBuffer() const noexcept
        {
            return m_Buffer.get();
        }

        [[nodiscard]] std::size_t GetAllocationSize() const noexcept
        {
            return m_AllocationSize;
        }

        [[nodiscard]] std::size_t GetBufferSize() const noexcept
        {
            return m_Size;
        }

        [[nodiscard]] static std::uint64_t GetAlignedSize(std::size_t current_offset, std::size_t size, std::size_t alignment) noexcept
        {
            contract_assert(std::has_single_bit(alignment)); // make sure we're a power of 2

            std::uint64_t offset = current_offset;
            std::uint64_t align_slack = offset & (alignment - 1);
            if (align_slack != 0)
            {
                offset -= align_slack;
                offset += alignment;
            }

            return offset + size;
        }

        [[nodiscard]] static std::uint64_t GetAlignedOffset(std::size_t current_offset, std::size_t alignment) noexcept
        {
            return GetAlignedSize(current_offset, 0, alignment);
        }

        [[nodiscard]] bool CanFitAllocation(std::size_t size, std::size_t alignment = 4) const noexcept
        {
            return GetAlignedSize(m_Size, size, alignment) <= m_AllocationSize;
        }

        [[nodiscard]] bool IsLocked() const noexcept
        {
            return m_IsLocked;
        }

        void Transfer(vk::CommandBuffer & command_buffer, vk::Buffer & target_buffer, std::size_t offset, std::size_t size) noexcept
        {
            vk::BufferCopy copy_region;
            copy_region.size = size;
            copy_region.srcOffset = 0;
            copy_region.dstOffset = offset;

            command_buffer.copyBuffer(m_Buffer.get(), target_buffer, 1, &copy_region);
        }

        void Transfer(vk::CommandBuffer & command_buffer, vk::Image & target_image, std::uint32_t width, std::uint32_t height)
        {
            // Specify the buffer to image copy operation
            vk::BufferImageCopy region = {};
            region.bufferOffset = 0;
            region.bufferRowLength = 0;
            region.bufferImageHeight = 0;

            region.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
            region.imageSubresource.mipLevel = 0;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;

            region.imageOffset = vk::Offset3D{0, 0, 0};
            region.imageExtent = vk::Extent3D{width, height, 1};

            // Execute the copy
            command_buffer.copyBufferToImage(
                m_Buffer.get(),
                target_image,
                vk::ImageLayout::eTransferDstOptimal,
                1,
                &region
            );
        }

        static vk::BufferImageCopy GetPartialTransferInfo(
            std::uint32_t buffer_offset, std::uint32_t x, std::uint32_t y,
            std::uint32_t width, std::uint32_t height) noexcept
        {
            vk::BufferImageCopy region;
            region.bufferOffset = buffer_offset;
            region.bufferRowLength = 0;
            region.bufferImageHeight = 0;

            region.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
            region.imageSubresource.mipLevel = 0;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;

            region.imageOffset = vk::Offset3D{ static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 0 };
            region.imageExtent = vk::Extent3D{ width, height, 1 };
            return region;
        }

        bool Write(const Span<const std::byte> & data) noexcept
        {
            if (m_Size + data.size() > m_AllocationSize)
            {
                return false;
            }

            if (!m_IsLocked)
            {
                Lock();
            }

            std::memcpy(&m_LockedPtr[m_Size], data.data(), data.size());
            m_Size += data.size();
            return true;
        }

        MaybeInvalid<StagingBufferAllocation> Reserve(std::size_t size, std::size_t alignment = 4) noexcept
        {
            if (!CanFitAllocation(size, alignment))
            {
                return {};
            }

            if (!m_IsLocked)
            {
                if (!Lock())
                {
                    return {};
                }
            }

            std::uint64_t offset = GetAlignedOffset(m_Size, alignment);

            Span data { m_LockedPtr + offset, size };
            m_Size = offset + size;
            return StagingBufferAllocation(this, offset, data);
        }

        void Reset() noexcept
        {
            m_Size = 0;
        }

        bool Lock()
        {
            contract_assert(!m_IsLocked);

            try
            {
                auto * ptr = static_cast<std::byte *>(m_Allocator.mapMemory(m_Allocation.get()));
                if (!ptr)
                {
                    return false;
                }

                m_LockedPtr = ptr;
            }
            catch (...)
            {
                return false;
            }

            m_IsLocked = true;
            return true;
        }

        void Unlock()
        {
            contract_assert(m_IsLocked);
            m_Allocator.unmapMemory(m_Allocation.get());
            m_IsLocked = false;
            m_LockedPtr = nullptr;
        }

        void IncUsers() noexcept
        {
            m_OutstandingUsers.fetch_add(1, std::memory_order_relaxed);
        }

        void DecUsers() noexcept
        {
            m_OutstandingUsers.fetch_sub(1, std::memory_order_relaxed);
        }

        [[nodiscard]] bool HasUsers() const noexcept
        {
            return m_OutstandingUsers.load(std::memory_order_relaxed) > 0;
        }

    private:

        vk::Device m_Device;
        vma::Allocator m_Allocator;
        vma::UniqueBuffer m_Buffer;
        vma::UniqueAllocation m_Allocation;
        std::size_t m_AllocationSize =  0;
        std::size_t m_Size = 0;
        bool m_IsLocked = false;
        std::byte * m_LockedPtr = nullptr;
        std::atomic_uint32_t m_OutstandingUsers = 0;
    };
}
