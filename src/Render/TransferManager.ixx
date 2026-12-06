module;

#include <memory>
#include <optional>
#include <thread>
#include <coroutine>

#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>

export module YT:TransferManager;

import :Types;
import :RenderTypes;
import :MultiProducerSingleConsumer;
import :StagingBuffer;
import :ImageBuffer;
import :OpaqueBuffer;
import :ObjectPool;
import :Coroutine;

namespace YT
{
    /**
     * Owns upload-queue resources for buffer-to-image (and related) transfers: a CommandPool scoped to the
     * upload queue family. When \p enable_worker_thread is true, starts a worker thread scaffold for future
     * async submissions; when false (single-queue fallback), uploads are recorded and submitted from the caller.
     * Constructed after vk::Device and upload vk::Queue are valid.
     */
    export class TransferManager final
    {
    public:
        TransferManager(vk::Device device, vk::Queue upload_queue, bool enable_worker_thread);
        TransferManager(const TransferManager &) = delete;
        TransferManager & operator=(const TransferManager &) = delete;
        TransferManager(TransferManager &&) = delete;
        TransferManager & operator=(TransferManager &&) = delete;

        ~TransferManager() noexcept;

        void TransferToFullImage(ImageBuffer & target_image, OpaqueBuffer && buffer) noexcept;
        void TransferToPartialImage(ImageBuffer & target_image, OpaqueBuffer && buffer,
            int dst_x, int dst_y, int src_width, int src_height) noexcept;

    private:

        [[nodiscard]] static bool CopyMeritsAsyncThread(std::size_t size);
        [[nodiscard]] static bool TransferMeritsAsyncThread(std::size_t size);

        [[nodiscard]] vk::UniqueCommandBuffer AllocatePrimaryUploadCommandBuffer();

        [[nodiscard]] vk::Result SubmitToUploadQueue(vk::CommandBuffer command_buffer,
            vk::Fence fence = vk::Fence{});

        [[nodiscard]] BackgroundTask<void> Copy(const OpaqueBuffer & src_buffer, void * dst);

        void Run() noexcept;

    private:

        vk::Device m_Device{};
        vk::Queue m_TransferQueue{};

        vk::UniqueCommandPool m_CommandPool;

        std::atomic_bool m_Running = false;
        std::counting_semaphore<> m_Semaphore;

        Thread m_WorkerThread;

        Vector<StagingBuffer> m_PendingStagingBuffers;
        ObjectPool<StagingBuffer> m_StagingBufferPool;

    };
}
