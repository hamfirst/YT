module;

#include <cstddef>

export module YT:FixedBlockAllocator;

import std;

import :Types;

namespace YT
{
    /**
     * @brief A fixed-size block allocator that manages memory in blocks of type T.
     * 
     * This allocator maintains a pool of fixed-size blocks and provides fast allocation
     * and deallocation operations. It grows automatically as needed but does not shrink.
     * The allocator can be configured with a maximum size to prevent unbounded growth.
     * 
     * @tparam T The type of objects to allocate. Must be at least as large as std::size_t.
     */
    export template <typename T>
    class FixedBlockAllocator final
    {
    public:
        static_assert(sizeof(T) >= sizeof(std::size_t));

        enum GrowthType { NoGrowth };

        /**
         * @brief Constructs a FixedBlockAllocator with the specified initial allocation size and maximum size.
         * 
         * @param initial_allocation The number of blocks to allocate initially.
         *                          If 0, no initial allocation is performed.
         * @param max_size The maximum number of blocks that can be allocated.
         *                 If 0, no limit is enforced.
         */
        FixedBlockAllocator(std::size_t initial_allocation = 128, std::size_t max_size = 0) noexcept
            : m_MaxSize(max_size)
        {
            if (initial_allocation > 0)
            {
                Grow(initial_allocation);
                m_NextGrowSize = initial_allocation * 2;
            }
        }

        explicit FixedBlockAllocator([[maybe_unused]] GrowthType growth_type, std::size_t max_size = 0) noexcept
            : m_MaxSize(max_size), m_NextGrowSize(0)
        {
        }

        /**
         * @brief Deleted copy constructor.
         */
        FixedBlockAllocator(const FixedBlockAllocator &) = delete;

        /**
         * @brief Move constructor.
         * 
         * @param rhs The allocator to move from.
         */
        FixedBlockAllocator(FixedBlockAllocator && rhs) noexcept :
            m_Allocations(std::move(rhs.m_Allocations)),
            m_Head(rhs.m_Head),
            m_NextGrowSize(rhs.m_NextGrowSize)
        {
            rhs.m_Allocations.clear();
            rhs.m_Head = nullptr;
            rhs.m_NextGrowSize = 0;
        }

        /**
         * @brief Deleted copy assignment operator.
         */
        FixedBlockAllocator & operator=(const FixedBlockAllocator &) = delete;

        /**
         * @brief Move assignment operator.
         * 
         * @param rhs The allocator to move from.
         * @return Reference to this allocator.
         */
        FixedBlockAllocator & operator=(FixedBlockAllocator && rhs) noexcept
        {
            for (const auto& allocation : m_Allocations)
            {
                delete[] allocation.blocks;
            }

            m_Allocations = std::move(rhs.m_Allocations);
            m_Head = rhs.m_Head;
            m_NextGrowSize = rhs.m_NextGrowSize;

            rhs.m_Allocations.clear();
            rhs.m_Head = nullptr;
            rhs.m_NextGrowSize = 0;
            return *this;
        }

        /**
         * @brief Destructor. Frees all allocated memory.
         */
        ~FixedBlockAllocator()
        {
            for (const auto& allocation : m_Allocations)
            {
                delete[] allocation.blocks;
            }
        }

        /**
         * @brief Allocates a block of memory.
         * 
         * @return A pointer to the allocated block, or nullptr if allocation failed
         *         (e.g., if max_size would be exceeded).
         */
        [[nodiscard]] OptionalPtr<void> Allocate() noexcept
        {
            if (m_Head == nullptr)
            {
                if (m_NextGrowSize == 0)
                {
                    return nullptr;
                }

                std::size_t grow_size = m_NextGrowSize;
                if (m_MaxSize != 0)
                {
                    std::size_t allowable_size = m_MaxSize - m_TotalSize;
                    if (allowable_size > 0)
                    {
                        grow_size = std::min(grow_size, m_MaxSize - m_TotalSize);
                    }
                    else
                    {
                        return nullptr;
                    }
                }

                Grow(grow_size);
                m_NextGrowSize = std::min(m_NextGrowSize * 2, static_cast<std::size_t>(1024 * 1024)); // Cap at 1M blocks
            }

            Block * block = m_Head;
            m_Head = m_Head->m_Next;

            m_FreeCount--;

            return block->m_Data;
        }

