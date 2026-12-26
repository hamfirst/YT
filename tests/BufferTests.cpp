module;

#include <gtest/gtest.h>
#include <atomic>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

module YT:BufferTests;

import :Types;
import :JobTypes;
import :Wait;
import :Coroutine;
import :JobManager;
import :BackgroundTaskManager;
import :FileMapper;
import :OwnedBuffer;
import :RenderTypes;
import :ImageLoad;
import :ImageDecode;
import :OpaqueBuffer;
import :ImageReference;
import :DeferredImageLoad;
import :DeferredImageLoadInternal;

// Tests for plain data / loader types: OwnedBuffer, Types helpers, MappedFile, ImageLoadInfo,
// DecodeImage and the async image decoders (no Vulkan: CreateImage / LoadImageFrom* are not used).

namespace YT
{
    namespace
    {
        Span<const std::byte> Bytes(const std::string & s)
        {
            return { reinterpret_cast<const std::byte *>(s.data()), s.size() };
        }

        std::string ToString(Span<const std::byte> span)
        {
            return { reinterpret_cast<const char *>(span.data()), span.size() };
        }

        std::string TempPath(const char * tag)
        {
            static std::atomic<int> counter = 0;
            return (std::filesystem::temp_directory_path() /
                ("yt_buffer_test_" + std::to_string(::getpid()) + "_" + tag + "_" + std::to_string(counter.fetch_add(1)))).string();
        }

        std::string WriteTempFile(const char * tag, const std::string & contents)
        {
            std::string path = TempPath(tag);
            std::ofstream(path, std::ios::binary) << contents;
            return path;
        }

        // Uncompressed true-colour TGA, top-left origin. pixels are BGR(A) per pixel.
        std::vector<std::byte> MakeTga(std::uint16_t width, std::uint16_t height, std::uint8_t bpp, const std::vector<std::uint8_t> & pixels)
        {
            std::vector<std::uint8_t> file(18, 0);
            file[2] = 2;                                   // uncompressed true-colour
            file[12] = static_cast<std::uint8_t>(width & 0xFF);
            file[13] = static_cast<std::uint8_t>(width >> 8);
            file[14] = static_cast<std::uint8_t>(height & 0xFF);
            file[15] = static_cast<std::uint8_t>(height >> 8);
            file[16] = bpp;
            file[17] = static_cast<std::uint8_t>(0x20 | (bpp == 32 ? 8 : 0)); // top-left origin, alpha bits
            file.insert(file.end(), pixels.begin(), pixels.end());

            std::vector<std::byte> result(file.size());
            std::memcpy(result.data(), file.data(), file.size());
            return result;
        }

        std::atomic<int> g_FreeCalls = 0;
        void CountingFree(void *) noexcept { g_FreeCalls.fetch_add(1); }

        ImageLoadInfo MakeInfo(void * pixels, std::uint32_t w = 1, std::uint32_t h = 1)
        {
            return ImageLoadInfo(w, h, 4, ImageFormat::R8G8B8A8Unorm, pixels, &CountingFree,
                Span<const std::byte>(static_cast<const std::byte *>(pixels), w * h * 4));
        }
    }

    // ---------------------------------------------------------------------------------------------
    // OwnedBuffer

    TEST(OwnedBufferTest, DefaultIsEmpty)
    {
        OwnedBuffer buffer;
        EXPECT_TRUE(buffer.empty());
        EXPECT_FALSE(buffer);
        EXPECT_TRUE(buffer.AsSpan().empty());
    }

    TEST(OwnedBufferTest, EmptySpanGivesEmptyBuffer)
    {
        OwnedBuffer buffer(Span<const std::byte>{});
        EXPECT_TRUE(buffer.empty());
        EXPECT_FALSE(buffer);
    }

    TEST(OwnedBufferTest, CopiesTheSourceBytes)
    {
        std::string source = "owned buffer contents";
        OwnedBuffer buffer(Bytes(source));

        ASSERT_TRUE(buffer);
        EXPECT_EQ(buffer.AsSpan().size(), source.size());
        EXPECT_NE(static_cast<const void *>(buffer.AsSpan().data()), static_cast<const void *>(source.data()));

        source[0] = 'X';   // the copy must not follow the source
        EXPECT_EQ(ToString(buffer.AsSpan()), "owned buffer contents");
    }

