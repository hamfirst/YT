module;

#include <gtest/gtest.h>
#include <thread>
#include <vector>
#include <random>
#include <atomic>
#include <mutex>
#include <iostream>
#include <algorithm>
#include <array>
#include <memory>

module YT:BlockTableTest;

import :BlockTable;

using namespace YT;

// Test fixture for BlockTable tests
class BlockTableTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        // Initialize any common resources
    }

    void TearDown() override
    {
        // Clean up any common resources
    }
};

// Test class for tracking construction/destruction
struct TestObject
{
    static std::atomic<int> constructor_count;
    static std::atomic<int> destructor_count;
    static std::atomic<int> copy_count;
    static std::atomic<int> move_count;

    int value;

    TestObject() : value(0)
    {
        constructor_count++;
    }

    explicit TestObject(int v) : value(v)
    {
        constructor_count++;
    }

    TestObject(const TestObject& other) : value(other.value)
    {
        copy_count++;
    }

    TestObject(TestObject&& other) noexcept : value(other.value)
    {
        move_count++;
    }

    ~TestObject()
    {
        destructor_count++;
    }

    static void ResetCounters()
    {
        constructor_count = 0;
        destructor_count = 0;
        copy_count = 0;
        move_count = 0;
    }
};

std::atomic<int> TestObject::constructor_count{0};
std::atomic<int> TestObject::destructor_count{0};
std::atomic<int> TestObject::copy_count{0};
std::atomic<int> TestObject::move_count{0};

// Basic functionality tests
TEST_F(BlockTableTest, BasicAllocation)
{
    BlockTable<TestObject> table;
    TestObject::ResetCounters();

    auto handle = table.AllocateHandle();
    EXPECT_TRUE(handle);
    EXPECT_EQ(TestObject::constructor_count, 1);

    auto ptr = table.ResolveHandle(handle);
    EXPECT_TRUE(ptr);
    EXPECT_EQ(ptr->value, 0);

    EXPECT_TRUE(table.ReleaseHandle(handle));
    EXPECT_EQ(TestObject::destructor_count, 1);
}

TEST_F(BlockTableTest, ConstructorArguments)
{
    BlockTable<TestObject> table;
    TestObject::ResetCounters();

    auto handle = table.AllocateHandle(42);
    EXPECT_TRUE(handle);

    auto ptr = table.ResolveHandle(handle);
    EXPECT_TRUE(ptr);
    EXPECT_EQ(ptr->value, 42);
}

TEST_F(BlockTableTest, InvalidHandle)
{
    BlockTable<TestObject> table;
    
    auto ptr = table.ResolveHandle(InvalidBlockTableHandle);
    EXPECT_FALSE(ptr);

    EXPECT_FALSE(table.ReleaseHandle(InvalidBlockTableHandle));
}

TEST_F(BlockTableTest, HandleReuse)
{
    BlockTable<TestObject> table;
    TestObject::ResetCounters();

    auto handle1 = table.AllocateHandle(1);
    EXPECT_TRUE(handle1);
    EXPECT_TRUE(table.ReleaseHandle(handle1));

    auto handle2 = table.AllocateHandle(2);
    EXPECT_TRUE(handle2);
    EXPECT_NE(handle1.m_Generation, handle2.m_Generation);
}

// Memory management tests
TEST_F(BlockTableTest, Clear)
{
    BlockTable<TestObject> table;
    TestObject::ResetCounters();

    std::vector<BlockTableHandle> handles;
    for (int i = 0; i < 100; ++i)
    {
        handles.push_back(table.AllocateHandle(i));
    }

    EXPECT_EQ(TestObject::constructor_count, 100);
    table.Clear();
    EXPECT_EQ(TestObject::destructor_count, 100);

    // Verify handles are invalid after clear
    for (const auto& handle : handles)
    {
        EXPECT_FALSE(table.ResolveHandle(handle));
    }
}