        /**
         * @brief Frees a previously allocated block.
         * 
         * @param data The pointer to the block to free.
         * @return true if the block was successfully freed, false otherwise.
         */
        bool Free(void * data) noexcept
        {
            if (data == nullptr)
            {
                return false;
            }

            if (m_MaxSize > 0 && m_FreeCount >= m_MaxSize)
            {
                return false;
            }

            Block * block = static_cast<Block *>(data);
            block->m_Next = m_Head;
            m_Head = block;

            m_FreeCount++;
            return true;
        }

        /**
         * @brief Checks if a pointer was allocated by this allocator.
         * 
         * @param ptr The pointer to check.
         * @return true if the pointer was allocated by this allocator, false otherwise.
         */
        [[nodiscard]] bool Owns(void * ptr) const noexcept
        {
            for (const Allocation & allocation : m_Allocations)
            {
                // Calculate the start and end of the allocation
                void * start = allocation.blocks;
                void * end = static_cast<std::byte *>(start) + (sizeof(Block) * allocation.size);

                if (ptr >= start && ptr < end)
                {
                    // Check if the pointer is properly aligned to a block boundary
                    std::size_t offset = static_cast<std::byte *>(ptr) - static_cast<std::byte *>(start);
                    if (offset % sizeof(Block) == 0)
                    {
                        return true;
                    }
                }
            }

            return false;
        }

        /**
         * @brief Gets the current number of free blocks.
         * 
         * @return The number of free blocks.
         */
        [[nodiscard]] std::size_t GetFreeCount() const noexcept
        {
            return m_FreeCount;
        }

    private:
        /**
         * @brief Grows the allocator by allocating more blocks.
         * 
         * @param grow_size The number of blocks to allocate.
         */
        void Grow(std::size_t grow_size) noexcept
        {
            if (grow_size == 0)
            {
                return;
            }

            try
            {
                UniquePtr<Block[]> new_blocks = MakeUnique<Block[]>(grow_size);
                m_Allocations.push_back({new_blocks.get(), grow_size});

                new_blocks[0].m_Next = m_Head;
                for (std::size_t index = 1; index < grow_size; ++index)
                {
                    new_blocks[index].m_Next = &new_blocks[index - 1];
                }

                m_Head = &new_blocks[grow_size - 1];
                m_TotalSize += grow_size;
                m_FreeCount += grow_size;
                new_blocks.release();
            }
            catch (const std::bad_alloc &)
            {
                // If allocation fails, try with a smaller size
                if (grow_size > 8)
                {
                    Grow(grow_size / 2);
                }
                else
                {
                    FatalPrint("Failed to allocate memory");
                    std::terminate();
                }
            }
            catch (...)
            {
                FatalPrint("Failed to allocate memory");
                std::terminate();
            }
        }

    private:
        /**
         * @brief A block of memory that can be allocated.
         */
        struct alignas(T) Block
        {
            union
            {
                Block * m_Next;              ///< Pointer to the next block in the free list
                alignas(T) std::byte m_Data[sizeof(T)];  ///< The actual data storage
            };
        };
        
        /**
         * @brief Represents an allocation of multiple blocks.
         */
        struct Allocation
        {
            Block * blocks;                  ///< Pointer to the array of blocks
            std::size_t size;                ///< Number of blocks in the allocation
        };

        Vector<Allocation> m_Allocations;    ///< List of all allocations
        Block * m_Head = nullptr;            ///< Head of the free list
        std::size_t m_MaxSize = 0;           ///< Maximum number of blocks that can be allocated
        std::size_t m_NextGrowSize = 8;      ///< Size of the next growth
        std::size_t m_FreeCount = 0;         ///< Number of free blocks
        std::size_t m_TotalSize = 0;         ///< Total number of blocks allocated
    };

    /**
     * @brief A thread-safe version of FixedBlockAllocator.
     * 
     * This allocator provides thread-safe allocation and deallocation operations
     * using atomic operations and mutexes. It maintains a free list of blocks
     * that can be safely accessed by multiple threads.
     * 
     * @tparam T The type of objects to allocate. Must be at least as large as std::size_t.
     */
    export template <typename T>
    class ThreadSafeFixedBlockAllocator
    {
    public:

        /**
         * @brief Constructs a ThreadSafeFixedBlockAllocator with the specified initial allocation size.
         *
         * @param initial_allocation The number of blocks to allocate initially.
         *                          If 0, no initial allocation is performed.
         */
        explicit ThreadSafeFixedBlockAllocator(std::size_t initial_allocation = 128) noexcept
        {
            if (initial_allocation > 0)
            {
                while (m_TotalCapacity < initial_allocation)
                {
                    GrowLocked();
                }
            }
            else
            {
                // A single grow just to get some elements in the list
                GrowLocked();
            }
        }

