module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

export module YT:TransferManager;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :LockingQueue;
import :LockingVector;
import :WaitableQueue;
import :StagingBuffer;
import :StaticBuffer;
import :StagingBufferPool;
import :ImageBuffer;
import :OpaqueBuffer;
import :Coroutine;
import :DeferredObjectPool;
import :CommandBufferRing;


namespace YT
{
    enum class TransferManagerMode
    {
        GraphicsQueueOnly,
        SingleQueueFamily,
        MultithreadedTransfer
    };

    struct ImageTransferRequest
    {
        ImageBuffer * m_TargetImage;
        OpaqueBuffer m_SrcBuffer;

        std::int32_t m_DestX = 0;
        std::int32_t m_DestY = 0;
        std::uint32_t m_SrcWidth = 0;
        std::uint32_t m_SrcHeight = 0;

        std::uint32_t m_MipLevel = 0;
        std::uint32_t m_Layer = 0;
    };

    struct BufferTransferRequest
    {
        StaticBuffer * m_TargetBuffer;
        OpaqueBuffer m_SrcBuffer;

        std::uint64_t m_DestBufferOffset = 0;
        std::uint64_t m_Size = 0;
    };

    struct TransferManagerResult
    {
        MaybeInvalid<vk::CommandBuffer> m_CommandBuffer = nullptr;
        MaybeInvalid<vk::Semaphore> m_WaitSemaphore = nullptr;
        std::uint64_t m_WaitSemaphoreValue = 0;
    };

    using GenericTransferRequest = std::variant<ImageTransferRequest, BufferTransferRequest>;

    /**
     * Owns upload-queue resources for buffer-to-image (and related) transfers: a CommandPool scoped to the
     * upload queue family. When \p enable_worker_thread is true, starts a worker thread scaffold for future
     * async submissions; when false (single-queue fallback), uploads are recorded and submitted from the caller.
     * Constructed after vk::Device and upload vk::Queue are valid.
     */
    export class TransferManager final
    {
    public:
        TransferManager(vk::Device device, vk::Queue graphics_queue, vk::Queue transfer_queue, vma::Allocator allocator);
        TransferManager(const TransferManager &) = delete;
        TransferManager & operator=(const TransferManager &) = delete;
        TransferManager(TransferManager &&) = delete;
        TransferManager & operator=(TransferManager &&) = delete;

        ~TransferManager() noexcept;

        TransferManagerResult RecordTransferWorkForGraphicsQueue(
            vk::Semaphore graphics_semaphore,
            std::uint64_t pending_graphics_timeline_value,
            std::uint64_t completed_graphics_timeline_value) noexcept;

        void NotifyGraphicsSubmitted(std::uint64_t submitted_graphics_timeline_value);

        bool RequestImmediateTransfer(ImageTransferRequest && request) noexcept;
        bool RequestImmediateTransfer(BufferTransferRequest && request) noexcept;

        bool RequestAsyncTransfer(GPUQueueBlockGuard block_guard, ImageTransferRequest && request) noexcept;
        bool RequestAsyncTransfer(GPUQueueBlockGuard block_guard, BufferTransferRequest && request) noexcept;

        std::uint64_t GetCompletedTransferSemaphoreValue() const noexcept;
    private:

        struct UploadInfo
        {
            GenericTransferRequest m_Request;
            StagingBufferAllocation m_Allocation;
            GPUQueueBlockGuard m_BlockGuard;
        };

        struct ImageQueueTransfer
        {
            ImageBuffer * m_TargetImage;
            vk::ImageMemoryBarrier2 m_PipelineBarrier{};
            std::uint64_t m_SemaphoreValue = 0;
            GPUQueueBlockGuard m_BlockGuard = {};
        };

        struct BufferQueueTransfer
        {
            StaticBuffer * m_TargetBuffer;
            std::uint64_t m_SemaphoreValue = 0;
            GPUQueueBlockGuard m_BlockGuard = {};
        };

