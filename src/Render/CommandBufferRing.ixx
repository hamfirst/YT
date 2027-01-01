
export module YT:CommandBufferRing;

import std;
import vulkan;

import :Types;

namespace YT
{
    template <std::size_t RingSize>
    class CommandBufferRing
    {
    public:
        CommandBufferRing(vk::Device device, std::uint32_t queue_index)
            : m_Device(device)
        {
            for (std::size_t i = 0; i != RingSize; ++i)
            {
                vk::CommandPoolCreateInfo pool_info;
                pool_info.flags = vk::CommandPoolCreateFlagBits::eTransient;
                pool_info.queueFamilyIndex = queue_index;

                m_CommandPool[i] = m_Device.createCommandPoolUnique(pool_info);

                vk::CommandBufferAllocateInfo allocate_info;
                allocate_info.commandPool = m_CommandPool[i].get();
                allocate_info.level = vk::CommandBufferLevel::ePrimary;
                allocate_info.commandBufferCount = 1;

                m_CommandBuffers[i] = std::move(m_Device.allocateCommandBuffersUnique(allocate_info).back());
            }
        }

        MaybeInvalid<std::uint64_t> WaitForSemaphore(vk::Semaphore semaphore) noexcept
        {
            vk::SemaphoreWaitInfo wait_info;

            std::array semaphores = { semaphore };
            std::array values = { m_CommandPoolTimelineValue[m_CommandPoolIndex] };

            wait_info.setSemaphores(semaphores);
            wait_info.setValues(values);

            try
            {
                vk::Result result = m_Device.waitSemaphores(wait_info, std::numeric_limits<std::uint64_t>::max());
                if (result != vk::Result::eSuccess)
                {
                    FatalPrint("Failed to wait on semaphore");
                    return std::numeric_limits<std::uint64_t>::max();
                }
            }
            catch (...)
            {
                FatalPrint("Failed to wait on semaphore");
                return std::numeric_limits<std::uint64_t>::max();
            }

            return m_CommandPoolTimelineValue[m_CommandPoolIndex];
        }

        [[nodiscard]] MaybeInvalid<vk::CommandBuffer> GetNextCommandBuffer(std::uint64_t completed_semaphore_value) noexcept
        {
            // If we got an invalid semaphore value, just bail out
            if (completed_semaphore_value == std::numeric_limits<std::uint64_t>::max())
            {
                return nullptr;
            }

            contract_assert(!m_HasAcquiredCommandBuffer);

            try
            {
                contract_assert(completed_semaphore_value >= m_CommandPoolTimelineValue[m_CommandPoolIndex]);
                m_Device.resetCommandPool(m_CommandPool[m_CommandPoolIndex].get());
            }
            catch (...)
            {
                FatalPrint("Could not reset command pool");
                return nullptr;
            }

            m_HasAcquiredCommandBuffer = true;
            return m_CommandBuffers[m_CommandPoolIndex].get();
        }

        void FinalizeSubmit(std::uint64_t timeline_value) noexcept
        {
            if (!m_HasAcquiredCommandBuffer)
            {
                return;
            }

            m_HasAcquiredCommandBuffer = false;
            m_CommandPoolTimelineValue[m_CommandPoolIndex] = timeline_value;
            m_CommandPoolIndex++;
            if (m_CommandPoolIndex >= RingSize)
            {
                m_CommandPoolIndex = 0;
            }
        }

    private:
        vk::Device m_Device;
        std::array<vk::UniqueCommandPool, RingSize> m_CommandPool;
        std::array<vk::UniqueCommandBuffer, RingSize> m_CommandBuffers;
        std::array<std::uint64_t, RingSize>  m_CommandPoolTimelineValue = { 0 };
        std::size_t m_CommandPoolIndex = 0;
        bool m_HasAcquiredCommandBuffer = false;
    };
}