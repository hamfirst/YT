module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:StagingBufferPool;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :StagingBuffer;
import :StagingBufferAllocation;

namespace YT
{
    static constexpr std::size_t DefaultStagingBufferSize = 4 * 1024 * 1024;
    static constexpr std::size_t OverflowStagingBufferSize = 16 * 1024 * 1024;
    static constexpr std::size_t NumPermanentBuffers = 3;

    static constexpr std::chrono::seconds OverflowStagingBufferTimeToLive = std::chrono::seconds(5);

    struct PooledStagingBuffer
    {
        UniquePtr<StagingBuffer> m_StagingBuffer;
        bool m_Permanent = false;

        std::uint64_t m_TimelineValue = 0;
        std::chrono::time_point<std::chrono::steady_clock> m_LastUsageTime = std::chrono::steady_clock::now();
    };

    class StagingBufferPool
    {
    public:
        StagingBufferPool(vk::Device device, vma::Allocator allocator, bool create_permanent_buffers)
            : m_Device(device), m_Allocator(allocator)
        {
            if (create_permanent_buffers)
            {
                for (std::size_t index = 0; index < NumPermanentBuffers; ++index)
                {
                    m_PooledStagingBuffers.emplace_back(
                        PooledStagingBuffer{
                            .m_StagingBuffer = MakeUnique<StagingBuffer>(m_Device, m_Allocator, DefaultStagingBufferSize),
                            .m_Permanent = true,
                            });
                }
            }
        }

        StagingBufferPool(const StagingBufferPool&) = delete;
        StagingBufferPool(StagingBufferPool&&) = delete;
        StagingBufferPool& operator=(const StagingBufferPool&) = delete;
        StagingBufferPool& operator=(StagingBufferPool&&) = delete;

        ~StagingBufferPool() = default;

        MaybeInvalid<StagingBufferAllocation> AllocateStagingMemory(std::size_t size,
            std::uint64_t completed_timeline_value, std::size_t alignment = 4) noexcept
        {
            std::lock_guard _(m_Mutex);

            try
            {
                bool has_active_permanent_buffer = false;

                for (PooledStagingBuffer & buffer : m_ActiveStagingBuffers)
                {
                    if (buffer.m_StagingBuffer->CanFitAllocation(size, alignment))
                    {
                        return buffer.m_StagingBuffer->Reserve(size, alignment);
                    }

                    if (buffer.m_Permanent)
                    {
                        has_active_permanent_buffer = true;
                    }
                }

                StagingBufferAllocation pooled_allocation;
                if (!has_active_permanent_buffer)
                {
                    if (GetPooledAllocation(size, alignment, completed_timeline_value, true, false, pooled_allocation))
                    {
                        return pooled_allocation;
                    }
                }

                if (GetPooledAllocation(size, alignment, completed_timeline_value, false, has_active_permanent_buffer, pooled_allocation))
                {
                    return pooled_allocation;
                }

                std::uint64_t buffer_size = std::max(StagingBuffer::GetAlignedSize(0, size, alignment), OverflowStagingBufferSize);
                m_ActiveStagingBuffers.emplace_back(
                    PooledStagingBuffer{
                        .m_StagingBuffer = MakeUnique<StagingBuffer>(m_Device, m_Allocator, buffer_size),
                        });

                return m_ActiveStagingBuffers.back().m_StagingBuffer->Reserve(size, alignment);
            }
            catch (const vk::SystemError & e)
            {
                FatalPrint("Failed allocate staging buffer memory: {}", e.what());
            }
            catch (...)
            {
                FatalPrint("Failed allocate staging buffer memory: unknown error");
            }

            return {};
        }

        void Retire(std::uint64_t timeline_value) noexcept
        {
            std::lock_guard _(m_Mutex);

            std::chrono::time_point<std::chrono::steady_clock> now = std::chrono::steady_clock::now();

            std::erase_if(m_ActiveStagingBuffers, [&](PooledStagingBuffer & buffer)
            {
                if (buffer.m_StagingBuffer->HasUsers())
                {
                    return false;
                }

                buffer.m_StagingBuffer->Reset();
                buffer.m_TimelineValue = timeline_value;
                buffer.m_LastUsageTime = now;

                m_PooledStagingBuffers.emplace_back(std::move(buffer));
                return true;
            });
        }

        void Trim(std::uint64_t completed_timeline_value) noexcept
        {
            std::lock_guard _(m_Mutex);

            std::chrono::time_point<std::chrono::steady_clock> now = std::chrono::steady_clock::now();

            std::erase_if(m_PooledStagingBuffers,
              [&](const PooledStagingBuffer & buffer)
              {
                  // Prevent massive hitches from releasing buffers that might be in use
                  if (buffer.m_TimelineValue > completed_timeline_value)
                  {
                      return false;
                  }

                  if (buffer.m_StagingBuffer->HasUsers())
                  {
                      return false;
                  }

                  return !buffer.m_Permanent && now >= buffer.m_LastUsageTime + OverflowStagingBufferTimeToLive;
              });
        }

    private:

        bool GetPooledAllocation(std::size_t size, std::uint64_t alignment,
            std::uint64_t completed_timeline_value, bool require_permanent, bool has_active_permanent_buffer,
            StagingBufferAllocation & out_allocation) noexcept
        {
            for (auto itr = m_PooledStagingBuffers.begin(); itr != m_PooledStagingBuffers.end(); ++itr)
            {
                PooledStagingBuffer & buffer = *itr;
                if (buffer.m_TimelineValue <= completed_timeline_value &&
                    buffer.m_StagingBuffer->CanFitAllocation(size, alignment) &&
                    (!has_active_permanent_buffer || !buffer.m_Permanent) &&
                    (!require_permanent || buffer.m_Permanent) &&
                    !buffer.m_StagingBuffer->HasUsers())
                {
                    out_allocation = buffer.m_StagingBuffer->Reserve(size, alignment);
                    m_ActiveStagingBuffers.emplace_back(std::move(buffer));

                    if ((itr + 1) != m_PooledStagingBuffers.end())
                    {
                        buffer = std::move(m_PooledStagingBuffers.back());
                    }

                    m_PooledStagingBuffers.pop_back();
                    return true;
                }
            }

            return false;
        }

    private:

        vk::Device m_Device;
        vma::Allocator m_Allocator;

        Mutex m_Mutex;

        Vector<PooledStagingBuffer> m_ActiveStagingBuffers;
        Vector<PooledStagingBuffer> m_PooledStagingBuffers;
    };

}