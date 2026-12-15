
export module YT:BackgroundTaskManager;

import std;

import :Types;
import :MultiProducerMultiConsumer;

namespace YT
{
    export class BackgroundTaskManager final
    {
    public:

        static constexpr std::size_t NumThreads = Threading::NumBackgroundThreads;

        static bool CreateBackgroundTaskManager() noexcept;

        BackgroundTaskManager();
        ~BackgroundTaskManager();

        void PushWork(Function<void()> && work);

        void SignalWork();

        void SyncAll() const noexcept;

    private:

        void ThreadMain(int index) noexcept;

    private:

        std::atomic_bool m_Running = false;

        std::atomic_int m_Requests = 0;
        std::atomic_int m_Responses = 0;

        MultiProducerMultiConsumer<Function<void()>, 8192> m_Queue;
        std::array<std::thread, NumThreads> m_Threads;
        std::counting_semaphore<> m_Semaphore;
    };

    export UniquePtr<BackgroundTaskManager> g_BackgroundTaskManager;
}