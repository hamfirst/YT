module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:StagingBufferPool;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :StagingBuffer;

namespace YT
{
    static constexpr std::size_t DefaultStagingBufferSize = 4 * 1024 * 1024;
    static constexpr std::size_t OverflowStagingBufferSize = 16 * 1024 * 1024;
    static constexpr std::size_t NumPermanentBuffers = 3;

    static constexpr std::chrono::seconds OverflowStagingBufferTimeToLive = std::chrono::seconds(5);

    enum class StagingBufferTimeline
    {
        Graphics,
        Transfer,
    };

    struct PooledStagingBuffer
    {
        StagingBuffer m_StagingBuffer;
        bool m_Permanent = false;

        std::uint64_t m_TimelineValue = 0;
        std::chrono::time_point<std::chrono::steady_clock> m_LastUsageTime = std::chrono::steady_clock::now();
    };

    class StagingBufferPool
    {
    public:
        StagingBufferPool(vk::Device device, vma::Allocator allocator)
            : m_Device(device), m_Allocator(allocator)
        {
            for (std::size_t index = 0; index < NumPermanentBuffers; ++index)
            {
                m_PooledStagingBuffers[static_cast<std::size_t>(StagingBufferTimeline::Graphics)].emplace_back(
                    PooledStagingBuffer{
                        .m_StagingBuffer = StagingBuffer(m_Device, m_Allocator, DefaultStagingBufferSize),
                        .m_Permanent = true,
                        });
            }
        }

        StagingBufferPool(const StagingBufferPool&) = delete;
        StagingBufferPool(StagingBufferPool&&) = delete;
        StagingBufferPool& operator=(const StagingBufferPool&) = delete;
        StagingBufferPool& operator=(StagingBufferPool&&) = delete;

        ~StagingBufferPool() = default;

        MaybeInvalid<StagingBufferAllocation> AllocateStagingMemory(std::size_t size,
            StagingBufferTimeline type, std::uint64_t completed_timeline_value, std::size_t alignment = 4) noexcept
        {
            std::lock_guard _(m_Mutex);

            Vector<PooledStagingBuffer> & active_staging_buffers = GetActiveStagingBuffers(type);
            try
            {
                bool has_active_permanent_buffer = false;

                for (PooledStagingBuffer & buffer : active_staging_buffers)
                {
                    if (buffer.m_StagingBuffer.CanFitAllocation(size, alignment))
                    {
                        return buffer.m_StagingBuffer.Reserve(size, alignment);
                    }

                    if (buffer.m_Permanent)
                    {
                        has_active_permanent_buffer = true;
                    }
                }

                StagingBufferAllocation pooled_allocation;
                if (!has_active_permanent_buffer)
                {
                    if (GetPooledAllocation(size, alignment, type, completed_timeline_value, true, false, pooled_allocation))
                    {
                        return pooled_allocation;
                    }
                }

                if (GetPooledAllocation(size, alignment, type, completed_timeline_value, false, has_active_permanent_buffer, pooled_allocation))
                {
                    return pooled_allocation;
                }

                std::uint64_t buffer_size = std::max(StagingBuffer::GetAlignedSize(0, size, alignment), OverflowStagingBufferSize);
                active_staging_buffers.emplace_back(
                    PooledStagingBuffer{
                        .m_StagingBuffer = StagingBuffer(m_Device, m_Allocator, buffer_size),
                        });

                return active_staging_buffers.back().m_StagingBuffer.Reserve(size, alignment);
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

        void Retire(StagingBufferTimeline type, std::uint64_t timeline_value) noexcept
        {
            std::lock_guard _(m_Mutex);

            Vector<PooledStagingBuffer> & active_staging_buffers = GetActiveStagingBuffers(type);
            Vector<PooledStagingBuffer> & pooled_staging_buffers = GetPooledStagingBuffers(type);

            std::chrono::time_point<std::chrono::steady_clock> now = std::chrono::steady_clock::now();

            for (PooledStagingBuffer & buffer : active_staging_buffers)
            {
                buffer.m_StagingBuffer.Reset();
                buffer.m_TimelineValue = timeline_value;
                buffer.m_LastUsageTime = now;

                pooled_staging_buffers.emplace_back(std::move(buffer));
            }

            active_staging_buffers.clear();
        }

        void Trim(StagingBufferTimeline type, std::uint64_t completed_timeline_value) noexcept
        {
            std::lock_guard _(m_Mutex);

            Vector<PooledStagingBuffer> & pooled_staging_buffers = GetPooledStagingBuffers(type);

            std::chrono::time_point<std::chrono::steady_clock> now = std::chrono::steady_clock::now();

            auto removed = std::ranges::remove_if(pooled_staging_buffers,
              [&](const PooledStagingBuffer & buffer)
              {
                  // Prevent massive hitches from releasing buffers that might be in use
                  if (buffer.m_TimelineValue > completed_timeline_value)
                  {
                      return false;
                  }

                  return !buffer.m_Permanent && now >= buffer.m_LastUsageTime + OverflowStagingBufferTimeToLive;
              });

            pooled_staging_buffers.erase(removed.begin(), removed.end());
        }

    private:

        bool GetPooledAllocation(std::size_t size, std::uint64_t alignment, StagingBufferTimeline type,
            std::uint64_t completed_timeline_value, bool require_permanent, bool has_active_permanent_buffer,
            StagingBufferAllocation & out_allocation) noexcept
        {
            Vector<PooledStagingBuffer> & active_staging_buffers = GetActiveStagingBuffers(type);
            Vector<PooledStagingBuffer> & pooled_staging_buffers = GetPooledStagingBuffers(type);

            for (auto itr = pooled_staging_buffers.begin(); itr != pooled_staging_buffers.end(); ++itr)
            {
                PooledStagingBuffer & buffer = *itr;
                if (buffer.m_TimelineValue <= completed_timeline_value &&
                    buffer.m_StagingBuffer.CanFitAllocation(size, alignment) &&
                    (!has_active_permanent_buffer || !buffer.m_Permanent) &&
                    (!require_permanent || buffer.m_Permanent))
                {
                    out_allocation = buffer.m_StagingBuffer.Reserve(size, alignment);
                    active_staging_buffers.emplace_back(std::move(buffer));

                    if ((itr + 1) != pooled_staging_buffers.end())
                    {
                        buffer = std::move(pooled_staging_buffers.back());
                    }

                    pooled_staging_buffers.pop_back();
                    return true;
                }
            }

            return false;
        }

        Vector<PooledStagingBuffer> & GetActiveStagingBuffers(StagingBufferTimeline type) noexcept
        {
            return m_ActiveStagingBuffers[static_cast<std::size_t>(type)];
        }

        Vector<PooledStagingBuffer> & GetPooledStagingBuffers(StagingBufferTimeline type) noexcept
        {
            return m_PooledStagingBuffers[static_cast<std::size_t>(type)];
        }

    private:

        vk::Device m_Device;
        vma::Allocator m_Allocator;

        Mutex m_Mutex;

        static constexpr std::size_t NumTimelineTypes = std::meta::enumerators_of(^^StagingBufferTimeline).size();

        std::array<Vector<PooledStagingBuffer>, NumTimelineTypes> m_ActiveStagingBuffers;
        std::array<Vector<PooledStagingBuffer>, NumTimelineTypes> m_PooledStagingBuffers;
    };

}