module;

#include <gtest/gtest.h>

module YT:TimelineQueueTests;

import std;
import :Types;
import :TimelineQueue;

namespace YT
{
    namespace TimelineQueueTestDetail
    {
        class DestroyCounter
        {
        public:
            explicit DestroyCounter(int * counter, int id = 0) noexcept : m_Counter(counter), m_Id(id) {}
            DestroyCounter(const DestroyCounter &) = delete;
            DestroyCounter(DestroyCounter && rhs) noexcept : m_Counter(std::exchange(rhs.m_Counter, nullptr)), m_Id(rhs.m_Id) {}
            DestroyCounter & operator=(const DestroyCounter &) = delete;
            DestroyCounter & operator=(DestroyCounter && rhs) noexcept
            {
                if (this != &rhs)
                {
                    Destroy();
                    m_Counter = std::exchange(rhs.m_Counter, nullptr);
                    m_Id = rhs.m_Id;
                }
                return *this;
            }

            ~DestroyCounter() noexcept
            {
                Destroy();
            }

            [[nodiscard]] int GetId() const noexcept { return m_Id; }

        private:
            void Destroy() noexcept
            {
                if (m_Counter)
                {
                    ++(*m_Counter);
                    m_Counter = nullptr;
                }
            }

            int * m_Counter = nullptr;
            int m_Id = 0;
        };
    }

    using namespace TimelineQueueTestDetail;

    TEST(TimelineQueueTest, EmptyByDefault)
    {
        TimelineQueue<int> queue;

        EXPECT_TRUE(queue.IsEmpty());
        EXPECT_EQ(queue.GetSize(), 0u);
        EXPECT_FALSE(queue.GetLastTimelineValue().has_value());
    }

    TEST(TimelineQueueTest, EmplaceReturnsReferenceToStoredValue)
    {
        TimelineQueue<int> queue;

        int & value = queue.Emplace(1, 10);
        value = 20;

        Vector<int> visited;
        queue.DrainCompleted(1, [&](std::uint64_t, int & stored)
        {
            visited.emplace_back(stored);
        });

        ASSERT_EQ(visited.size(), 1u);
        EXPECT_EQ(visited[0], 20);
    }

    TEST(TimelineQueueTest, EmplaceConstructsFromMultipleArgs)
    {
        TimelineQueue<Pair<int, int>> queue;

        Pair<int, int> & value = queue.Emplace(3, 4, 5);

        EXPECT_EQ(value.first, 4);
        EXPECT_EQ(value.second, 5);
        EXPECT_EQ(queue.GetLastTimelineValue(), Optional<std::uint64_t>(3));
    }

    TEST(TimelineQueueTest, DrainCompletedVisitsInOrderUpToValue)
    {
        TimelineQueue<int> queue;
        queue.Emplace(1, 100);
        queue.Emplace(2, 200);
        queue.Emplace(2, 201);
        queue.Emplace(3, 300);
        queue.Emplace(5, 500);

        Vector<Pair<std::uint64_t, int>> visited;
        queue.DrainCompleted(2, [&](std::uint64_t timeline_value, int & value)
        {
            visited.emplace_back(timeline_value, value);
        });

        ASSERT_EQ(visited.size(), 3u);
        EXPECT_EQ(visited[0], MakePair(std::uint64_t{ 1 }, 100));
        EXPECT_EQ(visited[1], MakePair(std::uint64_t{ 2 }, 200));
        EXPECT_EQ(visited[2], MakePair(std::uint64_t{ 2 }, 201));

        EXPECT_EQ(queue.GetSize(), 2u);
        EXPECT_EQ(queue.GetLastTimelineValue(), Optional<std::uint64_t>(5));
    }

    TEST(TimelineQueueTest, DrainBelowFrontValueDoesNothing)
    {
        TimelineQueue<int> queue;
        queue.Emplace(5, 1);
        queue.Emplace(6, 2);

        int visit_count = 0;
        queue.DrainCompleted(4, [&](std::uint64_t, int &)
        {
            ++visit_count;
        });

        EXPECT_EQ(visit_count, 0);
        EXPECT_EQ(queue.GetSize(), 2u);
    }

    TEST(TimelineQueueTest, DrainOnEmptyQueueDoesNothing)
    {
        TimelineQueue<int> queue;

        int visit_count = 0;
        queue.DrainCompleted(100, [&](std::uint64_t, int &)
        {
            ++visit_count;
        });
        queue.DrainCompleted(100);

        EXPECT_EQ(visit_count, 0);
        EXPECT_TRUE(queue.IsEmpty());
    }

    TEST(TimelineQueueTest, DrainAllEmptiesQueue)
    {
        TimelineQueue<int> queue;
        queue.Emplace(1, 1);
        queue.Emplace(2, 2);

        queue.DrainCompleted(std::numeric_limits<std::uint64_t>::max());

        EXPECT_TRUE(queue.IsEmpty());
        EXPECT_FALSE(queue.GetLastTimelineValue().has_value());
    }

    TEST(TimelineQueueTest, RepeatedDrainsAdvanceThroughQueue)
    {
        TimelineQueue<int> queue;
        for (std::uint64_t value = 1; value <= 10; ++value)
        {
            queue.Emplace(value, static_cast<int>(value));
        }

        Vector<int> visited;
        auto record = [&](std::uint64_t, int & value)
        {
            visited.emplace_back(value);
        };

        queue.DrainCompleted(3, record);
        EXPECT_EQ(visited.size(), 3u);

        queue.DrainCompleted(3, record);
        EXPECT_EQ(visited.size(), 3u);

        queue.DrainCompleted(7, record);
        EXPECT_EQ(visited.size(), 7u);

        queue.DrainCompleted(10, record);
        ASSERT_EQ(visited.size(), 10u);

        for (int index = 0; index < 10; ++index)
        {
            EXPECT_EQ(visited[index], index + 1);
        }

        EXPECT_TRUE(queue.IsEmpty());
    }

