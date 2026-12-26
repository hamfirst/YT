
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

        rhs.m_Handle = {};
        rhs.m_CachedSize = {};
        rhs.m_ImageIndex = std::numeric_limits<std::uint32_t>::max();
        rhs.m_CachedIsLoaded = false;
    }

    ImageReference & ImageReference::operator=(ImageReference && rhs) noexcept
    {
        m_Handle = rhs.m_Handle;
        m_CachedSize = rhs.m_CachedSize;
        m_ImageIndex = rhs.m_ImageIndex;
        m_CachedIsLoaded = rhs.m_CachedIsLoaded;

        rhs.m_Handle = {};
        rhs.m_CachedSize = {};
        rhs.m_ImageIndex = std::numeric_limits<std::uint32_t>::max();
        rhs.m_CachedIsLoaded = false;
        return *this;
    }

    ImageReference::~ImageReference() noexcept
    {
        if (g_RenderManager && m_ImageIndex != std::numeric_limits<std::uint32_t>::max())
        {
            g_RenderManager->RetireImage(m_Handle);
        }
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

    ImageReference::operator bool() const noexcept
    {
        return m_ImageIndex != std::numeric_limits<std::uint32_t>::max();
    }

    void ImageReference::Release()
    {
        if (m_ImageIndex != std::numeric_limits<std::uint32_t>::max())
        {
            g_RenderManager->RetireImage(m_Handle);
            m_Handle = {};
            m_CachedSize = {};
            m_ImageIndex = std::numeric_limits<std::uint32_t>::max();
        }
    }

}
