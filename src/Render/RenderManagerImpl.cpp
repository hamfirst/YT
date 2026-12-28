module;

#include <gsl/gsl>

#include <stb_image.h>

#include <vulkan/vulkan.h>   // C API and VK_* macros; the C++ API comes from `import vulkan;`

#include "../External/vulkan/VulkanDebug.h"

// Loaded extensions
import glm;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:RenderManagerImpl;

import std;
import vulkan;

import :Types;
import :BlockTable;
import :TransientBuffer;
import :RenderTypes;
import :GPUTimeline;
import :WindowResource;
import :WindowManager;
import :RenderManager;
import :TransferManager;
import :RenderReflect;
import :DeferredImageLoad;
import :DeferredImageLoadInternal;
import :FontManager;
import :FileMapper;
import :Drawer;
import :BackgroundTaskManager;

VKAPI_ATTR static VkBool32 VKAPI_CALL DebugMessageFunc(
    vk::DebugUtilsMessageSeverityFlagBitsEXT message_severity,
    vk::DebugUtilsMessageTypeFlagsEXT message_types,
    const vk::DebugUtilsMessengerCallbackDataEXT* callback_data,
    void* /*user_data*/)
{
    std::string message;

    message += vk::to_string(static_cast<vk::DebugUtilsMessageSeverityFlagBitsEXT>(message_severity)) + ": " +
        vk::to_string(static_cast<vk::DebugUtilsMessageTypeFlagsEXT>(message_types)) + ":\n";
    message += std::string("\t") + "messageIDName   = <" + callback_data->pMessageIdName + ">\n";
    message += std::string("\t") + "messageIdNumber = " + std::to_string(callback_data->messageIdNumber) + "\n";
    message += std::string("\t") + "message         = <" + callback_data->pMessage + ">\n";
    if (callback_data->queueLabelCount > 0)
    {
        message += std::string("\t") + "Queue Labels:\n";
        for (std::uint32_t i = 0; i < callback_data->queueLabelCount; i++)
        {
            message += std::string("\t\t") + "labelName = <" + callback_data->pQueueLabels[i].pLabelName + ">\n";
        }
    }
    if (callback_data->cmdBufLabelCount > 0)
    {
        message += std::string("\t") + "CommandBuffer Labels:\n";
        for (std::uint32_t i = 0; i < callback_data->cmdBufLabelCount; i++)
        {
            message += std::string("\t\t") + "labelName = <" + callback_data->pCmdBufLabels[i].pLabelName + ">\n";
        }
    }
    if (callback_data->objectCount > 0)
    {
        for (std::uint32_t i = 0; i < callback_data->objectCount; i++)
        {
            message += std::string("\t") + "Object " + std::to_string(i) + "\n";
            message += std::string("\t\t") + "objectType   = " + vk::to_string(
                static_cast<vk::ObjectType>(callback_data->pObjects[i].objectType)) + "\n";
            message += std::string("\t\t") + "objectHandle = " + std::to_string(
                callback_data->pObjects[i].objectHandle) + "\n";
            if (callback_data->pObjects[i].pObjectName)
            {
                message += std::string("\t\t") + "objectName   = <" + callback_data->pObjects[i].pObjectName + ">\n";
            }
        }
    }

    YT::FatalPrint("{}", message);
    return false;
}

namespace YT
{
    CoroGate * g_ImageGenerationReadyGate = nullptr;

    bool RenderManager::CreateRenderManager(const ApplicationInitInfo & init_info) noexcept
    {
        try
        {
            g_RenderManager = std::make_unique<RenderManager>(init_info);
            g_RenderManager->CreateInternalTextures();
            g_RenderManager->FinalizeDeferredImageLoad();
            return true;
        }
        catch (const Exception & e)
        {
            FatalPrint("Error creating render manager: {}", e.what());
        }
        catch (...)
        {
            FatalPrint("Unknown exception creating render manager");
        }

        return false;
    }

    RenderManager::RenderManager(const ApplicationInitInfo & init_info)
    {
        try
        {
            CreatePhysicalDevice(init_info);
            CreateLogicalDevice();
            CreateQueue();
            CreateCommandPool();
            CreateFrameSemaphore();

            CreateImageDescriptorPool();
            CreateImageDescriptorLayout();
            CreateImageDescriptorSet();

            CreateVideoMemoryAllocator();
            CreateTransferManager();        // needs the allocator: its staging pool allocates on construction
            CreateFrameResources();

            if (!UpdateBufferDescriptorSetInfo())
            {
                throw Exception("Failed to update buffer descriptor set");
            }

            m_StartTime = std::chrono::steady_clock::now();
            m_LastRenderTime = m_StartTime;
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to create vk instance: {}", err.what());
            throw Exception("vk::SystemError");
        }
    }

    RenderManager::~RenderManager()
    {
        ProcessEndOfFrameSyncs();

        if (m_Device.get())
        {
            m_Device->waitIdle();
        }

        m_WhiteImage = {};
        m_BlackImage = {};

        m_TransferManager.reset();

        CleanupImmediately();

        m_PSOTable.Clear();

        for (auto & frame_resource : m_FrameResources)
        {
            frame_resource.m_CommandBuffer.reset();
        }

        m_GraphicsSemaphore.reset();
        m_Device->waitIdle();
    }

    void RenderManager::CreatePhysicalDevice(const ApplicationInitInfo & init_info)
    {
#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC == 1
        vk::detail::defaultDispatchLoaderDynamic.init();
#endif

        auto CheckLayers = [](Vector<char const*> const& layers,
                              Vector<vk::LayerProperties> const& properties)
        {
            // return true if all layers are listed in the properties
            return std::all_of(
                layers.begin(),
                layers.end(),
                [&properties](char const* name)
                {
                    return std::any_of(
                        properties.begin(),
                        properties.end(),
                        [&name](vk::LayerProperties const& property)
                        {
                            return std::strcmp(property.layerName, name) == 0;
                        });
                });
        };

        constexpr int engine_version = 1;
        const char* engine_name = "YT";

        vk::ApplicationInfo application_info(
            init_info.m_ApplicationName.data(),
            init_info.m_ApplicationVersion,
            engine_name,
            engine_version,
            VK_API_VERSION_1_3);

        Vector<vk::LayerProperties> instance_layer_properties = vk::enumerateInstanceLayerProperties();

        Vector<char const*> instance_layer_names;

#if !defined(NDEBUG)
        instance_layer_names.push_back("VK_LAYER_KHRONOS_validation");
#endif
        if (!CheckLayers(instance_layer_names, instance_layer_properties))
        {
            throw Exception(
                "Set the environment variable VK_LAYER_PATH to point to the location of your layers");
        }

        // Enable debug callback extension
        Vector<char const*> instance_extension_names;
#if !defined(NDEBUG)
        instance_extension_names.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        instance_extension_names.push_back(VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);   // provided by the validation layer
#endif
        instance_extension_names.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        instance_extension_names.push_back(WindowManager::GetSurfaceExtensionName());
        instance_extension_names.push_back(VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
        instance_extension_names.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
        vk::InstanceCreateInfo create_info(
            vk::InstanceCreateFlags(),
            &application_info,
            instance_layer_names,
            instance_extension_names);

#if !defined(NDEBUG)
        // Synchronization validation: reports hazards between commands, barriers and queue submissions
        // (missing barriers, semaphore misuse, bad layout or ownership transitions). It slows rendering
        // noticeably, so only debug builds enable it.
        const vk::Bool32 validate_sync = VK_TRUE;
        std::array layer_settings =
        {
            vk::LayerSettingEXT("VK_LAYER_KHRONOS_validation", "validate_sync",
                vk::LayerSettingTypeEXT::eBool32, 1, &validate_sync),
        };
        vk::LayerSettingsCreateInfoEXT layer_settings_create_info(layer_settings);
        create_info.setPNext(&layer_settings_create_info);
#endif

        m_Instance = vk::createInstanceUnique(create_info);

#if !defined(NDEBUG)

#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC == 1
        // initialize function pointers for instance
        vk::detail::defaultDispatchLoaderDynamic.init(m_Instance.get());
#endif

        pfnVkCreateDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            m_Instance->getProcAddr("vkCreateDebugUtilsMessengerEXT"));
        if (!pfnVkCreateDebugUtilsMessengerEXT)
        {
            throw Exception("GetInstanceProcAddr: Unable to find pfnVkCreateDebugUtilsMessengerEXT function.");
        }

        pfnVkDestroyDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            m_Instance->getProcAddr("vkDestroyDebugUtilsMessengerEXT"));
        if (!pfnVkDestroyDebugUtilsMessengerEXT)
        {
            throw Exception("GetInstanceProcAddr: Unable to find pfnVkDestroyDebugUtilsMessengerEXT function.");
        }

        vk::DebugUtilsMessageSeverityFlagsEXT severity_flags(
            vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning |
            vk::DebugUtilsMessageSeverityFlagBitsEXT::eError);

        vk::DebugUtilsMessageTypeFlagsEXT message_type_flags(
            vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral |
            vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance |
            vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation);

        m_DebugUtilsMessenger = m_Instance->createDebugUtilsMessengerEXTUnique(
                vk::DebugUtilsMessengerCreateInfoEXT({}, severity_flags, message_type_flags, &DebugMessageFunc));
#endif

        Vector<vk::PhysicalDevice> physical_devices = m_Instance->enumeratePhysicalDevices();
        if(physical_devices.empty())
        {
            throw Exception("No physical devices found");
        }

        // Pick which device to use
        Optional<vk::PhysicalDevice> best_physical_device;
        Optional<std::uint32_t> best_queue_index;

        m_RequiredExtensions =
        {
            VK_KHR_SWAPCHAIN_EXTENSION_NAME,
            VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME,
            VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
            VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
            VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME,
            VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME,
            VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
        };

        m_BestDeviceIndex = -1;
        for(const vk::PhysicalDevice & physical_device : physical_devices)
        {
            m_BestDeviceIndex++;

            // Check for extension support
            std::vector<std::string> extension_names;
            for(const vk::ExtensionProperties & extension : physical_device.enumerateDeviceExtensionProperties())
            {
                extension_names.push_back(extension.extensionName);
            }

            bool has_required_extensions = true;
            for (auto extension_name : m_RequiredExtensions)
            {
                if (std::ranges::find(extension_names, extension_name) == extension_names.end())
                {
                    has_required_extensions = false;
                    break;
                }
            }

            if (!has_required_extensions)
            {
                continue;
            }

            Vector<vk::QueueFamilyProperties> queue_family_properties = physical_device.getQueueFamilyProperties();

            for(std::size_t index = 0; index < queue_family_properties.size(); index++)
            {
                const vk::QueueFamilyProperties& queue_family_info = queue_family_properties[index];
                if ((queue_family_info.queueFlags & vk::QueueFlagBits::eGraphics) &&
                    (queue_family_info.queueFlags & vk::QueueFlagBits::eCompute) &&
                    (queue_family_info.queueFlags & vk::QueueFlagBits::eTransfer))
                {
                    if(g_WindowManager->CheckDeviceSupport(physical_device, index))
                    {
                        best_physical_device = physical_device;
                        best_queue_index = index;
                    }
                }
            }
        }

