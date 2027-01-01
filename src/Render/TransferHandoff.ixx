module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>

module YT:TransferHandoff;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :GPUTimeline;
import :ImageBuffer;
import :TimelineQueue;
import :TransferWork;

namespace YT
{
    class TransferHandoff
    {
    public:
        explicit TransferHandoff(bool use_ownership_transfer) noexcept;
        TransferHandoff(const TransferHandoff &) = delete;
        TransferHandoff(TransferHandoff &&) = delete;
        TransferHandoff & operator=(const TransferHandoff &) = delete;
        TransferHandoff & operator=(TransferHandoff &&) = delete;
        ~TransferHandoff() = default;

        void BeginImageHandoff(ImageBuffer & image, std::uint64_t transfer_value, TransferWork & transfer_work);
        void BeginBufferHandoff(GPUUsageRecord & usage_record, std::uint64_t transfer_value);

        void CompleteHandoffs(std::uint64_t completed_transfer_value, TransferWork & graphics_work);

        [[nodiscard]] bool IsEmpty() const noexcept;

    private:
        struct Entry
        {
            Optional<vk::ImageMemoryBarrier2> m_AcquireBarrier;
            GPUQueueBlockGuard m_BlockGuard;
        };

    private:
        mutable Mutex m_Mutex;
        TimelineQueue<Entry> m_Entries;
        bool m_UseOwnershipTransfer = false;
    };
}
