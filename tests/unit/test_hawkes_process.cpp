/**
 * @file
 * @brief Unit tests for the two-dimensional Hawkes process implementation.
 */

#include <gtest/gtest.h>

#include <cmath>
#include <stdexcept>

#include "common/types.hpp"
#include "hawkes/hawkes_process.hpp"

namespace
{

    using hawkes_market_making::Decimal;
    using hawkes_market_making::OrderSide;
    using hawkes_market_making::hawkes::HawkesMarkovState;
    using hawkes_market_making::hawkes::HawkesParameters;
    using hawkes_market_making::hawkes::HawkesProcess;

    constexpr Decimal kTolerance = 1e-10;

    HawkesParameters stable_parameters()
    {
        HawkesParameters parameters;
        parameters.mu = {{1.0, 2.0}};
        parameters.alpha = {{hawkes_market_making::hawkes::HawkesVector{{0.2, 0.3}},
                             hawkes_market_making::hawkes::HawkesVector{{0.4, 0.5}}}};
        parameters.beta = {{hawkes_market_making::hawkes::HawkesVector{{2.0, 3.0}},
                            hawkes_market_making::hawkes::HawkesVector{{4.0, 5.0}}}};
        return parameters;
    }

    /// @brief The initial intensity is equal to the configured baseline.
    TEST(HawkesProcessTest, InitialIntensityMatchesBaseline)
    {
        const HawkesProcess process(stable_parameters());

        EXPECT_NEAR(process.intensity_buy(), 1.0, kTolerance);
        EXPECT_NEAR(process.intensity_sell(), 2.0, kTolerance);
    }

    /// @brief A buy event adds alpha[i][buy] to each target excitation.
    TEST(HawkesProcessTest, BuyUpdateAddsExcitationToBothTargets)
    {
        HawkesProcess process(stable_parameters());

        process.update(OrderSide::Buy);

        EXPECT_NEAR(process.state().excitation[0][0], 0.2, kTolerance);
        EXPECT_NEAR(process.state().excitation[1][0], 0.4, kTolerance);
        EXPECT_NEAR(process.intensity_buy(), 1.2, kTolerance);
        EXPECT_NEAR(process.intensity_sell(), 2.4, kTolerance);
    }

    /// @brief A sell event adds excitation using the sell column.
    TEST(HawkesProcessTest, SellUpdateAddsExcitationToBothTargets)
    {
        HawkesProcess process(stable_parameters());

        process.update(OrderSide::Sell);

        EXPECT_NEAR(process.state().excitation[0][1], 0.3, kTolerance);
        EXPECT_NEAR(process.state().excitation[1][1], 0.5, kTolerance);
        EXPECT_NEAR(process.intensity_buy(), 1.3, kTolerance);
        EXPECT_NEAR(process.intensity_sell(), 2.5, kTolerance);
    }

    /// @brief Each source contribution decays with its target/source beta value.
    TEST(HawkesProcessTest, DecayUsesMatrixDecayRates)
    {
        HawkesProcess process(stable_parameters());
        process.update(OrderSide::Buy);

        process.decay(0.5);

        const Decimal buy_excitation = 0.2 * std::exp(-2.0 * 0.5);
        const Decimal sell_excitation = 0.4 * std::exp(-4.0 * 0.5);

        EXPECT_NEAR(process.state().excitation[0][0], buy_excitation, kTolerance);
        EXPECT_NEAR(process.state().excitation[1][0], sell_excitation, kTolerance);
        EXPECT_NEAR(process.intensity_buy(), 1.0 + buy_excitation, kTolerance);
        EXPECT_NEAR(process.intensity_sell(), 2.0 + sell_excitation, kTolerance);
    }

    /// @brief A supplied Markov state can be advanced without changing the internal state.
    TEST(HawkesProcessTest, ExternalStateDecayDoesNotModifyInternalState)
    {
        HawkesProcess process(stable_parameters());
        HawkesMarkovState state;

        process.update(state, OrderSide::Buy);
        process.decay(state, 1.0);

        EXPECT_NEAR(state.excitation[0][0], 0.2 * std::exp(-2.0), kTolerance);
        EXPECT_NEAR(state.excitation[1][0], 0.4 * std::exp(-4.0), kTolerance);
        EXPECT_NEAR(process.state().excitation[0][0], 0.0, kTolerance);
    }