        if(!best_physical_device.has_value() || !best_queue_index.has_value())
        {
            throw Exception("No physical device found");
        }

        VerbosePrint(LogType::RenderManager, "Found valid device: {} - {}",
            best_physical_device->getProperties().deviceName.data(), best_queue_index.value());

        m_PhysicalDevice = best_physical_device.value();
        GGraphicsQueueIndex = best_queue_index.value();

        const Vector<vk::QueueFamilyProperties> queue_family_properties = m_PhysicalDevice.getQueueFamilyProperties();
        const std::uint32_t graphics_family = static_cast<std::uint32_t>(GGraphicsQueueIndex);

        m_DeviceGraphicsFamilyQueueCount = 1;
        GTransferQueueIndex = GGraphicsQueueIndex;
        m_TransferQueueIndexInFamily = 0;

        bool found_async_transfer_family = false;
        for (std::uint32_t i = 0; i < queue_family_properties.size(); ++i)
        {
            if (i == graphics_family)
            {
                continue;
            }

            const vk::QueueFamilyProperties & props = queue_family_properties[i];
            if (!(props.queueFlags & vk::QueueFlagBits::eTransfer))
            {
                continue;
            }

            // Prefer a non-graphics queue for async DMA when available
            if (props.queueFlags & vk::QueueFlagBits::eGraphics)
            {
                continue;
            }

            GTransferQueueIndex = i;
            m_TransferQueueIndexInFamily = 0;
            found_async_transfer_family = true;
            break;
        }

        if (!found_async_transfer_family)
        {
            const std::uint32_t queue_count = queue_family_properties[graphics_family].queueCount;
            GTransferQueueIndex = graphics_family;
            if (queue_count >= 2)
            {
                m_DeviceGraphicsFamilyQueueCount = 2;
                m_TransferQueueIndexInFamily = 1;
            }
            else
            {
                m_DeviceGraphicsFamilyQueueCount = 1;
                m_TransferQueueIndexInFamily = 0;
            }
        }

