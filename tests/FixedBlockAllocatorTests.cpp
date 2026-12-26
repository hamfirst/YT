module;

#include <gtest/gtest.h>
#include <thread>
#include <vector>
#include <atomic>
#include <random>
#include <set>

module YT:FixedBlockAllocatorTests;

import :FixedBlockAllocator;
import :Types;

namespace YT::Tests
{
    class FixedBlockAllocatorTest : public ::testing::Test
    {
	public:
		FixedBlockAllocatorTest() : allocator(128, 1024) { }
    protected:

        FixedBlockAllocator<uint64_t> allocator;
    };

    // Basic functionality tests
    TEST_F(FixedBlockAllocatorTest, BasicAllocation)
    {
        void* ptr = allocator.Allocate();
        ASSERT_NE(ptr, nullptr);
        ASSERT_TRUE(allocator.Owns(ptr));
    }

    TEST_F(FixedBlockAllocatorTest, FreeAndReallocate)
    {
        void* ptr = allocator.Allocate();
        ASSERT_TRUE(allocator.Free(ptr));
        void* new_ptr = allocator.Allocate();
        ASSERT_EQ(ptr, new_ptr);
    }

    // max_size == 0 means "no limit": Free must accept blocks and Allocate must reuse them
    TEST(FixedBlockAllocatorUnlimitedTest, FreeAndReallocate)
    {
        FixedBlockAllocator<uint64_t> unlimited;
        void* ptr = unlimited.Allocate();
        ASSERT_NE(ptr, nullptr);
        ASSERT_TRUE(unlimited.Free(ptr));
        EXPECT_EQ(unlimited.Allocate(), ptr);
    }

    TEST(FixedBlockAllocatorUnlimitedTest, FreedBlocksAreReusedWithoutGrowing)
    {
        FixedBlockAllocator<uint64_t> unlimited(64);

        std::vector<void*> first;
        for (int i = 0; i < 64; ++i)
        {
            first.push_back(unlimited.Allocate());
        }
        for (void* ptr : first)
        {
            ASSERT_TRUE(unlimited.Free(ptr));
        }
        EXPECT_EQ(unlimited.GetFreeCount(), 64u);

        std::set<void*> original(first.begin(), first.end());
        for (int i = 0; i < 64; ++i)
        {
            EXPECT_TRUE(original.contains(unlimited.Allocate()));
        }
    }

    TEST_F(FixedBlockAllocatorTest, MaxSizeAllocation)
    {
        std::vector<void*> ptrs;
        for (int i = 0; i < 1024; ++i)
        {
            void* ptr = allocator.Allocate();
            ASSERT_NE(ptr, nullptr);
            ptrs.push_back(ptr);
        }
		ASSERT_EQ(allocator.Allocate(), nullptr);

        for (void* ptr : ptrs)
        {
			ASSERT_TRUE(allocator.Owns(ptr));
            ASSERT_TRUE(allocator.Free(ptr));
        }
    }

    TEST_F(FixedBlockAllocatorTest, InvalidFree)
    {
        int value = 42;
        ASSERT_FALSE(allocator.Owns(&value));
    }

    TEST_F(FixedBlockAllocatorTest, NullFree)
    {
        ASSERT_FALSE(allocator.Free(nullptr));
    }

    // Growth tests
    TEST_F(FixedBlockAllocatorTest, Growth)
    {
        std::vector<void*> ptrs;
        for (int i = 0; i < 256; ++i)
        {
            void* ptr = allocator.Allocate();
            ASSERT_NE(ptr, nullptr);
            ptrs.push_back(ptr);
        }

        for (void* ptr : ptrs)
        {
            ASSERT_TRUE(allocator.Free(ptr));
        }
    }

    // Move tests
    TEST_F(FixedBlockAllocatorTest, MoveConstructor)
    {
        void* ptr = allocator.Allocate();
        FixedBlockAllocator<uint64_t> moved(std::move(allocator));
        ASSERT_TRUE(moved.Owns(ptr));
        ASSERT_FALSE(allocator.Owns(ptr));
    }

