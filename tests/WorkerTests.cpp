module;

#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

module YT:WorkerTests;

import :Types;
import :JobTypes;
import :Wait;
import :Coroutine;
import :JobManager;
import :BackgroundTaskManager;
import :FileMapper;
import :MainThreadQueue;
import :BackgroundThreadQueue;
import :WorkerThread;

// Tests for the thread-backed services other than the job system: MainThreadQueue, BackgroundThreadQueue,
// BackgroundTaskManager, FileMapper (callback API + SyncAll) and Wait.

namespace YT
{
    namespace
    {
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

        std::string WriteTempFile(const std::string & contents)
        {
            static std::atomic<int> counter = 0;
            std::string path = (std::filesystem::temp_directory_path() /
                ("yt_worker_test_" + std::to_string(::getpid()) + "_" + std::to_string(counter.fetch_add(1)))).string();
            std::ofstream(path, std::ios::binary) << contents;
            return path;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // MainThreadQueue / BackgroundThreadQueue (neither signals the BackgroundTaskManager here, so
    // these tests don't need any services running)

    // Only the main thread may drain a MainThreadQueue, so run these as the main thread and restore
    // whatever context the gtest thread had before.
    class MainThreadQueueTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            m_PreviousContext = GetCurrentThreadContext();
            SetCurrentThreadContext(ThreadContextType::Main);
        }

        void TearDown() override
        {
            SetCurrentThreadContext(m_PreviousContext);
        }

    private:
        ThreadContextType m_PreviousContext = ThreadContextType::Unknown;
    };

