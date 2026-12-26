module;

#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <coroutine>
#include <cstddef>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

module YT:FontTests;

import :Types;
import :BlockTable;
import :JobTypes;
import :Wait;
import :Coroutine;
import :JobManager;
import :BackgroundTaskManager;
import :FileMapper;
import :OwnedBuffer;
import :FontTypes;
import :FontReference;
import :FontManager;
import :FontLoad;
import :DeferredFontLoad;
import :DeferredFontLoadInternal;
import :WorkerThread;

// Tests for FontManager, FontReference, the FontLoad coroutines and DeferredFontLoad.
// Needs a real font: uses a common system font and skips every test if none is installed.

namespace YT
{
    namespace
    {
        std::string FindSystemFont()
        {
            static const char * candidates[] = {
                "/usr/share/fonts/TTF/DejaVuSans.ttf",
                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                "/usr/share/fonts/dejavu/DejaVuSans.ttf",
                "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
                "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                "/usr/share/fonts/TTF/VeraSe.ttf",
            };
            for (const char * path : candidates)
            {
                if (std::filesystem::exists(path))
                {
                    return path;
                }
            }
            return {};
        }

        Span<const std::byte> Bytes(const std::string & s)
        {
            return { reinterpret_cast<const std::byte *>(s.data()), s.size() };
        }

        FreeTypeTask<FontReference> FromBytesOnFreeType(Span<const std::byte> data)
        {
            co_return g_FontManager->CreateFontFromBytes(OwnedBuffer(data));
        }

        FreeTypeTask<FontReference> FromMappedFileOnFreeType(String path)
        {
            co_return g_FontManager->CreateFontFromMappedFile(MappedFile(path));
        }

        // Releasing the last reference frees the font on the FreeType thread. That queue runs jobs
        // pushed from one thread in order, so once a marker job pushed after the releases has run,
        // every free queued before it has completed.
        void WaitForPendingFontFrees()
        {
            std::atomic_bool done = false;
            g_FreeTypeThreadQueue.PushWork([&done]()
            {
                done.store(true, std::memory_order_release);
                done.notify_one();
            });
            done.wait(false, std::memory_order_acquire);
        }
    }

    class FontTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            InitWait();
            SetCurrentThreadContext(ThreadContextType::Main);
            ASSERT_TRUE(JobManager::CreateJobManager());
            ASSERT_TRUE(FileMapper::CreateFileMapper());
            ASSERT_TRUE(BackgroundTaskManager::CreateBackgroundTaskManager());
            ASSERT_TRUE(FontManager::CreateFontManager());

