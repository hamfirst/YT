
module;

export module YT:WorkerThread;

import :MainThreadQueue;
import :BackgroundThreadQueue;

namespace YT
{
    MainThreadQueue g_MainThreadQueue;
    BackgroundThreadQueue g_FreeTypeThreadQueue(ThreadContextType::FreeType);
}