// Edge case tests
TEST_F(BlockTableTest, FullTable)
{
    constexpr int small_block_size = 64;
    constexpr int small_block_count = 2;
    BlockTable<TestObject, small_block_size, small_block_count> table;
    TestObject::ResetCounters();

    std::vector<BlockTableHandle> handles;
    for (int i = 0; i < small_block_size * small_block_count; ++i)
    {
        handles.push_back(table.AllocateHandle(i));
        EXPECT_TRUE(handles.back());
    }

    // Next allocation should fail
    auto handle = table.AllocateHandle();
    EXPECT_FALSE(handle);

    // Release some handles and try again
    for (int i = 0; i < 10; ++i)
    {
        EXPECT_TRUE(table.ReleaseHandle(handles[i]));
    }

    for (int i = 0; i < 10; ++i)
    {
        handle = table.AllocateHandle();
        EXPECT_TRUE(handle);
    }
}

// Thread safety tests
TEST_F(BlockTableTest, ConcurrentAllocation)
{
    BlockTable<TestObject, 256, 256> table;
    const int num_threads = 4;
    const int allocations_per_thread = 1000;
    std::vector<std::thread> threads;
    std::vector<std::vector<BlockTableHandle>> thread_handles(num_threads);

    for (int i = 0; i < num_threads; ++i)
    {
        threads.emplace_back([&table, &thread_handles, i, allocations_per_thread]()
        {
            for (int j = 0; j < allocations_per_thread; ++j)
            {
                thread_handles[i].push_back(table.AllocateHandle(i * 1000 + j));
            }
        });
    }

    for (auto& thread : threads)
    {
        thread.join();
    }

    // Verify all allocations were successful
    for (const auto& handles : thread_handles)
    {
        for (const auto& handle : handles)
        {
            EXPECT_TRUE(handle);
            auto ptr = table.ResolveHandle(handle);
            EXPECT_TRUE(ptr);
        }
    }
}

TEST_F(BlockTableTest, ConcurrentAccess)
{
    BlockTable<TestObject> table;
    const int num_threads = 4;
    const int operations_per_thread = 1000;
    std::vector<std::thread> threads;
    std::atomic<bool> stop{false};

    // Pre-allocate some handles
    std::vector<BlockTableHandle> handles;
    for (int i = 0; i < 100; ++i)
    {
        handles.push_back(table.AllocateHandle(i));
    }

    for (int i = 0; i < num_threads; ++i)
    {
        threads.emplace_back([&table, &handles, &stop, operations_per_thread]()
        {
            std::random_device rd;
            std::mt19937 gen(rd());
            std::uniform_int_distribution<> dis(0, handles.size() - 1);

            for (int j = 0; j < operations_per_thread && !stop; ++j)
            {
                auto handle = handles[dis(gen)];
                auto ptr = table.ResolveHandle(handle);
                if (ptr)
                {
                    EXPECT_GE(ptr->value, 0);
                    EXPECT_LT(ptr->value, 100);
                }
            }
        });
    }

    for (auto& thread : threads)
    {
        thread.join();
    }
}

TEST_F(BlockTableTest, VisitAllHandles)
{
    BlockTable<TestObject> table;
    TestObject::ResetCounters();

    std::vector<BlockTableHandle> handles;
    for (int i = 0; i < 100; ++i)
    {
        handles.push_back(table.AllocateHandle(i));
    }

    std::atomic<int> visit_count{0};
    table.VisitAllHandles([&visit_count]([[maybe_unused]] BlockTableHandle handle)
    {
        visit_count++;
    });

    EXPECT_EQ(visit_count, 100);
}

// Custom handle type test
struct CustomHandle : public BlockTableHandle
{
};

TEST_F(BlockTableTest, CustomHandleType)
{
    BlockTable<TestObject> table;
    auto handle = table.AllocateHandle();
    
    CustomHandle custom_handle = MakeCustomBlockTableHandle<CustomHandle>(handle);
    EXPECT_EQ(custom_handle.m_BlockIndex, handle.m_BlockIndex);
    EXPECT_EQ(custom_handle.m_ElemIndex, handle.m_ElemIndex);
    EXPECT_EQ(custom_handle.m_Generation, handle.m_Generation);
}

