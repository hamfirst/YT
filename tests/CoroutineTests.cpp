module;

#include <gtest/gtest.h>
#include <atomic>
#include <array>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>

module YT:CoroutineTests;

import :Types;
import :JobTypes;
import :Wait;
import :Coroutine;
import :CoroGate;
import :JobManager;
import :BackgroundTaskManager;
import :FileMapper;

// Tests of the coroutine machinery itself: return-value lifetimes, void coroutines, every thread
// context, awaiting across contexts, CoroGate, moving / destroying coroutines, RunSynchronous.
// The randomized scheduling stress tests live in JobManagerTests.cpp.

namespace YT
{
    namespace
    {
        std::thread::id g_MainThread;

        std::atomic<int> g_ContextViolations = 0;

        void ExpectContext(ThreadContextType expected) noexcept
        {
            if (GetCurrentThreadContext() != expected)
            {
                g_ContextViolations.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // Job coroutines run on a worker, or on main when main helps run jobs.
        void ExpectJobContext() noexcept
        {
            ThreadContextType context = GetCurrentThreadContext();
            if (context != ThreadContextType::Job && context != ThreadContextType::Main)
            {
                g_ContextViolations.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void ExpectMainThread() noexcept
        {
            if (std::this_thread::get_id() != g_MainThread || GetCurrentThreadContext() != ThreadContextType::Main)
            {
                g_ContextViolations.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // Aborts if a test hangs, so a deadlock shows up as a failure with a stack instead of a stuck run.
        class Watchdog
        {
        public:
            explicit Watchdog(const char * name, int seconds = 30)
                : m_Thread([this, name, seconds]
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

        // Counts live instances so tests can check every return value / parameter is destroyed exactly once.
        struct Tracked
        {
            static inline std::atomic<int> s_Live = 0;

            int m_Value = 0;

            // The full set of special members is kept so the type behaves like a real value type,
            // even though not every test exercises all of them.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
            explicit Tracked(int value) noexcept : m_Value(value) { s_Live.fetch_add(1, std::memory_order_relaxed); }
            Tracked(const Tracked & rhs) noexcept : m_Value(rhs.m_Value) { s_Live.fetch_add(1, std::memory_order_relaxed); }
            Tracked(Tracked && rhs) noexcept : m_Value(rhs.m_Value) { rhs.m_Value = -1; s_Live.fetch_add(1, std::memory_order_relaxed); }
            Tracked & operator=(const Tracked & rhs) noexcept { m_Value = rhs.m_Value; return *this; }
            Tracked & operator=(Tracked && rhs) noexcept { m_Value = rhs.m_Value; rhs.m_Value = -1; return *this; }
#pragma GCC diagnostic pop
            ~Tracked() { s_Live.fetch_sub(1, std::memory_order_relaxed); }
        };

        std::string MakeTempFile(const std::string & contents)
        {
            static std::atomic<int> counter = 0;
            std::filesystem::path path = std::filesystem::temp_directory_path() /
                ("yt_coroutine_test_" + std::to_string(::getpid()) + "_" + std::to_string(counter.fetch_add(1)) + ".txt");

            std::ofstream file(path, std::ios::binary);
            file << contents;
            return path.string();
        }

        // ---------------------------------------------------------------------------------------
        // Coroutines: one simple value producer per context

        JobCoro<int> JobValue(int value)
        {
            ExpectJobContext();
            co_return value;
        }

        BackgroundTask<int> BackgroundValue(int value)
        {
            ExpectContext(ThreadContextType::Background);
            co_return value;
        }

        MainThreadTask<int> MainValue(int value)
        {
            ExpectMainThread();
            co_return value;
        }

        FreeTypeTask<int> FreeTypeValue(int value)
        {
            ExpectContext(ThreadContextType::FreeType);
            co_return value;
        }

        Coro<int, ThreadContextType::FileMapper> FileMapperValue(int value)
        {
            ExpectContext(ThreadContextType::FileMapper);
            co_return value;
        }

        // ---------------------------------------------------------------------------------------
        // Return-value lifetimes

        JobCoro<Tracked> JobTracked(int value)
        {
            ExpectJobContext();
            co_return Tracked(value);
        }

        BackgroundTask<Tracked> BackgroundTracked(int value)
        {
            co_return Tracked(value);
        }

        JobCoro<int> JobAwaitsTracked(int value)
        {
            Tracked a = co_await BackgroundTracked(value);
            Tracked b = co_await JobTracked(value + 1);
            co_return a.m_Value + b.m_Value;
        }

        JobCoro<std::unique_ptr<int>> JobUniquePtr(int value)
        {
            co_return std::make_unique<int>(value);
        }

        JobCoro<int> JobAwaitsUniquePtr(int value)
        {
            std::unique_ptr<int> ptr = co_await JobUniquePtr(value);
            co_return ptr ? *ptr : -1;
        }

        BackgroundTask<std::string> BackgroundString(int value)
        {
            co_return "value " + std::to_string(value) + " with enough text to defeat the small string optimization";
        }

        JobCoro<std::string> JobAwaitsString(int value)
        {
            std::string text = co_await BackgroundString(value);
            co_return text;
        }

        JobCoro<int> JobHoldsTrackedParam(Tracked tracked)
        {
            co_return tracked.m_Value;
        }

        // ---------------------------------------------------------------------------------------
        // void coroutines

        JobCoro<void> JobIncrement(std::atomic<int> * counter)
        {
            ExpectJobContext();
            counter->fetch_add(1, std::memory_order_relaxed);
            co_return;
        }

        BackgroundTask<void> BackgroundIncrement(std::atomic<int> * counter)
        {
            ExpectContext(ThreadContextType::Background);
            counter->fetch_add(1, std::memory_order_relaxed);
            co_return;
        }

        MainThreadTask<void> MainIncrement(std::atomic<int> * counter)
        {
            ExpectMainThread();
            counter->fetch_add(1, std::memory_order_relaxed);
            co_return;
        }

        FreeTypeTask<void> FreeTypeIncrement(std::atomic<int> * counter)
        {
            ExpectContext(ThreadContextType::FreeType);
            counter->fetch_add(1, std::memory_order_relaxed);
            co_return;
        }

        InlineTask<> AnyThreadIncrement(std::atomic<int> * counter)
        {
            counter->fetch_add(1, std::memory_order_relaxed);
            co_return;
        }

        // Falls off the end instead of co_return.
        JobCoro<void> JobIncrementNoReturn(std::atomic<int> * counter)
        {
            counter->fetch_add(1, std::memory_order_relaxed);
            co_await JobIncrement(counter);
        }

        // ---------------------------------------------------------------------------------------
        // Awaiting across contexts

        JobCoro<int> JobChain(int depth)
        {
            ExpectJobContext();
            if (depth == 0)
            {
                co_return 0;
            }
            int below = co_await JobChain(depth - 1);
            ExpectJobContext();
            co_return below + 1;
        }

        JobCoro<int> JobAwaitsEveryContext(int value)
        {
            int sum = 0;
            sum += co_await JobValue(value);
            ExpectJobContext();
            sum += co_await BackgroundValue(value);
            ExpectJobContext();
            sum += co_await MainValue(value);
            ExpectJobContext();
            sum += co_await FreeTypeValue(value);
            ExpectJobContext();
            sum += co_await FileMapperValue(value);
            ExpectJobContext();
            co_return sum;
        }

        InlineTask<std::thread::id> AnyThreadId()
        {
            co_return std::this_thread::get_id();
        }

        // AnyThread coroutines run inline on whichever thread starts them.
        JobCoro<bool> JobAwaitsAnyThreadInline()
        {
            std::thread::id caller = std::this_thread::get_id();
            std::thread::id inner = co_await AnyThreadId();
            co_return inner == caller;
        }

        InlineTask<int> AnyThreadViaBackground(int value)
        {
            int from_background = co_await BackgroundValue(value);
            co_return from_background + 1;
        }

        JobCoro<int> JobAwaitsAnyThreadViaBackground(int value)
        {
            int result = co_await AnyThreadViaBackground(value);
            ExpectJobContext();
            co_return result;
        }

        MainThreadTask<int> MainAwaitsJob(int value)
        {
            ExpectMainThread();
            int result = co_await JobValue(value);
            ExpectMainThread();
            co_return result;
        }

        BackgroundTask<int> BackgroundAwaitsJob(int value)
        {
            ExpectContext(ThreadContextType::Background);
            int result = co_await JobValue(value);
            ExpectContext(ThreadContextType::Background);
            co_return result;
        }

        // ---------------------------------------------------------------------------------------
        // FileMapper

        JobCoro<std::string> JobReadsFile(std::string path)
        {
            MappedFile file = co_await MapFileAsync(path);
            ExpectJobContext();
            co_return std::string(file.AsStringView());
        }

        // ---------------------------------------------------------------------------------------
        // CoroGate

        JobCoro<int> JobWaitsForGate(CoroGate * gate, int value)
        {
            ExpectJobContext();
            co_await CoroGateWait(*gate);
            ExpectJobContext();
            co_return value;
        }

        BackgroundTask<int> BackgroundTriggersGate(CoroGate * gate)
        {
            gate->Trigger();
            co_return 0;
        }

        // Counts how many times it gets past the co_await, so a double resume shows up as 2.
        JobCoro<int> JobWaitsForGateCounted(CoroGate * gate, std::atomic<int> * resumes, int value)
        {
            co_await CoroGateWait(*gate);
            resumes->fetch_add(1, std::memory_order_relaxed);
            co_return value;
        }

        MainThreadTask<int> MainWaitsForGate(CoroGate * gate, std::atomic<int> * arrived, int value)
        {
            ExpectMainThread();
            arrived->fetch_add(1, std::memory_order_release);
            co_await CoroGateWait(*gate);
            ExpectMainThread();
            co_return value;
        }

        // Waits until the main-thread waiters have reached their co_await, so the trigger (and with it
        // the resume) almost always comes from this background thread rather than before they suspend.
        BackgroundTask<int> BackgroundTriggersGateAfter(CoroGate * gate, std::atomic<int> * arrived, int expected)
        {
            while (arrived->load(std::memory_order_acquire) < expected)
            {
                std::this_thread::yield();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            gate->Trigger();
            co_return 0;
        }
    }

    class CoroutineTest : public ::testing::Test
    {
    protected:
        // Same setup as Init() (src/Init/InitImpl.cpp) for the parts the coroutines use. gtest runs
        // this on the main thread, which CreateJobManager requires (it makes the caller job thread 0).
        static void SetUpTestSuite()
        {
            InitWait();
            SetCurrentThreadContext(ThreadContextType::Main);
            g_MainThread = std::this_thread::get_id();

            ASSERT_TRUE(JobManager::CreateJobManager());
            ASSERT_TRUE(FileMapper::CreateFileMapper());
            ASSERT_TRUE(BackgroundTaskManager::CreateBackgroundTaskManager());
        }

        static void TearDownTestSuite()
        {
            g_BackgroundTaskManager.reset();
            g_FileMapper.reset();
            g_JobManager.reset();
        }

        void SetUp() override
        {
            g_ContextViolations = 0;
            m_LiveAtStart = Tracked::s_Live.load();
        }

        void TearDown() override
        {
            EXPECT_EQ(g_ContextViolations.load(), 0) << "a coroutine ran on the wrong kind of thread";
            EXPECT_EQ(Tracked::s_Live.load(), m_LiveAtStart) << "a Tracked value was leaked or destroyed twice";
        }

        int m_LiveAtStart = 0;
    };

    // ---------------------------------------------------------------------------------------------
    // Return-value lifetimes

    TEST_F(CoroutineTest, ReturnValueInBundleIsDestroyedWithBundle)
    {
        Watchdog watchdog("ReturnValueInBundleIsDestroyedWithBundle");

        constexpr int Count = 64;
        {
            CoroBundle<Tracked> bundle;
            bundle.Reserve(Count);
            for (int i = 0; i < Count; ++i)
            {
                bundle.PushJob(JobTracked(i));
            }
            bundle.WaitForCompletion();

            for (int i = 0; i < Count; ++i)
            {
                EXPECT_EQ(bundle[i].m_Value, i);
            }
            EXPECT_EQ(Tracked::s_Live.load(), m_LiveAtStart + Count) << "one stored result per job while the bundle lives";
        }
        EXPECT_EQ(Tracked::s_Live.load(), m_LiveAtStart);
    }

    TEST_F(CoroutineTest, AwaitedReturnValueIsMovedOutAndDestroyed)
    {
        Watchdog watchdog("AwaitedReturnValueIsMovedOutAndDestroyed");

        CoroBundle<int> bundle;
        bundle.Reserve(32);
        for (int i = 0; i < 32; ++i)
        {
            bundle.PushJob(JobAwaitsTracked(i * 10));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 32; ++i)
        {
            EXPECT_EQ(bundle[i], i * 10 + i * 10 + 1);
        }
    }

    TEST_F(CoroutineTest, MoveOnlyReturnValue)
    {
        Watchdog watchdog("MoveOnlyReturnValue");

        CoroBundle<int> bundle;
        bundle.Reserve(16);
        for (int i = 0; i < 16; ++i)
        {
            bundle.PushJob(JobAwaitsUniquePtr(i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 16; ++i)
        {
            EXPECT_EQ(bundle[i], i);
        }
    }

    TEST_F(CoroutineTest, HeapAllocatingReturnValue)
    {
        Watchdog watchdog("HeapAllocatingReturnValue");

        CoroBundle<std::string> bundle;
        bundle.Reserve(16);
        for (int i = 0; i < 16; ++i)
        {
            bundle.PushJob(JobAwaitsString(i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 16; ++i)
        {
            EXPECT_EQ(bundle[i], "value " + std::to_string(i) + " with enough text to defeat the small string optimization");
        }
    }

    // ---------------------------------------------------------------------------------------------
    // void coroutines

    TEST_F(CoroutineTest, VoidCoroutinesInEveryContext)
    {
        Watchdog watchdog("VoidCoroutinesInEveryContext");

        std::atomic<int> counter = 0;
        {
            CoroBundle<void> bundle;
            bundle.Reserve(6);
            bundle.PushJob(JobIncrement(&counter));
            bundle.PushJob(BackgroundIncrement(&counter));
            bundle.PushJob(MainIncrement(&counter));
            bundle.PushJob(FreeTypeIncrement(&counter));
            bundle.PushJob(AnyThreadIncrement(&counter));
            bundle.PushJob(JobIncrementNoReturn(&counter));
            bundle.WaitForCompletion();
        }
        EXPECT_EQ(counter.load(), 7);
    }

    // ---------------------------------------------------------------------------------------------
    // Contexts and awaiting

    TEST_F(CoroutineTest, JobAwaitsJobChain)
    {
        Watchdog watchdog("JobAwaitsJobChain");

        CoroBundle<int> bundle;
        bundle.Reserve(8);
        for (int i = 0; i < 8; ++i)
        {
            bundle.PushJob(JobChain(50 + i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 8; ++i)
        {
            EXPECT_EQ(bundle[i], 50 + i);
        }
    }

    TEST_F(CoroutineTest, JobAwaitsEveryContext)
    {
        Watchdog watchdog("JobAwaitsEveryContext");

        CoroBundle<int> bundle;
        bundle.Reserve(32);
        for (int i = 0; i < 32; ++i)
        {
            bundle.PushJob(JobAwaitsEveryContext(i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 32; ++i)
        {
            EXPECT_EQ(bundle[i], 5 * i);
        }
    }

    TEST_F(CoroutineTest, EveryContextDirectlyInBundle)
    {
        Watchdog watchdog("EveryContextDirectlyInBundle");

        CoroBundle<int> bundle;
        bundle.Reserve(5);
        bundle.PushJob(JobValue(1));
        bundle.PushJob(BackgroundValue(2));
        bundle.PushJob(MainValue(3));
        bundle.PushJob(FreeTypeValue(4));
        bundle.PushJob(FileMapperValue(5));
        bundle.WaitForCompletion();

        for (int i = 0; i < 5; ++i)
        {
            EXPECT_EQ(bundle[i], i + 1);
        }
    }

    TEST_F(CoroutineTest, MainThreadTaskAwaitsJob)
    {
        Watchdog watchdog("MainThreadTaskAwaitsJob");

        CoroBundle<int> bundle;
        bundle.Reserve(8);
        for (int i = 0; i < 8; ++i)
        {
            bundle.PushJob(MainAwaitsJob(i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 8; ++i)
        {
            EXPECT_EQ(bundle[i], i);
        }
    }

    TEST_F(CoroutineTest, BackgroundTaskAwaitsJob)
    {
        Watchdog watchdog("BackgroundTaskAwaitsJob");

        CoroBundle<int> bundle;
        bundle.Reserve(8);
        for (int i = 0; i < 8; ++i)
        {
            bundle.PushJob(BackgroundAwaitsJob(i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 8; ++i)
        {
            EXPECT_EQ(bundle[i], i);
        }
    }

    TEST_F(CoroutineTest, AnyThreadRunsInlineOnCaller)
    {
        Watchdog watchdog("AnyThreadRunsInlineOnCaller");

        // Started from main: runs synchronously inside PushJob, before any waiting.
        std::atomic<int> counter = 0;
        {
            CoroBundle<void> bundle;
            bundle.Reserve(1);
            bundle.PushJob(AnyThreadIncrement(&counter));
            EXPECT_EQ(counter.load(), 1) << "AnyThread coroutine should have run inline in PushJob";
            bundle.WaitForCompletion();
        }

        // Awaited from a job: runs on the job's thread.
        CoroBundle<bool> bundle;
        bundle.Reserve(16);
        for (int i = 0; i < 16; ++i)
        {
            bundle.PushJob(JobAwaitsAnyThreadInline());
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 16; ++i)
        {
            EXPECT_TRUE(bundle[i]) << "AnyThread coroutine ran on a different thread than the job awaiting it";
        }
    }

    TEST_F(CoroutineTest, AnyThreadAwaitingBackground)
    {
        Watchdog watchdog("AnyThreadAwaitingBackground");

        CoroBundle<int> bundle;
        bundle.Reserve(16);
        for (int i = 0; i < 16; ++i)
        {
            bundle.PushJob(JobAwaitsAnyThreadViaBackground(i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 16; ++i)
        {
            EXPECT_EQ(bundle[i], i + 1);
        }
    }

    // ---------------------------------------------------------------------------------------------
    // FileMapper

    TEST_F(CoroutineTest, JobAwaitsMapFileAsync)
    {
        Watchdog watchdog("JobAwaitsMapFileAsync");

        const std::string contents = "mapped by the file mapper thread";
        const std::string path = MakeTempFile(contents);

        {
            CoroBundle<std::string> bundle;
            bundle.Reserve(4);
            for (int i = 0; i < 4; ++i)
            {
                bundle.PushJob(JobReadsFile(path));
            }
            bundle.WaitForCompletion();

            for (int i = 0; i < 4; ++i)
            {
                EXPECT_EQ(bundle[i], contents);
            }
        }

        std::filesystem::remove(path);
    }

    // MapFileAsync takes `const StringView &`. When it's started directly from a bundle, the string_view
    // converted from `path` is a temporary that dies at the end of the PushJob statement, but the
    // coroutine only reads it later on a file mapper thread. ASan should report stack-use-after-scope.
    TEST_F(CoroutineTest, MapFileAsyncStartedFromBundle)
    {
        Watchdog watchdog("MapFileAsyncStartedFromBundle");

        const std::string contents = "started straight from a bundle";
        const std::string path = MakeTempFile(contents);

        {
            CoroBundle<MappedFile> bundle;
            bundle.Reserve(1);
            bundle.PushJob(MapFileAsync(path));
            bundle.WaitForCompletion();

            EXPECT_EQ(bundle[0].AsStringView(), contents);
        }

        std::filesystem::remove(path);
    }

    // ---------------------------------------------------------------------------------------------
    // CoroGate

    TEST_F(CoroutineTest, CoroGateWakesAllWaiters)
    {
        Watchdog watchdog("CoroGateWakesAllWaiters");

        constexpr int Waiters = 32;

        CoroGate gate;
        CoroBundle<int> bundle;
        bundle.Reserve(Waiters);
        for (int i = 0; i < Waiters; ++i)
        {
            bundle.PushJob(JobWaitsForGate(&gate, i));
        }

        gate.Trigger();
        bundle.WaitForCompletion();

        for (int i = 0; i < Waiters; ++i)
        {
            EXPECT_EQ(bundle[i], i);
        }
    }

    TEST_F(CoroutineTest, CoroGateAlreadyTriggeredDoesNotSuspend)
    {
        Watchdog watchdog("CoroGateAlreadyTriggeredDoesNotSuspend");

        CoroGate gate;
        gate.Trigger();

        CoroBundle<int> bundle;
        bundle.Reserve(8);
        for (int i = 0; i < 8; ++i)
        {
            bundle.PushJob(JobWaitsForGate(&gate, i));
        }
        bundle.WaitForCompletion();

        for (int i = 0; i < 8; ++i)
        {
            EXPECT_EQ(bundle[i], i);
        }
    }

    // The trigger races the waiters registering, from a background thread.
    TEST_F(CoroutineTest, CoroGateTriggerRacesWaiters)
    {
        Watchdog watchdog("CoroGateTriggerRacesWaiters", 60);

        for (int iteration = 0; iteration < 500; ++iteration)
        {
            const int waiters = 1 + iteration % 16;

            CoroGate gate;
            CoroBundle<int> bundle;
            bundle.Reserve(static_cast<std::size_t>(waiters) + 1);

            const int trigger_position = iteration % (waiters + 1);
            for (int i = 0; i <= waiters; ++i)
            {
                if (i == trigger_position)
                {
                    bundle.PushJob(BackgroundTriggersGate(&gate));
                }
                else
                {
                    bundle.PushJob(JobWaitsForGate(&gate, i));
                }
            }
            bundle.WaitForCompletion();

            for (int i = 0; i <= waiters; ++i)
            {
                ASSERT_EQ(bundle[i], i == trigger_position ? 0 : i) << "iteration " << iteration;
            }
        }
    }

    // Triggering an already-triggered gate does nothing: the gate stays triggered, nothing is resumed
    // twice, and later waiters still go straight through.
    TEST_F(CoroutineTest, CoroGateDoubleTriggerIsHarmless)
    {
        Watchdog watchdog("CoroGateDoubleTriggerIsHarmless");

        CoroGate gate;
        std::atomic<int> resumes = 0;

        CoroBundle<int> bundle;
        bundle.Reserve(5);
        for (int i = 0; i < 4; ++i)
        {
            bundle.PushJob(JobWaitsForGateCounted(&gate, &resumes, i));
        }

        gate.Trigger();
        gate.Trigger();
        EXPECT_TRUE(gate.IsTriggered());

        bundle.PushJob(JobWaitsForGateCounted(&gate, &resumes, 4));
        bundle.WaitForCompletion();
        gate.Trigger();

        EXPECT_EQ(resumes.load(), 5);
        for (int i = 0; i < 5; ++i)
        {
            EXPECT_EQ(bundle[i], i);
        }
    }

    // A main-thread waiter triggered from a background thread must resume on the main thread: Trigger
    // hands each waiter back to its own context instead of running it on the triggering thread.
    // TearDown checks g_ContextViolations, which ExpectMainThread bumps on the wrong thread.
    TEST_F(CoroutineTest, CoroGateMainThreadWaiterResumesOnMainThread)
    {
        Watchdog watchdog("CoroGateMainThreadWaiterResumesOnMainThread");

        constexpr int Waiters = 4;

        for (int iteration = 0; iteration < 20; ++iteration)
        {
            CoroGate gate;
            std::atomic<int> arrived = 0;

            CoroBundle<int> bundle;
            bundle.Reserve(Waiters + 1);
            for (int i = 0; i < Waiters; ++i)
            {
                bundle.PushJob(MainWaitsForGate(&gate, &arrived, i));
            }
            bundle.PushJob(BackgroundTriggersGateAfter(&gate, &arrived, Waiters));
            bundle.WaitForCompletion();

            for (int i = 0; i < Waiters; ++i)
            {
                ASSERT_EQ(bundle[i], i) << "iteration " << iteration;
            }
        }
    }

    // Many waiters registering while a background thread triggers: each must be resumed exactly once,
    // whether it registered before the trigger (resumed by Trigger) or after (went straight through).
    TEST_F(CoroutineTest, CoroGateEachWaiterResumesExactlyOnce)
    {
        Watchdog watchdog("CoroGateEachWaiterResumesExactlyOnce", 60);

        constexpr int Waiters = 32;

        for (int iteration = 0; iteration < 200; ++iteration)
        {
            CoroGate gate;
            std::array<std::atomic<int>, Waiters> resumes{};

            CoroBundle<int> bundle;
            bundle.Reserve(Waiters + 1);

            const int trigger_position = iteration % (Waiters + 1);
            for (int i = 0; i <= Waiters; ++i)
            {
                if (i == trigger_position)
                {
                    bundle.PushJob(BackgroundTriggersGate(&gate));
                }
                else
                {
                    const int waiter = i < trigger_position ? i : i - 1;
                    bundle.PushJob(JobWaitsForGateCounted(&gate, &resumes[waiter], waiter));
                }
            }
            bundle.WaitForCompletion();

            for (int waiter = 0; waiter < Waiters; ++waiter)
            {
                ASSERT_EQ(resumes[waiter].load(), 1) << "waiter " << waiter << " in iteration " << iteration;
            }
        }
    }

    // Destroying a gate that still has a waiter linked in would leave that coroutine suspended forever
    // with a dangling node, so the destructor's contract catches it. Death test: needs contracts at
    // enforce (Debug builds). The waiter is linked in directly, without a coroutine, so nothing has to
    // be left suspended in the test process itself.
    TEST_F(CoroutineTest, CoroGateDestroyedWithWaiterViolatesContract)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");   // worker threads are running

        EXPECT_DEATH(
            {
                CoroGate gate;
                CoroGateWait wait(gate);
                gate.TryEnqueueWaiter(&wait);
            },
            "CoroGate destroyed with pending waiters");
    }

    // ---------------------------------------------------------------------------------------------
    // Moving and destroying coroutines

    TEST_F(CoroutineTest, MovedCoroutineStillRuns)
    {
        Watchdog watchdog("MovedCoroutineStillRuns");

        JobCoro<int> first = JobValue(7);
        JobCoro<int> second = std::move(first);     // move construct
        JobCoro<int> third = JobValue(0);
        third = std::move(second);                  // move assign: destroys third's unstarted frame

        CoroBundle<int> bundle;
        bundle.Reserve(1);
        bundle.PushJob(std::move(third));
        bundle.WaitForCompletion();

        EXPECT_EQ(bundle[0], 7);
    }

    TEST_F(CoroutineTest, UnstartedCoroutineFreesItsFrame)
    {
        Watchdog watchdog("UnstartedCoroutineFreesItsFrame");

        {
            JobCoro<int> never_started = JobHoldsTrackedParam(Tracked(5));
            EXPECT_EQ(Tracked::s_Live.load(), m_LiveAtStart + 1) << "the frame should hold a copy of the parameter";
        }
        EXPECT_EQ(Tracked::s_Live.load(), m_LiveAtStart) << "destroying an unstarted coroutine should destroy its frame";
    }

    TEST_F(CoroutineTest, StartedCoroutineFreesItsFrame)
    {
        Watchdog watchdog("StartedCoroutineFreesItsFrame");

        {
            CoroBundle<int> bundle;
            bundle.Reserve(16);
            for (int i = 0; i < 16; ++i)
            {
                bundle.PushJob(JobHoldsTrackedParam(Tracked(i)));
            }
            bundle.WaitForCompletion();

            for (int i = 0; i < 16; ++i)
            {
                EXPECT_EQ(bundle[i], i);
            }
        }
        // TearDown checks Tracked::s_Live is back to where it started.
    }

    // ---------------------------------------------------------------------------------------------
    // RunSynchronous

    // Runs entirely inline on the calling thread, so it never needs another thread.
    TEST_F(CoroutineTest, RunSynchronousAnyThreadInline)
    {
        Watchdog watchdog("RunSynchronousAnyThreadInline");

        InlineTask<std::thread::id> coro = AnyThreadId();
        coro.RunSynchronous();
        EXPECT_EQ(coro.GetResult(), std::this_thread::get_id());
    }

    // The AnyThread coroutine awaits a background task; its continuation is scheduled back to the main
    // thread (the context it was started from) through g_MainThreadQueue. RunSynchronous must keep
    // draining that queue while it waits, or this deadlocks. Same shape as LoadFontFromFile.
    TEST_F(CoroutineTest, RunSynchronousAnyThreadAwaitingBackground)
    {
        Watchdog watchdog("RunSynchronousAnyThreadAwaitingBackground", 5);

        InlineTask<int> coro = AnyThreadViaBackground(41);
        coro.RunSynchronous();
        EXPECT_EQ(coro.GetResult(), 42);
    }

    // The coroutine completes on a background thread, which signals RunSynchronous's semaphore from
    // there. Run under ThreadSanitizer to check the result is published before main reads it.
    TEST_F(CoroutineTest, RunSynchronousBackground)
    {
        Watchdog watchdog("RunSynchronousBackground");

        BackgroundTask<int> coro = BackgroundValue(42);
        coro.RunSynchronous();
        EXPECT_EQ(coro.GetResult(), 42);
    }

    // With no burst running, the job is sent to g_MainThreadQueue. RunSynchronous must keep draining
    // that queue while it waits, or this deadlocks.
    TEST_F(CoroutineTest, RunSynchronousJobFromMain)
    {
        Watchdog watchdog("RunSynchronousJobFromMain", 5);

        JobCoro<int> coro = JobValue(42);
        coro.RunSynchronous();
        EXPECT_EQ(coro.GetResult(), 42);
    }
}
