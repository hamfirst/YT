module;

#include <gtest/gtest.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

module YT:JobManagerTests;

import :Types;
import :JobTypes;
import :Wait;
import :Coroutine;
import :JobManager;
import :BackgroundTaskManager;

// Randomized stress tests for JobManager + CoroBundle.
//
// Every value is derived deterministically from a seed, so each test computes the expected
// result serially and compares it to what the job system produced. Coroutine bodies also
// record any time they run on the wrong kind of thread.
//
// Environment variables:
//   YT_STRESS_SCALE    multiplies iteration counts (default 1)
//   YT_STRESS_TIMEOUT  seconds before a test is considered deadlocked and aborts (default 60)
//
// Build with -DYT_TSAN=ON to run under ThreadSanitizer.

namespace YT
{
    namespace
    {
        std::thread::id g_TestMainThread;

        std::atomic<int> g_JobContextViolations = 0;
        std::atomic<int> g_MainThreadViolations = 0;
        std::atomic<int> g_BackgroundViolations = 0;

        int GetEnvInt(const char * name, int default_value)
        {
            if (const char * value = std::getenv(name))
            {
                int parsed = std::atoi(value);
                if (parsed > 0)
                {
                    return parsed;
                }
            }
            return default_value;
        }

        int Scale()
        {
            static int scale = GetEnvInt("YT_STRESS_SCALE", 1);
            return scale;
        }

        // Aborts the process if a test runs longer than the timeout. A hang in a job system
        // is almost always a deadlock, and aborting gives a core dump / stack instead of a stuck CI run.
        class Watchdog
        {
        public:
            explicit Watchdog(const char * name)
                : m_Thread([this, name, seconds = GetEnvInt("YT_STRESS_TIMEOUT", 60)]
                {
                    std::unique_lock lock(m_Mutex);
                    if (!m_Condition.wait_for(lock, std::chrono::seconds(seconds), [this] { return m_Done; }))
                    {
                        std::fprintf(stderr, "\n[watchdog] %s did not finish within %d s (deadlock?) - aborting\n", name, seconds);
                        std::fflush(stderr);
                        std::abort();
                    }
                })
            {
            }

            ~Watchdog()
            {
                {
                    std::lock_guard lock(m_Mutex);
                    m_Done = true;
                }
                m_Condition.notify_one();
                m_Thread.join();
            }

        private:
            std::mutex m_Mutex;
            std::condition_variable m_Condition;
            bool m_Done = false;
            std::thread m_Thread;
        };

        // ---------------------------------------------------------------------------------------
        // Deterministic helpers

        constexpr std::uint64_t Mix(std::uint64_t x) noexcept
        {
            // splitmix64 finalizer
            x += 0x9e3779b97f4a7c15ull;
            x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
            x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
            return x ^ (x >> 31);
        }

        constexpr std::uint64_t BusyWork(std::uint64_t x, int iterations) noexcept
        {
            for (int i = 0; i < iterations; ++i)
            {
                x = Mix(x);
            }
            return x;
        }

        constexpr int WorkFor(std::uint64_t x) noexcept
        {
            return static_cast<int>(Mix(x + 7) % 64);
        }

        // What AwaitingValue produces: one Mix on a background thread, one on the main thread.
        constexpr std::uint64_t ExpectedAwaitingValue(std::uint64_t x) noexcept
        {
            return Mix(Mix(x));
        }

        // ---------------------------------------------------------------------------------------
        // Thread checks