        /**
         * @brief Deleted copy constructor.
         */
        ThreadSafeFixedBlockAllocator(const ThreadSafeFixedBlockAllocator &) = delete;

        /**
         * @brief Deleted move constructor.
         */
        ThreadSafeFixedBlockAllocator(ThreadSafeFixedBlockAllocator &&rhs) noexcept = delete;

        /**
         * @brief Deleted copy assignment operator.
         */
        ThreadSafeFixedBlockAllocator& operator=(const ThreadSafeFixedBlockAllocator &) = delete;

        /**
         * @brief Deleted move assignment operator.
         */
        ThreadSafeFixedBlockAllocator& operator=(ThreadSafeFixedBlockAllocator && rhs) noexcept = delete;

        /**
         * @brief Destructor. Frees all allocated memory.
         */
        ~ThreadSafeFixedBlockAllocator() noexcept
        {
            for (std::uint64_t index = 0; index < m_NumAllocations; ++index)
            {
                delete[] m_Allocations[index].blocks;
            }
        }

        /**
         * @brief Allocates a block of memory.
         * 
         * @return A pointer to the allocated block, or nullptr if allocation failed.
         */
        [[nodiscard]] void * Allocate() noexcept
        {
            while (true)
            {
                std::uint64_t head = m_Head.load(std::memory_order_acquire);

                std::uint64_t block_id = (head & BlockIdMask);
                if (block_id == InvalidHeadId)
                {
                    Grow();
                    continue;
                }

                // Convert head to a block
                std::uint64_t bit_width = std::bit_width(block_id) - 1;
                std::uint64_t alloc_index = bit_width - BaseSizeBits;
                std::uint64_t block_index = block_id - (1ULL << bit_width);

                Block * block = &m_Allocations[alloc_index].blocks[block_index];

                std::uint64_t next = block->m_Next.load(std::memory_order_acquire);

                std::uint64_t new_tag = (head >> 32) + 1;
                std::uint64_t new_head = next + (new_tag << 32);

                if (m_Head.compare_exchange_weak(head, new_head, std::memory_order_acq_rel, std::memory_order_acquire))
                {
                    return &block->m_Data;
                }
            }
        }

        /**
         * @brief Frees a previously allocated block.
         * 
         * @param data The pointer to the block to free.
         */
        void Free(void * data) noexcept
        {
            if (data == nullptr)
            {
                return;
            }

            Block * block = static_cast<Block *>(data);
            while (true)
            {
                std::uint64_t head = m_Head.load(std::memory_order_acquire);

                std::uint64_t new_tag = (head >> 32) + 1;
                std::uint64_t new_head = (new_tag << 32) + block->m_BlockId;

                std::uint64_t next = head & BlockIdMask;
                block->m_Next.store(next, std::memory_order_release);
                if (m_Head.compare_exchange_weak(head, new_head, std::memory_order_acq_rel, std::memory_order_acquire))
                {
                    return;
                }
            }
        }

        /**
         * @brief Checks if a pointer was allocated by this allocator.
         * 
         * @param ptr The pointer to check.
         * @return true if the pointer was allocated by this allocator, false otherwise.
         */
        [[nodiscard]] bool Owns(void * ptr) noexcept
        {
            std::lock_guard lock(m_AllocationMutex);

            // Validate that the pointer is within our allocation range
            for (std::uint64_t index = 0; index < m_NumAllocations; ++index)
            {
                const Allocation & allocation = m_Allocations[index];

                // Calculate the start and end of the allocation
                void * start = allocation.blocks;
                void * end = static_cast<std::byte *>(start) + (sizeof(Block) * allocation.size);

                if (ptr >= start && ptr < end)
                {
                    // Check if the pointer is properly aligned to a block boundary
                    std::size_t offset = static_cast<std::byte *>(ptr) - static_cast<std::byte *>(start);
                    if (offset % sizeof(Block) == 0)
                    {
                        return true;
                    }
                }
            }

            return false;
        }

    private:
        /**
         * @brief Grows the allocator by allocating more blocks.
         */

        void Grow() noexcept
        {
            std::lock_guard lock(m_AllocationMutex);

            if ((m_Head.load(std::memory_order_acquire) & BlockIdMask) != InvalidHeadId)
            {
                return;
            }

            GrowLocked();
        }

