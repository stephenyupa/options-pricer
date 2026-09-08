#!/usr/bin/env python3
"""Download and normalize Binance Data Vision market data into the mm
replay engine's binary event format.

Pulls two public daily archives from https://data.binance.vision (plain
HTTPS, no API key) for a single symbol and UTC time window:

  bookTicker -- best bid/ask price and size, millisecond exchange
                timestamps. Top-of-book state.
  aggTrades  -- executed trades: price, quantity, timestamp, and the
                is_buyer_maker flag (tells you the aggressing side).

Note on market selection: Binance Data Vision does not publish a spot
bookTicker daily archive -- only aggTrades/klines/trades exist under
data/spot/daily/ (verified against the bucket listing; spot's bookTicker
stream is not archived, only broadcast live). bookTicker daily archives
exist for USD-M futures (data/futures/um/daily/), so this script defaults
to that market instead of spot. This is a data-availability constraint,
not a design choice -- see mm/README.md.

Output is a flat binary file (see RECORD_STRUCT / write_binary below): a
64-byte header followed by fixed-size 72-byte event records, sorted
strictly by exchange timestamp (nanoseconds) and, within a timestamp tie,
by a fixed (stream, native exchange sequence id) key -- never by the order
rows happened to be read off disk. A fresh monotonic `seq` field is then
assigned in that final sorted order.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
import zipfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path

import numpy as np
import pandas as pd
import requests

BASE_URL = "https://data.binance.vision/data/futures/um/daily"

EVENT_QUOTE = 0
EVENT_TRADE = 1

# Fixed, source-independent priority used only to break exact-timestamp
# ties deterministically (see module docstring). Not a claim of causality.
STREAM_PRIORITY = {"bookTicker": 0, "aggTrades": 1}

MAGIC = b"MMEVENT1"
HEADER_STRUCT = struct.Struct("<8s16s8sqqq8x")  # magic, symbol, market, start_ts_ns, end_ts_ns, n_events, reserved
RECORD_STRUCT = struct.Struct("<qqBB6xdddddd")
# ts_ns, seq, etype, is_buyer_maker, [pad6], bid_px, bid_qty, ask_px, ask_qty, trade_px, trade_qty

assert HEADER_STRUCT.size == 64, HEADER_STRUCT.size
assert RECORD_STRUCT.size == 72, RECORD_STRUCT.size


def log(msg: str) -> None:
    print(msg, file=sys.stderr)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


@dataclass
class Fetched:
    zip_path: Path
    csv_name: str
    sha256: str


def download_stream(stream: str, symbol: str, date: str, raw_dir: Path) -> Fetched:
    raw_dir.mkdir(parents=True, exist_ok=True)
    fname = f"{symbol}-{stream}-{date}.zip"
    url = f"{BASE_URL}/{stream}/{symbol}/{fname}"
    zip_path = raw_dir / fname
    checksum_path = raw_dir / f"{fname}.CHECKSUM"

    if not checksum_path.exists():
        r = requests.get(f"{url}.CHECKSUM", timeout=30)
        r.raise_for_status()
        checksum_path.write_bytes(r.content)
    expected_sha256 = checksum_path.read_text().split()[0]

    if zip_path.exists() and sha256_file(zip_path) == expected_sha256:
        log(f"[{stream}] cached and checksum OK: {zip_path}")
    else:
        log(f"[{stream}] downloading {url}")
        with requests.get(url, stream=True, timeout=300) as r:
            r.raise_for_status()
            with open(zip_path, "wb") as f:
                for chunk in r.iter_content(chunk_size=1 << 20):
                    f.write(chunk)
        actual = sha256_file(zip_path)
        if actual != expected_sha256:
            raise RuntimeError(
                f"{stream} checksum mismatch: expected {expected_sha256}, got {actual}"
            )
        log(f"[{stream}] downloaded and checksum verified: {actual}")

    with zipfile.ZipFile(zip_path) as zf:
        names = zf.namelist()
        assert len(names) == 1, f"unexpected archive contents: {names}"
        csv_name = names[0]

    return Fetched(zip_path=zip_path, csv_name=csv_name, sha256=expected_sha256)


def load_book_ticker_window(fetched: Fetched, start_ns: int, end_ns: int) -> pd.DataFrame:
    frames = []
    with zipfile.ZipFile(fetched.zip_path) as zf:
        with zf.open(fetched.csv_name) as f:
            for chunk in pd.read_csv(
                f,
                usecols=["update_id", "best_bid_price", "best_bid_qty",
                         "best_ask_price", "best_ask_qty", "transaction_time"],
                dtype={"update_id": "int64", "best_bid_price": "float64",
                       "best_bid_qty": "float64", "best_ask_price": "float64",
                       "best_ask_qty": "float64", "transaction_time": "int64"},
                chunksize=500_000,
            ):
                chunk["ts_ns"] = chunk["transaction_time"] * 1_000_000
                chunk = chunk[(chunk["ts_ns"] >= start_ns) & (chunk["ts_ns"] < end_ns)]
                if len(chunk):
                    frames.append(chunk)
    if not frames:
        return pd.DataFrame(columns=["ts_ns", "native_id", "bid_px", "bid_qty", "ask_px", "ask_qty"])
    df = pd.concat(frames, ignore_index=True)
    return pd.DataFrame({
        "ts_ns": df["ts_ns"].to_numpy(),
        "native_id": df["update_id"].to_numpy(),
        "bid_px": df["best_bid_price"].to_numpy(),
        "bid_qty": df["best_bid_qty"].to_numpy(),
        "ask_px": df["best_ask_price"].to_numpy(),
        "ask_qty": df["best_ask_qty"].to_numpy(),
    })


def load_agg_trades_window(fetched: Fetched, start_ns: int, end_ns: int) -> pd.DataFrame:
    frames = []
    with zipfile.ZipFile(fetched.zip_path) as zf:
        with zf.open(fetched.csv_name) as f:
            for chunk in pd.read_csv(
                f,
                usecols=["agg_trade_id", "price", "quantity", "transact_time", "is_buyer_maker"],
                dtype={"agg_trade_id": "int64", "price": "float64", "quantity": "float64",
                       "transact_time": "int64"},
                chunksize=500_000,
            ):
                chunk["ts_ns"] = chunk["transact_time"] * 1_000_000
                chunk = chunk[(chunk["ts_ns"] >= start_ns) & (chunk["ts_ns"] < end_ns)]
                if len(chunk):
                    frames.append(chunk)
    if not frames:
        return pd.DataFrame(columns=["ts_ns", "native_id", "trade_px", "trade_qty", "is_buyer_maker"])
    df = pd.concat(frames, ignore_index=True)
    is_buyer_maker = df["is_buyer_maker"].astype(str).str.lower().isin(["true", "1"])
    return pd.DataFrame({
        "ts_ns": df["ts_ns"].to_numpy(),
        "native_id": df["agg_trade_id"].to_numpy(),
        "trade_px": df["price"].to_numpy(),
        "trade_qty": df["quantity"].to_numpy(),
        "is_buyer_maker": is_buyer_maker.to_numpy(),
    })


def merge_and_sort(quotes: pd.DataFrame, trades: pd.DataFrame) -> pd.DataFrame:
    q = pd.DataFrame({
        "ts_ns": quotes["ts_ns"],
        "etype": np.uint8(EVENT_QUOTE),
        "stream_priority": np.uint8(STREAM_PRIORITY["bookTicker"]),
        "native_id": quotes["native_id"],
        "is_buyer_maker": np.uint8(0),
        "bid_px": quotes["bid_px"],
        "bid_qty": quotes["bid_qty"],
        "ask_px": quotes["ask_px"],
        "ask_qty": quotes["ask_qty"],
        "trade_px": 0.0,
        "trade_qty": 0.0,
    })
    t = pd.DataFrame({
        "ts_ns": trades["ts_ns"],
        "etype": np.uint8(EVENT_TRADE),
        "stream_priority": np.uint8(STREAM_PRIORITY["aggTrades"]),
        "native_id": trades["native_id"],
        "is_buyer_maker": trades["is_buyer_maker"].astype(np.uint8),
        "bid_px": 0.0,
        "bid_qty": 0.0,
        "ask_px": 0.0,
        "ask_qty": 0.0,
        "trade_px": trades["trade_px"],
        "trade_qty": trades["trade_qty"],
    })
    merged = pd.concat([q, t], ignore_index=True)
    # Deterministic total order: exchange timestamp first, then a fixed
    # (stream, native exchange sequence id) key for ties -- never the
    # incidental order rows were concatenated/read in.
    merged = merged.sort_values(
        by=["ts_ns", "stream_priority", "native_id"], kind="mergesort"
    ).reset_index(drop=True)
    merged["seq"] = np.arange(len(merged), dtype=np.int64)

    ts = merged["ts_ns"].to_numpy()
    assert np.all(ts[1:] >= ts[:-1]), "timestamps are not non-decreasing after sort"
    return merged


def write_binary(merged: pd.DataFrame, symbol: str, market: str,
                  start_ns: int, end_ns: int, out_path: Path) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(HEADER_STRUCT.pack(
            MAGIC, symbol.encode("ascii"), market.encode("ascii"),
            start_ns, end_ns, len(merged),
        ))
        for row in merged.itertuples(index=False):
            f.write(RECORD_STRUCT.pack(
                int(row.ts_ns), int(row.seq), int(row.etype), int(row.is_buyer_maker),
                float(row.bid_px), float(row.bid_qty), float(row.ask_px), float(row.ask_qty),
                float(row.trade_px), float(row.trade_qty),
            ))


def parse_utc(date: str, time_str: str) -> int:
    dt = datetime.strptime(f"{date} {time_str}", "%Y-%m-%d %H:%M:%S").replace(tzinfo=timezone.utc)
    return int(dt.timestamp() * 1_000_000_000)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--symbol", default="BTCUSDT")
    p.add_argument("--date", default="2023-05-16", help="UTC date, YYYY-MM-DD")
    p.add_argument("--start-time", default="12:00:00", help="UTC HH:MM:SS, window start")
    p.add_argument("--end-time", default="12:30:00", help="UTC HH:MM:SS, window end")
    p.add_argument("--raw-dir", default=str(Path(__file__).parent / "raw"))
    p.add_argument("--out", default=str(Path(__file__).parent / "events.bin"))
    p.add_argument("--manifest", default=str(Path(__file__).parent / "MANIFEST.md"))
    args = p.parse_args()

    raw_dir = Path(args.raw_dir)
    start_ns = parse_utc(args.date, args.start_time)
    end_ns = parse_utc(args.date, args.end_time)
    if end_ns <= start_ns:
        raise SystemExit("--end-time must be after --start-time")

    bt = download_stream("bookTicker", args.symbol, args.date, raw_dir)
    at = download_stream("aggTrades", args.symbol, args.date, raw_dir)

    log("parsing bookTicker window...")
    quotes = load_book_ticker_window(bt, start_ns, end_ns)
    log(f"  {len(quotes)} quote updates in window")
    log("parsing aggTrades window...")
    trades = load_agg_trades_window(at, start_ns, end_ns)
    log(f"  {len(trades)} trades in window")

    if len(quotes) == 0:
        raise SystemExit("no bookTicker rows in the requested window -- widen it or pick a different date")

    merged = merge_and_sort(quotes, trades)
    out_path = Path(args.out)
    write_binary(merged, args.symbol, "um", start_ns, end_ns, out_path)
    out_sha256 = sha256_file(out_path)

    manifest = f"""# Data manifest

Regenerate with:

```sh
python3 mm/data/fetch_data.py --symbol {args.symbol} --date {args.date} \\
    --start-time {args.start_time} --end-time {args.end_time}
```

| | |
|---|---|
| Symbol | {args.symbol} |
| Market | USD-M perpetual futures (`um`) -- see fetch_data.py docstring for why not spot |
| Date (UTC) | {args.date} |
| Window (UTC) | {args.start_time} - {args.end_time} |
| bookTicker source | `{bt.zip_path.name}` |
| bookTicker sha256 | `{bt.sha256}` |
| aggTrades source | `{at.zip_path.name}` |
| aggTrades sha256 | `{at.sha256}` |
| Quote events in window | {len(quotes)} |
| Trade events in window | {len(trades)} |
| Total events | {len(merged)} |
| Output file | `{out_path.name}` |
| Output sha256 | `{out_sha256}` |
"""
    Path(args.manifest).write_text(manifest)
    log(f"wrote {out_path} ({len(merged)} events, sha256={out_sha256})")
    log(f"wrote {args.manifest}")


if __name__ == "__main__":
    main()
