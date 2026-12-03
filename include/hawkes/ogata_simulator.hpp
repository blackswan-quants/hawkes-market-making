/**
 * @file
 * @brief Ogata thinning for bivariate exponential Hawkes arrivals.
 *
 * @par References
 * - Y. Ogata (1981). [On Lewis' simulation method for point processes](https://doi.org/10.1109/TIT.1981.1056305).
 *   IEEE Transactions on Information Theory, 27(1), 23–31.
 *   Adaptive thinning for point processes with history-dependent conditional intensities.
 * - P. A. W. Lewis and G. S. Shedler (1979).
 *   [Simulation of nonhomogeneous Poisson processes by thinning](https://doi.org/10.1002/nav.3800260304).
 *   Naval Research Logistics Quarterly, 26(3), 403–413.
 *   The original thinning method based on a dominating intensity.
 * - E. Bacry, I. Mastromatteo, and J.-F. Muzy (2015).
 *   [Hawkes processes in finance](https://doi.org/10.1142/S2382626615500057).
 *   Market Microstructure and Liquidity, 1(1), 1550005.
 *   Proposition 2 gives the Markov representation for exponential kernels,
 *   and Appendix B describes multivariate Hawkes simulation by thinning.
 */

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "common/types.hpp"
#include "hawkes/hawkes_process.hpp"

namespace hawkes_market_making::hawkes
{
    /** @brief An invalid model parameter, horizon, initial excitation, or simulation limit. */
    class OgataInputError : public std::invalid_argument
    {
      public:
        using std::invalid_argument::invalid_argument;
    };

    /** @brief A numeric failure or budget exhaustion during simulation. */
    class OgataSimulationError : public std::runtime_error
    {
      public:
        using std::runtime_error::runtime_error;
    };

    /**
     * @brief Excitation carried into the simulation from prior order flow.
     *
     * @details Rows are target intensities and columns are source event sides.
     * Index zero represents buys and index one represents sells.
     */
    struct HawkesMarkovState
    {
        /// Contributions to intensity at the starting time. The default represents empty history.
        std::array<std::array<Decimal, 2>, 2> excitation{};
    };

    /** @brief A numeric argument for an Ogata proposal or event limit. */
    class OgataSimulationLimit
    {
      public:
        /**
         * @brief Preserve a valid count before the caller's numeric type is lost.
         * @tparam Number The caller's integral or floating-point type.
         * @param value A finite positive whole number representable by std::size_t.
         * @details Implicit conversion lets simulate() accept numeric arguments directly.
         * Invalid inputs are recorded so simulate() can report the parameter by name.
         */
        template <typename Number, std::enable_if_t<std::is_arithmetic_v<Number>, int> = 0>
        OgataSimulationLimit(Number value) noexcept
        {
            if constexpr (std::is_integral_v<Number>)
            {
                constexpr std::size_t maximum = std::numeric_limits<std::size_t>::max();
                if (value > 0 && static_cast<std::uintmax_t>(value) <= maximum)
                {
                    count_ = static_cast<std::size_t>(value);
                }
            }
            else
            {
                // The exclusive power-of-two bound is exact even when SIZE_MAX rounds up.
                const long double upper_bound =
                    std::ldexp(1.0L, std::numeric_limits<std::size_t>::digits);
                if (std::isfinite(value) && value >= 1 && value < upper_bound &&
                    std::trunc(value) == value)
                {
                    count_ = static_cast<std::size_t>(value);
                }
            }
        }

      private:
        friend class OgataSimulator;
        std::size_t count_ = 0; ///< Zero denotes an invalid input.
    };

    /**
     * @brief Sample market buy and sell arrivals with adaptive thinning.
     *
     * @details The model has constant baselines and one exponential kernel per
     * target/source pair. Both self-excitation and cross-excitation are
     * supported. The default initial state represents empty history. A
     * univariate path uses the same algorithm with the inactive side's
     * baseline, kernel amplitudes, and initial excitation set to zero.
     */
    class OgataSimulator
    {
      public:
        /**
         * @brief Validate and store the shared Hawkes parameters.
         *
         * @param parameters Baselines and excitation amplitudes must be finite
         * and nonnegative. All four decay rates must be finite and positive.
         * @throws OgataInputError If any of these conditions is violated.
         * @note This is a finite-horizon simulation. Stationarity is a separate
         * property of the model parameters.
         */
        explicit OgataSimulator(HawkesParameters parameters);

        /**
         * @brief Simulate a single path from time zero through the supplied horizon.
         *
         * @param horizon Elapsed time in the unit used by the model parameters.
         * A horizon of zero returns an empty path.
         * @param seed Seed for the call-local random engine. Identical inputs
         * reproduce the same path with the same standard library implementation.
         * @param initial_state Excitation already accumulated at the start of
         * the run, computed using the same model parameters and time units.
         * Entries must be finite and nonnegative. The simulator evolves a copy,
         * and an omitted state supplies zero excitation.
         * @param max_proposals Maximum in-horizon candidates, including rejected ones.
         * Must be a finite positive whole number that fits in std::size_t.
         * Defaults to one million candidates.
         * @param max_events Maximum accepted arrivals. Must be a finite positive whole
         * number that fits in std::size_t. Defaults to 100,000 events without reserving
         * that capacity.
         * @note A draw beyond the horizon does not consume proposal budget.
         * @return Chronologically ordered synthetic MarketOrder events in
         * the interval (0, horizon]. The populated fields are time, type, and
         * aggressor side. Remaining Event fields have their default values.
         * @throws OgataInputError If the horizon or any initial excitation is negative
         * or non-finite, or either limit is outside the valid count range described above.
         * @throws OgataSimulationError If a candidate would exceed either budget, the
         * thinning bound is violated, an intensity becomes non-finite, or a proposal
         * cannot advance the clock. Budget errors report the limit and candidate time.
         */
        std::vector<Event> simulate(Time horizon, std::size_t seed = 0,
                                    HawkesMarkovState initial_state = {},
                                    OgataSimulationLimit max_proposals = 1'000'000,
                                    OgataSimulationLimit max_events = 100'000) const;

      private:
        HawkesParameters parameters_; ///< Validated configuration shared across calls.
    };
} // namespace hawkes_market_making::hawkes