        void CheckJobContext() noexcept
        {
            // Job coroutines run on a worker, or on main when main helps (or outside a burst).
            ThreadContextType context = GetCurrentThreadContext();
            if (context != ThreadContextType::Job && context != ThreadContextType::Main)
            {
                g_JobContextViolations.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void CheckMainThread() noexcept
        {
            if (std::this_thread::get_id() != g_TestMainThread ||
                GetCurrentThreadContext() != ThreadContextType::Main)
            {
                g_MainThreadViolations.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void CheckBackgroundThread() noexcept
        {
            if (std::this_thread::get_id() == g_TestMainThread ||
                GetCurrentThreadContext() != ThreadContextType::Background)
            {
                g_BackgroundViolations.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // ---------------------------------------------------------------------------------------
        // Coroutines

        BackgroundTask<std::uint64_t> BackgroundValue(std::uint64_t x)
        {
            CheckBackgroundThread();
            co_return Mix(x);
        }

        MainThreadTask<std::uint64_t> MainValue(std::uint64_t x)
        {
            CheckMainThread();
            co_return Mix(x);
        }

        JobCoro<std::uint64_t> LeafJob(std::uint64_t x)
        {
            CheckJobContext();
            co_return BusyWork(x, WorkFor(x));
        }

        // A job that hops to a background thread and to the main thread and back.
        JobCoro<std::uint64_t> AwaitingJob(std::uint64_t x)
        {
            CheckJobContext();
            std::uint64_t a = co_await BackgroundValue(x);
            CheckJobContext();
            std::uint64_t b = co_await MainValue(a);
            CheckJobContext();
            co_return b;
        }

        // ---------------------------------------------------------------------------------------
        // Random job tree with nested bundles

        struct TreeParams
        {
            std::uint64_t m_Seed = 0;
            int m_MaxDepth = 0;
            int m_MaxFanout = 0;
            int m_AwaitOneIn = 0;   // 0 = never await other threads
        };

        std::uint64_t ChildId(std::uint64_t node, int index) noexcept
        {
            return Mix(node * 31 + static_cast<std::uint64_t>(index) + 1);
        }

        int FanoutFor(std::uint64_t node, int depth, const TreeParams & params) noexcept
        {
            if (depth >= params.m_MaxDepth)
            {
                return 0;
            }
            return static_cast<int>(Mix(node ^ params.m_Seed) % static_cast<std::uint64_t>(params.m_MaxFanout + 1));
        }

        bool ShouldAwait(std::uint64_t node, const TreeParams & params) noexcept
        {
            return params.m_AwaitOneIn > 0 &&
                Mix(node + params.m_Seed + 13) % static_cast<std::uint64_t>(params.m_AwaitOneIn) == 0;
        }

        std::uint64_t ExpectedTree(std::uint64_t node, int depth, const TreeParams & params) noexcept
        {
            std::uint64_t value = ShouldAwait(node, params) ? ExpectedAwaitingValue(node) : BusyWork(node, WorkFor(node));

            int fanout = FanoutFor(node, depth, params);
            for (int i = 0; i < fanout; ++i)
            {
                value += ExpectedTree(ChildId(node, i), depth + 1, params);
            }
            return value;
        }

        JobCoro<std::uint64_t> TreeJob(std::uint64_t node, int depth, const TreeParams * params)
        {
            CheckJobContext();

            std::uint64_t value;
            if (ShouldAwait(node, *params))
            {
                std::uint64_t a = co_await BackgroundValue(node);
                CheckJobContext();
                value = co_await MainValue(a);
                CheckJobContext();
            }
            else
            {
                value = BusyWork(node, WorkFor(node));
            }

            int fanout = FanoutFor(node, depth, *params);
            if (fanout > 0)
            {
                CoroBundle<std::uint64_t> children;
                children.Reserve(static_cast<std::size_t>(fanout));
                for (int i = 0; i < fanout; ++i)
                {
                    children.PushJob(TreeJob(ChildId(node, i), depth + 1, params));
                }
                co_await children;      // suspend instead of blocking: blocking waits are main-thread only
                CheckJobContext();

                for (int i = 0; i < fanout; ++i)
                {
                    value += children[static_cast<std::size_t>(i)];
                }
            }

            co_return value;
        }

        void ExpectNoThreadViolations()
        {
            EXPECT_EQ(g_JobContextViolations.load(), 0) << "job coroutine resumed on a non-job, non-main thread";
            EXPECT_EQ(g_MainThreadViolations.load(), 0) << "MainThreadTask ran off the main thread";
            EXPECT_EQ(g_BackgroundViolations.load(), 0) << "BackgroundTask ran off a background thread";
        }
    }

    class JobManagerStressTest : public ::testing::Test
    {
    protected:
        // Mirrors the job-system part of Init() (src/Init/InitImpl.cpp). gtest runs this on the
        // main thread, which CreateJobManager requires: it makes the calling thread job thread 0.
        static void SetUpTestSuite()
        {
            InitWait();
            SetCurrentThreadContext(ThreadContextType::Main);
            g_TestMainThread = std::this_thread::get_id();

            ASSERT_TRUE(JobManager::CreateJobManager());
            ASSERT_TRUE(BackgroundTaskManager::CreateBackgroundTaskManager());
        }

        static void TearDownTestSuite()
        {
            g_BackgroundTaskManager.reset();
            g_JobManager.reset();
        }

        void SetUp() override
        {
            g_JobContextViolations = 0;
            g_MainThreadViolations = 0;
            g_BackgroundViolations = 0;
        }

        void TearDown() override
        {
            ExpectNoThreadViolations();
        }
    };

    TEST_F(JobManagerStressTest, EmptyBundle)
    {
        Watchdog watchdog("EmptyBundle");

        CoroBundle<std::uint64_t> bundle;
        bundle.WaitForCompletion();
    }

    TEST_F(JobManagerStressTest, FlatBundles)
    {
        Watchdog watchdog("FlatBundles");

        const int iterations = 200 * Scale();
        for (int iteration = 0; iteration < iterations; ++iteration)
        {
            std::uint64_t seed = Mix(static_cast<std::uint64_t>(iteration) + 1);
            std::size_t count = 1 + Mix(seed) % 2000;

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                bundle.PushJob(LeafJob(seed + i));
            }
            bundle.WaitForCompletion();

            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint64_t x = seed + i;
                ASSERT_EQ(bundle[i], BusyWork(x, WorkFor(x))) << "iteration " << iteration << " job " << i;
            }
        }
    }

    // Many tiny bundles back to back: hammers the burst start/stop path and the semaphore.
    TEST_F(JobManagerStressTest, RapidBursts)
    {
        Watchdog watchdog("RapidBursts");

        const int iterations = 5000 * Scale();
        for (int iteration = 0; iteration < iterations; ++iteration)
        {
            std::uint64_t seed = Mix(static_cast<std::uint64_t>(iteration) + 0x1000);
            std::size_t count = 1 + Mix(seed) % (2 * Threading::NumJobThreads);

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                bundle.PushJob(LeafJob(seed + i));
            }
            bundle.WaitForCompletion();

            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint64_t x = seed + i;
                ASSERT_EQ(bundle[i], BusyWork(x, WorkFor(x))) << "iteration " << iteration << " job " << i;
            }
        }
    }

    // Bundles holding all three kinds of coroutine directly.
    TEST_F(JobManagerStressTest, MixedContextBundles)
    {
        Watchdog watchdog("MixedContextBundles");

        const int iterations = 200 * Scale();
        for (int iteration = 0; iteration < iterations; ++iteration)
        {
            std::uint64_t seed = Mix(static_cast<std::uint64_t>(iteration) + 0x2000);
            std::size_t count = 1 + Mix(seed) % 64;

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint64_t x = seed + i;
                switch (Mix(x) % 3)
                {
                case 0: bundle.PushJob(LeafJob(x)); break;
                case 1: bundle.PushJob(BackgroundValue(x)); break;
                default: bundle.PushJob(MainValue(x)); break;
                }
            }
            bundle.WaitForCompletion();

            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint64_t x = seed + i;
                std::uint64_t expected = (Mix(x) % 3 == 0) ? BusyWork(x, WorkFor(x)) : Mix(x);
                ASSERT_EQ(bundle[i], expected) << "iteration " << iteration << " item " << i;
            }
        }
    }

