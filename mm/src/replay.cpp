#include "mm/replay.hpp"
#include "mm/event.hpp"

#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace mm {

namespace {

// Mirrors mm/data/fetch_data.py's HEADER_STRUCT ("<8s16s8sqqq8x", 64 bytes)
// and RECORD_STRUCT ("<qqBB6xdddddd", 72 bytes) exactly. pack(1) plus
// explicit padding bytes means the layout does not depend on the
// compiler's default struct alignment rules.
#pragma pack(push, 1)
struct FileHeader {
    char magic[8];
    char symbol[16];
    char market[8];
    std::int64_t start_ts_ns;
    std::int64_t end_ts_ns;
    std::int64_t n_events;
    char reserved[8];
};

struct FileRecord {
    std::int64_t ts_ns;
    std::int64_t seq;
    std::uint8_t etype;
    std::uint8_t is_buyer_maker;
    std::uint8_t pad[6];
    double bid_px, bid_qty, ask_px, ask_qty;
    double trade_px, trade_qty;
};
#pragma pack(pop)

static_assert(sizeof(FileHeader) == 64, "FileHeader must match the Python writer's 64-byte header");
static_assert(sizeof(FileRecord) == 72, "FileRecord must match the Python writer's 72-byte record");

std::string trim_nul(const char* buf, std::size_t n) {
    std::size_t len = 0;
    while (len < n && buf[len] != '\0') {
        ++len;
    }
    return std::string(buf, len);
}

} // namespace

EventFile load_events(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        throw std::runtime_error("mm::load_events: cannot open '" + path + "'");
    }

    FileHeader raw_header{};
    if (std::fread(&raw_header, sizeof(raw_header), 1, f) != 1) {
        std::fclose(f);
        throw std::runtime_error("mm::load_events: truncated header in '" + path + "'");
    }
    if (std::memcmp(raw_header.magic, "MMEVENT1", 8) != 0) {
        std::fclose(f);
        throw std::runtime_error("mm::load_events: bad magic in '" + path + "'");
    }

    EventFile out;
    out.header.symbol = trim_nul(raw_header.symbol, sizeof(raw_header.symbol));
    out.header.market = trim_nul(raw_header.market, sizeof(raw_header.market));
    out.header.start_ts_ns = raw_header.start_ts_ns;
    out.header.end_ts_ns = raw_header.end_ts_ns;
    out.header.n_events = raw_header.n_events;

    if (out.header.n_events < 0) {
        std::fclose(f);
        throw std::runtime_error("mm::load_events: negative n_events in header of '" + path + "'");
    }

    out.events.resize(static_cast<std::size_t>(out.header.n_events));
    FileRecord rec{};
    std::int64_t last_ts_ns = std::numeric_limits<std::int64_t>::min();
    for (std::int64_t i = 0; i < out.header.n_events; ++i) {
        if (std::fread(&rec, sizeof(rec), 1, f) != 1) {
            std::fclose(f);
            throw std::runtime_error("mm::load_events: truncated record " + std::to_string(i) +
                                      " in '" + path + "'");
        }
        if (rec.ts_ns < last_ts_ns) {
            std::fclose(f);
            throw std::runtime_error(
                "mm::load_events: timestamps are not non-decreasing at record " +
                std::to_string(i) + " (" + std::to_string(rec.ts_ns) + " < " +
                std::to_string(last_ts_ns) + ") in '" + path + "'");
        }
        last_ts_ns = rec.ts_ns;

        Event& e = out.events[static_cast<std::size_t>(i)];
        e.ts_ns = rec.ts_ns;
        e.seq = rec.seq;
        e.type = (rec.etype == 0) ? EventType::Quote : EventType::Trade;
        e.is_buyer_maker = (rec.is_buyer_maker != 0);
        e.bid_px = rec.bid_px;
        e.bid_qty = rec.bid_qty;
        e.ask_px = rec.ask_px;
        e.ask_qty = rec.ask_qty;
        e.trade_px = rec.trade_px;
        e.trade_qty = rec.trade_qty;
    }

    std::fclose(f);
    return out;
}

void Replay::run(Quoter& quoter) {
    std::int64_t last_ts_ns = std::numeric_limits<std::int64_t>::min();
    for (const Event& e : events_) {
        // The backstop referenced in replay.hpp's class comment: this is
        // what makes the no-lookahead guarantee a runtime invariant of the
        // harness itself, not just a property of well-formed input.
        if (e.ts_ns < last_ts_ns) {
            throw std::runtime_error(
                "mm::Replay::run: event stream is not non-decreasing in timestamp -- "
                "refusing to run, since this would violate the no-lookahead guarantee");
        }
        last_ts_ns = e.ts_ns;

        if (e.type == EventType::Quote) {
            book_.apply_quote(e);
        }

        MarketView view(e.ts_ns, book_);
        // Section 2 scope: observe the callback, ignore the returned
        // QuoteAction. Later sections route it through fill_model.hpp and
        // risk.hpp instead of discarding it.
        (void)quoter.on_event(view, e, 0.0);
    }
}

} // namespace mm
