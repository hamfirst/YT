
export module YT:WaitableQueue;

import std;

import :WakeSignal;

namespace YT
{
    export template <typename QueueType>
    class WaitableQueue
    {
    public:

        WaitableQueue() = default;
        WaitableQueue(const WaitableQueue &) = delete;
        WaitableQueue(WaitableQueue &&) = delete;
        WaitableQueue & operator=(const WaitableQueue &) = delete;
        WaitableQueue & operator=(WaitableQueue &&) = delete;
        ~WaitableQueue() = default;

        template <typename ... Args>
        [[nodiscard]] bool TryEnqueue(Args &&... args)
        {
            if (m_Queue.TryEnqueue(std::forward<Args>(args)...))
            {
                m_WakeWord.Signal();
                return true;
            }

            return false;
        }

        template <typename ... Args>
        [[nodiscard]] bool TryDequeue(Args &&... args)
        {
            return m_Queue.TryDequeue(std::forward<Args>(args)...);
        }

        void WaitForQueueElements() noexcept
        {
            m_WakeWord.WaitUnless([&]{ return !m_Queue.IsEmpty(); });
        }

        void Shutdown() noexcept
        {
            return m_WakeWord.Shutdown();
        }

        [[nodiscard]] bool IsShutdown() const noexcept
        {
            return m_WakeWord.IsShutdown();
        }

    private:
        QueueType m_Queue;
        WakeSignal m_WakeWord;
    };
}