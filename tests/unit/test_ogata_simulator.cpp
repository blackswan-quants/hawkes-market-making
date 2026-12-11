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
#include <random>
#include <string>

#include <gtest/gtest.h>

namespace
{
    using hawkes_market_making::Decimal;
    using hawkes_market_making::EventType;
    using hawkes_market_making::OrderSide;
    using hawkes_market_making::Time;
    using hawkes_market_making::hawkes::HawkesMarkovState;
    using hawkes_market_making::hawkes::HawkesParameters;
    using hawkes_market_making::hawkes::OgataInputError;
    using hawkes_market_making::hawkes::OgataSimulationError;
    using hawkes_market_making::hawkes::OgataSimulator;

    
    /// Check that a validation error identifies the specific input that failed.
    template <typename Operation>
    void expect_input_error(Operation operation, const std::string& message_prefix)
    {
        try
        {
            operation();
            FAIL() << "Expected OgataInputError for " << message_prefix;
        }
        catch (const OgataInputError& error)
        {
            const std::string message = error.what();
            EXPECT_EQ(message.find(message_prefix), 0U) << message;
        }
    }

    /// Both intensities remain at their baselines when all kernel amplitudes vanish.
    HawkesParameters poisson_parameters()
    {
        HawkesParameters parameters{};
        parameters.alpha = {};
        return parameters;
    }

    // For the count/rate checks, six standard errors give a conservative
    // large-sample normal cutoff (about 2e-9 two-sided per comparison).
    // Across 14 checks the nominal union bound remains below 3e-8.
    constexpr Decimal kStandardErrors = 6.0;
    constexpr std::size_t kSurvivalPaths = 8'192;
    constexpr std::array<Time, 3> kSurvivalLags{0.25, 0.75, 1.5};
    using SurvivalCounts = std::array<std::size_t, kSurvivalLags.size()>;

    /// Integral of a single transient intensity contribution over a waiting time.
    static Decimal integrated_excitation(Decimal amplitude, Decimal beta, Time lag)
    {
        return -amplitude * std::expm1(-beta * lag) / beta;
    }

    /// Record whether a real or right-censored waiting time survives each fixed lag.
    static void count_survival(SurvivalCounts& survivors, Time wait)
    {
        for (std::size_t index = 0; index < kSurvivalLags.size(); ++index)
        {
            survivors[index] += wait > kSurvivalLags[index] ? 1U : 0U;
        }
    }

    /// Allocate a familywise error bound across all 18 Bernoulli survival comparisons.
    static void expect_survival(std::size_t survivors, std::size_t paths, Decimal integrated_rate)
    {
        // Two-sided Hoeffding plus the union bound gives familywise error <= 1e-6,
        // even though comparisons at different lags on the same path are dependent.
        constexpr Decimal comparisons = 18.0; // Four isolated states, mixed state, post-event.
        constexpr Decimal family_error = 1e-6;
        const Decimal samples = static_cast<Decimal>(paths);
        const Decimal tolerance =
            std::sqrt(std::log(2.0 * comparisons / family_error) / (2.0 * samples));
        EXPECT_NEAR(static_cast<Decimal>(survivors) / samples, std::exp(-integrated_rate),
                    tolerance);
    }

    //Test 1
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

    //Test 2
    /// Supplying an explicit empty state preserves the legacy seeded simulation path.
    TEST(OgataSimulatorTest, ExplicitZeroStateMatchesDefault)
    {
        const OgataSimulator simulator{HawkesParameters{}};
        const auto expected = simulator.simulate(25.0, 17);
        const auto actual = simulator.simulate(25.0, 17, HawkesMarkovState{});

        ASSERT_FALSE(expected.empty());
        ASSERT_EQ(actual.size(), expected.size());
        for (std::size_t index = 0; index < actual.size(); ++index)
        {
            EXPECT_EQ(actual[index].time, expected[index].time);
            EXPECT_EQ(actual[index].side, expected[index].side);
        }
    }

