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

    TEST_F(FontTest, DestroyFontWithInvalidHandleIsNoOp)
    {
        g_FontManager->DestroyFont(InvalidFontHandle);
        SUCCEED();
    }

    // A reference released twice (DestroyFont then the reference's own Release) must not free a
    // slot that has since been reused by another font.
    TEST_F(FontTest, StaleHandleDoesNotDestroyReusedSlot)
    {
        FontReference first = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(first);
        const FontHandle stale = first.GetHandle();
        first.Release();

        FontReference second = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(second);

        g_FontManager->DestroyFont(stale);   // stale generation: must be ignored

        FontReference third = g_FontManager->CreateFontFromBorrowedBytes(FontBytes());
        ASSERT_TRUE(third);
        EXPECT_NE(second.GetFontIndex(), third.GetFontIndex()) << "the stale handle freed a live font's slot";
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
        // Not tested: DeferredFontLoad::operator-> returns `const FontReference &` rather than a pointer,
        // so `from_file->GetFontIndex()` doesn't compile ("result of operator->() yields non-pointer result").
    }

    TEST_F(DeferredFontLoadTest, StartWithNothingPending)
    {
        DeferredFontLoadInternal::Start();
        DeferredFontLoadInternal::Finalize();
        EXPECT_EQ(g_DeferredFontLoadState, DeferredFontLoadState::Finalized);
    }

    TEST_F(DeferredFontLoadTest, FinalizeThroughManager)
    {
        DeferredFontLoad load(FontBytes());
        DeferredFontLoadInternal::Start();
        g_FontManager->FinalizeDeferredFontLoads();
        EXPECT_TRUE(*load);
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
