module YT:DeferredFontLoadInternal;

import std;

import :FontTypes;
import :DeferredFontLoad;

namespace YT
{
    class DeferredFontLoadInternal
    {
    public:
        static void Start()
        {
            DeferredFontLoad::Start();
        }

        static void Finalize()
        {
            DeferredFontLoad::Finalize();
        }
    };

}