    TEST(OwnedBufferTest, MoveConstructTransfersOwnership)
    {
        OwnedBuffer a(Bytes("abc"));
        const std::byte * data = a.AsSpan().data();

        OwnedBuffer b(std::move(a));
        EXPECT_TRUE(a.empty());
        EXPECT_EQ(b.AsSpan().data(), data);
        EXPECT_EQ(ToString(b.AsSpan()), "abc");
    }

    TEST(OwnedBufferTest, MoveAssignReleasesOldAndTakesNew)
    {
        OwnedBuffer a(Bytes("first"));
        OwnedBuffer b(Bytes("second"));

        a = std::move(b);
        EXPECT_TRUE(b.empty());
        EXPECT_EQ(ToString(a.AsSpan()), "second");

        a = OwnedBuffer{};
        EXPECT_TRUE(a.empty());
    }

    TEST(OwnedBufferTest, SelfMoveAssignKeepsContents)
    {
        OwnedBuffer a(Bytes("self"));
        OwnedBuffer & alias = a;
        a = std::move(alias);
        EXPECT_EQ(ToString(a.AsSpan()), "self");
    }

    // ---------------------------------------------------------------------------------------------
    // Types helpers

    TEST(TypesTest, CreateByteSpanCoversObject)
    {
        const std::uint32_t value = 0x11223344;
        Span<const std::byte> span = CreateByteSpan(value);
        EXPECT_EQ(span.size(), sizeof(value));
        EXPECT_EQ(static_cast<const void *>(span.data()), static_cast<const void *>(&value));

        const std::uint8_t array[5] = { 1, 2, 3, 4, 5 };
        EXPECT_EQ(CreateByteSpan(array).size(), 5u);
    }

    TEST(TypesTest, Format)
    {
        EXPECT_EQ(Format("{} + {} = {}", 1, 2, 3), "1 + 2 = 3");
        EXPECT_EQ(Format("{:>4}", "x"), "   x");
    }

    TEST(TypesTest, WarnCheckReturnsCondition)
    {
        EXPECT_TRUE(WarnCheck(true));
        EXPECT_FALSE(WarnCheck(false));
    }

    // ---------------------------------------------------------------------------------------------
    // MappedFile

    TEST(MappedFileTest, MapsFileContents)
    {
        const std::string path = WriteTempFile("map", "mapped file contents");
        {
            MappedFile file(path);
            EXPECT_EQ(file.AsStringView(), "mapped file contents");
            EXPECT_EQ(file.GetData().size(), 20u);
        }
        std::filesystem::remove(path);
    }

    TEST(MappedFileTest, MissingFileIsEmpty)
    {
        MappedFile file(TempPath("missing"));
        EXPECT_TRUE(file.GetData().empty());
        EXPECT_TRUE(file.AsStringView().empty());
    }

    TEST(MappedFileTest, EmptyFileIsEmpty)
    {
        const std::string path = WriteTempFile("empty", "");
        {
            MappedFile file(path);
            EXPECT_TRUE(file.GetData().empty());
        }
        std::filesystem::remove(path);
    }

    TEST(MappedFileTest, DefaultIsEmpty)
    {
        MappedFile file;
        EXPECT_TRUE(file.GetData().empty());
    }

    TEST(MappedFileTest, MoveConstructAndAssign)
    {
        const std::string path_a = WriteTempFile("move_a", "aaaa");
        const std::string path_b = WriteTempFile("move_b", "bbbbbb");
        {
            MappedFile a(path_a);
            MappedFile b(std::move(a));
            EXPECT_TRUE(a.GetData().empty());
            EXPECT_EQ(b.AsStringView(), "aaaa");

            MappedFile c(path_b);
            b = std::move(c);                 // unmaps "aaaa", takes "bbbbbb"
            EXPECT_TRUE(c.GetData().empty());
            EXPECT_EQ(b.AsStringView(), "bbbbbb");
        }
        std::filesystem::remove(path_a);
        std::filesystem::remove(path_b);
    }

    TEST(MappedFileTest, SelfMoveAssignKeepsMapping)
    {
        const std::string path = WriteTempFile("self", "self move");
        {
            MappedFile a(path);
            MappedFile & alias = a;
            a = std::move(alias);
            EXPECT_EQ(a.AsStringView(), "self move") << "self move-assignment unmapped the file";
        }
        std::filesystem::remove(path);
    }

