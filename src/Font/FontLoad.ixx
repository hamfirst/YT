export module YT:FontLoad;

import std;

import :Types;
import :FontReference;
import :OwnedBuffer;
import :Coroutine;
import :FileMapper;

namespace YT
{
    // The CreateFontReferenceFrom... coroutines run on the FreeType thread, where FontManager's Create
    // functions must be called. The LoadFontFrom... coroutines can be awaited from any context; they
    // prepare the data and then await one of the FreeType coroutines. All return an invalid reference
    // if the font can't be opened.

    /** Moves owned bytes into FontManager, which keeps them until the font is freed. */
    export FreeTypeTask<MaybeInvalid<FontReference>> CreateFontReferenceFromOwnedBuffer(OwnedBuffer buffer) noexcept;

    /**
     * No copy: the font reads `data` directly, so `data` must stay valid until the font is freed. That
     * happens on the FreeType thread after the last FontReference is released, so it can outlive every
     * reference you can see. Use only with static data such as `#embed`.
     */
    export FreeTypeTask<MaybeInvalid<FontReference>> CreateFontReferenceFromBorrowedBytes(Span<const std::byte> data) noexcept;

    /** Moves the mapping into FontManager so no duplicate buffer is retained. */
    export FreeTypeTask<MaybeInvalid<FontReference>> CreateFontReferenceFromMappedFile(MappedFile file) noexcept;

    /** Copies `font_data` into an OwnedBuffer before opening the font (safe for ephemeral spans across suspension). */
    export InlineTask<MaybeInvalid<FontReference>> LoadFontFromMemory(Span<const std::byte> font_data) noexcept;

    /** Opens a font from an already-built buffer (moved into the FreeType job). */
    export InlineTask<MaybeInvalid<FontReference>> LoadFontFromOwnedBuffer(OwnedBuffer buffer) noexcept;

    /** No copy — see CreateFontReferenceFromBorrowedBytes. */
    export InlineTask<MaybeInvalid<FontReference>> LoadFontFromBorrowedMemory(Span<const std::byte> font_data) noexcept;

    /** Maps the file once, then adopts the mapping (no malloc copy). */
    export InlineTask<MaybeInvalid<FontReference>> LoadFontFromFile(StringView file_name) noexcept;
}
