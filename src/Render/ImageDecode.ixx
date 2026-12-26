module YT:ImageDecode;

import std;

import :Types;
import :RenderTypes;
import :Coroutine;
import :OpaqueBuffer;

namespace YT
{
    class ImageLoadInfo final
    {
    public:
        ImageLoadInfo() noexcept = default;

        ImageLoadInfo(std::uint32_t tex_width, std::uint32_t tex_height, std::uint32_t tex_channels,
                      ImageFormat format, void * pixels, void (*free_pixels)(void *),
                      Span<const std::byte> tex_data) noexcept
            : m_TexWidth(tex_width)
            , m_TexHeight(tex_height)
            , m_TexChannels(tex_channels)
            , m_Format(format)
            , m_PixelBuffer(pixels, tex_data, free_pixels)
        {
        }

        ImageLoadInfo(const ImageLoadInfo &) = delete;
        ImageLoadInfo & operator=(const ImageLoadInfo &) = delete;

        ImageLoadInfo(ImageLoadInfo && rhs) noexcept = default;
        ImageLoadInfo & operator=(ImageLoadInfo && rhs) noexcept = default;

        ~ImageLoadInfo() noexcept = default;

        operator bool() const noexcept
        {
            return m_PixelBuffer;
        }

        [[nodiscard]] std::uint32_t GetTexWidth() const noexcept { return m_TexWidth; }
        [[nodiscard]] std::uint32_t GetTexHeight() const noexcept { return m_TexHeight; }
        [[nodiscard]] std::uint32_t GetTexChannels() const noexcept { return m_TexChannels; }
        [[nodiscard]] ImageFormat GetFormat() const noexcept { return m_Format; }

        OpaqueBuffer StealData() noexcept
        {
            return std::move(m_PixelBuffer);
        }

    private:
        std::uint32_t m_TexWidth = 0;
        std::uint32_t m_TexHeight = 0;
        std::uint32_t m_TexChannels = 0;
        ImageFormat m_Format = ImageFormat::R8G8B8A8Unorm;
        OpaqueBuffer m_PixelBuffer;
    };

    MaybeInvalid<ImageLoadInfo> DecodeImage(Span<const std::byte> image_file_data) noexcept;
    BackgroundTask<MaybeInvalid<ImageLoadInfo>> DecodeImageAsync(Span<const std::byte> image_file_data) noexcept;
    BackgroundTask<MaybeInvalid<ImageLoadInfo>> DecodeImageFileAsync(StringView file_name) noexcept;
}
