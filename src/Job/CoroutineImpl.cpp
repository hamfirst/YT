module YT:CoroutineImpl;

import std;

import :Types;
import :JobTypes;
import :Coroutine;
import :JobManager;
import :BackgroundTaskManager;
import :FileMapper;
import :WorkerThread;
import :FixedBlockAllocator;
import :Wait;

namespace YT
{
    thread_local ThreadContextType g_ThreadContextType = ThreadContextType::Unknown;
    thread_local std::coroutine_handle<> g_SynchronousCoroutineHandle = {};

    std::atomic_uint32_t g_DetachedCoroCount = 0;

    static constexpr std::size_t MaxCoroAllocSize = 128;
    ThreadCachedFixedBlockAllocator<std::uint64_t[MaxCoroAllocSize / 8], 4096, 65536> g_CoroAllocator;

    ThreadContextType GetCurrentThreadContext() noexcept
    {
        return g_ThreadContextType;
    }

    void SetCurrentThreadContext(ThreadContextType context) noexcept
    {
        g_ThreadContextType = context;
    }

    void MakeThreadLocalCoroutineAllocator() noexcept
    {
        g_CoroAllocator.MakeLocalAllocator();
    }

    OptionalPtr<void> AllocateCoroutine(std::size_t size, [[maybe_unused]] std::align_val_t alignment) noexcept
    {
#if defined(__SANITIZE_ADDRESS__)
        // Under ASan, every frame comes straight from the system allocator instead of the pool, so
        // ASan sees each one: use-after-free (with its quarantine), overflows (redzones) and leaked
        // frames are all reported. The pool hands out blocks ASan can't track individually.
        const std::size_t align = std::max(static_cast<std::size_t>(alignment), alignof(std::max_align_t));
        const std::size_t rounded_size = (size + align - 1) & ~(align - 1);   // aligned_alloc needs a multiple
        return std::aligned_alloc(align, rounded_size);
#endif

        void * p;
        if (size <= MaxCoroAllocSize)
        {
            p = g_CoroAllocator.Allocate();
        }
        else
        {
            p = std::malloc(size);
        }
        return p;
    }

    void FreeCoroutine(void * ptr, std::size_t size) noexcept
    {
#if defined(__SANITIZE_ADDRESS__)
        (void)size;
        std::free(ptr);
        return;
#endif

        if (size <= MaxCoroAllocSize)
        {
            g_CoroAllocator.Free(ptr);
            return;
        }

        std::free(ptr);
    }

    bool RunMainThreadJobsIfNeeded() noexcept
    {
        return g_MainThreadQueue.TryExecuteWork() > 0;
    }

    std::atomic_uint32_t & GetMainThreadWakeWord() noexcept
    {
        return g_MainThreadQueue.GetWakeWord();
    }

    void SetMainThreadWaiting(bool is_waiting) noexcept
    {
        g_MainThreadQueue.SetWaiting(is_waiting);
    }

    bool IsMainThreadQueueEmpty() noexcept
    {
        return g_MainThreadQueue.IsEmpty();
    }

    void WakeMainThread() noexcept
    {
        g_MainThreadQueue.WakeWaiter();
    }

    void SetSynchronousCoroutineHandle(std::coroutine_handle<> handle) noexcept
    {
        contract_assert(!g_SynchronousCoroutineHandle);
        g_SynchronousCoroutineHandle = handle;
    }

    void ExecuteSynchronousCoroutineIfNeeded() noexcept
    {
        while (std::coroutine_handle<> handle = std::exchange(g_SynchronousCoroutineHandle, {}))
        {
            handle.resume();
        }
    }

    void DetachAndRunCoroutine(CoroBase && coro, JobCompletionTrackingInfo * counters) noexcept
    {
        CoroBase * new_coro = new CoroBase(std::move(coro));
        new_coro->m_Detached = true;
        new_coro->m_IncrementCounters = counters;
        g_DetachedCoroCount.fetch_add(1, std::memory_order_relaxed);
        new_coro->ScheduleForward();
    }

    void WaitForDetachedCoroutines() noexcept
    {
        contract_assert(GetCurrentThreadContext() == ThreadContextType::Main);
        while (g_DetachedCoroCount.load(std::memory_order_acquire) != 0)
        {
            RunMainThreadJobsIfNeeded();
            std::this_thread::yield();
        }
    }

