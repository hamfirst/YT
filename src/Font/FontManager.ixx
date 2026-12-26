module;

#include <ft2build.h>
#include FT_FREETYPE_H

#include <hb.h>

export module YT:FontManager;

import std;

import :Types;
import :FontTypes;
import :RenderTypes;    // only for the RenderManager declaration that the friend declaration below refers to
import :FontReference;
import :OwnedBuffer;
import :FileMapper;
import :BlockTable;

namespace YT
{
    /**
     * Owns the FreeType library and the table of loaded fonts.
     *
     * Fonts are reference counted through FontReference. When the last reference is released, the
     * font is freed on the FreeType thread rather than immediately (see ReleaseFont), because FreeType
     * isn't thread-safe and every FreeType call happens on that thread.
     *
     * Shutdown: the destructor waits for queued frees to finish, so g_FontManager must be reset while
     * the FreeType thread is still running (before g_BackgroundTaskManager). Fonts that still have
     * references at that point are reported and freed anyway. References released after the manager is
     * gone do nothing.
     */
    class FontManager final
    {
    public:
        static bool CreateFontManager() noexcept;

        FontManager();
        ~FontManager();

        // The three Create functions call FreeType, so they must run on ThreadContextType::FreeType.
        // The FontLoad coroutines (CreateFontReferenceFrom..., LoadFontFrom...) handle that for you.
        // Each returns an invalid reference if the font can't be opened.

        /** Opens a font from `buffer`, which the font keeps until it is freed. */
        [[nodiscard]] MaybeInvalid<FontReference> CreateFontFromBytes(OwnedBuffer && buffer) noexcept;

        /**
         * Opens a font that reads directly from `data`, without copying it. `data` must stay valid
         * until the font is freed, which happens on the FreeType thread some time after its last
         * FontReference is released. In practice, only use this for static data such as `#embed`.
         */
        [[nodiscard]] MaybeInvalid<FontReference> CreateFontFromBorrowedBytes(const Span<const std::byte> & data) noexcept;

        /** Opens a font from a memory mapping, which the font keeps until it is freed. */
        [[nodiscard]] MaybeInvalid<FontReference> CreateFontFromMappedFile(MappedFile && mapped_file) noexcept;

        /**
         * Returns a new reference to the font `handle` refers to, or an invalid reference if that font
         * is gone. A font counts as gone as soon as its last reference is released, even if its queued
         * free hasn't run yet, so this never brings back a font that is about to be freed. A stale
         * handle whose slot now holds a different font also gives an invalid reference.
         * Safe to call from any thread.
         */
        [[nodiscard]] MaybeInvalid<FontReference> CreateFromHandle(const FontHandle & handle) noexcept;
    private:

        friend class FontReference;
        friend class RenderManager;

        /**
         * Called by FontReference when the last reference to a font is released, from any thread.
         * Queues the actual free (FT_Done_Face, then the buffer or mapping) on the FreeType thread, and
         * counts it in m_PendingFrees so the destructor can wait for it. Always queues, even when
         * called on the FreeType thread, so a font is never freed while the code that released its
         * last reference may still be using it.
         */
        void ReleaseFont(FontHandle handle) noexcept;

        /** Called by RenderManager at startup to wait for the deferred font loads to finish. */
        void FinalizeDeferredFontLoads() noexcept;

    private:
        struct FontTableEntry
        {
            Optional<OwnedBuffer> m_OwnedBuffer{};
            Optional<MappedFile> m_Mapped{};
            FT_Face m_Face = nullptr;
            hb_font_t * m_HbFont = nullptr;

            FontTableEntry(FT_Library library, OwnedBuffer && buffer) noexcept;
            FontTableEntry(FT_Library library, const Span<const std::byte> & span) noexcept;
            FontTableEntry(FT_Library library, MappedFile && mf) noexcept;

            FontTableEntry(const FontTableEntry &) = delete;
            FontTableEntry & operator=(const FontTableEntry &) = delete;
            FontTableEntry(FontTableEntry &&) = delete;
            FontTableEntry & operator=(FontTableEntry &&) = delete;

            ~FontTableEntry() noexcept;

            [[nodiscard]] bool IsValid() const noexcept;
        };

        using FontTable = BlockTable<FontTableEntry>;

        FT_Library m_Library = nullptr;
        FontTable m_FontTable{};

        std::atomic_uint32_t m_PendingFrees = 0;    ///< Frees queued by ReleaseFont that haven't run yet
    };

    export UniquePtr<FontManager> g_FontManager;
}
