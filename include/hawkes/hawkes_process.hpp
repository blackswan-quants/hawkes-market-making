#pragma once

#include <vector>

#include "common/types.hpp"

namespace hawkes_market_making::hawkes {

/**
 * @brief Parameters of a bivariate exponential Hawkes process.
 *
 * @details In an alpha or beta field name, the first side is the target
 * intensity and the second side is the source arrival. Baselines, jump
 * amplitudes, and decay rates are in inverse units of the simulation clock.
 */
struct HawkesParameters {
    Decimal baseline_buy = 1.0;   ///< Exogenous buy intensity.
    Decimal baseline_sell = 1.0;  ///< Exogenous sell intensity.
    
    Decimal alpha_buy_buy = 0.1;   ///< Jump in buy intensity after a buy.
    Decimal alpha_buy_sell = 0.1;  ///< Jump in buy intensity after a sell.
    Decimal alpha_sell_buy = 0.1;  ///< Jump in sell intensity after a buy.
    Decimal alpha_sell_sell = 0.1; ///< Jump in sell intensity after a sell.

    Decimal beta_buy_buy = 1.0;    ///< Decay rate of a buy's contribution to buy intensity.
    Decimal beta_buy_sell = 1.0;   ///< Decay rate of a sell's contribution to buy intensity.
    Decimal beta_sell_buy = 1.0;   ///< Decay rate of a buy's contribution to sell intensity.
    Decimal beta_sell_sell = 1.0;  ///< Decay rate of a sell's contribution to sell intensity.
};

class HawkesProcess {
public:
    explicit HawkesProcess(HawkesParameters parameters = {});

    Decimal intensity_buy(Time time, Decimal excitation_buy, Decimal excitation_sell) const;
    Decimal intensity_sell(Time time, Decimal excitation_buy, Decimal excitation_sell) const;
    Decimal spectral_radius() const;

private:
    HawkesParameters parameters_;
};

} // namespace hawkes_market_making::hawkes
