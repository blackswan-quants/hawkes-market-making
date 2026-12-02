#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

#include "data/book_reconstructor.hpp"

namespace
{

    using hawkes_market_making::BookLevel;
    using hawkes_market_making::BookSnapshot;
    using hawkes_market_making::Event;
    using hawkes_market_making::EventType;
    using hawkes_market_making::OrderSide;
    using hawkes_market_making::Quantity;
    using hawkes_market_making::data::BookReconstructor;
    using hawkes_market_making::data::validate_against_orderbook;
    using hawkes_market_making::data::ValidationReport;

    TEST(BookReconstructorTest, ReconstructsBidAndAskLevels)
    {
        BookReconstructor reconstructor;

        std::vector<Event> events = {
            Event{0.0, EventType::LimitOrder, 10, 50, 100.0, OrderSide::Buy, ""},
            Event{0.0, EventType::LimitOrder, 11, 30, 101.0, OrderSide::Sell, ""},
            Event{0.0, EventType::LimitOrder, 12, 20, 100.0, OrderSide::Buy, ""},
        };

        const BookSnapshot book = reconstructor.reconstruct(events);

        ASSERT_EQ(book.bids.size(), 1u);
        ASSERT_EQ(book.asks.size(), 1u);
        EXPECT_DOUBLE_EQ(book.bids[0].price, 100.0);
        EXPECT_EQ(book.bids[0].volume, 70);
        EXPECT_DOUBLE_EQ(book.asks[0].price, 101.0);
        EXPECT_EQ(book.asks[0].volume, 30);
    }

    TEST(BookReconstructorTest, AppliesPartialCancelsAndFullDeletions)
    {
        BookReconstructor reconstructor;

        std::vector<Event> events = {
            Event{1.0, EventType::LimitOrder, 20, 50, 99.5, OrderSide::Buy, ""},
            Event{1.1, EventType::Cancel, 20, 20, 99.5, OrderSide::Buy, ""},
            Event{1.2, EventType::Deletion, 20, 0, 99.5, OrderSide::Buy, ""},
        };

        const BookSnapshot book = reconstructor.reconstruct(events);

        EXPECT_TRUE(book.bids.empty());
        EXPECT_TRUE(book.asks.empty());
    }

    TEST(BookReconstructorTest, ReducesBookOnVisibleExecution)
    {
        BookReconstructor reconstructor;

        std::vector<Event> events = {
            Event{2.0, EventType::LimitOrder, 30, 40, 102.0, OrderSide::Buy, ""},
            Event{2.1, EventType::Trade, 30, 15, 102.0, OrderSide::Buy, ""},
        };

        const BookSnapshot book = reconstructor.reconstruct(events);

        ASSERT_EQ(book.bids.size(), 1u);
        EXPECT_DOUBLE_EQ(book.bids[0].price, 102.0);
        EXPECT_EQ(book.bids[0].volume, 25);
    }

    TEST(BookReconstructorTest, IgnoresHiddenTradesAndHalts)
    {
        BookReconstructor reconstructor;

        std::vector<Event> events = {
            Event{3.0, EventType::LimitOrder, 40, 10, 105.0, OrderSide::Sell, ""},
            Event{3.1, EventType::HiddenTrade, 40, 5, 105.0, OrderSide::Sell, ""},
            Event{3.2, EventType::TradingHalt, 0, 0, 0.0, OrderSide::Buy, ""},
        };

        const BookSnapshot book = reconstructor.reconstruct(events);

        ASSERT_EQ(book.asks.size(), 1u);
        EXPECT_DOUBLE_EQ(book.asks[0].price, 105.0);
        EXPECT_EQ(book.asks[0].volume, 10);
    }