    //Test 3
    /// Each isolated state contributes only to its target row and uses its own decay.
    TEST(OgataSimulatorTest, UsesInitialExcitationForFirstProposalAndSide)
    {
        auto parameters = poisson_parameters();
        parameters.mu = {0.0, 0.0};
        parameters.beta = {{{0.35, 0.9}, {2.0, 4.0}}};
        const OgataSimulator simulator{parameters};
        const std::array<Decimal, 4> betas{0.35, 0.9, 2.0, 4.0};
        const std::array<Decimal, 4> amplitudes{1.4, 1.8, 2.2, 2.6};

        for (std::size_t pair = 0; pair < betas.size(); ++pair)
        {
            const std::size_t target = pair / 2;
            const std::size_t source = pair % 2;
            SCOPED_TRACE(::testing::Message() << "target=" << target << " source=" << source);
            HawkesMarkovState initial_state;
            initial_state.excitation[target][source] = amplitudes[pair];
            const OrderSide expected_side = target == 0 ? OrderSide::Buy : OrderSide::Sell;
            SurvivalCounts survivors{};
            for (std::size_t seed = 0; seed < kSurvivalPaths; ++seed)
            {
                const auto events = simulator.simulate(kSurvivalLags.back(), seed, initial_state);
                for (const auto& event : events)
                {
                    ASSERT_EQ(event.side, expected_side);
                }
                const Time wait =
                    events.empty() ? std::numeric_limits<Time>::infinity() : events.front().time;
                count_survival(survivors, wait);
            }
            for (std::size_t index = 0; index < kSurvivalLags.size(); ++index)
            {
                const Time lag = kSurvivalLags[index];
                SCOPED_TRACE(lag);
                expect_survival(survivors[index], kSurvivalPaths,
                                integrated_excitation(amplitudes[pair], betas[pair], lag));
            }
        }
    }

    //Test 4
    /// Check the first-arrival law with all four decays and preserve the caller's state.
    TEST(OgataSimulatorTest, DecaysACopyOfInitialExcitationBeforeAcceptance)
    {
        auto parameters = poisson_parameters();
        parameters.mu = {0.15, 0.25};
        parameters.beta = {{{0.35, 0.9}, {2.0, 4.0}}};
        HawkesMarkovState initial_state;
        initial_state.excitation[0] = {0.4, 0.6};
        initial_state.excitation[1] = {0.9, 1.1};
        const auto stored_excitation = initial_state.excitation;
        const OgataSimulator simulator{parameters};

        SurvivalCounts survivors{};
        for (std::size_t seed = 0; seed < kSurvivalPaths; ++seed)
        {
            const auto events = simulator.simulate(kSurvivalLags.back(), seed, initial_state);
            const Time wait =
                events.empty() ? std::numeric_limits<Time>::infinity() : events.front().time;
            count_survival(survivors, wait);
        }
        EXPECT_EQ(initial_state.excitation, stored_excitation);
        for (std::size_t index = 0; index < kSurvivalLags.size(); ++index)
        {
            const Time lag = kSurvivalLags[index];
            SCOPED_TRACE(lag);
            const Decimal integrated_rate = 0.4 * lag + integrated_excitation(0.4, 0.35, lag) +
                                            integrated_excitation(0.6, 0.9, lag) +
                                            integrated_excitation(0.9, 2.0, lag) +
                                            integrated_excitation(1.1, 4.0, lag);
            expect_survival(survivors[index], kSurvivalPaths, integrated_rate);
        }
    }

    //Test 5
    /// Condition on the first sell and check the waiting time before any second event.
    TEST(OgataSimulatorTest, RecoversWaitingTimeAfterAcceptedSell)
    {
        auto parameters = poisson_parameters();
        parameters.mu = {0.0, 1.0};
        parameters.alpha[0][1] = 1.8;
        parameters.beta[0][1] = 1.25;
        const OgataSimulator simulator{parameters};

        constexpr Time first_arrival_cutoff = 3.0;
        SurvivalCounts survivors{};
        std::size_t eligible_paths = 0;
        for (std::size_t seed = 0; seed < kSurvivalPaths; ++seed)
        {
            const auto events =
                simulator.simulate(first_arrival_cutoff + kSurvivalLags.back(), seed);
            if (events.empty() || events.front().time > first_arrival_cutoff)
            {
                continue;
            }
            ASSERT_EQ(events.front().side, OrderSide::Sell);
            ++eligible_paths;
            // Selection depends only on the first event. Every selected path
            // is observable for all probe lags after that first event.
            const Time wait = events.size() > 1 ? events[1].time - events.front().time
                                                : std::numeric_limits<Time>::infinity();
            count_survival(survivors, wait);
        }
        ASSERT_GT(eligible_paths, kSurvivalPaths / 2);
        for (std::size_t index = 0; index < kSurvivalLags.size(); ++index)
        {
            const Time lag = kSurvivalLags[index];
            SCOPED_TRACE(lag);
            const Decimal integrated_rate = lag + integrated_excitation(1.8, 1.25, lag);
            expect_survival(survivors[index], eligible_paths, integrated_rate);
        }
    }

