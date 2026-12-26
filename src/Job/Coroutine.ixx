export module YT:Coroutine;

import std;

import :Types;
import :JobTypes;
import :Wait;

namespace YT
{
    export ThreadContextType GetCurrentThreadContext() noexcept;
    export void SetCurrentThreadContext(ThreadContextType context) noexcept;

    export void MakeThreadLocalCoroutineAllocator() noexcept;

    OptionalPtr<void> AllocateCoroutine(std::size_t size, std::align_val_t alignment) noexcept;
    void FreeCoroutine(void * ptr, std::size_t size) noexcept;

    bool RunMainThreadJobsIfNeeded() noexcept;
    std::atomic_uint32_t & GetMainThreadWakeWord() noexcept;
    void SetMainThreadWaiting(bool is_waiting) noexcept;
    bool IsMainThreadQueueEmpty() noexcept;
    void WakeMainThread() noexcept;

    void ExecuteSynchronousCoroutineIfNeeded() noexcept;

    void DetachAndRunCoroutine(CoroBase && coro, JobCompletionTrackingInfo * counters) noexcept;
    void WaitForDetachedCoroutines() noexcept;

    constexpr std::chrono::steady_clock::duration MainThreadWaitSpinBudget = std::chrono::microseconds(200);

    consteval bool CoroHasNoOwnDataMembers(std::meta::info type)
    {
        return std::meta::nonstatic_data_members_of(type, std::meta::access_context::unchecked()).empty();
    }

    consteval bool CoroHasNoUserProvidedSpecialMembers(std::meta::info type)
    {
        for (std::meta::info member : std::meta::members_of(type, std::meta::access_context::unchecked()))
        {
            if ((std::meta::is_destructor(member) || std::meta::is_move_constructor(member) ||
                 std::meta::is_move_assignment(member)) && std::meta::is_user_provided(member))
            {
                return false;
            }
        }
        return true;
    }

    export template <typename ReturnType>
    struct ReturnStorage
    {
        alignas(ReturnType) std::byte m_Array[sizeof(ReturnType)] = {};
    };

    template <>
    struct ReturnStorage<void>
    {
        std::byte m_Array[1] = {};
    };

    class alignas(CacheLineSize) CoroBase
    {
    public:
        CoroBase() = default;
        CoroBase(const CoroBase &) = delete;
        CoroBase(CoroBase && rhs) noexcept;

        CoroBase & operator= (const CoroBase &) = delete;
        CoroBase & operator= (CoroBase && rhs) noexcept;

        ~CoroBase();

        void Resume() const noexcept;
        void RunFromList(JobCompletionTrackingInfo * tracking_block) noexcept;

        void RunSynchronous();
        void EnqueueCoroutineResume() noexcept;

    protected:

        void ScheduleForward() noexcept;
        void ScheduleBackward() noexcept;

        void FinalSuspend() noexcept;

        void * GetResultPtr() noexcept;
        const void * GetResultPtr() const noexcept;

    private:

        void Schedule(ThreadContextType thread_context, std::coroutine_handle<> coroutine, bool allow_sync_resume) noexcept;

    protected:

        template <typename ReturnType>
        friend class CoroBundle;

        template <typename CoroType>
        friend struct CoroFinalAwaiter;

        friend class CoroCompletionAwaiter;

        friend void DetachAndRunCoroutine(CoroBase &&, JobCompletionTrackingInfo *) noexcept;

        std::coroutine_handle<> m_CoroutineHandle = {};
        std::coroutine_handle<> m_ReturnHandle = {};
        JobCompletionTrackingInfo * m_IncrementCounters = nullptr;
        BinarySemaphore * m_Mutex = nullptr;
        void * m_Promise = nullptr;
        void * m_ResultPtr = nullptr;
        CoroBase ** m_PromiseCoroPtr = nullptr;
        ThreadContextType m_CoroutineType = {};
        ThreadContextType m_ReturnType = {};

        bool m_Started : 1 = false;
        bool m_Complete : 1 = false;
        bool m_Detached : 1 = false;
        bool m_HasReturnValue : 1 = false;
    };

    static_assert(sizeof(CoroBase) <= CacheLineSize);

    template <typename PromiseType>
    struct CoroFinalAwaiter
    {
        static bool await_ready() noexcept { return false; }

        static void await_suspend(std::coroutine_handle<PromiseType> coroutine_handle) noexcept
        {
            auto * coro = coroutine_handle.promise().m_Coro;
            coro->FinalSuspend();
        }

        static void await_resume() noexcept {}
    };

