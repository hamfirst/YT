module;

#include <gtest/gtest.h>

module YT:RateLimiterTests;

import std;
import :Types;
import :RateLimiter;

namespace YT
{
    namespace RateLimiterTestDetail
    {
        constexpr double Tolerance = 1e-9;
        constexpr double Epsilon = 1e-6;

        [[nodiscard]] std::chrono::steady_clock::time_point BaseTime() noexcept
        {
            return std::chrono::steady_clock::time_point{} + std::chrono::seconds(1000);
        }

        [[nodiscard]] RateLimiter CreatePrimedLimiter(double bandwidth_per_second, double max_time_between_snapshots) noexcept
        {
            RateLimiter limiter(bandwidth_per_second, max_time_between_snapshots);
            limiter.Snapshot(BaseTime());
            return limiter;
        }

        [[nodiscard]] RateLimiter CreateEmptyLimiter(double bandwidth_per_second, double max_time_between_snapshots = 0.5) noexcept
        {
            RateLimiter limiter = CreatePrimedLimiter(bandwidth_per_second, max_time_between_snapshots);
            static_cast<void>(limiter.AllocateBandwidth(bandwidth_per_second * max_time_between_snapshots));
            return limiter;
        }

        void ExpectBudget(const RateLimiter & limiter, double budget) noexcept
        {
            EXPECT_TRUE(limiter.HasBandwidth(budget));
            EXPECT_FALSE(limiter.HasBandwidth(budget + Epsilon));
        }
    }

    using namespace RateLimiterTestDetail;

    TEST(RateLimiterTest, NoBudgetBeforeFirstSnapshot)
    {
        RateLimiter limiter(100.0);

        EXPECT_FALSE(limiter.HasBandwidth(Epsilon));
        EXPECT_EQ(limiter.AllocateBandwidth(10.0), 0.0);
    }

    TEST(RateLimiterTest, FirstSnapshotGrantsMaxAllowance)
    {
        RateLimiter limiter = CreatePrimedLimiter(1000.0, 0.5);

        ExpectBudget(limiter, 500.0);
    }

    TEST(RateLimiterTest, FirstSnapshotUsesDefaultMaxTime)
    {
        RateLimiter limiter(1000.0);
        limiter.Snapshot(BaseTime());

        EXPECT_NEAR(limiter.AllocateBandwidth(100.0), 0.5, Tolerance);
    }

    TEST(RateLimiterTest, SubMillisecondMaxTimeIsNotTruncated)
    {
        RateLimiter limiter = CreatePrimedLimiter(1000000.0, 0.0005);

        EXPECT_NEAR(limiter.AllocateBandwidth(1000.0), 0.5, Epsilon);
    }