    /// @brief Negative elapsed time is rejected.
    TEST(HawkesProcessTest, NegativeDecayThrows)
    {
        HawkesProcess process(stable_parameters());

        EXPECT_THROW(process.decay(-0.1), std::invalid_argument);
    }

    /// @brief The branching matrix contains alpha divided by beta entrywise.
    TEST(HawkesProcessTest, BranchingMatrixUsesAlphaOverBeta)
    {
        const HawkesProcess process(stable_parameters());
        const auto branching = process.branching_matrix();

        EXPECT_NEAR(branching[0][0], 0.1, kTolerance);
        EXPECT_NEAR(branching[0][1], 0.1, kTolerance);
        EXPECT_NEAR(branching[1][0], 0.1, kTolerance);
        EXPECT_NEAR(branching[1][1], 0.1, kTolerance);
    }

    /// @brief A known branching matrix has the analytically expected spectral radius.
    TEST(HawkesProcessTest, SpectralRadiusMatchesAnalyticEigenvalue)
    {
        HawkesParameters parameters;
        parameters.mu = {{1.0, 1.0}};
        parameters.alpha = {{hawkes_market_making::hawkes::HawkesVector{{0.1, 0.2}},
                             hawkes_market_making::hawkes::HawkesVector{{0.3, 0.4}}}};
        parameters.beta = {{hawkes_market_making::hawkes::HawkesVector{{1.0, 1.0}},
                            hawkes_market_making::hawkes::HawkesVector{{1.0, 1.0}}}};

        const HawkesProcess process(parameters);

        // Eigenvalues of [[0.1,0.2],[0.3,0.4]] are
        // (0.5 +/- sqrt(0.33)) / 2.
        const Decimal positive = (0.5 + std::sqrt(0.33)) * 0.5;
        const Decimal negative = (0.5 - std::sqrt(0.33)) * 0.5;
        const Decimal expected = std::max(std::abs(positive), std::abs(negative));

        EXPECT_NEAR(process.spectral_radius(), expected, kTolerance);
    }

    /// @brief Reset clears every excitation entry in the Markov state.
    TEST(HawkesProcessTest, ResetClearsState)
    {
        HawkesProcess process(stable_parameters());
        process.update(OrderSide::Buy);
        process.update(OrderSide::Sell);

        process.reset();

        for (const auto& target_row : process.state().excitation)
        {
            for (const Decimal excitation : target_row)
            {
                EXPECT_DOUBLE_EQ(excitation, 0.0);
            }
        }
    }

    /// @brief Invalid baselines are rejected by the constructor.
    TEST(HawkesProcessTest, ConstructorRejectsNegativeBaseline)
    {
        HawkesParameters parameters = stable_parameters();
        parameters.mu[0] = -1.0;

        EXPECT_THROW(HawkesProcess process(parameters), std::invalid_argument);
    }

    /// @brief Invalid excitation values are rejected by the constructor.
    TEST(HawkesProcessTest, ConstructorRejectsNegativeExcitation)
    {
        HawkesParameters parameters = stable_parameters();
        parameters.alpha[0][1] = -0.1;

        EXPECT_THROW(HawkesProcess process(parameters), std::invalid_argument);
    }

    /// @brief Non-positive decay rates are rejected by the constructor.
    TEST(HawkesProcessTest, ConstructorRejectsNonPositiveDecay)
    {
        HawkesParameters parameters = stable_parameters();
        parameters.beta[1][0] = 0.0;

        EXPECT_THROW(HawkesProcess process(parameters), std::invalid_argument);
    }

    /// @brief An explosive parameter set is rejected through stability validation.
    TEST(HawkesProcessTest, ConstructorRejectsExplosiveProcess)
    {
        HawkesParameters parameters;
        parameters.mu = {{1.0, 1.0}};
        parameters.alpha = {{hawkes_market_making::hawkes::HawkesVector{{1.0, 0.5}},
                             hawkes_market_making::hawkes::HawkesVector{{0.5, 1.0}}}};
        parameters.beta = {{hawkes_market_making::hawkes::HawkesVector{{1.0, 1.0}},
                            hawkes_market_making::hawkes::HawkesVector{{1.0, 1.0}}}};

        EXPECT_THROW(HawkesProcess process(parameters), std::invalid_argument);
    }

    /// @brief is_valid reports stable parameters without throwing.
    TEST(HawkesProcessTest, IsValidReportsParameterValidity)
    {
        const HawkesProcess process(stable_parameters());

        EXPECT_TRUE(process.is_valid());
    }

} // namespace
