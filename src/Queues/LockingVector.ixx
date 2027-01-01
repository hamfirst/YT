
export module YT:LockingVector;

import std;
import :Types;

namespace YT
{
    template<typename T>
    class LockingVector
    {
    public:
        LockingVector() = default;
        LockingVector(const LockingVector &) = default;
        LockingVector(LockingVector &&) = default;
        LockingVector& operator=(const LockingVector &) = default;
        LockingVector& operator=(LockingVector &&) = default;
        ~LockingVector() = default;

        template <typename ... Args>
        bool Emplace(Args &&... args)
        {
            LockGuard lock(*this);
            EmplaceLocked(std::forward<Args>(args)...);
            return true;
        }

        [[nodiscard]] Vector<T> Drain() noexcept
        {
            LockGuard lock(*this);
            return DrainLocked();
        }

        [[nodiscard]] bool IsEmpty() const
        {
            LockGuard lock(*this);
            return IsEmptyLocked();
        }

        void WithLock(std::invocable auto visitor)
        {
            LockGuard lock(*this);
            visitor();
        }

        template <typename ... Args>
        bool EmplaceLocked(Args &&... args)
        {
            contract_assert(m_IsLocked);
            m_Vector.emplace_back(std::forward<Args>(args)...);
            return true;
        }

        [[nodiscard]] Vector<T> DrainLocked() noexcept
        {
            contract_assert(m_IsLocked);
            Vector<T> result;
            std::swap(result, m_Vector);
            return result;
        }

        [[nodiscard]] bool IsEmptyLocked() const
        {
            contract_assert(m_IsLocked);
            return m_Vector.empty();
        }

        Vector<T> & GetVector() noexcept
        {
            contract_assert(m_IsLocked);
            return m_Vector;
        }

        const Vector<T> & GetVector() const noexcept
        {
            contract_assert(m_IsLocked);
            return m_Vector;
        }

    private:
        struct LockGuard
        {
            LockGuard(const LockingVector & vector) : m_Vector(vector)
            {
                m_Vector.m_Mutex.lock();
                contract_assert(!m_Vector.m_IsLocked);
                m_Vector.m_IsLocked = true;
            }

            ~LockGuard()
            {
                contract_assert(m_Vector.m_IsLocked);
                m_Vector.m_IsLocked = false;
                m_Vector.m_Mutex.unlock();
            }

            const LockingVector & m_Vector;
        };

    private:
        mutable Mutex m_Mutex;
        mutable bool m_IsLocked = false;
        Vector<T> m_Vector;
    };
}