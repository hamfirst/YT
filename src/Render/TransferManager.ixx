module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

export module YT:TransferManager;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :MultiProducerSingleConsumer;
import :StagingBuffer;
import :StaticBuffer;
import :StagingBufferPool;
import :ImageBuffer;
import :OpaqueBuffer;
import :Coroutine;
import :DeferredObjectPool;

namespace YT
{
    export struct ImageTransferRequest
    {
        ImageBuffer & m_TargetImage;
        OpaqueBuffer m_Buffer;

        std::uint32_t m_DestX = 0;
        std::uint32_t m_DestY = 0;
        std::uint32_t m_SourceWidth = 0;
        std::uint32_t m_SourceHeight = 0;

        std::uint32_t m_MipLevel = 0;
        std::uint32_t m_Layer = 0;
    };

    /**
     * Owns upload-queue resources for buffer-to-image (and related) transfers: a CommandPool scoped to the
     * upload queue family. When \p enable_worker_thread is true, starts a worker thread scaffold for future
     * async submissions; when false (single-queue fallback), uploads are recorded and submitted from the caller.
     * Constructed after vk::Device and upload vk::Queue are valid.
     */
    export class TransferManager final
    {
    public:
        TransferManager(vk::Device device, vk::Queue upload_queue, vma::Allocator allocator, bool enable_worker_thread);
        TransferManager(const TransferManager &) = delete;
        TransferManager & operator=(const TransferManager &) = delete;
        TransferManager(TransferManager &&) = delete;
        TransferManager & operator=(TransferManager &&) = delete;

        ~TransferManager() noexcept;

        void Update(vk::Queue graphics_queue) noexcept;

        void RequestImmediateTransfer(ImageTransferRequest && request) noexcept;

    private:
        void PreallocateTransferBuffers() noexcept;

        std::byte * AllocateStagingBufferMemory(std::size_t size) noexcept;

        [[nodiscard]] static bool CopyMeritsAsyncThread(std::size_t size);
        [[nodiscard]] static bool TransferMeritsAsyncThread(std::size_t size);

        [[nodiscard]] vk::UniqueCommandBuffer AllocatePrimaryUploadCommandBuffer();

        [[nodiscard]] vk::Result SubmitToUploadQueue(vk::CommandBuffer command_buffer,
            vk::Fence fence = vk::Fence{});

        [[nodiscard]] BackgroundTask<void> Copy(const OpaqueBuffer & src_buffer, void * dst);

        void Run() noexcept;

        struct TransferWork;
        void SubmitWork(const TransferWork & work, vk::CommandBuffer & command_buffer, vk::Queue queue) noexcept;

    private:

        vk::Device m_Device{};
        vk::Queue m_TransferQueue{};
        vma::Allocator m_Allocator{};

        StagingBufferPool m_StagingBufferPool;

        vk::UniqueCommandPool m_CommandPool;
        vk::UniqueSemaphore m_TransferSemaphore{};
        std::uint64_t m_TransferSemaphoreValue = 0;

        std::atomic_bool m_Running = false;
        std::counting_semaphore<> m_ThreadSemaphore;

        Thread m_WorkerThread;

        struct TransferBuffer
        {
            StagingBuffer m_StagingBuffer;
            bool b_IsOverflowStagingBuffer = false;
            std::uint64_t m_TimelineValue = 0;
            std::uint64_t m_LastUsageFrame = 0;
        };

        Vector<TransferBuffer> m_TransferBuffers;
    private:

        struct ImageCopyInfo
        {
            StagingBuffer * m_StagingBuffer = nullptr;
            ImageBuffer * m_ImageBuffer = nullptr;

            std::uint64_t m_SourceBufferOffset = 0;
            std::uint32_t m_SourceWidth = 0;
            std::uint32_t m_SourceHeight = 0;

            std::int32_t m_DestinationX = 0;
            std::int32_t m_DestinationY = 0;
        };

        struct BufferCopyInfo
        {
            StagingBuffer * m_StagingBuffer = nullptr;
            StaticBuffer * m_Buffer = nullptr;

            std::uint64_t m_SourceBufferOffset = 0;
            std::uint64_t m_DestinationBufferOffset = 0;
            std::uint64_t m_Size = 0;
        };

        struct TransferWork
        {
            Vector<vk::ImageMemoryBarrier2> m_PreTransferBarriers;
            Vector<vk::ImageMemoryBarrier2> m_PostTransferBarriers;

            Vector<ImageCopyInfo> m_ImageCopyInfos;
            Vector<BufferCopyInfo> m_BufferCopyInfos;

            std::uint64_t m_WaitSemaphoreValue = 0;
            std::uint64_t m_SignalSemaphoreValue = 0;
        };

        Optional<TransferWork> m_GraphicsQueueWork;
        Optional<TransferWork> m_TransferQueueWork;

        Optional<TransferWork> m_GraphicsToTransferWork;
        Optional<TransferWork> m_TransferToGraphicsWork;
    };
}
