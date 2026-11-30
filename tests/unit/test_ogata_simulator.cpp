/**
 * @file
 * @brief Verify the Ogata simulator's public contract and model probabilities.
 *
 * @details Uses reproducible seeds and compares replicated paths against
 * analytically known rates and count moments.
 */

#include "hawkes/ogata_simulator.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include <gtest/gtest.h>

namespace
{
    using hawkes_market_making::Decimal;
    using hawkes_market_making::EventType;
    using hawkes_market_making::OrderSide;
    using hawkes_market_making::Time;
    using hawkes_market_making::hawkes::HawkesParameters;
    using hawkes_market_making::hawkes::OgataHorizonError;
    using hawkes_market_making::hawkes::OgataParameterError;
    using hawkes_market_making::hawkes::OgataSimulationError;
    using hawkes_market_making::hawkes::OgataSimulator;

    /// Both intensities remain at their baselines when all kernel amplitudes vanish.
    HawkesParameters poisson_parameters()
    {
        HawkesParameters parameters;
        parameters.alpha_buy_buy = 0.0;
        parameters.alpha_buy_sell = 0.0;
        parameters.alpha_sell_buy = 0.0;
        parameters.alpha_sell_sell = 0.0;
        return parameters;
    }

    /// Check ordered arrivals, initialized event fields, and repeatability from the same seed.
    TEST(OgataSimulatorTest, ReturnsOrderedAndReproducibleMarketOrderArrivals)
    {
        const OgataSimulator simulator{HawkesParameters{}};
        constexpr Time horizon = 25.0;
        constexpr std::size_t seed = 17;
        const auto events = simulator.simulate(horizon, seed);
        const auto repeated = simulator.simulate(horizon, seed);

        ASSERT_FALSE(events.empty());
        ASSERT_EQ(events.size(), repeated.size());
        Time previous_time = 0.0;
        for (std::size_t index = 0; index < events.size(); ++index)
        {
            const auto& event = events[index];
            EXPECT_GT(event.time, previous_time);
            EXPECT_LE(event.time, horizon);
            EXPECT_EQ(event.time, repeated[index].time);
            EXPECT_EQ(event.side, repeated[index].side);
            EXPECT_EQ(event.type, EventType::MarketOrder);
            EXPECT_EQ(event.size, 0);
            EXPECT_EQ(event.price, 0.0);
            EXPECT_EQ(event.order_id, 0);
            previous_time = event.time;
        }
    }

    /// Excitation alone cannot create the first arrival when the initial state is empty.
    TEST(OgataSimulatorTest, ReturnsEmptyPathsForZeroHorizonOrZeroBaselines)
    {
        EXPECT_TRUE(OgataSimulator{HawkesParameters{}}.simulate(0.0).empty());

        HawkesParameters parameters;
        parameters.baseline_buy = 0.0;
        parameters.baseline_sell = 0.0;
        EXPECT_TRUE(OgataSimulator{parameters}.simulate(100.0).empty());
    }

    /// Exercise both univariate reductions through the normal bivariate API.
    TEST(OgataSimulatorTest, CanDisableEitherSideWithParameters)
    {
        for (const OrderSide active_side : {OrderSide::Buy, OrderSide::Sell})
        {
            const bool buy_only = active_side == OrderSide::Buy;
            auto parameters = poisson_parameters();
            parameters.baseline_buy = buy_only ? 2.0 : 0.0;
            parameters.baseline_sell = buy_only ? 0.0 : 2.0;
            parameters.alpha_buy_buy = buy_only ? 0.4 : 0.0;
            parameters.alpha_sell_sell = buy_only ? 0.0 : 0.4;

            const auto events = OgataSimulator{parameters}.simulate(30.0, 31);
            ASSERT_FALSE(events.empty());
            for (const auto& event : events)
            {
                EXPECT_EQ(event.side, active_side);
            }
        }
    }

