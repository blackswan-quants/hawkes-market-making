/**
 * @file
 * @brief Event-driven Ogata simulation using four exponential excitation states.
 */

#include "hawkes/ogata_simulator.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <random>
#include <string>

#include "hawkes/exponential_kernel.hpp"

namespace hawkes_market_making::hawkes
{
    namespace
    {
        constexpr std::size_t kBuy = 0;
        constexpr std::size_t kSell = 1;

        /// Matrices use the target intensity as the row and the source arrival as the column.
        template <typename Value> using PairMatrix = std::array<std::array<Value, 2>, 2>;

        /// Report the specific invalid baseline or amplitude before generating any proposals.
        void validate_nonnegative(Decimal value, const char* name)
        {
            if (!std::isfinite(value) || value < 0.0)
            {
                throw OgataParameterError(std::string(name) + " must be finite and nonnegative");
            }
        }

        /// Positive decay makes each excitation contribution decrease between arrivals.
        void validate_decay(Decimal value, const char* name)
        {
            if (!std::isfinite(value) || value <= 0.0)
            {
                throw OgataParameterError(std::string(name) + " must be finite and positive");
            }
        }
    } // namespace

    OgataSimulator::OgataSimulator(HawkesParameters parameters) : parameters_(parameters)
    {
        validate_nonnegative(parameters_.baseline_buy, "baseline_buy");
        validate_nonnegative(parameters_.baseline_sell, "baseline_sell");
        validate_nonnegative(parameters_.alpha_buy_buy, "alpha_buy_buy");
        validate_nonnegative(parameters_.alpha_buy_sell, "alpha_buy_sell");
        validate_nonnegative(parameters_.alpha_sell_buy, "alpha_sell_buy");
        validate_nonnegative(parameters_.alpha_sell_sell, "alpha_sell_sell");

        validate_decay(parameters_.beta_buy_buy, "beta_buy_buy");
        validate_decay(parameters_.beta_buy_sell, "beta_buy_sell");
        validate_decay(parameters_.beta_sell_buy, "beta_sell_buy");
        validate_decay(parameters_.beta_sell_sell, "beta_sell_sell");
    }

    std::vector<Event> OgataSimulator::simulate(Time horizon, std::size_t seed) const
    {
        if (!std::isfinite(horizon) || horizon < 0.0)
        {
            throw OgataHorizonError("Ogata simulation horizon must be finite and nonnegative");
        }

        const PairMatrix<ExponentialKernel> kernels{{
            {{{parameters_.alpha_buy_buy, parameters_.beta_buy_buy},
              {parameters_.alpha_buy_sell, parameters_.beta_buy_sell}}},
            {{{parameters_.alpha_sell_buy, parameters_.beta_sell_buy},
              {parameters_.alpha_sell_sell, parameters_.beta_sell_sell}}},
        }};

        // The state suffices to evolve the intensities without scanning the event history.
        PairMatrix<Decimal> excitation{};
        const auto intensities = [this, &excitation]()
        {
            return std::array<Decimal, 2>{
                parameters_.baseline_buy + excitation[kBuy][kBuy] + excitation[kBuy][kSell],
                parameters_.baseline_sell + excitation[kSell][kBuy] + excitation[kSell][kSell]};
        };

        // Rescale a unit-rate exponential draw by the proposal rate at each iteration.
        std::mt19937_64 generator{static_cast<std::mt19937_64::result_type>(seed)};
        std::exponential_distribution<Time> unit_exponential{1.0};
        std::uniform_real_distribution<Decimal> uniform{0.0, 1.0};

        std::vector<Event> events;
        Time time = 0.0;
        while (time < horizon)
        {
            // This is the current right-hand rate. With constant baselines, every
            // nonnegative excitation component can only decay until the next arrival.
            const auto current_rates = intensities();
            const Decimal bound = current_rates[kBuy] + current_rates[kSell];
            if (!std::isfinite(bound))
            {
                throw OgataSimulationError("Ogata simulation total intensity is non-finite");
            }
            if (bound == 0.0)
            {
                break;
            }

            const Time waiting_time = unit_exponential(generator) / bound;
            const Time candidate_time = time + waiting_time;
            if (candidate_time > horizon)
            {
                break;
            }
            if (candidate_time <= time)
            {
                throw OgataSimulationError("Ogata simulation proposal cannot advance time");
            }
            time = candidate_time;

            // The stored excitation already includes the jump amplitudes.
            for (std::size_t target = 0; target < excitation.size(); ++target)
            {
                for (std::size_t source = 0; source < excitation[target].size(); ++source)
                {
                    excitation[target][source] *=
                        kernels[target][source].decay_factor(waiting_time);
                }
            }

            // Acceptance and side selection use the state just before the candidate.
            const auto candidate_rates = intensities();
            const Decimal candidate_total = candidate_rates[kBuy] + candidate_rates[kSell];
            assert(candidate_total <= bound);
            if (uniform(generator) >= candidate_total / bound)
            {
                // A rejected proposal still advanced etime and decayed the state.
                // The next iteration recomputes the bound from that updated state.
                continue;
            }

            const std::size_t source =
                uniform(generator) < candidate_rates[kBuy] / candidate_total ? kBuy : kSell;
            Event event{};
            event.time = time;
            event.type = EventType::MarketOrder;
            event.side = source == kBuy ? OrderSide::Buy : OrderSide::Sell;
            events.push_back(event);

            // One arrival excites both target intensities through its source column.
            for (std::size_t target = 0; target < excitation.size(); ++target)
            {
                excitation[target][source] += kernels[target][source].alpha;
            }
        }

        return events;
    }
} // namespace hawkes_market_making::hawkes
