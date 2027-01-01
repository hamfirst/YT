module YT:QuadRenderImpl;

import std;

import :RenderManager;
import :RenderTypes;
import :RenderReflect;
import :QuadRender;
import :QuadShaderSource;
import :DeferredQuadShader;
import :DeferredQuadShaderInternal;

namespace YT
{
    bool QuadRender::CreateQuadRender(const ApplicationInitInfo & init_info) noexcept
    {
        try
        {
            g_QuadRender = MakeUnique<QuadRender>(init_info);
            return true;
        }
        catch (const Exception & e)
        {
            FatalPrint("Error creating render quad: {}", e.what());
        }
        catch (...)
        {
            FatalPrint("Unknown exception creating render quad");
        }

        return false;
    }

    QuadRender::QuadRender([[maybe_unused]] const ApplicationInitInfo & init_info)
    {
        RegisterShaderType<QuadRenderData>();
        m_QuadBufferTypeId = RegisterShaderBufferStruct<QuadData>(64 * 1024);

        if (!g_RenderManager->CompileShader(QuadVertexShaderSource,
            ShaderType::Vertex, "QuadShader_VS", m_ConsecutiveVertexShaderBinary, "mainConsecutive"))
        {
            throw Exception("Failed to compile consecutive quad vertex shader code");
        }

        if (!g_RenderManager->CompileShader(QuadVertexShaderSource,
            ShaderType::Vertex, "QuadShader_VS", m_IndexedVertexShaderBinary, "mainIndexed"))
        {
            throw Exception("Failed to compile indexed quad vertex shader code");
        }

        g_RenderManager->RegisterShader(m_ConsecutiveVertexShaderBinary.data(), m_ConsecutiveVertexShaderBinary.size());
        g_RenderManager->RegisterShader(m_IndexedVertexShaderBinary.data(), m_IndexedVertexShaderBinary.size());

        g_RenderManager->GetPreRenderDelegate().BindNoValidityCheck([this]() { UpdateShader(); });
    }

    BufferTypeId QuadRender::GetQuadBufferTypeId() const noexcept
    {
        return m_QuadBufferTypeId;
    }

    MaybeInvalid<PSOHandle> QuadRender::GetQuadConsecutivePSOHandle() const noexcept
    {
        return m_ConsecutivePSOHandle;
    }

    MaybeInvalid<PSOHandle> QuadRender::GetQuadIndexedPSOHandle() const noexcept
    {
        return m_IndexedPSOHandle;
    }

    void QuadRender::UpdateShader() noexcept
    {
        if (m_NeedsRecompile)
        {
            if (Recompile())
            {
                PSOCreateInfo pso_info;
                pso_info.m_VertexShader = m_ConsecutiveVertexShaderBinary;
                pso_info.m_VertexShaderEntryPoint = "mainConsecutive";
                pso_info.m_FragmentShader = m_FragmentShaderBinary;
                pso_info.m_PushConstantsSize = sizeof(QuadRenderData);
                m_ConsecutivePSOHandle = g_RenderManager->RegisterPSO(pso_info);

                pso_info.m_VertexShader = m_IndexedVertexShaderBinary;
                pso_info.m_VertexShaderEntryPoint = "mainIndexed";
                m_IndexedPSOHandle = g_RenderManager->RegisterPSO(pso_info);
            }
            m_NeedsRecompile = false;
        }
    }

    bool QuadRender::Recompile() noexcept
    {
        const Vector<DeferredQuadShader *> shaders = DeferredQuadShaderInternal::GetSortedShaders();
        const String shader = ComposeQuadFragmentShader(shaders);

        if (!m_FragmentShaderBinary.empty())
        {
            g_RenderManager->UnregisterShader(reinterpret_cast<std::uint8_t*>(m_FragmentShaderBinary.data()));
        }

        m_FragmentShaderBinary.clear();
        if (!g_RenderManager->CompileShader(shader,
            ShaderType::Fragment, "QuadShader_FS", m_FragmentShaderBinary))
        {
            FatalPrint("Failed to compile quad shader code");
            return false;
        }

        g_RenderManager->RegisterShader(reinterpret_cast<std::uint8_t *>(m_FragmentShaderBinary.data()),
            m_FragmentShaderBinary.size() * sizeof(m_FragmentShaderBinary[0]));
        return true;
    }
}
