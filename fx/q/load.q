/ load.q - 2023 sample: EUR/USD, November 15 to December 15, 2023. File stamps are UTC+2, which is New York + 7.
raw:`dt`bid`ask`size xcol ("*FFI";enlist",")0:`:data/eurusd_ticks_raw.csv
quotes:select time:("p"$"D"$8#'dt)+"n"$"T"$9_'dt,bid,ask from raw
delete raw from `.;
quotes:update `s#time from enrich[1e4;quotes]
grid:mkgrid quotes
split:2023.12.01                                   / tune up to here, score after
