
export module YT:ThreadHelpers;

import std;

import :Types;

namespace YT
{
    export enum class ThreadPriority
    {
        Normal = 0,
        Highest,
        High,
        Low,
        Idle,
    };

    export void SetCurrentThreadPriority(ThreadPriority priority) noexcept;
    export void SetCurrentThreadName(StringView name) noexcept;
}
