#pragma once

#include <array>
#include <cmath>
#include <stdexcept>

#include "common/types.hpp"

namespace hawkes_market_making::hawkes {

using HawkesVector = std::array<Decimal, 2>;
using HawkesMatrix = std::array<HawkesVector, 2>;

struct HawkesParameters {
    // Index 0 is buy and index 1 is sell.
    HawkesVector mu{{1.0, 1.0}};

    // alpha[i][j]: excitation of target intensity i by source event j.
    HawkesMatrix alpha{{
        HawkesVector{{0.1, 0.1}},
        HawkesVector{{0.1, 0.1}}
    }};

    // beta[i][j]: decay rate of excitation from source j in target i.
    HawkesMatrix beta{{
        HawkesVector{{1.0, 1.0}},
        HawkesVector{{1.0, 1.0}}
    }};
};

struct HawkesMarkovState {
    // excitation[i][j] is the decaying contribution of source j to target i.
    HawkesMatrix excitation{{
        HawkesVector{{0.0, 0.0}},
        HawkesVector{{0.0, 0.0}}
    }};
};

class HawkesProcess {
public:
    explicit HawkesProcess(HawkesParameters parameters = {});

    // Decay the process state over an elapsed time interval.
    void decay(Time elapsed);
    void decay(HawkesMarkovState& state, Time elapsed) const;

    // Add excitation for one observed buy or sell event.
    void update(OrderSide source_event);
    void update(HawkesMarkovState& state, OrderSide source_event) const;

    // Intensity of the next buy/sell event from the current state.
    Decimal intensity(OrderSide target) const;
    Decimal intensity_buy() const;
    Decimal intensity_sell() const;

    // Backward-compatible overload: directly combines supplied excitation values
    // with the configured baseline. The time argument is retained for callers
    // that already passed it, but does not modify the state in this overload.
    Decimal intensity_buy(Time time, Decimal excitation_buy, Decimal excitation_sell) const;
    Decimal intensity_sell(Time time, Decimal excitation_buy, Decimal excitation_sell) const;

    // G[i][j] = alpha[i][j] / beta[i][j].
    HawkesMatrix branching_matrix() const;

    // Stability measure: largest absolute eigenvalue of the branching matrix.
    Decimal spectral_radius() const;

    void validate_parameters() const;
    bool is_valid() const noexcept;

    const HawkesParameters& parameters() const noexcept { return parameters_; }
    const HawkesMarkovState& state() const noexcept { return state_; }
    void reset() noexcept;

private:
    HawkesParameters parameters_;
    HawkesMarkovState state_;
};

} // namespace hawkes_market_making::hawkes
