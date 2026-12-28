module YT:StaticBufferReferenceImpl;

import std;

import :Types;
import :RenderTypes;
import :RenderManager;
import :StaticBufferReference;

namespace YT
{
    StaticBufferReference::StaticBufferReference(StaticBufferHandle handle) noexcept
        : m_Handle(handle)
    {
    }

    StaticBufferReference::StaticBufferReference(StaticBufferReference && rhs) noexcept
    {
        m_Handle = rhs.m_Handle;
        m_CachedIsLoaded = rhs.m_CachedIsLoaded;

        rhs.m_Handle = InvalidStaticBufferHandle;
        rhs.m_CachedIsLoaded = false;
    }

    StaticBufferReference & StaticBufferReference::operator=(StaticBufferReference && rhs) noexcept
    {
        if (this == &rhs)
        {
            return *this;
        }

        Release();

        m_Handle = rhs.m_Handle;
        m_CachedIsLoaded = rhs.m_CachedIsLoaded;

        rhs.m_Handle = InvalidStaticBufferHandle;
        rhs.m_CachedIsLoaded = false;
        return *this;
    }

    StaticBufferReference::~StaticBufferReference() noexcept
    {
        Release();
    }

    MaybeInvalid<StaticBufferHandle> StaticBufferReference::GetHandle() const noexcept
    {
        return m_Handle;
    }

    bool StaticBufferReference::IsLoaded() const noexcept
    {
        if (m_CachedIsLoaded)
        {
            return true;
        }

        if (g_RenderManager && g_RenderManager->IsStaticBufferLoaded(m_Handle))
        {
            m_CachedIsLoaded = true;
            return true;
        }

        return false;
    }

    StaticBufferReference::operator bool() const noexcept
    {
        return static_cast<bool>(m_Handle);
    }

    void StaticBufferReference::Release() noexcept
    {
        if (!static_cast<bool>(m_Handle))
        {
            return;
        }

        if (g_RenderManager)
        {
            g_RenderManager->RetireStaticBuffer(m_Handle);
        }

        m_Handle = InvalidStaticBufferHandle;
        m_CachedIsLoaded = false;
    }
}
