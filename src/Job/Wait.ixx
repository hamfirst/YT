module;

#include <xmmintrin.h>

#include "WaitImpl.h"

export module YT:Wait;

import std;

namespace YT
{
    export void (*MonitorAddr)(const void *) = MonitorFallback;
    export void (*WaitForAddr)(std::uint32_t) = WaitFallback;

    /// Spin-loop hint: frees pipeline resources for the sibling hyperthread and avoids the
    /// memory-order mis-speculation flush when the spun-on value changes.
    export inline void CpuPause() noexcept
    {
        _mm_pause();
    }

    export void InitWait()
    {
        if (SupportsIntelWait())
        {
            MonitorAddr = MonitorIntel;
            WaitForAddr = WaitIntel;
        }
        else if (SupportsAmdWait())
        {
            MonitorAddr = MonitorAmd;
            WaitForAddr = WaitAmd;
        }
    }

}