    /**
     * @brief A buy can trigger sells even when no sells arrive exogenously.
     *
     * @details The buy process is Poisson and sells have no feedback. The
     * expected sell count on [0,T] is the integrated mean intensity
     * mu_buy * alpha_sell_buy / beta_sell_buy *
     * (T - (1 - exp(-beta_sell_buy * T)) / beta_sell_buy).
     */
    TEST(OgataSimulatorTest, RoutesOneWayCrossExcitationUsingTheSourceColumn)
    {
        auto parameters = poisson_parameters();
        parameters.baseline_buy = 2.0;
        parameters.baseline_sell = 0.0;
        parameters.alpha_sell_buy = 0.8;
        parameters.beta_sell_buy = 2.0;
        const OgataSimulator simulator{parameters};

        constexpr Time horizon = 10.0;
        constexpr std::size_t paths = 1024;
        std::size_t sells = 0;
        for (std::size_t seed = 0; seed < paths; ++seed)
        {
            const auto events = simulator.simulate(horizon, seed);
            if (!events.empty())
            {
                ASSERT_EQ(events.front().side, OrderSide::Buy);
            }
            for (const auto& event : events)
            {
                if (event.side == OrderSide::Sell)
                {
                    ++sells;
                }
            }
        }

        const Decimal beta = parameters.beta_sell_buy;
        const Decimal expected_mean = parameters.baseline_buy * parameters.alpha_sell_buy / beta *
                                      (horizon + std::expm1(-beta * horizon) / beta);
        EXPECT_NEAR(static_cast<Decimal>(sells) / static_cast<Decimal>(paths), expected_mean, 0.5);
    }

    /**
     * @brief Check both Poisson count distributions through their first two moments.
     *
     * @details A side with constant rate mu has mean and variance mu*T.
     * Separate checks for each side exercise the marking probabilities.
     */
    TEST(OgataSimulatorTest, RecoversPoissonCountMomentsWithoutExcitation)
    {
        auto parameters = poisson_parameters();
        parameters.baseline_buy = 2.0;
        parameters.baseline_sell = 3.0;
        const OgataSimulator simulator{parameters};
        constexpr Time horizon = 4.0;
        constexpr std::size_t paths = 2048;
        std::array<Decimal, 2> sums{};
        std::array<Decimal, 2> squared_sums{};

        for (std::size_t seed = 0; seed < paths; ++seed)
        {
            std::array<Decimal, 2> counts{};
            for (const auto& event : simulator.simulate(horizon, seed))
            {
                ++counts[event.side == OrderSide::Buy ? 0U : 1U];
            }
            for (std::size_t side = 0; side < counts.size(); ++side)
            {
                sums[side] += counts[side];
                squared_sums[side] += counts[side] * counts[side];
            }
        }

        const std::array<Decimal, 2> expected{parameters.baseline_buy * horizon,
                                              parameters.baseline_sell * horizon};
        for (std::size_t side = 0; side < expected.size(); ++side)
        {
            SCOPED_TRACE(side);
            const Decimal mean = sums[side] / static_cast<Decimal>(paths);
            const Decimal variance = squared_sums[side] / static_cast<Decimal>(paths) - mean * mean;
            EXPECT_NEAR(mean, expected[side], 0.4);
            EXPECT_NEAR(variance, expected[side], 2.0);
        }
    }

