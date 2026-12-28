module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:RenderManager;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :GPUTimeline;
import :WindowResource;
import :BlockTable;
import :TransientBuffer;
import :StagingBuffer;
import :ImageBuffer;
import :ImageReference;
import :StaticBuffer;
import :StaticBufferReference;
import :OpaqueBuffer;
import :ShaderBuilder;
import :BitAllocator;
import :ObjectPool;
import :DeferredDelete;
import :Delegate;
import :CoroGate;
import :TransferManager;

namespace YT
{
    struct PSO
    {
        PSOCreateInfo m_CreateInfo;
        Vector<PSOVariant> m_Variants = {};
    };

    using PSOTable = BlockTable<PSO>;

    using ImageTable = BlockTable<ImageBuffer>;

    using StaticBufferTable = BlockTable<StaticBuffer>;

    class RenderManager final
    {
    public:
        static bool CreateRenderManager(const ApplicationInitInfo & init_info) noexcept;

        explicit RenderManager(const ApplicationInitInfo & init_info);
        ~RenderManager();

    private:
        void CreatePhysicalDevice(const ApplicationInitInfo & init_info);
        void CreateLogicalDevice();
        void CreateQueue();
        void CreateCommandPool();
        void CreateTransferManager();
        void CreateFrameSemaphore();

        void CreateImageDescriptorPool();
        void CreateImageDescriptorLayout();
        void CreateImageDescriptorSet();

        void CreateVideoMemoryAllocator();

        void CreateFrameResources();

    public:

        Delegate<void ()> & GetPreRenderDelegate() noexcept { return m_PreRenderDelegate; }
        Delegate<void ()> & GetPostRenderDelegate() noexcept { return m_PostRenderDelegate; };

        bool CreateWindowResources(const WindowInitInfo & init_info, WindowResource & resource) noexcept;
        bool RenderWindowResources(const Vector<WindowResource*> & window_resources) noexcept;
        void ReleaseWindowResource(WindowResource & resource) noexcept;

        void CleanupImmediately();

        void RegisterShader(const std::uint8_t* shader_data, std::size_t shader_data_size) noexcept;
        void UnregisterShader(const std::uint8_t* shader_data) noexcept;
        void SetShaderInclude(const StringView & include_name, const StringView & include_code) noexcept;
        bool CompileShader(const StringView & shader_code, ShaderType type,
            const StringView & file_name_for_log_output, Vector<std::uint8_t> & out_shader_data,
            const Optional<String> & entry_point = {}) noexcept;

        [[nodiscard]] MaybeInvalid<PSOHandle> RegisterPSO(const PSOCreateInfo & create_info) noexcept;
        bool BindPSO(vk::CommandBuffer & command_buffer, OptionalPtr<const void> push_data, std::size_t push_data_size,
            const PSODeferredSettings & deferred_settings, PSOHandle handle) noexcept;

        BufferTypeId RegisterBufferType(std::uint32_t element_size,
            std::uint32_t aligned_element_size, std::size_t buffer_size) noexcept;

        BufferTypeId GetGlobalBufferTypeId() const noexcept;
        BufferTypeId GetIndexBufferTypeId() const noexcept;

        MaybeInvalid<BufferDataHandle> WriteToBuffer(BufferTypeId buffer_type_id, void * data, std::uint32_t data_size) noexcept;

        [[nodiscard]] MaybeInvalid<Pair<std::byte *, BufferDataHandle>> ReserveBufferSpace(
            BufferTypeId buffer_type_id, std::uint32_t buffer_size) noexcept;

        void CreateInternalTextures() noexcept;

        [[nodiscard]] MaybeInvalid<ImageReference> CreateImage();
        [[nodiscard]] MaybeInvalid<ImageReference> CreateImageFromPixels(
            OpaqueBuffer && data, std::uint32_t width, std::uint32_t height, ImageFormat format) noexcept;

        [[nodiscard]] MaybeInvalid<ImageReference> CreateImageFromNativeHandle(
            std::uint64_t native_handle, std::uint32_t width, std::uint32_t height) noexcept;

        [[nodiscard]] GPUQueueBlockGuard CreateBlockGuard(ImageHandle image_handle, GPUQueueType type) noexcept;

        [[nodiscard]] bool SetImagePixels(ImageHandle image_handle,
            OpaqueBuffer && buffer, std::uint32_t width, std::uint32_t height, ImageFormat format);

        [[nodiscard]] bool SetImagePixelsAsync(ImageHandle image_handle, GPUQueueBlockGuard && block_guard,
            OpaqueBuffer && buffer, std::uint32_t width, std::uint32_t height, ImageFormat format);

        [[nodiscard]] TransferManager & GetTransferManager() noexcept;

        void FinalizeDeferredImageLoad() noexcept;
        void RetireImage(ImageHandle handle) noexcept;
        [[nodiscard]] Optional<ImageSize> GetImageSize(ImageHandle handle) const noexcept;
        [[nodiscard]] bool ValidateImageTransferSize(std::uint64_t data_size,
            std::uint32_t width, std::uint32_t height, ImageFormat format) const noexcept;