TEST_F(BlockTableTest, ConcurrentAllocationAndRelease)
{
    BlockTable<TestObject, 256, 256> table;
    const int num_threads = 4;
    const int operations_per_thread = 1000;
    const std::size_t max_handles = 1000;
    std::vector<std::thread> threads;
    std::atomic<int> allocation_failures{0};
    std::atomic<int> release_failures{0};
    std::atomic<int> total_operations{0};

    // Shared pool of live handles. It's only bookkeeping for the test, so a mutex guards it; the
    // table calls themselves happen outside the lock so they still race against each other.
    std::mutex pool_mutex;
    std::vector<BlockTableHandle> handle_pool;
    handle_pool.reserve(max_handles);

    for (int i = 0; i < 100; ++i)
    {
        if (auto handle = table.AllocateHandle(i))
        {
            handle_pool.push_back(handle);
        }
    }

    for (int i = 0; i < num_threads; ++i)
    {
        threads.emplace_back([&, max_handles]()
        {
            std::random_device rd;
            std::mt19937 gen(rd());
            std::uniform_int_distribution<> dis(0, 1);

            for (int j = 0; j < operations_per_thread; ++j)
            {
                if (dis(gen) == 0)
                {
                    auto handle = table.AllocateHandle(j);
                    if (handle)
                    {
                        bool stored = false;
                        {
                            std::lock_guard lock(pool_mutex);
                            if (handle_pool.size() < max_handles)
                            {
                                handle_pool.push_back(handle);
                                stored = true;
                            }
                        }

                        if (!stored && !table.ReleaseHandle(handle))
                        {
                            release_failures++;
                        }
                    }
                    else
                    {
                        allocation_failures++;
                    }
                }
                else
                {
                    BlockTableHandle handle;
                    bool have_handle = false;
                    {
                        std::lock_guard lock(pool_mutex);
                        if (!handle_pool.empty())
                        {
                            handle = handle_pool.back();
                            handle_pool.pop_back();
                            have_handle = true;
                        }
                    }

                    if (have_handle && !table.ReleaseHandle(handle))
                    {
                        release_failures++;
                    }
                }
                total_operations++;
            }
        });
    }

    for (auto& thread : threads)
    {
        thread.join();
    }

    EXPECT_EQ(total_operations.load(), num_threads * operations_per_thread);
    EXPECT_EQ(allocation_failures.load(), 0);
    EXPECT_EQ(release_failures.load(), 0);

    for (const auto& handle : handle_pool)
    {
        EXPECT_TRUE(table.ReleaseHandle(handle));
    }
}

// ---------------------------------------------------------------------------------------------
// Generation / ref-count coverage

namespace BlockTableTestDetail
{
    struct DestroyCounter
    {
        static inline std::atomic<int> s_Destroyed = 0;
        int m_Value = 0;
        explicit DestroyCounter(int value) : m_Value(value) {}
        ~DestroyCounter() { s_Destroyed.fetch_add(1); }
    };
}

using namespace BlockTableTestDetail;

TEST_F(BlockTableTest, StaleHandleAfterReuseIsRejected)
{
    BlockTable<int, 64, 4> table;
    BlockTableHandle first = table.AllocateHandle(1);
    ASSERT_TRUE(table.ReleaseHandle(first));

    BlockTableHandle second = table.AllocateHandle(2);
    ASSERT_NE(second, InvalidBlockTableHandle);

    EXPECT_FALSE(table.ResolveHandle(first)) << "stale handle resolved";
    EXPECT_FALSE(table.ReleaseHandle(first)) << "stale handle released the new occupant";
    ASSERT_TRUE(table.ResolveHandle(second));
    EXPECT_EQ(*table.ResolveHandle(second), 2);
}

TEST_F(BlockTableTest, DoubleReleaseFailsSecondTime)
{
    BlockTable<int, 64, 4> table;
    BlockTableHandle handle = table.AllocateHandle(5);
    EXPECT_TRUE(table.ReleaseHandle(handle));
    EXPECT_FALSE(table.ReleaseHandle(handle));
    EXPECT_FALSE(table.ReleaseHandle(InvalidBlockTableHandle));
}

