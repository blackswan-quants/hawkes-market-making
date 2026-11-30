/**
 * @file
 * @brief Ogata thinning for bivariate exponential Hawkes arrivals.
 */

#pragma once

#include <cstddef>
#include <stdexcept>
#include <vector>

#include "common/types.hpp"
#include "hawkes/hawkes_process.hpp"

namespace hawkes_market_making::hawkes
{
    /** @brief Invalid baseline, excitation amplitude, or decay rate. */
    class OgataParameterError : public std::invalid_argument
    {
      public:
        using std::invalid_argument::invalid_argument;
    };

    /** @brief An invalid simulation horizon. */
    class OgataHorizonError : public std::invalid_argument
    {
      public:
        using std::invalid_argument::invalid_argument;
    };

    /** @brief A simulation state or time increment outside the usable numeric range. */
    class OgataSimulationError : public std::runtime_error
    {
      public:
        using std::runtime_error::runtime_error;
    };

    /**
     * @brief Sample market buy and sell arrivals with adaptive thinning.
     *
     * @details The model has constant baselines and one exponential kernel per
     * target/source pair. Both self-excitation and cross-excitation are
     * supported. Every call starts from empty history. A univariate path uses
     * the same algorithm with the inactive side's baseline and all amplitudes
     * involving that side set to zero.
     */
    class OgataSimulator
    {
      public:
        /**
         * @brief Validate and store the shared Hawkes parameters.
         *
         * @param parameters Baselines and excitation amplitudes must be finite
         * and nonnegative. All four decay rates must be finite and positive.
         * @throws OgataParameterError If any of these conditions is violated.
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
         * @return Chronologically ordered synthetic MarketOrder events in
         * the interval (0, horizon]. The populated fields are time, type, and
         * aggressor side. Remaining Event fields have their default values.
         * @throws OgataHorizonError If the horizon is negative or non-finite.
         * @throws OgataSimulationError If the total intensity becomes non-finite
         * or the next proposal cannot advance the representable clock.
         */
        std::vector<Event> simulate(Time horizon, std::size_t seed = 0) const;

      private:
        HawkesParameters parameters_; ///< Validated configuration shared across calls.
    };
} // namespace hawkes_market_making::hawkes