        void SetImageSize(ImageHandle handle, ImageSize new_size) noexcept;
        [[nodiscard]] bool IsImageLoaded(ImageHandle handle) const noexcept;
        [[nodiscard]] bool HasImageLoadFailed(ImageHandle handle) const noexcept;
        void SetImageLoadingFailed(ImageHandle handle) noexcept;

        [[nodiscard]] MaybeInvalid<StaticBufferReference> CreateStaticBuffer(
            std::uint64_t buffer_size, StaticBufferType buffer_type) noexcept;
        [[nodiscard]] MaybeInvalid<StaticBufferReference> CreateStaticBufferFromData(
            OpaqueBuffer && data, StaticBufferType buffer_type) noexcept;
        [[nodiscard]] MaybeInvalid<StaticBufferReference> CreateStaticBufferFromDataAsync(
            OpaqueBuffer && data, StaticBufferType buffer_type) noexcept;

        [[nodiscard]] GPUQueueBlockGuard CreateBlockGuard(StaticBufferHandle buffer_handle, GPUQueueType type) noexcept;

        [[nodiscard]] bool SetStaticBufferData(StaticBufferHandle buffer_handle, OpaqueBuffer && data) noexcept;
        [[nodiscard]] bool SetStaticBufferDataAsync(StaticBufferHandle buffer_handle,
            GPUQueueBlockGuard && block_guard, OpaqueBuffer && data) noexcept;

        void RetireStaticBuffer(StaticBufferHandle handle) noexcept;
        [[nodiscard]] bool IsStaticBufferLoaded(StaticBufferHandle handle) const noexcept;

        [[nodiscard]] MaybeInvalid<const ImageReference &> GetWhiteImageReference() const noexcept { return m_WhiteImage; }
        [[nodiscard]] MaybeInvalid<const ImageReference &> GetBlackImageReference() const noexcept { return m_BlackImage; }

        void RegisterRenderGlobals();

        static void InitImageGenerationReadyGate() noexcept;
        static void CleanupImageGenerationReadyGate() noexcept;
        static CoroGate & GetImageGenerationReadyGate() noexcept;

        template <ThreadContextType ThreadType>
        void PushEndOfFrameSyncCoro(Coro<void, ThreadType> && coro) noexcept
        {
            std::scoped_lock lock(m_EndOfFrameSyncMutex);
            m_EndOfFrameSyncCounter->PushJob(std::forward<Coro<void, ThreadType>>(coro));
        }

        template <typename Callback>
        void PushDeferredDeleteCallback(const GPUTimePoint & timeline_values, Callback && callback)
        {
            m_DeferredDeleteInfos.emplace_back(DeferredDeleteInfo {
                .m_TimelineValues = timeline_values,
                .m_PresentTracker = {},
                .m_FreePresentId = 0,
                .m_Data = std::forward<Callback>(callback)
            });
        }

        template <typename ObjectType>
        void PushDeferredDeleteObject(const GPUTimePoint & timeline_values, ObjectType && obj)
        {
            m_DeferredDeleteInfos.emplace_back(DeferredDeleteInfo {
                .m_TimelineValues = timeline_values,
                .m_PresentTracker = {},
                .m_FreePresentId = 0,
                .m_Data = DeferredDelete(std::forward<ObjectType>(obj))
            });
        }

        template <typename ObjectType>
        void PushDeferredDeleteObjectList(const GPUTimePoint & timeline_values, Vector<ObjectType> & obj_list)
        {
            for (ObjectType & obj : obj_list)
            {
                PushDeferredDeleteObject(timeline_values, std::move(obj));
            }

            obj_list.clear();
        }

        template <typename Callback>
        void PushDeferredPresentDeleteCallback(const SharedPtr<PresentTracker>& present_tracker, Callback && callback)
        {
            m_DeferredDeleteInfos.emplace_back(DeferredDeleteInfo{
                .m_TimelineValues = {},
                .m_PresentTracker = present_tracker,
                .m_FreePresentId = present_tracker->GetCurrentPresentId(),
                .m_Data = std::forward<Callback>(callback)
            });
        }

        template <typename ObjectType>
        void PushDeferredPresentDeleteObject(const SharedPtr<PresentTracker>& present_tracker, ObjectType && obj)
        {
            m_DeferredDeleteInfos.emplace_back(DeferredDeleteInfo{
                .m_TimelineValues = {},
                .m_PresentTracker = present_tracker,
                .m_FreePresentId = present_tracker->GetCurrentPresentId(),
                .m_Data = DeferredDelete(std::forward<ObjectType>(obj))
            });
        }

        template <typename ObjectType>
        void PushDeferredPresentDeleteObjectList(const SharedPtr<PresentTracker>& present_tracker, Vector<ObjectType> & obj_list)
        {
            for (ObjectType & obj : obj_list)
            {
                PushDeferredPresentDeleteObject(present_tracker, std::move(obj));
            }

            obj_list.clear();
        }

