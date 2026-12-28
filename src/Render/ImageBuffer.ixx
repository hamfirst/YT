module;

#include <vulkan-memory-allocator-hpp/vk_mem_alloc.hpp>   // textual: see CMakeLists.txt (VMA_HPP_CXX_MODULE)

module YT:ImageBuffer;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :GPUTimeline;
import :StagingBuffer;

namespace YT
{
    vk::Format GetVkFormat(ImageFormat format)
    {
        switch (format)
        {
        default:
        case ImageFormat::R8G8B8A8Unorm:
            return vk::Format::eR8G8B8A8Unorm;
        case ImageFormat::R8G8B8Unorm:
            return vk::Format::eR8G8B8Unorm;
        case ImageFormat::R8G8Unorm:
            return vk::Format::eR8G8Unorm;
        case ImageFormat::R8Unorm:
            return vk::Format::eR8Unorm;
        }
    }

    ImageLayout GetDefaultImageLayoutForOwner(ImageOwner owner)
    {
        switch (owner)
        {
            default:
            case ImageOwner::Unknown:
                return ImageLayout::Unknown;
            case ImageOwner::Graphics:
                return ImageLayout::ShaderRead;
            case ImageOwner::Transfer:
                return ImageLayout::TransferDest;
        }
    }

    vk::ImageLayout GetVkImageLayout(ImageLayout layout)
    {
        switch (layout)
        {
            default:
            case ImageLayout::Unknown:
                return vk::ImageLayout::eUndefined;
            case ImageLayout::ShaderRead:
                return vk::ImageLayout::eShaderReadOnlyOptimal;
            case ImageLayout::TransferDest:
                return vk::ImageLayout::eTransferDstOptimal;
        }
    }

    std::uint32_t GetVkQueueFamily(ImageOwner owner)
    {
        switch (owner)
        {
            default:
            case ImageOwner::Unknown:
                return vk::QueueFamilyIgnored;
            case ImageOwner::Graphics:
                return GGraphicsQueueIndex;
            case ImageOwner::Transfer:
                return GTransferQueueIndex;
        }
    }