    //Test 6
    /// Validate every target/source entry before drawing proposals, including at zero horizon.
    TEST(OgataSimulatorTest, RejectsInvalidInitialExcitation)
    {
        const OgataSimulator simulator{HawkesParameters{}};
        constexpr Decimal infinity = std::numeric_limits<Decimal>::infinity();
        constexpr Decimal nan = std::numeric_limits<Decimal>::quiet_NaN();
        const HawkesMarkovState zero_state;
        for (std::size_t target = 0; target < zero_state.excitation.size(); ++target)
        {
            SCOPED_TRACE(target);
            for (std::size_t source = 0; source < zero_state.excitation[target].size(); ++source)
            {
                SCOPED_TRACE(source);
                for (const Decimal invalid : {-1.0, infinity, nan})
                {
                    auto state = zero_state;
                    state.excitation[target][source] = invalid;
                    const std::string field = "Ogata initial excitation[" + std::to_string(target) +
                                              "][" + std::to_string(source) + "]";
                    expect_input_error([&] { simulator.simulate(0.0, 17, state); }, field);
                }
            }
        }
    }

    //Test 7
    /// Individually valid carried excitations can still overflow the total proposal rate.
    TEST(OgataSimulatorTest, ReportsOverflowFromInitialExcitation)
    {
        HawkesMarkovState initial_state;
        initial_state.excitation[0][0] = std::numeric_limits<Decimal>::max();
        initial_state.excitation[1][1] = std::numeric_limits<Decimal>::max();
        const OgataSimulator simulator{HawkesParameters{}};

        EXPECT_THROW(simulator.simulate(1.0, 17, initial_state), OgataSimulationError);
    }

    //Test 8
    /// Excitation alone cannot create the first arrival when the initial state is empty.
    TEST(OgataSimulatorTest, ReturnsEmptyPathsForZeroHorizonOrZeroBaselines)
    {
        EXPECT_TRUE(OgataSimulator{HawkesParameters{}}.simulate(0.0).empty());

        HawkesParameters parameters;
        parameters.mu = {0.0, 0.0};
        EXPECT_TRUE(OgataSimulator{parameters}.simulate(100.0).empty());
    }

    //Test 9
    /// Exercise both univariate reductions through the normal bivariate API.
    TEST(OgataSimulatorTest, CanDisableEitherSideWithParameters)
    {
        for (const OrderSide active_side : {OrderSide::Buy, OrderSide::Sell})
        {
            const bool buy_only = active_side == OrderSide::Buy;
            auto parameters = poisson_parameters();
            parameters.mu = {buy_only ? 2.0 : 0.0, buy_only ? 0.0 : 2.0};
            parameters.alpha[0][0] = buy_only ? 0.4 : 0.0;
            parameters.alpha[1][1] = buy_only ? 0.0 : 0.4;

            const auto events = OgataSimulator{parameters}.simulate(30.0, 31);
            ASSERT_FALSE(events.empty());
            for (const auto& event : events)
            {
                EXPECT_EQ(event.side, active_side);
            }
        }
    }

