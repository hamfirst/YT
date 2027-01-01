export module YT:TimelineQueue;

import std;
import :Types;

namespace YT
{
    template<typename T>
    class TimelineQueue
    {
    public:
        TimelineQueue() = default;
        TimelineQueue(const TimelineQueue &) = delete;
        TimelineQueue(TimelineQueue &&) = default;
        TimelineQueue& operator=(const TimelineQueue &) = delete;
        TimelineQueue& operator=(TimelineQueue &&) = default;
        ~TimelineQueue() = default;

        template <typename ... Args>
        T & Emplace(std::uint64_t timeline_value, Args &&... args)
        {
            contract_assert(m_Entries.empty() || m_Entries.back().m_TimelineValue <= timeline_value);
            Entry & entry = m_Entries.emplace_back(timeline_value, std::forward<Args>(args)...);
            return entry.m_Value;
        }

        template <std::invocable<std::uint64_t, T &> Callback>
        void DrainCompleted(std::uint64_t completed_timeline_value, Callback && callback)
        {
            while (!m_Entries.empty() && m_Entries.front().m_TimelineValue <= completed_timeline_value)
            {
                Entry & entry = m_Entries.front();
                callback(entry.m_TimelineValue, entry.m_Value);
                m_Entries.pop_front();
            }
        }

        void DrainCompleted(std::uint64_t completed_timeline_value) noexcept
        {
            while (!m_Entries.empty() && m_Entries.front().m_TimelineValue <= completed_timeline_value)
            {
                m_Entries.pop_front();
            }
        }

        [[nodiscard]] Optional<std::uint64_t> GetLastTimelineValue() const noexcept
        {
            if (m_Entries.empty())
            {
                return {};
            }

            return m_Entries.back().m_TimelineValue;
        }

        [[nodiscard]] bool IsEmpty() const noexcept
        {
            return m_Entries.empty();
        }

        [[nodiscard]] std::size_t GetSize() const noexcept
        {
            return m_Entries.size();
        }

        void Clear() noexcept
        {
            m_Entries.clear();
        }

    private:
        struct Entry
        {
            template <typename ... Args>
            explicit Entry(std::uint64_t timeline_value, Args &&... args) :
                m_TimelineValue(timeline_value), m_Value(std::forward<Args>(args)...)
            {
            }

            std::uint64_t m_TimelineValue = 0;
            T m_Value;
        };

    private:
        std::deque<Entry> m_Entries;
    };
}
