#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mm {

enum class EventType : std::uint8_t { Quote = 0, Trade = 1 };

// One normalized market event: either a top-of-book update (Quote) or an
// executed trade (Trade). Mirrors the 72-byte on-disk record written by
// mm/data/fetch_data.py's RECORD_STRUCT exactly -- see load_events().
// Trivially copyable by design: this is handed to strategies *by value*
// (see MarketView / Quoter in replay.hpp), never by reference into
// replay-owned storage.
struct Event {
    std::int64_t ts_ns = 0;
    std::int64_t seq = 0;
    EventType type = EventType::Quote;
    bool is_buyer_maker = false; // valid only when type == Trade

    // valid only when type == Quote
    double bid_px = 0.0, bid_qty = 0.0, ask_px = 0.0, ask_qty = 0.0;
    // valid only when type == Trade
    double trade_px = 0.0, trade_qty = 0.0;
};

// Metadata from the 64-byte file header (symbol/market/window), kept
// alongside the events for provenance reporting in metrics/README output.
struct EventFileHeader {
    std::string symbol;
    std::string market;
    std::int64_t start_ts_ns = 0;
    std::int64_t end_ts_ns = 0;
    std::int64_t n_events = 0;
};

struct EventFile {
    EventFileHeader header;
    std::vector<Event> events;
};

// Loads mm/data/fetch_data.py's binary event format. Throws
// std::runtime_error on a bad magic number, a truncated file, or -- the
// check that matters most here -- if event timestamps are ever found to
// be decreasing. This is the C++-side half of Section 1's "assert on load
// that timestamps are non-decreasing": the Python writer already enforces
// it when the file is produced, and this enforces it again for whatever
// file the replay engine is actually given, so a corrupted or hand-edited
// input can never silently violate the no-lookahead guarantee (see
// replay.hpp / Replay::run).
EventFile load_events(const std::string& path);

} // namespace mm
