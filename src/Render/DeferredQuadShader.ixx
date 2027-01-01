export module YT:DeferredQuadShader;

import std;

import :Types;
import :RenderTypes;

namespace YT
{
    enum class DeferredQuadShaderState
    {
        PreStartup,
        Started,
    };

    export class DeferredQuadShader;

    constinit DeferredQuadShader * GDeferredQuadShaderHead = nullptr;
    DeferredQuadShaderState GDeferredQuadShaderState = DeferredQuadShaderState::PreStartup;

    export class DeferredQuadShader
    {
    public:
        DeferredQuadShader(StringView function_name, StringView shader_code) noexcept;

        DeferredQuadShader(const DeferredQuadShader &) = delete;
        DeferredQuadShader(DeferredQuadShader &&) = delete;
        DeferredQuadShader & operator=(const DeferredQuadShader &) = delete;
        DeferredQuadShader & operator=(DeferredQuadShader &&) = delete;

        ~DeferredQuadShader() noexcept;

        [[nodiscard]] MaybeInvalid<QuadRenderTypeId> GetTypeId() const noexcept;
        [[nodiscard]] StringView GetFunctionName() const noexcept;
        [[nodiscard]] StringView GetShaderCode() const noexcept;

    private:
        friend class DeferredQuadShaderInternal;

        [[nodiscard]] static Vector<DeferredQuadShader *> CollectSorted() noexcept;
        static void Start() noexcept;

        void UnlinkFrom(DeferredQuadShader *& head) noexcept;

    private:
        StringView m_FunctionName;
        StringView m_ShaderCode;
        QuadRenderTypeId m_TypeId{};
        DeferredQuadShader * m_Next = nullptr;
    };
}
