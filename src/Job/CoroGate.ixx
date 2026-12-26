export module YT:CoroGate;

import std;

import :Types;
import :Coroutine;

namespace YT
{
    export class CoroGateWait;

    export class CoroGate final
    {
    public:
        CoroGate() noexcept = default;

        CoroGate(const CoroGate &) = delete;
        CoroGate(CoroGate &&) = delete;
        CoroGate & operator=(const CoroGate &) = delete;
        CoroGate & operator=(CoroGate &&) = delete;

        ~CoroGate();

        [[nodiscard]] bool IsTriggered() const noexcept;

        void Trigger() noexcept;

        bool TryEnqueueWaiter(CoroGateWait * coro_wait) noexcept;

    private:

        [[nodiscard]] bool HasNoPendingWaiters() const noexcept;

        [[nodiscard]] static CoroGateWait * TriggeredSentinel() noexcept
        {
            return reinterpret_cast<CoroGateWait *>(~std::uintptr_t{0});
        }

    private:

        std::atomic<CoroGateWait *> m_WaiterHead = nullptr;
    };

    class CoroGateWait final
    {
    public:
        explicit CoroGateWait(CoroGate & gate) noexcept;

        [[nodiscard]] bool await_ready() const noexcept;

        template <typename PromiseType>
        [[nodiscard]] bool await_suspend(std::coroutine_handle<PromiseType> continuation) noexcept
        {
            contract_assert(continuation.promise().m_Coro != nullptr);
            m_Coro = &continuation.promise().m_Coro;
            return m_Gate->TryEnqueueWaiter(this);
        }

        static void await_resume() noexcept {}

    private:
        friend class CoroGate;

        CoroGate * m_Gate = nullptr;
        CoroBase ** m_Coro = nullptr;
        CoroGateWait * m_Next = nullptr;
    };
}
