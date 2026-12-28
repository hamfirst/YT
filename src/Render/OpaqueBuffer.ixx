module YT:OpaqueBuffer;

import std;

import :Types;

namespace YT
{
    class OpaqueBuffer
    {
    public:
        using DeleterType = void (*)(void *);

        OpaqueBuffer() = default;
        OpaqueBuffer(void * obj_ptr, Span<const std::byte> data_span, DeleterType deleter) noexcept
            : m_ObjPtr(obj_ptr), m_DataSpan(data_span), m_Deleter(deleter)
        {

        }

        OpaqueBuffer(const OpaqueBuffer & rhs) = delete;

        OpaqueBuffer(OpaqueBuffer && rhs) noexcept
        {
            std::swap(m_ObjPtr, rhs.m_ObjPtr);
            std::swap(m_DataSpan, rhs.m_DataSpan);
            std::swap(m_Deleter, rhs.m_Deleter);
        }

        OpaqueBuffer & operator = (const OpaqueBuffer & rhs) = delete;
        OpaqueBuffer & operator = (OpaqueBuffer && rhs) noexcept
        {
            if (this == &rhs)
            {
                return *this;
            }

            if (m_ObjPtr)
            {
                m_Deleter(m_ObjPtr);
            }

            m_ObjPtr = rhs.m_ObjPtr;
            m_DataSpan = rhs.m_DataSpan;
            m_Deleter = rhs.m_Deleter;

            rhs.m_ObjPtr = nullptr;
            rhs.m_DataSpan = {};
            rhs.m_Deleter = nullptr;

            return *this;
        }

        ~OpaqueBuffer()
        {
            if (m_ObjPtr)
            {
                m_Deleter(m_ObjPtr);
            }
        }

        [[nodiscard]] Span<const std::byte> GetData() const noexcept
        {
            return m_DataSpan;
        }

        [[nodiscard]] std::size_t GetDataSize() const noexcept
        {
            return m_DataSpan.size();
        }

        [[nodiscard]] bool IsValid() const noexcept
        {
            return m_ObjPtr != nullptr;
        }

        [[nodiscard]] operator bool() const noexcept
        {
            return IsValid();
        }

        [[nodiscard]] static OpaqueBuffer CreateFromStaticData(Span<const std::byte> data_span) noexcept
        {
            auto NullDeleter = [](void *) { };
            return OpaqueBuffer(reinterpret_cast<void *>(1ULL), data_span, NullDeleter);
        }

    private:
        void * m_ObjPtr = nullptr;
        Span<const std::byte> m_DataSpan;
        DeleterType m_Deleter = nullptr;
    };

    template <typename T>
    OpaqueBuffer MakeOpaqueBuffer(const T * t, std::size_t size, void (*deleter)(const T *))
    {
        return OpaqueBuffer(t, t, size, reinterpret_cast<void(*)(const void *)>(deleter));
    }

    template <typename T>
    OpaqueBuffer MakeOpaqueBuffer(const T * t, const void * data, std::size_t size, void (*deleter)(const T *))
    {
        return OpaqueBuffer(t, data, size, reinterpret_cast<void(*)(const void *)>(deleter));
    }

}
