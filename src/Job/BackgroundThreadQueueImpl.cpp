
module YT:BackgroundThreadQueueImpl;

import std;

import :Types;
import :JobTypes;
import :BackgroundThreadQueue;
import :BackgroundTaskManager;

namespace YT
{
    BackgroundThreadQueue::BackgroundThreadQueue(ThreadContextType thread_context_type)
        : m_ThreadContextType(thread_context_type)
    {

    }

    void BackgroundThreadQueue::PushWork(Function<void()> && work) noexcept
    {
        while (!m_Queue.TryEnqueue(std::move(work)))
        {
            std::this_thread::yield();
        }

        if (m_ThreadContextType != ThreadContextType::Main &&
            m_ThreadContextType != ThreadContextType::Job &&
            m_ThreadContextType != ThreadContextType::FileMapper)
        {
            g_BackgroundTaskManager->SignalWork();
        }
    }

    int BackgroundThreadQueue::TryExecuteWork() noexcept
    {
        int work_completed = 0;
        if (m_Mutex.try_lock())
        {
            Function<void()> work;
            while (m_Queue.TryDequeue(work))
            {
                work_completed++;
                work();
            }

            m_Mutex.unlock();
        }

        return work_completed;
    }

    ThreadContextType BackgroundThreadQueue::GetThreadContextType() const noexcept
    {
        return m_ThreadContextType;
    }
}
