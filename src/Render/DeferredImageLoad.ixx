
export module YT:DeferredImageLoad;

import std;

import :Types;
import :ImageReference;
import :ImageLoad;
import :Coroutine;
import :FileMapper;

namespace YT
{
    export class DeferredImageLoad;

    enum class DeferredImageLoadState
    {
        PreStartup,
        Started,
        Finalized,
    };

    DeferredImageLoad * g_DeferredImageLoadHead = nullptr;
    DeferredImageLoadState g_DeferredImageLoadState = DeferredImageLoadState::PreStartup;

    class DeferredImageLoad
    {
    public:
        explicit DeferredImageLoad(const Span<const std::byte> & image_data) noexcept;
        explicit DeferredImageLoad(const StringView & file_name) noexcept;

        DeferredImageLoad(const DeferredImageLoad &) = delete;
        DeferredImageLoad(DeferredImageLoad &&) = delete;
        DeferredImageLoad & operator=(const DeferredImageLoad &) = delete;
        DeferredImageLoad & operator=(DeferredImageLoad &&) = delete;

        ~DeferredImageLoad();

        operator const ImageReference & () const noexcept;
        const ImageReference & operator -> () const noexcept;
        const ImageReference & operator * () const noexcept;

    protected:
        friend class DeferredImageLoadInternal;

        static void Start() noexcept;
        static void Finalize() noexcept;

    protected:

        Coro<void, ThreadContextType::AnyThread> AsyncLoad();

    private:
        Span<const std::byte> m_ImageData;
        String m_FileName;

        Optional<ImageLoadInfo> m_ImageLoadInfo;
        ImageReference m_ImageRef;

        DeferredImageLoad * m_Next = nullptr;
    };

    export template <int ArraySize>
    DeferredImageLoad LoadDeferredImageEmbedded(const std::byte (&arr)[ArraySize]) noexcept
    {
        return DeferredImageLoad(Span(&arr[0], ArraySize));
    }

    export template <int ArraySize>
    DeferredImageLoad LoadDeferredImageEmbedded(unsigned char (&arr)[ArraySize]) noexcept
    {
        return DeferredImageLoad(CreateByteSpan(arr));
    }
}
