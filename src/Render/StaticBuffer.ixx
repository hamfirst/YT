module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:StaticBuffer;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :GPUTimeline;

namespace YT
{
    vk::BufferUsageFlags GetVkUsageFlags(StaticBufferType buffer_type)
    {
        switch (buffer_type)
        {
            default:
            case StaticBufferType::Vertex:
                return vk::BufferUsageFlagBits::eVertexBuffer;
            case StaticBufferType::Index:
                return vk::BufferUsageFlagBits::eIndexBuffer;
        }
    }

    class StaticBuffer
    {
    public:
        StaticBuffer(vk::UniqueDevice & device, vma::UniqueAllocator & allocator,
            std::uint64_t buffer_size, StaticBufferType buffer_type) :
            m_Device(device), m_Allocator(allocator), m_BufferType(buffer_type), m_BufferSize(buffer_size)
        {
            std::array queue_families = { GGraphicsQueueIndex, GTransferQueueIndex };

            vk::BufferCreateInfo buffer_create_info;
            buffer_create_info.flags = {};
            buffer_create_info.size = m_BufferSize;
            buffer_create_info.usage = GetVkUsageFlags(buffer_type) | vk::BufferUsageFlagBits::eTransferDst;

            if (GGraphicsQueueIndex != GTransferQueueIndex)
            {
                buffer_create_info.sharingMode = vk::SharingMode::eConcurrent;
                buffer_create_info.setQueueFamilyIndices(queue_families);
            }
            else
            {
                buffer_create_info.sharingMode = vk::SharingMode::eExclusive;
            }

            vma::AllocationCreateInfo allocation_create_info;
            allocation_create_info.usage = vma::MemoryUsage::eAutoPreferDevice;

            auto [allocation, buffer] =
                allocator->createBufferUnique(buffer_create_info, allocation_create_info);

            if (!buffer || !allocation)
            {
                throw Exception("Could not create static buffer");
            }

            m_Buffer = std::move(buffer);
            m_Allocation = std::move(allocation);
        }

        static vk::MemoryBarrier2 GetSingleQueueMemoryBarrier() noexcept
        {
            vk::MemoryBarrier2 barrier;
            barrier.srcStageMask  = vk::PipelineStageFlagBits2::eCopy;
            barrier.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
            barrier.dstStageMask  = vk::PipelineStageFlagBits2::eVertexAttributeInput | vk::PipelineStageFlagBits2::eIndexInput
                                  | vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader;
            barrier.dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead
                                  | vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eUniformRead;
            return barrier;
        }

        [[nodiscard]] vk::Buffer GetBuffer() const noexcept
        {
            return m_Buffer.get();
        }

        [[nodiscard]] StaticBufferType GetBufferType() const noexcept
        {
            return m_BufferType;
        }

        [[nodiscard]] std::uint64_t GetBufferSize() const noexcept
        {
            return m_BufferSize;
        }

        [[nodiscard]] GPUUsageRecord & GetUsageRecord() noexcept
        {
            return m_UsageRecord;
        }

        [[nodiscard]] const GPUUsageRecord & GetUsageRecord() const noexcept
        {
            return m_UsageRecord;
        }

    private:

        vk::UniqueDevice & m_Device;
        vma::UniqueAllocator & m_Allocator;

        vma::UniqueAllocation m_Allocation;
        vma::UniqueBuffer m_Buffer;

        StaticBufferType m_BufferType = StaticBufferType::Vertex;
        std::uint64_t m_BufferSize = 0;

        GPUUsageRecord m_UsageRecord;
    };
}