    /**
     * ``co_return`` lowering requires the promise to expose either ``return_void`` or ``return_value``, not both;
     * constrained overloads do not help. Use ``Coro<void, T>`` (``return_void`` only) vs ``Coro<R, T>`` with ``R``
     * non-void (``return_value`` only). You cannot partially specialize a nested ``promise_type`` alone; partial
     * specialization of ``Coro`` is the usual split.
     */
    export template <typename ReturnType, ThreadContextType ThreadType>
    class Coro : public CoroBase
    {
    public:

        static_assert(ThreadType != ThreadContextType::Unknown, "ThreadType must not be ThreadContextType::Unknown");

        struct promise_type
        {
            CoroBase * m_Coro = nullptr;

            bool m_HasReturnValue = false;
            alignas(ReturnType) ReturnStorage<ReturnType> m_ReturnStorage;

            promise_type()
            {
            }

            ~promise_type()
            {
                if (m_HasReturnValue)
                {
                    ReturnType * result = reinterpret_cast<ReturnType *>(&m_ReturnStorage.m_Array[0]);
                    result->~ReturnType();
                }
            }

            static void unhandled_exception() noexcept
            {
                FatalPrint("Unhandled exception in coroutine");
            }

            auto get_return_object() noexcept { return Coro{this}; }
            static auto get_return_object_on_allocation_failure() noexcept { return Coro(); }

            static std::suspend_always initial_suspend() noexcept { return {}; }
            static CoroFinalAwaiter<promise_type> final_suspend() noexcept { return {}; }

            template <typename ReturnValueType>
            void return_value(ReturnValueType && value) noexcept
                requires (std::constructible_from<ReturnType, ReturnValueType>)
            {
                std::construct_at(
                    reinterpret_cast<ReturnType *>(static_cast<void *>(m_ReturnStorage.m_Array)),
                    std::forward<ReturnValueType>(value));
                m_HasReturnValue = true;

                Coro * coro = static_cast<Coro *>(m_Coro);
                coro->m_HasReturnValue = true;
            }

            void * operator new(std::size_t size) noexcept { return AllocateCoroutine(size, {}); }
            void * operator new(std::size_t size, std::align_val_t alignment) noexcept { return AllocateCoroutine(size, alignment); }
            void operator delete (void * ptr, std::size_t size) noexcept { FreeCoroutine(ptr, size); }
        };

        Coro()
        {
            FatalPrint("Failed to allocate coroutine");
        }

        explicit Coro(promise_type * promise) noexcept
        {
            promise->m_Coro = this;

            m_Promise = promise;
            m_ResultPtr = &promise->m_ReturnStorage.m_Array;
            m_PromiseCoroPtr = &promise->m_Coro;
            m_CoroutineHandle = std::coroutine_handle<promise_type>::from_promise(*promise);
            m_CoroutineType = ThreadType;
        }

        Coro(const Coro & rhs) = delete;
        Coro(Coro && rhs) = default;

        Coro & operator=(const Coro & rhs) = delete;
        Coro & operator=(Coro && rhs) = default;

        ReturnType GetResult() noexcept
        {
            promise_type * promise = static_cast<promise_type *>(m_Promise);

            ReturnType * result = reinterpret_cast<ReturnType *>(&promise->m_ReturnStorage.m_Array);
            return std::move(*result);
        }

        static bool await_ready() noexcept { return false; }
        void await_suspend(std::coroutine_handle<> coro) noexcept
        {
            m_ReturnHandle = coro;
            m_ReturnType = GetCurrentThreadContext();
            ScheduleForward();
        }

        ReturnType await_resume() noexcept
            requires(std::move_constructible<ReturnType>)
        {
            promise_type * promise = static_cast<promise_type *>(m_Promise);

            ReturnType * result = reinterpret_cast<ReturnType *>(&promise->m_ReturnStorage.m_Array);
            return std::move(*result);
        }
    };

    template <ThreadContextType ThreadType>
    class Coro<void, ThreadType> : public CoroBase
    {
    public:

        static_assert(ThreadType != ThreadContextType::Unknown, "ThreadType must not be ThreadContextType::Unknown");

        struct promise_type
        {
            CoroBase * m_Coro = nullptr;

            static void unhandled_exception() noexcept
            {
                FatalPrint("Unhandled exception in coroutine");
            }

            auto get_return_object() noexcept { return Coro{this}; }
            static auto get_return_object_on_allocation_failure() noexcept { return Coro(); }

            static std::suspend_always initial_suspend() noexcept { return {}; }
            static CoroFinalAwaiter<promise_type> final_suspend() noexcept { return {}; }

            void return_void() noexcept
            {
                Coro * const coro = static_cast<Coro *>(m_Coro);
                coro->m_HasReturnValue = true;
            }