TEST_F(BlockTableTest, GetHandleIndexIsUniquePerLiveHandle)
{
    BlockTable<int, 64, 8> table;
    std::vector<std::uint32_t> indices;
    for (int i = 0; i < 100; ++i)
    {
        BlockTableHandle handle = table.AllocateHandle(i);
        ASSERT_NE(handle, InvalidBlockTableHandle);
        indices.push_back(BlockTable<int, 64, 8>::GetHandleIndex(handle));
        EXPECT_LT(indices.back(), 64u * 8u);
    }
    std::sort(indices.begin(), indices.end());
    EXPECT_EQ(std::adjacent_find(indices.begin(), indices.end()), indices.end());
}

// Releasing the same handle from several threads at once must destroy the object exactly once.
// ReleaseHandle checks the generation and then clears it in two separate steps, so two releasers
// can both pass the check.
TEST_F(BlockTableTest, ConcurrentReleaseOfSameHandleDestroysOnce)
{
    constexpr int Rounds = 2000;
    constexpr int Threads = 4;
    BlockTable<DestroyCounter, 64, 4> table;

    int double_releases = 0;
    for (int round = 0; round < Rounds; ++round)
    {
        BlockTableHandle handle = table.AllocateHandle(round);
        ASSERT_NE(handle, InvalidBlockTableHandle);
        DestroyCounter::s_Destroyed = 0;

        std::atomic<int> successes = 0;
        std::atomic<bool> go = false;
        std::vector<std::thread> threads;
        for (int t = 0; t < Threads; ++t)
        {
            threads.emplace_back([&]
            {
                while (!go.load()) {}
                if (table.ReleaseHandle(handle)) { successes.fetch_add(1); }
            });
        }
        go = true;
        for (std::thread & t : threads) { t.join(); }

        if (successes.load() != 1 || DestroyCounter::s_Destroyed.load() != 1)
        {
            ++double_releases;
        }
    }
    EXPECT_EQ(double_releases, 0) << "rounds where a handle was released/destroyed more than once";
}

TEST_F(BlockTableTest, GenerationRefCountIncDec)
{
    BlockTableGenerationRefCount ref;
    ref.SetGenerationAndRefCount(7, 0);
    EXPECT_TRUE(ref.CheckGeneration(7));
    EXPECT_FALSE(ref.CheckGeneration(8));
    EXPECT_EQ(ref.GetGeneration(), 7u);

    EXPECT_FALSE(ref.IncRef(7)) << "a count of zero is final: IncRef must not revive it";

    ref.SetGenerationAndRefCount(7, 1);
    EXPECT_TRUE(ref.IncRef(7));
    EXPECT_TRUE(ref.IncRef(7));
    EXPECT_FALSE(ref.IncRef(8)) << "wrong generation must not add a reference";

    std::uint32_t count = 99;
    EXPECT_TRUE(ref.DecRef(7, count));
    EXPECT_EQ(count, 2u);
    EXPECT_FALSE(ref.DecRef(8, count));
    EXPECT_TRUE(ref.DecRef(7, count));
    EXPECT_EQ(count, 1u);
    EXPECT_TRUE(ref.DecRef(7, count));
    EXPECT_EQ(count, 0u);
    EXPECT_FALSE(ref.DecRef(7, count)) << "ref count must not go below zero";
    EXPECT_FALSE(ref.IncRef(7)) << "once back at zero the count must stay there";
    EXPECT_EQ(ref.GetGeneration(), 7u) << "ref-count changes must not touch the generation";
}

TEST_F(BlockTableTest, GenerationRefCountNoValidation)
{
    BlockTableGenerationRefCount ref;
    ref.SetGenerationAndRefCount(3, 0);
    ref.IncRefNoValidation();
    ref.IncRefNoValidation();
    EXPECT_TRUE(ref.CheckGeneration(3));

    std::uint32_t count = 0;
    EXPECT_TRUE(ref.IncRef(3));
    EXPECT_TRUE(ref.DecRef(3, count));
    EXPECT_EQ(count, 2u);

    EXPECT_TRUE(ref.DecRefNoValidation()) << "2 -> 1: references remain";
    EXPECT_FALSE(ref.DecRefNoValidation()) << "1 -> 0: this call released the last reference";
    EXPECT_FALSE(ref.IncRef(3)) << "a released count must not be revived";
    EXPECT_TRUE(ref.CheckGeneration(3));
}

