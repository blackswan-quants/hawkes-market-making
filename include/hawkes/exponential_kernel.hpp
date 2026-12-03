/**
 * @file
 * @brief Exponential kernel for a single Hawkes source-target pair.
 */

#pragma once

#include <cmath>

#include "common/types.hpp"

namespace hawkes_market_making::hawkes
{
    /** @brief Instantaneous jump and decay rate of one excitation contribution. */
    struct ExponentialKernel
    {
        Decimal alpha = 0.1; ///< Instantaneous jump in the target intensity.
        Decimal beta = 1.0;  ///< Decay rate in inverse units of the simulation clock.

        /**
         * @brief Compute the factor for propagating existing excitation.
         *
         * @param lag Elapsed time in the time unit associated with beta.
         * @return The exponential decay factor, independent of the jump amplitude.
         */
        Decimal decay_factor(Decimal lag) const { return std::exp(-beta * lag); }

        /**
         * @brief Evaluate the intensity contribution of one past arrival.
         *
         * @param lag Elapsed time since the arrival.
         * @return The instantaneous jump scaled by the decay factor at lag.
         */
        Decimal evaluate(Decimal lag) const { return alpha * decay_factor(lag); }
    };
} // namespace hawkes_market_making::hawkes