    TEST_F(FixedBlockAllocatorTest, MoveAssignment)
    {
        void* ptr = allocator.Allocate();
        FixedBlockAllocator<uint64_t> moved(64);
        moved = std::move(allocator);
        ASSERT_TRUE(moved.Owns(ptr));
        ASSERT_FALSE(allocator.Owns(ptr));
    }

    // ThreadSafeFixedBlockAllocator tests
    class ThreadSafeFixedBlockAllocatorTest : public ::testing::Test
    {
    protected:

        ThreadSafeFixedBlockAllocator<uint64_t> allocator;
    };

    TEST_F(ThreadSafeFixedBlockAllocatorTest, BasicAllocation)
    {
        void* ptr = allocator.Allocate();
        ASSERT_NE(ptr, nullptr);
        ASSERT_TRUE(allocator.Owns(ptr));
    }

    TEST_F(ThreadSafeFixedBlockAllocatorTest, ConcurrentAllocation)
    {
        const int num_threads = 4;
        const int allocations_per_thread = 1000;
        std::vector<std::thread> threads;
        std::atomic<int> success_count{0};

        for (int i = 0; i < num_threads; ++i)
        {
            threads.emplace_back([&]()
            {
                for (int j = 0; j < allocations_per_thread; ++j)
                {
                    void* ptr = allocator.Allocate();
                    if (ptr != nullptr)
                    {
                        success_count++;
                        allocator.Free(ptr);
                    }
                }
            });
        }

        for (auto& thread : threads)
        {
            thread.join();
        }

        ASSERT_GT(success_count, 0);
    }

    TEST_F(ThreadSafeFixedBlockAllocatorTest, InvalidFree)
    {
        int value = 42;
        ASSERT_FALSE(allocator.Owns(&value));
    }

    // ThreadCachedFixedBlockAllocator tests
    class ThreadCachedFixedBlockAllocatorTest : public ::testing::Test
    {
    protected:

        ThreadCachedFixedBlockAllocator<uint64_t, 128, 512> allocator;
    };

    TEST_F(ThreadCachedFixedBlockAllocatorTest, BasicAllocation)
    {
        void* ptr = allocator.Allocate();
        ASSERT_NE(ptr, nullptr);
        allocator.Free(ptr);
    }

    TEST_F(ThreadCachedFixedBlockAllocatorTest, ThreadLocalAllocation)
    {
        const int num_threads = 4;
        const int allocations_per_thread = 1000;
        std::vector<std::thread> threads;
        std::atomic<int> success_count{0};

        for (int i = 0; i < num_threads; ++i)
        {
            threads.emplace_back([&]()
            {
                allocator.MakeLocalAllocator();
                std::vector<void*> ptrs;
                for (int j = 0; j < allocations_per_thread; ++j)
                {
                    void* ptr = allocator.Allocate();
                    if (ptr != nullptr)
                    {
                        success_count++;
                        ptrs.push_back(ptr);
                    }
                }

                for (void* ptr : ptrs)
                {
                    allocator.Free(ptr);
                }
            });
        }

        for (auto& thread : threads)
        {
            thread.join();
        }

        ASSERT_GT(success_count, 0);
    }

    TEST_F(ThreadCachedFixedBlockAllocatorTest, MemoryRebalancing)
    {
        // Allocate from multiple threads to create imbalance
        const int num_threads = 4;
        const int allocations_per_thread = 1000;
        std::vector<std::thread> threads;

        for (int i = 0; i < num_threads; ++i)
        {
            threads.emplace_back([&]()
            {
                allocator.MakeLocalAllocator();
                std::vector<void*> ptrs;
                for (int j = 0; j < allocations_per_thread; ++j)
                {
                    void* ptr = allocator.Allocate();
                    if (ptr != nullptr)
                    {
                        ptrs.push_back(ptr);
                    }
                }

                // Free some but not all allocations to create imbalance
                std::random_device rd;
                std::mt19937 gen(rd());
                std::uniform_int_distribution<> dis(0, ptrs.size() - 1);

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"   // int loop counter against size(); always small here
                for (int j = 0; j < ptrs.size() / 2; ++j)
#pragma GCC diagnostic pop
                {
                    int index = dis(gen);
                    allocator.Free(ptrs[index]);
                    ptrs[index] = nullptr;
                }
            });
        }

        for (auto& thread : threads)
        {
            thread.join();
        }

        // Rebalance memory
        allocator.RebalanceMemory();

        // Verify we can still allocate
        void* ptr = allocator.Allocate();
        ASSERT_NE(ptr, nullptr);
        allocator.Free(ptr);
    }

