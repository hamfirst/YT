module YT:DeferredQuadShaderInternal;

import std;

import :Types;
import :DeferredQuadShader;

namespace YT
{
    class DeferredQuadShaderInternal
    {
    public:
        static void Start() noexcept
        {
            DeferredQuadShader::Start();
        }

        [[nodiscard]] static Vector<DeferredQuadShader *> GetSortedShaders() noexcept
        {
            return DeferredQuadShader::CollectSorted();
        }
    };
}