    //Test 10
    /// Test the source column in both directions against finite-horizon count expectations.
    TEST(OgataSimulatorTest, RoutesOneWayCrossExcitationUsingTheSourceColumn)
    {
        struct Scenario
        {
            OrderSide source;
            Decimal baseline;
            Decimal alpha;
            Decimal beta;
        };
        constexpr std::array<Scenario, 2> scenarios{{
            {OrderSide::Buy, 2.0, 0.8, 2.0},
            {OrderSide::Sell, 1.5, 1.2, 0.75},
        }};
        constexpr std::size_t paths = 2'048;
        constexpr Decimal samples = static_cast<Decimal>(paths);

        for (const auto& scenario : scenarios)
        {
            const bool buy_source = scenario.source == OrderSide::Buy;
            SCOPED_TRACE(buy_source ? "buy to sell" : "sell to buy");
            auto parameters = poisson_parameters();
            parameters.mu = {buy_source ? scenario.baseline : 0.0, buy_source ? 0.0 : scenario.baseline};
            if (buy_source)
            {
                parameters.alpha[1][0] = scenario.alpha;
                parameters.beta[1][0] = scenario.beta;
            }
            else
            {
                parameters.alpha[0][1] = scenario.alpha;
                parameters.beta[0][1] = scenario.beta;
            }
            const OgataSimulator simulator{parameters};

            for (const Time horizon : {1.0, 8.0})
            {
                SCOPED_TRACE(horizon);
                std::size_t source_count = 0;
                std::size_t target_count = 0;
                for (std::size_t seed = 0; seed < paths; ++seed)
                {
                    const auto events = simulator.simulate(horizon, seed);
                    if (!events.empty())
                    {
                        ASSERT_EQ(events.front().side, scenario.source);
                    }
                    for (const auto& event : events)
                    {
                        if (event.side == scenario.source)
                        {
                            ++source_count;
                        }
                        else
                        {
                            ++target_count;
                        }
                    }
                }

                const Decimal source_mean = scenario.baseline * horizon;
                const Decimal branching_mass = scenario.alpha / scenario.beta;
                const Decimal target_mean =
                    scenario.baseline * branching_mass *
                    (horizon + std::expm1(-scenario.beta * horizon) / scenario.beta);
                // Given the source times, the target is Poisson with a random mean.
                // The extra variance is mu*integral(m(u)^2 du), where one source
                // contributes m(u) <= alpha/beta. Thus Var <= mean*(1+alpha/beta).
                const Decimal target_variance_bound = target_mean * (1.0 + branching_mass);
                EXPECT_NEAR(static_cast<Decimal>(source_count) / samples, source_mean,
                            kStandardErrors * std::sqrt(source_mean / samples));
                EXPECT_NEAR(static_cast<Decimal>(target_count) / samples, target_mean,
                            kStandardErrors * std::sqrt(target_variance_bound / samples));
            }
        }
    }

    //Test 11
    /**
     * @brief Check both Poisson count distributions through their first two moments.
     *
     * @details A side with constant rate mu has mean and variance mu*T.
     * Separate checks for each side exercise the marking probabilities.
     */
    TEST(OgataSimulatorTest, RecoversPoissonCountMomentsWithoutExcitation)
    {
        auto parameters = poisson_parameters();
        parameters.mu = {2.0, 3.0};
        const OgataSimulator simulator{parameters};
        constexpr Time horizon = 4.0;
        constexpr std::size_t paths = 4096;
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

        const std::array<Decimal, 2> expected{parameters.mu[0] * horizon,
                                             parameters.mu[1] * horizon};
        for (std::size_t side = 0; side < expected.size(); ++side)
        {
            SCOPED_TRACE(side);
            const Decimal mean = sums[side] / static_cast<Decimal>(paths);
            constexpr Decimal samples = static_cast<Decimal>(paths);
            const Decimal poisson_mean = expected[side];
            const Decimal variance = (squared_sums[side] - samples * mean * mean) / (samples - 1.0);
            // For Poisson X, the fourth central moment is mu + 3*mu^2.
            // This gives Var(unbiased sample variance) = mu/n + 2*mu^2/(n-1).
            const Decimal mean_se = std::sqrt(poisson_mean / samples);
            const Decimal variance_se = std::sqrt(
                poisson_mean / samples + 2.0 * poisson_mean * poisson_mean / (samples - 1.0));
            EXPECT_NEAR(mean, poisson_mean, kStandardErrors * mean_se);
            EXPECT_NEAR(variance, poisson_mean, kStandardErrors * variance_se);
        }
    }

    //Test 12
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
        parameters.mu = {1.3, 2.55};
        parameters.alpha = {{{0.15, 0.4}, {0.225, 1.0}}};
        parameters.beta = {{{0.5, 2.0}, {1.5, 4.0}}};
        const OgataSimulator simulator{parameters};