    // Bundles with only background work take the WaitForAddr path instead of the job spin.
    TEST_F(JobManagerStressTest, BackgroundOnlyBundles)
    {
        Watchdog watchdog("BackgroundOnlyBundles");

        const int iterations = 200 * Scale();
        for (int iteration = 0; iteration < iterations; ++iteration)
        {
            std::uint64_t seed = Mix(static_cast<std::uint64_t>(iteration) + 0x3000);
            std::size_t count = 1 + Mix(seed) % 32;

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                bundle.PushJob(BackgroundValue(seed + i));
            }
            bundle.WaitForCompletion();

            for (std::size_t i = 0; i < count; ++i)
            {
                ASSERT_EQ(bundle[i], Mix(seed + i)) << "iteration " << iteration << " item " << i;
            }
        }
    }

    // Jobs that hop to background and main threads mid-burst (external job queue, main queue).
    TEST_F(JobManagerStressTest, JobsAwaitingOtherThreads)
    {
        Watchdog watchdog("JobsAwaitingOtherThreads");

        const int iterations = 100 * Scale();
        for (int iteration = 0; iteration < iterations; ++iteration)
        {
            std::uint64_t seed = Mix(static_cast<std::uint64_t>(iteration) + 0x4000);
            std::size_t count = 1 + Mix(seed) % 256;

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint64_t x = seed + i;
                if (Mix(x) % 2 == 0)
                {
                    bundle.PushJob(AwaitingJob(x));
                }
                else
                {
                    bundle.PushJob(LeafJob(x));
                }
            }
            bundle.WaitForCompletion();

            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint64_t x = seed + i;
                std::uint64_t expected = (Mix(x) % 2 == 0) ? ExpectedAwaitingValue(x) : BusyWork(x, WorkFor(x));
                ASSERT_EQ(bundle[i], expected) << "iteration " << iteration << " job " << i;
            }
        }
    }

    // Broad random trees of nested bundles. Pure job work: no hops to other threads.
    TEST_F(JobManagerStressTest, NestedTrees)
    {
        Watchdog watchdog("NestedTrees");

        const int iterations = 30 * Scale();
        for (int iteration = 0; iteration < iterations; ++iteration)
        {
            TreeParams params;
            params.m_Seed = Mix(static_cast<std::uint64_t>(iteration) + 0x5000);
            params.m_MaxDepth = 4;
            params.m_MaxFanout = 6;
            params.m_AwaitOneIn = 0;

            constexpr std::size_t Roots = 8;

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(Roots);
            for (std::size_t i = 0; i < Roots; ++i)
            {
                bundle.PushJob(TreeJob(params.m_Seed + i, 0, &params));
            }
            bundle.WaitForCompletion();

            for (std::size_t i = 0; i < Roots; ++i)
            {
                ASSERT_EQ(bundle[i], ExpectedTree(params.m_Seed + i, 0, params)) << "iteration " << iteration << " root " << i;
            }
        }
    }

    // Nested trees where some nodes also hop to background and main threads before
    // creating their child bundles.
    TEST_F(JobManagerStressTest, NestedTreesAwaitingOtherThreads)
    {
        Watchdog watchdog("NestedTreesAwaitingOtherThreads");

        const int iterations = 30 * Scale();
        for (int iteration = 0; iteration < iterations; ++iteration)
        {
            TreeParams params;
            params.m_Seed = Mix(static_cast<std::uint64_t>(iteration) + 0x6000);
            params.m_MaxDepth = 4;
            params.m_MaxFanout = 6;
            params.m_AwaitOneIn = 8;

            constexpr std::size_t Roots = 8;

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(Roots);
            for (std::size_t i = 0; i < Roots; ++i)
            {
                bundle.PushJob(TreeJob(params.m_Seed + i, 0, &params));
            }
            bundle.WaitForCompletion();

            for (std::size_t i = 0; i < Roots; ++i)
            {
                ASSERT_EQ(bundle[i], ExpectedTree(params.m_Seed + i, 0, params)) << "iteration " << iteration << " root " << i;
            }
        }
    }

    // Destroys the job manager immediately after a bundle completes, while workers are still inside
    // their spin budget. A worker that misses the destructor's wake and then parks would hang join().
    TEST_F(JobManagerStressTest, ShutdownRightAfterWork)
    {
        Watchdog watchdog("ShutdownRightAfterWork");

        // Each JobManager's threads take blocks from the global coroutine allocator that are never
        // returned, so keep the number of managers created here well below its capacity.
        constexpr int Iterations = 300;
        constexpr std::uint64_t JobsPerBundle = 8;

        for (int iteration = 0; iteration < Iterations; ++iteration)
        {
            g_JobManager.reset();
            ASSERT_TRUE(JobManager::CreateJobManager());

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(JobsPerBundle);
            for (std::uint64_t i = 0; i < JobsPerBundle; ++i)
            {
                bundle.PushJob(LeafJob(static_cast<std::uint64_t>(iteration) * JobsPerBundle + i));
            }
            bundle.WaitForCompletion();
        }
    }

    // ---------------------------------------------------------------------------------------
    // co_await CoroBundle: coroutines suspend on a bundle instead of blocking a thread
    JobCoro<std::uint64_t> AwaitEmptyBundle()
    {
        CoroBundle<std::uint64_t> bundle;
        co_await bundle;                                   // await_ready path: nothing to wait for
        co_return 7;
    }

    JobCoro<std::uint64_t> JobSumOfLeaves(std::uint64_t base, std::uint64_t count)
    {
        CoroBundle<std::uint64_t> leaves;
        leaves.Reserve(count);
        for (std::uint64_t i = 0; i < count; ++i)
        {
            leaves.PushJob(LeafJob(base + i));
        }
        co_await leaves;
        CheckJobContext();

        std::uint64_t sum = 0;
        for (std::uint64_t i = 0; i < count; ++i)
        {
            sum += leaves[i];
        }
        co_return sum;
    }

    JobCoro<std::uint64_t> AwaitTree(std::uint64_t node, int depth)
    {
        std::uint64_t value = Mix(node);
        if (depth < 4)
        {
            CoroBundle<std::uint64_t> children;
            children.Reserve(3);
            for (std::uint64_t i = 0; i < 3; ++i)
            {
                children.PushJob(AwaitTree(node * 3 + i + 1, depth + 1));
            }
            co_await children;
            CheckJobContext();
            for (std::uint64_t i = 0; i < 3; ++i)
            {
                value += children[i];
            }
        }
        co_return value;
    }

    std::uint64_t ExpectedAwaitTree(std::uint64_t node, int depth)
    {
        std::uint64_t value = Mix(node);
        if (depth < 4)
        {
            for (std::uint64_t i = 0; i < 3; ++i)
            {
                value += ExpectedAwaitTree(node * 3 + i + 1, depth + 1);
            }
        }
        return value;
    }

    BackgroundTask<std::uint64_t> BackgroundAwaitsJobs(std::uint64_t x)
    {
        CoroBundle<std::uint64_t> jobs;
        jobs.Reserve(4);
        for (std::uint64_t i = 0; i < 4; ++i)
        {
            jobs.PushJob(AwaitingJob(x + i));              // each job co_awaits background + main work
        }
        co_await jobs;
        CheckBackgroundThread();

        std::uint64_t sum = 0;
        for (std::uint64_t i = 0; i < 4; ++i)
        {
            sum += jobs[i];
        }
        co_return sum;
    }

    MainThreadTask<std::uint64_t> MainAwaitsJobs(std::uint64_t x)
    {
        CoroBundle<std::uint64_t> jobs;
        jobs.Reserve(8);
        for (std::uint64_t i = 0; i < 8; ++i)
        {
            jobs.PushJob(LeafJob(x + i));
        }
        co_await jobs;
        CheckMainThread();

        std::uint64_t sum = 0;
        for (std::uint64_t i = 0; i < 8; ++i)
        {
            sum += jobs[i];
        }
        co_return sum;
    }

    TEST_F(JobManagerStressTest, AwaitEmptyBundle)
    {
        Watchdog watchdog("AwaitEmptyBundle");
        CoroBundle<std::uint64_t> bundle;
        bundle.Reserve(1);
        bundle.PushJob(AwaitEmptyBundle());
        bundle.WaitForCompletion();
        EXPECT_EQ(bundle[0], 7u);
    }

    TEST_F(JobManagerStressTest, JobAwaitsBundle)
    {
        Watchdog watchdog("JobAwaitsBundle");
        for (int iteration = 0; iteration < 200; ++iteration)
        {
            const std::uint64_t base = static_cast<std::uint64_t>(iteration) * 1000;
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(16);
            for (std::uint64_t r = 0; r < 16; ++r)
            {
                bundle.PushJob(JobSumOfLeaves(base + r * 100, 32));
            }
            bundle.WaitForCompletion();
            for (std::uint64_t r = 0; r < 16; ++r)
            {
                std::uint64_t expected = 0;
                for (std::uint64_t i = 0; i < 32; ++i) expected += BusyWork(base + r * 100 + i, WorkFor(base + r * 100 + i));
                ASSERT_EQ(bundle[r], expected) << "iteration " << iteration << " root " << r;
            }
        }
    }

    TEST_F(JobManagerStressTest, NestedAwaitTree)
    {
        Watchdog watchdog("NestedAwaitTree");
        for (int iteration = 0; iteration < 50; ++iteration)
        {
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(4);
            for (std::uint64_t r = 0; r < 4; ++r)
            {
                bundle.PushJob(AwaitTree(static_cast<std::uint64_t>(iteration) * 17 + r, 0));
            }
            bundle.WaitForCompletion();
            for (std::uint64_t r = 0; r < 4; ++r)
            {
                ASSERT_EQ(bundle[r], ExpectedAwaitTree(static_cast<std::uint64_t>(iteration) * 17 + r, 0));
            }
        }
    }

    // More background tasks than background threads, each awaiting jobs that need background work.
    // A blocking wait here would occupy every background thread and deadlock.
    TEST_F(JobManagerStressTest, BackgroundAwaitsBundleNoStarvation)
    {
        Watchdog watchdog("BackgroundAwaitsBundleNoStarvation");
        constexpr std::uint64_t Tasks = 64;
        for (int iteration = 0; iteration < 20; ++iteration)
        {
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(Tasks);
            for (std::uint64_t t = 0; t < Tasks; ++t)
            {
                bundle.PushJob(BackgroundAwaitsJobs(t * 10 + static_cast<std::uint64_t>(iteration)));
            }
            bundle.WaitForCompletion();
            for (std::uint64_t t = 0; t < Tasks; ++t)
            {
                std::uint64_t x = t * 10 + static_cast<std::uint64_t>(iteration);
                std::uint64_t expected = 0;
                for (std::uint64_t i = 0; i < 4; ++i) expected += Mix(Mix(x + i));
                ASSERT_EQ(bundle[t], expected);
            }
        }
    }

    TEST_F(JobManagerStressTest, MainTaskAwaitsBundle)
    {
        Watchdog watchdog("MainTaskAwaitsBundle");
        for (int iteration = 0; iteration < 100; ++iteration)
        {
            const std::uint64_t base = static_cast<std::uint64_t>(iteration) * 100;
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(4);
            for (std::uint64_t r = 0; r < 4; ++r)
            {
                bundle.PushJob(MainAwaitsJobs(base + r * 10));
            }
            bundle.WaitForCompletion();
            for (std::uint64_t r = 0; r < 4; ++r)
            {
                std::uint64_t expected = 0;
                for (std::uint64_t i = 0; i < 8; ++i) expected += BusyWork(base + r * 10 + i, WorkFor(base + r * 10 + i));
                ASSERT_EQ(bundle[r], expected);
            }
        }
    }

    // ---------------------------------------------------------------------------------------
    // Main-thread parking: WaitForCompletion spins for MainThreadWaitSpinBudget, then sleeps on the
    // main-thread wake word. These jobs take far longer than the spin budget, so the main thread is
    // guaranteed to park. A missing wake-up hangs the test and the watchdog aborts it.

    constexpr auto SlowJobDelay = std::chrono::milliseconds(5);
    static_assert(SlowJobDelay > MainThreadWaitSpinBudget * 10, "slow jobs must outlast the main thread's spin");

    JobCoro<std::uint64_t> SlowJob(std::uint64_t x)
    {
        CheckJobContext();
        std::this_thread::sleep_for(SlowJobDelay);
        co_return Mix(x);
    }

    // Sleeps until the main thread has parked, then hops to the main thread. The bundle can't
    // complete until MainValue runs, so only the queue push's wake-up can get the main thread going.
    JobCoro<std::uint64_t> SlowJobThenMain(std::uint64_t x)
    {
        CheckJobContext();
        std::this_thread::sleep_for(SlowJobDelay);
        std::uint64_t value = co_await MainValue(x);
        CheckJobContext();
        co_return value;
    }

    // Woken by the last job's completion (WakeMainThreadBit).
    TEST_F(JobManagerStressTest, ParkedMainThreadWokenByCompletion)
    {
        Watchdog watchdog("ParkedMainThreadWokenByCompletion");
        for (int iteration = 0; iteration < 20; ++iteration)
        {
            const std::uint64_t x = static_cast<std::uint64_t>(iteration);
            const auto start = std::chrono::steady_clock::now();

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(1);
            bundle.PushJob(SlowJob(x));
            bundle.WaitForCompletion();

            EXPECT_GE(std::chrono::steady_clock::now() - start, SlowJobDelay);
            ASSERT_EQ(bundle[0], Mix(x)) << "iteration " << iteration;
        }
    }

    // Several slow jobs finishing at roughly the same time: only the last completion wakes the
    // main thread, earlier ones must not leave it waiting.
    TEST_F(JobManagerStressTest, ParkedMainThreadWokenByLastOfManyCompletions)
    {
        Watchdog watchdog("ParkedMainThreadWokenByLastOfManyCompletions");
        constexpr std::uint64_t Jobs = Threading::NumJobThreads * 2;
        for (int iteration = 0; iteration < 10; ++iteration)
        {
            const std::uint64_t base = static_cast<std::uint64_t>(iteration) * 100;
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(Jobs);
            for (std::uint64_t i = 0; i < Jobs; ++i)
            {
                bundle.PushJob(SlowJob(base + i));
            }
            bundle.WaitForCompletion();

            for (std::uint64_t i = 0; i < Jobs; ++i)
            {
                ASSERT_EQ(bundle[i], Mix(base + i)) << "iteration " << iteration << " job " << i;
            }
        }
    }

    // Woken by a main-thread queue push while parked on a bundle that isn't finished.
    TEST_F(JobManagerStressTest, ParkedMainThreadWokenByQueuePush)
    {
        Watchdog watchdog("ParkedMainThreadWokenByQueuePush");
        for (int iteration = 0; iteration < 20; ++iteration)
        {
            const std::uint64_t x = static_cast<std::uint64_t>(iteration) * 7;

            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(1);
            bundle.PushJob(SlowJobThenMain(x));
            bundle.WaitForCompletion();

            ASSERT_EQ(bundle[0], Mix(x)) << "iteration " << iteration;
        }
    }
}

