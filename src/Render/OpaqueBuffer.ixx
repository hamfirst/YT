module;

#include <cstddef>

export module YT:OpaqueBuffer;

namespace YT
{
    export class OpaqueBuffer
    {
    public:
        using DeleterType = void (*)(const void *);

        OpaqueBuffer() = default;
        OpaqueBuffer(const void * obj_ptr, const void * data_ptr, std::size_t size, DeleterType deleter) noexcept
            : m_ObjPtr(obj_ptr), m_DataPtr(data_ptr), m_Size(size), m_Deleter(deleter)
        {

        }

        OpaqueBuffer(const OpaqueBuffer & rhs) = delete;

        OpaqueBuffer(OpaqueBuffer && rhs) noexcept
        {
            m_ObjPtr = rhs.m_ObjPtr;
            m_DataPtr = rhs.m_DataPtr;
            m_Size = rhs.m_Size;
            m_Deleter = rhs.m_Deleter;

            rhs.m_ObjPtr = nullptr;
            rhs.m_DataPtr = nullptr;
            rhs.m_Size = 0;
            rhs.m_Deleter = nullptr;
        }

        OpaqueBuffer & operator = (const OpaqueBuffer & rhs) = delete;
        OpaqueBuffer & operator = (OpaqueBuffer && rhs) noexcept
        {
            if (m_ObjPtr)
            {
                m_Deleter(m_ObjPtr);
            }

            m_ObjPtr = rhs.m_ObjPtr;
            m_DataPtr = rhs.m_DataPtr;
            m_Size = rhs.m_Size;
            m_Deleter = rhs.m_Deleter;

            rhs.m_ObjPtr = nullptr;
            rhs.m_DataPtr = nullptr;
            rhs.m_Size = 0;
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

        [[nodiscard]] const void * GetData() const noexcept { return m_DataPtr; }
        [[nodiscard]] std::size_t GetSize() const noexcept { return m_Size; }

    private:
        const void * m_ObjPtr = nullptr;
        const void * m_DataPtr = nullptr;
        std::size_t m_Size = 0;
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
