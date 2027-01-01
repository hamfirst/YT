module YT:InitImpl;

import std;

import :Types;
import :Init;
import :Wait;
import :JobManager;
import :WindowManager;
import :RenderManager;
import :QuadRender;
import :BackgroundTaskManager;
import :FileMapper;
import :FontManager;
import :DeferredFontLoad;
import :DeferredFontLoadInternal;
import :DeferredImageLoad;
import :DeferredImageLoadInternal;
import :DeferredQuadShaderInternal;

namespace YT
{
    bool Init(const ApplicationInitInfo& init_info) noexcept
    {
        ScopeExit cleanup_guard([]{ Cleanup(); });

        InitWait();

        g_InitTime = std::chrono::high_resolution_clock::now();

        SetCurrentThreadContext(ThreadContextType::Main);

        if (!JobManager::CreateJobManager())
        {
            FatalPrint("Failed to create JobManager");
            return false;
        }

        if (!FileMapper::CreateFileMapper())
        {
            FatalPrint("Failed to create FileMapper");
            return false;
        }

        if (!BackgroundTaskManager::CreateBackgroundTaskManager())
        {
            FatalPrint("Failed to create BackgroundTaskManager");
            return false;
        }

        RenderManager::InitImageGenerationReadyGate();
        DeferredImageLoadInternal::Start();

        if (!FontManager::CreateFontManager())
        {
            FatalPrint("Failed to create FontManager");
            return false;
        }

        DeferredFontLoadInternal::Start();
        DeferredQuadShaderInternal::Start();

        if (!WindowManager::CreateWindowManager(init_info))
        {
            FatalPrint("Failed to create WindowManager");
            return false;
        }

        if (!RenderManager::CreateRenderManager(init_info))
        {
            FatalPrint("Failed to create RenderManager");
            return false;
        }

        g_RenderManager->RegisterRenderGlobals();

        if (!QuadRender::CreateQuadRender(init_info))
        {
            return false;
        }

        cleanup_guard.Release();
        return true;
    }

    void RunUntilAllWindowsClosed() noexcept
    {
        while (!g_WindowManager->ShouldExit() && g_WindowManager->HasOpenWindows())
        {
            g_WindowManager->DispatchEvents();
            g_WindowManager->RenderWindows();
            g_WindowManager->WaitForNextFrame();
        }
    }

    void Cleanup() noexcept
    {
        WaitForDetachedCoroutines();

        if (g_WindowManager)
        {
            g_WindowManager->CloseAllWindows();
        }

        if (g_RenderManager)
        {
            g_RenderManager->CleanupImmediately();
        }

        RenderManager::CleanupImageGenerationReadyGate();

        // Reverse of the creation order in Init
        g_QuadRender.reset();
        g_RenderManager.reset();
        g_WindowManager.reset();
        g_FontManager.reset();
        g_BackgroundTaskManager.reset();
        g_FileMapper.reset();
        g_JobManager.reset();
    }

}
