
module YT:InterruptThread;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :WakeSignal;

namespace YT
{
    struct InterruptThreadSemaphoreInfo
    {
        vk::Semaphore m_Semaphore;
        RequiredPtr<WakeSignal> m_WakeSignal;
        MaybeInvalid<std::chrono::steady_clock::duration> m_WakeInterval = {  };
        bool m_StartState = true;
    };

    class InterruptThread
    {
    public:
        static constexpr std::uint64_t ShutdownSentinel = (1ULL << 31) - 1;

        InterruptThread(vk::Device device, Vector<InterruptThreadSemaphoreInfo> && queue_infos)
            : m_Device(device)
            , m_SemaphoreInfos(std::move(queue_infos))
        {
            contract_assert(!m_SemaphoreInfos.empty());

            vk::SemaphoreTypeCreateInfo semaphore_type_create_info;
            semaphore_type_create_info.setSemaphoreType(vk::SemaphoreType::eTimeline);

            vk::SemaphoreCreateInfo semaphore_create_info;
            semaphore_create_info.pNext = &semaphore_type_create_info;

            try
            {
                m_LocalSemaphore = m_Device.createSemaphoreUnique(semaphore_create_info);
            }
            catch (...)
            {
                FatalPrint("Failed to create semaphore");
            }

            m_LastWakeQueueTime = MakeUnique<std::atomic<std::chrono::steady_clock::rep>[]>(m_SemaphoreInfos.size());
            m_EnabledFlags = MakeUnique<std::atomic_bool[]>(m_SemaphoreInfos.size());

            m_WaitSemaphores.reserve(m_SemaphoreInfos.size() + 1);
            m_WaitValues.reserve(m_SemaphoreInfos.size() + 1);

            std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
            for(std::size_t i = 0; i < m_SemaphoreInfos.size(); ++i)
            {
                contract_assert(m_SemaphoreInfos[i].m_Semaphore != nullptr);
                contract_assert(m_SemaphoreInfos[i].m_WakeSignal);

                m_WaitSemaphores.emplace_back(m_SemaphoreInfos[i].m_Semaphore);
                m_WaitValues.emplace_back(GetSemaphoreValue(m_SemaphoreInfos[i].m_Semaphore) + 1);

                m_LastWakeQueueTime[i] = now.time_since_epoch().count();
                m_EnabledFlags[i] = m_SemaphoreInfos[i].m_StartState;
            }

            m_WaitSemaphores.emplace_back(m_LocalSemaphore.get());
            m_WaitValues.emplace_back(1);

            m_Thread = Thread([this] { ThreadMain(); });
        }

        InterruptThread(const InterruptThread & thread) = delete;
        InterruptThread(InterruptThread && thread) = delete;
        InterruptThread & operator = (const InterruptThread & thread) = delete;
        InterruptThread & operator = (InterruptThread && thread) = delete;

        ~InterruptThread()
        {
            vk::SemaphoreSignalInfo semaphore_signal_info;
            semaphore_signal_info.semaphore = m_LocalSemaphore.get();
            semaphore_signal_info.value = ShutdownSentinel;

            try
            {
                m_Device.signalSemaphore(semaphore_signal_info);
            }
            catch (...)
            {
                FatalPrint("Failed to signal semaphore");
            }

            m_Thread.join();
        }

        void SetIntervalEnabled(vk::Semaphore semaphore, bool enable) noexcept
        {
            for(std::size_t i = 0; i < m_SemaphoreInfos.size(); ++i)
            {
                InterruptThreadSemaphoreInfo & info = m_SemaphoreInfos[i];
                if (info.m_Semaphore == semaphore)
                {
                    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
                    m_LastWakeQueueTime[i].fetch_max(now.time_since_epoch().count());

                    bool was_enabled = m_EnabledFlags[i].exchange(enable, std::memory_order_acq_rel);

                    if (!was_enabled && enable)
                    {
                        std::scoped_lock lock(m_PokeMutex);

                        vk::SemaphoreSignalInfo semaphore_signal_info;
                        semaphore_signal_info.semaphore = m_LocalSemaphore.get();
                        semaphore_signal_info.value = m_PokeValue;

                        m_PokeValue++;

                        try
                        {
                            m_Device.signalSemaphore(semaphore_signal_info);
                        }
                        catch (...)
                        {
                            FatalPrint("Failed to signal semaphore");
                        }

                    }
                    return;
                }
            }

            contract_assert(false); // Semaphore not found
        }

    private:

