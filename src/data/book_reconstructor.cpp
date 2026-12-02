#include "data/book_reconstructor.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

#include "common/constants.hpp"
#include "data/lobster_parser.hpp"

namespace hawkes_market_making::data
{

    namespace
    {

        /**
         * @brief Convert a price to the integer LOBSTER scale.
         * @details Rounding to the nearest integer removes the floating point noise, so two
         * prices computed in different ways still land on the same level.
         * @param price Price in dollars.
         * @return Price times kPriceScale.
         */
        std::int64_t to_scaled(Decimal price) { return std::llround(price * kPriceScale); }

        /**
         * @brief Check two lists of levels for exact equality.
         * @param actual Levels of the reconstructed book.
         * @param expected Levels of the reference.
         * @return True if they have the same length, prices and volumes.
         */
        bool same_levels(const std::vector<BookLevel>& actual,
                         const std::vector<BookLevel>& expected)
        {
            if (actual.size() != expected.size())
            {
                return false;
            }
            for (std::size_t i = 0; i < actual.size(); ++i)
            {
                if (to_scaled(actual[i].price) != to_scaled(expected[i].price) ||
                    actual[i].volume != expected[i].volume)
                {
                    return false;
                }
            }
            return true;
        }

    } // namespace

    std::map<BookReconstructor::ScaledPrice, Quantity>& BookReconstructor::levels(OrderSide side)
    {
        return side == OrderSide::Buy ? bids_ : asks_;
    }

    void BookReconstructor::remove_volume(OrderSide side, ScaledPrice price, Quantity size)
    {
        std::map<ScaledPrice, Quantity>& book_side = levels(side);
        const auto level = book_side.find(price);
        if (level == book_side.end())
        {
            // Nothing to remove: the order sits on a level we never saw.
            return;
        }
        level->second -= size;
        if (level->second <= 0)
        {
            book_side.erase(level);
        }
    }

    void BookReconstructor::seed(const BookSnapshot& snapshot)
    {
        reset();
        for (const BookLevel& level : snapshot.bids)
        {
            bids_[to_scaled(level.price)] += level.volume;
        }
        for (const BookLevel& level : snapshot.asks)
        {
            asks_[to_scaled(level.price)] += level.volume;
        }
    }

    void BookReconstructor::apply(const Event& event)
    {
        const ScaledPrice price = to_scaled(event.price);

        switch (event.type)
        {
        case EventType::LimitOrder:
        {
            orders_[event.order_id] = Order{event.side, price, event.size};
            levels(event.side)[price] += event.size;
            break;
        }

        case EventType::Cancel:
        case EventType::Trade:
        case EventType::Deletion:
        {
            const auto known = orders_.find(event.order_id);
            if (known == orders_.end())
            {
                // The order was submitted before the data window: LOBSTER still gives its
                // price, side and the size that left the book, which is all we need.
                remove_volume(event.side, price, event.size);
                break;
            }

            Order& order = known->second;
            // A deletion removes whatever is left; a cancel or an execution only part of it.
            const Quantity removed =
                event.type == EventType::Deletion ? order.size : std::min(event.size, order.size);
            remove_volume(order.side, order.price, removed);
            order.size -= removed;
            if (order.size <= 0)
            {
                orders_.erase(known);
            }
            break;
        }

        case EventType::HiddenTrade:
        case EventType::CrossTrade:
        case EventType::TradingHalt:
        case EventType::MarketOrder:
        case EventType::BookUpdate:
            // None of these changes the visible depth.
            break;
        }
    }

    std::optional<BookLevel> BookReconstructor::best_bid() const
    {
        if (bids_.empty())
        {
            return std::nullopt;
        }
        const auto& [price, volume] = *bids_.rbegin();
        return BookLevel{static_cast<Decimal>(price) / kPriceScale, volume};
    }

    std::optional<BookLevel> BookReconstructor::best_ask() const
    {
        if (asks_.empty())
        {
            return std::nullopt;
        }
        const auto& [price, volume] = *asks_.begin();
        return BookLevel{static_cast<Decimal>(price) / kPriceScale, volume};
    }

    BookSnapshot BookReconstructor::snapshot(std::size_t max_levels) const
    {
        const std::size_t bid_count =
            max_levels == 0 ? bids_.size() : std::min(max_levels, bids_.size());
        const std::size_t ask_count =
            max_levels == 0 ? asks_.size() : std::min(max_levels, asks_.size());

        BookSnapshot result;
        result.bids.reserve(bid_count);
        result.asks.reserve(ask_count);

        // Bids from the highest price down, asks from the lowest price up.
        for (auto it = bids_.rbegin(); result.bids.size() < bid_count; ++it)
        {
            result.bids.push_back(
                BookLevel{static_cast<Decimal>(it->first) / kPriceScale, it->second});
        }
        for (auto it = asks_.begin(); result.asks.size() < ask_count; ++it)
        {
            result.asks.push_back(
                BookLevel{static_cast<Decimal>(it->first) / kPriceScale, it->second});
        }
        return result;
    }

    bool BookReconstructor::matches(const BookSnapshot& reference, std::size_t depth) const
    {
        const BookSnapshot actual = snapshot(depth);
        return same_levels(actual.bids, reference.bids) && same_levels(actual.asks, reference.asks);
    }

    BookSnapshot BookReconstructor::reconstruct(const std::vector<Event>& events) const
    {
        BookReconstructor book;
        for (const Event& event : events)
        {
            book.apply(event);
        }
        return book.snapshot();
    }

    void BookReconstructor::reset()
    {
        orders_.clear();
        bids_.clear();
        asks_.clear();
    }

    ValidationReport validate_against_orderbook(const std::string& message_path,
                                                const std::string& orderbook_path)
    {
        std::ifstream messages(message_path);
        std::ifstream orderbook(orderbook_path);
        if (!messages || !orderbook)
        {
            throw std::invalid_argument("validate_against_orderbook: cannot open the input files");
        }

        ValidationReport report;
        BookReconstructor book;
        bool seeded = false;
        std::size_t depth = 0;
        std::size_t line_number = 0;
        std::string message_line;
        std::string orderbook_line;

        // Read the two files side by side: line k of one belongs to line k of the other.
        while (std::getline(messages, message_line) && std::getline(orderbook, orderbook_line))
        {
            ++line_number;
            const std::optional<Event> event = LobsterParser::parse_line(message_line);
            const std::optional<BookSnapshot> expected =
                LobsterOrderbookParser::parse_line(orderbook_line);
            if (!event || !expected)
            {
                ++report.skipped_lines;
                continue;
            }

            if (!seeded)
            {
                // The first row already contains the effect of its message, so we start from
                // it and do not apply that message.
                book.seed(*expected);
                depth = LobsterOrderbookParser::level_count(orderbook_line);
                seeded = true;
                continue;
            }

            book.apply(*event);
            ++report.checked_rows;
            if (!book.matches(*expected, depth))
            {
                ++report.mismatched_rows;
                if (report.first_mismatch_line == 0)
                {
                    report.first_mismatch_line = line_number;
                }
            }
        }
        return report;
    }

} // namespace hawkes_market_making::data