    CoroBase::CoroBase(CoroBase && rhs) noexcept
        : m_CoroutineHandle(std::exchange(rhs.m_CoroutineHandle, {}))
        , m_ReturnHandle(std::exchange(rhs.m_ReturnHandle, {}))
        , m_IncrementCounters(std::exchange(rhs.m_IncrementCounters, nullptr))
        , m_Mutex(std::exchange(rhs.m_Mutex, nullptr))
        , m_Promise(std::exchange(rhs.m_Promise, nullptr))
        , m_ResultPtr(std::exchange(rhs.m_ResultPtr, nullptr))
        , m_PromiseCoroPtr(std::exchange(rhs.m_PromiseCoroPtr, nullptr))
        , m_CoroutineType(std::exchange(rhs.m_CoroutineType, ThreadContextType::Unknown))
        , m_ReturnType(std::exchange(rhs.m_ReturnType, ThreadContextType::Unknown))
    {
        contract_assert(!rhs.m_Started);
        // Bit-fields cannot bind to `std::exchange` reference parameters.
        m_Started = rhs.m_Started;
        m_Complete = rhs.m_Complete;
        m_Detached = rhs.m_Detached;
        m_HasReturnValue = rhs.m_HasReturnValue;
        rhs.m_Started = false;
        rhs.m_Complete = false;
        rhs.m_Detached = false;
        rhs.m_HasReturnValue = false;

        if (m_PromiseCoroPtr)
        {
            *m_PromiseCoroPtr = this;
        }
    }

    CoroBase & CoroBase::operator= (CoroBase && rhs) noexcept
    {
        if (this != &rhs)
        {
            contract_assert(!m_Started && !rhs.m_Started);

            if (m_CoroutineHandle)
            {
                m_CoroutineHandle.destroy();
            }

            m_CoroutineHandle = std::exchange(rhs.m_CoroutineHandle, {});
            m_CoroutineType = std::exchange(rhs.m_CoroutineType, ThreadContextType::Unknown);
            m_ReturnHandle = std::exchange(rhs.m_ReturnHandle, {});
            m_ReturnType = std::exchange(rhs.m_ReturnType, ThreadContextType::Unknown);
            m_IncrementCounters = std::exchange(rhs.m_IncrementCounters, nullptr);
            m_Mutex = std::exchange(rhs.m_Mutex, nullptr);
            m_Promise = std::exchange(rhs.m_Promise, nullptr);
            m_ResultPtr = std::exchange(rhs.m_ResultPtr, nullptr);
            m_PromiseCoroPtr = std::exchange(rhs.m_PromiseCoroPtr, nullptr);
            // Bit-fields cannot bind to `std::exchange` reference parameters.
            m_Started = rhs.m_Started;
            m_Complete = rhs.m_Complete;
            m_Detached = rhs.m_Detached;
            m_HasReturnValue = rhs.m_HasReturnValue;
            rhs.m_Started = false;
            rhs.m_Complete = false;
            rhs.m_Detached = false;
            rhs.m_HasReturnValue = false;

            if (m_PromiseCoroPtr)
            {
                *m_PromiseCoroPtr = this;
            }
        }

        return *this;
    }

    CoroBase::~CoroBase()
    {
        if (m_CoroutineHandle)
        {
            m_CoroutineHandle.destroy();
        }
    }

    void CoroBase::Resume() const noexcept
    {
        if (!m_Complete)
        {
            if (m_CoroutineHandle)
            {
                contract_assert(!m_HasReturnValue);

                m_CoroutineHandle.resume();
            }
        }
        else if (m_ReturnHandle)
        {
            m_ReturnHandle.resume();
        }

        ExecuteSynchronousCoroutineIfNeeded();
    }

    void CoroBase::RunFromList(JobCompletionTrackingInfo * tracking_block) noexcept
    {
        m_IncrementCounters = tracking_block;

        ScheduleForward();
    }

    void CoroBase::RunSynchronous()
    {
        BinarySemaphore mutex(0);
        m_Mutex = &mutex;

        ScheduleForward();

        while (!mutex.try_acquire())
        {
            RunMainThreadJobsIfNeeded();
        }

        m_Mutex = nullptr;
    }

    void CoroBase::EnqueueCoroutineResume() noexcept
    {
        Schedule(m_CoroutineType, m_CoroutineHandle, true);
    }

    void CoroBase::ScheduleForward() noexcept
    {
        contract_assert(!m_Started);
        m_Started = true;

        m_ReturnType = GetCurrentThreadContext();

        Schedule(m_CoroutineType, m_CoroutineHandle, true);
        ExecuteSynchronousCoroutineIfNeeded();
    }

    void CoroBase::ScheduleBackward() noexcept
    {
        contract_assert(!m_Complete);
        m_Complete = true;
        Schedule(m_ReturnType, m_ReturnHandle, false);
    }

