export module YT:JobManager;

import std;

import :Types;
import :Coroutine;
import :JobTypes;

namespace YT
{
    /**
     * Runs JobCoro coroutines on a fixed pool of NumJobThreads dedicated worker threads.
     *
     * Work is pushed, not stolen: each worker has one single-slot mailbox per producer
     * (m_Blocks[target][producer]). A job thread pushes round-robin into its own column of the
     * other workers' mailboxes; if the slot is still occupied it runs the displaced job itself.
     * Any other thread (main, background, ...) pushes via PushWorkToAnyThread.
     *
     * An idle worker spins for an adaptive budget, then parks: it puts SleepSentinel in all its
     * empty mailboxes and sleeps on its wake counter. A producer that swaps out a sentinel wakes it.
     *
     * The main thread is not a worker. It never runs jobs; it waits on bundles in
     * CoroBundle::WaitForCompletion (or suspends with co_await) and runs main-thread work meanwhile.
     */
    class JobManager
    {
    public:

        static constexpr int NumJobThreads = Threading::NumJobThreads;  ///< Number of worker threads (main thread not included)

        static bool CreateJobManager() noexcept;

        /**
         * @brief Constructs a JobManager and starts worker threads.
         * 
         * Spawns NumJobThreads worker threads. Workers start parked and wake on the first push.
         */
        JobManager();

        /**
         * @brief Destroys the JobManager and joins all worker threads.
         * 
         * Sets m_Quit, wakes every worker (parked or spinning) and joins them.
         * Any pending jobs are abandoned.
         */
        ~JobManager() noexcept;

        /**
         * @brief Schedules a job coroutine on a worker.
         *
         * From a job thread: exchanges into the next worker's mailbox slot for this producer and runs
         * any displaced job inline. From any other thread: PushWorkToAnyThread, retrying until it lands.
         */
        void PushJob(CoroBase & coro) noexcept;

    private:

        /**
         * @brief Runs the first job found in this worker's mailboxes.
         *
         * @param thread_id The worker whose mailboxes to check
         * @return true if a job was run, false if all mailboxes were empty
         */
        bool ProcessJobList(int thread_id) noexcept;

        /**
         * @brief Main loop for worker threads.
         * 
         * @param thread_id The ID of this worker thread
         */
        void JobMain(int thread_id) noexcept;

        bool IdleWait(int thread_id) noexcept;                                  ///< Spin for the budget, then Sleep. Returns true if it slept
        bool Sleep(int thread_id) noexcept;                                     ///< Park and wait on the wake counter. Returns true if it slept
        bool Park(int thread_id) noexcept;                                      ///< Put SleepSentinel in all own mailboxes; false if one held a job
        void Wait(int thread_id, std::uint32_t initial_wake_value) noexcept;    ///< Futex wait until the wake counter changes
        void Wake(int thread_id) noexcept;                                      ///< Clear any SleepSentinels left in own mailboxes

        /// Push from a non-job thread: tries one free or sentinel slot per worker (rotating start)
        /// before a second slot on any worker. Carries displaced jobs onward; false if every slot was full.
        bool PushWorkToAnyThread(CoroBase * & coro) noexcept;

    private:
        static constexpr std::size_t CacheLineSize = 64;//std::hardware_destructive_interference_size;

        /// One single-slot mailbox: nullptr (empty), SleepSentinel (owner parked) or a job. Padded to avoid false sharing
        struct alignas(CacheLineSize) JobBlock
        {
            std::atomic<CoroBase *> m_Coroutine = nullptr;
            std::byte m_Pad[CacheLineSize - sizeof(m_Coroutine)];
        };

        struct alignas(CacheLineSize) JobSleepInfo
        {
            std::chrono::steady_clock::duration m_SpinBudget;
            std::byte m_Pad[CacheLineSize - sizeof(m_SpinBudget)];
        };

        struct alignas(CacheLineSize) JobWakeInfo
        {
            std::atomic_uint32_t m_WakeCounter = 0;
            std::byte m_Pad[CacheLineSize - sizeof(m_WakeCounter)];
        };


        std::atomic_bool m_Quit = false;                    ///< Flag to signal thread termination

        std::vector<std::thread> m_Threads;                 ///< Worker thread handles

        JobBlock m_Blocks[NumJobThreads][NumJobThreads];    ///< Mailboxes, indexed [target worker][producer]

        JobSleepInfo m_SleepInfo[NumJobThreads];            ///< Adaptive spin budget per worker (only touched by that worker)
        JobWakeInfo m_WakeInfo[NumJobThreads];              ///< Futex wake counter per worker
    };

    /// Global JobManager instance
    export UniquePtr<JobManager> g_JobManager;

}
