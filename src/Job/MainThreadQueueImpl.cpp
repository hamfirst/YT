
module YT:MainThreadQueueImpl;

import std;

import :Types;
import :JobTypes;
import :Coroutine;
import :MainThreadQueue;

namespace YT
{

    void MainThreadQueue::PushWork(Function<void()> && work) noexcept
    {
        while (!m_Queue.TryEnqueue(std::move(work)))
        {
            std::this_thread::yield();
        }

        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (m_Waiting.load(std::memory_order_relaxed))
        {
            WakeWaiter();
        }
    }

    int MainThreadQueue::TryExecuteWork() noexcept
    {
        contract_assert(GetCurrentThreadContext() == ThreadContextType::Main);

        int work_completed = 0;
        Function<void()> work;
        while (m_Queue.TryDequeue(work))
        {
            work_completed++;
            work();
        }

        return work_completed;
    }

    bool MainThreadQueue::IsEmpty() const noexcept
    {
        return m_Queue.IsEmpty();
    }

    std::atomic_uint32_t & MainThreadQueue::GetWakeWord() noexcept
    {
        return m_WakeInfo.m_WakeWord;
    }

    void MainThreadQueue::SetWaiting(bool is_waiting) noexcept
    {
        m_Waiting.store(is_waiting, std::memory_order_relaxed);
    }

    void MainThreadQueue::WakeWaiter() noexcept
    {
        m_WakeInfo.m_WakeWord.fetch_add(1, std::memory_order_release);
        m_WakeInfo.m_WakeWord.notify_one();
    }
}
