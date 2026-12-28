
module;

import glm;

module YT:ImageReferenceImpl;

import std;

import :Types;
import :RenderTypes;
import :RenderManager;
import :ImageReference;

namespace YT
{
    ImageReference::ImageReference(ImageHandle handle, std::uint32_t image_index) noexcept
        : m_Handle(handle)
        , m_ImageIndex(image_index)
    {
    }

    ImageReference::ImageReference(ImageReference && rhs) noexcept
    {
        m_Handle = rhs.m_Handle;
        m_CachedSize = rhs.m_CachedSize;
        m_ImageIndex = rhs.m_ImageIndex;
        m_CachedIsLoaded = rhs.m_CachedIsLoaded;
        m_CachedHasLoadFailed = rhs.m_CachedHasLoadFailed;

        rhs.m_Handle = {};
        rhs.m_CachedSize = {};
        rhs.m_ImageIndex = std::numeric_limits<std::uint32_t>::max();
        rhs.m_CachedIsLoaded = false;
        rhs.m_CachedHasLoadFailed = false;
    }

    ImageReference & ImageReference::operator=(ImageReference && rhs) noexcept
    {
        if (this == &rhs)
        {
            return *this;
        }

        Release();

        m_Handle = rhs.m_Handle;
        m_CachedSize = rhs.m_CachedSize;
        m_ImageIndex = rhs.m_ImageIndex;
        m_CachedIsLoaded = rhs.m_CachedIsLoaded;
        m_CachedHasLoadFailed = rhs.m_CachedHasLoadFailed;

        rhs.m_Handle = {};
        rhs.m_CachedSize = {};
        rhs.m_ImageIndex = std::numeric_limits<std::uint32_t>::max();
        rhs.m_CachedIsLoaded = false;
        rhs.m_CachedHasLoadFailed = false;
        return *this;
    }

    ImageReference::~ImageReference() noexcept
    {
        Release();
    }

    MaybeInvalid<ImageHandle> ImageReference::GetHandle() const noexcept
    {
        return m_Handle;
    }

    Optional<ImageSize> ImageReference::GetSize() const noexcept
    {
        if (m_CachedSize)
        {
            return m_CachedSize;
        }

        m_CachedSize = g_RenderManager->GetImageSize(m_Handle);
        return m_CachedSize;
    }

    MaybeInvalid<std::uint32_t> ImageReference::GetImageIndex() const noexcept
    {
        return m_ImageIndex;
    }

    bool ImageReference::IsLoaded() const noexcept
    {
        if (m_CachedIsLoaded)
        {
            return true;
        }

        if (g_RenderManager->IsImageLoaded(m_Handle))
        {
            m_CachedIsLoaded = true;
            return true;
        }

        return false;
    }

    bool ImageReference::HasLoadFailed() const noexcept
    {
        if (m_CachedHasLoadFailed)
        {
            return true;
        }

        if (g_RenderManager->HasImageLoadFailed(m_Handle))
        {
            m_CachedHasLoadFailed = true;
            return true;
        }

        return false;
    }

    ImageReference::operator bool() const noexcept
    {
        return m_ImageIndex != std::numeric_limits<std::uint32_t>::max();
    }

    void ImageReference::Release() noexcept
    {
        if (m_ImageIndex == std::numeric_limits<std::uint32_t>::max())
        {
            return;
        }

        if (g_RenderManager)
        {
            g_RenderManager->RetireImage(m_Handle);
        }

        m_Handle = {};
        m_ImageIndex = std::numeric_limits<std::uint32_t>::max();
        m_CachedSize = {};
        m_CachedIsLoaded = false;
        m_CachedHasLoadFailed = false;
    }

}
