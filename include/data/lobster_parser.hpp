/**
 * @file
 * @brief Readers for the two LOBSTER files: the message file and the orderbook file.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "common/types.hpp"

namespace hawkes_market_making::data
{

    /**
     * @brief Reads a LOBSTER message file into a list of events.
     *
     * @details Each row is `time, type, order_id, size, price, direction`, with the price
     * stored as an integer scaled by kPriceScale. A seventh column, if present, is copied into
     * Event::message. Malformed rows are skipped instead of stopping the whole parse.
     */
    class LobsterParser
    {
      public:
        /**
         * @brief Store the path and check that the file can be opened.
         * @param file_path Path of the LOBSTER message CSV.
         * @throws std::invalid_argument If the file cannot be opened.
         */
        explicit LobsterParser(std::string file_path);

        /**
         * @brief Read every valid row of the file.
         * @return The events in file order. Malformed rows are left out.
         */
        std::vector<Event> parse() const;

        /**
         * @brief Convert one row of the message file into an event.
         * @param line One CSV row, without the line break.
         * @return The event, or std::nullopt if the row is malformed (missing columns,
         * non-numeric values, unknown event type or direction).
         */
        static std::optional<Event> parse_line(const std::string& line);

      private:
        std::string file_path_; ///< Path of the message CSV.
    };

    /**
     * @brief Reads a LOBSTER orderbook file, the book state after each message.
     *
     * @details Each row repeats `ask price, ask size, bid price, bid size` for every level,
     * best level first. LOBSTER fills empty levels with a dummy price and size 0: those levels
     * are left out of the snapshot, so a side can have fewer levels than the file.
     */
    class LobsterOrderbookParser
    {
      public:
        /**
         * @brief Store the path and check that the file can be opened.
         * @param file_path Path of the LOBSTER orderbook CSV.
         * @throws std::invalid_argument If the file cannot be opened.
         */
        explicit LobsterOrderbookParser(std::string file_path);

        /**
         * @brief Read every valid row of the file.
         * @return One snapshot per valid row, in file order.
         */
        std::vector<BookSnapshot> parse() const;

        /**
         * @brief Convert one row of the orderbook file into a snapshot.
         * @param line One CSV row, without the line break.
         * @return The snapshot, or std::nullopt if the row is malformed.
         */
        static std::optional<BookSnapshot> parse_line(const std::string& line);

        /**
         * @brief Number of price levels per side written in one row.
         * @param line One CSV row.
         * @return Number of columns divided by 4 (0 if the row is not a multiple of 4).
         */
        static std::size_t level_count(const std::string& line);

      private:
        std::string file_path_; ///< Path of the orderbook CSV.
    };

} // namespace hawkes_market_making::data
