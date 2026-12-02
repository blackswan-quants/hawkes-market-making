#include "hawkes/hawkes_process.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace hawkes_market_making::hawkes
{

    namespace
    {

        /// Convert a buy/sell side to its zero-based matrix index.
        std::size_t side_index(OrderSide side) { return side == OrderSide::Buy ? 0u : 1u; }

    } // namespace

    /**
     * @brief Construct a Hawkes process and validate its parameters.
     * @param parameters Baseline, excitation, and decay matrices.
     * @throws std::invalid_argument when the parameter set is not usable.
     */
    HawkesProcess::HawkesProcess(HawkesParameters parameters) : parameters_(parameters), state_{}
    {
        validate_parameters();
    }

    /**
     * @brief Decay all excitation contributions in the internal Markov state.
     * @param elapsed Amount of process time elapsed.
     * @throws std::invalid_argument if elapsed is negative.
     *
     * Each matrix entry decays according to its own target/source decay rate:
     * @f$R_{ij}(t+\Delta t)=R_{ij}(t)e^{-\beta_{ij}\Delta t}@f$.
     */
    void HawkesProcess::decay(Time elapsed) { decay(state_, elapsed); }

    /**
     * @brief Decay all excitation contributions in an externally supplied state.
     * @param state State whose excitation matrix is updated in place.
     * @param elapsed Amount of process time elapsed.
     * @throws std::invalid_argument if elapsed is negative.
     */
    void HawkesProcess::decay(HawkesMarkovState& state, Time elapsed) const
    {
        if (!std::isfinite(elapsed) || elapsed < 0.0)
        {
            throw std::invalid_argument(
                "Hawkes decay elapsed time must be finite and non-negative");
        }

        for (std::size_t target = 0u; target < 2u; ++target)
        {
            for (std::size_t source = 0u; source < 2u; ++source)
            {
                state.excitation[target][source] *=
                    std::exp(-parameters_.beta[target][source] * elapsed);
            }
        }
    }

    /**
     * @brief Add excitation to the internal state after a buy or sell event.
     * @param source_event Side of the observed event.
     *
     * A source event j adds @f$\alpha_{ij}@f$ to every target intensity i.
     */
    void HawkesProcess::update(OrderSide source_event) { update(state_, source_event); }

    /**
     * @brief Add excitation to an externally supplied state after an event.
     * @param state State whose excitation matrix is updated in place.
     * @param source_event Side of the observed event.
     */
    void HawkesProcess::update(HawkesMarkovState& state, OrderSide source_event) const
    {
        const std::size_t source = side_index(source_event);

        for (std::size_t target = 0u; target < 2u; ++target)
        {
            state.excitation[target][source] += parameters_.alpha[target][source];
        }
    }

    /**
     * @brief Calculate the intensity of a buy or sell event from the internal state.
     * @param target Target event dimension.
     * @return Current intensity, equal to baseline plus all source excitation.
     */
    Decimal HawkesProcess::intensity(OrderSide target) const
    {
        const std::size_t target_index = side_index(target);
        Decimal result = parameters_.mu[target_index];

        for (std::size_t source = 0u; source < 2u; ++source)
        {
            result += state_.excitation[target_index][source];
        }

        return result;
    }

    /** @brief Calculate the current buy intensity. */
    Decimal HawkesProcess::intensity_buy() const { return intensity(OrderSide::Buy); }

    /** @brief Calculate the current sell intensity. */
    Decimal HawkesProcess::intensity_sell() const { return intensity(OrderSide::Sell); }

    /**
     * @brief Calculate buy intensity from separately supplied excitation values.
     * @param time Unused compatibility argument.
     * @param excitation_buy Excitation from the buy dimension.
     * @param excitation_sell Excitation from the sell dimension.
     * @return Baseline buy intensity plus the two excitation values.
     */
    Decimal HawkesProcess::intensity_buy(Time time, Decimal excitation_buy,
                                         Decimal excitation_sell) const
    {
        (void)time;
        return parameters_.mu[0u] + excitation_buy + excitation_sell;
    }

    /**
     * @brief Calculate sell intensity from separately supplied excitation values.
     * @param time Unused compatibility argument.
     * @param excitation_buy Excitation from the buy dimension.
     * @param excitation_sell Excitation from the sell dimension.
     * @return Baseline sell intensity plus the two excitation values.
     */
    Decimal HawkesProcess::intensity_sell(Time time, Decimal excitation_buy,
                                          Decimal excitation_sell) const
    {
        (void)time;
        return parameters_.mu[1u] + excitation_buy + excitation_sell;
    }

    /**
     * @brief Build the Hawkes branching matrix.
     * @return Matrix G where @f$G_{ij}=\alpha_{ij}/\beta_{ij}@f$.
     */
    HawkesMatrix HawkesProcess::branching_matrix() const
    {
        HawkesMatrix result{};

        for (std::size_t target = 0u; target < 2u; ++target)
        {
            for (std::size_t source = 0u; source < 2u; ++source)
            {
                result[target][source] =
                    parameters_.alpha[target][source] / parameters_.beta[target][source];
            }
        }

        return result;
    }

    /**
     * @brief Calculate the spectral radius of the branching matrix.
     * @return Largest absolute eigenvalue of the 2x2 branching matrix.
     *
     * For a matrix [[a,b],[c,d]], the eigenvalues are
     * @f$(a+d \pm \sqrt{(a-d)^2+4bc})/2@f$. This implementation evaluates the
     * real eigenvalues and handles two real roots of the resulting quadratic.
     */
    Decimal HawkesProcess::spectral_radius() const
    {
        const HawkesMatrix g = branching_matrix();

        const Decimal a = g[0u][0u];
        const Decimal b = g[0u][1u];
        const Decimal c = g[1u][0u];
        const Decimal d = g[1u][1u];

        const Decimal trace = a + d;
        const Decimal discriminant = (a - d) * (a - d) + 4.0 * b * c;

        if (discriminant >= 0.0)
        {
            const Decimal sqrt_discriminant = std::sqrt(discriminant);
            const Decimal eigenvalue_one = 0.5 * (trace + sqrt_discriminant);
            const Decimal eigenvalue_two = 0.5 * (trace - sqrt_discriminant);
            return std::max(std::abs(eigenvalue_one), std::abs(eigenvalue_two));
        }

        // A negative discriminant corresponds to complex conjugate eigenvalues.
        const Decimal modulus = std::sqrt((trace * trace - discriminant) * 0.25);
        return std::abs(modulus);
    }

    /**
     * @brief Validate every Hawkes parameter and process stability condition.
     * @throws std::invalid_argument if a parameter is invalid or the process is explosive.
     */
    void HawkesProcess::validate_parameters() const
    {
        for (const Decimal baseline : parameters_.mu)
        {
            if (!std::isfinite(baseline) || baseline < 0.0)
            {
                throw std::invalid_argument(
                    "Hawkes baseline intensities must be finite and non-negative");
            }
        }

        for (std::size_t target = 0u; target < 2u; ++target)
        {
            for (std::size_t source = 0u; source < 2u; ++source)
            {
                const Decimal excitation = parameters_.alpha[target][source];
                const Decimal decay = parameters_.beta[target][source];

                if (!std::isfinite(excitation) || excitation < 0.0)
                {
                    throw std::invalid_argument(
                        "Hawkes excitation parameters must be finite and non-negative");
                }
                if (!std::isfinite(decay) || decay <= 0.0)
                {
                    throw std::invalid_argument(
                        "Hawkes decay parameters must be finite and strictly positive");
                }
            }
        }

        const Decimal radius = spectral_radius();
        if (!std::isfinite(radius) || radius >= 1.0)
        {
            throw std::invalid_argument(
                "Hawkes branching matrix spectral radius must be less than one");
        }
    }

    /**
     * @brief Check whether the parameters satisfy all validation conditions.
     * @return true when the parameter set is valid and stable; false otherwise.
     */
    bool HawkesProcess::is_valid() const noexcept
    {
        try
        {
            validate_parameters();
            return true;
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    /** @brief Reset all Markov excitation values to zero. */
    void HawkesProcess::reset() noexcept { state_ = HawkesMarkovState{}; }

} // namespace hawkes_market_making::hawkes