    /**
     * @brief Check that best bid and best ask are right after every single event.
     */
    TEST(BookReconstructorTest, BestQuotesFollowEachEvent)
    {
        BookReconstructor book;

        book.apply(Event{1.0, EventType::LimitOrder, 1, 10, 100.0, OrderSide::Buy, ""});
        ASSERT_TRUE(book.best_bid().has_value());
        EXPECT_FALSE(book.best_ask().has_value());
        EXPECT_DOUBLE_EQ(book.best_bid()->price, 100.0);

        book.apply(Event{1.1, EventType::LimitOrder, 2, 5, 101.0, OrderSide::Sell, ""});
        ASSERT_TRUE(book.best_ask().has_value());
        EXPECT_DOUBLE_EQ(book.best_ask()->price, 101.0);

        // A better bid becomes the new best bid.
        book.apply(Event{1.2, EventType::LimitOrder, 3, 7, 100.5, OrderSide::Buy, ""});
        EXPECT_DOUBLE_EQ(book.best_bid()->price, 100.5);
        EXPECT_EQ(book.best_bid()->volume, 7);

        // When it is fully executed the previous level is the best again.
        book.apply(Event{1.3, EventType::Trade, 3, 7, 100.5, OrderSide::Buy, ""});
        EXPECT_DOUBLE_EQ(book.best_bid()->price, 100.0);
    }

    /**
     * @brief Check the top-of-book invariant of slide 6: best bid below best ask.
     */
    TEST(BookReconstructorTest, BestBidStaysBelowBestAsk)
    {
        BookReconstructor book;
        const std::vector<Event> events = {
            Event{1.0, EventType::LimitOrder, 1, 10, 99.0, OrderSide::Buy, ""},
            Event{1.1, EventType::LimitOrder, 2, 10, 101.0, OrderSide::Sell, ""},
            Event{1.2, EventType::LimitOrder, 3, 5, 99.5, OrderSide::Buy, ""},
            Event{1.3, EventType::LimitOrder, 4, 5, 100.5, OrderSide::Sell, ""},
            Event{1.4, EventType::Cancel, 3, 2, 99.5, OrderSide::Buy, ""},
            Event{1.5, EventType::Deletion, 4, 5, 100.5, OrderSide::Sell, ""},
        };

        for (const Event& event : events)
        {
            book.apply(event);
            if (book.best_bid() && book.best_ask())
            {
                EXPECT_LT(book.best_bid()->price, book.best_ask()->price) << "t = " << event.time;
            }
        }
    }

    /**
     * @brief Check that an execution of an order placed before the window still reduces depth.
     */
    TEST(BookReconstructorTest, UnknownOrderExecutionReducesSeededLevel)
    {
        BookReconstructor book;
        BookSnapshot start;
        start.bids.push_back(BookLevel{100.0, 100});
        book.seed(start);

        // Order 999 was never seen: only price, side and size are known.
        book.apply(Event{1.0, EventType::Trade, 999, 40, 100.0, OrderSide::Buy, ""});

        ASSERT_TRUE(book.best_bid().has_value());
        EXPECT_EQ(book.best_bid()->volume, 60);
    }

    /**
     * @brief Check that deleting an unknown order removes the size written in the message.
     */
    TEST(BookReconstructorTest, UnknownOrderDeletionEmptiesItsLevel)
    {
        BookReconstructor book;
        BookSnapshot start;
        start.asks.push_back(BookLevel{101.0, 30});
        book.seed(start);

        book.apply(Event{1.0, EventType::Deletion, 999, 30, 101.0, OrderSide::Sell, ""});

        EXPECT_FALSE(book.best_ask().has_value());
    }

    /**
     * @brief Check that the same price computed in two ways ends up on one level.
     */
    TEST(BookReconstructorTest, SamePriceComputedDifferentlySharesOneLevel)
    {
        BookReconstructor book;

        // 0.1 + 0.2 is not exactly 0.3 in floating point.
        book.apply(Event{1.0, EventType::LimitOrder, 1, 10, 0.1 + 0.2, OrderSide::Buy, ""});
        book.apply(Event{1.1, EventType::LimitOrder, 2, 10, 0.3, OrderSide::Buy, ""});

        const BookSnapshot snapshot = book.snapshot();
        ASSERT_EQ(snapshot.bids.size(), 1u);
        EXPECT_EQ(snapshot.bids[0].volume, 20);
    }