    TEST(TimelineQueueTest, EmplaceAfterDrainKeepsOrdering)
    {
        TimelineQueue<int> queue;
        queue.Emplace(1, 1);
        queue.Emplace(2, 2);
        queue.DrainCompleted(1);

        queue.Emplace(2, 3);
        queue.Emplace(4, 4);

        Vector<int> visited;
        queue.DrainCompleted(4, [&](std::uint64_t, int & value)
        {
            visited.emplace_back(value);
        });

        EXPECT_EQ(visited, (Vector<int>{ 2, 3, 4 }));
    }

    TEST(TimelineQueueTest, DrainWithoutCallbackDestroysCompletedEntries)
    {
        int destroy_count = 0;
        TimelineQueue<DestroyCounter> queue;
        queue.Emplace(1, &destroy_count, 1);
        queue.Emplace(2, &destroy_count, 2);
        queue.Emplace(3, &destroy_count, 3);

        EXPECT_EQ(destroy_count, 0);

        queue.DrainCompleted(2);
        EXPECT_EQ(destroy_count, 2);
        EXPECT_EQ(queue.GetSize(), 1u);

        queue.DrainCompleted(3);
        EXPECT_EQ(destroy_count, 3);
    }

    TEST(TimelineQueueTest, DrainWithCallbackDestroysAfterCallback)
    {
        int destroy_count = 0;
        TimelineQueue<DestroyCounter> queue;
        queue.Emplace(1, &destroy_count, 7);

        int observed_destroy_count = -1;
        int observed_id = 0;
        queue.DrainCompleted(1, [&](std::uint64_t, DestroyCounter & value)
        {
            observed_destroy_count = destroy_count;
            observed_id = value.GetId();
        });

        EXPECT_EQ(observed_destroy_count, 0);
        EXPECT_EQ(observed_id, 7);
        EXPECT_EQ(destroy_count, 1);
    }

    TEST(TimelineQueueTest, CallbackCanMoveValueOut)
    {
        int destroy_count = 0;
        Vector<DestroyCounter> moved_out;

        {
            TimelineQueue<DestroyCounter> queue;
            queue.Emplace(1, &destroy_count, 1);
            queue.Emplace(2, &destroy_count, 2);

            queue.DrainCompleted(2, [&](std::uint64_t, DestroyCounter & value)
            {
                moved_out.emplace_back(std::move(value));
            });

            EXPECT_TRUE(queue.IsEmpty());
            EXPECT_EQ(destroy_count, 0);
        }

        EXPECT_EQ(destroy_count, 0);
        ASSERT_EQ(moved_out.size(), 2u);
        EXPECT_EQ(moved_out[0].GetId(), 1);
        EXPECT_EQ(moved_out[1].GetId(), 2);

        moved_out.clear();
        EXPECT_EQ(destroy_count, 2);
    }

    TEST(TimelineQueueTest, ClearDestroysAllEntries)
    {
        int destroy_count = 0;
        TimelineQueue<DestroyCounter> queue;
        queue.Emplace(1, &destroy_count);
        queue.Emplace(5, &destroy_count);

        queue.Clear();

        EXPECT_EQ(destroy_count, 2);
        EXPECT_TRUE(queue.IsEmpty());
    }

    TEST(TimelineQueueTest, DestructorDestroysRemainingEntries)
    {
        int destroy_count = 0;

        {
            TimelineQueue<DestroyCounter> queue;
            queue.Emplace(1, &destroy_count);
            queue.Emplace(2, &destroy_count);
            queue.DrainCompleted(1);
            EXPECT_EQ(destroy_count, 1);
        }

        EXPECT_EQ(destroy_count, 2);
    }

    TEST(TimelineQueueTest, MoveConstructTransfersEntries)
    {
        int destroy_count = 0;
        TimelineQueue<DestroyCounter> source;
        source.Emplace(1, &destroy_count, 1);
        source.Emplace(2, &destroy_count, 2);

        TimelineQueue<DestroyCounter> destination(std::move(source));

        EXPECT_EQ(destroy_count, 0);
        EXPECT_EQ(destination.GetSize(), 2u);
        EXPECT_EQ(destination.GetLastTimelineValue(), Optional<std::uint64_t>(2));

        destination.DrainCompleted(2);
        EXPECT_EQ(destroy_count, 2);
    }

    TEST(TimelineQueueTest, MoveAssignReplacesEntries)
    {
        int source_destroy_count = 0;
        int destination_destroy_count = 0;

        TimelineQueue<DestroyCounter> source;
        source.Emplace(3, &source_destroy_count, 3);

        TimelineQueue<DestroyCounter> destination;
        destination.Emplace(1, &destination_destroy_count, 1);

        destination = std::move(source);

        EXPECT_EQ(destination_destroy_count, 1);
        EXPECT_EQ(source_destroy_count, 0);
        EXPECT_EQ(destination.GetLastTimelineValue(), Optional<std::uint64_t>(3));

        destination.Clear();
        EXPECT_EQ(source_destroy_count, 1);
    }

    TEST(TimelineQueueTest, SupportsMoveOnlyTypes)
    {
        TimelineQueue<UniquePtr<int>> queue;
        queue.Emplace(1, MakeUnique<int>(42));

        int observed = 0;
        queue.DrainCompleted(1, [&](std::uint64_t, UniquePtr<int> & value)
        {
            observed = *value;
        });

        EXPECT_EQ(observed, 42);
    }
}
