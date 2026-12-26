export module YT:DeferredFontLoad;

import std;

import :Types;
import :FontTypes;
import :FontReference;
import :FontLoad;
import :Coroutine;
import :FileMapper;

namespace YT
{
    enum class DeferredFontLoadState
    {
        PreStartup,
        Started,
        Finalized,
    };

    export constinit DeferredFontLoad * g_DeferredFontLoadHead = nullptr;
    export constinit DeferredFontLoad * g_DeferredFontTeardownHead = nullptr;
    export DeferredFontLoadState g_DeferredFontLoadState = DeferredFontLoadState::PreStartup;

    class DeferredFontLoad
    {
    public:
        explicit DeferredFontLoad(const Span<const std::byte> & font_data) noexcept;
        explicit DeferredFontLoad(const StringView & file_name) noexcept;

        DeferredFontLoad(const DeferredFontLoad &) = delete;
        DeferredFontLoad(DeferredFontLoad &&) = delete;
        DeferredFontLoad & operator=(const DeferredFontLoad &) = delete;
        DeferredFontLoad & operator=(DeferredFontLoad &&) = delete;

        ~DeferredFontLoad();

        operator MaybeInvalid<const FontReference &> () const noexcept;
        const FontReference * operator -> () const noexcept;
        MaybeInvalid<const FontReference &> operator * () const noexcept;

    protected:
        friend class DeferredFontLoadInternal;
        friend class FontManager;

        static void Start() noexcept;
        static void Finalize() noexcept;

        static void ReleaseAll(FontManager * font_manager) noexcept;

    protected:
        InlineTask<> AsyncLoad();

    private:
        /**
         * Removes this load from the intrusive list starting at `head`; does nothing if it isn't in
         * that list. Only touches raw pointers (the list heads are plain globals and the links live in
         * the loads themselves), so it is safe during static destruction in any order.
         */
        void UnlinkFrom(DeferredFontLoad *& head) noexcept;

    private:
        Span<const std::byte> m_FontData{};
        String m_FileName{};
        FontReference m_FontRef{};
        DeferredFontLoad * m_Next = nullptr;
    };

    export template <std::size_t ArraySize>
    DeferredFontLoad LoadDeferredFontEmbedded(const std::byte (&arr)[ArraySize]) noexcept
    {
        return DeferredFontLoad(Span<const std::byte>(&arr[0], ArraySize));
    }

    export template <std::size_t ArraySize>
    DeferredFontLoad LoadDeferredFontEmbedded(unsigned char (&arr)[ArraySize]) noexcept
    {
        return DeferredFontLoad(CreateByteSpan(arr));
    }
}