namespace YT
{
    // ---------------------------------------------------------------------------------------
    // RunCoro: detached coroutines own themselves and free their frame on completion.
    // Every test waits with WaitForDetachedCoroutines() before returning, since the fixture
    // destroys the job managers between suites.

    std::atomic<int> g_DetachedRan = 0;
    std::atomic<int> g_DetachedHops = 0;
    std::atomic<int> g_DetachedParamsAlive = 0;

    // Counts live instances, including the moved-from temporaries at the call site
    struct DetachedParam
    {
        DetachedParam() noexcept { g_DetachedParamsAlive.fetch_add(1); }
        DetachedParam(const DetachedParam &) noexcept { g_DetachedParamsAlive.fetch_add(1); }
        DetachedParam(DetachedParam &&) noexcept { g_DetachedParamsAlive.fetch_add(1); }
        DetachedParam & operator=(const DetachedParam &) = default;
        DetachedParam & operator=(DetachedParam &&) = default;
        ~DetachedParam() { g_DetachedParamsAlive.fetch_sub(1); }
    };

    JobCoro<void> DetachedJob()
    {
        CheckJobContext();
        g_DetachedRan.fetch_add(1);
        co_return;
    }

    // Hops main -> job -> back to background, so the frame is resumed on three kinds of thread
    BackgroundTask<void> DetachedHopper(std::uint64_t x)
    {
        CheckBackgroundThread();
        std::uint64_t a = co_await MainValue(x);
        CheckBackgroundThread();
        std::uint64_t b = co_await LeafJob(a);
        CheckBackgroundThread();
        if (b == BusyWork(Mix(x), WorkFor(Mix(x))))
        {
            g_DetachedHops.fetch_add(1);
        }
    }

