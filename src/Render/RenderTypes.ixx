module;

import glm;

export module YT:RenderTypes;

import std;
import vulkan;

import :Types;
import :BlockTable;

namespace YT
{
    export enum class GPUQueueType : std::uint8_t
    {
        Graphics,
        Transfer,
        Compute,
    };

    static constexpr std::size_t NumGPUQueueTypes = std::meta::enumerators_of(^^GPUQueueType).size();

    struct GPUTimePoint
    {
        std::array<std::uint64_t, NumGPUQueueTypes> m_TimelineValue = {};

        [[nodiscard]] bool IsReadyToRelease(const GPUTimePoint& current_time) const noexcept
        {
            for (std::size_t index = 0U; index < NumGPUQueueTypes; ++index)
            {
                if (m_TimelineValue[index] > current_time.m_TimelineValue[index])
                {
                    return false;
                }
            }

            return true;
        }

        static GPUTimePoint GraphicsOnlyTimePoint(std::uint64_t timeline_value)
        {
            GPUTimePoint time_point;
            time_point.m_TimelineValue[static_cast<std::size_t>(GPUQueueType::Graphics)] = timeline_value;
            return time_point;
        }

        static GPUTimePoint TransferOnlyTimePoint(std::uint64_t timeline_value)
        {
            GPUTimePoint time_point;
            time_point.m_TimelineValue[static_cast<std::size_t>(GPUQueueType::Transfer)] = timeline_value;
            return time_point;
        }

        static GPUTimePoint ComputeOnlyTimePoint(std::uint64_t timeline_value)
        {
            GPUTimePoint time_point;
            time_point.m_TimelineValue[static_cast<std::size_t>(GPUQueueType::Compute)] = timeline_value;
            return time_point;
        }
    };

    struct GPUUsageRecord
    {
        std::array<std::atomic_uint64_t, NumGPUQueueTypes> m_TimelineValue = {};
        void SetQueueTimelineValue(GPUQueueType type, std::uint64_t value) noexcept
        {
            m_TimelineValue[static_cast<std::size_t>(type)].fetch_max(value, std::memory_order_relaxed);
        }

        GPUTimePoint Snapshot() const noexcept
        {
            GPUTimePoint current_time;

            for (std::size_t index = 0U; index < NumGPUQueueTypes; ++index)
            {
                current_time.m_TimelineValue[index] = m_TimelineValue[index].load(std::memory_order_relaxed);
            }
            return current_time;
        }
    };

    export enum class StaticBufferType
    {
        Vertex,
        Index,
    };

    export enum class ImageFormat
    {
        R8G8B8A8Unorm,
        R8G8B8Unorm,
        R8G8Unorm,
        R8Unorm,
    };

    export enum class ImageOwner
    {
        Unknown,
        Graphics,
        Transfer,
    };

    export enum class ImageLayout
    {
        Unknown,
        ShaderRead,
        TransferDest,
    };

    export enum class ImageUsage
    {
        None,
        Fragment,
        Vertex,
        FragmentVertex,
        Compute,
        ComputeFragment,
        ComputeVertex,
        ComputeFragmentVertex,
    };

    export int GetBytesPerPixel(ImageFormat format)
    {
        switch (format)
        {
            case ImageFormat::R8G8B8A8Unorm:
                return 4;
            case ImageFormat::R8G8B8Unorm:
                return 3;
            case ImageFormat::R8G8Unorm:
                return 2;
            case ImageFormat::R8Unorm:
                return 1;
        }

        return 4;
    }

    export struct StagingBufferAllocation
    {
        vk::Buffer m_Buffer;
        std::uint64_t m_Offset = 0;
        Span<std::byte> m_Data;

        [[nodiscard]] bool IsValid() const noexcept
        {
            return m_Buffer != nullptr;
        }

        [[nodiscard]] explicit operator bool() const noexcept
        {
            return IsValid();
        }
    };

    export enum class ShaderType
    {
        Vertex,
        Fragment,
        Mesh,
    };

    export struct PSOCreateInfo final
    {
        // You must set either vertex or mesh shader
        Span<const std::uint8_t> m_VertexShader = {};
        StringView m_VertexShaderEntryPoint = "main";

        Span<const std::uint8_t> m_MeshShader = {};
        StringView m_MeshShaderEntryPoint = "main";

        Span<const std::uint8_t> m_FragmentShader = {};
        StringView m_FragmentShaderEntryPoint = "main";

        int m_PushConstantsSize = 0;
        Map<String, float> m_FeatureConstants;
    };

    export struct PSODeferredSettings
    {
        vk::Format m_SurfaceFormat = vk::Format::eUndefined;
        std::size_t m_BufferDescriptorSetId = 0;

        bool operator==(const PSODeferredSettings &) const = default;
        bool operator!=(const PSODeferredSettings &) const = default;
    };

    export struct PSOVariant
    {
        PSODeferredSettings m_DeferredSettings;
        vk::UniquePipelineLayout m_Layout;
        vk::UniquePipeline m_Pipeline;

        PSOVariant() = default;
        PSOVariant(const PSOVariant &) = delete;
        PSOVariant(PSOVariant &&) = default;

        PSOVariant &operator=(const PSOVariant &) = delete;
        PSOVariant &operator=(PSOVariant &&) = default;

        ~PSOVariant()
        {
            m_Pipeline.reset();
            m_Layout.reset();
        }
    };

    export struct PSOHandle : public BlockTableHandle { };
    export constexpr PSOHandle InvalidPSOHandle = MakeCustomBlockTableHandle<PSOHandle>(InvalidBlockTableHandle);

    export struct ImageHandle : public BlockTableHandle { };

    export constexpr ImageHandle InvalidImageHandle = MakeCustomBlockTableHandle<ImageHandle>(InvalidBlockTableHandle);

    export struct BufferType
    {
        std::uint32_t m_ElementSize = 0;
        std::uint32_t m_AlignedSize = 0;
        std::size_t m_BufferSize = 0;
    };

    export struct BufferTypeId
    {
        std::uint32_t m_BufferTypeIndex = 0;
    };

    export struct BufferDataHandle
    {
        std::uint64_t m_Index : 56;
        std::uint8_t m_Type : 8;

        operator std::uint64_t() const noexcept
        {
            static_assert(sizeof(*this) == sizeof(std::uint64_t));
            std::uint64_t * p_alias = (std::uint64_t *)(this);
            return *p_alias;
        }
    };

    export struct QuadRenderTypeId
    {
        int m_QuadRenderTypeIndex = 0;
    };

    export std::uint32_t GGraphicsQueueIndex = 0;
    export std::uint32_t GTransferQueueIndex = 0;
    export std::uint64_t GPendingFrameTimelineValue = 0;
}

export namespace YT
{
    #define vec2 glm::vec2
    #define vec3 glm::vec3
    #define vec4 glm::vec4

    #define uint std::uint32_t
    #define int64_t std::int64_t
    #define uint64_t std::uint64_t

#include "../shaders/Structs/GlobalData.h"
#include "../shaders/Structs/IndexData.h"
#include "../shaders/Structs/QuadData.h"
#include "../shaders/Structs/QuadRenderData.h"
#include "../shaders/Structs/DrawerData.h"

    #undef vec2
    #undef vec3
    #undef vec4

    #undef uint
    #undef int64_t
    #undef uint64_t
}

