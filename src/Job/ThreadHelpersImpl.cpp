
module;

#include <pthread.h>
#include <sched.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <unistd.h>

module YT:ThreadHelpersImpl;

import std;

import :Types;
import :ThreadHelpers;

namespace YT
{
    void SetCurrentThreadPriority(ThreadPriority priority) noexcept
    {
        switch (priority)
        {
            case ThreadPriority::Highest:
                setpriority(PRIO_PROCESS, gettid(), -10);
                break;
            case ThreadPriority::High:
                setpriority(PRIO_PROCESS, gettid(), -5);
                break;
            case ThreadPriority::Normal:
                setpriority(PRIO_PROCESS, gettid(), 0);
                break;
            case ThreadPriority::Low:
                setpriority(PRIO_PROCESS, gettid(), 5);
                break;
            case ThreadPriority::Idle:
                {
                    sched_param param = {};
                    param.sched_priority = 0;
                    sched_setscheduler(0, SCHED_IDLE, &param);
                }
                break;
        }
    }

    void SetCurrentThreadName(StringView name) noexcept
    {
        String name_str = String(name.substr(0, 15));
        pthread_setname_np(pthread_self(), name_str.c_str());
    }
}
