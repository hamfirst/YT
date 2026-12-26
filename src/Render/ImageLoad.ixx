export module YT:ImageLoad;

import std;

import :Types;
import :RenderTypes;
import :Coroutine;
import :ImageReference;

namespace YT
{
    BackgroundTask<MaybeInvalid<ImageReference>> LoadImageFromMemory(Span<const std::byte> image_data) noexcept;
    BackgroundTask<MaybeInvalid<ImageReference>> LoadImageFromFile(StringView file_name) noexcept;
}