TEST_F(BlockTableTest, GenerationRefCountConcurrentIncDec)
{
    // Start with one reference held, as a live widget would, so IncRef(generation) is allowed.
    BlockTableGenerationRefCount ref;
    ref.SetGenerationAndRefCount(1, 1);

    constexpr int PerThread = 20000;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
    {
        threads.emplace_back([&]
        {
            for (int i = 0; i < PerThread; ++i) { ref.IncRef(1); }
        });
    }
    for (std::thread & t : threads) { t.join(); }
    threads.clear();

    std::atomic<int> decs = 0;
    for (int t = 0; t < 4; ++t)
    {
        threads.emplace_back([&]
        {
            std::uint32_t count = 0;
            for (int i = 0; i < PerThread; ++i) { if (ref.DecRef(1, count)) { decs.fetch_add(1); } }
        });
    }
    for (std::thread & t : threads) { t.join(); }

    std::uint32_t count = 0;
    EXPECT_EQ(decs.load(), 4 * PerThread);
    EXPECT_TRUE(ref.DecRef(1, count)) << "the initial reference should still be held";
    EXPECT_EQ(count, 0u);
    EXPECT_FALSE(ref.DecRef(1, count)) << "count should be back at zero";
    EXPECT_TRUE(ref.CheckGeneration(1));
}

// ---------------------------------------------------------------------------------------------
// Block walking past the first 64-slot word, and first-block creation races
// ---------------------------------------------------------------------------------------------

namespace BlockTableTestDetail
{
    struct DestroyRecorder
    {
        static inline std::vector<int> s_Destroyed;
        int m_Value = 0;
        explicit DestroyRecorder(int value) : m_Value(value) {}
        ~DestroyRecorder() { s_Destroyed.push_back(m_Value); }
    };
}

// Word 0 is fully released (exercises the zero-word skip); words 1-3 are partly live. Every visited
// handle must be exactly one of the live handles.
TEST_F(BlockTableTest, VisitAllHandlesBeyondFirstWord)
{
    BlockTable<int, 256, 2> table;
    std::vector<BlockTableHandle> handles;
    for (int i = 0; i < 200; ++i)
    {
        handles.push_back(table.AllocateHandle(i));
        ASSERT_NE(handles.back(), InvalidBlockTableHandle);
    }
    for (int i = 0; i < 64; ++i)
    {
        ASSERT_TRUE(table.ReleaseHandle(handles[i]));
    }

    std::vector<BlockTableHandle> live(handles.begin() + 64, handles.end());
    std::vector<BlockTableHandle> visited;
    table.VisitAllHandles([&](BlockTableHandle handle) { visited.push_back(handle); });

    auto less = [](BlockTableHandle a, BlockTableHandle b)
    {
        return BlockTable<int, 256, 2>::GetHandleIndex(a) < BlockTable<int, 256, 2>::GetHandleIndex(b);
    };
    std::ranges::sort(live, less);
    std::ranges::sort(visited, less);
    EXPECT_EQ(visited, live);

    for (BlockTableHandle handle : visited)
    {
        OptionalPtr<int> value = table.ResolveHandle(handle);
        ASSERT_TRUE(value);
        EXPECT_GE(*value, 64);
    }
}

