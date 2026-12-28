module;

#include <stb_image.h>

module YT:ImageLoadImpl;

import std;

import :ImageLoad;
import :ImageDecode;
import :Types;
import :Coroutine;
import :FileMapper;
import :RenderManager;

namespace YT
{
    void FreeStbiPixels(void * pixels) noexcept
    {
        stbi_image_free(pixels);
    }

    Optional<ImageSize> DecodeImageSize(Span<const std::byte> image_data) noexcept
    {
        int tex_width = 0;
        int tex_height = 0;
        int tex_channels = 0;
        int result = stbi_info_from_memory(reinterpret_cast<stbi_uc const *>(image_data.data()),
            image_data.size(), &tex_width, &tex_height, &tex_channels);

        if (result == 0 || tex_width == 0 || tex_height == 0)
        {
            return {};
        }

        return ImageSize{ static_cast<std::uint32_t>(tex_width), static_cast<std::uint32_t>(tex_height) };
    }

    MaybeInvalid<ImageLoadInfo> DecodeImage(Span<const std::byte> image_file_data) noexcept
    {
        int tex_width = 0;
        int tex_height = 0;
        int tex_channels = 0;
        void * pixels = stbi_load_from_memory(reinterpret_cast<stbi_uc const *>(image_file_data.data()),
            static_cast<int>(image_file_data.size()), &tex_width, &tex_height, &tex_channels, STBI_rgb_alpha);

        if (pixels == nullptr)
        {
            return ImageLoadInfo{};
        }

        const auto w = static_cast<std::uint32_t>(tex_width);
        const auto h = static_cast<std::uint32_t>(tex_height);
        const auto ch = static_cast<std::uint32_t>(tex_channels);

        return ImageLoadInfo{
            w,
            h,
            ch,
            ImageFormat::R8G8B8A8Unorm,
            pixels,
            &FreeStbiPixels,
            Span<const std::byte>{
                static_cast<const std::byte *>(pixels),
                static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * std::size_t{4},
            },
        };
    }


    BackgroundTask<MaybeInvalid<ImageLoadInfo>> DecodeImageAsync(Span<const std::byte> image_file_data) noexcept
    {
        co_return DecodeImage(image_file_data);
    }

    BackgroundTask<MaybeInvalid<ImageLoadInfo>> DecodeImageFileAsync(StringView file_name) noexcept
    {
        MappedFile file = co_await MapFileAsync(file_name);
        if (!file)
        {
            co_return ImageLoadInfo{};
        }

        co_return DecodeImage(file.GetData());
    }

    MaybeInvalid<ImageReference> CreateImage(ImageLoadInfo & load_info) noexcept
    {
        if (load_info)
        {
            ImageReference image_reference = g_RenderManager->CreateImageFromPixels(load_info.StealData(),
                load_info.GetTexWidth(), load_info.GetTexHeight(), load_info.GetFormat());

            return image_reference;
        }

        return {};
    }

    BackgroundTask<MaybeInvalid<ImageReference>> LoadImageFromMemory(Span<const std::byte> image_data) noexcept
    {
        ImageLoadInfo load_info = co_await DecodeImageAsync(image_data);
        if (!load_info)
        {
            co_return ImageReference{};
        }

        co_await CoroGateWait(RenderManager::GetImageGenerationReadyGate());
        co_return CreateImage(load_info);
    }

    BackgroundTask<MaybeInvalid<ImageReference>> LoadImageFromFile(StringView file_name) noexcept
    {
        ImageLoadInfo load_info = co_await DecodeImageFileAsync(file_name);
        if (!load_info)
        {
            co_return ImageReference{};
        }

        co_await CoroGateWait(RenderManager::GetImageGenerationReadyGate());
        co_return CreateImage(load_info);
    }

    BackgroundTask<void> LoadImageFromMemory(ImageHandle image_handle, Span<const std::byte> image_data) noexcept
    {
        if (Optional<ImageSize> image_size = DecodeImageSize(image_data); image_size)
        {
            g_RenderManager->SetImageSize(image_handle, image_size.value());
        }
        else
        {
            g_RenderManager->SetImageLoadingFailed(image_handle);
            co_return;
        }

        ImageLoadInfo load_info = DecodeImage(image_data);
        if (!load_info)
        {
            g_RenderManager->SetImageLoadingFailed(image_handle);
            co_return;
        }

        if (!g_RenderManager->SetImagePixels(
            image_handle, load_info.StealData(), load_info.GetTexWidth(), load_info.GetTexHeight(), load_info.GetFormat()))
        {
            g_RenderManager->SetImageLoadingFailed(image_handle);
            co_return;
        }

        co_return;
    }

    BackgroundTask<void> LoadImageFromFile(ImageHandle image_handle, String file_name, bool is_async, GPUQueueBlockGuard block_guard) noexcept
    {
        MappedFile file = co_await MapFileAsync(file_name);
        if (!file)
        {
            g_RenderManager->SetImageLoadingFailed(image_handle);
            co_return;
        }

        if (Optional<ImageSize> image_size = DecodeImageSize(file.GetData()); image_size)
        {
            g_RenderManager->SetImageSize(image_handle, image_size.value());
        }
        else
        {
            g_RenderManager->SetImageLoadingFailed(image_handle);
            co_return;
        }

        ImageLoadInfo load_info = DecodeImage(file.GetData());
        if (!load_info)
        {
            g_RenderManager->SetImageLoadingFailed(image_handle);
            co_return;
        }

        file.Release();

        if (is_async)
        {
            if (!g_RenderManager->SetImagePixelsAsync(image_handle, std::move(block_guard),
                load_info.StealData(), load_info.GetTexWidth(), load_info.GetTexHeight(), load_info.GetFormat()))
            {
                g_RenderManager->SetImageLoadingFailed(image_handle);
                co_return;
            }
        }
        else
        {
            if (!g_RenderManager->SetImagePixels(image_handle, load_info.StealData(),
                load_info.GetTexWidth(), load_info.GetTexHeight(), load_info.GetFormat()))
            {
                g_RenderManager->SetImageLoadingFailed(image_handle);
                co_return;
            }
        }

        co_return;
    }
}
