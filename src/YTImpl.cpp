module YT:Impl;

import std;

import :Init;
import :RenderManager;
import :ImageLoad;

namespace YT
{
    void RegisterShader(const std::uint8_t* shader_data, std::size_t shader_data_size) noexcept
    {
        g_RenderManager->RegisterShader(shader_data, shader_data_size);
    }

    MaybeInvalid<PSOHandle> CreatePSO(const PSOCreateInfo & create_info) noexcept
    {
        return g_RenderManager->RegisterPSO(create_info);
    }
    

    MaybeInvalid<ImageReference> LoadImageFromFile(const char * filename) noexcept
    {
        ImageReference image_reference = g_RenderManager->CreateImage();
        g_RenderManager->PushEndOfFrameSyncCoro(LoadImageFromFile(image_reference.GetHandle(), filename, false, {}));
        return image_reference;
    }

    MaybeInvalid<ImageReference> LoadImageFromFileAsync(const char * filename) noexcept
    {
        ImageReference image_reference = g_RenderManager->CreateImage();
        RunCoro(LoadImageFromFile(image_reference.GetHandle(), filename, true,
            g_RenderManager->CreateBlockGuard(image_reference.GetHandle(), GPUQueueType::Graphics)));
        return image_reference;
    }

    MaybeInvalid<ImageReference> CreateImageFromNativeHandle(
        void * native_handle, std::uint32_t width, std::uint32_t height) noexcept;

    double GetApplicationTime() noexcept
    {
        return std::chrono::duration<double>(std::chrono::high_resolution_clock::now() - g_InitTime).count();
    }
}