// Clear must destroy exactly the live elements, including those past the first word.
TEST_F(BlockTableTest, ClearDestroysElementsBeyondFirstWord)
{
    DestroyRecorder::s_Destroyed.clear();
    {
        BlockTable<DestroyRecorder, 256, 2> table;
        std::vector<BlockTableHandle> handles;
        for (int i = 0; i < 200; ++i)
        {
            handles.push_back(table.AllocateHandle(i));
            ASSERT_NE(handles.back(), InvalidBlockTableHandle);
        }
        for (int i = 0; i < 64; ++i)
        {
            ASSERT_TRUE(table.ReleaseHandle(handles[i]));
        }

        DestroyRecorder::s_Destroyed.clear();
        table.Clear();

        std::vector<int> destroyed = DestroyRecorder::s_Destroyed;
        std::ranges::sort(destroyed);
        std::vector<int> expected;
        for (int i = 64; i < 200; ++i)
        {
            expected.push_back(i);
        }
        EXPECT_EQ(destroyed, expected);
        DestroyRecorder::s_Destroyed.clear();
    }
    EXPECT_TRUE(DestroyRecorder::s_Destroyed.empty()) << "destructor after Clear must not destroy anything again";
}

// Many threads allocate from a fresh table at the same moment, so several of them see the first
// block as missing and race to create it. Every allocation must succeed with a unique handle.
TEST_F(BlockTableTest, ConcurrentFirstBlockCreation)
{
    constexpr int Rounds = 200;
    constexpr int NumThreads = 8;

    for (int round = 0; round < Rounds; ++round)
    {
        auto table = std::make_unique<BlockTable<int, 64, 8>>();
        std::atomic<bool> go = false;
        std::array<BlockTableHandle, NumThreads> results{};
        std::vector<std::thread> threads;

        for (int t = 0; t < NumThreads; ++t)
        {
            threads.emplace_back([&, t]()
            {
                while (!go.load(std::memory_order_acquire)) {}
                results[t] = table->AllocateHandle(t);
            });
        }
        go.store(true, std::memory_order_release);
        for (auto & thread : threads)
        {
            thread.join();
        }

        std::vector<std::uint32_t> indices;
        for (BlockTableHandle handle : results)
        {
            ASSERT_NE(handle, InvalidBlockTableHandle) << "round " << round;
            indices.push_back(BlockTable<int, 64, 8>::GetHandleIndex(handle));
        }
        std::ranges::sort(indices);
        ASSERT_EQ(std::ranges::adjacent_find(indices), indices.end()) << "duplicate slot in round " << round;
    }
}

// ---------------------------------------------------------------------------------------------
// UniquifyHandle: gives the slot a new generation so every other copy of the handle stops
// resolving, while the object and the slot stay alive for the holder of the new handle.
// ---------------------------------------------------------------------------------------------

TEST_F(BlockTableTest, UniquifyHandleInvalidatesOtherCopies)
{
    BlockTable<TestObject, 64, 4> table;
    TestObject::ResetCounters();

    BlockTableHandle handle = table.AllocateHandle(42);
    const BlockTableHandle copy = handle;
    TestObject * const object = table.ResolveHandle(handle);
    ASSERT_TRUE(object);

    ASSERT_TRUE(table.UniquifyHandle(handle));
    EXPECT_NE(handle.m_Generation, copy.m_Generation);
    EXPECT_EQ(handle.m_BlockIndex, copy.m_BlockIndex);
    EXPECT_EQ(handle.m_ElemIndex, copy.m_ElemIndex);

    EXPECT_FALSE(table.ResolveHandle(copy)) << "the old copy must stop resolving";
    EXPECT_EQ(table.ResolveHandle(handle), object) << "the new handle must resolve to the same object";
    EXPECT_EQ(object->value, 42);

    EXPECT_FALSE(table.ReleaseHandle(copy)) << "the old copy must not be able to release the slot";
    EXPECT_EQ(TestObject::destructor_count, 0) << "uniquifying must not destroy the object";
}

TEST_F(BlockTableTest, UniquifiedHandleReleasesAndSlotIsReused)
{
    using Table = BlockTable<TestObject, 64, 4>;     // alias: template commas would split the EXPECT_ macro arguments
    Table table;
    TestObject::ResetCounters();

    BlockTableHandle handle = table.AllocateHandle(7);
    const std::uint32_t slot = Table::GetHandleIndex(handle);
    ASSERT_TRUE(table.UniquifyHandle(handle));

    EXPECT_TRUE(table.ReleaseHandle(handle));
    EXPECT_EQ(TestObject::destructor_count, 1);
    EXPECT_FALSE(table.ResolveHandle(handle));

    BlockTableHandle reused = table.AllocateHandle(8);
    EXPECT_EQ(Table::GetHandleIndex(reused), slot) << "the freed slot should be reused";
    EXPECT_NE(reused.m_Generation, handle.m_Generation);
    EXPECT_FALSE(table.ResolveHandle(handle)) << "the uniquified handle must not resolve to the new occupant";
    ASSERT_TRUE(table.ResolveHandle(reused));
    EXPECT_EQ(table.ResolveHandle(reused)->value, 8);
}

