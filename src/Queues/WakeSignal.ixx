
export module YT:WakeSignal;

import std;

namespace YT
{
    class WakeSignal
    {
    public:
        WakeSignal() = default;
        WakeSignal(const WakeSignal &) = delete;
        WakeSignal(WakeSignal &&) = delete;
        WakeSignal& operator=(const WakeSignal &) = delete;
        WakeSignal& operator=(WakeSignal &&) = delete;

        ~WakeSignal() = default;

        void Signal() noexcept
        {
            std::uint32_t prev = m_WakeWord.fetch_add(GenerationStartBit, std::memory_order_release);

            if (prev & SleepBit)
            {
                m_WakeWord.notify_one();
            }
        }

        void Shutdown() noexcept
        {
            std::uint32_t prev = m_WakeWord.fetch_or(ShutdownBit, std::memory_order_release);
            contract_assert((prev & ShutdownBit) == 0);

            if (prev & SleepBit)
            {
                m_WakeWord.notify_one();
            }
        }

        [[nodiscard]] bool IsShutdown() const noexcept
        {
            return (m_WakeWord.load(std::memory_order_acquire) & ShutdownBit) != 0;
        }

        void WaitUnless(std::predicate auto && predicate)
        {
            std::uint32_t seen = m_WakeWord.load(std::memory_order_acquire);
            contract_assert((seen & SleepBit) == 0);
            if (!predicate() || (seen & ShutdownBit))
            {
                return;
            }

            if (!m_WakeWord.compare_exchange_strong(seen, seen | SleepBit, std::memory_order_acq_rel))
            {
                return;
            }

            m_WakeWord.wait(seen);
            m_WakeWord.fetch_and(~SleepBit, std::memory_order_release);
        }

    private:
        static constexpr std::uint32_t SleepBit = (1 << 0);
        static constexpr std::uint32_t ShutdownBit = (1 << 1);
        static constexpr std::uint32_t GenerationStartBit = (1 << 2);

        std::atomic_uint32_t m_WakeWord;
    };
}