    /**
     * @brief Check that matches() only looks at the levels written in the reference.
     */
    TEST(BookReconstructorTest, MatchesComparesOnlyTheRequestedLevels)
    {
        BookReconstructor book;
        book.apply(Event{1.0, EventType::LimitOrder, 1, 10, 100.0, OrderSide::Buy, ""});
        book.apply(Event{1.1, EventType::LimitOrder, 2, 20, 99.0, OrderSide::Buy, ""});
        book.apply(Event{1.2, EventType::LimitOrder, 3, 30, 101.0, OrderSide::Sell, ""});

        BookSnapshot one_level;
        one_level.bids.push_back(BookLevel{100.0, 10});
        one_level.asks.push_back(BookLevel{101.0, 30});
        BookSnapshot wrong_volume = one_level;
        wrong_volume.bids[0].volume = 11;

        EXPECT_TRUE(book.matches(one_level, 1));
        EXPECT_FALSE(book.matches(wrong_volume, 1));
        // With two levels the second bid (99.0) is missing from the reference.
        EXPECT_FALSE(book.matches(one_level, 2));
    }

    /**
     * @brief Check that reset() empties the book.
     */
    TEST(BookReconstructorTest, ResetEmptiesTheBook)
    {
        BookReconstructor book;
        book.apply(Event{1.0, EventType::LimitOrder, 1, 10, 100.0, OrderSide::Buy, ""});

        book.reset();

        EXPECT_FALSE(book.best_bid().has_value());
        EXPECT_TRUE(book.snapshot().bids.empty());
    }

    /**
     * @brief Replay a small message file and compare with its orderbook file, row by row.
     *
     * @details The first row seeds the book with an order of unknown ID (as if it was placed
     * before the window); the third message executes part of it.
     */
    TEST(BookReconstructorTest, ReplayMatchesOrderbookFile)
    {
        const auto dir = std::filesystem::temp_directory_path();
        const auto messages = dir / "hmm_validation_messages.csv";
        const auto orderbook = dir / "hmm_validation_orderbook.csv";
        {
            std::ofstream file(messages);
            file << "34200.1,1,1,50,1000000,1\n"   // bid 50 @ 100.00
                 << "34200.2,1,2,30,1010000,-1\n"  // ask 30 @ 101.00
                 << "34200.3,4,1,20,1000000,1\n"   // 20 of the bid executed
                 << "34200.4,3,2,30,1010000,-1\n"; // ask deleted
        }
        {
            // One level per side: ask price, ask size, bid price, bid size.
            std::ofstream file(orderbook);
            file << "9999999999,0,1000000,50\n"
                 << "1010000,30,1000000,50\n"
                 << "1010000,30,1000000,30\n"
                 << "9999999999,0,1000000,30\n";
        }

        const ValidationReport report =
            validate_against_orderbook(messages.string(), orderbook.string());

        EXPECT_EQ(report.checked_rows, 3u);
        EXPECT_EQ(report.mismatched_rows, 0u);
        EXPECT_EQ(report.skipped_lines, 0u);

        std::filesystem::remove(messages);
        std::filesystem::remove(orderbook);
    }

    /**
     * @brief Check that a wrong orderbook row is reported with its line number.
     */
    TEST(BookReconstructorTest, ValidationReportsTheFirstWrongRow)
    {
        const auto dir = std::filesystem::temp_directory_path();
        const auto messages = dir / "hmm_mismatch_messages.csv";
        const auto orderbook = dir / "hmm_mismatch_orderbook.csv";
        {
            std::ofstream file(messages);
            file << "34200.1,1,1,50,1000000,1\n"
                 << "34200.2,1,2,30,1010000,-1\n";
        }
        {
            std::ofstream file(orderbook);
            file << "9999999999,0,1000000,50\n"
                 << "1010000,99,1000000,50\n"; // ask size should be 30
        }

        const ValidationReport report =
            validate_against_orderbook(messages.string(), orderbook.string());

        EXPECT_EQ(report.mismatched_rows, 1u);
        EXPECT_EQ(report.first_mismatch_line, 2u);

        std::filesystem::remove(messages);
        std::filesystem::remove(orderbook);
    }

} // namespace
