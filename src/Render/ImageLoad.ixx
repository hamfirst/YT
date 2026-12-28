module YT:ImageLoad;

import std;

import :Types;
import :RenderTypes;
import :Coroutine;
import :ImageReference;
import :GPUTimeline;

namespace YT
{

    BackgroundTask<MaybeInvalid<ImageReference>> LoadImageFromMemory(Span<const std::byte> image_data) noexcept;
    BackgroundTask<MaybeInvalid<ImageReference>> LoadImageFromFile(StringView file_name) noexcept;

    BackgroundTask<void> LoadImageFromMemory(ImageHandle image_handle, Span<const std::byte> image_data) noexcept;
    BackgroundTask<void> LoadImageFromFile(ImageHandle image_handle, String file_name, bool is_async, GPUQueueBlockGuard block_guard) noexcept;
}
