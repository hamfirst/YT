module;

#include <gtest/gtest.h>
#include <string>
#include <vector>
#include <memory>

module YT:DeferredObjectPoolTests;

import :DeferredObjectPool;

namespace YT
{
    // Named (not anonymous): gtest's TEST_F classes derive from the fixture, and in a module unit
    // they may not expose a TU-local (anonymous-namespace) base.
    namespace DeferredObjectPoolTestDetail
    {
        class DeferredObjectPoolTest : public ::testing::Test
        {
        protected:
            void SetUp() override {}
            void TearDown() override {}
        };

        class TestObject
        {
        public:
            TestObject() : m_Value(0) { ++s_ConstructorCount; }
            TestObject(int value) : m_Value(value) { ++s_ConstructorCount; }
            TestObject(const TestObject&) = delete;
            TestObject(TestObject&& other) noexcept : m_Value(other.m_Value)
            {
                ++s_ConstructorCount;
                other.m_Value = -1;
            }
            ~TestObject() { ++s_DestructorCount; }

            TestObject& operator=(const TestObject&) = delete;
            TestObject& operator=(TestObject&& other) noexcept
            {
                m_Value = other.m_Value;
                other.m_Value = -1;
                return *this;
            }

            int GetValue() const { return m_Value; }

            static void ResetCounters()
            {
                s_ConstructorCount = 0;
                s_DestructorCount = 0;
            }

            static int GetConstructorCount() { return s_ConstructorCount; }
            static int GetDestructorCount() { return s_DestructorCount; }

        private:
            int m_Value;
            static int s_ConstructorCount;
            static int s_DestructorCount;
        };

        int TestObject::s_ConstructorCount = 0;
        int TestObject::s_DestructorCount = 0;
    }
    using namespace DeferredObjectPoolTestDetail;

    TEST_F(DeferredObjectPoolTest, DefaultConstruction)
    {
        DeferredObjectPool<TestObject> pool;
    }

    TEST_F(DeferredObjectPoolTest, BasicObjectAllocation)
    {
        TestObject::ResetCounters();
        {
            DeferredObjectPool<TestObject> pool;
            TestObject temp(42);
            {
                auto obj = pool.GetFreeObject(100, [&temp] { return std::move(temp); });
                EXPECT_TRUE(obj);
                EXPECT_EQ((*obj).GetValue(), 42);
                EXPECT_EQ(TestObject::GetConstructorCount(), 2);
                EXPECT_EQ(TestObject::GetDestructorCount(), 0);
                EXPECT_EQ(pool.GetPendingCount(), 0);
                EXPECT_EQ(pool.GetFreeListSize(), 0);
            }
            EXPECT_EQ(pool.GetPendingCount(), 1);
            EXPECT_EQ(pool.GetFreeListSize(), 0);
        }
        EXPECT_EQ(TestObject::GetDestructorCount(), 2);
    }

    TEST_F(DeferredObjectPoolTest, ReleaseCompletedMovesToFreeList)
    {
        TestObject::ResetCounters();
        {
            DeferredObjectPool<TestObject> pool;
            {
                auto obj = pool.GetFreeObject(100, [] { return TestObject(42); });
            }

            pool.ReleaseCompleted(99);
            EXPECT_EQ(pool.GetPendingCount(), 1);
            EXPECT_EQ(pool.GetFreeListSize(), 0);

            pool.ReleaseCompleted(100);
            EXPECT_EQ(pool.GetPendingCount(), 0);
            EXPECT_EQ(pool.GetFreeListSize(), 1);
        }
        EXPECT_EQ(TestObject::GetDestructorCount(), 1);
    }

    TEST_F(DeferredObjectPoolTest, ObjectReuseAfterReleaseCompleted)
    {
        TestObject::ResetCounters();
        {
            DeferredObjectPool<TestObject> pool;
            {
                auto obj1 = pool.GetFreeObject(10, [] { return TestObject(42); });
            }
            pool.ReleaseCompleted(10);
            {
                auto obj2 = pool.GetFreeObject(
                    20,
                    [] { return TestObject(24); },
                    [](TestObject & object) { object = TestObject(99); });
                EXPECT_EQ((*obj2).GetValue(), 99);
            }
            EXPECT_EQ(TestObject::GetConstructorCount(), 2);
        }
        EXPECT_EQ(TestObject::GetDestructorCount(), 2);
    }

    TEST_F(DeferredObjectPoolTest, MultiplePendingReleases)
    {
        DeferredObjectPool<TestObject> pool;
        {
            auto obj1 = pool.GetFreeObject(10, [] { return TestObject(1); });
            auto obj2 = pool.GetFreeObject(20, [] { return TestObject(2); });
            auto obj3 = pool.GetFreeObject(30, [] { return TestObject(3); });
        }

        EXPECT_EQ(pool.GetPendingCount(), 3);

        pool.ReleaseCompleted(15);
        EXPECT_EQ(pool.GetPendingCount(), 2);
        EXPECT_EQ(pool.GetFreeListSize(), 1);

        pool.ReleaseCompleted(30);
        EXPECT_EQ(pool.GetPendingCount(), 0);
        EXPECT_EQ(pool.GetFreeListSize(), 3);
    }

    TEST_F(DeferredObjectPoolTest, PooledObjectMoveConstruction)
    {
        DeferredObjectPool<TestObject> pool;
        auto obj1 = pool.GetFreeObject(1, [] { return TestObject(42); });
        auto obj2 = std::move(obj1);
        EXPECT_FALSE(obj1);
        EXPECT_TRUE(obj2);
        EXPECT_EQ((*obj2).GetValue(), 42);
        pool.ReleaseCompleted(1);
    }

    TEST_F(DeferredObjectPoolTest, PooledObjectMoveAssignment)
    {
        DeferredObjectPool<TestObject> pool;
        auto obj1 = pool.GetFreeObject(2, [] { return TestObject(42); });
        auto obj2 = pool.GetFreeObject(1, [] { return TestObject(24); });
        obj2 = std::move(obj1);
        EXPECT_FALSE(obj1);
        EXPECT_TRUE(obj2);
        EXPECT_EQ((*obj2).GetValue(), 42);
        pool.ReleaseCompleted(2);
    }

    TEST_F(DeferredObjectPoolTest, RetireDoesNotReturnToPool)
    {
        TestObject::ResetCounters();
        {
            DeferredObjectPool<TestObject> pool;
            auto obj = pool.GetFreeObject(100, [] { return TestObject(42); });
            obj.Retire();
            EXPECT_EQ(pool.GetPendingCount(), 0);
            EXPECT_EQ(pool.GetFreeListSize(), 0);
        }
        EXPECT_EQ(TestObject::GetDestructorCount(), 1);
    }

    TEST_F(DeferredObjectPoolTest, MaxFreeListSize)
    {
        TestObject::ResetCounters();
        {
            DeferredObjectPool<TestObject> pool(1);
            {
                auto obj1 = pool.GetFreeObject(1, [] { return TestObject(1); });
                auto obj2 = pool.GetFreeObject(2, [] { return TestObject(2); });
            }
            pool.ReleaseCompleted(2);
            EXPECT_EQ(pool.GetFreeListSize(), 1);
        }
        EXPECT_EQ(TestObject::GetDestructorCount(), 2);
    }
}
