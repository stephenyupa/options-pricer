# Data manifest

Regenerate with:

```sh
python3 mm/data/fetch_data.py --symbol BTCUSDT --date 2023-05-16 \
    --start-time 12:00:00 --end-time 12:30:00
```

| | |
|---|---|
| Symbol | BTCUSDT |
| Market | USD-M perpetual futures (`um`) -- see fetch_data.py docstring for why not spot |
| Date (UTC) | 2023-05-16 |
| Window (UTC) | 12:00:00 - 12:30:00 |
| bookTicker source | `BTCUSDT-bookTicker-2023-05-16.zip` |
| bookTicker sha256 | `1e51fcd332f9c901490a6e384dcd9b21943c04240180bda4903593a37bfc6262` |
| aggTrades source | `BTCUSDT-aggTrades-2023-05-16.zip` |
| aggTrades sha256 | `cb55d99606e018e41b5f938c4586e0a60c8aa96dd227067a8bf85f5d35f8f116` |
| Quote events in window | 227443 |
| Trade events in window | 18755 |
| Total events | 246198 |
| Output file | `events.bin` |
| Output sha256 | `0f399ddade73d05fda397810b5a696ad544cc68261a5d13932bb0cf4cca0d934` |
