
module YT:RateLimiter;

import std;

import :Types;

namespace YT
{
    class RateLimiter
    {
    public:
        explicit RateLimiter(double bandwidth_per_second, double max_time_between_snapshots = 0.05) noexcept
            : m_BandwidthPerSecond(bandwidth_per_second)
        {
            contract_assert(m_BandwidthPerSecond > 0.0);
            contract_assert(max_time_between_snapshots > 0.0);

            std::chrono::steady_clock::duration allowance =
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(max_time_between_snapshots));

            m_MaxAllowance = std::chrono::duration<double>(allowance).count() * m_BandwidthPerSecond;
        }

        RateLimiter(const RateLimiter &) noexcept = default;
        RateLimiter(RateLimiter &&) noexcept = default;
        RateLimiter & operator= (const RateLimiter &) noexcept = default;
        RateLimiter & operator= (RateLimiter &&) noexcept = default;
        ~RateLimiter() noexcept = default;

        void Snapshot(std::chrono::steady_clock::time_point now) noexcept
        {
            if (m_LastTimePoint == std::chrono::steady_clock::time_point{})
            {
                m_LastTimePoint = now;
                m_BandwidthAvailable = m_MaxAllowance;
                return;
            }

            double time_passed = std::chrono::duration<double>(now - m_LastTimePoint).count();
            m_BandwidthAvailable += time_passed * m_BandwidthPerSecond;

            m_LastTimePoint = now;
        }

        void Snapshot() noexcept
        {
            Snapshot(std::chrono::steady_clock::now());
        }

        [[nodiscard]] bool HasBandwidth(double bandwidth_requested) const noexcept
        {
            contract_assert(bandwidth_requested > 0);
            return bandwidth_requested <= m_BandwidthAvailable;
        }

        // Returns the fraction of bandwidth requested (0.0 - 1.0)
        double AllocateBandwidth(double bandwidth_requested) noexcept
        {
            contract_assert(bandwidth_requested > 0);
            if (bandwidth_requested <= m_BandwidthAvailable)
            {
                m_BandwidthAvailable -= bandwidth_requested;
                return 1.0;
            }

            double pct = m_BandwidthAvailable / bandwidth_requested;
            m_BandwidthAvailable = 0;
            return pct;
        }

        void ExpireCredits() noexcept
        {
            m_BandwidthAvailable = std::min(m_BandwidthAvailable, m_MaxAllowance);
        }

    private:
        double m_BandwidthPerSecond = 0.0;
        double m_BandwidthAvailable = 0.0;
        double m_MaxAllowance = 0.0;
        std::chrono::steady_clock::time_point m_LastTimePoint = {};

    };
}