    TEST_F(MainThreadQueueTest, ExecutesInFifoOrderAndCounts)
    {
        MainThreadQueue queue;
        EXPECT_EQ(queue.TryExecuteWork(), 0);

        std::vector<int> order;
        for (int i = 0; i < 10; ++i)
        {
            queue.PushWork([&order, i] { order.push_back(i); });
        }

        EXPECT_EQ(queue.TryExecuteWork(), 10);
        EXPECT_EQ(order, (std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }));
        EXPECT_EQ(queue.TryExecuteWork(), 0);
    }

    TEST_F(MainThreadQueueTest, WorkPushedDuringExecutionAlsoRuns)
    {
        MainThreadQueue queue;
        int ran = 0;
        queue.PushWork([&] { ++ran; queue.PushWork([&] { ++ran; }); });

        int executed = queue.TryExecuteWork();
        executed += queue.TryExecuteWork();
        EXPECT_EQ(ran, 2);
        EXPECT_EQ(executed, 2);
    }

    // A work item can drain the queue again from a nested wait (re-entrant, no lock involved).
    TEST_F(MainThreadQueueTest, ReentrantExecuteFromWorkItem)
    {
        Watchdog watchdog("ReentrantExecuteFromWorkItem");

        MainThreadQueue queue;
        int inner_ran = 0;
        int nested_count = -1;
        queue.PushWork([&]
        {
            queue.PushWork([&] { ++inner_ran; });
            nested_count = queue.TryExecuteWork();
        });

        queue.TryExecuteWork();
        EXPECT_EQ(inner_ran, 1);
        EXPECT_EQ(nested_count, 1);
    }

    TEST(BackgroundThreadQueueTest, ConcurrentProducersAndConsumersRunEachItemOnce)
    {
        Watchdog watchdog("ConcurrentProducersAndConsumersRunEachItemOnce");

        constexpr int Producers = 4;
        constexpr int PerProducer = 5000;
        constexpr int Total = Producers * PerProducer;

        BackgroundThreadQueue queue(ThreadContextType::Main);
        std::vector<std::atomic<int>> seen(Total);
        std::atomic<int> executed = 0;
        std::atomic<bool> producing = true;

        std::vector<std::thread> consumers;
        for (int c = 0; c < 3; ++c)
        {
            consumers.emplace_back([&]
            {
                while (producing.load() || executed.load() < Total)
                {
                    executed.fetch_add(queue.TryExecuteWork());
                    std::this_thread::yield();
                }
            });
        }

        std::vector<std::thread> producers;
        for (int p = 0; p < Producers; ++p)
        {
            producers.emplace_back([&, p]
            {
                for (int i = 0; i < PerProducer; ++i)
                {
                    int id = p * PerProducer + i;
                    queue.PushWork([&seen, id] { seen[id].fetch_add(1); });
                }
            });
        }

        for (std::thread & t : producers) { t.join(); }
        producing = false;
        for (std::thread & t : consumers) { t.join(); }

        EXPECT_EQ(executed.load(), Total);
        for (int i = 0; i < Total; ++i)
        {
            ASSERT_EQ(seen[i].load(), 1) << "item " << i;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Services: BackgroundTaskManager, FileMapper, Wait

    class WorkerServicesTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            InitWait();
            SetCurrentThreadContext(ThreadContextType::Main);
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
    };

    TEST_F(WorkerServicesTest, CreateIsIdempotent)
    {
        BackgroundTaskManager * background = g_BackgroundTaskManager.get();
        FileMapper * file_mapper = g_FileMapper.get();
        EXPECT_TRUE(BackgroundTaskManager::CreateBackgroundTaskManager());
        EXPECT_TRUE(FileMapper::CreateFileMapper());
        EXPECT_EQ(g_BackgroundTaskManager.get(), background);
        EXPECT_EQ(g_FileMapper.get(), file_mapper);
    }

    TEST_F(WorkerServicesTest, BackgroundWorkRunsOffMainAndSyncAllWaits)
    {
        Watchdog watchdog("BackgroundWorkRunsOffMainAndSyncAllWaits");

        const std::thread::id main_thread = std::this_thread::get_id();
        std::atomic<int> ran = 0;
        std::atomic<int> wrong_thread = 0;

        for (int i = 0; i < 1000; ++i)
        {
            g_BackgroundTaskManager->PushWork([&]
            {
                if (std::this_thread::get_id() == main_thread || GetCurrentThreadContext() != ThreadContextType::Background)
                {
                    wrong_thread.fetch_add(1);
                }
                ran.fetch_add(1);
            });
        }

        g_BackgroundTaskManager->SyncAll();
        EXPECT_EQ(ran.load(), 1000);
        EXPECT_EQ(wrong_thread.load(), 0);
    }

    // Work pushed by work is counted before the parent finishes, so SyncAll must cover it too.
    TEST_F(WorkerServicesTest, SyncAllCoversWorkPushedByWork)
    {
        Watchdog watchdog("SyncAllCoversWorkPushedByWork");

        std::atomic<int> ran = 0;
        for (int i = 0; i < 200; ++i)
        {
            g_BackgroundTaskManager->PushWork([&]
            {
                g_BackgroundTaskManager->PushWork([&] { ran.fetch_add(1); });
                ran.fetch_add(1);
            });
        }

        g_BackgroundTaskManager->SyncAll();
        EXPECT_EQ(ran.load(), 400);
    }

    TEST_F(WorkerServicesTest, BackgroundWorkFromManyProducers)
    {
        Watchdog watchdog("BackgroundWorkFromManyProducers");

        std::atomic<int> ran = 0;
        std::vector<std::thread> producers;
        for (int p = 0; p < 4; ++p)
        {
            producers.emplace_back([&]
            {
                for (int i = 0; i < 2000; ++i)
                {
                    g_BackgroundTaskManager->PushWork([&] { ran.fetch_add(1); });
                }
            });
        }
        for (std::thread & t : producers) { t.join(); }

        g_BackgroundTaskManager->SyncAll();
        EXPECT_EQ(ran.load(), 8000);
    }

    // More items than the background queue holds (8192) at once: PushWork must wait for space.
    TEST_F(WorkerServicesTest, BackgroundQueueOverflowWaitsForSpace)
    {
        Watchdog watchdog("BackgroundQueueOverflowWaitsForSpace");

        std::atomic<int> ran = 0;
        for (int i = 0; i < 20000; ++i)
        {
            g_BackgroundTaskManager->PushWork([&] { ran.fetch_add(1); });
        }

        g_BackgroundTaskManager->SyncAll();
        EXPECT_EQ(ran.load(), 20000);
    }

    TEST_F(WorkerServicesTest, FreeTypeQueueRunsOnBackgroundThreadsWithFreeTypeContext)
    {
        Watchdog watchdog("FreeTypeQueueRunsOnBackgroundThreadsWithFreeTypeContext");

        const std::thread::id main_thread = std::this_thread::get_id();
        std::atomic<int> ran = 0;
        std::atomic<int> wrong_thread = 0;

        for (int i = 0; i < 500; ++i)
        {
            g_FreeTypeThreadQueue.PushWork([&]
            {
                if (std::this_thread::get_id() == main_thread || GetCurrentThreadContext() != ThreadContextType::FreeType)
                {
                    wrong_thread.fetch_add(1);
                }
                ran.fetch_add(1);
            });
        }

        g_BackgroundTaskManager->SyncAll();
        EXPECT_EQ(ran.load(), 500);
        EXPECT_EQ(wrong_thread.load(), 0);
    }

    TEST_F(WorkerServicesTest, FileMapperCallbackGetsFileOnFileMapperThread)
    {
        Watchdog watchdog("FileMapperCallbackGetsFileOnFileMapperThread");

        const std::string path = WriteTempFile("callback contents");
        std::string received;
        ThreadContextType context = ThreadContextType::Unknown;

        g_FileMapper->MapFile(path, [&](MappedFile && file)
        {
            received = String(file.AsStringView());
            context = GetCurrentThreadContext();
        });
        g_FileMapper->SyncAll();

        EXPECT_EQ(received, "callback contents");
        EXPECT_EQ(context, ThreadContextType::FileMapper);
        std::filesystem::remove(path);
    }

    TEST_F(WorkerServicesTest, FileMapperMissingFileGivesEmptyMapping)
    {
        Watchdog watchdog("FileMapperMissingFileGivesEmptyMapping");

        bool called = false;
        bool empty = false;
        g_FileMapper->MapFile("/nonexistent/yt_worker_test_missing_file", [&](MappedFile && file)
        {
            called = true;
            empty = file.GetData().empty();
        });
        g_FileMapper->SyncAll();

        EXPECT_TRUE(called);
        EXPECT_TRUE(empty);
    }

    // The callback owns the MappedFile it is given and can keep it alive past the callback.
    TEST_F(WorkerServicesTest, FileMapperCallbackCanKeepMapping)
    {
        Watchdog watchdog("FileMapperCallbackCanKeepMapping");

        const std::string path = WriteTempFile("kept mapping");
        MappedFile kept;
        g_FileMapper->MapFile(path, [&](MappedFile && file) { kept = std::move(file); });
        g_FileMapper->SyncAll();

        EXPECT_EQ(kept.AsStringView(), "kept mapping");
        std::filesystem::remove(path);
    }

    // Many requests from several threads at once; SyncAll must not return until all are done and
    // no request may be lost.
    TEST_F(WorkerServicesTest, FileMapperManyConcurrentRequests)
    {
        Watchdog watchdog("FileMapperManyConcurrentRequests", 60);

        constexpr int Files = 16;
        std::vector<std::string> paths;
        for (int i = 0; i < Files; ++i)
        {
            paths.push_back(WriteTempFile("file " + std::to_string(i)));
        }

        constexpr int RequestsPerThread = 500;
        std::atomic<int> correct = 0;
        std::vector<std::thread> producers;
        for (int t = 0; t < 4; ++t)
        {
            producers.emplace_back([&, t]
            {
                for (int i = 0; i < RequestsPerThread; ++i)
                {
                    int index = (t * RequestsPerThread + i) % Files;
                    std::string expected = "file " + std::to_string(index);
                    g_FileMapper->MapFile(paths[index], [&correct, expected](MappedFile && file)
                    {
                        if (file.AsStringView() == expected)
                        {
                            correct.fetch_add(1);
                        }
                    });
                }
            });
        }
        for (std::thread & t : producers) { t.join(); }

        g_FileMapper->SyncAll();
        EXPECT_EQ(correct.load(), 4 * RequestsPerThread);

        for (const std::string & path : paths)
        {
            std::filesystem::remove(path);
        }
    }

    // SyncAll covers coroutines resumed through PushCoro as well as MapFile callbacks.
    TEST_F(WorkerServicesTest, FileMapperSyncAllCoversCoroutines)
    {
        Watchdog watchdog("FileMapperSyncAllCoversCoroutines");

        const std::string path = WriteTempFile("coroutine mapping");
        {
            CoroBundle<MappedFile> bundle;
            bundle.Reserve(8);
            for (int i = 0; i < 8; ++i)
            {
                bundle.PushJob(MapFileAsync(path));
            }
            g_FileMapper->SyncAll();
            bundle.WaitForCompletion();

            for (int i = 0; i < 8; ++i)
            {
                EXPECT_EQ(bundle[i].AsStringView(), "coroutine mapping");
            }
        }
        std::filesystem::remove(path);
    }

    TEST_F(WorkerServicesTest, WaitForAddrReturnsOnTimeout)
    {
        Watchdog watchdog("WaitForAddrReturnsOnTimeout", 10);

        std::atomic<int> value = 0;
        for (int i = 0; i < 1000; ++i)
        {
            MonitorAddr(&value);
            WaitForAddr(10000);
        }
        SUCCEED();
    }

    TEST_F(WorkerServicesTest, WaitForAddrWakesOnWrite)
    {
        Watchdog watchdog("WaitForAddrWakesOnWrite", 10);

        std::atomic<int> value = 0;
        std::thread writer([&]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            value.store(1);
        });

        while (value.load() == 0)
        {
            MonitorAddr(&value);
            if (value.load() != 0)
            {
                break;
            }
            WaitForAddr(1000000);
        }
        writer.join();
        EXPECT_EQ(value.load(), 1);
    }
}