    // ---------------------------------------------------------------------------------------------
    // Thread exit. Each test uses its own specialization: only one instance of a specialization may
    // be alive at a time, and the fixture above already holds one of <uint64_t, 128, 512>.

    // A thread's cache must go back to the shared pool when the thread exits. Before that was fixed,
    // every thread that started and stopped stranded its cache's blocks, so the pool kept growing
    // until it hit its growth limit and terminated (it took about 190 job-system restarts).
    TEST(ThreadCachedFixedBlockAllocatorThreadExitTest, ExitingThreadsReturnTheirCaches)
    {
        constexpr std::size_t InitialPerThread = 64;
        constexpr int NumThreads = 50;
        ThreadCachedFixedBlockAllocator<uint64_t, InitialPerThread, 256> allocator;

        // Threads run one after another; each takes a full cache, uses every block in it, and exits.
        std::set<void *> every_block_seen;
        for (int thread_index = 0; thread_index < NumThreads; ++thread_index)
        {
            std::vector<void *> blocks;
            std::thread thread([&]()
            {
                allocator.MakeLocalAllocator();
                for (std::size_t i = 0; i < InitialPerThread; ++i)
                {
                    blocks.push_back(allocator.Allocate());
                }
                for (void * block : blocks)
                {
                    allocator.Free(block);
                }
            });
            thread.join();
            every_block_seen.insert(blocks.begin(), blocks.end());
        }

        // If exiting threads return their caches, later threads keep reusing the same few blocks. If
        // they don't, every thread needs fresh ones and the count grows by a full cache per thread.
        EXPECT_LE(every_block_seen.size(), 4 * InitialPerThread)
            << "exiting threads did not return their cached blocks to the shared pool";
    }

    // A thread can outlive an allocator instance it used. Destroying the instance must clear that
    // thread's cache pointer and release guard, or the guard would tear down the destroyed instance
    // when the thread exits (this crashed at process exit when the main thread did it).
    TEST(ThreadCachedFixedBlockAllocatorThreadExitTest, ThreadOutlivingAllocatorExitsCleanly)
    {
        std::thread thread([]()
        {
            {
                ThreadCachedFixedBlockAllocator<uint64_t, 16, 64> first;
                first.MakeLocalAllocator();
                void * block = first.Allocate();
                ASSERT_NE(block, nullptr);
                first.Free(block);
            }

            // A later instance of the same specialization on the same thread must start clean
            {
                ThreadCachedFixedBlockAllocator<uint64_t, 16, 64> second;
                second.MakeLocalAllocator();
                void * block = second.Allocate();
                ASSERT_NE(block, nullptr);
                second.Free(block);
            }
        });

        thread.join();      // the thread's release guard runs here; it must not touch either instance
        SUCCEED();
    }

    // Freeing a block after the thread's cache has been torn down (for example from another
    // thread_local's destructor during thread exit) must fall back to the shared pool.
    TEST(ThreadCachedFixedBlockAllocatorThreadExitTest, FreeAfterTeardownGoesToSharedPool)
    {
        ThreadCachedFixedBlockAllocator<uint64_t, 8, 32> allocator;

        std::thread thread([&]()
        {
            allocator.MakeLocalAllocator();
            void * block = allocator.Allocate();
            ASSERT_NE(block, nullptr);

            allocator.Teardown();
            allocator.Free(block);      // no local cache any more: must not fail its contract
        });
        thread.join();

        // The allocator is destroyed here, on the main thread; its check that no other thread still
        // has a cache in it must pass now that the worker has exited.
        SUCCEED();
    }
}
