module YT:DeferredQuadShaderImpl;

import std;

import :Types;
import :RenderTypes;
import :DeferredQuadShader;

namespace YT
{
    DeferredQuadShader::DeferredQuadShader(StringView function_name, StringView shader_code) noexcept
        : m_FunctionName(function_name)
        , m_ShaderCode(shader_code)
    {
        contract_assert(GDeferredQuadShaderState == DeferredQuadShaderState::PreStartup &&
            "DeferredQuadShader must be a global; quad shaders have already been composed");

        m_Next = GDeferredQuadShaderHead;
        GDeferredQuadShaderHead = this;
    }

    DeferredQuadShader::~DeferredQuadShader() noexcept
    {
        UnlinkFrom(GDeferredQuadShaderHead);
    }

    MaybeInvalid<QuadRenderTypeId> DeferredQuadShader::GetTypeId() const noexcept
    {
        return m_TypeId;
    }

    StringView DeferredQuadShader::GetFunctionName() const noexcept
    {
        return m_FunctionName;
    }

    StringView DeferredQuadShader::GetShaderCode() const noexcept
    {
        return m_ShaderCode;
    }

    Vector<DeferredQuadShader *> DeferredQuadShader::CollectSorted() noexcept
    {
        Vector<DeferredQuadShader *> shaders;
        for (DeferredQuadShader * ptr = GDeferredQuadShaderHead; ptr != nullptr; ptr = ptr->m_Next)
        {
            shaders.emplace_back(ptr);
        }

        std::ranges::sort(shaders, {}, &DeferredQuadShader::m_FunctionName);
        return shaders;
    }

    void DeferredQuadShader::Start() noexcept
    {
        contract_assert(GDeferredQuadShaderState == DeferredQuadShaderState::PreStartup);
        GDeferredQuadShaderState = DeferredQuadShaderState::Started;

        Vector<DeferredQuadShader *> shaders = CollectSorted();

        contract_assert(std::ranges::adjacent_find(shaders, {}, &DeferredQuadShader::m_FunctionName) == shaders.end() &&
            "Duplicate quad shader function name");

        for (std::size_t index = 0; index < shaders.size(); ++index)
        {
            shaders[index]->m_TypeId = QuadRenderTypeId{ .m_QuadRenderTypeIndex = static_cast<int>(index + 1) };
        }
    }

    void DeferredQuadShader::UnlinkFrom(DeferredQuadShader *& head) noexcept
    {
        for (DeferredQuadShader ** link = &head; *link != nullptr; link = &(*link)->m_Next)
        {
            if (*link == this)
            {
                *link = m_Next;
                m_Next = nullptr;
                return;
            }
        }
    }
}
