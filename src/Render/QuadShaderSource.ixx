module YT:QuadShaderSource;

import std;

import :Types;
import :RenderTypes;
import :DeferredQuadShader;

namespace YT
{
    constexpr char QuadVertexShaderData[] =
    {
#embed "../../shaders/Quad/Quad.qvert"
    };

    constexpr char QuadHeaderFragmentShaderData[] =
    {
#embed "../../shaders/Quad/Header.qfrag"
    };

    constexpr char QuadMainFragmentShaderData[] =
    {
#embed "../../shaders/Quad/Main.qfrag"
    };

    constexpr char QuadFooterFragmentShaderData[] =
    {
#embed "../../shaders/Quad/Footer.qfrag"
    };

    constexpr StringView QuadVertexShaderSource(QuadVertexShaderData, sizeof(QuadVertexShaderData));

    [[nodiscard]] String ComposeQuadFragmentShader(Span<DeferredQuadShader * const> shaders) noexcept
    {
        constexpr StringView header(QuadHeaderFragmentShaderData, sizeof(QuadHeaderFragmentShaderData));
        constexpr StringView main(QuadMainFragmentShaderData, sizeof(QuadMainFragmentShaderData));
        constexpr StringView footer(QuadFooterFragmentShaderData, sizeof(QuadFooterFragmentShaderData));

        String shader(header);
        for (const DeferredQuadShader * quad_shader : shaders)
        {
            shader += quad_shader->GetShaderCode();
            shader += "\n\n";
        }

        shader += main;

        for (const DeferredQuadShader * quad_shader : shaders)
        {
            shader += Format("case {}: o_color = {}(global_data, quad_data); return;\n",
                quad_shader->GetTypeId().m_QuadRenderTypeIndex, quad_shader->GetFunctionName());
        }

        shader += footer;
        return shader;
    }
}
