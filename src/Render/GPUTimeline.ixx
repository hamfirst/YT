export module YT:GPUTimeline;

import std;

namespace YT
{
    export enum class GPUQueueType : std::uint8_t
    {
        Graphics,
        Transfer,
        Compute,
    };

    constexpr std::size_t NumGPUQueueTypes = std::meta::enumerators_of(^^GPUQueueType).size();

    export class GPUUsageRecord;
    class GPUQueueBlockGuard;

    export class GPUTimePoint
    {
    public:

        [[nodiscard]] bool IsReadyToRelease(const GPUTimePoint& current_time) const noexcept;

        void SetQueueTimelineValue(GPUQueueType type, std::uint64_t value) noexcept;

        [[nodiscard]] std::uint64_t GetQueueTimelineValue(const GPUQueueType type) const noexcept;

        [[nodiscard]] GPUTimePoint Max(const GPUTimePoint & rhs) const noexcept;

        static GPUTimePoint GraphicsOnlyTimePoint(std::uint64_t timeline_value);

        static GPUTimePoint TransferOnlyTimePoint(std::uint64_t timeline_value);

        static GPUTimePoint ComputeOnlyTimePoint(std::uint64_t timeline_value);

    private:

        friend class GPUUsageRecord;
        std::array<std::uint64_t, NumGPUQueueTypes> m_TimelineValue = {};
    };

    class GPUUsageRecord
    {
    public:
        friend class GPUQueueBlockGuard;

        static constexpr std::uint64_t QueueBlockedValue = std::numeric_limits<std::uint64_t>::max();
        void SetQueueTimelineValue(GPUQueueType type, std::uint64_t value) noexcept;

        [[nodiscard]] std::uint64_t GetQueueTimelineValue(const GPUQueueType type) const noexcept;

        [[nodiscard]] bool IsQueueBlocked(GPUQueueType type) const noexcept;

        [[nodiscard]] bool IsAnyQueueBlocked() const noexcept;

        [[nodiscard]] GPUTimePoint Snapshot() const noexcept;

        GPUQueueBlockGuard CreateBlockGuard(GPUQueueType type) noexcept;

    private:

        std::uint64_t SetQueueBlocked(GPUQueueType type) noexcept;

        void SetQueueUnblocked(GPUQueueType type, std::uint64_t value) noexcept;


    private:

        std::array<std::atomic_uint64_t, NumGPUQueueTypes> m_TimelineValue = {};
    };

    class GPUQueueBlockGuard
    {
    public:
        GPUQueueBlockGuard() = default;
        GPUQueueBlockGuard(const GPUQueueBlockGuard&) = delete;
        GPUQueueBlockGuard& operator=(const GPUQueueBlockGuard&) = delete;

        GPUQueueBlockGuard(GPUUsageRecord & usage_record, GPUQueueType type);

        GPUQueueBlockGuard(GPUQueueBlockGuard && rhs) noexcept;

        GPUQueueBlockGuard & operator=(GPUQueueBlockGuard && rhs) noexcept;

        ~GPUQueueBlockGuard() noexcept;

        void SetCompletionValue(std::uint64_t timeline_value) noexcept;

        bool IsValid() const noexcept;
        GPUQueueType GetQueueType() const noexcept;

        bool MatchesRecord(const GPUUsageRecord& record) const noexcept;

    private:
        GPUUsageRecord * m_UsageRecord = nullptr;
        GPUQueueType m_Type = GPUQueueType::Graphics;
        std::uint64_t m_RestoreValue = 0;
    };
}
