
export module YT:MainThreadQueue;

import std;

import :Types;
import :MultiProducerSingleConsumer;

namespace YT
{
    export class MainThreadQueue
    {
    public:
        MainThreadQueue() = default;

        void PushWork(Function<void()> && work) noexcept;
        int TryExecuteWork() noexcept;

        [[nodiscard]] bool IsEmpty() const noexcept;
        [[nodiscard]] std::atomic_uint32_t & GetWakeWord() noexcept;

        void SetWaiting(bool is_waiting) noexcept;
        void WakeWaiter() noexcept;

    private:

        MultiProducerSingleConsumer<Function<void()>, 2048> m_Queue;

        struct alignas(CacheLineSize) WakeInfo
        {
            std::atomic_uint32_t m_WakeWord = 0;
        };

        WakeInfo m_WakeInfo;
        std::atomic_bool m_Waiting = false;
    };
}
