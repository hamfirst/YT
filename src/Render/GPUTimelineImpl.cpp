module YT:GPUTimelineImpl;

import std;

import :GPUTimeline;

namespace YT
{
    bool GPUTimePoint::IsReadyToRelease(const GPUTimePoint& current_time) const noexcept
    {
        for (std::size_t index = 0U; index < NumGPUQueueTypes; ++index)
        {
            if (m_TimelineValue[index] > current_time.m_TimelineValue[index])
            {
                return false;
            }
        }

        return true;
    }

    void GPUTimePoint::SetQueueTimelineValue(GPUQueueType type, std::uint64_t value) noexcept
    {
        m_TimelineValue[static_cast<std::size_t>(type)] = value;
    }

    std::uint64_t GPUTimePoint::GetQueueTimelineValue(const GPUQueueType type) const noexcept
    {
        return m_TimelineValue[static_cast<std::size_t>(type)];
    }

    GPUTimePoint GPUTimePoint::Max(const GPUTimePoint & rhs) const noexcept
    {
        GPUTimePoint result;

        for (std::size_t index = 0U; index < NumGPUQueueTypes; ++index)
        {
            result.m_TimelineValue[index] = std::max(m_TimelineValue[index], rhs.m_TimelineValue[index]);
        }

        return result;
    }

    GPUTimePoint GPUTimePoint::GraphicsOnlyTimePoint(std::uint64_t timeline_value)
    {
        GPUTimePoint time_point;
        time_point.m_TimelineValue[static_cast<std::size_t>(GPUQueueType::Graphics)] = timeline_value;
        return time_point;
    }

    GPUTimePoint GPUTimePoint::TransferOnlyTimePoint(std::uint64_t timeline_value)
    {
        GPUTimePoint time_point;
        time_point.m_TimelineValue[static_cast<std::size_t>(GPUQueueType::Transfer)] = timeline_value;
        return time_point;
    }

    GPUTimePoint GPUTimePoint::ComputeOnlyTimePoint(std::uint64_t timeline_value)
    {
        GPUTimePoint time_point;
        time_point.m_TimelineValue[static_cast<std::size_t>(GPUQueueType::Compute)] = timeline_value;
        return time_point;
    }

    void GPUUsageRecord::SetQueueTimelineValue(GPUQueueType type, std::uint64_t value) noexcept
    {
        std::uint64_t prev_value = m_TimelineValue[static_cast<std::size_t>(type)].fetch_max(value, std::memory_order_release);
        contract_assert(prev_value != QueueBlockedValue);
    }

    std::uint64_t GPUUsageRecord::GetQueueTimelineValue(const GPUQueueType type) const noexcept
    {
        return m_TimelineValue[static_cast<std::size_t>(type)].load(std::memory_order_acquire);
    }

    bool GPUUsageRecord::IsQueueBlocked(GPUQueueType type) const noexcept
    {
        return GetQueueTimelineValue(type) == QueueBlockedValue;
    }

    bool GPUUsageRecord::IsAnyQueueBlocked() const noexcept
    {
        for (std::size_t index = 0; index < NumGPUQueueTypes; ++index)
        {
            if (IsQueueBlocked(static_cast<GPUQueueType>(index)))
            {
                return true;
            }
        }

        return false;
    }

    GPUTimePoint GPUUsageRecord::Snapshot() const noexcept
    {
        GPUTimePoint current_time;

        for (std::size_t index = 0U; index < NumGPUQueueTypes; ++index)
        {
            current_time.m_TimelineValue[index] = GetQueueTimelineValue(static_cast<GPUQueueType>(index));
        }
        return current_time;
    }

    GPUQueueBlockGuard GPUUsageRecord::CreateBlockGuard(GPUQueueType type) noexcept
    {
        return GPUQueueBlockGuard(*this, type);
    }

    std::uint64_t GPUUsageRecord::SetQueueBlocked(const GPUQueueType type) noexcept
    {
        return m_TimelineValue[static_cast<std::size_t>(type)].exchange(QueueBlockedValue, std::memory_order_acquire);
    }

    void GPUUsageRecord::SetQueueUnblocked(const GPUQueueType type, std::uint64_t value) noexcept
    {
        contract_assert(IsQueueBlocked(type));
        m_TimelineValue[static_cast<std::size_t>(type)].store(value, std::memory_order_release);
    }

    GPUQueueBlockGuard::GPUQueueBlockGuard(GPUUsageRecord & usage_record, GPUQueueType type)
        : m_UsageRecord(&usage_record), m_Type(type), m_RestoreValue(usage_record.SetQueueBlocked(type))
    {
        contract_assert(m_RestoreValue != GPUUsageRecord::QueueBlockedValue && "queue already blocked");
    }

    GPUQueueBlockGuard::GPUQueueBlockGuard(GPUQueueBlockGuard && rhs) noexcept
    {
        std::swap(m_UsageRecord, rhs.m_UsageRecord);
        std::swap(m_Type, rhs.m_Type);
        std::swap(m_RestoreValue, rhs.m_RestoreValue);
    }

    GPUQueueBlockGuard & GPUQueueBlockGuard::operator=(GPUQueueBlockGuard && rhs) noexcept
    {
        if (this == &rhs)
        {
            return *this;
        }

        std::swap(m_UsageRecord, rhs.m_UsageRecord);
        std::swap(m_Type, rhs.m_Type);
        std::swap(m_RestoreValue, rhs.m_RestoreValue);
        return *this;
    }

    GPUQueueBlockGuard::~GPUQueueBlockGuard() noexcept
    {
        if (m_UsageRecord)
        {
            m_UsageRecord->SetQueueUnblocked(m_Type, m_RestoreValue);
        }
    }

    void GPUQueueBlockGuard::SetCompletionValue(std::uint64_t timeline_value) noexcept
    {
        m_RestoreValue = timeline_value;
    }

    bool GPUQueueBlockGuard::IsValid() const noexcept
    {
        return m_UsageRecord != nullptr;
    }

    GPUQueueType GPUQueueBlockGuard::GetQueueType() const noexcept
    {
        return m_Type;
    }

    bool GPUQueueBlockGuard::MatchesRecord(const GPUUsageRecord & record) const noexcept
    {
        return m_UsageRecord == &record;
    }
}
