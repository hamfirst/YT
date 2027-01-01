export module YT:StagingBufferAllocation;

import std;
import vulkan;

import :Types;

namespace YT
{
    class StagingBuffer;

    export class StagingBufferAllocation
    {
    public:
        StagingBufferAllocation() = default;
        StagingBufferAllocation(StagingBuffer * staging_buffer, std::uint64_t offset, Span<std::byte> data);

        StagingBufferAllocation(const StagingBufferAllocation&) = delete;
        StagingBufferAllocation& operator=(const StagingBufferAllocation&) = delete;

        StagingBufferAllocation(StagingBufferAllocation && rhs) noexcept;
        StagingBufferAllocation& operator=(StagingBufferAllocation && rhs) noexcept;

        ~StagingBufferAllocation();

        void WriteToBuffer(Span<const std::byte> data);

        [[nodiscard]] vk::Buffer GetBuffer() const noexcept;
        [[nodiscard]] std::uint64_t GetOffset() const noexcept;
        [[nodiscard]] std::uint64_t GetSize() const noexcept;

        [[nodiscard]] bool IsValid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept;

        void Release();

    private:

        StagingBuffer * m_Buffer = nullptr;
        std::uint64_t m_Offset = 0;
        Span<std::byte> m_Data;
    };

}