        struct AllocationHold
        {
            StagingBufferAllocation m_Allocation;
            std::uint64_t m_SemaphoreValue = 0;
        };

        struct PendingCompletion
        {
            std::variant<ImageBuffer *, StaticBuffer *> m_Target;
            std::uint64_t m_SemaphoreValue = 0;
            GPUQueueBlockGuard m_BlockGuard;
        };

        struct TransferWork
        {
            Vector<vk::ImageMemoryBarrier2> m_PreTransferImageBarriers;
            Vector<vk::ImageMemoryBarrier2> m_PostTransferImageBarriers;
            Vector<vk::MemoryBarrier2> m_BufferMemoryBarriers;

            bool m_AddedBufferMemoryBarrier = false;

            std::uint64_t m_TransferTimelineValue = 0;

            Vector<UploadInfo> m_UploadInfos;
        };

        void TransferThreadMain() noexcept;

        void ProcessGraphicsLane(TransferWork & transfer_work) noexcept;
        void ProcessTransferLane(TransferWork & transfer_work) noexcept;

        std::uint64_t RunTransferQueueWork() noexcept;

        [[nodiscard]] static bool CopyMeritsAsync(std::size_t size) noexcept;

        bool PushUpload(GenericTransferRequest && request, LockingVector<UploadInfo> & upload_list,
            OptionalPtr<GPUQueueBlockGuard> block_guard, OptionalPtr<WakeSignal> wake_signal,
            StagingBufferPool & pool, std::uint64_t last_timeline_value)  noexcept;

        static bool IsTransferWorkEmpty(const TransferWork & transfer_work) noexcept;

        template <std::invocable<ImageTransferRequest &> ImageHandler, std::invocable<BufferTransferRequest &> BufferHandler>
        static void FinalizeTransferWork(TransferWork & transfer_work, std::uint64_t guard_completion_value,
            ImageHandler && image_handler, BufferHandler && buffer_handler) noexcept;

        [[nodiscard]] static bool RecordTransferWork(const TransferWork & work, vk::CommandBuffer command_buffer) noexcept;

    private:

        vk::Device m_Device{};
        vk::Queue m_GraphicsQueue{};
        vk::Queue m_TransferQueue{};
        vma::Allocator m_Allocator{};
        Thread m_WorkerThread;
        TransferManagerMode m_TransferManagerMode{};

        // Async inputs
        alignas(CacheLineSize) LockingVector<UploadInfo> m_PendingImmediateUploads;

        alignas(CacheLineSize) LockingVector<UploadInfo> m_PendingAsyncUploads;
        WakeSignal m_TransferWakeSignal;

        // Graphics lane
        alignas(CacheLineSize) StagingBufferPool m_GraphicsStagingBufferPool;
        CommandBufferRing<FrameResourceCount> m_GraphicsCommandBufferRing;
        Vector<PendingCompletion> m_PendingCompletions;

        // Transfer lane
        alignas(CacheLineSize) vk::UniqueSemaphore m_TransferSemaphore;
        std::uint64_t m_NextTransferTimelineValue = 1;
        std::deque<UploadInfo> m_QueuedTransferLaneUploads;

        StagingBufferPool m_TransferStagingBufferPool;
        CommandBufferRing<FrameResourceCount> m_TransferCommandBufferRing;
        Vector<AllocationHold> m_AllocationHolds;

        // Cross lane values
        alignas(CacheLineSize) std::atomic_uint64_t m_LastGraphicsTimelineValue = 0;
        alignas(CacheLineSize) std::atomic_uint64_t m_LastTransferTimelineValue = 0;

        alignas(CacheLineSize) LockingVector<ImageQueueTransfer> m_TransferToGraphicsImageQueue;
        LockingVector<BufferQueueTransfer> m_TransferToGraphicsBufferQueue;
    };
}
