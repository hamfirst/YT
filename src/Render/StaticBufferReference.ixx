module YT:StaticBufferReference;

import std;

import :Types;
import :RenderTypes;

namespace YT
{
    class StaticBufferReference
    {
    public:
        StaticBufferReference() noexcept = default;
        explicit StaticBufferReference(StaticBufferHandle handle) noexcept;
        StaticBufferReference(const StaticBufferReference &) = delete;
        StaticBufferReference(StaticBufferReference && rhs) noexcept;
        StaticBufferReference & operator=(const StaticBufferReference &) = delete;
        StaticBufferReference & operator=(StaticBufferReference && rhs) noexcept;
        ~StaticBufferReference() noexcept;

        [[nodiscard]] MaybeInvalid<StaticBufferHandle> GetHandle() const noexcept;

        [[nodiscard]] bool IsLoaded() const noexcept;

        [[nodiscard]] operator bool() const noexcept;

        void Release() noexcept;

    private:
        StaticBufferHandle m_Handle = InvalidStaticBufferHandle;
        mutable bool m_CachedIsLoaded = false;
    };
}