    /**
     * @brief Check both stationary means with four distinct decay rates.
     *
     * @details The integrated kernel rows are (0.30,0.20) and (0.15,0.25).
     * The mean-rate equation lambda = mu + K*lambda has solution (3,4).
     * Discard each path's initial transient before counting.
     */
    TEST(OgataSimulatorTest, RecoversBivariateRatesWithDistinctDecayParameters)
    {
        HawkesParameters parameters;
        parameters.baseline_buy = 1.3;
        parameters.baseline_sell = 2.55;
        parameters.alpha_buy_buy = 0.15;
        parameters.alpha_buy_sell = 0.4;
        parameters.alpha_sell_buy = 0.225;
        parameters.alpha_sell_sell = 1.0;
        parameters.beta_buy_buy = 0.5;
        parameters.beta_buy_sell = 2.0;
        parameters.beta_sell_buy = 1.5;
        parameters.beta_sell_sell = 4.0;
        const OgataSimulator simulator{parameters};

        constexpr Time warmup = 128.0;
        constexpr Time observation = 512.0;
        constexpr std::size_t paths = 128;
        std::array<std::size_t, 2> counts{};
        for (std::size_t seed = 0; seed < paths; ++seed)
        {
            for (const auto& event : simulator.simulate(warmup + observation, seed))
            {
                if (event.time > warmup)
                {
                    ++counts[event.side == OrderSide::Buy ? 0U : 1U];
                }
            }
        }

        const Time total_observation = observation * static_cast<Time>(paths);
        EXPECT_NEAR(static_cast<Decimal>(counts[0]) / total_observation, 3.0, 0.12);
        EXPECT_NEAR(static_cast<Decimal>(counts[1]) / total_observation, 4.0, 0.12);
    }

    /// Verify each model parameter independently so a missing validation cannot pass.
    TEST(OgataSimulatorTest, RejectsInvalidModelParameters)
    {
        constexpr Decimal infinity = std::numeric_limits<Decimal>::infinity();
        constexpr Decimal nan = std::numeric_limits<Decimal>::quiet_NaN();
        constexpr std::array<Decimal HawkesParameters::*, 6> rates{
            &HawkesParameters::baseline_buy,   &HawkesParameters::baseline_sell,
            &HawkesParameters::alpha_buy_buy,  &HawkesParameters::alpha_buy_sell,
            &HawkesParameters::alpha_sell_buy, &HawkesParameters::alpha_sell_sell};
        constexpr std::array<Decimal HawkesParameters::*, 4> decays{
            &HawkesParameters::beta_buy_buy, &HawkesParameters::beta_buy_sell,
            &HawkesParameters::beta_sell_buy, &HawkesParameters::beta_sell_sell};

        for (std::size_t index = 0; index < rates.size(); ++index)
        {
            SCOPED_TRACE(index);
            for (const Decimal invalid : {-1.0, infinity, nan})
            {
                HawkesParameters parameters;
                parameters.*rates[index] = invalid;
                EXPECT_THROW((void)OgataSimulator{parameters}, OgataParameterError);
            }
        }
        for (std::size_t index = 0; index < decays.size(); ++index)
        {
            SCOPED_TRACE(index);
            for (const Decimal invalid : {0.0, -1.0, infinity, nan})
            {
                HawkesParameters parameters;
                parameters.*decays[index] = invalid;
                EXPECT_THROW((void)OgataSimulator{parameters}, OgataParameterError);
            }
        }
    }

    /// An invalid runtime horizon has a distinct exception from an invalid configuration.
    TEST(OgataSimulatorTest, RejectsInvalidHorizons)
    {
        const OgataSimulator simulator{HawkesParameters{}};
        EXPECT_THROW(simulator.simulate(-1.0), OgataHorizonError);
        EXPECT_THROW(simulator.simulate(std::numeric_limits<Time>::infinity()), OgataHorizonError);
        EXPECT_THROW(simulator.simulate(std::numeric_limits<Time>::quiet_NaN()), OgataHorizonError);
    }

    /// Finite individual rates can still overflow when combined for the proposal.
    TEST(OgataSimulatorTest, ReportsNonFiniteTotalIntensity)
    {
        HawkesParameters parameters;
        parameters.baseline_buy = std::numeric_limits<Decimal>::max();
        parameters.baseline_sell = std::numeric_limits<Decimal>::max();
        const OgataSimulator simulator{parameters};
        EXPECT_THROW(simulator.simulate(1.0), OgataSimulationError);
    }
} // namespace
