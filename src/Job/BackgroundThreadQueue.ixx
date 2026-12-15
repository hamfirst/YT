
export module YT:BackgroundThreadQueue;

import std;

import :Types;
import :JobTypes;
import :MultiProducerSingleConsumer;

namespace YT
{
    export class BackgroundThreadQueue
    {
    public:
        explicit BackgroundThreadQueue(ThreadContextType thread_context_type);

        void PushWork(Function<void()> && work) noexcept;
        int TryExecuteWork() noexcept;

        [[nodiscard]] ThreadContextType GetThreadContextType() const noexcept;

    private:

        ThreadContextType m_ThreadContextType;
        Mutex m_Mutex;
        MultiProducerSingleConsumer<Function<void()>, 2048> m_Queue;
    };
}