    // MappedFile(StringView) passes file_name.data() to open(), which needs a NUL terminator a
    // string_view doesn't guarantee. A view of the first part of a longer string should map just that path.
    TEST(MappedFileTest, NonTerminatedStringViewPath)
    {
        const std::string path = WriteTempFile("view", "view contents");
        const std::string longer = path + "_suffix_that_is_not_part_of_the_path";
        {
            MappedFile file(StringView(longer).substr(0, path.size()));
            EXPECT_EQ(file.AsStringView(), "view contents");
        }
        std::filesystem::remove(path);
    }

    // ---------------------------------------------------------------------------------------------
    // ImageLoadInfo

    TEST(ImageLoadInfoTest, DefaultIsEmpty)
    {
        ImageLoadInfo info;
        EXPECT_FALSE(info);
        EXPECT_EQ(info.GetTexWidth(), 0u);
        EXPECT_TRUE(info.StealData().GetData().empty());
    }

    TEST(ImageLoadInfoTest, DestructorFreesPixelsOnce)
    {
        g_FreeCalls = 0;
        std::uint32_t pixel = 0;
        {
            ImageLoadInfo info = MakeInfo(&pixel);
            EXPECT_TRUE(info);
            EXPECT_EQ(info.GetTexWidth(), 1u);
            EXPECT_EQ(info.GetTexChannels(), 4u);
        }
        EXPECT_EQ(g_FreeCalls.load(), 1);
    }

    TEST(ImageLoadInfoTest, MoveTransfersOwnership)
    {
        g_FreeCalls = 0;
        std::uint32_t pixel = 0;
        {
            ImageLoadInfo a = MakeInfo(&pixel, 1, 1);
            ImageLoadInfo b(std::move(a));
            EXPECT_FALSE(a);
            EXPECT_TRUE(a.StealData().GetData().empty());
            EXPECT_TRUE(b);
            EXPECT_EQ(b.GetTexWidth(), 1u);
        }
        EXPECT_EQ(g_FreeCalls.load(), 1);
    }

    TEST(ImageLoadInfoTest, MoveAssignFreesOldPixels)
    {
        g_FreeCalls = 0;
        std::uint32_t pixel_a = 0;
        std::uint32_t pixel_b = 0;
        {
            ImageLoadInfo a = MakeInfo(&pixel_a);
            ImageLoadInfo b = MakeInfo(&pixel_b);
            a = std::move(b);
            EXPECT_EQ(g_FreeCalls.load(), 1) << "a's original pixels should be freed on assignment";
            EXPECT_FALSE(b);

            ImageLoadInfo & alias = a;
            a = std::move(alias);
            EXPECT_TRUE(a) << "self move-assignment dropped the pixels";

            OpaqueBuffer pixels = a.StealData();
            EXPECT_EQ(static_cast<const void *>(pixels.GetData().data()), static_cast<const void *>(&pixel_b));
        }
        EXPECT_EQ(g_FreeCalls.load(), 2);
    }

    // ---------------------------------------------------------------------------------------------
    // DecodeImage (stb)

    TEST(DecodeImageTest, DecodesRgbTgaToRgba)
    {
        // 2x1: pure red, pure blue (stored BGR)
        std::vector<std::byte> tga = MakeTga(2, 1, 24, { 0, 0, 255,   255, 0, 0 });

        ImageLoadInfo info = DecodeImage(tga);
        ASSERT_TRUE(info);
        EXPECT_EQ(info.GetTexWidth(), 2u);
        EXPECT_EQ(info.GetTexHeight(), 1u);
        EXPECT_EQ(info.GetTexChannels(), 3u) << "channels reports the file's channel count";
        EXPECT_EQ(info.GetFormat(), ImageFormat::R8G8B8A8Unorm);

        OpaqueBuffer pixels = info.StealData();
        ASSERT_EQ(pixels.GetData().size(), 2u * 1u * 4u);

        const auto * p = reinterpret_cast<const std::uint8_t *>(pixels.GetData().data());
        EXPECT_EQ(p[0], 255); EXPECT_EQ(p[1], 0);   EXPECT_EQ(p[2], 0);   EXPECT_EQ(p[3], 255);
        EXPECT_EQ(p[4], 0);   EXPECT_EQ(p[5], 0);   EXPECT_EQ(p[6], 255); EXPECT_EQ(p[7], 255);
    }

