module YT:DeferredImageLoadInternal;

import std;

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