    protected:

        bool CreateSwapChainResources(WindowResource & resource) noexcept;

        [[nodiscard]] OptionalPtr<vk::UniqueShaderModule> FindShaderModule(const std::uint8_t * shader_data) noexcept;

        bool UpdateBufferDescriptorSetInfo() noexcept;
        [[nodiscard]] OptionalPtr<PSOVariant> PreparePSO(const PSODeferredSettings & deferred_settings, PSO & pso) noexcept;

        bool PrepareCommandBufferForPresent(const WindowResource & resource) noexcept;
        bool CompleteCommandBufferForPresent(const WindowResource & resource) noexcept;
        bool PresentWindow(WindowResource & resource) noexcept;

        void ProcessPendingImageDescriptors() noexcept;
        void ProcessImageRetireRequests() noexcept;
        void ProcessStaticBufferRetireRequests() noexcept;
        void ProcessDeferredDeletes(const GPUTimePoint & time_point) noexcept;
        void ProcessEndOfFrameSyncs() noexcept;

        std::uint64_t AllocateTimelineSemaphoreValue() noexcept;

    private:

        // Vulkan data
        vk::UniqueInstance m_Instance;

#if !defined(NDEBUG)
        vk::UniqueDebugUtilsMessengerEXT m_DebugUtilsMessenger;
#endif

        int m_BestDeviceIndex = -1;

        std::uint32_t m_TransferQueueIndexInFamily = 0;
        std::uint32_t m_DeviceGraphicsFamilyQueueCount = 1;

        vk::Queue m_TransferQueue;
        Vector<const char *> m_RequiredExtensions;

        vk::PhysicalDevice m_PhysicalDevice;
        vk::UniqueDevice m_Device;
        vk::Queue m_GraphicsQueue;
        vma::UniqueAllocator m_Allocator;
        vk::UniqueCommandPool m_CommandPool;

        // Timers
        std::chrono::time_point<std::chrono::steady_clock> m_StartTime;
        std::chrono::time_point<std::chrono::steady_clock> m_LastRenderTime;

        // Delegates
        Delegate<void ()> m_PreRenderDelegate;
        Delegate<void ()> m_PostRenderDelegate;

        // ShadersCleanup
        Map<const std::uint8_t*, vk::UniqueShaderModule> m_ShaderModules;
        ShaderBuilder m_ShaderBuilder;

        // PSOs
        PSOTable m_PSOTable;

        // Dynamic buffer data
        Vector<BufferType> m_BufferTypes;

        BufferTypeId m_GlobalBufferTypeId;
        BufferTypeId m_IndexBufferTypeId;

        vk::UniqueDescriptorSetLayout m_BufferDescriptorSetLayout;
        vk::UniqueDescriptorPool m_BufferDescriptorPool;
        std::size_t m_BufferDescriptorSetId = 0;

        // Images
        static constexpr std::size_t MaxImageDescriptors = 10000;
        vk::UniqueDescriptorSetLayout m_ImageDescriptorSetLayout;
        vk::UniqueDescriptorPool m_ImageDescriptorPool;
        vk::UniqueDescriptorSet m_ImageDescriptorSet;

        ImageTable m_ImageTable;
        ImageReference m_WhiteImage;
        ImageReference m_BlackImage;

        Mutex m_ImageDestroyMutex;
        Vector<ImageHandle> m_ImageDestroyQueue;
        Vector<ImageHandle> m_BlockedImageDestroys;
        LockingVector<ImageHandle> m_PendingDescriptorWrites;

        // Static buffers
        StaticBufferTable m_StaticBufferTable;

        Mutex m_StaticBufferDestroyMutex;
        Vector<StaticBufferHandle> m_StaticBufferDestroyQueue;
        Vector<StaticBufferHandle> m_BlockedStaticBufferDestroys;

        Mutex m_EndOfFrameSyncMutex;
        UniquePtr<CoroCounter> m_EndOfFrameSyncCounter;

        // Frame resources
        struct FrameResource
        {
            Vector<UniquePtr<TransientBuffer>> m_Buffers;
            vk::UniqueCommandBuffer m_CommandBuffer;
            vk::DescriptorSet m_BufferDescriptorSet;
        };

        std::array<FrameResource, FrameResourceCount> m_FrameResources;
        std::uint64_t m_FrameIndex = 0;

        vk::UniqueSemaphore m_GraphicsSemaphore;

        UniquePtr<TransferManager> m_TransferManager;

        // Deletion data
        struct DeferredDeleteInfo
        {
            GPUTimePoint m_TimelineValues;
            SharedPtr<PresentTracker> m_PresentTracker;
            std::uint64_t m_FreePresentId = 0;
            std::variant<DeferredDelete, Function<void()>> m_Data;

            void ReleaseData() noexcept
            {
                m_Data = DeferredDelete{};
            }
        };

        Vector<DeferredDeleteInfo> m_DeferredDeleteInfos;
    };

    UniquePtr<RenderManager> g_RenderManager;

}