            void * operator new(std::size_t size) noexcept { return AllocateCoroutine(size, {}); }
            void * operator new(std::size_t size, std::align_val_t alignment) noexcept { return AllocateCoroutine(size, alignment); }
            void operator delete (void * ptr, std::size_t size) noexcept { FreeCoroutine(ptr, size); }
        };

        Coro()
        {
            FatalPrint("Failed to allocate coroutine");
        }

        explicit Coro(promise_type * promise) noexcept
        {
            promise->m_Coro = this;

            m_Promise = promise;
            m_ResultPtr = nullptr;
            m_PromiseCoroPtr = &promise->m_Coro;
            m_CoroutineHandle = std::coroutine_handle<promise_type>::from_promise(*promise);
            m_CoroutineType = ThreadType;
        }

        Coro(const Coro & rhs) = delete;
        Coro(Coro && rhs) = default;

        Coro & operator=(const Coro & rhs) = delete;
        Coro & operator=(Coro && rhs) = default;

        static bool await_ready() noexcept { return false; }
        void await_suspend(std::coroutine_handle<> coro) noexcept
        {
            m_ReturnHandle = coro;
            m_ReturnType = GetCurrentThreadContext();
            ScheduleForward();
        }

        static void await_resume() noexcept {}
    };

    /**
     * Shared completion tracking for CoroBundle and CoroCounter: a count of outstanding jobs, plus the
     * machinery to wait for it to reach zero, either by blocking the main thread or by co_await.
     *
     * No virtuals: the derived classes add job storage and their own preconditions, and forward to the
     * protected wait functions here. Single use: once a wait has started, no other wait may start.
     */
    class CoroCompletionTracker
    {
    public:
        CoroCompletionTracker(const CoroCompletionTracker &) = delete;
        CoroCompletionTracker(CoroCompletionTracker &&) = delete;
        CoroCompletionTracker & operator=(const CoroCompletionTracker &) = delete;
        CoroCompletionTracker & operator=(CoroCompletionTracker &&) = delete;

        /// True once every job added so far has finished (acquire: their results are visible).
        [[nodiscard]] bool IsComplete() const noexcept;

    protected:
        CoroCompletionTracker() noexcept = default;

        /// Not virtual and protected: a tracker is only ever destroyed as part of its derived class.
        ~CoroCompletionTracker();

        /// Counts one more outstanding job. Returns the tracking block the job must be run with.
        [[nodiscard]] JobCompletionTrackingInfo * AddJob() noexcept;

        [[nodiscard]] bool HasWaitStarted() const noexcept;

        /// Main thread only: runs main-thread work while waiting, spins, then parks until complete.
        void WaitOnMainThread() noexcept;

        /// Starts the single permitted wait and returns the awaiter for co_await.
        [[nodiscard]] CoroCompletionAwaiter MakeAwaiter() noexcept;

    private:
        friend class CoroCompletionAwaiter;

        void BeginWait() noexcept;

        JobCompletionTrackingInfo m_Counters;
        CoroBase m_ContinuationCoro;                    ///< Carrier the last job schedules to resume a co_await
        std::atomic_bool m_WaitStarted = false;         ///< Atomic: CoroCounter pushes may read it from other threads
    };

    class CoroCompletionAwaiter
    {
    public:
        explicit CoroCompletionAwaiter(CoroCompletionTracker & tracker) noexcept
            : m_Tracker(tracker)
        {

        }

        [[nodiscard]] bool await_ready() const noexcept;
        [[nodiscard]] bool await_suspend(std::coroutine_handle<> coroutine_handle) const noexcept;
        static void await_resume() noexcept {}

    private:
        CoroCompletionTracker & m_Tracker;
    };

    template <typename ReturnType>
    class CoroBundle final : public CoroCompletionTracker
    {
    public:

        // A bundle belongs to the thread that creates it: only that thread may reserve, push and wait.
        // Don't co_await between creating a bundle and waiting on it, since the coroutine could resume
        // on a different thread.
        CoroBundle() noexcept
            : m_OwnerThread(std::this_thread::get_id())
        {

        }

        CoroBundle(const CoroBundle &) = delete;
        CoroBundle(CoroBundle &&) = delete;
        CoroBundle & operator=(const CoroBundle &) = delete;
        CoroBundle & operator=(CoroBundle &&) = delete;

        ~CoroBundle()
        {
            // Checked here as well as in the base: m_OwnedJobs (and the coroutine frames) are destroyed
            // before the base destructor runs.
            contract_assert(IsComplete() && "CoroBundle destroyed with jobs still running");
        }

        void Reserve(std::size_t count)
        {
            contract_assert(std::this_thread::get_id() == m_OwnerThread);
            contract_assert(!HasWaitStarted());

            m_OwnedJobs.reserve(count);
        }