        VerbosePrint(LogType::RenderManager, "Upload queue: family {} queueIndex {} (graphics family {} count {})",
            GTransferQueueIndex, m_TransferQueueIndexInFamily, graphics_family, m_DeviceGraphicsFamilyQueueCount);
    }

    void RenderManager::CreateLogicalDevice()
    {
        const float priority_primary = 1.0f;
        const float priority_secondary = 0.5f;

        Vector<vk::DeviceQueueCreateInfo> queue_create_infos;
        const bool dedicated_upload_family = GTransferQueueIndex != GGraphicsQueueIndex;

        if (dedicated_upload_family)
        {
            queue_create_infos.push_back(vk::DeviceQueueCreateInfo(
                vk::DeviceQueueCreateFlags(), GGraphicsQueueIndex, 1, &priority_primary));
            queue_create_infos.push_back(vk::DeviceQueueCreateInfo(vk::DeviceQueueCreateFlags(),
                GTransferQueueIndex, 1, &priority_secondary));
        }
        else if (m_DeviceGraphicsFamilyQueueCount >= 2)
        {
            const float priorities[] = { priority_primary, priority_secondary };
            queue_create_infos.push_back(vk::DeviceQueueCreateInfo(
                vk::DeviceQueueCreateFlags(), GGraphicsQueueIndex, m_DeviceGraphicsFamilyQueueCount, priorities));
        }
        else
        {
            queue_create_infos.push_back(vk::DeviceQueueCreateInfo(
                vk::DeviceQueueCreateFlags(), GGraphicsQueueIndex, 1, &priority_primary));
        }

        vk::PhysicalDeviceFeatures2 device_features;
        device_features.features.shaderInt64 = true;

        vk::PhysicalDeviceVulkan11Features device_features11;
        device_features.pNext = &device_features11;

        vk::PhysicalDeviceVulkan12Features device_features12;
        device_features12.descriptorIndexing = true;
        device_features12.shaderSampledImageArrayNonUniformIndexing = true;
        device_features12.runtimeDescriptorArray = true;
        device_features12.descriptorBindingPartiallyBound = true;
        device_features12.descriptorBindingSampledImageUpdateAfterBind = true;
        device_features12.descriptorBindingVariableDescriptorCount = true;
        device_features12.bufferDeviceAddress = true;
        device_features12.timelineSemaphore = true;
        device_features11.pNext = &device_features12;

        vk::PhysicalDeviceVulkan13Features device_features13;
        device_features13.dynamicRendering = true;
        device_features13.synchronization2 = true;
        device_features12.pNext = &device_features13;

        vk::PhysicalDeviceSwapchainMaintenance1FeaturesEXT swap_features = {};
        swap_features.swapchainMaintenance1 = VK_TRUE;
        device_features13.pNext = &swap_features;

        vk::DeviceCreateInfo device_create_info;
        device_create_info.setQueueCreateInfos(queue_create_infos);
        device_create_info.setPEnabledExtensionNames(m_RequiredExtensions);
        device_create_info.pNext = &device_features;

        m_Device = m_PhysicalDevice.createDeviceUnique(device_create_info);
    }

    void RenderManager::CreateQueue()
    {
        m_Device->getQueue(static_cast<std::uint32_t>(GGraphicsQueueIndex), 0, &m_GraphicsQueue);
        m_Device->getQueue(GTransferQueueIndex, m_TransferQueueIndexInFamily, &m_TransferQueue);
    }

    void RenderManager::CreateTransferManager()
    {
        m_TransferManager =
            MakeUnique<TransferManager>(m_Device.get(), m_GraphicsQueue, m_TransferQueue, m_Allocator.get());
    }

    void RenderManager::CreateCommandPool()
    {
        // create the command pool
        vk::CommandPoolCreateInfo command_pool_create_info;
        command_pool_create_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
        command_pool_create_info.queueFamilyIndex = GGraphicsQueueIndex;
        m_CommandPool = m_Device->createCommandPoolUnique(command_pool_create_info);
    }

    void RenderManager::CreateFrameSemaphore()
    {
        vk::SemaphoreTypeCreateInfo semaphore_type_create_info;
        semaphore_type_create_info.setSemaphoreType(vk::SemaphoreType::eTimeline);
        semaphore_type_create_info.setInitialValue(0);

        vk::SemaphoreCreateInfo semaphore_create_info;
        semaphore_create_info.pNext = &semaphore_type_create_info;

        m_GraphicsSemaphore = m_Device->createSemaphoreUnique(semaphore_create_info);
        GPendingFrameTimelineValue = 1;
    }

    void RenderManager::CreateImageDescriptorPool()
    {
        // create the image pool
        std::array descriptor_pool_sizes =
        {
            vk::DescriptorPoolSize(vk::DescriptorType::eCombinedImageSampler, MaxImageDescriptors + 1)
        };

        vk::DescriptorPoolCreateInfo descriptor_pool_create_info;
        descriptor_pool_create_info.flags = vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind |
            vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        descriptor_pool_create_info.maxSets = 1;
        descriptor_pool_create_info.setPoolSizes(descriptor_pool_sizes);
        m_ImageDescriptorPool = m_Device->createDescriptorPoolUnique(descriptor_pool_create_info);
    }

    void RenderManager::CreateImageDescriptorLayout()
    {
        // create the image descriptor layout
        std::array image_set_bindings =
        {
            vk::DescriptorSetLayoutBinding(0, vk::DescriptorType::eCombinedImageSampler,
                1000000, vk::ShaderStageFlagBits::eFragment)
        };

        std::array image_set_binding_flags =
        {
            vk::DescriptorBindingFlagBits::ePartiallyBound |
            vk::DescriptorBindingFlagBits::eVariableDescriptorCount |
            vk::DescriptorBindingFlagBits::eUpdateAfterBind
        };

        vk::DescriptorSetLayoutBindingFlagsCreateInfo descriptor_set_layout_binding_flags_create_info;
        descriptor_set_layout_binding_flags_create_info.setBindingFlags(image_set_binding_flags);

        vk::DescriptorSetLayoutCreateInfo image_set_layout_create_info;
        image_set_layout_create_info.setBindings(image_set_bindings);
        image_set_layout_create_info.flags = vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool;
        image_set_layout_create_info.pNext = &descriptor_set_layout_binding_flags_create_info;
        m_ImageDescriptorSetLayout = m_Device->createDescriptorSetLayoutUnique(image_set_layout_create_info);
    }

    void RenderManager::CreateImageDescriptorSet()
    {
        std::array descriptor_set_layouts =
        {
            m_ImageDescriptorSetLayout.get(),
        };

        std::uint32_t actual_descriptor_count = MaxImageDescriptors;

        vk::DescriptorSetVariableDescriptorCountAllocateInfo variable_descriptor_count_allocate_info;
        variable_descriptor_count_allocate_info.setDescriptorSetCount(1);
        variable_descriptor_count_allocate_info.setPDescriptorCounts(&actual_descriptor_count);

        vk::DescriptorSetAllocateInfo descriptor_set_allocate_info;
        descriptor_set_allocate_info.descriptorPool = m_ImageDescriptorPool.get();
        descriptor_set_allocate_info.setDescriptorSetCount(1);
        descriptor_set_allocate_info.setSetLayouts(descriptor_set_layouts);
        descriptor_set_allocate_info.pNext = &variable_descriptor_count_allocate_info;

        auto descriptor_sets = m_Device->allocateDescriptorSetsUnique(
            descriptor_set_allocate_info);

        m_ImageDescriptorSet = std::move(descriptor_sets.front());
    }

    void RenderManager::CreateVideoMemoryAllocator()
    {
        // create the vma allocator
        vma::AllocatorCreateInfo allocator_create_info;
        allocator_create_info.vulkanApiVersion = VK_API_VERSION_1_3;
        allocator_create_info.instance = m_Instance.get();
        allocator_create_info.physicalDevice = m_PhysicalDevice;
        allocator_create_info.device = m_Device.get();

        m_Allocator = vma::createAllocatorUnique(allocator_create_info);
    }

    void RenderManager::CreateFrameResources()
    {
        m_EndOfFrameSyncCounter = MakeUnique<CoroCounter>();

        // create per-frame buffers
        vk::CommandBufferAllocateInfo allocate_info;
        allocate_info.commandPool = m_CommandPool.get();
        allocate_info.level = vk::CommandBufferLevel::ePrimary;
        allocate_info.commandBufferCount = 1;

        for (auto & frame_resource : m_FrameResources)
        {
            auto buffer_list = m_Device->allocateCommandBuffersUnique(allocate_info);
            frame_resource.m_CommandBuffer = std::move(buffer_list.front());
        }
    }

    bool RenderManager::CreateWindowResources(const WindowInitInfo & init_info, WindowResource & resource) noexcept
    {
        try
        {
            resource.m_AlphaBackground = init_info.m_AlphaBackground;
            resource.m_WantsRedraw = true;

            if (!g_WindowManager->CreateRenderSurface(m_Instance, resource))
            {
                return false;
            }

            if (!CreateSwapChainResources(resource))
            {
                return false;
            }

            vk::SemaphoreCreateInfo semaphore_create_info;
            vk::FenceCreateInfo fence_create_info;
            fence_create_info.flags = vk::FenceCreateFlagBits::eSignaled;

            for (std::size_t image_index = 0; image_index < FrameResourceCount; ++image_index)
            {
                resource.m_ImageAvailableSemaphores.emplace_back(m_Device->createSemaphoreUnique(semaphore_create_info));
                resource.m_RenderFinishedSemaphores.emplace_back(m_Device->createSemaphoreUnique(semaphore_create_info));

                resource.m_FrameSemaphoreValues.emplace_back(0);
            }

            resource.m_PresentTracker = MakeShared<PresentTracker>(m_Device.get(), FrameResourceCount);

            vk::CommandBufferAllocateInfo allocate_info;
            allocate_info.commandPool = m_CommandPool.get();
            allocate_info.level = vk::CommandBufferLevel::ePrimary;
            allocate_info.commandBufferCount = FrameResourceCount;

            resource.m_CommandBuffers = m_Device->allocateCommandBuffersUnique(allocate_info);
            return true;
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to create window resource: {}", err.what());
        }
        catch (...)
        {
            FatalPrint("Failed to create window resource: unknown exception");
        }
        return false;
    }

    bool RenderManager::RenderWindowResources(const Vector<WindowResource*> & window_resources) noexcept
    {
        FrameResource & frame_resource = m_FrameResources[m_FrameIndex];

        vk::Result result = vk::Result::eSuccess;

        std::uint64_t current_graphics_semaphore_value = 0;
        result = m_Device->getSemaphoreCounterValue(m_GraphicsSemaphore.get(), &current_graphics_semaphore_value);

        if (result != vk::Result::eSuccess)
        {
            FatalPrint("Failed to get semaphore counter value");
        }

        ProcessImageRetireRequests();
        ProcessStaticBufferRetireRequests();

        GPUTimePoint time_point;
        time_point.SetQueueTimelineValue(GPUQueueType::Graphics, current_graphics_semaphore_value);
        time_point.SetQueueTimelineValue(GPUQueueType::Transfer, m_TransferManager->GetCompletedTransferSemaphoreValue());

        m_PreRenderDelegate.Execute();

        if (!UpdateBufferDescriptorSetInfo())
        {
            return false;
        }

        // Map all resources for writing
        for (UniquePtr<TransientBuffer> & buffer : frame_resource.m_Buffers)
        {
            buffer->Begin();
        }

        auto now = std::chrono::steady_clock::now();
        std::chrono::duration<double, std::milli> elapsed_since_start = now - m_StartTime;
        std::chrono::duration<double, std::milli> elapsed_since_last_render = now - m_LastRenderTime;

        GlobalData global_data;
        global_data.m_Time = static_cast<float>(elapsed_since_start.count() / 1000.0);
        global_data.m_DeltaTime = static_cast<float>(elapsed_since_last_render.count() / 1000.0);
        global_data.m_Random1 = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        global_data.m_Random2 = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);

        WriteToBuffer(GetGlobalBufferTypeId(), &global_data, sizeof(global_data));

        m_LastRenderTime = now;

        for (WindowResource * resource_ptr : window_resources)
        {
            WindowResource & resource = *resource_ptr;

            if (resource.m_WantsNewSwapChain)
            {
                CreateSwapChainResources(resource);
                resource.m_WantsNewSwapChain = false;
            }

            resource.m_WasRenderedThisFrame = false;

            // Can't render this window because the previous frame hasn't finished
            if (resource.m_FrameSemaphoreValues[resource.m_FrameIndex] > current_graphics_semaphore_value)
            {
                continue;
            }

            if (!resource.m_PresentTracker->IsNextFrameReady(m_Device.get()))
            {
                continue;
            }

            if (resource.m_Widget)
            {
                try
                {
                    if (resource.m_RequestedExtent != resource.m_SwapChainExtent)
                    {
                        VerbosePrint(LogType::RenderManager, "Recreating swap chain due to requested size change");
                        if (!CreateSwapChainResources(resource))
                        {
                            FatalPrint("Failed to update swap chain due to requested size");
                            return false;
                        }
                    }

                    result = m_Device->acquireNextImageKHR(resource.m_SwapChain.get(), UINT64_MAX,
                            resource.m_ImageAvailableSemaphores[resource.m_FrameIndex].get(), {}, &resource.m_SwapChainImageIndex);

                    while (result == vk::Result::eSuboptimalKHR || result == vk::Result::eErrorOutOfDateKHR)
                    {
                        if (result == vk::Result::eSuboptimalKHR)
                        {
                            resource.m_WantsNewSwapChain = true;
                            break;
                        }

                        VerbosePrint(LogType::RenderManager, "Recreating swap chain due to vulkan response");
                        if (!CreateSwapChainResources(resource))
                        {
                            FatalPrint("Failed to update swap chain due to vulkan response");
                            return false;
                        }

                        result = m_Device->acquireNextImageKHR(resource.m_SwapChain.get(), UINT64_MAX,
                                resource.m_ImageAvailableSemaphores[resource.m_FrameIndex].get(), {}, &resource.m_SwapChainImageIndex);
                    }

                    if (!PrepareCommandBufferForPresent(resource))
                    {
                        FatalPrint("Failed to prepare command buffer");
                        return false;
                    }

                    DrawerData drawer_data;
                    drawer_data.m_ViewportSize = glm::vec2(resource_ptr->m_SwapChainExtent.width, resource_ptr->m_SwapChainExtent.height);
                    drawer_data.m_Size = drawer_data.m_ViewportSize;
                    drawer_data.m_Offset = glm::vec2(0.0f);

                    PSODeferredSettings pso_deferred_settings;
                    pso_deferred_settings.m_SurfaceFormat = resource.m_SwapChainFormat;
                    pso_deferred_settings.m_BufferDescriptorSetId = m_BufferDescriptorSetId;

                    Drawer drawer(resource.m_CommandBuffers[resource.m_FrameIndex].get(), drawer_data, pso_deferred_settings);
                    resource.m_Widget->OnDraw(drawer);

                    drawer.Flush();

                    if (!CompleteCommandBufferForPresent(resource))
                    {
                        FatalPrint("Failed to complete command buffer");
                        return false;
                    }

                    resource.m_WasRenderedThisFrame = true;
                }
                catch (vk::SystemError& err)
                {
                    FatalPrint("Failed to render window: {}", err.what());
                    return false;
                }
                catch (...)
                {
                    FatalPrint("Failed to render window: unknown exception");
                    return false;
                }
            }
        }

        // Finalize buffers
        for (UniquePtr<TransientBuffer> & buffer : frame_resource.m_Buffers)
        {
            buffer->End();
        }

        ProcessEndOfFrameSyncs();
        ProcessPendingImageDescriptors();

        TransferManagerResult transfer_manager_result =
            m_TransferManager->RecordTransferWorkForGraphicsQueue(m_GraphicsSemaphore.get(),
                GPendingFrameTimelineValue, current_graphics_semaphore_value);

        // Submit everything
        Vector<vk::CommandBufferSubmitInfo> command_buffer_submit_infos;
        Vector<vk::SemaphoreSubmitInfo> submit_wait_semaphore_infos;
        Vector<vk::SemaphoreSubmitInfo> submit_trigger_semaphore_infos;

        if (transfer_manager_result.m_CommandBuffer)
        {
            command_buffer_submit_infos.emplace_back(transfer_manager_result.m_CommandBuffer);
            if (transfer_manager_result.m_WaitSemaphore)
            {
                vk::SemaphoreSubmitInfo & image_avail_submit_info =
                    submit_wait_semaphore_infos.emplace_back();

                image_avail_submit_info.setSemaphore(transfer_manager_result.m_WaitSemaphore);
                image_avail_submit_info.setStageMask(
                    vk::PipelineStageFlagBits2::eVertexAttributeInput |
                    vk::PipelineStageFlagBits2::eIndexInput |
                    vk::PipelineStageFlagBits2::eFragmentShader);
                image_avail_submit_info.value = transfer_manager_result.m_WaitSemaphoreValue;
            }
        }

        for (WindowResource * resource_ptr : window_resources)
        {
            WindowResource & resource = *resource_ptr;
            if (resource.m_WasRenderedThisFrame)
            {
                vk::SemaphoreSubmitInfo & image_avail_submit_info =
                    submit_wait_semaphore_infos.emplace_back();

                image_avail_submit_info.setSemaphore(
                    resource.m_ImageAvailableSemaphores[resource.m_FrameIndex].get());
                image_avail_submit_info.setStageMask(
                    vk::PipelineStageFlagBits2::eColorAttachmentOutput);

                vk::SemaphoreSubmitInfo & render_finished_submit_info =
                    submit_trigger_semaphore_infos.emplace_back();

                render_finished_submit_info.setSemaphore(
                    resource.m_RenderFinishedSemaphores[resource.m_PresentTracker->GetNextPresentSlotIndex()].get());
                render_finished_submit_info.setStageMask(
                    vk::PipelineStageFlagBits2::eColorAttachmentOutput);

                command_buffer_submit_infos.emplace_back(
                    resource.m_CommandBuffers[resource.m_FrameIndex].get());
            }
        }

        vk::SemaphoreSubmitInfo & timeline_submit_info =
            submit_trigger_semaphore_infos.emplace_back();
        timeline_submit_info.setSemaphore(m_GraphicsSemaphore.get());
        timeline_submit_info.setValue(GPendingFrameTimelineValue);
        timeline_submit_info.setStageMask(vk::PipelineStageFlagBits2::eAllCommands);

        vk::SubmitInfo2 submit_info;
        submit_info.setWaitSemaphoreInfos(submit_wait_semaphore_infos);
        submit_info.setCommandBufferInfos(command_buffer_submit_infos);
        submit_info.setSignalSemaphoreInfos(submit_trigger_semaphore_infos);

        try
        {
            result = m_GraphicsQueue.submit2(1, &submit_info, vk::Fence());
            if (result != vk::Result::eSuccess)
            {
                FatalPrint("Failed to submit command buffer submission: {}", vk::to_string(result));
                return false;
            }

            for (WindowResource * resource_ptr : window_resources)
            {
                WindowResource & resource = *resource_ptr;
                if (resource.m_WasRenderedThisFrame)
                {
                    if (!PresentWindow(resource))
                    {
                        FatalPrint("Failed to submit command buffer");
                        return false;
                    }

                    resource.m_FrameSemaphoreValues[resource.m_FrameIndex] = GPendingFrameTimelineValue;
                    resource.m_FrameIndex++;

                    if (resource.m_FrameIndex >= FrameResourceCount)
                    {
                        resource.m_FrameIndex = 0;
                    }
                }
            }
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to submit window: {}", err.what());
            return false;
        }
        catch (...)
        {
            FatalPrint("Failed to submit window: unknown exception");
            return false;
        }

        m_TransferManager->NotifyGraphicsSubmitted(GPendingFrameTimelineValue);

        ProcessDeferredDeletes(time_point);
        AllocateTimelineSemaphoreValue();

        m_FrameIndex++;
        if (m_FrameIndex >= FrameResourceCount)
        {
            m_FrameIndex = 0;
        }

        m_PostRenderDelegate.Execute();
        return true;
    }

    void RenderManager::ReleaseWindowResource(WindowResource & resource) noexcept
    {
        for (auto & semaphore : resource.m_ImageAvailableSemaphores)
        {
            PushDeferredPresentDeleteObject(resource.m_PresentTracker, std::move(semaphore));
        }

        for (auto & semaphore : resource.m_RenderFinishedSemaphores)
        {
            PushDeferredPresentDeleteObject(resource.m_PresentTracker, std::move(semaphore));
        }

        for (auto & image_view : resource.m_SwapChainImageViews)
        {
            PushDeferredPresentDeleteObject(resource.m_PresentTracker, std::move(image_view));
        }

        for (auto & command_buffer : resource.m_CommandBuffers)
        {
            PushDeferredDeleteObject(GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue), std::move(command_buffer));
        }

        PushDeferredPresentDeleteObject(resource.m_PresentTracker, std::move(resource.m_SwapChain));

        PushDeferredPresentDeleteCallback(resource.m_PresentTracker,
            [this, surface = resource.m_VkSurface.release()]() mutable
        {
            g_WindowManager->SyncBeforeSurfaceDestroy();
            m_Instance->destroySurfaceKHR(surface);
        });
    }

    void RenderManager::CleanupImmediately()
    {
        m_Device->waitIdle();

        for (const ImageHandle & image_handle : m_ImageDestroyQueue)
        {
            m_ImageTable.ReleaseHandle(image_handle);
        }

        for (const ImageHandle & image_handle : m_BlockedImageDestroys)
        {
            m_ImageTable.ReleaseHandle(image_handle);
        }

        for (const StaticBufferHandle & buffer_handle : m_StaticBufferDestroyQueue)
        {
            m_StaticBufferTable.ReleaseHandle(buffer_handle);
        }

        for (const StaticBufferHandle & buffer_handle : m_BlockedStaticBufferDestroys)
        {
            m_StaticBufferTable.ReleaseHandle(buffer_handle);
        }

        Set<PresentTracker *> completed_trackers;
        for (DeferredDeleteInfo & delete_info : m_DeferredDeleteInfos)
        {
            if (PresentTracker * tracker = delete_info.m_PresentTracker.get())
            {
                if (!completed_trackers.contains(tracker))
                {
                    tracker->WaitAll(m_Device.get(), 1000 * 1000 * 100);
                    completed_trackers.insert(tracker);
                }
            }

            if (std::holds_alternative<Function<void()>>(delete_info.m_Data))
            {
                auto & func = std::get<Function<void()>>(delete_info.m_Data);
                func();
            }

            delete_info.ReleaseData();
        }

        m_DeferredDeleteInfos.clear();
    }
    void RenderManager::RegisterShader(const std::uint8_t* shader_data, std::size_t shader_data_size) noexcept
    {
        if (m_ShaderModules.contains(shader_data))
        {
            return;
        }

        vk::ShaderModuleCreateInfo shader_module_create_info;
        shader_module_create_info.pCode = reinterpret_cast<const std::uint32_t*>(shader_data);
        shader_module_create_info.codeSize = shader_data_size;
        m_ShaderModules.emplace(shader_data, m_Device->createShaderModuleUnique(shader_module_create_info));
    }

    void RenderManager::UnregisterShader(const std::uint8_t * shader_data) noexcept
    {
        if (auto shader_module = m_ShaderModules.find(shader_data); shader_module != m_ShaderModules.end())
        {
            PushDeferredDeleteCallback(GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue),
                [this, shader_module_ptr = shader_module->second.release()]()
            {
               m_Device->destroyShaderModule(shader_module_ptr);
            });

            m_ShaderModules.erase(shader_module);
        }
    }

    void RenderManager::SetShaderInclude(const StringView & include_name, const StringView & include_code) noexcept
    {
        m_ShaderBuilder.SetInclude(include_name, include_code);
    }

    bool RenderManager::CompileShader(const StringView & shader_code, ShaderType type,
        const StringView & file_name_for_log_output, Vector<std::uint8_t> & out_shader_data,
        const Optional<String> & entry_point) noexcept
    {
        vk::ShaderStageFlagBits vk_shader_type = vk::ShaderStageFlagBits::eFragment;
        switch (type)
        {
            case ShaderType::Vertex:
                vk_shader_type = vk::ShaderStageFlagBits::eVertex;
                break;
            case ShaderType::Mesh:
                vk_shader_type = vk::ShaderStageFlagBits::eMeshEXT;
                break;
            case ShaderType::Fragment:
                vk_shader_type = vk::ShaderStageFlagBits::eFragment;
                break;
        }

        return m_ShaderBuilder.BuildShader(vk_shader_type, file_name_for_log_output,
            shader_code, out_shader_data, entry_point);
    }

    MaybeInvalid<PSOHandle> RenderManager::RegisterPSO(const PSOCreateInfo & create_info) noexcept
    {
        return MakeCustomBlockTableHandle<PSOHandle>(m_PSOTable.AllocateHandle(
            PSO
            {
                .m_CreateInfo = create_info,
            }));
    }

    bool RenderManager::BindPSO(vk::CommandBuffer & command_buffer, OptionalPtr<const void> push_data, std::size_t push_data_size,
                                const PSODeferredSettings & deferred_settings, PSOHandle handle) noexcept
    {
        PSO * pso = m_PSOTable.ResolveHandle(handle);
        if (!pso)
        {
            return false;
        }

        PSOVariant * target_variant = nullptr;
        for (PSOVariant & variant : pso->m_Variants)
        {
            if (variant.m_DeferredSettings == deferred_settings)
            {
                target_variant = &variant;
                break;
            }
        }

        if (!target_variant)
        {
            if (target_variant = PreparePSO(deferred_settings, *pso); !target_variant)
            {
                return false;
            }
        }

        std::array descriptor_sets =
        {
            m_FrameResources[m_FrameIndex].m_BufferDescriptorSet,
            m_ImageDescriptorSet.get()
        };

        std::array<std::uint32_t, 0> dynamic_offset = {};

        command_buffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
            target_variant->m_Layout.get(), 0, descriptor_sets, dynamic_offset);

        if (push_data_size > 0 && push_data != nullptr)
        {
            command_buffer.pushConstants(target_variant->m_Layout.get(),
                vk::ShaderStageFlagBits::eAll, 0, push_data_size, push_data);
        }

        command_buffer.bindPipeline(vk::PipelineBindPoint::eGraphics, target_variant->m_Pipeline.get());
        return true;
    }

    BufferTypeId RenderManager::RegisterBufferType(
        std::uint32_t element_size, std::uint32_t aligned_element_size, std::size_t buffer_size) noexcept
    {
        BufferTypeId buffer_type_id { .m_BufferTypeIndex = static_cast<std::uint32_t>(m_BufferTypes.size()) };
        m_BufferTypes.emplace_back(
            BufferType
            {
                .m_ElementSize = element_size,
                .m_AlignedSize = aligned_element_size,
                .m_BufferSize = buffer_size,
            });

        return buffer_type_id;
    }

    BufferTypeId RenderManager::GetGlobalBufferTypeId() const noexcept
    {
        return m_GlobalBufferTypeId;
    }

    BufferTypeId RenderManager::GetIndexBufferTypeId() const noexcept
    {
        return m_IndexBufferTypeId;
    }

    MaybeInvalid<BufferDataHandle> RenderManager::WriteToBuffer(BufferTypeId buffer_type_id, void * data, std::uint32_t data_size) noexcept
    {
        auto [ptr, buffer_handle] = ReserveBufferSpace(buffer_type_id, data_size);

        if (ptr)
        {
            std::memcpy(ptr, data, data_size);
        }

        return buffer_handle;
    }

    MaybeInvalid<Pair<std::byte *, BufferDataHandle>> RenderManager::ReserveBufferSpace(
        BufferTypeId buffer_type_id, std::uint32_t buffer_size) noexcept
    {
        TransientBuffer & buffer = *m_FrameResources[m_FrameIndex].m_Buffers[buffer_type_id.m_BufferTypeIndex];
        auto [ptr, offset] = buffer.ReserveSpace(buffer_size);

        BufferDataHandle data_handle
        {
            .m_Index = offset / m_BufferTypes[buffer_type_id.m_BufferTypeIndex].m_AlignedSize,
            .m_Type = static_cast<std::uint8_t>(buffer_type_id.m_BufferTypeIndex),
        };

        return MakePair(ptr, data_handle);
    }

    void RenderManager::CreateInternalTextures() noexcept
    {
        if (!m_WhiteImage)
        {
            std::array<unsigned char, 4> white_texture_data = { 255, 255, 255, 255 };
            m_WhiteImage = CreateImageFromPixels(
                OpaqueBuffer::CreateFromStaticData(CreateByteSpan(white_texture_data)), 1, 1, ImageFormat::R8G8B8A8Unorm);
        }

        if (!m_BlackImage)
        {
            std::array<unsigned char, 4> black_texture_data = { 0, 0, 0, 255 };
            m_BlackImage = CreateImageFromPixels(
                OpaqueBuffer::CreateFromStaticData(CreateByteSpan(black_texture_data)), 1, 1, ImageFormat::R8G8B8A8Unorm);
        }
    }

    MaybeInvalid<ImageReference> RenderManager::CreateImage()
    {
        ImageBuffer * image_buffer = nullptr;
        BlockTableHandle handle = m_ImageTable.AllocateHandleAndGetPointer(&image_buffer, m_Device, m_Allocator);

        if (!handle)
        {
            FatalPrint("Failed to allocate image slot");
            return{};
        }

        ImageHandle image_handle = MakeCustomBlockTableHandle<ImageHandle>(handle);
        std::uint32_t image_index = ImageTable::GetHandleIndex(image_handle);

        image_buffer->SetDescriptorIndex(image_index);

        return ImageReference{ image_handle, image_index };
    }

    MaybeInvalid<ImageReference> RenderManager::CreateImageFromPixels(OpaqueBuffer && buffer,
        std::uint32_t width, std::uint32_t height, ImageFormat format) noexcept
    {
        ImageReference image_reference = CreateImage();
        if (!SetImagePixels(image_reference.GetHandle(), std::forward<OpaqueBuffer>(buffer), width, height, format))
        {
            return {};
        }

        return image_reference;
    }

    MaybeInvalid<ImageReference> RenderManager::CreateImageFromNativeHandle(
        std::uint64_t native_handle, std::uint32_t width, std::uint32_t height) noexcept
    {
        auto image = reinterpret_cast<VkImage>(native_handle);

        ImageBuffer * image_buffer = nullptr;
        BlockTableHandle handle = m_ImageTable.AllocateHandleAndGetPointer(&image_buffer, m_Device, m_Allocator,
            image, width, height, ImageFormat::R8G8B8A8Unorm);

        auto image_handle = MakeCustomBlockTableHandle<ImageHandle>(handle);
        std::uint32_t image_index = image_handle.m_BlockIndex * ImageTable::BlockSizeValue + image_handle.m_ElemIndex;

        image_buffer->SetDescriptorIndex(image_index);

        m_PendingDescriptorWrites.Emplace(image_handle);

        return ImageReference{ image_handle, image_index };
    }

    GPUQueueBlockGuard RenderManager::CreateBlockGuard(ImageHandle image_handle, GPUQueueType type) noexcept
    {
        if (ImageBuffer * image_buffer = m_ImageTable.ResolveHandle(image_handle))
        {
            return image_buffer->GetUsageRecord().CreateBlockGuard(type);
        }

        return {};
    }

    bool RenderManager::SetImagePixels(ImageHandle image_handle, OpaqueBuffer && buffer, std::uint32_t width,
                                       std::uint32_t height, ImageFormat format)
    {
        if (!ValidateImageTransferSize(buffer.GetDataSize(), width, height, format))
        {
            return false;
        }

        if (ImageBuffer * image_buffer = m_ImageTable.ResolveHandle(image_handle))
        {
            image_buffer->CreateImageResources(width, height, format);

            m_PendingDescriptorWrites.Emplace(image_handle);

            m_TransferManager->RequestImmediateTransfer(ImageTransferRequest{
                .m_TargetImage = image_buffer,
                .m_SrcBuffer = std::move(buffer),
                .m_DestX = 0,
                .m_DestY = 0,
                .m_SrcWidth = width,
                .m_SrcHeight = height,
            });

            return true;
        }
        return false;
    }

    bool RenderManager::SetImagePixelsAsync(ImageHandle image_handle, GPUQueueBlockGuard && block_guard,
        OpaqueBuffer &&buffer, std::uint32_t width, std::uint32_t height, ImageFormat format)
    {
        if (!ValidateImageTransferSize(buffer.GetDataSize(), width, height, format))
        {
            return false;
        }

        if (ImageBuffer * image_buffer = m_ImageTable.ResolveHandle(image_handle))
        {
            image_buffer->CreateImageResources(width, height, format);

            m_PendingDescriptorWrites.Emplace(image_handle);

            m_TransferManager->RequestAsyncTransfer(
                std::move(block_guard),
                ImageTransferRequest
                {
                    .m_TargetImage = image_buffer,
                    .m_SrcBuffer = std::move(buffer),
                    .m_DestX = 0,
                    .m_DestY = 0,
                    .m_SrcWidth = width,
                    .m_SrcHeight = height,
                });

            return true;
        }
        return false;
    }

    MaybeInvalid<StaticBufferReference> RenderManager::CreateStaticBuffer(
        std::uint64_t buffer_size, StaticBufferType buffer_type) noexcept
    {
        contract_assert(buffer_size > 0 && "Static buffers must have a non-zero size");

        StaticBuffer * static_buffer = nullptr;
        BlockTableHandle handle = m_StaticBufferTable.AllocateHandleAndGetPointer(
            &static_buffer, m_Device, m_Allocator, buffer_size, buffer_type);

        if (!handle)
        {
            FatalPrint("Failed to allocate static buffer slot");
        }

        return StaticBufferReference{ MakeCustomBlockTableHandle<StaticBufferHandle>(handle) };
    }

    MaybeInvalid<StaticBufferReference> RenderManager::CreateStaticBufferFromData(
        OpaqueBuffer && data, StaticBufferType buffer_type) noexcept
    {
        StaticBufferReference buffer_reference = CreateStaticBuffer(data.GetDataSize(), buffer_type);
        if (!SetStaticBufferData(buffer_reference.GetHandle(), std::move(data)))
        {
            return {};
        }

        return buffer_reference;
    }

    MaybeInvalid<StaticBufferReference> RenderManager::CreateStaticBufferFromDataAsync(
        OpaqueBuffer && data, StaticBufferType buffer_type) noexcept
    {
        StaticBufferReference buffer_reference = CreateStaticBuffer(data.GetDataSize(), buffer_type);
        GPUQueueBlockGuard block_guard = CreateBlockGuard(buffer_reference.GetHandle(), GPUQueueType::Graphics);
        if (!SetStaticBufferDataAsync(buffer_reference.GetHandle(), std::move(block_guard), std::move(data)))
        {
            return {};
        }

        return buffer_reference;
    }

    GPUQueueBlockGuard RenderManager::CreateBlockGuard(StaticBufferHandle buffer_handle, GPUQueueType type) noexcept
    {
        if (StaticBuffer * static_buffer = m_StaticBufferTable.ResolveHandle(buffer_handle))
        {
            return static_buffer->GetUsageRecord().CreateBlockGuard(type);
        }

        return {};
    }

    bool RenderManager::SetStaticBufferData(StaticBufferHandle buffer_handle, OpaqueBuffer && data) noexcept
    {
        if (StaticBuffer * static_buffer = m_StaticBufferTable.ResolveHandle(buffer_handle))
        {
            const std::uint64_t data_size = data.GetDataSize();
            const bool size_fits = data_size > 0 && data_size <= static_buffer->GetBufferSize();
            contract_assert(size_fits && "Static buffer data does not fit in the buffer");
            if (!size_fits)
            {
                return false;
            }

            m_TransferManager->RequestImmediateTransfer(BufferTransferRequest{
                .m_TargetBuffer = static_buffer,
                .m_SrcBuffer = std::move(data),
                .m_DestBufferOffset = 0,
                .m_Size = data_size,
            });

            return true;
        }
        return false;
    }

    bool RenderManager::SetStaticBufferDataAsync(StaticBufferHandle buffer_handle,
        GPUQueueBlockGuard && block_guard, OpaqueBuffer && data) noexcept
    {
        if (StaticBuffer * static_buffer = m_StaticBufferTable.ResolveHandle(buffer_handle))
        {
            const std::uint64_t data_size = data.GetDataSize();
            const bool size_fits = data_size > 0 && data_size <= static_buffer->GetBufferSize();
            contract_assert(size_fits && "Static buffer data does not fit in the buffer");
            if (!size_fits)
            {
                return false;
            }

            m_TransferManager->RequestAsyncTransfer(
                std::move(block_guard),
                BufferTransferRequest
                {
                    .m_TargetBuffer = static_buffer,
                    .m_SrcBuffer = std::move(data),
                    .m_DestBufferOffset = 0,
                    .m_Size = data_size,
                });

            return true;
        }
        return false;
    }

    void RenderManager::RetireStaticBuffer(StaticBufferHandle handle) noexcept
    {
        if (!m_StaticBufferTable.UniquifyHandle(handle))
        {
            return;
        }

        const std::scoped_lock lock(m_StaticBufferDestroyMutex);
        m_StaticBufferDestroyQueue.emplace_back(handle);
    }

    bool RenderManager::IsStaticBufferLoaded(StaticBufferHandle handle) const noexcept
    {
        if (const StaticBuffer * static_buffer = m_StaticBufferTable.ResolveHandle(handle))
        {
            return !static_buffer->GetUsageRecord().IsAnyQueueBlocked();
        }
        return false;
    }

    TransferManager & RenderManager::GetTransferManager() noexcept
    {
        return *m_TransferManager.get();
    }

    void RenderManager::FinalizeDeferredImageLoad() noexcept
    {
        GetImageGenerationReadyGate().Trigger();
        DeferredImageLoadInternal::Finalize();
        if (g_FontManager)
        {
            g_FontManager->FinalizeDeferredFontLoads();
        }
    }

    void RenderManager::RetireImage(ImageHandle handle) noexcept
    {
        if (!m_ImageTable.UniquifyHandle(handle))
        {
            // The handle is already invalid
            return;
        }

        const std::scoped_lock lock(m_ImageDestroyMutex);
        m_ImageDestroyQueue.emplace_back(handle);
    }

    Optional<ImageSize> RenderManager::GetImageSize(ImageHandle handle) const noexcept
    {
        if (const ImageBuffer * image = m_ImageTable.ResolveHandle(handle))
        {
            return image->GetImageSize();
        }
        return {};
    }

    bool RenderManager::ValidateImageTransferSize(std::uint64_t data_size, std::uint32_t width, std::uint32_t height,
        ImageFormat format) const noexcept
    {
        const bool size_matches = (data_size == width * height * GetBytesPerPixel(format));
        contract_assert(size_matches && "Image buffer not providing the correct number of bytes");
        if (!size_matches)
        {
            return false;
        }
        return true;
    }

    void RenderManager::SetImageSize(ImageHandle handle, ImageSize new_size) noexcept
    {
        if (ImageBuffer * image = m_ImageTable.ResolveHandle(handle))
        {
            image->SetImageSize(new_size);
        }
    }

    bool RenderManager::IsImageLoaded(ImageHandle handle) const noexcept
    {
        if (const ImageBuffer * image = m_ImageTable.ResolveHandle(handle))
        {
            if (image->GetUsageRecord().IsAnyQueueBlocked())
            {
                return false;
            }

            return true;
        }
        return false;
    }

    bool RenderManager::HasImageLoadFailed(ImageHandle handle) const noexcept
    {
        if (const ImageBuffer * image = m_ImageTable.ResolveHandle(handle))
        {
            if (image->HasImageFailedLoad())
            {
                return true;
            }
        }
        return false;
    }

    void RenderManager::SetImageLoadingFailed(ImageHandle handle) noexcept
    {
        if (ImageBuffer * image = m_ImageTable.ResolveHandle(handle))
        {
            image->SetImageLoadingFailed();
            m_PendingDescriptorWrites.Emplace(handle);
        }
    }

    void RenderManager::RegisterRenderGlobals()
    {
        m_GlobalBufferTypeId = RegisterShaderBufferStruct<GlobalData>(1);
        m_IndexBufferTypeId = RegisterShaderBufferStruct<IndexData>(128 * 1024);
    }

    void RenderManager::InitImageGenerationReadyGate() noexcept
    {
        contract_assert(g_ImageGenerationReadyGate == nullptr);
        g_ImageGenerationReadyGate = new CoroGate;
    }

    void RenderManager::CleanupImageGenerationReadyGate() noexcept
    {
        contract_assert(g_ImageGenerationReadyGate != nullptr);
        delete g_ImageGenerationReadyGate;
        g_ImageGenerationReadyGate = nullptr;
    }

    CoroGate & RenderManager::GetImageGenerationReadyGate() noexcept
    {
        contract_assert(g_ImageGenerationReadyGate != nullptr);
        return *g_ImageGenerationReadyGate;
    }

    bool RenderManager::CreateSwapChainResources(WindowResource & resource) noexcept
    {
        try
        {
            VerbosePrint(LogType::RenderManager, "Creating swap chain {} {}...", resource.m_RequestedExtent.width, resource.m_RequestedExtent.height);

            PushDeferredPresentDeleteObjectList(resource.m_PresentTracker, resource.m_SwapChainImageViews);
            PushDeferredPresentDeleteObjectList(resource.m_PresentTracker, resource.m_SwapChainImages);

            vk::SurfaceCapabilitiesKHR surface_caps;
            if (vk::Result result = m_PhysicalDevice.getSurfaceCapabilitiesKHR(resource.m_VkSurface.get(), &surface_caps); result != vk::Result::eSuccess)
            {
                FatalPrint("Failed to get surface capabilities: {}", vk::to_string(result));
                return false;
            }

            Vector<vk::SurfaceFormatKHR> surface_formats = m_PhysicalDevice.getSurfaceFormatsKHR(resource.m_VkSurface.get());
            if (surface_formats.empty())
            {
                FatalPrint("Failed to get surface formats");
                return false;
            }

            Optional<vk::SurfaceFormatKHR> chosen_surface_format;
            for (vk::SurfaceFormatKHR & surface_format : surface_formats)
            {
                if (surface_format.format == vk::Format::eB8G8R8A8Srgb && surface_format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear)
                {
                    chosen_surface_format = surface_format;
                    break;
                }
            }

            if (!chosen_surface_format.has_value())
            {
                chosen_surface_format = surface_formats.front();
            }

            resource.m_SwapChainFormat = chosen_surface_format.value().format;

            vk::SwapchainCreateInfoKHR swap_chain_create_info;

            swap_chain_create_info.surface = resource.m_VkSurface.get();
            swap_chain_create_info.minImageCount = surface_caps.minImageCount;
            swap_chain_create_info.imageFormat = chosen_surface_format->format;
            swap_chain_create_info.imageColorSpace = chosen_surface_format->colorSpace;
            swap_chain_create_info.imageExtent = resource.m_RequestedExtent;
            swap_chain_create_info.imageArrayLayers = 1;
            swap_chain_create_info.imageUsage = vk::ImageUsageFlagBits::eColorAttachment;
            swap_chain_create_info.imageSharingMode = vk::SharingMode::eExclusive;
            swap_chain_create_info.queueFamilyIndexCount = 0;
            swap_chain_create_info.pQueueFamilyIndices = nullptr;
            swap_chain_create_info.presentMode = vk::PresentModeKHR::eFifo;
            swap_chain_create_info.preTransform = surface_caps.currentTransform;
            swap_chain_create_info.compositeAlpha = resource.m_AlphaBackground ?
                vk::CompositeAlphaFlagBitsKHR::ePreMultiplied : vk::CompositeAlphaFlagBitsKHR::eOpaque;
            swap_chain_create_info.clipped = true;
            swap_chain_create_info.oldSwapchain = resource.m_SwapChain ? resource.m_SwapChain.get() : VK_NULL_HANDLE;

            if (resource.m_SwapChain)
            {
                PushDeferredPresentDeleteObject(resource.m_PresentTracker, std::move(resource.m_SwapChain));
            }

            resource.m_SwapChain = m_Device->createSwapchainKHRUnique(swap_chain_create_info);
            resource.m_SwapChainImages = m_Device->getSwapchainImagesKHR(resource.m_SwapChain.get());

            resource.m_SwapChainExtent = resource.m_RequestedExtent;

            for (const vk::Image & image : resource.m_SwapChainImages)
            {
                vk::ImageViewCreateInfo image_view_create_info;
                image_view_create_info.image = image;
                image_view_create_info.viewType = vk::ImageViewType::e2D;
                image_view_create_info.format = resource.m_SwapChainFormat;
                image_view_create_info.components.r = vk::ComponentSwizzle::eIdentity;
                image_view_create_info.components.g = vk::ComponentSwizzle::eIdentity;
                image_view_create_info.components.b = vk::ComponentSwizzle::eIdentity;
                image_view_create_info.components.a = vk::ComponentSwizzle::eIdentity;
                image_view_create_info.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
                image_view_create_info.subresourceRange.baseMipLevel = 0;
                image_view_create_info.subresourceRange.levelCount = 1;
                image_view_create_info.subresourceRange.baseArrayLayer = 0;
                image_view_create_info.subresourceRange.layerCount = 1;

                resource.m_SwapChainImageViews.emplace_back(m_Device->createImageViewUnique(image_view_create_info));
            }

            return true;
        }
        catch (const vk::SystemError & e)
        {
            FatalPrint("Failed to create swapchain resources: {}", e.what());
            return false;
        }
        catch (...)
        {
            FatalPrint("Failed to create swapchain resources: unknown error");
            return false;
        }
    }

    OptionalPtr<vk::UniqueShaderModule> RenderManager::FindShaderModule(const std::uint8_t * shader_data) noexcept
    {
        auto itr = m_ShaderModules.find(shader_data);
        if (itr != m_ShaderModules.end())
        {
            return &itr->second;
        }

        return nullptr;
    }

    bool RenderManager::UpdateBufferDescriptorSetInfo() noexcept
    {
        if (m_BufferDescriptorSetId == m_BufferTypes.size())
        {
            return true;
        }

        for (FrameResource & frame_resource : m_FrameResources)
        {
            while (frame_resource.m_Buffers.size() < m_BufferTypes.size())
            {
                try
                {
                    std::size_t index = frame_resource.m_Buffers.size();
                    frame_resource.m_Buffers.emplace_back(
                        MakeUnique<TransientBuffer>(m_Device, m_Allocator, m_BufferTypes[index].m_BufferSize));
                }
                catch (vk::SystemError& err)
                {
                    FatalPrint("Failed to create buffer: {}", err.what());
                    return false;
                }
                catch (...)
                {
                    FatalPrint("Failed to create buffer: unknown exception");
                    return false;
                }
            }
        }

        try
        {
            if (m_BufferDescriptorPool.get())
            {
                PushDeferredDeleteCallback(GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue),
                    [this, buffer_pool = m_BufferDescriptorPool.release()]() mutable
                {
                    m_Device->destroyDescriptorPool(buffer_pool);
                });
            }

            if (m_BufferDescriptorSetLayout.get())
            {
                PushDeferredDeleteCallback(GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue),
                    [this, buffer_set_layout = m_BufferDescriptorSetLayout.release()]() mutable
                {
                    m_Device->destroyDescriptorSetLayout(buffer_set_layout);
                });
            }

            for (FrameResource & resource : m_FrameResources)
            {
                resource.m_BufferDescriptorSet = VK_NULL_HANDLE;
            }

            Vector<vk::DescriptorSetLayoutBinding> buffer_set_bindings;
            std::uint32_t buffer_set_binding_index = 0;
            for ([[maybe_unused]] const BufferType & buffer_type : m_BufferTypes)
            {
                buffer_set_bindings.emplace_back(
                    buffer_set_binding_index, vk::DescriptorType::eStorageBuffer, 1,
                    vk::ShaderStageFlagBits::eAll);

                buffer_set_binding_index++;
            }

            vk::DescriptorSetLayoutCreateInfo buffer_set_layout_create_info;
            buffer_set_layout_create_info.setBindings(buffer_set_bindings);
            m_BufferDescriptorSetLayout = m_Device->createDescriptorSetLayoutUnique(buffer_set_layout_create_info);

            std::array descriptor_pool_sizes =
            {
                vk::DescriptorPoolSize(vk::DescriptorType::eStorageBuffer,
                    m_BufferTypes.size() * FrameResourceCount)
            };

            vk::DescriptorPoolCreateInfo descriptor_pool_create_info;
            descriptor_pool_create_info.maxSets = FrameResourceCount;
            descriptor_pool_create_info.setPoolSizes(descriptor_pool_sizes);

            m_BufferDescriptorPool = m_Device->createDescriptorPoolUnique(descriptor_pool_create_info);

            std::array descriptor_set_layouts =
            {
                m_BufferDescriptorSetLayout.get(),
            };

            vk::DescriptorSetAllocateInfo descriptor_set_allocate_info;
            descriptor_set_allocate_info.descriptorPool = m_BufferDescriptorPool.get();
            descriptor_set_allocate_info.setSetLayouts(descriptor_set_layouts);

            for (FrameResource & resource : m_FrameResources)
            {
                auto descriptor_sets = m_Device->allocateDescriptorSets(
                    descriptor_set_allocate_info);

                resource.m_BufferDescriptorSet = descriptor_sets.front();

                Vector<vk::WriteDescriptorSet> write_descriptor_sets;
                write_descriptor_sets.reserve(resource.m_Buffers.size());

                Vector<vk::DescriptorBufferInfo> descriptor_buffer_infos;
                descriptor_buffer_infos.reserve(resource.m_Buffers.size());

                int binding_index = 0;
                for (UniquePtr<TransientBuffer> & buffer : resource.m_Buffers)
                {
                    descriptor_buffer_infos.emplace_back(buffer->GetBuffer(), 0, buffer->GetAllocationSize());

                    vk::WriteDescriptorSet & write_descriptor_set = write_descriptor_sets.emplace_back();
                    write_descriptor_set.descriptorType = vk::DescriptorType::eStorageBuffer;
                    write_descriptor_set.dstSet = resource.m_BufferDescriptorSet;
                    write_descriptor_set.dstBinding = binding_index;
                    write_descriptor_set.dstArrayElement = 0;
                    write_descriptor_set.descriptorCount = 1;
                    write_descriptor_set.pBufferInfo = &descriptor_buffer_infos.back();

                    binding_index++;
                }

                m_Device->updateDescriptorSets(
                    write_descriptor_sets.size(), write_descriptor_sets.data(),
                    0, nullptr);
            }

            m_BufferDescriptorSetId = m_BufferTypes.size();
            return true;
        }
        catch (const vk::SystemError & e)
        {
            FatalPrint("Failed to create buffer descriptor layout: {}", e.what());
        }
        catch (...)
        {
            FatalPrint("Failed to create buffer descriptor layout: unknown error");
        }

        return false;
    }

    OptionalPtr<PSOVariant> RenderManager::PreparePSO(const PSODeferredSettings & deferred_settings, PSO & pso) noexcept
    {
        vk::UniqueShaderModule* vertex_shader_module = FindShaderModule(pso.m_CreateInfo.m_VertexShader.data());
        vk::UniqueShaderModule* mesh_shader_module = FindShaderModule(pso.m_CreateInfo.m_MeshShader.data());
        vk::UniqueShaderModule* fragment_shader_module = FindShaderModule(pso.m_CreateInfo.m_FragmentShader.data());

        try
        {
            vk::SpecializationInfo specialization_info;
            Vector<vk::SpecializationMapEntry> specialization_entries;
            Vector<float> specialization_constants;

            auto SetupFeatureConstants = [&](vk::PipelineShaderStageCreateInfo& create_info, Span<const std::uint8_t>& shader_code)
            {
                if (!pso.m_CreateInfo.m_FeatureConstants.empty())
                {
                    static Map<const std::uint8_t*, Vector<ShaderSpecializationConstantInfo>> shader_specialization_constant_lookup;
                    auto shader_specialization_lookup_itr = shader_specialization_constant_lookup.find(shader_code.data());

                    if (shader_specialization_lookup_itr == shader_specialization_constant_lookup.end())
                    {
                        shader_specialization_lookup_itr =
                            shader_specialization_constant_lookup.emplace(MakePair(shader_code.data(), Vector<ShaderSpecializationConstantInfo>{})).first;
                        ShaderBuilder::GetSpecializationConstantInfo(shader_code, shader_specialization_lookup_itr->second);
                    }

                    specialization_entries.clear();

                    create_info.pSpecializationInfo = &specialization_info;
                    for (const ShaderSpecializationConstantInfo& spec_entry : shader_specialization_lookup_itr->second)
                    {
                        if (auto feature_constant_itr = pso.m_CreateInfo.m_FeatureConstants.find(spec_entry.m_Name);
                            feature_constant_itr != pso.m_CreateInfo.m_FeatureConstants.end())
                        {
                            contract_assert(spec_entry.m_ConstantSize == sizeof(float));
                            specialization_entries.emplace_back(vk::SpecializationMapEntry(spec_entry.m_ConstantId, specialization_constants.size() * sizeof(float), spec_entry.m_ConstantSize));
                            specialization_constants.push_back(feature_constant_itr->second);
                        }
                    }

                    specialization_info.pMapEntries = specialization_entries.data();
                    specialization_info.mapEntryCount = specialization_entries.size();
                    specialization_info.pData = specialization_constants.data();
                    specialization_info.dataSize = specialization_constants.size() * sizeof(float);
                }
            };

            // create the layout
            std::array descriptor_set_layouts =
            {
                m_BufferDescriptorSetLayout.get(),
                m_ImageDescriptorSetLayout.get(),
            };

            std::array push_constant_ranges =
            {
                vk::PushConstantRange(vk::ShaderStageFlagBits::eAll, 0, pso.m_CreateInfo.m_PushConstantsSize),
            };

            vk::PipelineLayoutCreateInfo layout_create_info;

            if (pso.m_CreateInfo.m_PushConstantsSize > 0)
            {
                layout_create_info.setPushConstantRanges(push_constant_ranges);
            }

            layout_create_info.setSetLayouts(descriptor_set_layouts);
            vk::UniquePipelineLayout layout = m_Device->createPipelineLayoutUnique(layout_create_info, nullptr);

            // set up shaders
            vk::PipelineShaderStageCreateInfo vertex_shader_stage_create_info;
            if (vertex_shader_module)
            {
                vertex_shader_stage_create_info.stage = vk::ShaderStageFlagBits::eVertex;
                vertex_shader_stage_create_info.module = vertex_shader_module->get();
                vertex_shader_stage_create_info.pName = pso.m_CreateInfo.m_VertexShaderEntryPoint.data();

                SetupFeatureConstants(vertex_shader_stage_create_info, pso.m_CreateInfo.m_VertexShader);
            }
            else if (mesh_shader_module)
            {
                vertex_shader_stage_create_info.stage = vk::ShaderStageFlagBits::eMeshEXT;
                vertex_shader_stage_create_info.module = mesh_shader_module->get();
                vertex_shader_stage_create_info.pName = pso.m_CreateInfo.m_MeshShaderEntryPoint.data();

                SetupFeatureConstants(vertex_shader_stage_create_info, pso.m_CreateInfo.m_MeshShader);
            }
            else
            {
                FatalPrint("Failed to create PSO - no vertex or mesh shader specified");
                return nullptr;
            }

            vk::PipelineShaderStageCreateInfo fragment_shader_stage_create_info;
            if (fragment_shader_module)
            {
                fragment_shader_stage_create_info.stage = vk::ShaderStageFlagBits::eFragment;
                fragment_shader_stage_create_info.module = fragment_shader_module->get();
                fragment_shader_stage_create_info.pName = pso.m_CreateInfo.m_FragmentShaderEntryPoint.data();

                SetupFeatureConstants(vertex_shader_stage_create_info, pso.m_CreateInfo.m_FragmentShader);
            }
            else
            {
                FatalPrint("Failed to create PSO - no fragment shader specified");
                return nullptr;
            }

            // set up dynamic state
            vk::PipelineDynamicStateCreateInfo dynamic_state_create_info;

            std::array dynamic_states =
            {
                vk::DynamicState::eViewport,
                vk::DynamicState::eScissor,
            };

            dynamic_state_create_info.setDynamicStates(dynamic_states);

            // set up vertex inpus
            vk::PipelineVertexInputStateCreateInfo vertex_input_state_create_info;

            vk::PipelineInputAssemblyStateCreateInfo input_assembly_state_create_info;
            input_assembly_state_create_info.topology = vk::PrimitiveTopology::eTriangleList;

            // set up viewport
            vk::PipelineViewportStateCreateInfo viewport_state_create_info;
            viewport_state_create_info.viewportCount = 1;
            viewport_state_create_info.scissorCount = 1;

            // set up raster info
            vk::PipelineRasterizationStateCreateInfo rasterization_state_create_info;
            rasterization_state_create_info.depthClampEnable = false;
            rasterization_state_create_info.rasterizerDiscardEnable = false;
            rasterization_state_create_info.polygonMode = vk::PolygonMode::eFill;
            rasterization_state_create_info.lineWidth = 1.0f;
            rasterization_state_create_info.cullMode = vk::CullModeFlagBits::eNone;
            rasterization_state_create_info.frontFace = vk::FrontFace::eClockwise;
            rasterization_state_create_info.depthBiasEnable = false;
            rasterization_state_create_info.depthBiasConstantFactor = 0.0f;
            rasterization_state_create_info.depthBiasClamp = 0.0f;
            rasterization_state_create_info.depthBiasSlopeFactor = 0.0f;

            vk::PipelineMultisampleStateCreateInfo multisample_state_create_info;
            multisample_state_create_info.sampleShadingEnable = false;

            // set up blend state
            std::array color_blend_attachment_states =
            {
                vk::PipelineColorBlendAttachmentState(
                    true,
                    vk::BlendFactor::eSrcAlpha,
                    vk::BlendFactor::eOneMinusSrcAlpha,
                    vk::BlendOp::eAdd,
                    vk::BlendFactor::eSrcAlpha,
                    vk::BlendFactor::eDstAlpha,
                    vk::BlendOp::eAdd,
                    vk::FlagTraits<vk::ColorComponentFlagBits>::allFlags
                )
            };

            vk::PipelineColorBlendStateCreateInfo color_blend_state_create_info;
            color_blend_state_create_info.logicOpEnable = false;
            color_blend_state_create_info.logicOp = vk::LogicOp::eCopy;
            color_blend_state_create_info.setAttachments(color_blend_attachment_states);

            // set up attachments
            std::array color_attachment_formats =
            {
                deferred_settings.m_SurfaceFormat
            };

            vk::PipelineRenderingCreateInfoKHR rendering_create_info;
            rendering_create_info.setColorAttachmentFormats(color_attachment_formats);

            // set up graphics pipeline
            std::array stages =
            {
                vertex_shader_stage_create_info,
                fragment_shader_stage_create_info,
            };

            vk::GraphicsPipelineCreateInfo pipeline_create_info;
            pipeline_create_info.pNext = &rendering_create_info;
            pipeline_create_info.setStages(stages);
            pipeline_create_info.pVertexInputState = &vertex_input_state_create_info;
            pipeline_create_info.pInputAssemblyState = &input_assembly_state_create_info;
            pipeline_create_info.pViewportState = &viewport_state_create_info;
            pipeline_create_info.pRasterizationState = &rasterization_state_create_info;
            pipeline_create_info.pMultisampleState = &multisample_state_create_info;
            pipeline_create_info.pColorBlendState = &color_blend_state_create_info;
            pipeline_create_info.pDepthStencilState = nullptr;
            pipeline_create_info.pDynamicState = &dynamic_state_create_info;
            pipeline_create_info.layout = layout.get();
            pipeline_create_info.renderPass = nullptr;
            pipeline_create_info.subpass = 0;
            pipeline_create_info.basePipelineHandle = nullptr;
            pipeline_create_info.basePipelineIndex = -1;
            auto pipeline_result = m_Device->createGraphicsPipelineUnique(nullptr, pipeline_create_info);

            if (pipeline_result.result != vk::Result::eSuccess)
            {
                FatalPrint("Failed to create PSO: {}", vk::to_string(pipeline_result.result));
                return nullptr;
            }

            PSOVariant variant;

            variant.m_DeferredSettings = deferred_settings;
            variant.m_Layout = std::move(layout);
            variant.m_Pipeline = std::move(pipeline_result.value);

            auto & result = pso.m_Variants.emplace_back(std::move(variant));
            return &result;
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to create PSO: {}", err.what());
        }
        catch (...)
        {
            FatalPrint("Failed to create PSO");
        }

        return nullptr;
    }

    bool RenderManager::PrepareCommandBufferForPresent(const WindowResource & resource) noexcept
    {
        try
        {
            const vk::UniqueCommandBuffer & command_buffer = resource.m_CommandBuffers[resource.m_FrameIndex];

            command_buffer->reset();

            vk::CommandBufferBeginInfo begin_info;
            command_buffer->begin(begin_info);

            vk::ImageSubresourceRange subresource_range;
            subresource_range.aspectMask = vk::ImageAspectFlagBits::eColor;
            subresource_range.baseMipLevel = 0;
            subresource_range.levelCount = 1;
            subresource_range.baseArrayLayer = 0;
            subresource_range.layerCount = 1;

            vk::ImageMemoryBarrier barrier;
            barrier.dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;
            barrier.oldLayout = vk::ImageLayout::eUndefined;
            barrier.newLayout = vk::ImageLayout::eColorAttachmentOptimal;
            barrier.image = resource.m_SwapChainImages[resource.m_SwapChainImageIndex];
            barrier.setSubresourceRange(subresource_range);

            command_buffer->pipelineBarrier(
                vk::PipelineStageFlagBits::eColorAttachmentOutput,
                vk::PipelineStageFlagBits::eColorAttachmentOutput,
                {},
                0, nullptr,
                0, nullptr,
                1, &barrier);

            std::array color_attachments =
            {
                vk::RenderingAttachmentInfoKHR
                (
                    resource.m_SwapChainImageViews[resource.m_SwapChainImageIndex].get(),
                    vk::ImageLayout::eAttachmentOptimalKHR,
                    vk::ResolveModeFlagBits::eNone,
                    {},
                    {},
                    vk::AttachmentLoadOp::eClear,
                    vk::AttachmentStoreOp::eStore,
                    vk::ClearColorValue(0.0f, 0.0f, 0.0f, 0.0f)
                )
            };

            vk::Rect2D render_area(vk::Offset2D(), resource.m_SwapChainExtent);

            vk::RenderingInfoKHR rendering_info;
            rendering_info.renderArea = render_area;
            rendering_info.layerCount = 1;
            rendering_info.setColorAttachments(color_attachments);

            command_buffer->beginRendering(rendering_info);

            vk::Viewport viewport(0, 0,
                resource.m_SwapChainExtent.width, resource.m_SwapChainExtent.height, 0.0f, 1.0f);
            command_buffer->setViewport(0, 1, &viewport);

            command_buffer->setScissor(0, 1, &render_area);
            return true;
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to prepare command buffer: {}", err.what());
        }
        catch (...)
        {
            FatalPrint("Failed to prepare command buffer: unknown exception");
        }

        return false;
    }

    bool RenderManager::CompleteCommandBufferForPresent(const WindowResource & resource) noexcept
    {
        try
        {
            const vk::UniqueCommandBuffer & command_buffer = resource.m_CommandBuffers[resource.m_FrameIndex];
            command_buffer->endRendering();

            vk::ImageSubresourceRange subresource_range;
            subresource_range.aspectMask = vk::ImageAspectFlagBits::eColor;
            subresource_range.baseMipLevel = 0;
            subresource_range.levelCount = 1;
            subresource_range.baseArrayLayer = 0;
            subresource_range.layerCount = 1;

            vk::ImageMemoryBarrier barrier;
            barrier.srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;
            barrier.dstAccessMask = {};
            barrier.oldLayout = vk::ImageLayout::eColorAttachmentOptimal;
            barrier.newLayout = vk::ImageLayout::ePresentSrcKHR;
            barrier.image = resource.m_SwapChainImages[resource.m_SwapChainImageIndex];
            barrier.setSubresourceRange(subresource_range);

            command_buffer->pipelineBarrier(
                vk::PipelineStageFlagBits::eColorAttachmentOutput,
                vk::PipelineStageFlagBits::eColorAttachmentOutput,
                {},
                0, nullptr,
                0, nullptr,
                1, &barrier);

            command_buffer->end();
            return true;
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to complete command buffer: {}", err.what());
        }
        catch (...)
        {
            FatalPrint("Failed to complete command buffer: unknown exception");
        }

        return false;
    }

    bool RenderManager::PresentWindow(WindowResource & resource) noexcept
    {
        try
        {
            std::array render_finish_semaphores =
            {
                resource.m_RenderFinishedSemaphores[resource.m_PresentTracker->GetNextPresentSlotIndex()].get()
            };

            std::array swap_chains = { resource.m_SwapChain.get() };
            std::array image_indices = { resource.m_SwapChainImageIndex };

            vk::PresentInfoKHR present_info;
            present_info.setWaitSemaphores(render_finish_semaphores);
            present_info.setSwapchains(swap_chains);
            present_info.setImageIndices(image_indices);

            vk::Fence present_fence = resource.m_PresentTracker->BeginPresent(m_Device.get());
            vk::SwapchainPresentFenceInfoKHR fence_info;
            std::array fences = { present_fence };
            fence_info.setFences(fences);
            present_info.setPNext(&fence_info);

            vk::Result result = m_GraphicsQueue.presentKHR(&present_info);

            if (result != vk::Result::eSuccess)
            {
                if (result == vk::Result::eSuboptimalKHR)
                {
                    VerbosePrint(LogType::RenderManager, "Present returned suboptimal");
                }
                else if (result == vk::Result::eErrorOutOfDateKHR)
                {
                    resource.m_PresentTracker->HandlePresentFailure(m_Device.get(), m_GraphicsQueue);
                    resource.m_WantsNewSwapChain = true;
                }
                else
                {
                    resource.m_PresentTracker->HandlePresentFailure(m_Device.get(), m_GraphicsQueue);
                    FatalPrint("Failed to preset command buffer submission: {}", vk::to_string(result));
                    return false;
                }
            }

            return true;
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to submit command buffer: {}", err.what());
        }
        catch (...)
        {
            FatalPrint("Failed to submit command buffer: unknown exception");
        }
        return false;
    }

    void RenderManager::ProcessPendingImageDescriptors() noexcept
    {
        Vector<ImageHandle> image_handles = m_PendingDescriptorWrites.Drain();
        if (image_handles.empty())
        {
            return;
        }

        const ImageBuffer * fallback_image = m_ImageTable.ResolveHandle(m_WhiteImage.GetHandle());
        contract_assert(fallback_image != nullptr && fallback_image->GetImageView());

        Vector<vk::DescriptorImageInfo> image_infos;
        image_infos.reserve(image_handles.size());
        Vector<vk::WriteDescriptorSet> write_sets;
        write_sets.reserve(image_handles.size());

        for (auto image_handle : image_handles)
        {
            if (const ImageBuffer * image_buffer = m_ImageTable.ResolveHandle(image_handle))
            {
                const ImageBuffer * source_image = image_buffer->GetImageView() ? image_buffer : fallback_image;

                vk::DescriptorImageInfo & image_info = image_infos.emplace_back();
                image_info.setImageLayout(vk::ImageLayout::eShaderReadOnlyOptimal);
                image_info.setImageView(source_image->GetImageView());
                image_info.setSampler(source_image->GetSampler());

                vk::WriteDescriptorSet & write_set = write_sets.emplace_back();
                write_set.setDstSet(m_ImageDescriptorSet.get());
                write_set.setDstBinding(0);
                write_set.setDstArrayElement(ImageTable::GetHandleIndex(image_handle));
                write_set.setDescriptorType(vk::DescriptorType::eCombinedImageSampler);
                write_set.setDescriptorCount(1);
                write_set.setPImageInfo(&image_info);
            }
        }

        m_Device->updateDescriptorSets(write_sets, {});
    }

    void RenderManager::ProcessImageRetireRequests() noexcept
    {
        std::erase_if(m_BlockedImageDestroys, [&](const ImageHandle & handle)
        {
            ImageBuffer * image = m_ImageTable.ResolveHandle(handle);
            if (image)
            {
                if (!image->GetUsageRecord().IsAnyQueueBlocked())
                {
                    GPUTimePoint release_time_point =
                        image->GetUsageRecord().Snapshot().Max(GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue));
                    PushDeferredDeleteCallback(release_time_point, [this, handle]
                    {
                        m_ImageTable.ReleaseHandle(handle);
                    });
                    return true;
                }
            }
            else
            {
                return true;
            }

            return false;
        });

        const std::scoped_lock lock(m_ImageDestroyMutex);
        for (const ImageHandle & handle : m_ImageDestroyQueue)
        {
            ImageBuffer * image = m_ImageTable.ResolveHandle(handle);
            if (image)
            {
                if (!image->GetUsageRecord().IsAnyQueueBlocked())
                {
                    GPUTimePoint release_time_point =
                        image->GetUsageRecord().Snapshot().Max(GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue));
                    PushDeferredDeleteCallback(release_time_point, [this, handle]
                    {
                        m_ImageTable.ReleaseHandle(handle);
                    });
                }
                else
                {
                    m_BlockedImageDestroys.emplace_back(handle);
                }
            }
        }

        m_ImageDestroyQueue.clear();
    }

    void RenderManager::ProcessDeferredDeletes(const GPUTimePoint & time_point) noexcept
    {
        try
        {
            // Do any queued deletes
            std::erase_if(m_DeferredDeleteInfos,
                [&](DeferredDeleteInfo & delete_info)
                {
                    try
                    {
                        if (!delete_info.m_TimelineValues.IsReadyToRelease(time_point))
                        {
                            return false;
                        }

                        if (PresentTracker * tracker = delete_info.m_PresentTracker.get())
                        {
                            tracker->Update(m_Device.get(), GPendingFrameTimelineValue);
                            if (delete_info.m_FreePresentId > tracker->GetCompletePresentId())
                            {
                                return false;
                            }
                        }

                        if (std::holds_alternative<Function<void()>>(delete_info.m_Data))
                        {
                            auto & func = std::get<Function<void()>>(delete_info.m_Data);
                            func();
                        }

                        delete_info.ReleaseData();
                        return true;
                    }
                    catch (...)
                    {
                        delete_info.ReleaseData();
                        return true;
                    }
                });
        }
        catch (vk::SystemError& err)
        {
            FatalPrint("Failed to process deferred deletes {}", err.what());
        }
        catch (...)
        {
            FatalPrint("Failed to process deferred deletes unknown exception");
        }
    }

    void RenderManager::ProcessEndOfFrameSyncs() noexcept
    {
        UniquePtr<CoroCounter> end_of_frame_sync_counter = MakeUnique<CoroCounter>();

        {
            std::scoped_lock lock(m_EndOfFrameSyncMutex);
            m_EndOfFrameSyncCounter.swap(end_of_frame_sync_counter);
        }

        end_of_frame_sync_counter->WaitForCompletion();
    }

    void RenderManager::ProcessStaticBufferRetireRequests() noexcept
    {
        std::erase_if(m_BlockedStaticBufferDestroys, [&](const StaticBufferHandle & handle)
        {
            StaticBuffer * static_buffer = m_StaticBufferTable.ResolveHandle(handle);
            if (!static_buffer)
            {
                return true;
            }

            if (static_buffer->GetUsageRecord().IsAnyQueueBlocked())
            {
                return false;
            }

            GPUTimePoint release_time_point = static_buffer->GetUsageRecord().Snapshot().Max(
                GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue));
            PushDeferredDeleteCallback(release_time_point, [this, handle]
            {
                m_StaticBufferTable.ReleaseHandle(handle);
            });
            return true;
        });

        const std::scoped_lock lock(m_StaticBufferDestroyMutex);
        for (const StaticBufferHandle & handle : m_StaticBufferDestroyQueue)
        {
            StaticBuffer * static_buffer = m_StaticBufferTable.ResolveHandle(handle);
            if (!static_buffer)
            {
                continue;
            }

            if (static_buffer->GetUsageRecord().IsAnyQueueBlocked())
            {
                m_BlockedStaticBufferDestroys.emplace_back(handle);
                continue;
            }

            GPUTimePoint release_time_point = static_buffer->GetUsageRecord().Snapshot().Max(
                GPUTimePoint::GraphicsOnlyTimePoint(GPendingFrameTimelineValue));
            PushDeferredDeleteCallback(release_time_point, [this, handle]
            {
                m_StaticBufferTable.ReleaseHandle(handle);
            });
        }

        m_StaticBufferDestroyQueue.clear();
    }

    std::uint64_t RenderManager::AllocateTimelineSemaphoreValue() noexcept
    {
        return ++GPendingFrameTimelineValue;
    }
} // namespace YT
