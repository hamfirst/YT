module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

export module YT:ImageReference;

import std;
import vulkan;

import :Types;
import :RenderTypes;

namespace YT
{
    export class ImageReference
    {
    public:
        ImageReference() noexcept = default;
        ImageReference(ImageHandle handle, std::uint32_t image_index) noexcept;
        ImageReference(const ImageReference&) = delete;
        ImageReference(ImageReference&& rhs) noexcept;
        ImageReference& operator=(const ImageReference&) = delete;
        ImageReference& operator=(ImageReference&& rhs) noexcept;
        ~ImageReference() noexcept;

        [[nodiscard]] MaybeInvalid<ImageHandle> GetHandle() const noexcept;
        [[nodiscard]] Optional<ImageSize> GetSize() const noexcept;
        [[nodiscard]] MaybeInvalid<std::uint32_t> GetImageIndex() const noexcept;

        [[nodiscard]] bool IsLoaded() const noexcept;
        [[nodiscard]] bool HasLoadFailed() const noexcept;

        [[nodiscard]] operator bool() const noexcept;

        void Release() noexcept;

    private:

    private:
        ImageHandle m_Handle = InvalidImageHandle;
        std::uint32_t m_ImageIndex = std::numeric_limits<std::uint32_t>::max();
        mutable Optional<ImageSize> m_CachedSize;
        mutable bool m_CachedIsLoaded = false;
        mutable bool m_CachedHasLoadFailed = false;
    };
}