    // Started from the main thread, a main-thread task runs to completion inside RunCoro
    MainThreadTask<void> DetachedSynchronousMain()
    {
        CheckMainThread();
        g_DetachedRan.fetch_add(1);
        co_return;
    }

    // Parameters are copied into the frame and destroyed only when the frame is destroyed.
    // (Locals don't work for this: they die when the body finishes, before the final suspend.)
    JobCoro<void> DetachedWithParam([[maybe_unused]] DetachedParam param, std::uint64_t x)
    {
        co_await BackgroundValue(x);
        g_DetachedRan.fetch_add(1);
    }

    TEST_F(JobManagerStressTest, RunCoroJobs)
    {
        Watchdog watchdog("RunCoroJobs");
        g_DetachedRan = 0;

        constexpr int Count = 100;
        for (int i = 0; i < Count; ++i)
        {
            RunCoro(DetachedJob());
        }
        WaitForDetachedCoroutines();

        EXPECT_EQ(g_DetachedRan.load(), Count);
    }

    TEST_F(JobManagerStressTest, RunCoroHopsBetweenContexts)
    {
        Watchdog watchdog("RunCoroHopsBetweenContexts");
        g_DetachedHops = 0;

        constexpr int Count = 200;
        for (int i = 0; i < Count; ++i)
        {
            RunCoro(DetachedHopper(static_cast<std::uint64_t>(i)));
        }
        WaitForDetachedCoroutines();

        EXPECT_EQ(g_DetachedHops.load(), Count);
    }

