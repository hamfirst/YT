module YT:StagingBufferAllocationImpl;

import std;

import :Types;
import :StagingBufferAllocation;
import :StagingBuffer;

namespace YT
{
    StagingBufferAllocation::StagingBufferAllocation(StagingBuffer * staging_buffer, std::uint64_t offset, Span<std::byte> data)
        : m_Buffer(staging_buffer), m_Offset(offset), m_Data(data)
    {
        m_Buffer->IncUsers();
    }

    StagingBufferAllocation::StagingBufferAllocation(StagingBufferAllocation && rhs) noexcept
    {
        std::swap(m_Buffer, rhs.m_Buffer);
        std::swap(m_Offset, rhs.m_Offset);
        std::swap(m_Data, rhs.m_Data);
    }

    StagingBufferAllocation& StagingBufferAllocation::operator=(StagingBufferAllocation && rhs) noexcept
    {
        if (&rhs == this)
        {
            return *this;
        }

        Release();

        std::swap(m_Buffer, rhs.m_Buffer);
        std::swap(m_Offset, rhs.m_Offset);
        std::swap(m_Data, rhs.m_Data);

        return *this;
    }

    StagingBufferAllocation::~StagingBufferAllocation()
    {
        Release();
    }

    void StagingBufferAllocation::WriteToBuffer(Span<const std::byte> data)
    {
        contract_assert(data.size() <= m_Data.size() && "Data size is too big");
        std::memcpy(m_Data.data(), data.data(), data.size());
    }

    vk::Buffer StagingBufferAllocation::GetBuffer() const noexcept
    {
        return m_Buffer->GetBuffer();
    }

    std::uint64_t StagingBufferAllocation::GetOffset() const noexcept
    {
        return m_Offset;
    }

    std::uint64_t StagingBufferAllocation::GetSize() const noexcept
    {
        return m_Data.size();
    }

    bool StagingBufferAllocation::IsValid() const noexcept
    {
        return m_Buffer != nullptr;
    }

    StagingBufferAllocation::operator bool() const noexcept
    {
        return IsValid();
    }

    void StagingBufferAllocation::Release()
    {
        if (m_Buffer != nullptr)
        {
            m_Buffer->DecUsers();
            m_Buffer = nullptr;
        }
    }
}