    TEST(RateLimiterTest, SnapshotAddsElapsedTimeTimesRate)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0);
        limiter.Snapshot(BaseTime() + std::chrono::seconds(1));

        ExpectBudget(limiter, 100.0);
    }

    TEST(RateLimiterTest, FractionalSecondsScaleBudget)
    {
        RateLimiter limiter = CreateEmptyLimiter(1000.0);
        limiter.Snapshot(BaseTime() + std::chrono::milliseconds(250));

        ExpectBudget(limiter, 250.0);
    }

    TEST(RateLimiterTest, SnapshotAtSameTimeAddsNothing)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0);
        limiter.Snapshot(BaseTime());

        EXPECT_FALSE(limiter.HasBandwidth(Epsilon));
    }

    TEST(RateLimiterTest, UnusedBudgetCarriesOverBetweenSnapshots)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0);
        limiter.Snapshot(BaseTime() + std::chrono::seconds(1));
        EXPECT_EQ(limiter.AllocateBandwidth(30.0), 1.0);

        limiter.Snapshot(BaseTime() + std::chrono::seconds(2));

        ExpectBudget(limiter, 170.0);
    }

    TEST(RateLimiterTest, BudgetAccumulatesPastMaxAllowanceWithoutExpire)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0, 0.5);
        limiter.Snapshot(BaseTime() + std::chrono::seconds(10));

        ExpectBudget(limiter, 1000.0);
    }

    TEST(RateLimiterTest, LargeRequestFitsAfterAccumulating)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0, 0.5);

        limiter.Snapshot(BaseTime() + std::chrono::seconds(1));
        EXPECT_FALSE(limiter.HasBandwidth(250.0));

        limiter.Snapshot(BaseTime() + std::chrono::seconds(2));
        EXPECT_FALSE(limiter.HasBandwidth(250.0));

        limiter.Snapshot(BaseTime() + std::chrono::seconds(3));
        EXPECT_TRUE(limiter.HasBandwidth(250.0));
        EXPECT_EQ(limiter.AllocateBandwidth(250.0), 1.0);

        ExpectBudget(limiter, 50.0);
    }

    TEST(RateLimiterTest, ExpireCreditsClampsToMaxAllowance)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0, 0.5);
        limiter.Snapshot(BaseTime() + std::chrono::seconds(10));
        limiter.ExpireCredits();

        ExpectBudget(limiter, 50.0);
    }

    TEST(RateLimiterTest, ExpireCreditsKeepsSmallerBudget)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0, 0.5);
        limiter.Snapshot(BaseTime() + std::chrono::milliseconds(250));
        limiter.ExpireCredits();

        ExpectBudget(limiter, 25.0);
    }

    TEST(RateLimiterTest, ExpireCreditsOnEmptyBudgetGrantsNothing)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0, 0.5);
        limiter.ExpireCredits();

        EXPECT_FALSE(limiter.HasBandwidth(Epsilon));
    }

    TEST(RateLimiterTest, SnapshotAfterExpireAddsOnTopOfClampedBudget)
    {
        RateLimiter limiter = CreateEmptyLimiter(100.0, 0.5);
        limiter.Snapshot(BaseTime() + std::chrono::seconds(10));
        limiter.ExpireCredits();

        limiter.Snapshot(BaseTime() + std::chrono::seconds(11));

        ExpectBudget(limiter, 150.0);
    }

    TEST(RateLimiterTest, HasBandwidthDoesNotConsumeBudget)
    {
        RateLimiter limiter = CreatePrimedLimiter(100.0, 0.5);

        EXPECT_TRUE(limiter.HasBandwidth(50.0));
        EXPECT_TRUE(limiter.HasBandwidth(50.0));
        EXPECT_EQ(limiter.AllocateBandwidth(50.0), 1.0);
        EXPECT_FALSE(limiter.HasBandwidth(Epsilon));
    }

    TEST(RateLimiterTest, RequestEqualToBudgetIsFullyGranted)
    {
        RateLimiter limiter = CreatePrimedLimiter(100.0, 1.0);

        EXPECT_EQ(limiter.AllocateBandwidth(100.0), 1.0);
        EXPECT_FALSE(limiter.HasBandwidth(Epsilon));
    }

    TEST(RateLimiterTest, PartialGrantReturnsFractionAndEmptiesBudget)
    {
        RateLimiter limiter = CreatePrimedLimiter(100.0, 1.0);

        EXPECT_NEAR(limiter.AllocateBandwidth(150.0), 100.0 / 150.0, Tolerance);
        EXPECT_FALSE(limiter.HasBandwidth(Epsilon));
    }

    TEST(RateLimiterTest, ExhaustedBudgetGrantsNothingUntilNextSnapshot)
    {
        RateLimiter limiter = CreatePrimedLimiter(100.0, 1.0);
        EXPECT_EQ(limiter.AllocateBandwidth(100.0), 1.0);

        EXPECT_EQ(limiter.AllocateBandwidth(1.0), 0.0);

        limiter.Snapshot(BaseTime() + std::chrono::milliseconds(500));

        EXPECT_EQ(limiter.AllocateBandwidth(50.0), 1.0);
    }

    TEST(RateLimiterTest, ManySmallRequestsDrainBudget)
    {
        RateLimiter limiter = CreatePrimedLimiter(100.0, 1.0);

        for (int i = 0; i < 14; ++i)
        {
            EXPECT_EQ(limiter.AllocateBandwidth(7.0), 1.0);
        }

        EXPECT_NEAR(limiter.AllocateBandwidth(7.0), 2.0 / 7.0, Tolerance);
        EXPECT_FALSE(limiter.HasBandwidth(Epsilon));
    }

    TEST(RateLimiterTest, CopyCarriesBudgetAndTimeIndependently)
    {
        RateLimiter original = CreatePrimedLimiter(100.0, 1.0);
        RateLimiter copy = original;

        EXPECT_EQ(original.AllocateBandwidth(60.0), 1.0);

        ExpectBudget(original, 40.0);
        ExpectBudget(copy, 100.0);

        original.Snapshot(BaseTime() + std::chrono::seconds(1));
        copy.Snapshot(BaseTime() + std::chrono::seconds(1));

        ExpectBudget(original, 140.0);
        ExpectBudget(copy, 200.0);
    }

    TEST(RateLimiterTest, WallClockSnapshotGrantsSomeBudget)
    {
        RateLimiter limiter(1000.0);
        limiter.Snapshot();

        EXPECT_GT(limiter.AllocateBandwidth(1.0e12), 0.0);
    }
}