    void CoroBase::FinalSuspend() noexcept
    {
        auto mutex = m_Mutex;
        auto counters = m_IncrementCounters;
        bool detached = m_Detached;

        CoroBase * p_this = this;

        ScheduleBackward();

        // At this point, the coroutine might actually be deleted, so don't reference any member variables after

        if (mutex)
        {
            mutex->release(); // unlock
        }

        if (counters)
        {
            std::uint32_t prev_value = counters->m_RemainingJobs.fetch_sub(1, std::memory_order_acq_rel);

            if ((prev_value & JobCompletionTrackingInfo::CountMask) == 1)
            {
                if(prev_value & JobCompletionTrackingInfo::ResumeContinuationBit)
                {
                    counters->m_Continuation->Schedule(
                        counters->m_Continuation->m_ReturnType,
                        counters->m_Continuation->m_ReturnHandle, false);
                }
                else if (prev_value & JobCompletionTrackingInfo::WakeMainThreadBit)
                {
                    WakeMainThread();
                }
            }
        }

        if (detached)
        {
            delete p_this;
            g_DetachedCoroCount.fetch_sub(1, std::memory_order_release);
        }
    }

    void * CoroBase::GetResultPtr() noexcept
    {
        return m_ResultPtr;
    }

    const void * CoroBase::GetResultPtr() const noexcept
    {
        return m_ResultPtr;
    }

    void CoroBase::Schedule(ThreadContextType thread_context, std::coroutine_handle<> coroutine, bool allow_sync_resume) noexcept
    {
        auto TrySyncResume = [&]()
        {
            if (allow_sync_resume)
            {
                Resume();
            }
            else
            {
                SetSynchronousCoroutineHandle(coroutine);
            }
        };

        if (coroutine)
        {
            if (thread_context == ThreadContextType::Main && GetCurrentThreadContext() == ThreadContextType::Main)
            {
                TrySyncResume();
            }
            else if (thread_context == ThreadContextType::Job)
            {
                g_JobManager->PushJob(*this);
            }
            else if (thread_context == ThreadContextType::Main)
            {
                g_MainThreadQueue.PushWork([this] { Resume(); });
            }
            else if (thread_context == ThreadContextType::Background)
            {
                g_BackgroundTaskManager->PushWork([this] { Resume(); });
            }
            else if (thread_context == ThreadContextType::FileMapper)
            {
                g_FileMapper->PushCoro(this);
            }
            else if (thread_context == ThreadContextType::FreeType)
            {
                g_FreeTypeThreadQueue.PushWork([this] { Resume(); });
            }
            else if (thread_context == ThreadContextType::AnyThread)
            {
                TrySyncResume();
            }
            else
            {
                // Not sure where to put this so just go on the main thread queue
                g_MainThreadQueue.PushWork([this] { Resume(); });
            }
        }
    }

    bool CoroCompletionTracker::IsComplete() const noexcept
    {
        return (m_Counters.m_RemainingJobs.load(std::memory_order_acquire) &
                JobCompletionTrackingInfo::CountMask) == 0;
    }

    CoroCompletionTracker::~CoroCompletionTracker()
    {
        contract_assert(IsComplete() && "Coroutine tracker destroyed with jobs still running");
    }

    JobCompletionTrackingInfo * CoroCompletionTracker::AddJob() noexcept
    {
        std::uint32_t prev_count = m_Counters.m_RemainingJobs.fetch_add(1, std::memory_order_relaxed);
        contract_assert((prev_count & JobCompletionTrackingInfo::CountMask) < JobCompletionTrackingInfo::CountMask);
        return &m_Counters;
    }

    bool CoroCompletionTracker::HasWaitStarted() const noexcept
    {
        return m_WaitStarted.load(std::memory_order_relaxed);
    }

    void CoroCompletionTracker::WaitOnMainThread() noexcept
    {
        contract_assert(GetCurrentThreadContext() == ThreadContextType::Main);
        BeginWait();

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
    }

    CoroCompletionAwaiter CoroCompletionTracker::MakeAwaiter() noexcept
    {
        BeginWait();
        return CoroCompletionAwaiter(*this);
    }

    void CoroCompletionTracker::BeginWait() noexcept
    {
        // Not inside the contract: the predicate may be skipped or evaluated more than once
        const bool wait_already_started = m_WaitStarted.exchange(true, std::memory_order_relaxed);
        contract_assert(!wait_already_started && "Only one wait is allowed on a bundle or counter");
    }

    bool CoroCompletionAwaiter::await_ready() const noexcept
    {
        return m_Tracker.IsComplete();
    }

    bool CoroCompletionAwaiter::await_suspend(std::coroutine_handle<> coroutine_handle) const noexcept
    {
        CoroBase & carrier = m_Tracker.m_ContinuationCoro;
        carrier.m_ReturnHandle = coroutine_handle;
        carrier.m_ReturnType = GetCurrentThreadContext();
        carrier.m_Complete = true;

        m_Tracker.m_Counters.m_Continuation = &carrier;

        std::uint32_t prev_val = m_Tracker.m_Counters.SetResumeContinuationBit();

        if ((prev_val & JobCompletionTrackingInfo::CountMask) == 0)
        {
            // Every job finished before we advertised: nobody will resume us, so don't suspend
            m_Tracker.m_Counters.ClearResumeContinuationBit();
            return false;
        }

        // Suspended: the last job may already be resuming us, so don't touch the tracker after this
        return true;
    }

}
