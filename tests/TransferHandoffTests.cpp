module;

#include <gtest/gtest.h>
#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>

module YT:TransferHandoffTests;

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
    namespace TransferHandoffTestDetail
    {
        constexpr std::uint32_t TestGraphicsQueueFamily = 0;
        constexpr std::uint32_t TestTransferQueueFamily = 1;

        class TransferHandoffTest : public ::testing::Test
        {
        protected:
            void SetUp() override
            {
                m_SavedGraphicsQueueIndex = GGraphicsQueueIndex;
                m_SavedTransferQueueIndex = GTransferQueueIndex;
                GGraphicsQueueIndex = TestGraphicsQueueFamily;
                GTransferQueueIndex = TestTransferQueueFamily;
            }

            void TearDown() override
            {
                GGraphicsQueueIndex = m_SavedGraphicsQueueIndex;
                GTransferQueueIndex = m_SavedTransferQueueIndex;
            }

            [[nodiscard]] UniquePtr<ImageBuffer> CreateImageReadyForCopy()
            {
                UniquePtr<ImageBuffer> image = MakeUnique<ImageBuffer>(m_Device, m_Allocator);
                static_cast<void>(image->TransitionToLayout(ImageLayout::TransferDest));
                return image;
            }

            vk::UniqueDevice m_Device;
            vma::UniqueAllocator m_Allocator;

        private:
            std::uint32_t m_SavedGraphicsQueueIndex = 0;
            std::uint32_t m_SavedTransferQueueIndex = 0;
        };
    }

    using namespace TransferHandoffTestDetail;

    TEST_F(TransferHandoffTest, NewHandoffIsEmpty)
    {
        TransferHandoff handoff(true);

        EXPECT_TRUE(handoff.IsEmpty());
    }

    TEST_F(TransferHandoffTest, CompleteOnEmptyHandoffAddsNothing)
    {
        TransferHandoff handoff(true);
        TransferWork graphics_work;

        handoff.CompleteHandoffs(100, graphics_work);

        EXPECT_TRUE(graphics_work.IsEmpty());
        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 0u);
    }

    TEST_F(TransferHandoffTest, OwnershipTransferImageAddsReleaseBarrierToTransferWork)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(true);
        TransferWork transfer_work;

        handoff.BeginImageHandoff(*image, 5, transfer_work);

        ASSERT_EQ(transfer_work.GetPostTransferImageBarriers().size(), 1u);
        const vk::ImageMemoryBarrier2 & release_barrier = transfer_work.GetPostTransferImageBarriers()[0];

        EXPECT_EQ(release_barrier.srcQueueFamilyIndex, TestTransferQueueFamily);
        EXPECT_EQ(release_barrier.dstQueueFamilyIndex, TestGraphicsQueueFamily);
        EXPECT_TRUE(release_barrier.oldLayout == vk::ImageLayout::eTransferDstOptimal);
        EXPECT_TRUE(release_barrier.newLayout == vk::ImageLayout::eShaderReadOnlyOptimal);
        EXPECT_TRUE(release_barrier.srcStageMask == vk::PipelineStageFlagBits2::eCopy);
        EXPECT_TRUE(release_barrier.srcAccessMask == vk::AccessFlagBits2::eTransferWrite);
        EXPECT_TRUE(release_barrier.dstStageMask == vk::PipelineStageFlagBits2::eNone);
        EXPECT_TRUE(release_barrier.dstAccessMask == vk::AccessFlagBits2::eNone);

        EXPECT_TRUE(transfer_work.GetPreTransferImageBarriers().empty());
        EXPECT_TRUE(transfer_work.GetBufferMemoryBarriers().empty());
        EXPECT_FALSE(handoff.IsEmpty());
    }

    TEST_F(TransferHandoffTest, OwnershipTransferImageBlocksTransferQueueUntilComplete)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(true);
        TransferWork transfer_work;

        handoff.BeginImageHandoff(*image, 5, transfer_work);

        EXPECT_TRUE(image->GetUsageRecord().IsQueueBlocked(GPUQueueType::Transfer));
        EXPECT_FALSE(image->GetUsageRecord().IsQueueBlocked(GPUQueueType::Graphics));
        EXPECT_TRUE(image->GetUsageRecord().IsAnyQueueBlocked());
    }

    TEST_F(TransferHandoffTest, CompleteBeforeTransferValueLeavesImageBlocked)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(true);
        TransferWork transfer_work;
        handoff.BeginImageHandoff(*image, 5, transfer_work);

        TransferWork graphics_work;
        handoff.CompleteHandoffs(4, graphics_work);

        EXPECT_TRUE(graphics_work.IsEmpty());
        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 0u);
        EXPECT_TRUE(image->GetUsageRecord().IsQueueBlocked(GPUQueueType::Transfer));
        EXPECT_FALSE(handoff.IsEmpty());
    }

    TEST_F(TransferHandoffTest, OwnershipTransferCompleteAddsAcquireBarrierAndWait)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(true);
        TransferWork transfer_work;
        handoff.BeginImageHandoff(*image, 5, transfer_work);

        TransferWork graphics_work;
        handoff.CompleteHandoffs(5, graphics_work);

        ASSERT_EQ(graphics_work.GetPostTransferImageBarriers().size(), 1u);
        const vk::ImageMemoryBarrier2 & acquire_barrier = graphics_work.GetPostTransferImageBarriers()[0];

        EXPECT_EQ(acquire_barrier.srcQueueFamilyIndex, TestTransferQueueFamily);
        EXPECT_EQ(acquire_barrier.dstQueueFamilyIndex, TestGraphicsQueueFamily);
        EXPECT_TRUE(acquire_barrier.oldLayout == vk::ImageLayout::eTransferDstOptimal);
        EXPECT_TRUE(acquire_barrier.newLayout == vk::ImageLayout::eShaderReadOnlyOptimal);
        EXPECT_TRUE(acquire_barrier.srcStageMask == vk::PipelineStageFlagBits2::eNone);
        EXPECT_TRUE(acquire_barrier.srcAccessMask == vk::AccessFlagBits2::eNone);
        EXPECT_TRUE(acquire_barrier.dstStageMask == vk::PipelineStageFlagBits2::eFragmentShader);
        EXPECT_TRUE(acquire_barrier.dstAccessMask == vk::AccessFlagBits2::eShaderRead);

        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 5u);
        EXPECT_TRUE(graphics_work.GetPreTransferImageBarriers().empty());
        EXPECT_TRUE(handoff.IsEmpty());
    }

    TEST_F(TransferHandoffTest, CompletePublishesTransferValueAndUnblocks)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(true);
        TransferWork transfer_work;
        handoff.BeginImageHandoff(*image, 5, transfer_work);

        TransferWork graphics_work;
        handoff.CompleteHandoffs(9, graphics_work);

        EXPECT_FALSE(image->GetUsageRecord().IsAnyQueueBlocked());
        EXPECT_EQ(image->GetUsageRecord().GetQueueTimelineValue(GPUQueueType::Transfer), 5u);
        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 5u);
    }

    TEST_F(TransferHandoffTest, NoOwnershipTransferAddsLayoutTransitionToTransferWork)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(false);
        TransferWork transfer_work;

        handoff.BeginImageHandoff(*image, 3, transfer_work);

        ASSERT_EQ(transfer_work.GetPostTransferImageBarriers().size(), 1u);
        const vk::ImageMemoryBarrier2 & barrier = transfer_work.GetPostTransferImageBarriers()[0];

        EXPECT_EQ(barrier.srcQueueFamilyIndex, vk::QueueFamilyIgnored);
        EXPECT_EQ(barrier.dstQueueFamilyIndex, vk::QueueFamilyIgnored);
        EXPECT_TRUE(barrier.oldLayout == vk::ImageLayout::eTransferDstOptimal);
        EXPECT_TRUE(barrier.newLayout == vk::ImageLayout::eShaderReadOnlyOptimal);
        EXPECT_TRUE(barrier.srcStageMask == vk::PipelineStageFlagBits2::eCopy);
        EXPECT_TRUE(barrier.dstStageMask == vk::PipelineStageFlagBits2::eFragmentShader);

        EXPECT_TRUE(image->GetUsageRecord().IsQueueBlocked(GPUQueueType::Transfer));
    }

    TEST_F(TransferHandoffTest, NoOwnershipTransferCompleteAddsOnlyWait)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(false);
        TransferWork transfer_work;
        handoff.BeginImageHandoff(*image, 3, transfer_work);

        TransferWork graphics_work;
        handoff.CompleteHandoffs(3, graphics_work);

        EXPECT_FALSE(graphics_work.IsEmpty());
        EXPECT_TRUE(graphics_work.GetPostTransferImageBarriers().empty());
        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 3u);
        EXPECT_FALSE(image->GetUsageRecord().IsAnyQueueBlocked());
        EXPECT_EQ(image->GetUsageRecord().GetQueueTimelineValue(GPUQueueType::Transfer), 3u);
    }

    TEST_F(TransferHandoffTest, BufferHandoffBlocksThenPublishesWithoutBarriers)
    {
        GPUUsageRecord usage_record;
        TransferHandoff handoff(true);

        handoff.BeginBufferHandoff(usage_record, 7);

        EXPECT_TRUE(usage_record.IsQueueBlocked(GPUQueueType::Transfer));

        TransferWork graphics_work;
        handoff.CompleteHandoffs(7, graphics_work);

        EXPECT_FALSE(graphics_work.IsEmpty());
        EXPECT_TRUE(graphics_work.GetPostTransferImageBarriers().empty());
        EXPECT_TRUE(graphics_work.GetBufferMemoryBarriers().empty());
        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 7u);
        EXPECT_FALSE(usage_record.IsAnyQueueBlocked());
        EXPECT_EQ(usage_record.GetQueueTimelineValue(GPUQueueType::Transfer), 7u);
    }

    TEST_F(TransferHandoffTest, PartialCompletionDrainsOnlyCompletedValues)
    {
        GPUUsageRecord first_record;
        GPUUsageRecord second_record;
        GPUUsageRecord third_record;
        TransferHandoff handoff(false);

        handoff.BeginBufferHandoff(first_record, 2);
        handoff.BeginBufferHandoff(second_record, 4);
        handoff.BeginBufferHandoff(third_record, 6);

        TransferWork first_graphics_work;
        handoff.CompleteHandoffs(4, first_graphics_work);

        EXPECT_EQ(first_graphics_work.GetTransferWaitValue(), 4u);
        EXPECT_FALSE(first_record.IsAnyQueueBlocked());
        EXPECT_FALSE(second_record.IsAnyQueueBlocked());
        EXPECT_TRUE(third_record.IsQueueBlocked(GPUQueueType::Transfer));
        EXPECT_FALSE(handoff.IsEmpty());

        TransferWork second_graphics_work;
        handoff.CompleteHandoffs(10, second_graphics_work);

        EXPECT_EQ(second_graphics_work.GetTransferWaitValue(), 6u);
        EXPECT_FALSE(third_record.IsAnyQueueBlocked());
        EXPECT_EQ(third_record.GetQueueTimelineValue(GPUQueueType::Transfer), 6u);
        EXPECT_TRUE(handoff.IsEmpty());
    }

    TEST_F(TransferHandoffTest, MultipleImagesAtSameValueAllGetAcquireBarriers)
    {
        UniquePtr<ImageBuffer> first_image = CreateImageReadyForCopy();
        UniquePtr<ImageBuffer> second_image = CreateImageReadyForCopy();
        TransferHandoff handoff(true);
        TransferWork transfer_work;

        handoff.BeginImageHandoff(*first_image, 8, transfer_work);
        handoff.BeginImageHandoff(*second_image, 8, transfer_work);

        EXPECT_EQ(transfer_work.GetPostTransferImageBarriers().size(), 2u);

        TransferWork graphics_work;
        handoff.CompleteHandoffs(8, graphics_work);

        EXPECT_EQ(graphics_work.GetPostTransferImageBarriers().size(), 2u);
        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 8u);
        EXPECT_FALSE(first_image->GetUsageRecord().IsAnyQueueBlocked());
        EXPECT_FALSE(second_image->GetUsageRecord().IsAnyQueueBlocked());
    }

    TEST_F(TransferHandoffTest, MixedImageAndBufferHandoffs)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        GPUUsageRecord buffer_record;
        TransferHandoff handoff(true);
        TransferWork transfer_work;

        handoff.BeginImageHandoff(*image, 4, transfer_work);
        handoff.BeginBufferHandoff(buffer_record, 4);

        TransferWork graphics_work;
        handoff.CompleteHandoffs(4, graphics_work);

        EXPECT_EQ(graphics_work.GetPostTransferImageBarriers().size(), 1u);
        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 4u);
        EXPECT_FALSE(image->GetUsageRecord().IsAnyQueueBlocked());
        EXPECT_FALSE(buffer_record.IsAnyQueueBlocked());
    }

    TEST_F(TransferHandoffTest, GraphicsRequestGuardKeepsResourceBlockedAfterHandoff)
    {
        GPUUsageRecord usage_record;
        GPUQueueBlockGuard request_guard = usage_record.CreateBlockGuard(GPUQueueType::Graphics);
        TransferHandoff handoff(false);

        handoff.BeginBufferHandoff(usage_record, 2);

        TransferWork graphics_work;
        handoff.CompleteHandoffs(2, graphics_work);

        EXPECT_FALSE(usage_record.IsQueueBlocked(GPUQueueType::Transfer));
        EXPECT_TRUE(usage_record.IsQueueBlocked(GPUQueueType::Graphics));
        EXPECT_TRUE(usage_record.IsAnyQueueBlocked());

        request_guard = GPUQueueBlockGuard{};

        EXPECT_FALSE(usage_record.IsAnyQueueBlocked());
    }

    TEST_F(TransferHandoffTest, CompleteAddsToExistingGraphicsWork)
    {
        UniquePtr<ImageBuffer> image = CreateImageReadyForCopy();
        TransferHandoff handoff(true);
        TransferWork transfer_work;
        handoff.BeginImageHandoff(*image, 5, transfer_work);

        TransferWork graphics_work;
        graphics_work.WaitForTransferValue(9);
        graphics_work.AddBufferMemoryBarrier();

        handoff.CompleteHandoffs(5, graphics_work);

        EXPECT_EQ(graphics_work.GetTransferWaitValue(), 9u);
        EXPECT_EQ(graphics_work.GetPostTransferImageBarriers().size(), 1u);
        EXPECT_EQ(graphics_work.GetBufferMemoryBarriers().size(), 1u);
    }

    TEST_F(TransferHandoffTest, HandoffsFromAnotherThreadAreCompletedOnThisThread)
    {
        constexpr int HandoffCount = 64;
        Vector<GPUUsageRecord> usage_records(HandoffCount);
        TransferHandoff handoff(false);

        std::thread producer([&]
        {
            for (int index = 0; index < HandoffCount; ++index)
            {
                handoff.BeginBufferHandoff(usage_records[index], static_cast<std::uint64_t>(index + 1));
            }
        });

        std::uint64_t highest_wait_value = 0;
        while (highest_wait_value < HandoffCount)
        {
            TransferWork graphics_work;
            handoff.CompleteHandoffs(HandoffCount, graphics_work);
            highest_wait_value = std::max(highest_wait_value, graphics_work.GetTransferWaitValue());
            std::this_thread::yield();
        }

        producer.join();

        EXPECT_TRUE(handoff.IsEmpty());
        for (int index = 0; index < HandoffCount; ++index)
        {
            EXPECT_FALSE(usage_records[index].IsAnyQueueBlocked());
            EXPECT_EQ(usage_records[index].GetQueueTimelineValue(GPUQueueType::Transfer),
                static_cast<std::uint64_t>(index + 1));
        }
    }
}