    TEST(DecodeImageTest, DecodesRgbaTgaKeepingAlpha)
    {
        std::vector<std::byte> tga = MakeTga(1, 2, 32, { 10, 20, 30, 40,   50, 60, 70, 80 });

        ImageLoadInfo info = DecodeImage(tga);
        ASSERT_TRUE(info);
        EXPECT_EQ(info.GetTexWidth(), 1u);
        EXPECT_EQ(info.GetTexHeight(), 2u);
        EXPECT_EQ(info.GetTexChannels(), 4u);

        OpaqueBuffer pixels = info.StealData();
        const auto * p = reinterpret_cast<const std::uint8_t *>(pixels.GetData().data());
        EXPECT_EQ(p[0], 30); EXPECT_EQ(p[1], 20); EXPECT_EQ(p[2], 10); EXPECT_EQ(p[3], 40);
        EXPECT_EQ(p[4], 70); EXPECT_EQ(p[5], 60); EXPECT_EQ(p[6], 50); EXPECT_EQ(p[7], 80);
    }

    TEST(DecodeImageTest, DecodesPngAsset)
    {
        const std::filesystem::path png = std::filesystem::path(__FILE__).parent_path().parent_path() / "assets" / "cs-black-000.png";
        if (!std::filesystem::exists(png))
        {
            GTEST_SKIP() << "asset not found: " << png;
        }

        MappedFile file(png.string());
        ImageLoadInfo info = DecodeImage(file.GetData());
        ASSERT_TRUE(info);
        EXPECT_GT(info.GetTexWidth(), 0u);
        EXPECT_GT(info.GetTexHeight(), 0u);
        EXPECT_EQ(info.StealData().GetData().size(), std::size_t{ info.GetTexWidth() } * info.GetTexHeight() * 4);
    }

    TEST(DecodeImageTest, GarbageGivesEmpty)
    {
        std::string garbage = "definitely not an image file";
        EXPECT_FALSE(DecodeImage(Bytes(garbage)));
    }

    TEST(DecodeImageTest, EmptyInputGivesEmpty)
    {
        EXPECT_FALSE(DecodeImage(Span<const std::byte>{}));
    }

    TEST(DecodeImageTest, TruncatedImageGivesEmpty)
    {
        std::vector<std::byte> tga = MakeTga(4, 4, 24, std::vector<std::uint8_t>(4 * 4 * 3, 7));
        tga.resize(18 + 5);   // header plus a few pixel bytes
        ImageLoadInfo info = DecodeImage(tga);
        // stb may either reject the file or zero-fill; it must not read out of bounds (ASan checks that).
        if (info)
        {
            EXPECT_EQ(info.StealData().GetData().size(), 4u * 4u * 4u);
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Async decoders (background + file mapper threads)

    class ImageDecodeAsyncTest : public ::testing::Test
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

    TEST_F(ImageDecodeAsyncTest, DecodeImageAsyncFromMemory)
    {
        std::vector<std::byte> tga = MakeTga(3, 2, 24, std::vector<std::uint8_t>(3 * 2 * 3, 9));

        CoroBundle<ImageLoadInfo> bundle;
        bundle.Reserve(1);
        bundle.PushJob(DecodeImageAsync(tga));
        bundle.WaitForCompletion();

        ASSERT_TRUE(bundle[0]);
        EXPECT_EQ(bundle[0].GetTexWidth(), 3u);
        EXPECT_EQ(bundle[0].GetTexHeight(), 2u);
    }

    TEST_F(ImageDecodeAsyncTest, DecodeImageFileAsync)
    {
        std::vector<std::byte> tga = MakeTga(2, 2, 32, std::vector<std::uint8_t>(2 * 2 * 4, 200));
        const std::string path = WriteTempFile("tga", std::string(reinterpret_cast<const char *>(tga.data()), tga.size()));
        const std::string missing = TempPath("missing");   // named: the coroutine keeps a view of it
        {
            CoroBundle<ImageLoadInfo> bundle;
            bundle.Reserve(2);
            bundle.PushJob(DecodeImageFileAsync(path));
            bundle.PushJob(DecodeImageFileAsync(missing));
            bundle.WaitForCompletion();

            ASSERT_TRUE(bundle[0]);
            EXPECT_EQ(bundle[0].GetTexWidth(), 2u);
            EXPECT_EQ(bundle[0].GetTexChannels(), 4u);
            EXPECT_FALSE(bundle[1]) << "a missing file should decode to an empty ImageLoadInfo";
        }
        std::filesystem::remove(path);
    }

    // ---------------------------------------------------------------------------------------------
    // DeferredImageLoad
    //
    // Actually loading an image needs the RenderManager (Vulkan), so these tests only cover the
    // pending list, the destructor and the Start/Finalize state machine, and always call Start with
    // nothing pending. Contract-violation tests are death tests and need the enforce semantic (Debug).

    class DeferredImageLoadTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_EQ(g_DeferredImageLoadHead, nullptr) << "a previous test left pending deferred loads";
            g_DeferredImageLoadState = DeferredImageLoadState::PreStartup;
            GTEST_FLAG_SET(death_test_style, "threadsafe");
        }

        static inline const std::byte s_Bytes[4] = {};
    };

