
module;

#include <mutex>

export module YT:WorkerThreadQueue;

import :Types;
import :JobTypes;
import :MultiProducerSingleConsumer;

namespace YT
{
    export class WorkerThreadQueue
    {
    public:
        explicit WorkerThreadQueue(ThreadContextType thread_context_type);

        void PushWork(Function<void()> && work) noexcept;
        int TryExecuteWork() noexcept;

        [[nodiscard]] ThreadContextType GetThreadContextType() const noexcept;
    private:

        ThreadContextType m_ThreadContextType;
        // Recursive so the consuming thread can drain the queue again from inside a work item
        // (e.g. a resumed job that blocks in a nested CoroBundle::WaitForCompletion). Other threads
        // are still excluded, which keeps the queue single-consumer.
        std::recursive_mutex m_Mutex;
        MultiProducerSingleConsumer<Function<void()>, 2048> m_Queue;
    };
}