    // The holder is deleted before RunCoro returns, so nothing may touch it after resuming
    TEST_F(JobManagerStressTest, RunCoroCompletesSynchronously)
    {
        Watchdog watchdog("RunCoroCompletesSynchronously");
        g_DetachedRan = 0;

        constexpr int Count = 50;
        for (int i = 0; i < Count; ++i)
        {
            RunCoro(DetachedSynchronousMain());
            EXPECT_EQ(g_DetachedRan.load(), i + 1) << "a main task started from main should finish inside RunCoro";
        }
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, RunCoroDestroysFrame)
    {
        Watchdog watchdog("RunCoroDestroysFrame");
        g_DetachedRan = 0;
        g_DetachedParamsAlive = 0;

        constexpr int Count = 100;
        for (int i = 0; i < Count; ++i)
        {
            RunCoro(DetachedWithParam(DetachedParam{}, static_cast<std::uint64_t>(i)));
        }
        WaitForDetachedCoroutines();

        EXPECT_EQ(g_DetachedRan.load(), Count);
        EXPECT_EQ(g_DetachedParamsAlive.load(), 0) << "detached coroutine frames were not destroyed";
    }
}

namespace YT
{
    // ---------------------------------------------------------------------------------------
    // CoroCounter: detached void jobs tracked by a shared count, waited on by blocking the main
    // thread or by co_await. Jobs free their own frames slightly *after* the count drops, so tests
    // that check frame destruction call WaitForDetachedCoroutines() first.

    std::atomic<int> g_CounterRan = 0;
    std::atomic<int> g_CounterParamsAlive = 0;

    struct CounterParam
    {
        CounterParam() noexcept { g_CounterParamsAlive.fetch_add(1); }
        CounterParam(const CounterParam &) noexcept { g_CounterParamsAlive.fetch_add(1); }
        CounterParam(CounterParam &&) noexcept { g_CounterParamsAlive.fetch_add(1); }
        CounterParam & operator=(const CounterParam &) = default;
        CounterParam & operator=(CounterParam &&) = default;
        ~CounterParam() { g_CounterParamsAlive.fetch_sub(1); }
    };

    JobCoro<void> CounterJob()
    {
        CheckJobContext();
        g_CounterRan.fetch_add(1);
        co_return;
    }

