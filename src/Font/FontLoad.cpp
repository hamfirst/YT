
module YT:FontLoadImpl;

import std;

import :Types;
import :FontReference;
import :FontManager;
import :OwnedBuffer;
import :FontLoad;
import :Coroutine;
import :FileMapper;

namespace YT
{
    FreeTypeTask<MaybeInvalid<FontReference>> CreateFontReferenceFromOwnedBuffer(OwnedBuffer buffer) noexcept
    {
        if (!g_FontManager)
        {
            co_return FontReference{};
        }

        co_return g_FontManager->CreateFontFromBytes(std::move(buffer));
    }

    FreeTypeTask<MaybeInvalid<FontReference>> CreateFontReferenceFromBorrowedBytes(Span<const std::byte> data) noexcept
    {
        if (!g_FontManager)
        {
            co_return FontReference{};
        }

        co_return g_FontManager->CreateFontFromBorrowedBytes(data);
    }

    FreeTypeTask<MaybeInvalid<FontReference>> CreateFontReferenceFromMappedFile(MappedFile file) noexcept
    {
        if (!g_FontManager)
        {
            co_return FontReference{};
        }

        co_return g_FontManager->CreateFontFromMappedFile(std::move(file));
    }

    InlineTask<MaybeInvalid<FontReference>> LoadFontFromMemory(Span<const std::byte> font_data) noexcept
    {
        OwnedBuffer buffer(font_data);
        if (!buffer)
        {
            co_return FontReference{};
        }

        FontReference ref = co_await CreateFontReferenceFromOwnedBuffer(std::move(buffer));
        co_return std::move(ref);
    }

    InlineTask<MaybeInvalid<FontReference>> LoadFontFromOwnedBuffer(OwnedBuffer buffer) noexcept
    {
        if (!buffer)
        {
            co_return FontReference{};
        }

        FontReference ref = co_await CreateFontReferenceFromOwnedBuffer(std::move(buffer));
        co_return std::move(ref);
    }

    InlineTask<MaybeInvalid<FontReference>> LoadFontFromBorrowedMemory(Span<const std::byte> font_data) noexcept
    {
        FontReference ref = co_await CreateFontReferenceFromBorrowedBytes(font_data);
        co_return std::move(ref);
    }

    InlineTask<MaybeInvalid<FontReference>> LoadFontFromFile(StringView file_name) noexcept
    {
        MappedFile file = co_await MapFileAsync(file_name);
        FontReference ref = co_await CreateFontReferenceFromMappedFile(std::move(file));
        co_return std::move(ref);
    }
}
