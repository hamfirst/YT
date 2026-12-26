export module YT:PresentTracker;

import std;
import vulkan;

import :Types;

namespace YT
{
    class PresentTracker
    {
    public:
        PresentTracker() = delete;
        PresentTracker(vk::Device device, std::size_t num_slots)
        {
            vk::FenceCreateInfo fence_create_info;
            fence_create_info.flags = vk::FenceCreateFlagBits::eSignaled;
            for (std::size_t index = 0; index < num_slots; ++index)
            {
                m_Fences.emplace_back(device.createFenceUnique(fence_create_info));
                m_PresentSlotIds.emplace_back(0);
            }
        }

        PresentTracker(const PresentTracker &) = delete;
        PresentTracker(PresentTracker &&) = delete;
        PresentTracker & operator=(const PresentTracker &) = delete;
        PresentTracker & operator=(PresentTracker &&) = delete;

        [[nodiscard]] std::uint64_t GetNextPresentId() const noexcept
        {
            return m_NextPresentId;
        }

        [[nodiscard]] std::uint64_t GetNextPresentSlotIndex() const noexcept
        {
            return m_NextPresentId % m_Fences.size();
        }

        [[nodiscard]] std::uint64_t GetCurrentPresentId() const noexcept
        {
            return m_NextPresentId - 1;
        }

        [[nodiscard]] std::uint64_t GetCompletePresentId() const noexcept
        {
            return m_CompletedPresentId;
        }

        void Update(vk::Device device, std::uint64_t frame) noexcept
        {
            if (m_LastUpdateFrame == frame)
            {
                return;
            }

            m_LastUpdateFrame = frame;

            std::uint64_t oldest_pending = std::numeric_limits<std::uint64_t>::max();
            for (std::size_t slot = 0; slot < m_PresentSlotIds.size(); ++slot)
            {
                if (m_PresentSlotIds[slot] == 0)
                {
                    continue;
                }

                try
                {
                    if (device.getFenceStatus(m_Fences[slot].get()) != vk::Result::eSuccess)
                    {
                        oldest_pending = std::min(m_PresentSlotIds[slot], oldest_pending);
                    }
                    else
                    {
                        m_PresentSlotIds[slot] = 0;
                    }
                }
                catch (...)
                {
                    FatalPrint("Get fence failed");
                    m_PresentSlotIds[slot] = 0;
                }
            }

            if (oldest_pending < std::numeric_limits<std::uint64_t>::max())
            {
                m_CompletedPresentId = oldest_pending - 1;
            }
            else
            {
                m_CompletedPresentId = m_NextPresentId - 1;
            }
        }

        [[nodiscard]] bool IsNextFrameReady(vk::Device device) noexcept
        {
            std::uint64_t slot = m_NextPresentId % m_Fences.size();
            vk::Fence fence = m_Fences[slot].get();

            try
            {
                if (device.getFenceStatus(fence) != vk::Result::eSuccess)
                {
                    return false;
                }
            }
            catch (...)
            {
                FatalPrint("Get fence failed");
                return false;
            }

            return true;
        }

        [[nodiscard]] MaybeInvalid<vk::Fence> BeginPresent(vk::Device device) noexcept
        {
            std::uint64_t slot = m_NextPresentId % m_Fences.size();
            vk::Fence fence = m_Fences[slot].get();

            try
            {
                if (device.getFenceStatus(fence) != vk::Result::eSuccess)
                {
                    FatalPrint("Fence not signaled");
                    return {};
                }

                if (device.resetFences(1, &fence) != vk::Result::eSuccess)
                {
                    FatalPrint("Fence not reset");
                    return {};
                }
            }
            catch (...)
            {
                FatalPrint("Get fence failed");
                return {};
            }

            m_PresentSlotIds[slot] = m_NextPresentId;
            m_NextPresentId++;

            return fence;
        }

        void CancelPresent(vk::Queue queue) noexcept
        {
            const std::size_t slot = (m_NextPresentId - 1) % m_Fences.size();
            try
            {
                // A submission with no command buffers signals the fence once the queue reaches it
                (void)queue.submit2(0, nullptr, m_Fences[slot].get());
            }
            catch (...)
            {
                FatalPrint("Failed to cancel present");
            }
        }

        void HandlePresentFailure(vk::Device device, vk::Queue queue) noexcept
        {
            const std::size_t slot = (m_NextPresentId - 1) % m_Fences.size();
            try
            {
                device.waitIdle();
                if (device.getFenceStatus(m_Fences[slot].get()) != vk::Result::eSuccess)
                {
                    (void)queue.submit2(0, nullptr, m_Fences[slot].get());
                }
            }
            catch (...)
            {
                FatalPrint("Failed to reset fence after present failure");
                m_PresentSlotIds[slot] = 0;
            }
        }

        void WaitAll(vk::Device device, std::uint64_t timeout_ns) noexcept
        {
            Vector<vk::Fence> pending;
            for (std::size_t slot = 0; slot < m_PresentSlotIds.size(); ++slot)
            {
                if (m_PresentSlotIds[slot] != 0)
                {
                    pending.push_back(m_Fences[slot].get());
                    m_PresentSlotIds[slot] = 0;
                }
            }

            if (!pending.empty())
            {
                try
                {
                    if (device.waitForFences(pending, true, timeout_ns) != vk::Result::eSuccess)
                    {
                        FatalPrint("Present fences did not signal during cleanup");
                    }
                }
                catch (...)
                {
                    FatalPrint("Error waiting fences");
                }
            }

            m_CompletedPresentId = m_NextPresentId - 1;
        }


    private:

        Vector<vk::UniqueFence> m_Fences;
        Vector<std::uint64_t> m_PresentSlotIds;
        std::uint64_t m_NextPresentId = 1;
        std::uint64_t m_CompletedPresentId = 0;
        std::uint64_t m_LastUpdateFrame = std::numeric_limits<std::uint64_t>::max();
    };
}
