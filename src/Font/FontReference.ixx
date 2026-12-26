export module YT:FontReference;

import std;

import :Types;
import :FontTypes;

namespace YT
{
    /**
     * A reference-counted handle to a loaded font, like a shared_ptr. Copies share the font, moves
     * transfer the reference, and the font is freed (on the FreeType thread) once the last reference is
     * released. A default-constructed reference is invalid.
     *
     * Different FontReference objects can be copied and released on different threads at the same
     * time, even when they refer to the same font. As with shared_ptr, a single FontReference object
     * must not be modified from two threads at once, and you can only copy from a reference you hold.
     *
     * After g_FontManager has been destroyed, copying or releasing a reference no longer touches the
     * count; releasing just clears the reference.
     */
    export class FontReference
    {
    private:
        friend class FontManager;
        friend class DeferredFontLoad;

        /** Takes a new reference: the count goes up by one. Used when a font is first created. */
        FontReference(FontHandle handle, std::uint32_t font_index, BlockTableGenerationRefCount * ref_count) noexcept;

        /** Takes over a reference the caller already counted (CreateFromHandle's validated IncRef). */
        enum class AdoptRefTag { };
        FontReference(FontHandle handle, std::uint32_t font_index, BlockTableGenerationRefCount * ref_count, AdoptRefTag) noexcept;

    public:
        FontReference() noexcept = default;

        FontReference(const FontReference & rhs) noexcept;
        FontReference(FontReference && rhs) noexcept;
        FontReference & operator=(const FontReference & rhs) noexcept;
        FontReference & operator=(FontReference && rhs) noexcept;

        ~FontReference() noexcept;

        /**
         * A handle that identifies the font without keeping it alive. Turn it back into a reference
         * with FontManager::CreateFromHandle, which fails once the font is gone.
         */
        [[nodiscard]] MaybeInvalid<FontHandle> GetHandle() const noexcept;

        /** The font's table slot. Only meaningful while the font is alive: a freed slot is reused by later fonts. */
        [[nodiscard]] MaybeInvalid<std::uint32_t> GetFontIndex() const noexcept;

        [[nodiscard]] bool IsValid() const noexcept;
        explicit operator bool() const noexcept;

        /**
         * Drops this reference and leaves it invalid. If it was the last one, the font is queued to be
         * freed on the FreeType thread. Releasing an invalid reference does nothing.
         */
        void Release() noexcept;

    private:

        void Release(FontManager * font_manager) noexcept;

        void IncRef() noexcept;

        /** Decrements the count. Returns true while other references remain, false if this was the last. */
        bool DecRef() noexcept;

    private:
        FontHandle m_Handle = InvalidFontHandle;
        std::uint32_t m_FontIndex = std::numeric_limits<std::uint32_t>::max();
        BlockTableGenerationRefCount * m_GenerationAndRefCountPtr = nullptr;
    };
}