        /**
         * @brief Adds a job to the list.
         *
         * @param coro The job to add to the list
         * @note The job will be executed immediately
         */
        template <ThreadContextType ThreadType>
        void PushJob(Coro<ReturnType, ThreadType> && coro) noexcept
        {
            // Only the owner may add jobs, and never once it has started waiting: the completion count
            // must only be able to go down while the owner waits.
            contract_assert(std::this_thread::get_id() == m_OwnerThread);
            contract_assert(!HasWaitStarted());

            // We have to pre-reserve the entire array so we have stable pointers
            contract_assert(m_OwnedJobs.size() < m_OwnedJobs.capacity());

            JobCompletionTrackingInfo * counters = AddJob();
            CoroBase & list_coro = m_OwnedJobs.emplace_back(std::forward<CoroBase>(coro));
            list_coro.RunFromList(counters);
        }

        /**
         * @brief Waits for all jobs in the list to complete. Main thread only.
         */
        void WaitForCompletion() noexcept
        {
            contract_assert(std::this_thread::get_id() == m_OwnerThread);
            WaitOnMainThread();
        }

        /**
         * @brief Returns the result of a job at the specified index.
         *
         * @param index The index of the job in the list
         * @return The job's return value
         * @pre The job at the specified index must have completed
         */
        std::add_lvalue_reference_t<ReturnType> operator[](std::size_t index)
            requires (!std::same_as<ReturnType, void>)
        {
            return *static_cast<ReturnType *>(m_OwnedJobs[index].GetResultPtr());
        }

        std::add_lvalue_reference_t<const ReturnType> operator[](std::size_t index) const
            requires (!std::same_as<ReturnType, void>)
        {
            return *static_cast<const ReturnType *>(m_OwnedJobs[index].GetResultPtr());
        }

        CoroCompletionAwaiter operator co_await() noexcept
        {
            contract_assert(std::this_thread::get_id() == m_OwnerThread);
            return MakeAwaiter();
        }

    private:
        Vector<CoroBase> m_OwnedJobs;
        std::thread::id m_OwnerThread;   // only touched by the owner, so it needs no synchronization
    };

    export class CoroCounter final : public CoroCompletionTracker
    {
    public:

        CoroCounter() noexcept = default;
        CoroCounter(const CoroCounter &) = delete;
        CoroCounter(CoroCounter &&) = delete;
        CoroCounter & operator=(const CoroCounter &) = delete;
        CoroCounter & operator=(CoroCounter &&) = delete;

        ~CoroCounter() = default;   // the base checks that every job has finished

        /**
         * @brief Adds a job to the list.
         *
         * @param coro The job to add to the list
         * @note The job will be executed immediately
         */
        template <ThreadContextType ThreadType>
        void PushJob(Coro<void, ThreadType> && coro) noexcept
        {
            static_assert(CoroHasNoOwnDataMembers(^^Coro<void, ThreadType>));
            static_assert(CoroHasNoUserProvidedSpecialMembers(^^Coro<void, ThreadType>));

            DetachAndRunCoroutine(std::move(coro), AddJob());
        }

        /**
         * @brief Waits for all jobs in the list to complete. Main thread only.
         */
        void WaitForCompletion() noexcept
        {
            WaitOnMainThread();
        }

        CoroCompletionAwaiter operator co_await() noexcept
        {
            return MakeAwaiter();
        }
    };

    export template <typename ReturnType = void>
    using JobCoro = Coro<ReturnType, ThreadContextType::Job>;

    export template <typename ReturnType = void>
    using BackgroundTask = Coro<ReturnType, ThreadContextType::Background>;

    export template <typename ReturnType = void>
    using MainThreadTask = Coro<ReturnType, ThreadContextType::Main>;

    export template <typename ReturnType = void>
    using FreeTypeTask = Coro<ReturnType, ThreadContextType::FreeType>;

    /**
     * Runs inline on whichever thread starts or resumes it: it begins on the calling thread, and after
     * each co_await continues on the thread that finished the awaited work. For short orchestration
     * only: keep the code between co_awaits brief, don't assume which thread it is on (no main-thread-only
     * calls, no thread_local state), and never block. Await a JobCoro / BackgroundTask for real work and
     * a MainThreadTask for main-thread work.
     */
    export template <typename ReturnType = void>
    using InlineTask = Coro<ReturnType, ThreadContextType::AnyThread>;

    export template <ThreadContextType Type>
    void RunCoro(Coro<void, Type> && coro)
    {
        // Make sure we can do a slicing move from the coro type into a CoroBase
        static_assert(CoroHasNoOwnDataMembers(^^Coro<void, Type>));
        static_assert(CoroHasNoUserProvidedSpecialMembers(^^Coro<void, Type>));
        DetachAndRunCoroutine(std::move(coro), nullptr);
    }
}