TEST_F(BlockTableTest, UniquifyStaleOrInvalidHandleFails)
{
    constexpr int BlockCount = 4;
    BlockTable<int, 64, BlockCount> table;

    BlockTableHandle live = table.AllocateHandle(1);
    BlockTableHandle stale = live;
    ASSERT_TRUE(table.UniquifyHandle(live));

    // A copy made before uniquifying is stale: it must fail and stay unchanged
    const BlockTableHandle stale_before = stale;
    EXPECT_FALSE(table.UniquifyHandle(stale));
    EXPECT_EQ(stale, stale_before);

    // Invalid, released and out-of-range handles
    BlockTableHandle invalid = InvalidBlockTableHandle;
    EXPECT_FALSE(table.UniquifyHandle(invalid));

    BlockTableHandle released = table.AllocateHandle(2);
    ASSERT_TRUE(table.ReleaseHandle(released));
    EXPECT_FALSE(table.UniquifyHandle(released)) << "a released (free) slot must not get a generation back";

    // A free slot has generation 0, so a handle carrying generation 0 for that slot must be rejected
    // rather than matching it and giving the free slot a live-looking generation
    BlockTableHandle zero_generation = released;
    zero_generation.m_Generation = 0;
    EXPECT_FALSE(table.UniquifyHandle(zero_generation));
    EXPECT_FALSE(table.ResolveHandle(zero_generation));

    BlockTableHandle out_of_range = live;
    out_of_range.m_BlockIndex = BlockCount;
    EXPECT_FALSE(table.UniquifyHandle(out_of_range));

    // None of that may disturb the live handle
    ASSERT_TRUE(table.ResolveHandle(live));
    EXPECT_EQ(*table.ResolveHandle(live), 1);
}

// The generation shares one atomic word with the reference count. Reference-count changes on other
// threads must not make UniquifyHandle fail (a single compare-exchange would, when the count changes
// between its load and the exchange).
TEST_F(BlockTableTest, UniquifySucceedsDuringConcurrentRefCountChanges)
{
    BlockTable<int, 64, 4> table;
    BlockTableHandle handle = table.AllocateHandle(5);

    BlockTableGenerationRefCount * ref = table.GetGenerationPointer(handle);
    ASSERT_TRUE(ref);
    ref->IncRefNoValidation();                      // one reference held for the whole test

    std::atomic<bool> running = true;
    std::vector<std::thread> threads;
    for (int t = 0; t < 2; ++t)
    {
        threads.emplace_back([&]
        {
            while (running.load(std::memory_order_relaxed))
            {
                ref->IncRefNoValidation();          // changes only the reference-count half of the word
                ref->DecRefNoValidation();
            }
        });
    }

    constexpr int Uniquifies = 20000;
    int failures = 0;
    for (int i = 0; i < Uniquifies; ++i)
    {
        if (!table.UniquifyHandle(handle))
        {
            ++failures;
        }
    }

    running = false;
    for (std::thread & t : threads) { t.join(); }

    EXPECT_EQ(failures, 0) << "UniquifyHandle failed while only the reference count was changing";
    ASSERT_TRUE(table.ResolveHandle(handle));
    EXPECT_EQ(*table.ResolveHandle(handle), 5);

    std::uint32_t count = 99;
    BlockTableGenerationRefCount * after = table.GetGenerationPointer(handle);
    ASSERT_TRUE(after);
    EXPECT_TRUE(after->DecRef(handle.m_Generation, count)) << "the held reference must survive uniquifying";
    EXPECT_EQ(count, 0u);
}
