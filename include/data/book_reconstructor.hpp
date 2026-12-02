/**
 * @file
 * @brief Limit order book rebuilt event by event from LOBSTER messages.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/types.hpp"

namespace hawkes_market_making::data
{

    /**
     * @brief Order book that is updated one event at a time.
     *
     * @details Call apply() for every event and read best_bid() / best_ask() or snapshot()
     * whenever the state is needed, e.g. after each event. Prices are kept internally as
     * integers scaled by kPriceScale, so the same price always maps to the same level.
     *
     * Orders submitted before the data window are unknown to the book. To handle them:
     * - seed() starts the book from a known state (the first LOBSTER orderbook row);
     * - cancels, deletions and executions with an unknown order ID still reduce the level at
     *   the price and side written in the message.
     */
    class BookReconstructor
    {
      public:
        /// Start with an empty book.
        BookReconstructor() = default;

        /**
         * @brief Replace the current book with a known state.
         * @details The volume of the seeded levels does not belong to any tracked order; later
         * events on those orders are handled as unknown orders.
         * @param snapshot Book to start from, e.g. the first row of the orderbook file.
         */
        void seed(const BookSnapshot& snapshot);

        /**
         * @brief Update the book with one event.
         * @details Limit orders add volume. Cancels, deletions and visible executions remove
         * it. Hidden executions, cross trades and halts do not change the visible book.
         * @param event Event to apply.
         */
        void apply(const Event& event);

        /// @return The highest bid level, or std::nullopt if there are no bids.
        std::optional<BookLevel> best_bid() const;

        /// @return The lowest ask level, or std::nullopt if there are no asks.
        std::optional<BookLevel> best_ask() const;

        /**
         * @brief Current book, best levels first on both sides.
         * @param max_levels Number of levels per side to return; 0 returns them all.
         * @return The book as a snapshot.
         */
        BookSnapshot snapshot(std::size_t max_levels = 0) const;

        /**
         * @brief Compare the top of the book with a reference snapshot.
         * @param reference Expected book, e.g. one row of the LOBSTER orderbook file.
         * @param depth Levels per side written in the reference file.
         * @return True if the first `depth` levels match exactly in price and volume.
         */
        bool matches(const BookSnapshot& reference, std::size_t depth) const;

        /**
         * @brief Build a book from scratch with all the events and return the final state.
         * @details Kept for callers that only need the end of the replay. It does not touch
         * this object.
         * @param events Events in time order.
         * @return The book after the last event.
         */
        BookSnapshot reconstruct(const std::vector<Event>& events) const;

        /// Empty the book and forget every tracked order.
        void reset();

      private:
        /// Price as an integer scaled by kPriceScale, used as map key.
        using ScaledPrice = std::int64_t;

        /// A live order known to the book.
        struct Order
        {
            OrderSide side = OrderSide::Buy; ///< Side of the resting order.
            ScaledPrice price = 0;           ///< Level the order sits on.
            Quantity size = 0;               ///< Remaining size.
        };

        /// @return The levels of one side of the book.
        std::map<ScaledPrice, Quantity>& levels(OrderSide side);

        /**
         * @brief Take volume off one level and drop the level when it is empty.
         * @param side Side of the level.
         * @param price Price of the level.
         * @param size Volume to remove.
         */
        void remove_volume(OrderSide side, ScaledPrice price, Quantity size);

        std::unordered_map<std::int64_t, Order> orders_; ///< Live orders by ID.
        std::map<ScaledPrice, Quantity> bids_;           ///< Bid volume by price.
        std::map<ScaledPrice, Quantity> asks_;           ///< Ask volume by price.
    };

    /**
     * @brief Result of the comparison between a replay and the LOBSTER orderbook file.
     */
    struct ValidationReport
    {
        std::size_t checked_rows = 0;        ///< Rows compared with the reconstructed book.
        std::size_t mismatched_rows = 0;     ///< Rows where the book was different.
        std::size_t first_mismatch_line = 0; ///< First different row (1-based), 0 if none.
        std::size_t skipped_lines = 0;       ///< Line pairs skipped because one was malformed.
    };

    /**
     * @brief Replay a message file and check the book against the orderbook file.
     *
     * @details Line k of the orderbook file is the book after message k. The first valid
     * row is used to seed the book (its message is therefore not applied); every following
     * message is applied and the book compared with its row. If one of the two lines is
     * malformed the pair is skipped, so the files stay aligned.
     *
     * The orderbook file only shows a few levels: orders deeper than that at the seeding
     * time are unknown, so mismatches can appear when those levels reach the top.
     *
     * @param message_path LOBSTER message CSV.
     * @param orderbook_path LOBSTER orderbook CSV of the same day.
     * @return How many rows matched and where the first difference is.
     * @throws std::invalid_argument If one of the files cannot be opened.
     */
    ValidationReport validate_against_orderbook(const std::string& message_path,
                                                const std::string& orderbook_path);

} // namespace hawkes_market_making::data
