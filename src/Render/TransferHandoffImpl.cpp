module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>

module YT:TransferHandoffImpl;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :GPUTimeline;
import :ImageBuffer;
import :TransferWork;
import :TransferHandoff;

namespace YT
{
    TransferHandoff::TransferHandoff(bool use_ownership_transfer) noexcept
        : m_UseOwnershipTransfer(use_ownership_transfer)
    {
    }

    void TransferHandoff::BeginImageHandoff(ImageBuffer & image, std::uint64_t transfer_value, TransferWork & transfer_work)
    {
        Optional<vk::ImageMemoryBarrier2> acquire_barrier;

        if (m_UseOwnershipTransfer)
        {
            ImageBuffer::OwnerTransitionInfo transition_info =
                image.TransitionToOwner(ImageOwner::Graphics, ImageOwner::Transfer);

            contract_assert(transition_info.m_ReleaseBarrier.has_value());
            contract_assert(transition_info.m_AcquireBarrier.has_value());

            transfer_work.AddPostTransferBarrier(transition_info.m_ReleaseBarrier.value());
            acquire_barrier = transition_info.m_AcquireBarrier;
        }
        else
        {
            transfer_work.AddPostTransferBarrier(image.TransitionToLayout(ImageLayout::ShaderRead));
        }

        GPUQueueBlockGuard block_guard = image.GetUsageRecord().CreateBlockGuard(GPUQueueType::Transfer);

        const std::scoped_lock lock(m_Mutex);
        m_Entries.Emplace(transfer_value, Entry
        {
            .m_AcquireBarrier = acquire_barrier,
            .m_BlockGuard = std::move(block_guard),
        });
    }

    void TransferHandoff::BeginBufferHandoff(GPUUsageRecord & usage_record, std::uint64_t transfer_value)
    {
        GPUQueueBlockGuard block_guard = usage_record.CreateBlockGuard(GPUQueueType::Transfer);

        const std::scoped_lock lock(m_Mutex);
        m_Entries.Emplace(transfer_value, Entry
        {
            .m_AcquireBarrier = {},
            .m_BlockGuard = std::move(block_guard),
        });
    }

    void TransferHandoff::CompleteHandoffs(std::uint64_t completed_transfer_value, TransferWork & graphics_work)
    {
        const std::scoped_lock lock(m_Mutex);
        m_Entries.DrainCompleted(completed_transfer_value, [&](std::uint64_t transfer_value, Entry & entry)
        {
            if (entry.m_AcquireBarrier)
            {
                graphics_work.AddPostTransferBarrier(entry.m_AcquireBarrier.value());
            }

            graphics_work.WaitForTransferValue(transfer_value);
            entry.m_BlockGuard.SetCompletionValue(transfer_value);
        });
    }

    bool TransferHandoff::IsEmpty() const noexcept
    {
        const std::scoped_lock lock(m_Mutex);
        return m_Entries.IsEmpty();
    }
}
