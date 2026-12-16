
export module YT:JobTypes;

import std;

import :Types;

namespace YT
{
    export enum class ThreadContextType : std::uint8_t
    {
        Unknown,
        AnyThread,
        Main,
        Job,
        Background,
        FileMapper,
        FreeType,
    };

    export class CoroBase;

    export class JobManager;

    export template <typename PromiseType>
    struct CoroFinalAwaiter;

    export template <typename ReturnType>
    class CoroBundle;

    export class CoroCompletionTracker;
    export class CoroCompletionAwaiter;

    export class CoroCounter;

    export struct alignas(CacheLineSize) JobCompletionTrackingInfo
    {
        static constexpr std::uint32_t WakeMainThreadBit = 0x80000000UL;
        static constexpr std::uint32_t ResumeContinuationBit = 0x40000000UL;
        static constexpr std::uint32_t FlagsMask = WakeMainThreadBit | ResumeContinuationBit;
        static constexpr std::uint32_t CountMask = ~FlagsMask;

        std::uint32_t SetWakeMainThreadBit() noexcept { return m_RemainingJobs.fetch_or(WakeMainThreadBit, std::memory_order_acq_rel); }
        std::uint32_t ClearWakeMainThreadBit() noexcept { return m_RemainingJobs.fetch_and(~WakeMainThreadBit, std::memory_order_relaxed); }

        std::uint32_t SetResumeContinuationBit() noexcept { return m_RemainingJobs.fetch_or(ResumeContinuationBit, std::memory_order_acq_rel); }
        std::uint32_t ClearResumeContinuationBit() noexcept { return m_RemainingJobs.fetch_and(~ResumeContinuationBit, std::memory_order_relaxed); }

        std::atomic_uint32_t m_RemainingJobs = 0;
        CoroBase * m_Continuation = nullptr;
    };

}
