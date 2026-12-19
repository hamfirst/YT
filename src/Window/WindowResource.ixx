module;

#include <wayland-client.h>
#include <wayland-xdg-shell-client-protocol.h>

module YT:WindowResource;

import std;
import vulkan;

import :Types;
import :RenderTypes;
import :PresentTracker;
import :Widget;
import :Delegate;
import :ObjectPool;

namespace YT
{
    struct WindowResource final
    {
        wl_surface * m_WaylandSurface = nullptr;
        xdg_surface * m_ShellSurface = nullptr;
        xdg_toplevel * m_Toplevel = nullptr;
        wl_callback * m_Callback = nullptr;

        std::uint32_t m_SwapChainImageIndex = 0;
        std::uint32_t m_FrameIndex = 0;
        vk::UniqueSurfaceKHR m_VkSurface = {};
        vk::UniqueSwapchainKHR m_SwapChain = {};
        Vector<vk::Image> m_SwapChainImages = {};
        Vector<vk::UniqueImageView> m_SwapChainImageViews = {};
        Vector<vk::UniqueSemaphore> m_ImageAvailableSemaphores = {};
        Vector<vk::UniqueSemaphore> m_RenderFinishedSemaphores = {};
        Vector<std::uint64_t> m_FrameSemaphoreValues = {};
        Vector<vk::UniqueCommandBuffer> m_CommandBuffers = {};
        SharedPtr<PresentTracker> m_PresentTracker = {};

        vk::Extent2D m_RequestedExtent = {};
        vk::Extent2D m_SwapChainExtent = {};
        vk::Format m_SwapChainFormat = vk::Format::eUndefined;

        bool m_WantsRedraw : 1 = false;
        bool m_WantsNewSwapChain : 1 = false;
        bool m_AlphaBackground : 1 = false;
        bool m_WasRenderedThisFrame : 1 = false;

        WidgetRef<WidgetBase> m_Widget = {};
        Delegate<bool()> m_OnCloseCallback = {};
    };
}