    Pair<vk::PipelineStageFlags2, vk::AccessFlags2> GetSrcImageAccess(ImageLayout prev_layout, ImageLayout new_layout)
    {
        if (prev_layout == ImageLayout::Unknown && new_layout == ImageLayout::TransferDest)
        {
            return MakePair(vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone);
        }
        if (prev_layout == ImageLayout::ShaderRead && new_layout == ImageLayout::TransferDest)
        {
            return MakePair(vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead);
        }
        if (prev_layout == ImageLayout::TransferDest && new_layout == ImageLayout::ShaderRead)
        {
            return MakePair(vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
        }

        contract_assert(false && "Unhandled image layout transition");
        return {};
    }

    Pair<vk::PipelineStageFlags2, vk::AccessFlags2> GetDstImageAccess(ImageLayout prev_layout, ImageLayout new_layout)
    {
        if (prev_layout == ImageLayout::Unknown && new_layout == ImageLayout::TransferDest)
        {
            return MakePair(vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
        }
        if (prev_layout == ImageLayout::ShaderRead && new_layout == ImageLayout::TransferDest)
        {
            return MakePair(vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
        }
        if (prev_layout == ImageLayout::TransferDest && new_layout == ImageLayout::ShaderRead)
        {
            return MakePair(vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderRead);
        }

        contract_assert(false && "Unhandled image layout transition");
        return {};
    }

    class ImageBuffer final
    {
    public:
        ImageBuffer(vk::UniqueDevice & device, vma::UniqueAllocator & allocator) :
            m_Device(device), m_Allocator(allocator)
        {
        }

        ImageBuffer(vk::UniqueDevice & device, vma::UniqueAllocator & allocator,
            vk::Image non_owning_image, std::uint32_t width, std::uint32_t height, ImageFormat format) :
            m_Device(device), m_Allocator(allocator), m_Format(format)
        {
            SetImageSize(ImageSize {width, height});
            m_NonOwningImage = non_owning_image;

            vk::ImageViewCreateInfo view_create_info;
            view_create_info.image = m_NonOwningImage;
            view_create_info.viewType = vk::ImageViewType::e2D;
            view_create_info.format = GetVkFormat(format);
            view_create_info.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
            view_create_info.subresourceRange.baseMipLevel = 0;
            view_create_info.subresourceRange.levelCount = 1;
            view_create_info.subresourceRange.baseArrayLayer = 0;
            view_create_info.subresourceRange.layerCount = 1;

            m_ImageView = m_Device->createImageViewUnique(view_create_info, nullptr);
            if (!m_ImageView)
            {
                throw Exception("Could not create image view");
            }

            CreateSampler();
        }

        ImageBuffer(const ImageBuffer&) = delete;
        ImageBuffer(ImageBuffer&&) = delete;
        ImageBuffer& operator=(const ImageBuffer&) = delete;
        ImageBuffer& operator=(ImageBuffer&&) = delete;
        ~ImageBuffer() noexcept = default;

        void SetDescriptorIndex(std::uint32_t index) noexcept
        {
            m_DescriptorIndex = index;
        }

        void CreateImageResources(std::uint32_t width, std::uint32_t height, ImageFormat format)
        {
            contract_assert(m_Image.get() == nullptr);
            contract_assert(m_Format == ImageFormat::Unknown);
            contract_assert(format != ImageFormat::Unknown);

            contract_assert(width > 0 && height > 0);

            SetImageSize(ImageSize {width, height});
            m_Format = format;

            vk::ImageCreateInfo image_create_info;
            image_create_info.imageType = vk::ImageType::e2D;
            image_create_info.extent.width = width;
            image_create_info.extent.height = height;
            image_create_info.extent.depth = 1;
            image_create_info.mipLevels = 1;
            image_create_info.arrayLayers = 1;
            image_create_info.format = GetVkFormat(format);

            image_create_info.tiling = vk::ImageTiling::eOptimal;
            image_create_info.initialLayout = vk::ImageLayout::eUndefined;
            image_create_info.usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled;
            image_create_info.sharingMode = vk::SharingMode::eExclusive;
            image_create_info.samples = vk::SampleCountFlagBits::e1;
            image_create_info.flags = {};

            vma::AllocationCreateInfo allocation_create_info;
            allocation_create_info.usage = vma::MemoryUsage::eGpuOnly;

            auto [allocation, image] =
                m_Allocator->createImageUnique(image_create_info, allocation_create_info);

            if (!image || !allocation)
            {
                throw Exception("Could not create image");
            }

            m_Image = std::move(image);
            m_Allocation = std::move(allocation);

            vk::ImageViewCreateInfo view_create_info;
            view_create_info.image = m_Image.get();
            view_create_info.viewType = vk::ImageViewType::e2D;
            view_create_info.format = image_create_info.format;
            view_create_info.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
            view_create_info.subresourceRange.baseMipLevel = 0;
            view_create_info.subresourceRange.levelCount = 1;
            view_create_info.subresourceRange.baseArrayLayer = 0;
            view_create_info.subresourceRange.layerCount = 1;

            m_ImageView = m_Device->createImageViewUnique(view_create_info, nullptr);
            if (!m_ImageView)
            {
                throw Exception("Could not create image view");
            }

            CreateSampler();
        }

        [[nodiscard]] vk::ImageMemoryBarrier2 TransitionToLayout(ImageLayout new_layout) noexcept
        {
            contract_assert(new_layout != ImageLayout::Unknown);
            contract_assert(new_layout != m_Layout);

            vk::ImageMemoryBarrier2 memory_barrier;

            memory_barrier.oldLayout = GetVkImageLayout(m_Layout);
            memory_barrier.newLayout = GetVkImageLayout(new_layout);
            memory_barrier.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
            memory_barrier.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
            memory_barrier.image = m_Image.get();
            memory_barrier.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
            memory_barrier.subresourceRange.baseMipLevel = 0;
            memory_barrier.subresourceRange.levelCount = 1;
            memory_barrier.subresourceRange.baseArrayLayer = 0;
            memory_barrier.subresourceRange.layerCount = 1;

            auto src_access = GetSrcImageAccess(m_Layout, new_layout);
            auto dst_access = GetDstImageAccess(m_Layout, new_layout);

            memory_barrier.srcStageMask = src_access.first;
            memory_barrier.srcAccessMask = src_access.second;
            memory_barrier.dstStageMask = dst_access.first;
            memory_barrier.dstAccessMask = dst_access.second;

            m_Layout = new_layout;
            return memory_barrier;
        }

        struct OwnerTransitionInfo
        {
            Optional<vk::ImageMemoryBarrier2> m_ReleaseBarrier;
            Optional<vk::ImageMemoryBarrier2> m_AcquireBarrier;
        };

        [[nodiscard]] OwnerTransitionInfo TransitionToOwner(ImageOwner new_owner, ImageOwner originating_owner) noexcept
        {
            contract_assert(new_owner != ImageOwner::Unknown);
            contract_assert(new_owner != m_Owner);

            OwnerTransitionInfo info;
            vk::ImageMemoryBarrier2 layout_transition = TransitionToLayout(GetDefaultImageLayoutForOwner(new_owner));

            layout_transition.srcQueueFamilyIndex = GetVkQueueFamily(m_Owner == ImageOwner::Unknown ? originating_owner : m_Owner);
            layout_transition.dstQueueFamilyIndex = GetVkQueueFamily(new_owner);

            info.m_ReleaseBarrier = layout_transition;
            info.m_AcquireBarrier = layout_transition;

            info.m_ReleaseBarrier->dstStageMask = vk::PipelineStageFlagBits2::eNone;
            info.m_ReleaseBarrier->dstAccessMask = vk::AccessFlagBits2::eNone;

            info.m_AcquireBarrier->srcStageMask = vk::PipelineStageFlagBits2::eNone;
            info.m_AcquireBarrier->srcAccessMask = vk::AccessFlagBits2::eNone;

            m_Owner = new_owner;
            return info;
        }

        [[nodiscard]] vk::Image GetImage() const noexcept
        {
            return m_Image ? m_Image.get() : m_NonOwningImage;
        }

        [[nodiscard]] vk::ImageView GetImageView() const noexcept
        {
            return m_ImageView.get();
        }

        [[nodiscard]] vk::Sampler GetSampler() const noexcept
        {
            return m_Sampler.get();
        }

        [[nodiscard]] Optional<ImageSize> GetImageSize() const noexcept
        {
            std::uint64_t image_size_bits = m_SizeBits.load(std::memory_order_relaxed);
            if (image_size_bits == 0)
            {
                return {};
            }

            return std::bit_cast<ImageSize>(image_size_bits);
        }

        [[nodiscard]] bool HasImageFailedLoad() const noexcept
        {
            return m_LoadingFailed.load(std::memory_order_relaxed);
        }

        void SetImageSize(ImageSize new_size) noexcept
        {
            m_SizeBits.store(std::bit_cast<std::uint64_t>(new_size), std::memory_order_relaxed);
        }

        void SetImageLoadingFailed() noexcept
        {
            m_LoadingFailed.store(true, std::memory_order_relaxed);
        }

        [[nodiscard]] ImageFormat GetFormat() const noexcept
        {
            return m_Format;
        }

        [[nodiscard]] ImageOwner GetOwner() const noexcept
        {
            return m_Owner;
        }

        [[nodiscard]] GPUUsageRecord & GetUsageRecord() noexcept
        {
            return m_UsageRecord;
        }

        [[nodiscard]] const GPUUsageRecord & GetUsageRecord() const noexcept
        {
            return m_UsageRecord;
        }

    private:

        void CreateSampler()
        {
            vk::SamplerCreateInfo sampler_info;
            sampler_info.setMagFilter(vk::Filter::eLinear);
            sampler_info.setMinFilter(vk::Filter::eLinear);
            sampler_info.setAddressModeU(vk::SamplerAddressMode::eRepeat);
            sampler_info.setAddressModeV(vk::SamplerAddressMode::eRepeat);
            sampler_info.setAnisotropyEnable(false);
            sampler_info.setMipmapMode(vk::SamplerMipmapMode::eLinear);

            m_Sampler = m_Device->createSamplerUnique(sampler_info);
        }

    private:
        vk::UniqueDevice & m_Device;
        vma::UniqueAllocator & m_Allocator;
        vma::UniqueImage m_Image;
        vk::Image m_NonOwningImage;
        vk::UniqueImageView m_ImageView;
        vma::UniqueAllocation m_Allocation;
        vk::UniqueSampler m_Sampler;

        std::atomic_uint64_t m_SizeBits = 0;
        std::atomic_bool m_LoadingFailed = false;
        std::uint32_t m_DescriptorIndex = std::numeric_limits<uint32_t>::max();

        ImageFormat m_Format = ImageFormat::Unknown;
        ImageOwner m_Owner = ImageOwner::Unknown;
        ImageLayout m_Layout = ImageLayout::Unknown;
        ImageUsage m_Usage = ImageUsage::Fragment;
        GPUUsageRecord m_UsageRecord;
    };
}