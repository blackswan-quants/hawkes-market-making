/**
 * @file
 * @brief Event-driven Ogata simulation using four exponential excitation states.
 */

#include "hawkes/ogata_simulator.hpp"

#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>
#include <string>

#include "hawkes/exponential_kernel.hpp"

namespace hawkes_market_making::hawkes
{
    /// Baselines and excitation amplitudes may be zero.
    static void validate_nonnegative(Decimal value, const char* name)
    {
        if (!std::isfinite(value) || value < 0.0)
        {
            throw OgataInputError(std::string(name) + " must be finite and nonnegative");
        }
    }

    /// Each kernel must decay at a strictly positive rate.
    static void validate_decay(Decimal value, const char* name)
    {
        if (!std::isfinite(value) || value <= 0.0)
        {
            throw OgataInputError(std::string(name) + " must be finite and positive");
        }
    }

    /// Include the limit and timestamp with enough precision to identify the candidate.
    static std::string limit_error_message(const char* name, std::size_t limit, Time candidate_time)
    {
        std::ostringstream message;
        message << "Ogata simulation exceeded " << name << " (" << limit << ") at time "
                << std::setprecision(std::numeric_limits<Time>::max_digits10) << candidate_time;
        return message.str();
    }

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

    std::vector<Event> OgataSimulator::simulate(Time horizon, std::size_t seed,
                                                HawkesMarkovState initial_state,
                                                OgataSimulationLimit max_proposals,
                                                OgataSimulationLimit max_events) const
    {
        if (!std::isfinite(horizon) || horizon < 0.0)
        {
            throw OgataInputError("Ogata simulation horizon must be finite and nonnegative");
        }

        if (max_proposals.count_ == 0)
        {
            throw OgataInputError(
                "max_proposals must be a finite positive whole number representable by std::size_t");
        }
        if (max_events.count_ == 0)
        {
            throw OgataInputError(
                "max_events must be a finite positive whole number representable by std::size_t");
        }

        // Use the carried excitation to form the first proposal bound. Negative
        // contributions could increase the intensity as they decay and invalidate that bound.
        auto& excitation = initial_state.excitation;
        for (std::size_t target = 0; target < excitation.size(); ++target)
        {
            for (std::size_t source = 0; source < excitation[target].size(); ++source)
            {
                const Decimal value = excitation[target][source];
                if (!std::isfinite(value) || value < 0.0)
                {
                    throw OgataInputError(
                        "Ogata initial excitation[" + std::to_string(target) + "][" +
                        std::to_string(source) + "] must be finite and nonnegative");
                }
            }
        }

        constexpr std::size_t kBuy = 0;
        constexpr std::size_t kSell = 1;

        // Rows are target intensities and columns are source event sides.
        using KernelRow = std::array<ExponentialKernel, 2>;
        using KernelMatrix = std::array<KernelRow, 2>;
        const KernelRow buy_intensity{
            ExponentialKernel{parameters_.alpha_buy_buy, parameters_.beta_buy_buy},
            ExponentialKernel{parameters_.alpha_buy_sell, parameters_.beta_buy_sell},
        };
        const KernelRow sell_intensity{
            ExponentialKernel{parameters_.alpha_sell_buy, parameters_.beta_sell_buy},
            ExponentialKernel{parameters_.alpha_sell_sell, parameters_.beta_sell_sell},
        };
        const KernelMatrix kernels{buy_intensity, sell_intensity};

        const auto intensities = [this, &excitation]()
        {
            return std::array<Decimal, 2>{
                parameters_.baseline_buy + excitation[kBuy][kBuy] + excitation[kBuy][kSell],
                parameters_.baseline_sell + excitation[kSell][kBuy] + excitation[kSell][kSell]};
        };

        const auto checked_total = [](const std::array<Decimal, 2>& rates)
        {
            const Decimal total = rates[kBuy] + rates[kSell];
            if (!std::isfinite(total))
            {
                throw OgataSimulationError("Ogata simulation total intensity is non-finite");
            }
            return total;
        };

        if (horizon == 0.0)
        {
            return {};
        }

        // Rescale a unit-rate exponential draw by the proposal rate at each iteration.
        std::mt19937_64 generator{static_cast<std::mt19937_64::result_type>(seed)};
        std::exponential_distribution<Time> unit_exponential{1.0};
        std::uniform_real_distribution<Decimal> uniform{0.0, 1.0};

        std::vector<Event> events;
        std::size_t proposals = 0;
        Time time = 0.0;
        // The right-hand total rate bounds the intensity between arrivals:
        // every excitation is nonnegative and decays, and the baselines are constant.
        Decimal bound = checked_total(intensities());
        while (time < horizon && bound > 0.0)
        {
            const Time waiting_time = unit_exponential(generator) / bound;
            const Time candidate_time = time + waiting_time;
            if (candidate_time > horizon)
            {
                break;
            }
            if (proposals == max_proposals.count_)
            {
                throw OgataSimulationError(
                    limit_error_message("max_proposals", max_proposals.count_, candidate_time));
            }
            ++proposals;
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
            const Decimal candidate_total = checked_total(candidate_rates);
            // Nonnegative decay factors are at most one. The sums use the
            // same order before and after decay, so the check needs no tolerance.
            if (candidate_total < 0.0 || candidate_total > bound)
            {
                throw OgataSimulationError(
                    "Ogata candidate total intensity violates the thinning bound");
            }
            if (uniform(generator) >= candidate_total / bound)
            {
                // A rejected proposal still advanced time and decayed the state.
                // With no jump, its actual rate is the next proposal bound.
                bound = candidate_total;
                continue;
            }

            if (events.size() == max_events.count_)
            {
                throw OgataSimulationError(
                    limit_error_message("max_events", max_events.count_, time));
            }

            const std::size_t source =
                uniform(generator) < candidate_rates[kBuy] / candidate_total ? kBuy : kSell;
            Event event{};
            event.time = time;
            event.type = EventType::MarketOrder;
            event.side = source == kBuy ? OrderSide::Buy : OrderSide::Sell;
            // One arrival excites both target intensities through its source column.
            for (std::size_t target = 0; target < excitation.size(); ++target)
            {
                excitation[target][source] += kernels[target][source].alpha;
            }
            // Every contribution and baseline is nonnegative. An overflow in
            // any jump propagates to this total, including at the horizon.
            bound = checked_total(intensities());
            events.push_back(event);
        }

        return events;
    }
} // namespace hawkes_market_making::hawkes
