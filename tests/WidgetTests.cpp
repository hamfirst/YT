module;

#include <gtest/gtest.h>
#include <atomic>
#include <thread>
#include <vector>
#include <algorithm>

module YT:WidgetTests;

import :Widget;

using namespace YT;

namespace WidgetTestDetail
{
    struct LifetimeWidget : public Widget<LifetimeWidget>
    {
        static inline std::atomic<int> s_Destroyed = 0;
        std::atomic<bool> m_Alive = true;
        int m_Value = 0;

        explicit LifetimeWidget(int value = 0) : m_Value(value) {}
        ~LifetimeWidget() override
        {
            m_Alive.store(false, std::memory_order_release);
            s_Destroyed.fetch_add(1);
        }
    };
}

using namespace WidgetTestDetail;

class WidgetTest : public ::testing::Test
{
protected:
    void SetUp() override { LifetimeWidget::s_Destroyed = 0; }
};

TEST_F(WidgetTest, DereferenceReturnsWidgetPointer)
{
    WidgetRef<LifetimeWidget> ref = MakeWidget<LifetimeWidget>(4);
    LifetimeWidget * widget = *ref;
    ASSERT_NE(widget, nullptr);
    EXPECT_EQ(widget->m_Value, 4);

    const WidgetRef<LifetimeWidget> & const_ref = ref;
    const LifetimeWidget * const_widget = *const_ref;
    EXPECT_EQ(const_widget, widget);

    WidgetRef<LifetimeWidget> empty;
    EXPECT_EQ(*empty, nullptr);
}

TEST_F(WidgetTest, VisitAllWidgetsSeesExactlyLiveWidgets)
{
    WidgetRef<LifetimeWidget> a = MakeWidget<LifetimeWidget>(1);
    WidgetRef<LifetimeWidget> b = MakeWidget<LifetimeWidget>(2);
    WidgetRef<LifetimeWidget> c = MakeWidget<LifetimeWidget>(3);
    b.Reset();

    std::vector<int> seen;
    LifetimeWidget::VisitAllWidgets([&](LifetimeWidget * widget) { seen.push_back(widget->m_Value); });
    std::ranges::sort(seen);
    EXPECT_EQ(seen, (std::vector<int>{1, 3}));
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 1) << "visiting must not change any widget's lifetime";
}

TEST_F(WidgetTest, LastRefDeletesWidget)
{
    {
        WidgetRef<LifetimeWidget> ref = MakeWidget<LifetimeWidget>(5);
        ASSERT_TRUE(ref);
        EXPECT_EQ(ref->m_Value, 5);
        EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 0);
    }
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 1);
}

TEST_F(WidgetTest, CopiesKeepWidgetAliveUntilLastRelease)
{
    WidgetRef<LifetimeWidget> a = MakeWidget<LifetimeWidget>();
    WidgetRef<LifetimeWidget> b = a;
    WidgetRef<LifetimeWidget> c = a;

    a.Reset();
    b.Reset();
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 0);
    c.Reset();
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 1);
}

TEST_F(WidgetTest, MoveTransfersReferenceWithoutExtraCount)
{
    WidgetRef<LifetimeWidget> a = MakeWidget<LifetimeWidget>();
    WidgetRef<LifetimeWidget> b = std::move(a);
    EXPECT_FALSE(a);
    b.Reset();
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 1);
}

TEST_F(WidgetTest, HandleGetWhileAliveAndAfterDestroy)
{
    WidgetRef<LifetimeWidget> ref = MakeWidget<LifetimeWidget>(9);
    WidgetHandle<LifetimeWidget> handle(ref);

    {
        WidgetRef<LifetimeWidget> upgraded = handle.Get();
        ASSERT_TRUE(upgraded);
        EXPECT_EQ(upgraded->m_Value, 9);
    }
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 0) << "dropping an upgraded ref must not delete a widget others hold";

    ref.Reset();
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 1);
    EXPECT_FALSE(handle.Get()) << "a handle must not revive a destroyed widget";
}

TEST_F(WidgetTest, HandleDoesNotUpgradeToReusedSlot)
{
    WidgetRef<LifetimeWidget> first = MakeWidget<LifetimeWidget>(1);
    WidgetHandle<LifetimeWidget> stale(first);
    first.Reset();

    // Likely lands in the same slot with a new generation.
    WidgetRef<LifetimeWidget> second = MakeWidget<LifetimeWidget>(2);
    EXPECT_FALSE(stale.Get());
    second.Reset();
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 2);
}

// operator delete must release the widget's slot back to the table. Counting slots that are still
// allocated catches a delete that computes the wrong storage address: the destructor runs, but the slot leaks.
TEST_F(WidgetTest, LastRefReleasesStorageSlot)
{
    auto count_allocated_slots = []()
    {
        int count = 0;
        LifetimeWidget::VisitAllHandles([&](WidgetHandle<LifetimeWidget>) { ++count; });
        return count;
    };

    const int before = count_allocated_slots();

    WidgetRef<LifetimeWidget> ref = MakeWidget<LifetimeWidget>(7);
    EXPECT_EQ(count_allocated_slots(), before + 1);

    ref.Reset();
    EXPECT_EQ(LifetimeWidget::s_Destroyed.load(), 1);
    EXPECT_EQ(count_allocated_slots(), before) << "the widget was destroyed but its storage slot was never released";
}

// The upgrade race: readers call Get() while the owner drops the last reference. A successful Get()
// must always yield a widget whose destructor has not started, and each widget is destroyed once.
TEST_F(WidgetTest, ConcurrentGetWhileLastRefDropped)
{
    constexpr int Rounds = 500;
    constexpr int NumReaders = 4;

    std::atomic<int> saw_dead = 0;
    for (int round = 0; round < Rounds; ++round)
    {
        WidgetRef<LifetimeWidget> owner = MakeWidget<LifetimeWidget>(round);
        WidgetHandle<LifetimeWidget> handle(owner);
        std::atomic<bool> go = false;
        std::atomic<bool> stop = false;

        std::vector<std::thread> readers;
        for (int t = 0; t < NumReaders; ++t)
        {
            readers.emplace_back([&]()
            {
                while (!go.load(std::memory_order_acquire)) {}
                while (!stop.load(std::memory_order_acquire))
                {
                    WidgetRef<LifetimeWidget> ref = handle.Get();
                    if (!ref)
                    {
                        break;
                    }
                    if (!ref->m_Alive.load(std::memory_order_acquire))
                    {
                        saw_dead.fetch_add(1);
                    }
                }
            });
        }

        go.store(true, std::memory_order_release);
        owner.Reset();
        stop.store(true, std::memory_order_release);
        for (auto & thread : readers)
        {
            thread.join();
        }

        ASSERT_EQ(LifetimeWidget::s_Destroyed.load(), round + 1) << "widget destroyed more or less than once in round " << round;
        ASSERT_FALSE(handle.Get());
    }
    EXPECT_EQ(saw_dead.load(), 0) << "Get() returned a widget whose destructor had already run";
}
