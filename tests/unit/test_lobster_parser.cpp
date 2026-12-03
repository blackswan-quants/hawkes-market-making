#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

#include "data/lobster_parser.hpp"

namespace
{

    using hawkes_market_making::BookSnapshot;
    using hawkes_market_making::Decimal;
    using hawkes_market_making::Event;
    using hawkes_market_making::EventType;
    using hawkes_market_making::OrderSide;
    using hawkes_market_making::data::LobsterOrderbookParser;
    using hawkes_market_making::data::LobsterParser;

    TEST(LobsterParserTest, ParsesValidCsvRows)
    {
        const auto temp_path = std::filesystem::temp_directory_path() / "lobster_parser_test.csv";

        {
            std::ofstream file(temp_path);
            ASSERT_TRUE(file.is_open());
            file << "1.5,4,42,10,1002500,1,ok\n";
            file << "2.0,1,99,25,1015000,-1,\n";
            file.close();
        }

        LobsterParser parser(temp_path.string());
        const std::vector<Event> events = parser.parse();

        ASSERT_EQ(events.size(), 2u);

        EXPECT_DOUBLE_EQ(events[0].time, 1.5);
        EXPECT_EQ(events[0].type, EventType::Trade);
        EXPECT_EQ(events[0].order_id, 42);
        EXPECT_EQ(events[0].size, 10);
        EXPECT_DOUBLE_EQ(events[0].price, 100.25);
        EXPECT_EQ(events[0].side, OrderSide::Buy);
        EXPECT_EQ(events[0].message, "ok");

        EXPECT_DOUBLE_EQ(events[1].time, 2.0);
        EXPECT_EQ(events[1].type, EventType::LimitOrder);
        EXPECT_EQ(events[1].order_id, 99);
        EXPECT_EQ(events[1].size, 25);
        EXPECT_DOUBLE_EQ(events[1].price, 101.5);
        EXPECT_EQ(events[1].side, OrderSide::Sell);
        EXPECT_TRUE(events[1].message.empty());

        std::filesystem::remove(temp_path);
    }

    TEST(LobsterParserTest, ParsesLobsterNumericEventCodes)
    {
        const auto temp_path =
            std::filesystem::temp_directory_path() / "lobster_parser_numeric_types.csv";

        {
            std::ofstream file(temp_path);
            ASSERT_TRUE(file.is_open());
            file << "1.0,1,100,10,1000000,1\n";
            file << "2.0,2,101,12,1010000,-1\n";
            file << "3.0,3,102,8,1020000,1\n";
            file << "4.0,4,103,4,1030000,-1\n";
            file << "5.0,5,104,6,1040000,1\n";
            file << "6.0,7,105,2,1050000,-1\n";
            file.close();
        }

        LobsterParser parser(temp_path.string());
        const std::vector<Event> events = parser.parse();

        ASSERT_EQ(events.size(), 6u);
        EXPECT_EQ(events[0].type, EventType::LimitOrder);
        EXPECT_EQ(events[1].type, EventType::Cancel);
        EXPECT_EQ(events[2].type, EventType::Deletion);
        EXPECT_EQ(events[3].type, EventType::Trade);
        EXPECT_EQ(events[4].type, EventType::HiddenTrade);
        EXPECT_EQ(events[5].type, EventType::TradingHalt);

        std::filesystem::remove(temp_path);
    }

    TEST(LobsterParserTest, ThrowsForInvalidPath)
    {
        const auto missing_path =
            std::filesystem::temp_directory_path() / "definitely_missing_lobster_file.csv";

        EXPECT_THROW({ LobsterParser parser(missing_path.string()); }, std::invalid_argument);
    }

    /**
     * @brief Check that bad rows are skipped instead of stopping the whole parse.
     */
    TEST(LobsterParserTest, SkipsMalformedLinesInsteadOfThrowing)
    {
        const auto temp_path =
            std::filesystem::temp_directory_path() / "lobster_parser_bad_rows.csv";
        {
            std::ofstream file(temp_path);
            file << "Time,Type,OrderID,Size,Price,Direction\n"; // header
            file << "34200.1,1,1,10,1000000,1\n";
            file << "34200.2,1,2\n";               // truncated
            file << "34200.3,9,3,10,1000000,1\n";  // unknown type
            file << "34200.4,1,4,10,1000000,0\n";  // unknown direction
            file << "34200.5,1,5,ten,1000000,1\n"; // not a number
            file << "34200.6,1,6,10,1000000,-1\n";
        }

        std::vector<Event> events;
        EXPECT_NO_THROW(events = LobsterParser(temp_path.string()).parse());

        ASSERT_EQ(events.size(), 2u);
        EXPECT_EQ(events[0].order_id, 1);
        EXPECT_EQ(events[1].order_id, 6);

        std::filesystem::remove(temp_path);
    }

    /**
     * @brief Check that type 6 (cross trade) has its own event type.
     */
    TEST(LobsterParserTest, ParsesCrossTrade)
    {
        const auto event = LobsterParser::parse_line("34200.1,6,0,500,1000000,-1");

        ASSERT_TRUE(event.has_value());
        EXPECT_EQ(event->type, EventType::CrossTrade);
    }

    /**
     * @brief Check that an orderbook row becomes a snapshot and empty levels are dropped.
     */
    TEST(LobsterParserTest, OrderbookRowSkipsEmptyLevels)
    {
        // Two levels; the second ask level is empty (dummy price, size 0).
        const auto snapshot =
            LobsterOrderbookParser::parse_line("1010000,30,1000000,50,9999999999,0,999900,20");

        ASSERT_TRUE(snapshot.has_value());
        ASSERT_EQ(snapshot->asks.size(), 1u);
        ASSERT_EQ(snapshot->bids.size(), 2u);
        EXPECT_DOUBLE_EQ(snapshot->asks[0].price, 101.0);
        EXPECT_EQ(snapshot->asks[0].volume, 30);
        EXPECT_DOUBLE_EQ(snapshot->bids[1].price, 99.99);
        EXPECT_EQ(
            LobsterOrderbookParser::level_count("1010000,30,1000000,50,9999999999,0,999900,20"),
            2u);
    }

    /**
     * @brief Check that a row whose columns are not a multiple of 4 is rejected.
     */
    TEST(LobsterParserTest, OrderbookRowWithMissingColumnsIsRejected)
    {
        EXPECT_FALSE(LobsterOrderbookParser::parse_line("1010000,30,1000000").has_value());
    }

} // namespace