        void GrowLocked() noexcept
        {
            try
            {
                if (m_NumAllocations >= MaxAllocations)
                {
                    FatalPrint("Allocator has reached its limit");
                    std::terminate();
                }

                std::uint32_t first_block_id = (1 << (BaseSizeBits + m_NumAllocations));
                std::uint64_t block_id = first_block_id;

                std::size_t growth_size = m_NextGrowSize;
                UniquePtr<Block[]> new_blocks = MakeUnique<Block[]>(growth_size);

                m_Allocations[m_NumAllocations] = {new_blocks.get(), growth_size};
                m_NumAllocations++;

                for (std::size_t index = 0; index < growth_size - 1; ++index, ++block_id)
                {
                    new_blocks[index].m_Next.store(block_id + 1, std::memory_order_release);
                    new_blocks[index].m_BlockId = block_id;
                }

                Block * last_block = &new_blocks[growth_size - 1];
                last_block->m_BlockId = block_id;
                new_blocks.release();

                m_NextGrowSize = std::min(growth_size * 2, static_cast<std::size_t>(1024 * 1024)); // Cap at 1M blocks

                while (true)
                {
                    std::uint64_t head = m_Head.load(std::memory_order_acquire);
                    std::uint64_t next = head & BlockIdMask;
                    last_block->m_Next.store(next, std::memory_order_release);

                    std::uint64_t new_tag = (head >> 32) + 1;
                    std::uint64_t new_head = (new_tag << 32) + first_block_id;

                    if (m_Head.compare_exchange_weak(head, new_head, std::memory_order_acq_rel, std::memory_order_acquire))
                    {
                        m_TotalCapacity += growth_size;
                        return;
                    }
                }
            }
            catch (std::bad_alloc &)
            {
                // If allocation fails, try with a smaller size
                if (m_NextGrowSize > 8)
                {
                    m_NextGrowSize /= 2;
                    GrowLocked();
                }
                else
                {
                    FatalPrint("Failed to allocate memory");
                    std::terminate();
                }
            }
            catch (...)
            {
                FatalPrint("Failed to allocate memory");
                std::terminate();
            }
        }

    private:

        static constexpr std::uint64_t InvalidHeadId = 0xFFFFFFFFULL;
        static constexpr std::uint64_t BlockIdMask = 0xFFFFFFFFULL;

        /**
         * @brief A block of memory that can be allocated.
         */
        struct Block
        {
            alignas(T) std::byte m_Data[sizeof(T)] = {};  ///< The actual data storage

            std::uint32_t m_BlockId = 0;
            std::atomic<std::uint64_t> m_Next = InvalidHeadId;  ///< Atomic pointer to the next block in the free list
        };

        static_assert(std::is_standard_layout_v<Block>);
        static_assert(offsetof(Block, m_Data) == 0);

        /**
         * @brief Represents an allocation of multiple blocks.
         */
        struct Allocation
        {
            Block * blocks;                  ///< Pointer to the array of blocks
            std::size_t size;                ///< Number of blocks in the allocation
        };

        static constexpr std::uint32_t BaseSize = 8;
        static constexpr std::uint32_t BaseSizeBits = 3;
        static constexpr std::uint64_t MaxAllocations = 32 - BaseSizeBits - 1;
        static_assert((1 << BaseSizeBits) == BaseSize);

        std::mutex m_AllocationMutex;        ///< Mutex for protecting allocations
        std::uint64_t m_NumAllocations = 0;
        std::array<Allocation, MaxAllocations> m_Allocations;    ///< List of all allocations
        std::atomic<std::uint64_t> m_Head = InvalidHeadId; ///< Head of the free list
        std::size_t m_NextGrowSize = BaseSize;      ///< Size of the next growth
        std::size_t m_TotalCapacity = 0;
    };

