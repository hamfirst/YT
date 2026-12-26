
module YT:FontReferenceImpl;

import std;

import :Types;
import :FontTypes;
import :FontReference;
import :FontManager;

namespace YT
{
    FontReference::FontReference(FontHandle handle, std::uint32_t font_index, BlockTableGenerationRefCount * ref_count) noexcept
        : m_Handle(handle)
        , m_FontIndex(font_index)
        , m_GenerationAndRefCountPtr(ref_count)
    {
        IncRef();
    }

    FontReference::FontReference(FontHandle handle, std::uint32_t font_index,
        BlockTableGenerationRefCount *ref_count, AdoptRefTag) noexcept
        : m_Handle(handle)
        , m_FontIndex(font_index)
        , m_GenerationAndRefCountPtr(ref_count)
    {
    }

    FontReference::FontReference(const FontReference & rhs) noexcept
        : m_Handle(rhs.m_Handle)
        , m_FontIndex(rhs.m_FontIndex)
        , m_GenerationAndRefCountPtr(rhs.m_GenerationAndRefCountPtr)
    {
        if (IsValid() && g_FontManager)
        {
            IncRef();
        }
    }

    FontReference::FontReference(FontReference && rhs) noexcept
        : m_Handle(rhs.m_Handle)
        , m_FontIndex(rhs.m_FontIndex)
        , m_GenerationAndRefCountPtr(rhs.m_GenerationAndRefCountPtr)
    {
        rhs.m_Handle = InvalidFontHandle;
        rhs.m_FontIndex = std::numeric_limits<std::uint32_t>::max();
        rhs.m_GenerationAndRefCountPtr = nullptr;
    }

    FontReference & FontReference::operator=(const FontReference &rhs) noexcept
    {
        if (this != &rhs)
        {
            Release();

            m_Handle = rhs.m_Handle;
            m_FontIndex = rhs.m_FontIndex;
            m_GenerationAndRefCountPtr = rhs.m_GenerationAndRefCountPtr;

            if (IsValid() && g_FontManager)
            {
                IncRef();
            }
        }

        return *this;
    }

    FontReference & FontReference::operator=(FontReference && rhs) noexcept
    {
        if (this != &rhs)
        {
            Release();

            m_Handle = rhs.m_Handle;
            m_FontIndex = rhs.m_FontIndex;
            m_GenerationAndRefCountPtr = rhs.m_GenerationAndRefCountPtr;

            rhs.m_Handle = InvalidFontHandle;
            rhs.m_FontIndex = std::numeric_limits<std::uint32_t>::max();
            rhs.m_GenerationAndRefCountPtr = nullptr;
        }

        return *this;
    }

    FontReference::~FontReference() noexcept
    {
        Release();
    }

    MaybeInvalid<FontHandle> FontReference::GetHandle() const noexcept
    {
        return m_Handle;
    }

    MaybeInvalid<std::uint32_t> FontReference::GetFontIndex() const noexcept
    {
        return m_FontIndex;
    }

    bool FontReference::IsValid() const noexcept
    {
        return m_FontIndex != std::numeric_limits<std::uint32_t>::max();
    }

    FontReference::operator bool() const noexcept
    {
        return IsValid();
    }

    void FontReference::Release() noexcept
    {
        Release(g_FontManager.get());
    }

    void FontReference::Release(FontManager * font_manager) noexcept
    {
        if (IsValid() && font_manager)
        {
            if (!DecRef())
            {
                font_manager->ReleaseFont(m_Handle);
            }
        }

        m_Handle = InvalidFontHandle;
        m_FontIndex = std::numeric_limits<std::uint32_t>::max();
        m_GenerationAndRefCountPtr = nullptr;
    }

    void FontReference::IncRef() noexcept
    {
        m_GenerationAndRefCountPtr->IncRefNoValidation();
    }

    bool FontReference::DecRef() noexcept
    {
        return m_GenerationAndRefCountPtr->DecRefNoValidation();
    }
}
