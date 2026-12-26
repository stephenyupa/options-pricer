# FX market microstructure and market making in q

How much risk does an FX spread pay for, and what should a dealer do with the inventory? This study uses real bid/ask quotes and simulated client requests. The analysis is written twice, in q and in Python, and the two are compared number by number.

| Sample | Pairs | Ticks | Source |
|---|---|---|---|
| November 15 to December 15, 2023 | EUR/USD | 2,318,597 | Dukascopy |
| October 1 to November 13, 2026 | EUR/USD, GBP/USD, EUR/GBP, USD/JPY | 11,956,780 | HistData |

**Status:** `main.q` matches Python on 22 of 22 numbers and `main2026.q` on 49 of 49. Both ran on [PeachQ](https://github.com/peachq-org/peachq) 0.94, a q-compatible engine. They have not yet been run on KX's own kdb+ or KDB-X.

## Findings

**1. A EUR/USD spread covers about one second of risk.** Outside the 17:00 New York roll hour, the half-spread equals a typical price move over 0.75 seconds in the 2023 sample and 1.02 seconds in the 2026 sample. At 8 am in 2023, it was 0.19 seconds.

![Break-even holding time by hour](figures/breakeven_by_hour.png)

**2. On news, spreads do not keep up with volatility.** In the first minute after eight payrolls, CPI and Fed releases, EUR/USD spreads were 1.9 to 3.3 times normal while volatility was 8 to 26 times normal.

![News events](figures/news.png)

**3. Shading quotes mainly buys lower risk.** Settings were chosen on November 15 to December 1, 2023. On December 4 to 15, shading and hedging made $3.59 per EUR 1m (95% interval $1.73 to $5.55), while holding inventory lost $1.97. With the same settings in 2026, both approaches were profitable on all four pairs, but holding inventory carried about 4 to 9 times the hourly risk.

![Dealer results, 2023](figures/dealer_2023.png)
![Dealer results, 2026](figures/dealer_2026.png)

**4. Informed clients set the limit.** On the 2023 test days, the shading dealer broke even when about 15% of clients knew the next 30 seconds.

**5. Two short-term signals are real but too small to trade.** Five-second momentum had a test correlation of 0.02. EUR/GBP moving back toward EUR/USD divided by GBP/USD had one of 0.10. In both cases the average predicted move was about 3% of the half-spread.

## Run it in q

From this folder, with the tick files in place:

    q main.q        # 2023 sample
    q main2026.q    # 2026 sample, four pairs

Each script ends by comparing its results with the Python reference and printing PASS or FAIL.

| File | What it does |
|---|---|
| `q/lib.q` | Shared functions: one-second grid with `aj`, the dealer step, the comparison |
| `q/load.q` | Parses the 2023 ticks |
| `q/micro.q` | Spreads, volatility, stale quotes, momentum, events |
| `q/dealer.q` | Replays client requests with a scan that carries inventory |
| `q/check.q` | Compares the 2023 results |
| `q/pairs.q` | The whole 2026 study and its comparison |

`data/rfq.csv` and `data/rfq2026.csv` each hold one simulated client flow, so q and Python see identical requests. The published dealer results average 20 flows, so they differ from the single-flow numbers in the comparison files.

## Get the tick data

The ticks are not redistributed here.

- **2023:** `2023.12.17EURUSD(2)_TICK_UTCPlus02-TICK-No Session.csv` from [TsePinDF/eurusd-spread-analysis](https://github.com/TsePinDF/eurusd-spread-analysis) (`assets` folder). Save it as `data/eurusd_ticks_raw.csv`.
- **2026:** HistData ASCII tick files for October and November 2026, from [histdata.com](https://www.histdata.com). The copies used here came from [YOUSSEF-prg/efx-signals](https://github.com/YOUSSEF-prg/efx-signals) (`downloads/histdata`), and its November files stop on November 13. Unzip the CSV files into `data/2026/`.

**Clock problem in the 2026 files:** HistData describes its stamps as fixed Eastern Standard Time. In these files, the releases and the daily roll show New York local time instead, except from October 25 to 31, when the files run one hour behind. Both loaders correct for this.

## Run it in Python

Needs numpy and pandas. Run in this order:

    python3 py/reference.py    # 2023 spreads, volatility, events, stale quotes, momentum
    python3 py/sim.py          # 42 dealer settings
    python3 py/results.py      # chosen policy and informed-client sweep
    python3 py/check.py        # separate cash-accounting check of one client flow
    python3 py/pairs.py        # 2026 sample

`py/page_data.py` and `site/build.py` rebuild `site/index.html`, the full write-up with interactive charts.

## Assumptions and limits

- Prices are real, but client requests are simulated: 2,000 a day of 1m each, placed at randomly chosen quotes.
- A client deals 25% of the time at the market price and more often if the quote is better.
- 10% of clients know the direction of the next 30 seconds.
- Hedges fill at the quoted price with no market impact.
- These assumptions are the same for every pair, so profits should not be compared across pairs.
- Both feeds are public, not from a bank or an interbank platform. They differ, so 2023 and 2026 are not directly comparable.
- The 2026 stamps are whole seconds, so the last quote in each second is kept.
