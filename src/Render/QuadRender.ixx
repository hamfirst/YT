module YT:QuadRender;

import std;

import :RenderManager;
import :RenderTypes;
import :RenderReflect;

namespace YT
{
    class QuadRender
    {
    public:

        static bool CreateQuadRender(const ApplicationInitInfo & init_info) noexcept;

        explicit QuadRender(const ApplicationInitInfo & init_info);

        [[nodiscard]] BufferTypeId GetQuadBufferTypeId() const noexcept;
        [[nodiscard]] MaybeInvalid<PSOHandle> GetQuadConsecutivePSOHandle() const noexcept;
        [[nodiscard]] MaybeInvalid<PSOHandle> GetQuadIndexedPSOHandle() const noexcept;

    private:
        void UpdateShader() noexcept;
        bool Recompile() noexcept;

    private:

        BufferTypeId m_QuadBufferTypeId;
        PSOHandle m_ConsecutivePSOHandle;
        PSOHandle m_IndexedPSOHandle;

        Vector<std::uint8_t> m_ConsecutiveVertexShaderBinary;
        Vector<std::uint8_t> m_IndexedVertexShaderBinary;
        Vector<std::uint8_t> m_FragmentShaderBinary;
        bool m_NeedsRecompile = true;
    };

    UniquePtr<QuadRender> g_QuadRender;
}
