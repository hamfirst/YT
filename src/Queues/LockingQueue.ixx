
export module YT:LockingQueue;

import std;
import :Types;

namespace YT
{
    template<typename T>
    class LockingQueue
    {
    public:
        LockingQueue() = default;
        LockingQueue(const LockingQueue &) = default;
        LockingQueue(LockingQueue &&) = default;
        LockingQueue& operator=(const LockingQueue &) = default;
        LockingQueue& operator=(LockingQueue &&) = default;
        ~LockingQueue() = default;

        template <typename ... Args>
        bool TryEnqueue(Args &&... args)
        {
            std::scoped_lock lock(m_Mutex);
            m_Queue.emplace(std::forward<Args>(args)...);
            return true;
        }

        bool TryDequeue(T & out)
        {
            std::scoped_lock lock(m_Mutex);
            if (m_Queue.empty())
            {
                return false;
            }
            out = std::move(m_Queue.pop());
            return true;
        }

        [[nodiscard]] bool IsEmpty() const
        {
            std::scoped_lock lock(m_Mutex);
            return m_Queue.empty();
        }

    private:
        Mutex m_Mutex;
        std::queue<T> m_Queue;
    };
}