    TEST_F(DeferredImageLoadTest, StartAndFinalizeWithNothingPending)
    {
        DeferredImageLoadInternal::Start();
        EXPECT_EQ(g_DeferredImageLoadState, DeferredImageLoadState::Started);
        DeferredImageLoadInternal::Finalize();
        EXPECT_EQ(g_DeferredImageLoadState, DeferredImageLoadState::Finalized);
    }

    TEST_F(DeferredImageLoadTest, ConstructionLinksAndDestructionUnlinks)
    {
        std::optional<DeferredImageLoad> a;
        std::optional<DeferredImageLoad> b;
        std::optional<DeferredImageLoad> c;
        a.emplace(Span<const std::byte>(s_Bytes));
        b.emplace(StringView("/nonexistent/yt_image_test.png"));
        c.emplace(Span<const std::byte>(s_Bytes));
        EXPECT_EQ(g_DeferredImageLoadHead, &*c);

        EXPECT_FALSE(static_cast<const ImageReference &>(*a)) << "nothing loads before Start";

        b.reset();                                  // middle of the list
        EXPECT_EQ(g_DeferredImageLoadHead, &*c);
        c.reset();                                  // head of the list
        EXPECT_EQ(g_DeferredImageLoadHead, &*a);
        a.reset();                                  // last one
        EXPECT_EQ(g_DeferredImageLoadHead, nullptr);

        DeferredImageLoadInternal::Start();         // nothing pending: no Vulkan needed
        DeferredImageLoadInternal::Finalize();
    }

    TEST_F(DeferredImageLoadTest, ConstructAfterStartViolatesContract)
    {
        DeferredImageLoadInternal::Start();
        EXPECT_DEATH({ DeferredImageLoad late{ Span<const std::byte>(s_Bytes) }; }, "");
        EXPECT_DEATH({ DeferredImageLoad late{ StringView("/nonexistent/yt_image_test.png") }; }, "");
        DeferredImageLoadInternal::Finalize();
    }

    TEST_F(DeferredImageLoadTest, ConstructAfterFinalizeViolatesContract)
    {
        DeferredImageLoadInternal::Start();
        DeferredImageLoadInternal::Finalize();
        EXPECT_DEATH({ DeferredImageLoad late{ Span<const std::byte>(s_Bytes) }; }, "");
    }

    TEST_F(DeferredImageLoadTest, StartTwiceViolatesContract)
    {
        DeferredImageLoadInternal::Start();
        EXPECT_DEATH(DeferredImageLoadInternal::Start(), "");
        DeferredImageLoadInternal::Finalize();
    }

    TEST_F(DeferredImageLoadTest, FinalizeWithoutStartViolatesContract)
    {
        EXPECT_DEATH(DeferredImageLoadInternal::Finalize(), "");
    }

    TEST_F(DeferredImageLoadTest, FinalizeTwiceViolatesContract)
    {
        DeferredImageLoadInternal::Start();
        DeferredImageLoadInternal::Finalize();
        EXPECT_DEATH(DeferredImageLoadInternal::Finalize(), "");
    }
}