    // Writes a result through a pointer: plain memory, made visible to the waiter by the counter's
    // release/acquire, which is what TSan checks here.
    JobCoro<void> CounterLeafInto(std::uint64_t x, std::uint64_t * out)
    {
        CheckJobContext();
        *out = BusyWork(x, WorkFor(x));
        co_return;
    }

    // Hops to a background thread and the main thread before writing its result
    JobCoro<void> CounterAwaitingInto(std::uint64_t x, std::uint64_t * out)
    {
        std::uint64_t a = co_await BackgroundValue(x);
        CheckJobContext();
        *out = co_await MainValue(a);
    }

    BackgroundTask<void> CounterBackgroundJob()
    {
        CheckBackgroundThread();
        g_CounterRan.fetch_add(1);
        co_return;
    }

    MainThreadTask<void> CounterMainJob()
    {
        CheckMainThread();
        g_CounterRan.fetch_add(1);
        co_return;
    }

    JobCoro<void> CounterSlowJob()
    {
        std::this_thread::sleep_for(SlowJobDelay);
        g_CounterRan.fetch_add(1);
        co_return;
    }

    JobCoro<void> CounterJobWithParam([[maybe_unused]] CounterParam param, std::uint64_t x)
    {
        co_await BackgroundValue(x);
        g_CounterRan.fetch_add(1);
    }

    // Each node adds its children to the counter it belongs to. Safe while waiting: a running node
    // still holds its own count, so the counter can't reach zero before the children are added.
    JobCoro<void> CounterTreeNode(CoroCounter * counter, int depth)
    {
        CheckJobContext();
        g_CounterRan.fetch_add(1);
        if (depth < 5)
        {
            for (int child = 0; child < 3; ++child)
            {
                counter->PushJob(CounterTreeNode(counter, depth + 1));
            }
        }
        co_return;
    }

    constexpr int CounterTreeNodes = 1 + 3 + 9 + 27 + 81 + 243;   // depths 0..5, fan-out 3

    JobCoro<std::uint64_t> JobAwaitsCounter(std::uint64_t base)
    {
        constexpr std::size_t Leaves = 16;
        std::array<std::uint64_t, Leaves> results{};

        CoroCounter counter;
        for (std::size_t i = 0; i < Leaves; ++i)
        {
            counter.PushJob(CounterLeafInto(base + i, &results[i]));
        }
        co_await counter;
        CheckJobContext();

        std::uint64_t sum = 0;
        for (std::uint64_t value : results)
        {
            sum += value;
        }
        co_return sum;
    }

    std::uint64_t ExpectedJobAwaitsCounter(std::uint64_t base)
    {
        std::uint64_t sum = 0;
        for (std::uint64_t i = 0; i < 16; ++i)
        {
            sum += BusyWork(base + i, WorkFor(base + i));
        }
        return sum;
    }

    BackgroundTask<std::uint64_t> BackgroundAwaitsCounter(std::uint64_t x)
    {
        std::array<std::uint64_t, 4> results{};

        CoroCounter counter;
        for (std::size_t i = 0; i < results.size(); ++i)
        {
            counter.PushJob(CounterAwaitingInto(x + i, &results[i]));
        }
        co_await counter;
        CheckBackgroundThread();

        co_return results[0] + results[1] + results[2] + results[3];
    }

    MainThreadTask<std::uint64_t> MainAwaitsCounter(std::uint64_t base)
    {
        std::array<std::uint64_t, 8> results{};

        CoroCounter counter;
        for (std::size_t i = 0; i < results.size(); ++i)
        {
            counter.PushJob(CounterLeafInto(base + i, &results[i]));
        }
        co_await counter;
        CheckMainThread();

        std::uint64_t sum = 0;
        for (std::uint64_t value : results)
        {
            sum += value;
        }
        co_return sum;
    }

    JobCoro<std::uint64_t> JobAwaitsEmptyCounter()
    {
        CoroCounter counter;
        co_await counter;                                  // await_ready path: nothing to wait for
        co_return 7;
    }

    TEST_F(JobManagerStressTest, CounterWaitFromMain)
    {
        Watchdog watchdog("CounterWaitFromMain");
        g_CounterRan = 0;

        constexpr int Count = 200;
        {
            CoroCounter counter;
            for (int i = 0; i < Count; ++i)
            {
                counter.PushJob(CounterJob());
            }
            counter.WaitForCompletion();
            EXPECT_TRUE(counter.IsComplete());
            EXPECT_EQ(g_CounterRan.load(), Count);
        }
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, CounterResultsVisibleAfterWait)
    {
        Watchdog watchdog("CounterResultsVisibleAfterWait");
        constexpr std::size_t Count = 64;

        for (int iteration = 0; iteration < 50; ++iteration)
        {
            const std::uint64_t base = static_cast<std::uint64_t>(iteration) * 1000;
            std::array<std::uint64_t, Count> results{};
            {
                CoroCounter counter;
                for (std::size_t i = 0; i < Count; ++i)
                {
                    counter.PushJob(CounterLeafInto(base + i, &results[i]));
                }
                counter.WaitForCompletion();
            }

            for (std::size_t i = 0; i < Count; ++i)
            {
                ASSERT_EQ(results[i], BusyWork(base + i, WorkFor(base + i))) << "iteration " << iteration << " job " << i;
            }
        }
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, CounterEmpty)
    {
        Watchdog watchdog("CounterEmpty");
        {
            CoroCounter counter;
            EXPECT_TRUE(counter.IsComplete());
            counter.WaitForCompletion();
        }

        CoroBundle<std::uint64_t> bundle;
        bundle.Reserve(1);
        bundle.PushJob(JobAwaitsEmptyCounter());
        bundle.WaitForCompletion();
        EXPECT_EQ(bundle[0], 7u);
    }