        [[nodiscard]] std::uint64_t GetSemaphoreValue(vk::Semaphore semaphore) const noexcept
        {
            try
            {
                std::uint64_t value = 0;
                vk::Result result = m_Device.getSemaphoreCounterValue(semaphore, &value);

                if (result != vk::Result::eSuccess)
                {
                    FatalPrint("Failed to get semaphore value");
                }

                return value;
            }
            catch (...)
            {
                FatalPrint("Failed to get semaphore value");
            }
        }

        void ThreadMain() noexcept
        {
            while (true)
            {
                // Find which queue wants to wake up next
                std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
                std::chrono::steady_clock::duration best_duration = {};
                int next_wakeup_index = -1;

                for (std::size_t i = 0; i < m_SemaphoreInfos.size(); ++i)
                {
                    if (m_SemaphoreInfos[i].m_WakeInterval > std::chrono::steady_clock::duration(0) &&
                        m_EnabledFlags[i].load(std::memory_order_acquire))
                    {
                        std::chrono::steady_clock::time_point last_wake { std::chrono::steady_clock::duration(m_LastWakeQueueTime[i]) };
                        std::chrono::steady_clock::time_point deadline = last_wake + m_SemaphoreInfos[i].m_WakeInterval;

                        if (deadline <= now)
                        {
                            // Just wake up the thread right now
                            m_LastWakeQueueTime[i].fetch_max(now.time_since_epoch().count());
                            m_SemaphoreInfos[i].m_WakeSignal->Signal();
                            deadline = now + m_SemaphoreInfos[i].m_WakeInterval;
                        }

                        std::chrono::steady_clock::duration wakeup_future = deadline - now;

                        if (next_wakeup_index == -1 || wakeup_future < best_duration)
                        {
                            best_duration = wakeup_future;
                            next_wakeup_index = static_cast<int>(i);
                        }
                    }
                }

                vk::SemaphoreWaitInfo wait_info;
                wait_info.flags = vk::SemaphoreWaitFlagBits::eAny;
                wait_info.setSemaphores(m_WaitSemaphores);
                wait_info.setValues(m_WaitValues);

                try
                {
                    std::uint64_t wait_ns = next_wakeup_index != -1 ? std::chrono::nanoseconds(best_duration).count() :
                        std::numeric_limits<std::uint64_t>::max();
                    vk::Result result = m_Device.waitSemaphores(wait_info, wait_ns);
                    now = std::chrono::steady_clock::now();

                    if (result == vk::Result::eTimeout)
                    {
                        if (next_wakeup_index != -1)
                        {
                            if (m_EnabledFlags[next_wakeup_index].load(std::memory_order_acquire))
                            {
                                m_LastWakeQueueTime[next_wakeup_index].fetch_max(now.time_since_epoch().count());
                                m_SemaphoreInfos[next_wakeup_index].m_WakeSignal->Signal();
                            }
                        }
                    }
                    else if (result == vk::Result::eSuccess)
                    {
                        std::uint64_t local_value = GetSemaphoreValue(m_LocalSemaphore.get());
                        if (local_value == ShutdownSentinel)
                        {
                            return;
                        }

                        m_WaitValues.back() = local_value + 1;

                        // Figure out which semaphores have changed
                        for(std::size_t i = 0; i < m_SemaphoreInfos.size(); ++i)
                        {
                            std::uint64_t value = GetSemaphoreValue(m_SemaphoreInfos[i].m_Semaphore);
                            if (value >= m_WaitValues[i])
                            {
                                m_WaitValues[i] = value + 1;
                                m_LastWakeQueueTime[i].fetch_max(now.time_since_epoch().count());
                                m_SemaphoreInfos[i].m_WakeSignal->Signal();
                            }
                        }

                    }
                    else
                    {
                        FatalPrint("Failed to wait for semaphore");
                    }
                }
                catch (...)
                {
                    FatalPrint("Failed to wait for semaphore");
                }
            }
        }

    private:

        static_assert(std::atomic<std::chrono::steady_clock::rep>::is_always_lock_free);

        Thread m_Thread;
        vk::Device m_Device;
        vk::UniqueSemaphore m_LocalSemaphore;

        Mutex m_PokeMutex;
        std::uint64_t m_PokeValue = 1;

        Vector<InterruptThreadSemaphoreInfo> m_SemaphoreInfos;
        Vector<vk::Semaphore> m_WaitSemaphores;
        Vector<std::uint64_t> m_WaitValues;
        UniquePtr<std::atomic<std::chrono::steady_clock::rep>[]> m_LastWakeQueueTime;
        UniquePtr<std::atomic_bool[]> m_EnabledFlags;
    };
}