    /**
     * @brief A thread-cached version of FixedBlockAllocator.
     * 
     * This allocator maintains a thread-local cache of blocks and a global pool.
     * It provides fast allocation and deallocation for each thread while maintaining
     * memory efficiency through periodic rebalancing.
     * 
     * @tparam T The type of objects to allocate.
     * @tparam InitialAllocationPerThread The initial number of blocks to allocate per thread.
     * @tparam MaxLocalCachePerThread The maximum number of blocks to cache per thread.
     */
    export template <typename T, std::size_t InitialAllocationPerThread = 128, std::size_t MaxLocalCachePerThread = 512>
    class ThreadCachedFixedBlockAllocator
    {
    public:
        /**
         * @brief Constructs a ThreadCachedFixedBlockAllocator.
         *
         * Only one instance of each specialisation may be alive at a time: the per-thread
         * cache pointer (m_LocalAllocator) is a static thread_local, so it is shared by every
         * instance of the same type. Threads that called MakeLocalAllocator must not use a
         * later instance of the same type after this one is destroyed, because their cache
         * pointer still refers to this instance's caches.
         */
        ThreadCachedFixedBlockAllocator()
        {
#ifndef NDEBUG
            int instance_count = s_InstanceCount.fetch_add(1, std::memory_order_relaxed);
            contract_assert(instance_count == 0);
#endif

            m_FixedAllocators.emplace_back(MakeUnique<FixedBlockAllocator<T>>(
                FixedBlockAllocator<T>::NoGrowth, MaxLocalCachePerThread));
            s_LocalAllocator = m_FixedAllocators.back().get();
            s_ReleaseGuard.Init(*this);
        }

        /**
         * @brief Deleted copy constructor.
         */
        ThreadCachedFixedBlockAllocator(const ThreadCachedFixedBlockAllocator &) = delete;

        /**
         * @brief Deleted move constructor.
         */
        ThreadCachedFixedBlockAllocator(ThreadCachedFixedBlockAllocator && rhs) noexcept = delete;

        /**
         * @brief Deleted copy assignment operator.
         */
        ThreadCachedFixedBlockAllocator& operator=(const ThreadCachedFixedBlockAllocator &) = delete;

        /**
         * @brief Deleted move assignment operator.
         */
        ThreadCachedFixedBlockAllocator& operator=(ThreadCachedFixedBlockAllocator && rhs) noexcept = delete;

        /**
         * @brief Destructor. Frees all allocated memory.
         */
        ~ThreadCachedFixedBlockAllocator() noexcept
        {
            contract_assert((m_FixedAllocators.empty() ||
                (m_FixedAllocators.size() == 1 && m_FixedAllocators.front().get() == s_LocalAllocator)) &&
                "a thread that used this allocator is still running");
            s_LocalAllocator = nullptr;
            s_ReleaseGuard.Disarm();
#ifndef NDEBUG
            s_InstanceCount.fetch_sub(1, std::memory_order_relaxed);
#endif
        };

        /**
         * @brief Allocates a block of memory.
         * 
         * @return A pointer to the allocated block, or nullptr if allocation failed.
         */
        [[nodiscard]] void * Allocate() noexcept
        {
            // Every thread that uses this allocator needs its own cache first (for the coroutine
            // allocator: MakeThreadLocalCoroutineAllocator(), done at the top of each pool's thread main).
            contract_assert(s_LocalAllocator != nullptr && "MakeLocalAllocator() was not called on this thread");

            if (void * local_val = s_LocalAllocator->Allocate())
            {
                return local_val;
            }

            return m_ThreadAllocator.Allocate();
        }

        /**
         * @brief Frees a previously allocated block.
         * 
         * @param data The pointer to the block to free.
         */
        void Free(void * data) noexcept
        {
            if (s_LocalAllocator && s_LocalAllocator->Free(data))
            {
                return;
            }

            m_ThreadAllocator.Free(data);
        }

        /**
         * @brief Rebalances memory between thread-local caches.
         * 
         * Redistributes free blocks between thread-local caches to maintain a roughly
         * equal number of free blocks per thread.
         *
         * Must only be called during a quiet period: no other thread may be inside
         * Allocate, Free or MakeLocalAllocator on this allocator. It reads and modifies
         * other threads' caches without synchronisation.
         */
        void RebalanceMemory() noexcept
        {
            std::lock_guard lock(m_FixedAllocatorMutex);

            std::size_t total_free_size = 0;
            for (UniquePtr<FixedBlockAllocator<T>> & allocator : m_FixedAllocators)
            {
                total_free_size += allocator->GetFreeCount();
            }

            Vector<void *> free_list;

            if (total_free_size == 0)
            {
                return;
            }

            std::size_t avg_free_size = total_free_size / m_FixedAllocators.size();

            for (UniquePtr<FixedBlockAllocator<T>> & allocator : m_FixedAllocators)
            {
                while (allocator->GetFreeCount() > avg_free_size + 1)
                {
                    if (void * ptr = allocator->Allocate())
                    {
                        free_list.push_back(ptr);
                    }
                }
            }

            for (UniquePtr<FixedBlockAllocator<T>> & allocator : m_FixedAllocators)
            {
                while (allocator->GetFreeCount() < avg_free_size && !free_list.empty())
                {
                    void * ptr = free_list.back();
                    if (allocator->Free(ptr))
                    {
                        free_list.pop_back();
                    }
                }
            }

            while (!free_list.empty())
            {
                if (!m_FixedAllocators.back()->Free(free_list.back()))
                {
                    m_ThreadAllocator.Free(free_list.back());
                }

                free_list.pop_back();
            }
        }

