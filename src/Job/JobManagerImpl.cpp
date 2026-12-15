module YT:JobManagerImpl;

import std;

import :Types;
import :JobManager;
import :Coroutine;
import :WorkerThread;
import :Wait;
import :ThreadHelpers;

namespace YT
{
    thread_local int g_JobThreadID = -1;
    thread_local int g_NextJobID = 0;
    thread_local std::uint32_t g_NextWorkerSearchIndex = 0;

    static CoroBase * const SleepSentinel = reinterpret_cast<CoroBase *>(1);

    static constexpr std::chrono::steady_clock::duration MinSpinBudget = std::chrono::microseconds(5);
    static constexpr std::chrono::steady_clock::duration DefaultSpinBudget = std::chrono::microseconds(20);
    static constexpr std::chrono::steady_clock::duration MaxSpinBudget = std::chrono::microseconds(200);

    bool JobManager::CreateJobManager() noexcept
    {
        if (g_JobManager)
        {
            return true;
        }

        try
        {
            g_JobManager = MakeUnique<JobManager>();
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    JobManager::JobManager()
    {
        for (int i = 0; i < NumJobThreads; ++i)
        {
            for (int j = 0; j < NumJobThreads; ++j)
            {
                m_Blocks[i][j].m_Coroutine = SleepSentinel;
            }

            m_SleepInfo[i].m_SpinBudget = DefaultSpinBudget;

            m_Threads.emplace_back([this, i]{ JobMain(i); });
        }
    }

    JobManager::~JobManager() noexcept
    {
        m_Quit.store(true, std::memory_order_relaxed);

        for (int i = 0; i < NumJobThreads; ++i)
        {
            m_WakeInfo[i].m_WakeCounter.fetch_add(1, std::memory_order_release);
            m_WakeInfo[i].m_WakeCounter.notify_one();
        }

        for (std::thread & thread : m_Threads)
        {
            thread.join();
        }
    }

    void JobManager::PushJob(CoroBase & coro) noexcept
    {
        ThreadContextType current_thread = GetCurrentThreadContext();
        if (current_thread == ThreadContextType::Job)
        {
            contract_assert(g_JobThreadID >= 0);

            JobBlock & block = m_Blocks[g_NextJobID][g_JobThreadID];

            if (CoroBase * existing_coro = block.m_Coroutine.exchange(&coro, std::memory_order_acq_rel))
            {
                if (existing_coro == SleepSentinel)
                {
                    m_WakeInfo[g_NextJobID].m_WakeCounter.fetch_add(1, std::memory_order_release);
                    m_WakeInfo[g_NextJobID].m_WakeCounter.notify_one();
                }
                else
                {
                    existing_coro->Resume();
                }
            }

            g_NextJobID = (g_NextJobID + 1) % NumJobThreads;
        }
        else
        {
            CoroBase * coro_ptr = &coro;
            while (!PushWorkToAnyThread(coro_ptr))
            {
                std::this_thread::yield();
            }
        }
    }

    bool JobManager::ProcessJobList(int thread_id) noexcept
    {
        for (int i = 0; i < NumJobThreads; ++i)
        {
            JobBlock & block = m_Blocks[thread_id][i];

            // First do a load to check if the handle exists
            if (block.m_Coroutine.load(std::memory_order_relaxed))
            {
                if (CoroBase * handle = block.m_Coroutine.exchange(nullptr, std::memory_order_acq_rel))
                {
                    contract_assert(handle != SleepSentinel);
                    handle->Resume();
                    return true;
                }
            }
        }

        return false;
    }

    void JobManager::JobMain(int thread_id) noexcept
    {
        g_JobThreadID = thread_id;
        g_NextJobID = (thread_id + 1) % NumJobThreads;

        MakeThreadLocalCoroutineAllocator();
        SetCurrentThreadContext(ThreadContextType::Job);
        SetCurrentThreadPriority(ThreadPriority::High);
        SetCurrentThreadName(String("YTJob") + std::to_string(thread_id));

        Wait(thread_id, 0);
        Wake(thread_id);

        while (!m_Quit.load(std::memory_order_relaxed))
        {
            if (!ProcessJobList(thread_id))
            {
                if (!IdleWait(thread_id))
                {
                    m_SleepInfo[thread_id].m_SpinBudget = std::min(m_SleepInfo[thread_id].m_SpinBudget * 5 / 4, MaxSpinBudget);
                }
                else
                {
                    m_SleepInfo[thread_id].m_SpinBudget = std::max(m_SleepInfo[thread_id].m_SpinBudget * 7 / 8, MinSpinBudget);
                }
            }
        }
    }

    bool JobManager::IdleWait(int thread_id) noexcept
    {
        std::chrono::steady_clock::time_point spin_deadline = std::chrono::steady_clock::now() + m_SleepInfo[thread_id].m_SpinBudget;

        int pause_count = 1;
        static constexpr int max_pauses = 64;
        while (std::chrono::steady_clock::now() < spin_deadline)
        {
            if (ProcessJobList(thread_id))
            {
                return false;
            }

            pause_count = std::min(pause_count * 2, max_pauses);
            for (int pause = 0; pause < pause_count; ++pause)
            {
                CpuPause();
            }
        }

        return Sleep(thread_id);
    }

    bool JobManager::Sleep(int thread_id) noexcept
    {
        std::uint32_t initial_wake_value = m_WakeInfo[thread_id].m_WakeCounter.load(std::memory_order_acquire);

        if (m_Quit.load(std::memory_order_acquire))
        {
            return false;
        }

        if (!Park(thread_id))
        {
            return false;
        }

        Wait(thread_id, initial_wake_value);
        Wake(thread_id);
        return true;
    }

    bool JobManager::Park(int thread_id) noexcept
    {
        for (int i = 0; i < NumJobThreads; ++i)
        {
            JobBlock & block = m_Blocks[thread_id][i];
            CoroBase * coro = nullptr;
            if (!block.m_Coroutine.compare_exchange_strong(coro, SleepSentinel, std::memory_order_acq_rel))
            {
                Wake(thread_id);
                return false;
            }
        }
        return true;
    }

    void JobManager::Wait(int thread_id, std::uint32_t initial_wake_value) noexcept
    {
        m_WakeInfo[thread_id].m_WakeCounter.wait(initial_wake_value, std::memory_order_acquire);
    }

    void JobManager::Wake(int thread_id) noexcept
    {
        for (int i = 0; i < NumJobThreads; ++i)
        {
            JobBlock & block = m_Blocks[thread_id][i];
            CoroBase * coro = SleepSentinel;
            block.m_Coroutine.compare_exchange_strong(coro, nullptr, std::memory_order_acq_rel);
        }
    }

    bool JobManager::PushWorkToAnyThread(CoroBase * & coro) noexcept
    {
        std::uint32_t offset = g_NextWorkerSearchIndex++;
        for (std::uint32_t j = 0; j < NumJobThreads; ++j)
        {
            for (std::uint32_t k = 0; k < NumJobThreads; ++k)
            {
                std::uint32_t i = (k + offset) % NumJobThreads;

                CoroBase * cur_coro = m_Blocks[i][j].m_Coroutine.load(std::memory_order_relaxed);
                if (!cur_coro || cur_coro == SleepSentinel)
                {
                    cur_coro = m_Blocks[i][j].m_Coroutine.exchange(coro, std::memory_order_acq_rel);

                    if (!cur_coro)
                    {
                        return true;
                    }

                    if (cur_coro == SleepSentinel)
                    {
                        m_WakeInfo[i].m_WakeCounter.fetch_add(1, std::memory_order_release);
                        m_WakeInfo[i].m_WakeCounter.notify_one();
                        return true;
                    }

                    coro = cur_coro;
                }
            }
        }

        return false;
    }
}