            s_FontPath = FindSystemFont();
            if (!s_FontPath.empty())
            {
                s_FontFile = MappedFile(s_FontPath);
            }
        }

        static void TearDownTestSuite()
        {
            s_FontFile = MappedFile{};
            g_FontManager.reset();
            g_BackgroundTaskManager.reset();
            g_FileMapper.reset();
            g_JobManager.reset();
        }

        void SetUp() override
        {
            if (s_FontPath.empty() || s_FontFile.GetData().empty())
            {
                GTEST_SKIP() << "no system font found";
            }

            // Fonts released by earlier tests are freed asynchronously. Let those frees finish so a
            // slot they free can't be handed out in the middle of this test (the slot-reuse checks
            // assume the only free slot is the one the test itself released).
            WaitForPendingFontFrees();
        }

        static Span<const std::byte> FontBytes() { return s_FontFile.GetData(); }

        static inline std::string s_FontPath;
        static inline MappedFile s_FontFile;
    };

    // ---------------------------------------------------------------------------------------------
    // FontReference

    TEST(FontReferenceTest, DefaultIsInvalid)
    {
        FontReference ref;
        EXPECT_FALSE(ref);
        EXPECT_EQ(static_cast<BlockTableHandle>(ref.GetHandle()), static_cast<BlockTableHandle>(InvalidFontHandle));
        ref.Release();   // no-op
        EXPECT_FALSE(ref);
    }

    // ---------------------------------------------------------------------------------------------
    // FontManager

    TEST_F(FontTest, CreateIsIdempotent)
    {
        FontManager * manager = g_FontManager.get();
        EXPECT_TRUE(FontManager::CreateFontManager());
        EXPECT_EQ(g_FontManager.get(), manager);
    }

    TEST_F(FontTest, InvalidInputsGiveInvalidReferences)
    {
        const std::string garbage = "this is not a font file at all, just some text bytes";

        EXPECT_FALSE(g_FontManager->CreateFontFromBytes(OwnedBuffer{}));
        EXPECT_FALSE(g_FontManager->CreateFontFromBytes(OwnedBuffer(Bytes(garbage))));
        EXPECT_FALSE(g_FontManager->CreateFontFromBorrowedBytes(Span<const std::byte>{}));
        EXPECT_FALSE(g_FontManager->CreateFontFromBorrowedBytes(Bytes(garbage)));
        EXPECT_FALSE(g_FontManager->CreateFontFromMappedFile(MappedFile{}));
        EXPECT_FALSE(g_FontManager->CreateFontFromMappedFile(MappedFile("/nonexistent/yt_font_test.ttf")));
    }

    TEST_F(FontTest, CreateFromEachSource)
    {
        FontReference borrowed = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        FontReference owned = g_FontManager->CreateFontFromBytes(OwnedBuffer(FontBytes()));
        FontReference mapped = g_FontManager->CreateFontFromMappedFile(MappedFile(s_FontPath));

        EXPECT_TRUE(borrowed);
        EXPECT_TRUE(owned);
        EXPECT_TRUE(mapped);

        EXPECT_NE(borrowed.GetFontIndex(), owned.GetFontIndex());
        EXPECT_NE(owned.GetFontIndex(), mapped.GetFontIndex());
        EXPECT_NE(borrowed.GetFontIndex(), mapped.GetFontIndex());
    }

    TEST_F(FontTest, ReferenceMoveAndRelease)
    {
        FontReference a = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(a);
        const std::uint32_t index = a.GetFontIndex();

        FontReference b(std::move(a));
        EXPECT_FALSE(a);
        EXPECT_TRUE(b);
        EXPECT_EQ(b.GetFontIndex(), index);

        FontReference c = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        c = std::move(b);              // releases c's own font, takes b's
        EXPECT_FALSE(b);
        EXPECT_EQ(c.GetFontIndex(), index);

        FontReference & alias = c;
        c = std::move(alias);
        EXPECT_TRUE(c) << "self move-assignment released the font";

        c.Release();
        EXPECT_FALSE(c);
    }

    // Releasing references frees their table slots; creating and releasing many fonts must not leak
    // (ASan's leak check covers the FreeType side).
    TEST_F(FontTest, CreateAndReleaseManyTimes)
    {
        for (int i = 0; i < 200; ++i)
        {
            FontReference ref = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
            ASSERT_TRUE(ref) << "iteration " << i;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Reference counting. These detect whether a font's slot was freed by checking if the next font
    // reuses its index. Frees run on the FreeType thread, so each check after a release first waits
    // for pending frees; that also gives a wrongly scheduled free the chance to run before a
    // "still alive" check.

    TEST_F(FontTest, LastReleaseFreesSlot)
    {
        FontReference font = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(font);
        const std::uint32_t index = font.GetFontIndex();

        font.Release();
        EXPECT_FALSE(font);
        WaitForPendingFontFrees();

        FontReference next = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(next);
        EXPECT_EQ(next.GetFontIndex(), index) << "slot was not freed when the last reference was released";
    }

    TEST_F(FontTest, CopyKeepsFontAlive)
    {
        FontReference original = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(original);
        const std::uint32_t index = original.GetFontIndex();

        FontReference copy = original;
        EXPECT_TRUE(copy);
        EXPECT_EQ(copy.GetFontIndex(), index);

        original.Release();
        original.Release();     // releasing an already-released reference must not drop another count
        WaitForPendingFontFrees();

        FontReference other = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(other);
        EXPECT_NE(other.GetFontIndex(), index) << "font was destroyed while a copy still held it";
        EXPECT_TRUE(copy);

        copy.Release();
        WaitForPendingFontFrees();
        FontReference reused = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(reused);
        EXPECT_EQ(reused.GetFontIndex(), index) << "slot was not freed when the last copy was released";
    }

    TEST_F(FontTest, CopyAssignmentKeepsCount)
    {
        FontReference a = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(a);
        const std::uint32_t index = a.GetFontIndex();

        FontReference b;
        b = a;                  // empty <- font

        FontReference & alias = a;
        a = alias;              // self copy-assignment
        a = b;                  // both already refer to the same font
        EXPECT_TRUE(a);
        EXPECT_TRUE(b);

        FontReference empty;
        FontReference empty_copy = empty;   // copying an empty reference must not touch a count
        empty_copy = empty;
        EXPECT_FALSE(empty_copy);

        a.Release();
        WaitForPendingFontFrees();
        FontReference other = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(other);
        EXPECT_NE(other.GetFontIndex(), index) << "b should still be holding the font";

        b.Release();
        WaitForPendingFontFrees();
        FontReference reused = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(reused);
        EXPECT_EQ(reused.GetFontIndex(), index) << "slot was not freed when the last reference was released";
    }

    // ---------------------------------------------------------------------------------------------
    // CreateFromHandle: turning a handle back into a reference only succeeds while the font is alive.

    TEST_F(FontTest, CreateFromInvalidHandleFails)
    {
        EXPECT_FALSE(g_FontManager->CreateFromHandle(InvalidFontHandle));
    }

    TEST_F(FontTest, CreateFromHandleAddsReference)
    {
        FontReference original = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(original);
        const std::uint32_t index = original.GetFontIndex();

        FontReference from_handle = g_FontManager->CreateFromHandle(original.GetHandle());
        ASSERT_TRUE(from_handle);
        EXPECT_EQ(from_handle.GetFontIndex(), index);

        original.Release();
        WaitForPendingFontFrees();
        FontReference other = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(other);
        EXPECT_NE(other.GetFontIndex(), index) << "the reference from CreateFromHandle did not keep the font alive";

        from_handle.Release();
        WaitForPendingFontFrees();
        FontReference reused = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(reused);
        EXPECT_EQ(reused.GetFontIndex(), index) << "the reference from CreateFromHandle leaked a count";
    }

    // After the last release the count is 0, so CreateFromHandle must fail even if the queued free
    // has not run yet, rather than reviving a font that is about to be destroyed.
    TEST_F(FontTest, CreateFromHandleFailsAfterLastRelease)
    {
        FontReference font = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(font);
        const FontHandle handle = font.GetHandle();

        font.Release();
        EXPECT_FALSE(g_FontManager->CreateFromHandle(handle)) << "revived a font whose last reference was released";

        WaitForPendingFontFrees();
        EXPECT_FALSE(g_FontManager->CreateFromHandle(handle));
    }

    // A handle kept after its font was freed must not resolve to a new font that reuses the slot.
    TEST_F(FontTest, StaleHandleDoesNotResolveToReusedSlot)
    {
        FontReference first = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(first);
        const FontHandle stale = first.GetHandle();
        const std::uint32_t index = first.GetFontIndex();
        first.Release();
        WaitForPendingFontFrees();

        FontReference second = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(second);
        EXPECT_EQ(second.GetFontIndex(), index) << "expected the freed slot to be reused";

        EXPECT_FALSE(g_FontManager->CreateFromHandle(stale)) << "a stale handle resolved to the font now in its slot";
        EXPECT_TRUE(g_FontManager->CreateFromHandle(second.GetHandle()));
    }

    // Several threads copy and release references to one font while the original owner drops its
    // reference. The font must stay alive while any reference exists, and be freed exactly once after
    // the last one: a lost increment frees it early, a lost decrement leaks it.
    TEST_F(FontTest, ConcurrentCopiesAndReleasesFreeOnce)
    {
        constexpr int NumThreads = 4;
        constexpr int Iterations = 20000;

        FontReference owner = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(owner);
        const FontHandle handle = owner.GetHandle();
        const std::uint32_t index = owner.GetFontIndex();

        // The main thread keeps one reference until the workers finish, so the font must stay alive
        // for the whole run; the workers each start from their own copy (you can only copy from a
        // reference you hold).
        FontReference keeper = owner;
        std::vector<FontReference> seeds(NumThreads, owner);

        std::atomic_bool go = false;
        std::atomic_int finished = 0;
        std::vector<std::thread> threads;
        for (int thread_index = 0; thread_index < NumThreads; ++thread_index)
        {
            threads.emplace_back([&, thread_index]()
            {
                FontReference mine = std::move(seeds[thread_index]);
                while (!go.load(std::memory_order_acquire)) {}

                for (int i = 0; i < Iterations; ++i)
                {
                    FontReference copy = mine;
                    FontReference assigned;
                    assigned = copy;
                    copy.Release();
                }

                mine.Release();
                finished.fetch_add(1, std::memory_order_release);
            });
        }

        go.store(true, std::memory_order_release);
        owner.Release();

        // No ASSERT inside the loop: returning early with the workers still joinable would terminate
        // the process instead of reporting the failure.
        int alive_checks = 0;
        bool freed_early = false;
        while (!freed_early && finished.load(std::memory_order_acquire) < NumThreads)
        {
            freed_early = !g_FontManager->CreateFromHandle(handle);
            ++alive_checks;
        }

        for (std::thread & thread : threads)
        {
            thread.join();
        }

        EXPECT_FALSE(freed_early) << "font was freed while references to it still existed";
        EXPECT_GT(alive_checks, 0);
        EXPECT_TRUE(g_FontManager->CreateFromHandle(handle)) << "font was freed while the keeper still held it";

        keeper.Release();
        WaitForPendingFontFrees();

        EXPECT_FALSE(g_FontManager->CreateFromHandle(handle)) << "font outlived its last reference";
        FontReference reused = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(reused);
        EXPECT_EQ(reused.GetFontIndex(), index) << "slot was not freed after the last reference was released";
    }

    // Releasing the last reference queues the free on the FreeType thread. Destroying the manager while
    // that free is still queued must wait for it rather than freeing the table out from under it.
    TEST_F(FontTest, ManagerShutdownWaitsForPendingFree)
    {
        // Hold the FreeType thread so the free stays queued until the test lets it run.
        std::atomic_bool release_freetype_thread = false;
        g_FreeTypeThreadQueue.PushWork([&release_freetype_thread]()
        {
            release_freetype_thread.wait(false, std::memory_order_acquire);
        });

        FontReference font = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(font);
        font.Release();     // queues the free behind the blocking job

        std::atomic_bool reset_done = false;
        std::thread resetter([&reset_done]()
        {
            g_FontManager.reset();
            reset_done.store(true, std::memory_order_release);
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        EXPECT_FALSE(reset_done.load(std::memory_order_acquire)) << "the manager was destroyed while a free was still queued";

        release_freetype_thread.store(true, std::memory_order_release);
        release_freetype_thread.notify_one();
        resetter.join();
        EXPECT_TRUE(reset_done.load(std::memory_order_acquire));

        ASSERT_TRUE(FontManager::CreateFontManager());
    }

    // ---------------------------------------------------------------------------------------------
    // FontLoad coroutines

    TEST_F(FontTest, LoadFontFromEverySource)
    {
        OwnedBuffer owned(FontBytes());
        const std::string missing = "/nonexistent/yt_font_test.ttf";
        const std::string garbage = "not a font";

        CoroBundle<FontReference> bundle;
        bundle.Reserve(6);
        bundle.PushJob(LoadFontFromMemory(FontBytes()));
        bundle.PushJob(LoadFontFromOwnedBuffer(std::move(owned)));
        bundle.PushJob(LoadFontFromBorrowedMemory(FontBytes()));
        bundle.PushJob(LoadFontFromFile(s_FontPath));
        bundle.PushJob(LoadFontFromFile(missing));
        bundle.PushJob(LoadFontFromMemory(Bytes(garbage)));
        bundle.WaitForCompletion();

        EXPECT_TRUE(bundle[0]) << "LoadFontFromMemory";
        EXPECT_TRUE(bundle[1]) << "LoadFontFromOwnedBuffer";
        EXPECT_TRUE(bundle[2]) << "LoadFontFromBorrowedMemory";
        EXPECT_TRUE(bundle[3]) << "LoadFontFromFile";
        EXPECT_FALSE(bundle[4]) << "missing file";
        EXPECT_FALSE(bundle[5]) << "garbage bytes";

        EXPECT_TRUE(owned.empty()) << "LoadFontFromOwnedBuffer should take ownership of the buffer";
    }

    // LoadFontFromMemory copies the bytes, so the source can go away before the FreeType thread runs.
    TEST_F(FontTest, LoadFontFromMemoryCopiesSource)
    {
        CoroBundle<FontReference> bundle;
        bundle.Reserve(1);
        {
            std::vector<std::byte> temporary(FontBytes().begin(), FontBytes().end());
            bundle.PushJob(LoadFontFromMemory(temporary));
        }
        bundle.WaitForCompletion();
        EXPECT_TRUE(bundle[0]);
    }

    TEST_F(FontTest, CreateFontsOnFreeTypeThread)
    {
        CoroBundle<FontReference> bundle;
        bundle.Reserve(2);
        bundle.PushJob(FromBytesOnFreeType(FontBytes()));
        bundle.PushJob(FromMappedFileOnFreeType(s_FontPath));
        bundle.WaitForCompletion();

        EXPECT_TRUE(bundle[0]);
        EXPECT_TRUE(bundle[1]);
    }

    TEST_F(FontTest, ManyConcurrentLoadsGetDistinctFonts)
    {
        constexpr int Count = 64;
        CoroBundle<FontReference> bundle;
        bundle.Reserve(Count);
        for (int i = 0; i < Count; ++i)
        {
            bundle.PushJob(LoadFontFromBorrowedMemory(FontBytes()));
        }
        bundle.WaitForCompletion();

        std::vector<std::uint32_t> indices;
        for (int i = 0; i < Count; ++i)
        {
            ASSERT_TRUE(bundle[i]) << "load " << i;
            indices.push_back(bundle[i].GetFontIndex());
        }
        std::sort(indices.begin(), indices.end());
        EXPECT_EQ(std::adjacent_find(indices.begin(), indices.end()), indices.end()) << "two fonts share a slot";
    }

    // Fonts are created on the FreeType thread while the main thread releases others. FreeType's
    // FT_Library isn't thread-safe for concurrent face creation and destruction; run under
    // ThreadSanitizer to check whether FontManager serializes them.
    TEST_F(FontTest, ReleaseOnMainWhileCreatingOnFreeType)
    {
        for (int round = 0; round < 10; ++round)
        {
            std::vector<FontReference> to_release;
            for (int i = 0; i < 16; ++i)
            {
                to_release.push_back(g_FontManager->CreateFontFromBorrowedBytes(FontBytes()));
            }

            CoroBundle<FontReference> bundle;
            bundle.Reserve(16);
            for (int i = 0; i < 16; ++i)
            {
                bundle.PushJob(FromBytesOnFreeType(FontBytes()));
            }

            to_release.clear();   // DestroyFont on main, racing the creations
            bundle.WaitForCompletion();

            for (int i = 0; i < 16; ++i)
            {
                ASSERT_TRUE(bundle[i]) << "round " << round << " load " << i;
            }
        }
    }

    // A FontReference that outlives the FontManager must not touch it when released.
    TEST_F(FontTest, ReferenceOutlivingManagerIsSafe)
    {
        FontReference ref = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(ref);

        g_FontManager.reset();
        ref.Release();
        EXPECT_FALSE(ref);

        ASSERT_TRUE(FontManager::CreateFontManager());
    }

    // ---------------------------------------------------------------------------------------------
    // DeferredFontLoad
    //
    // Start/Finalize move a process-wide state machine (PreStartup -> Started -> Finalized), so each
    // test resets it to PreStartup first. Contract-violation tests are death tests: they need the
    // contracts evaluation semantic to be enforce (the default; Debug builds).

    class DeferredFontLoadTest : public FontTest
    {
    protected:
        void SetUp() override
        {
            FontTest::SetUp();
            if (IsSkipped())
            {
                return;
            }

            ASSERT_EQ(g_DeferredFontLoadHead, nullptr) << "a previous test left pending deferred loads";
            ASSERT_EQ(g_DeferredFontTeardownHead, nullptr) << "a started deferred load did not unlink itself when destroyed";
            g_DeferredFontLoadState = DeferredFontLoadState::PreStartup;
            GTEST_FLAG_SET(death_test_style, "threadsafe");   // worker threads are running
        }
    };

    TEST_F(DeferredFontLoadTest, LoadsFromFileAndMemory)
    {
        DeferredFontLoad from_file(s_FontPath);
        DeferredFontLoad from_memory(FontBytes());
        DeferredFontLoad from_missing(StringView("/nonexistent/yt_font_test.ttf"));

        EXPECT_FALSE(static_cast<const FontReference &>(from_file)) << "nothing loads before Start";

        DeferredFontLoadInternal::Start();
        EXPECT_EQ(g_DeferredFontLoadHead, nullptr) << "Start should consume the pending list";
        EXPECT_EQ(g_DeferredFontLoadState, DeferredFontLoadState::Started);
        DeferredFontLoadInternal::Finalize();
        EXPECT_EQ(g_DeferredFontLoadState, DeferredFontLoadState::Finalized);

        EXPECT_TRUE(*from_file);
        EXPECT_TRUE(*from_memory);
        EXPECT_FALSE(*from_missing);

        EXPECT_TRUE(from_file->IsValid());
        EXPECT_EQ(from_file->GetFontIndex(), (*from_file).GetFontIndex());
        EXPECT_FALSE(from_missing->IsValid());
    }

    // The manager releases the deferred fonts' references when it is destroyed, so they aren't reported
    // as leaks and the loads' own destructors (at static destruction, for real globals) have nothing
    // left to release.
    TEST_F(DeferredFontLoadTest, ManagerReleasesDeferredFonts)
    {
        DeferredFontLoad load(FontBytes());
        DeferredFontLoadInternal::Start();
        DeferredFontLoadInternal::Finalize();
        ASSERT_TRUE(*load);

        testing::internal::CaptureStdout();
        g_FontManager.reset();
        const std::string output = testing::internal::GetCapturedStdout();

        EXPECT_FALSE(*load) << "the manager did not release the deferred font's reference";
        EXPECT_EQ(output.find("Leaked font"), std::string::npos) << "deferred font reported as leaked: " << output;

        ASSERT_TRUE(FontManager::CreateFontManager());
    }

    TEST_F(DeferredFontLoadTest, StartWithNothingPending)
    {
        DeferredFontLoadInternal::Start();
        DeferredFontLoadInternal::Finalize();
        EXPECT_EQ(g_DeferredFontLoadState, DeferredFontLoadState::Finalized);
    }

    // Loads destroyed before Start unlink themselves; the rest of the list is still loaded.
    TEST_F(DeferredFontLoadTest, DestroyedBeforeStartIsUnlinked)
    {
        DeferredFontLoad first(FontBytes());
        {
            DeferredFontLoad middle(FontBytes());
            DeferredFontLoad last(FontBytes());   // list head while alive
        }
        EXPECT_EQ(g_DeferredFontLoadHead, &first);

        DeferredFontLoadInternal::Start();
        DeferredFontLoadInternal::Finalize();
        EXPECT_TRUE(*first);
    }

    TEST_F(DeferredFontLoadTest, DestroyedAfterFinalizeIsSafe)
    {
        {
            DeferredFontLoad load(FontBytes());
            DeferredFontLoadInternal::Start();
            DeferredFontLoadInternal::Finalize();
            EXPECT_TRUE(*load);
        }
        EXPECT_EQ(g_DeferredFontLoadHead, nullptr);
    }

    TEST_F(DeferredFontLoadTest, ConstructAfterStartViolatesContract)
    {
        DeferredFontLoadInternal::Start();
        EXPECT_DEATH({ DeferredFontLoad late(FontBytes()); }, "");
        EXPECT_DEATH({ DeferredFontLoad late{ StringView(s_FontPath) }; }, "");
        DeferredFontLoadInternal::Finalize();
    }

    TEST_F(DeferredFontLoadTest, ConstructAfterFinalizeViolatesContract)
    {
        DeferredFontLoadInternal::Start();
        DeferredFontLoadInternal::Finalize();
        EXPECT_DEATH({ DeferredFontLoad late(FontBytes()); }, "");
    }

    TEST_F(DeferredFontLoadTest, StartTwiceViolatesContract)
    {
        DeferredFontLoadInternal::Start();
        EXPECT_DEATH(DeferredFontLoadInternal::Start(), "");
        DeferredFontLoadInternal::Finalize();
    }

    TEST_F(DeferredFontLoadTest, FinalizeWithoutStartViolatesContract)
    {
        EXPECT_DEATH(DeferredFontLoadInternal::Finalize(), "");
    }

    TEST_F(DeferredFontLoadTest, FinalizeTwiceViolatesContract)
    {
        DeferredFontLoadInternal::Start();
        DeferredFontLoadInternal::Finalize();
        EXPECT_DEATH(DeferredFontLoadInternal::Finalize(), "");
    }
}
