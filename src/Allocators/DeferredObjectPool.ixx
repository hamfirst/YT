export module YT:DeferredObjectPool;

import std;

import :Types;
import :FixedBlockAllocator;

namespace YT
{
    export template <typename T>
    class DeferredObjectPool;

    export template <typename T>
    class DeferredPooledObject
    {
        DeferredPooledObject(T * ptr, DeferredObjectPool<T> * return_pool, std::uint64_t release_value)
        {
            m_T = ptr;
            m_ReturnPool = return_pool;
            m_ReleaseValue = release_value;
        }

        friend class DeferredObjectPool<T>;
    public:

        DeferredPooledObject() = default;

        DeferredPooledObject(const DeferredPooledObject &) = delete;
        DeferredPooledObject(DeferredPooledObject && rhs) noexcept
        {
            m_T = rhs.m_T;
            m_ReturnPool = rhs.m_ReturnPool;
            m_ReleaseValue = rhs.m_ReleaseValue;
            rhs.m_T = nullptr;
            rhs.m_ReturnPool = nullptr;
        }

        DeferredPooledObject& operator = (const DeferredPooledObject &) = delete;
        DeferredPooledObject& operator = (DeferredPooledObject && rhs) noexcept
        {
            if (this != &rhs)
            {
                if (m_T)
                {
                    m_ReturnPool->ScheduleReturn(*m_T, m_ReleaseValue);
                }

                m_T = rhs.m_T;
                m_ReturnPool = rhs.m_ReturnPool;
                m_ReleaseValue = rhs.m_ReleaseValue;
                rhs.m_T = nullptr;
                rhs.m_ReturnPool = nullptr;
            }
            return *this;
        }

        ~DeferredPooledObject() noexcept
        {
            if (m_T)
            {
                m_ReturnPool->ScheduleReturn(*m_T, m_ReleaseValue);
            }
        }

        T & operator * () noexcept
        {
            contract_assert(m_T != nullptr);
            return *m_T;
        }

        const T & operator * () const noexcept
        {
            contract_assert(m_T != nullptr);
            return *m_T;
        }

        T * operator -> () noexcept
        {
            contract_assert(m_T != nullptr);
            return m_T;
        }

        const T * operator -> () const noexcept
        {
            contract_assert(m_T != nullptr);
            return m_T;
        }

        explicit operator bool() const noexcept
        {
            return m_T != nullptr;
        }

        void Retire() noexcept
        {
            if (m_T)
            {
                m_T->~T();
                m_T = nullptr;
                m_ReturnPool = nullptr;
            }
        }

    private:
        T * m_T = nullptr;
        DeferredObjectPool<T> * m_ReturnPool = nullptr;
        std::uint64_t m_ReleaseValue = 0;
    };

    template <typename T>
    class DeferredObjectPool
    {
    public:
        DeferredObjectPool(std::size_t max_size = 0) noexcept :
            m_MaxFreeListSize(max_size)
        {

        }

        DeferredObjectPool(const DeferredObjectPool &) = delete;
        DeferredObjectPool(DeferredObjectPool &&) = delete;

        DeferredObjectPool& operator = (const DeferredObjectPool &) = delete;
        DeferredObjectPool& operator = (DeferredObjectPool &&) = delete;

        ~DeferredObjectPool() noexcept
        {
            ReleaseCompleted(std::numeric_limits<std::uint64_t>::max());

            while (m_FreeList != nullptr)
            {
                auto* next = m_FreeList->m_Next;
                m_FreeList->m_Data.~T();
                m_Allocator.Free(m_FreeList);
                m_FreeList = next;
            }
        }

        template <typename Initializer, typename Reinitializer>
        DeferredPooledObject<T> GetFreeObject(
            std::uint64_t release_value,
            Initializer && initializer,
            Reinitializer && reinitializer) noexcept
            requires std::constructible_from<T, std::invoke_result_t<Initializer>> &&
                std::invocable<Reinitializer, T &>
        {
            if(m_FreeList == nullptr)
            {
                ObjectPoolData * new_object = new (m_Allocator.Allocate()) ObjectPoolData
                {
                    initializer()
                };

                return DeferredPooledObject<T>(&new_object->m_Data, this, release_value);
            }

            ObjectPoolData * free_object = m_FreeList;
            m_FreeList = m_FreeList->m_Next;

            free_object->m_Next = nullptr;
            reinitializer(free_object->m_Data);
            m_FreeListSize--;
            return DeferredPooledObject<T>(&free_object->m_Data, this, release_value);
        }

        template <typename Initializer>
        DeferredPooledObject<T> GetFreeObject(std::uint64_t release_value, Initializer && initializer) noexcept
            requires std::constructible_from<T, std::invoke_result_t<Initializer>>
        {
            return GetFreeObject(release_value, std::forward<Initializer>(initializer), [](T &){});
        }

        void ReleaseCompleted(std::uint64_t current_value) noexcept
        {
            ObjectPoolData ** prev = &m_PendingList;
            ObjectPoolData * curr = m_PendingList;

            while (curr != nullptr)
            {
                if (curr->m_ReleaseValue <= current_value)
                {
                    *prev = curr->m_Next;
                    curr->m_Next = nullptr;
                    ReturnToFreeList(curr);
                    --m_PendingCount;
                    curr = *prev;
                }
                else
                {
                    prev = &curr->m_Next;
                    curr = curr->m_Next;
                }
            }
        }

        [[nodiscard]] std::size_t GetFreeListSize() const noexcept
        {
            return m_FreeListSize;
        }

        [[nodiscard]] std::size_t GetPendingCount() const noexcept
        {
            return m_PendingCount;
        }
    private:

        struct ObjectPoolData
        {
            T m_Data;
            ObjectPoolData * m_Next = nullptr;
            std::uint64_t m_ReleaseValue = 0;
        };

        friend class DeferredPooledObject<T>;

        void ScheduleReturn(T & object, std::uint64_t release_value) noexcept
        {
            ObjectPoolData * object_pool_data = reinterpret_cast<ObjectPoolData*>(&object);

            contract_assert(m_Allocator.Owns(object_pool_data));
            contract_assert(object_pool_data->m_Next == nullptr);

            object_pool_data->m_ReleaseValue = release_value;
            object_pool_data->m_Next = m_PendingList;
            m_PendingList = object_pool_data;
            ++m_PendingCount;
        }

        void ReturnToFreeList(ObjectPoolData * object_pool_data) noexcept
        {
            contract_assert(m_Allocator.Owns(object_pool_data));
            contract_assert(object_pool_data->m_Next == nullptr);

            if (m_MaxFreeListSize > 0 && m_FreeListSize >= m_MaxFreeListSize)
            {
                object_pool_data->m_Data.~T();
                m_Allocator.Free(object_pool_data);
                return;
            }

            object_pool_data->m_Next = m_FreeList;
            m_FreeList = object_pool_data;
            m_FreeListSize++;
        }

        FixedBlockAllocator<ObjectPoolData> m_Allocator;
        ObjectPoolData * m_FreeList = nullptr;
        ObjectPoolData * m_PendingList = nullptr;
        std::size_t m_FreeListSize = 0;
        std::size_t m_PendingCount = 0;
        std::size_t m_MaxFreeListSize = 0;
    };
}