    TEST_F(JobManagerStressTest, CounterMixedContexts)
    {
        Watchdog watchdog("CounterMixedContexts");
        g_CounterRan = 0;

        constexpr int PerContext = 50;
        {
            CoroCounter counter;
            for (int i = 0; i < PerContext; ++i)
            {
                counter.PushJob(CounterJob());
                counter.PushJob(CounterBackgroundJob());
                counter.PushJob(CounterMainJob());         // started from main: runs inside PushJob
            }
            counter.WaitForCompletion();
        }
        EXPECT_EQ(g_CounterRan.load(), PerContext * 3);
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, CounterJobsAddJobs)
    {
        Watchdog watchdog("CounterJobsAddJobs");

        for (int iteration = 0; iteration < 20; ++iteration)
        {
            g_CounterRan = 0;
            {
                CoroCounter counter;
                counter.PushJob(CounterTreeNode(&counter, 0));
                counter.WaitForCompletion();
            }
            ASSERT_EQ(g_CounterRan.load(), CounterTreeNodes) << "iteration " << iteration;
        }
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, CounterParksMainThread)
    {
        Watchdog watchdog("CounterParksMainThread");
        g_CounterRan = 0;

        for (int iteration = 0; iteration < 10; ++iteration)
        {
            const auto start = std::chrono::steady_clock::now();
            {
                CoroCounter counter;
                counter.PushJob(CounterSlowJob());          // outlasts the spin budget, so main parks
                counter.WaitForCompletion();
            }
            EXPECT_GE(std::chrono::steady_clock::now() - start, SlowJobDelay);
        }
        EXPECT_EQ(g_CounterRan.load(), 10);
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, JobAwaitsCounter)
    {
        Watchdog watchdog("JobAwaitsCounter");
        for (int iteration = 0; iteration < 100; ++iteration)
        {
            const std::uint64_t base = static_cast<std::uint64_t>(iteration) * 1000;
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(8);
            for (std::uint64_t r = 0; r < 8; ++r)
            {
                bundle.PushJob(JobAwaitsCounter(base + r * 100));
            }
            bundle.WaitForCompletion();

            for (std::uint64_t r = 0; r < 8; ++r)
            {
                ASSERT_EQ(bundle[r], ExpectedJobAwaitsCounter(base + r * 100)) << "iteration " << iteration;
            }
        }
        WaitForDetachedCoroutines();
    }

    // More background tasks than background threads, each awaiting jobs that need background work:
    // a blocking wait would deadlock, co_await on a counter must not.
    TEST_F(JobManagerStressTest, BackgroundAwaitsCounterNoStarvation)
    {
        Watchdog watchdog("BackgroundAwaitsCounterNoStarvation");
        constexpr std::uint64_t Tasks = 64;

        for (int iteration = 0; iteration < 10; ++iteration)
        {
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(Tasks);
            for (std::uint64_t t = 0; t < Tasks; ++t)
            {
                bundle.PushJob(BackgroundAwaitsCounter(t * 10 + static_cast<std::uint64_t>(iteration)));
            }
            bundle.WaitForCompletion();

            for (std::uint64_t t = 0; t < Tasks; ++t)
            {
                const std::uint64_t x = t * 10 + static_cast<std::uint64_t>(iteration);
                std::uint64_t expected = 0;
                for (std::uint64_t i = 0; i < 4; ++i)
                {
                    expected += Mix(Mix(x + i));
                }
                ASSERT_EQ(bundle[t], expected);
            }
        }
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, MainTaskAwaitsCounter)
    {
        Watchdog watchdog("MainTaskAwaitsCounter");
        for (int iteration = 0; iteration < 50; ++iteration)
        {
            const std::uint64_t base = static_cast<std::uint64_t>(iteration) * 100;
            CoroBundle<std::uint64_t> bundle;
            bundle.Reserve(4);
            for (std::uint64_t r = 0; r < 4; ++r)
            {
                bundle.PushJob(MainAwaitsCounter(base + r * 10));
            }
            bundle.WaitForCompletion();

            for (std::uint64_t r = 0; r < 4; ++r)
            {
                std::uint64_t expected = 0;
                for (std::uint64_t i = 0; i < 8; ++i)
                {
                    expected += BusyWork(base + r * 10 + i, WorkFor(base + r * 10 + i));
                }
                ASSERT_EQ(bundle[r], expected);
            }
        }
        WaitForDetachedCoroutines();
    }

    TEST_F(JobManagerStressTest, CounterDestroysFrames)
    {
        Watchdog watchdog("CounterDestroysFrames");
        g_CounterRan = 0;
        g_CounterParamsAlive = 0;

        constexpr int Count = 100;
        {
            CoroCounter counter;
            for (int i = 0; i < Count; ++i)
            {
                counter.PushJob(CounterJobWithParam(CounterParam{}, static_cast<std::uint64_t>(i)));
            }
            counter.WaitForCompletion();
        }

        // The count drops before each job deletes its frame, so wait for the frames themselves
        WaitForDetachedCoroutines();
        EXPECT_EQ(g_CounterRan.load(), Count);
        EXPECT_EQ(g_CounterParamsAlive.load(), 0) << "counter job frames were not destroyed";
    }
}