        /**
         * @brief Creates a local allocator for the current thread if one doesn't exist.
         */
        void MakeLocalAllocator() noexcept
        {
            if (!s_LocalAllocator)
            {
                std::lock_guard lock(m_FixedAllocatorMutex);
                m_FixedAllocators.emplace_back(MakeUnique<FixedBlockAllocator<T>>(FixedBlockAllocator<T>::NoGrowth, MaxLocalCachePerThread));
                s_LocalAllocator = m_FixedAllocators.back().get();

                for (std::size_t index = 0; index < InitialAllocationPerThread; ++index)
                {
                    s_LocalAllocator->Free(m_ThreadAllocator.Allocate());
                }

                s_ReleaseGuard.Init(*this);
            }
        }

        void Teardown() noexcept
        {
            if (!s_LocalAllocator)
            {
                return;
            }

            while (s_LocalAllocator->GetFreeCount() > 0)
            {
                void * ptr = s_LocalAllocator->Allocate();
                m_ThreadAllocator.Free(ptr);
            }

            {
                std::lock_guard lock(m_FixedAllocatorMutex);
                std::erase_if(m_FixedAllocators, [&](const UniquePtr<FixedBlockAllocator<T>> & cache)
                {
                    return cache.get() == s_LocalAllocator;
                });
            }

            s_LocalAllocator = nullptr;
        }

        // Makes sure the local thread cache gets torn down
        class ReleaseGuard
        {
        public:
            ReleaseGuard() noexcept = default;

            ReleaseGuard(const ReleaseGuard &) noexcept = delete;
            ReleaseGuard(ReleaseGuard &&) noexcept = delete;

            ReleaseGuard & operator=(const ReleaseGuard &) noexcept = delete;
            ReleaseGuard & operator=(ReleaseGuard &&) noexcept = delete;

            void Init(ThreadCachedFixedBlockAllocator & allocator) noexcept
            {
                m_FixedAllocator = &allocator;
            }

            void Disarm() noexcept
            {
                m_FixedAllocator = nullptr;
            }

            ~ReleaseGuard()
            {
                if (m_FixedAllocator)
                {
                    m_FixedAllocator->Teardown();
                }
            };

        private:
            ThreadCachedFixedBlockAllocator * m_FixedAllocator = nullptr;
        };

    private:
        static thread_local FixedBlockAllocator<T> * s_LocalAllocator;  ///< Thread-local allocator
        static thread_local ReleaseGuard s_ReleaseGuard;

#ifndef NDEBUG
        static inline std::atomic_int s_InstanceCount = 0;
#endif

        ThreadSafeFixedBlockAllocator<T> m_ThreadAllocator;  ///< Global thread-safe allocator
        Vector<UniquePtr<FixedBlockAllocator<T>>> m_FixedAllocators;  ///< List of all thread-local allocators

        std::mutex m_FixedAllocatorMutex;  ///< Mutex for protecting the list of allocators
        std::atomic_size_t m_NumAllocations = 0;  ///< Total number of allocations
    };

    template <typename T, std::size_t InitialAllocationPerThread, std::size_t MaxLocalCachePerThread>
    thread_local FixedBlockAllocator<T> * ThreadCachedFixedBlockAllocator<T, InitialAllocationPerThread, MaxLocalCachePerThread>::s_LocalAllocator = nullptr;

    template <typename T, std::size_t InitialAllocationPerThread, std::size_t MaxLocalCachePerThread>
    thread_local ThreadCachedFixedBlockAllocator<T, InitialAllocationPerThread, MaxLocalCachePerThread>::ReleaseGuard
        ThreadCachedFixedBlockAllocator<T, InitialAllocationPerThread, MaxLocalCachePerThread>::s_ReleaseGuard;
}