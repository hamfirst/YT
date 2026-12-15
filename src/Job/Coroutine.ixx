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

    void * AllocateCoroutine(std::size_t size, std::align_val_t alignment) noexcept;
    void FreeCoroutine(void * ptr, std::size_t size) noexcept;

    bool RunMainThreadJobsIfNeeded() noexcept;
    std::atomic_uint32_t & GetMainThreadWakeWord() noexcept;
    void SetMainThreadWaiting(bool is_waiting) noexcept;
    bool IsMainThreadQueueEmpty() noexcept;
    void WakeMainThread() noexcept;

    void ExecuteSynchronousCoroutineIfNeeded() noexcept;

    void DetachAndRunCoroutine(CoroBase && coro) noexcept;
    void WaitForDetachedCoroutines() noexcept;

    constexpr std::chrono::steady_clock::duration MainThreadWaitSpinBudget = std::chrono::microseconds(200);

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

    class CoroBase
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

        template <typename ReturnType>
        friend class CoroBundleAwaiter;

        friend void DetachAndRunCoroutine(CoroBase &&) noexcept;

        std::coroutine_handle<> m_CoroutineHandle = {};
        ThreadContextType m_CoroutineType = {};
        std::coroutine_handle<> m_ReturnHandle = {};
        ThreadContextType m_ReturnType = {};
        JobCompletionTrackingInfo * m_IncrementCounters = nullptr;
        BinarySemaphore * m_Mutex = nullptr;
        void * m_Promise = nullptr;
        void * m_ResultPtr = nullptr;
        CoroBase ** m_PromiseCoroPtr = nullptr;
        bool m_Started : 1 = false;
        bool m_Complete : 1 = false;
        bool m_Detached : 1 = false;
        bool m_HasReturnValue : 1 = false;
    };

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

    template <typename ReturnType>
    class CoroBundle final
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
            contract_assert(m_OwnedJobs.size() == 0 || m_Completed == true);
        }

        void Reserve(std::size_t count)
        {
            contract_assert(std::this_thread::get_id() == m_OwnerThread);
            contract_assert(!m_Waiting && !m_Completed);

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
            contract_assert(!m_Waiting && !m_Completed);

            // We have to pre-reserve the entire array so we have stable pointers
            contract_assert(m_OwnedJobs.size() < m_OwnedJobs.capacity());

            std::uint32_t prev_count = m_Counters.m_RemainingJobs.fetch_add(1, std::memory_order_relaxed);
            contract_assert((prev_count & JobCompletionTrackingInfo::CountMask) < JobCompletionTrackingInfo::CountMask);
            CoroBase & list_coro = m_OwnedJobs.emplace_back(std::forward<CoroBase>(coro));
            list_coro.RunFromList(&m_Counters);
        }

        /**
         * @brief Waits for all jobs in the list to complete.
         */
        void WaitForCompletion() noexcept
        {
            contract_assert(GetCurrentThreadContext() == ThreadContextType::Main);
            contract_assert(std::this_thread::get_id() == m_OwnerThread);
            contract_assert(!m_Waiting && !m_Completed);

            if (m_OwnedJobs.empty())
            {
                return;
            }

            m_Waiting = true;
            const auto spin_deadline = std::chrono::steady_clock::now() + MainThreadWaitSpinBudget;

            while (!IsComplete())
            {
                if (RunMainThreadJobsIfNeeded())
                {
                    continue;
                }

                std::atomic_uint32_t & wake = GetMainThreadWakeWord();
                std::uint32_t seen = wake.load(std::memory_order_acquire);
                std::uint32_t remaining = m_Counters.SetWakeMainThreadBit();
                SetMainThreadWaiting(true);

                std::atomic_thread_fence(std::memory_order_seq_cst);
                if ((remaining & JobCompletionTrackingInfo::CountMask) != 0 && IsMainThreadQueueEmpty())
                {
                    while (wake.load(std::memory_order_acquire) == seen &&
                        std::chrono::steady_clock::now() < spin_deadline)
                    {
                        MonitorAddr(&wake);

                        if (wake.load(std::memory_order_acquire) != seen)
                        {
                            break;
                        }

                        static constexpr std::uint32_t MainThreadMonitorCycles = 150000;
                        WaitForAddr(MainThreadMonitorCycles);
                    }

                    wake.wait(seen, std::memory_order_acquire);
                }

                m_Counters.ClearWakeMainThreadBit();
                SetMainThreadWaiting(false);
            }

            m_Waiting = false;
            m_Completed = true;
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

        bool IsComplete() const noexcept
        {
            return (m_Counters.m_RemainingJobs.load(std::memory_order_acquire) &
                    JobCompletionTrackingInfo::CountMask) == 0;
        }

        CoroBundleAwaiter<ReturnType> operator co_await() noexcept
        {
            contract_assert(std::this_thread::get_id() == m_OwnerThread);
            contract_assert(!m_Waiting && !m_Completed);
            m_Waiting = true;
            return CoroBundleAwaiter<ReturnType>(*this);
        }

    private:
        friend class CoroBundleAwaiter<ReturnType>;

        Vector<CoroBase> m_OwnedJobs;
        JobCompletionTrackingInfo m_Counters;
        std::thread::id m_OwnerThread;   // only touched by the owner, so these need no synchronization
        bool m_Waiting = false;
        bool m_Completed = false;

        CoroBase m_ContinuationCoro;
    };

    template <typename ReturnType>
    class CoroBundleAwaiter
    {
    public:
        explicit CoroBundleAwaiter(CoroBundle<ReturnType> & coro_bundle) noexcept
            : m_Bundle(coro_bundle)
        {

        }

        bool await_ready() const noexcept
        {
            return (m_Bundle.m_Counters.m_RemainingJobs.load(std::memory_order_acquire) & JobCompletionTrackingInfo::CountMask) == 0;
        }

        bool await_suspend(std::coroutine_handle<> coroutine_handle) const noexcept
        {
            m_Bundle.m_ContinuationCoro.m_ReturnHandle = coroutine_handle;
            m_Bundle.m_ContinuationCoro.m_ReturnType = GetCurrentThreadContext();
            m_Bundle.m_ContinuationCoro.m_Complete = true;

            m_Bundle.m_Counters.m_Continuation = &m_Bundle.m_ContinuationCoro;

            std::uint32_t prev_val = m_Bundle.m_Counters.SetResumeContinuationBit();

            if ((prev_val & JobCompletionTrackingInfo::CountMask) == 0)
            {
                m_Bundle.m_Counters.ClearResumeContinuationBit();
                return false;
            }

            return true;
        }

        void await_resume() const noexcept
        {
            m_Bundle.m_Completed = true;
            m_Bundle.m_Waiting = false;
        }

    private:
        CoroBundle<ReturnType> & m_Bundle;
    };

    export template <typename ReturnType = void>
    using JobCoro = Coro<ReturnType, ThreadContextType::Job>;

    export template <typename ReturnType = void>
    using BackgroundTask = Coro<ReturnType, ThreadContextType::Background>;

    export template <typename ReturnType = void>
    using MainThreadTask = Coro<ReturnType, ThreadContextType::Main>;

    export template <typename ReturnType = void>
    using FreeTypeTask = Coro<ReturnType, ThreadContextType::FreeType>;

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

    export template <ThreadContextType Type>
    void RunCoro(Coro<void, Type> && coro)
    {
        // Make sure we can do a slicing move from the coro type into a CoroBase
        static_assert(CoroHasNoOwnDataMembers(^^Coro<void, Type>));
        static_assert(CoroHasNoUserProvidedSpecialMembers(^^Coro<void, Type>));
        DetachAndRunCoroutine(std::move(coro));
    }
}