        constexpr Time warmup = 128.0;
        constexpr Time observation = 512.0;
        constexpr std::size_t paths = 128;
        std::array<Decimal, 2> sums{};
        std::array<Decimal, 2> squared_sums{};
        for (std::size_t seed = 0; seed < paths; ++seed)
        {
            std::array<Decimal, 2> counts{};
            for (const auto& event : simulator.simulate(warmup + observation, seed))
            {
                if (event.time > warmup)
                {
                    ++counts[event.side == OrderSide::Buy ? 0U : 1U];
                }
            }
            for (std::size_t side = 0; side < counts.size(); ++side)
            {
                const Decimal rate = counts[side] / observation;
                sums[side] += rate;
                squared_sums[side] += rate * rate;
            }
        }

        constexpr std::array<Decimal, 2> expected_rates{3.0, 4.0};
        constexpr Decimal samples = static_cast<Decimal>(paths);
        for (std::size_t side = 0; side < expected_rates.size(); ++side)
        {
            SCOPED_TRACE(side);
            const Decimal mean = sums[side] / samples;
            const Decimal path_variance =
                (squared_sums[side] - samples * mean * mean) / (samples - 1.0);
            // Whole paths are the replicates, so this SE includes within-path clustering.
            // Weight each mean-excitation deficit by its stationary mean K_ij*lambda_j.
            // The largest relative deficit decays at rate at least
            // min(beta_ij)*min(mu_j/lambda_j) = 0.5*(1.3/3) for these parameters.
            constexpr Decimal warmup_decay = 0.5 * (1.3 / 3.0);
            const Decimal warmup_bias_bound =
                expected_rates[side] * std::exp(-warmup_decay * warmup);
            EXPECT_NEAR(mean, expected_rates[side],
                        kStandardErrors * std::sqrt(path_variance / samples) + warmup_bias_bound);
        }
    }

    //Test 13
    /// Verify every parameter entry and the translated Hawkes validation diagnostic.
    TEST(OgataSimulatorTest, RejectsInvalidModelParameters)
    {
        constexpr Decimal infinity =
            std::numeric_limits<Decimal>::infinity();

        constexpr Decimal nan =
            std::numeric_limits<Decimal>::quiet_NaN();

        for (const Decimal invalid : {-1.0, infinity, nan})
        {
            SCOPED_TRACE(invalid);

            for (std::size_t target = 0; target < 2; ++target)
            {
                SCOPED_TRACE(target);

                auto parameters = poisson_parameters();
                parameters.mu[target] = invalid;

                expect_input_error(
                    [&] { (void)OgataSimulator{parameters}; },
                    "Hawkes baseline intensities");

                for (std::size_t source = 0; source < 2; ++source)
                {
                    SCOPED_TRACE(source);

                    parameters = poisson_parameters();
                    parameters.alpha[target][source] = invalid;

                    expect_input_error(
                        [&] { (void)OgataSimulator{parameters}; },
                        "Hawkes excitation parameters");
                }
            }
        }

        for (const Decimal invalid : {0.0, -1.0, infinity, nan})
        {
            SCOPED_TRACE(invalid);

            for (std::size_t target = 0; target < 2; ++target)
            {
                SCOPED_TRACE(target);

                for (std::size_t source = 0; source < 2; ++source)
                {
                    SCOPED_TRACE(source);

                    auto parameters = poisson_parameters();
                    parameters.beta[target][source] = invalid;

                    expect_input_error(
                        [&] { (void)OgataSimulator{parameters}; },
                        "Hawkes decay parameters");
                }
            }
        }
    }

    //Test 14
    /// A negative or non-finite horizon produces an input error that identifies the horizon.
    TEST(OgataSimulatorTest, RejectsInvalidHorizons)
    {
        const OgataSimulator simulator{HawkesParameters{}};
        for (const Time invalid : {-1.0, std::numeric_limits<Time>::infinity(),
                                   std::numeric_limits<Time>::quiet_NaN()})
        {
            SCOPED_TRACE(invalid);
            expect_input_error([&] { simulator.simulate(invalid); }, "Ogata simulation horizon");
        }
    }

    //Test 15
    /// Finite individual rates can still overflow when combined for the proposal.
    TEST(OgataSimulatorTest, ReportsNonFiniteTotalIntensity)
    {
        HawkesParameters parameters;
        parameters.mu = {std::numeric_limits<Decimal>::max(), std::numeric_limits<Decimal>::max()};
        const OgataSimulator simulator{parameters};
        EXPECT_THROW(simulator.simulate(1.0), OgataSimulationError);
    }

    //Test 16
    /// An excess accepted event throws, while reaching the exact budget can complete normally.
    TEST(OgataSimulatorTest, EnforcesAcceptedEventLimit)
    {
        const OgataSimulator simulator{poisson_parameters()};
        constexpr std::size_t seed = 17;
        const auto reference = simulator.simulate(10.0, seed);
        ASSERT_GE(reference.size(), 2U);
        const Time horizon = reference[1].time;
        const auto events = simulator.simulate(horizon, seed, {}, 2.0, 2.0);
        ASSERT_EQ(events.size(), 2U);
        EXPECT_EQ(events[0].time, reference[0].time);
        EXPECT_EQ(events[1].time, reference[1].time);
        EXPECT_TRUE(simulator.simulate(0.0, seed, {}, 1, 1).empty());
        EXPECT_THROW(simulator.simulate(horizon, seed, {}, 1, 2), OgataSimulationError);
        try
        {
            simulator.simulate(horizon, seed, {}, 2, 1);
            FAIL() << "Expected the second accepted event to exceed max_events";
        }
        catch (const OgataSimulationError& error)
        {
            const std::string prefix = "Ogata simulation exceeded max_events (1) at time ";
            const std::string message = error.what();
            ASSERT_EQ(message.find(prefix), 0U);
            EXPECT_DOUBLE_EQ(std::stod(message.substr(prefix.size())), horizon);
        }
    }

    //Test 17
    /// An initial rejection consumes the sole proposal slot even with room for an accepted event.
    TEST(OgataSimulatorTest, CountsRejectedCandidatesAgainstProposalLimit)
    {
        constexpr std::size_t seed = 17;
        constexpr Decimal initial_bound = 4.0;
        std::mt19937_64 generator{seed};
        std::exponential_distribution<Time> exponential{1.0};
        std::uniform_real_distribution<Decimal> uniform{0.0, 1.0};
        const Time first_proposal = exponential(generator) / initial_bound;
        const Decimal first_acceptance_draw = uniform(generator);
        ASSERT_GT(first_acceptance_draw, 0.0);

        auto parameters = poisson_parameters();
        // Set the first acceptance probability below the uniform draw.
        parameters.mu = {initial_bound * first_acceptance_draw / 2.0, 0.0};
        parameters.beta[1][0] = std::numeric_limits<Decimal>::max();
        ASSERT_EQ(std::exp(-parameters.beta[1][0] * first_proposal), 0.0);
        HawkesMarkovState state;
        state.excitation[1][0] = initial_bound - parameters.mu[0];
        ASSERT_EQ(parameters.mu[0] + state.excitation[1][0], initial_bound);
        const OgataSimulator simulator{parameters};
        // After rejection, only the buy baseline remains, so the second candidate is accepted.
        const Time second_proposal = first_proposal + exponential(generator) / parameters.mu[0];
        EXPECT_TRUE(simulator.simulate(first_proposal, seed, state, 1, 1).empty());
        const auto events = simulator.simulate(second_proposal, seed, state, 2, 1);
        ASSERT_EQ(events.size(), 1U);
        EXPECT_EQ(events.front().time, second_proposal);
        try
        {
            simulator.simulate(second_proposal, seed, state, 1, 1);
            FAIL() << "Expected the rejected candidate to consume the sole proposal slot";
        }
        catch (const OgataSimulationError& error)
        {
            const std::string prefix = "Ogata simulation exceeded max_proposals (1) at time ";
            const std::string message = error.what();
            ASSERT_EQ(message.find(prefix), 0U);
            EXPECT_DOUBLE_EQ(std::stod(message.substr(prefix.size())), second_proposal);
        }
    }

    //Test 18
    /// Validate each limit before even a zero-horizon simulation can return.
    TEST(OgataSimulatorTest, RejectsInvalidSimulationLimits)
    {
        const OgataSimulator simulator{poisson_parameters()};
        const auto expect_invalid_limit = [&simulator](auto invalid)
        {
            SCOPED_TRACE(invalid);
            expect_input_error([&] { simulator.simulate(0.0, 17, {}, invalid, 1); }, "max_proposals");
            expect_input_error([&] { simulator.simulate(0.0, 17, {}, 1, invalid); }, "max_events");
        };
        expect_invalid_limit(0);
        expect_invalid_limit(-1);

        constexpr long double infinity = std::numeric_limits<long double>::infinity();
        constexpr long double nan = std::numeric_limits<long double>::quiet_NaN();
        const long double out_of_range = std::ldexp(1.0L, std::numeric_limits<std::size_t>::digits);
        for (const long double invalid : {0.0L, -1.0L, infinity, -infinity, nan, 1.5L, out_of_range})
        {
            expect_invalid_limit(invalid);
        }

        const std::size_t maximum = std::numeric_limits<std::size_t>::max();
        EXPECT_TRUE(simulator.simulate(0.0, 17, {}, maximum, maximum).empty());
    }

    //Test 19
    /// Two finite jumps can overflow the total while the model remains subcritical.
    TEST(OgataSimulatorTest, RejectsPostArrivalTotalOverflowAtHorizon)
    {
        constexpr std::size_t seed = 17;

        const Decimal maximum =
            std::numeric_limits<Decimal>::max();

        const Decimal jump = maximum * 0.75;

        auto parameters = poisson_parameters();
        parameters.mu = {1.0, 0.0};

        const auto reference =
            OgataSimulator{parameters}.simulate(10.0, seed);

        ASSERT_FALSE(reference.empty());

        const Time first_arrival = reference.front().time;

        // The branching matrix has eigenvalues 0.75 and 0.
        parameters.alpha[0][0] = jump;
        parameters.alpha[1][0] = jump;

        parameters.beta[0][0] = maximum;
        parameters.beta[1][0] = maximum;

        const OgataSimulator simulator{parameters};

        EXPECT_THROW(
            simulator.simulate(first_arrival, seed),
            OgataSimulationError);
    }

    //Test 20
    /// A subcritical self-excitation jump can overflow a single carried excitation cell.
    TEST(OgataSimulatorTest, RejectsPostArrivalExcitationOverflow)
    {
        constexpr std::size_t seed = 17;

        const Decimal maximum =
            std::numeric_limits<Decimal>::max();

        const Decimal large = maximum * 0.75;
        const Decimal jump = maximum * 0.99;

        constexpr Time horizon =
            std::numeric_limits<Time>::min() * 4.0;

        auto parameters = poisson_parameters();

        parameters.mu = {0.0, 0.0};
        parameters.beta[0][0] = maximum;

        HawkesMarkovState state{};
        state.excitation[0][0] = large;

        // With no jumps, the reference has the same
        // pre-first-arrival dynamics.
        const auto reference =
            OgataSimulator{parameters}.simulate(horizon, seed, state);

        ASSERT_FALSE(reference.empty());

        const Time first_arrival = reference.front().time;

        ASSERT_LT(first_arrival, horizon);
        ASSERT_EQ(reference.front().side, OrderSide::Buy);

        // Verify that the decayed excitation plus the upcoming jump
        // exceeds max. Subtraction avoids overflowing inside the
        // assertion itself.
        const Decimal remaining =
            large * std::exp(-maximum * first_arrival);

        ASSERT_GT(remaining, maximum - jump);

        // alpha / beta = 0.99 < 1, so construction must succeed.
        parameters.alpha[0][0] = jump;

        const OgataSimulator simulator{parameters};

        EXPECT_THROW(
            simulator.simulate(first_arrival, seed, state),
            OgataSimulationError);
    }

    //Test 21
    /// Check the stability condition inherited from HawkesProcess.
    TEST(OgataSimulatorTest, RejectsNonstationaryModelParameters)
    {
        auto parameters = poisson_parameters();

        parameters.beta = {{
            {1.0, 1.0},
            {1.0, 1.0}
        }};

        parameters.alpha[0][0] = 0.99;

        EXPECT_NO_THROW((void)OgataSimulator{parameters});

        for (const Decimal alpha : {1.0, 1.1})
        {
            SCOPED_TRACE(alpha);

            parameters.alpha[0][0] = alpha;

            expect_input_error(
                [&] { (void)OgataSimulator{parameters}; },
                "Hawkes branching matrix spectral radius");
        }

        // Each entry is below one, but the coupled matrix
        // has radius 1.2.
        parameters.alpha = {{
            {0.6, 0.6},
            {0.6, 0.6}
        }};

        expect_input_error(
            [&] { (void)OgataSimulator{parameters}; },
            "Hawkes branching matrix spectral radius");
    }

} // namespace
