module YT:CoroGateImpl;

import std;

import :Types;
import :Coroutine;
import :CoroGate;

namespace YT
{
    CoroGate::~CoroGate()
    {
        contract_assert(HasNoPendingWaiters() && "CoroGate destroyed with pending waiters");
    }

    bool CoroGate::IsTriggered() const noexcept
    {
        return m_WaiterHead.load(std::memory_order_acquire) == TriggeredSentinel();
    }

    void CoroGate::Trigger() noexcept
    {
        CoroGateWait * coro_wait = m_WaiterHead.exchange(TriggeredSentinel(), std::memory_order_acq_rel);

        if (coro_wait == TriggeredSentinel())
        {
            return;
        }

        while (coro_wait != nullptr)
        {
            CoroGateWait * next_wait = coro_wait->m_Next;
            (*coro_wait->m_Coro)->EnqueueCoroutineResume();
            coro_wait = next_wait;
        }
    }

    bool CoroGate::TryEnqueueWaiter(CoroGateWait * coro_wait) noexcept
    {
        while (true)
        {
            CoroGateWait * waiter_head = m_WaiterHead.load(std::memory_order_acquire);

            if (waiter_head == TriggeredSentinel())
            {
                return false;
            }

            coro_wait->m_Next = waiter_head;
            if (m_WaiterHead.compare_exchange_weak(coro_wait->m_Next, coro_wait, std::memory_order_acq_rel))
            {
                break;
            }
        }

        return true;
    }

    bool CoroGate::HasNoPendingWaiters() const noexcept
    {
        CoroGateWait * wait_head = m_WaiterHead.load(std::memory_order_acquire);
        return wait_head == nullptr || wait_head == TriggeredSentinel();
    }

    CoroGateWait::CoroGateWait(CoroGate & gate) noexcept
        : m_Gate(&gate)
    {}

    bool CoroGateWait::await_ready() const noexcept
    {
        return m_Gate->IsTriggered();
    }
}
