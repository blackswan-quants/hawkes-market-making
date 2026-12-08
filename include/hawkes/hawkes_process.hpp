#pragma once

#include <array>

#include "common/types.hpp"

namespace hawkes_market_making::hawkes
{

    /** @brief Fixed-size vector used for the two Hawkes event dimensions. */
    using HawkesVector = std::array<Decimal, 2>;

    /** @brief Fixed-size 2x2 matrix used for excitation and decay parameters. */
    using HawkesMatrix = std::array<HawkesVector, 2>;

    /**
     * @brief Parameters defining a two-dimensional Hawkes process.
     *
     * Matrix index 0 represents buy events and index 1 represents sell events.
     * In the alpha and beta matrices, the first index is the target intensity and
     * the second index is the source event dimension.
     */
    struct HawkesParameters
    {
        /** @brief Baseline buy and sell intensities, indexed by target dimension. */
        HawkesVector mu{{1.0, 1.0}};

        /**
         * @brief Excitation matrix.
         *
         * alpha[i][j] is the immediate increase in target intensity i caused by
         * one source event j.
         */
        HawkesMatrix alpha{{HawkesVector{{0.1, 0.1}}, HawkesVector{{0.1, 0.1}}}};

        /**
         * @brief Decay-rate matrix.
         *
         * beta[i][j] controls how quickly excitation from source event j decays
         * for target intensity i.
         */
        HawkesMatrix beta{{HawkesVector{{1.0, 1.0}}, HawkesVector{{1.0, 1.0}}}};
    };

    /**
     * @brief Small Markov state of the two-dimensional Hawkes process.
     *
     * The state contains only current excitation values and is therefore small,
     * copyable, and independent of the complete event history.
     */
    struct HawkesMarkovState
    {
        /**
         * @brief Current decaying excitation matrix.
         *
         * excitation[i][j] is the contribution of source dimension j to target
         * intensity i.
         */
        HawkesMatrix excitation{{HawkesVector{{0.0, 0.0}}, HawkesVector{{0.0, 0.0}}}};
    };

    /**
     * @brief Core implementation of a two-dimensional buy/sell Hawkes process.
     *
     * The process stores a baseline vector, 2x2 excitation and decay matrices,
     * and a compact Markov excitation state. It can decay or update that state,
     * evaluate buy/sell intensities, and assess process stability.
     */
    class HawkesProcess
    {
      public:
        /**
         * @brief Construct a Hawkes process from a parameter set.
         * @param parameters Baseline, excitation, and decay parameters.
         * @throws std::invalid_argument if the parameters are invalid or unstable.
         */
        explicit HawkesProcess(HawkesParameters parameters = {});

        /**
         * @brief Decay the internal Markov state over elapsed time.
         * @param elapsed Non-negative amount of time to advance.
         * @throws std::invalid_argument if elapsed is negative or non-finite.
         */
        void decay(Time elapsed);

        /**
         * @brief Decay an externally supplied Markov state over elapsed time.
         * @param state State to modify in place.
         * @param elapsed Non-negative amount of time to advance.
         * @throws std::invalid_argument if elapsed is negative or non-finite.
         */
        void decay(HawkesMarkovState& state, Time elapsed) const;

        /**
         * @brief Update the internal state after observing an event.
         * @param source_event Buy or sell event that adds excitation.
         */
        void update(OrderSide source_event);

        /**
         * @brief Update an externally supplied state after an observed event.
         * @param state State to modify in place.
         * @param source_event Buy or sell event that adds excitation.
         */
        void update(HawkesMarkovState& state, OrderSide source_event) const;

        /**
         * @brief Calculate the intensity of a target event dimension.
         * @param target Buy or sell target dimension.
         * @return Baseline target intensity plus current excitation from both sources.
         */
        Decimal intensity(OrderSide target) const;

        /** @brief Calculate the current buy-event intensity. @return Buy intensity. */
        Decimal intensity_buy() const;

        /** @brief Calculate the current sell-event intensity. @return Sell intensity. */
        Decimal intensity_sell() const;

        /**
         * @brief Calculate buy intensity from supplied excitation values.
         *
         * This compatibility overload does not modify or read the internal state.
         * The time argument is retained for existing callers.
         *
         * @param time Process time supplied by the caller; currently unused.
         * @param excitation_buy Excitation contributed by the buy dimension.
         * @param excitation_sell Excitation contributed by the sell dimension.
         * @return Buy baseline intensity plus both excitation values.
         */
        Decimal intensity_buy(Time time, Decimal excitation_buy, Decimal excitation_sell) const;

        /**
         * @brief Calculate sell intensity from supplied excitation values.
         *
         * This compatibility overload does not modify or read the internal state.
         * The time argument is retained for existing callers.
         *
         * @param time Process time supplied by the caller; currently unused.
         * @param excitation_buy Excitation contributed by the buy dimension.
         * @param excitation_sell Excitation contributed by the sell dimension.
         * @return Sell baseline intensity plus both excitation values.
         */
        Decimal intensity_sell(Time time, Decimal excitation_buy, Decimal excitation_sell) const;

        /**
         * @brief Build the Hawkes branching matrix.
         * @return Matrix G where G[i][j] equals alpha[i][j] divided by beta[i][j].
         */
        HawkesMatrix branching_matrix() const;

        /**
         * @brief Calculate the spectral radius of the branching matrix.
         * @return Largest absolute eigenvalue of the branching matrix.
         */
        Decimal spectral_radius() const;

        /**
         * @brief Validate the parameter set.
         * @throws std::invalid_argument if a parameter is invalid or the process is unstable.
         */
        void validate_parameters() const;

        /**
         * @brief Determine whether the parameter set is valid and stable.
         * @return true if all parameters are valid and the spectral radius is less than one.
         */
        bool is_valid() const noexcept;

        /** @brief Return the configured Hawkes parameters. @return Reference to parameters. */
        const HawkesParameters& parameters() const noexcept { return parameters_; }

        /** @brief Return the current Markov excitation state. @return Reference to state. */
        const HawkesMarkovState& state() const noexcept { return state_; }

        /** @brief Reset all internal excitation values to zero. */
        void reset() noexcept;

      private:
        /** @brief Baseline, excitation, and decay parameters. */
        HawkesParameters parameters_;

        /** @brief Current compact Markov excitation state. */
        HawkesMarkovState state_;
    };

} // namespace hawkes_market_making::hawkes
