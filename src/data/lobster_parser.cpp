#include "data/lobster_parser.hpp"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "common/constants.hpp"

namespace hawkes_market_making::data
{

    namespace
    {

        /// Columns of a message row (the optional message column is not counted).
        constexpr std::size_t kMessageColumns = 6;

        /// Columns used by one price level in an orderbook row.
        constexpr std::size_t kColumnsPerLevel = 4;

        /// Price LOBSTER writes in an empty level (9999999999 for asks, -9999999999 for bids).
        constexpr std::int64_t kEmptyLevelPrice = 9999999999;

        /**
         * @brief Remove spaces, tabs and the Windows '\r' at both ends of a field.
         * @param value Raw field.
         * @return The trimmed field.
         */
        std::string trim(const std::string& value)
        {
            const char* blanks = " \t\r";
            const std::size_t first = value.find_first_not_of(blanks);
            if (first == std::string::npos)
            {
                return "";
            }
            const std::size_t last = value.find_last_not_of(blanks);
            return value.substr(first, last - first + 1);
        }

        /**
         * @brief Split a CSV row on commas and trim every field.
         * @param line One CSV row.
         * @return The fields, in order.
         */
        std::vector<std::string> split_csv(const std::string& line)
        {
            std::vector<std::string> fields;
            std::stringstream stream(line);
            std::string field;
            while (std::getline(stream, field, ','))
            {
                fields.push_back(trim(field));
            }
            return fields;
        }

        /**
         * @brief Read a whole field as an integer.
         * @param text Field to convert.
         * @param value Where the result is written on success.
         * @return False if the field is empty, not a number, or has trailing characters.
         */
        bool to_int(const std::string& text, std::int64_t& value)
        {
            try
            {
                std::size_t used = 0;
                value = std::stoll(text, &used);
                return used == text.size();
            }
            catch (const std::exception&)
            {
                // std::stoll throws on non-numbers and on overflow: both mean a bad row.
                return false;
            }
        }

        /**
         * @brief Read a whole field as a floating point number.
         * @param text Field to convert.
         * @param value Where the result is written on success.
         * @return False if the field is empty, not a number, or has trailing characters.
         */
        bool to_double(const std::string& text, double& value)
        {
            try
            {
                std::size_t used = 0;
                value = std::stod(text, &used);
                return used == text.size();
            }
            catch (const std::exception&)
            {
                return false;
            }
        }

        /**
         * @brief Map the numeric LOBSTER event code to our enum.
         * @param code Value of the type column.
         * @return The event type, or std::nullopt for a code LOBSTER does not define.
         */
        std::optional<EventType> event_type_from_code(std::int64_t code)
        {
            switch (code)
            {
            case 1:
                return EventType::LimitOrder;
            case 2:
                return EventType::Cancel;
            case 3:
                return EventType::Deletion;
            case 4:
                return EventType::Trade;
            case 5:
                return EventType::HiddenTrade;
            case 6:
                return EventType::CrossTrade;
            case 7:
                return EventType::TradingHalt;
            default:
                return std::nullopt;
            }
        }

        /**
         * @brief Open a file and fail early if it does not exist.
         * @param file_path Path to check.
         * @throws std::invalid_argument If the file cannot be opened.
         */
        void check_readable(const std::string& file_path)
        {
            std::ifstream input(file_path);
            if (!input)
            {
                throw std::invalid_argument("LobsterParser: invalid file path: " + file_path);
            }
        }

    } // namespace

    LobsterParser::LobsterParser(std::string file_path) : file_path_(std::move(file_path))
    {
        check_readable(file_path_);
    }

    std::optional<Event> LobsterParser::parse_line(const std::string& line)
    {
        const std::vector<std::string> fields = split_csv(line);
        if (fields.size() < kMessageColumns)
        {
            return std::nullopt;
        }

        Event event{};
        std::int64_t type_code = 0;
        std::int64_t raw_price = 0;
        std::int64_t direction = 0;
        const bool numbers_ok = to_double(fields[0], event.time) && to_int(fields[1], type_code) &&
                                to_int(fields[2], event.order_id) &&
                                to_int(fields[3], event.size) && to_int(fields[4], raw_price) &&
                                to_int(fields[5], direction);
        if (!numbers_ok)
        {
            return std::nullopt;
        }

        const std::optional<EventType> type = event_type_from_code(type_code);
        if (!type)
        {
            return std::nullopt;
        }
        event.type = *type;

        // In LOBSTER the direction is the side of the resting limit order: 1 buy, -1 sell.
        if (direction == 1)
        {
            event.side = OrderSide::Buy;
        }
        else if (direction == -1)
        {
            event.side = OrderSide::Sell;
        }
        else
        {
            return std::nullopt;
        }

        event.price = static_cast<Decimal>(raw_price) / kPriceScale;

        if (fields.size() > kMessageColumns)
        {
            event.message = fields[kMessageColumns];
        }
        return event;
    }

    std::vector<Event> LobsterParser::parse() const
    {
        std::ifstream input(file_path_);
        std::vector<Event> events;
        std::string line;

        while (std::getline(input, line))
        {
            // A bad row (a header, a truncated line...) is skipped so one error does not
            // throw away the whole day of data.
            if (const std::optional<Event> event = parse_line(line))
            {
                events.push_back(*event);
            }
        }
        return events;
    }

    LobsterOrderbookParser::LobsterOrderbookParser(std::string file_path)
        : file_path_(std::move(file_path))
    {
        check_readable(file_path_);
    }

    std::size_t LobsterOrderbookParser::level_count(const std::string& line)
    {
        const std::size_t columns = split_csv(line).size();
        if (columns % kColumnsPerLevel != 0)
        {
            return 0;
        }
        return columns / kColumnsPerLevel;
    }

    std::optional<BookSnapshot> LobsterOrderbookParser::parse_line(const std::string& line)
    {
        const std::vector<std::string> fields = split_csv(line);
        if (fields.empty() || fields.size() % kColumnsPerLevel != 0)
        {
            return std::nullopt;
        }

        BookSnapshot snapshot;
        for (std::size_t i = 0; i < fields.size(); i += kColumnsPerLevel)
        {
            std::int64_t ask_price = 0;
            std::int64_t ask_size = 0;
            std::int64_t bid_price = 0;
            std::int64_t bid_size = 0;
            const bool numbers_ok =
                to_int(fields[i], ask_price) && to_int(fields[i + 1], ask_size) &&
                to_int(fields[i + 2], bid_price) && to_int(fields[i + 3], bid_size);
            if (!numbers_ok)
            {
                return std::nullopt;
            }

            // Empty levels carry the dummy price and size 0: they are not real liquidity.
            if (ask_size > 0 && std::llabs(ask_price) < kEmptyLevelPrice)
            {
                snapshot.asks.push_back(
                    BookLevel{static_cast<Decimal>(ask_price) / kPriceScale, ask_size});
            }
            if (bid_size > 0 && std::llabs(bid_price) < kEmptyLevelPrice)
            {
                snapshot.bids.push_back(
                    BookLevel{static_cast<Decimal>(bid_price) / kPriceScale, bid_size});
            }
        }
        return snapshot;
    }

    std::vector<BookSnapshot> LobsterOrderbookParser::parse() const
    {
        std::ifstream input(file_path_);
        std::vector<BookSnapshot> snapshots;
        std::string line;

        while (std::getline(input, line))
        {
            if (const std::optional<BookSnapshot> snapshot = parse_line(line))
            {
                snapshots.push_back(*snapshot);
            }
        }
        return snapshots;
    }

} // namespace hawkes_market_making::data
