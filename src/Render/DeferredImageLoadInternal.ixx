module;

#include <new>
#include <utility>
#include <coroutine>

module YT:DeferredImageLoadInternal;

import :DeferredImageLoad;

namespace YT
{
    class DeferredImageLoadInternal
    {
    public:
        static void Start()
        {
            DeferredImageLoad::Start();
        }

        static void Finalize()
        {
            DeferredImageLoad::Finalize();
        }
    };

}
