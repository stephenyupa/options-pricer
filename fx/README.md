# What does an FX spread pay for?

## Question

An FX dealer earns half the bid-ask spread on each deal, then holds a position whose price keeps moving. How much risk does the spread pay for, and what should the dealer do with the position?

## Method

I used real bid/ask quotes and simulated the client requests, because public FX data does not show who trades with a dealer.

1. **Measure the market.** Compare the half-spread with how far the price typically moves each second, by hour of day and around news.
2. **Replay a dealer.** At each simulated request, the dealer quotes around the real market price, and the client may deal. The dealer then either hedges, holds the position, or shades its next quotes to reduce it.
3. **Choose settings once.** I picked them on November 15 to December 1, 2023, then tested them on December 4 to 15, 2023, and unchanged on four pairs in 2026.
4. **Check the work.** The study is written in both q and Python, and all 71 comparison numbers match. In q, an as-of join checked 39,695 simulated EUR/USD fills against the raw quotes: none used a later quote, every mid matched, and the cash account agreed with the simulator.

| Sample | Pairs | Ticks | Source |
|---|---|---|---|
| November 15 to December 15, 2023 | EUR/USD | 2,318,597 | Dukascopy |
| October 1 to November 13, 2026 | EUR/USD, GBP/USD, EUR/GBP, USD/JPY | 11,956,780 | HistData |

The q code runs on KX's KDB-X Community Edition (q version 5, released December 16, 2026) on macOS. All four scripts pass. It also passes on [PeachQ](https://github.com/peachq-org/peachq) 0.94, an independent q-compatible engine.

## Main chart

![Seconds until a typical EUR/USD move equals the half-spread, by New York hour](figures/breakeven_by_hour.png)

A typical EUR/USD move uses up the half-spread in about one second: 0.75 seconds in the 2023 sample and 1.02 seconds in 2026, leaving out the 17:00 New York roll hour. At 8 am in 2023, it took 0.19 seconds.

## Findings

**1. The profit depends on fast prices.** With current prices, the shading dealer made $3.59 per EUR 1m on the 2023 test days and $8.65 in 2026. With quotes one second old, it lost $22.57 and $7.07.

![Dealer profit under harsher assumptions](figures/stress.png)

**2. Shading quotes mainly lowers risk.** Holding the position without shading made more in 2026 on three of the four pairs, but with about 4 to 9 times the hourly risk.

![Dealer results on four pairs, 2026](figures/dealer_2026.png)

**3. Informed clients set the limit.** On the 2023 test days, the dealer broke even when about 15% of clients knew the direction of the next 30 seconds.

**4. On news, spreads do not keep up with volatility.** In the first minute after eight payrolls, CPI and Fed releases, EUR/USD spreads were 1.9 to 3.3 times normal while volatility was 8 to 26 times normal.

**5. Two short-term signals are real but too small to trade.** Five-second momentum had a test correlation of 0.02. EUR/GBP moving back toward EUR/USD divided by GBP/USD had one of 0.10. In both cases the average predicted move was about 3% of the half-spread.

## Limitations

- **The profit figures are not a forecast.** Most simulated clients trade at random and pay the spread, so the dealer earns roughly the half-spread less what informed clients take. That is why the 2026 EUR/USD result is positive on all 32 days. The comparisons between policies are the useful part.
- **Client behavior is assumed:** 2,000 requests of 1m a day, a 25% chance of dealing at the market price, and 10% informed clients. These are the same for every pair, so profits should not be compared across pairs.
- **Hedging is too easy.** Hedges fill at the quoted price and do not move the market.
- **The data is public,** not from a bank or an interbank platform. The two feeds differ, so 2023 and 2026 are not directly comparable.
- **The 2026 stamps are whole seconds,** so only the last quote in each second is kept.
- **The news result rests on eight events.**

## Run it

The tick data is not included. Dukascopy's terms limit downloads to personal, non-commercial use and do not allow redistribution, and HistData publishes no license. Get your own copies from [Dukascopy](https://www.dukascopy.com/swiss/english/marketwatch/historical/) and [HistData](https://www.histdata.com), and check their terms.

- **2023:** save the EUR/USD ticks as `data/eurusd_ticks_raw.csv`, with columns `DateTime,Bid,Ask,Volume` and stamps in UTC+2. The copy used here came from [TsePinDF/eurusd-spread-analysis](https://github.com/TsePinDF/eurusd-spread-analysis).
- **2026:** put the HistData ASCII tick files for October and November 2026 in `data/2026/`. The copies used here came from [YOUSSEF-prg/efx-signals](https://github.com/YOUSSEF-prg/efx-signals) and stop on November 13.

From this folder:

    q main.q          # 2023 study, compared with Python
    q main2026.q      # 2026 study, compared with Python
    q audit2023.q     # checks every 2023 fill against the raw quotes
    q audit2026.q     # the same for EUR/USD in 2026

Each one prints PASS or FAIL. The Python version needs numpy and pandas:

    python3 py/reference.py    # 2023 spreads, volatility, news, signals
    python3 py/sim.py          # 42 dealer settings
    python3 py/results.py      # chosen settings and informed-client sweep
    python3 py/check.py        # separate cash-accounting check
    python3 py/pairs.py        # 2026 study
    python3 py/stress.py       # harsher assumptions

| q file | What it does |
|---|---|
| `q/lib.q` | One-second grid, the dealer step, the comparison |
| `q/load.q`, `q/micro.q`, `q/dealer.q`, `q/check.q` | 2023 study |
| `q/pairs.q` | 2026 study |
| `q/audit.q` | Fill audit |

**Clock problem in the 2026 files:** HistData describes its stamps as fixed Eastern Standard Time. In these files, the releases and the daily roll show New York local time instead, except from October 25 to 31, when the files run one hour behind. Both loaders correct for this.

`site/index.html` is the full write-up with interactive charts. `data/rfq.csv` and `data/rfq2026.csv` hold one simulated client flow each, so q and Python see identical requests. The published dealer results average 20 flows.
