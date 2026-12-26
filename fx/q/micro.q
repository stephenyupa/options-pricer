/ micro.q - spreads, volatility, stale quotes, short-horizon signal, events

/ 1. time-weighted spread, one-second volatility, break-even holding time by New York hour
hourly:select n:count i,twspr:dur wavg spr by hr from quotes
hourly:hourly lj select vol1:sqrt avg d1*d1,half:0.5*avg spr by hr from grid
hourly:update breakeven:xexp[half%vol1;2] from hourly

/ 2. typical move over n seconds, excluding the 17:00 roll hour
rms:{[n]
  t:update x:((neg n) xprev mid)-mid by day from grid;
  sqrt exec avg x*x from t where hr<>17}
horizon:([]tau:1 2 5 10 20 30 60 120 300 600 1800)
horizon:update rms:rms each tau from horizon

/ 3. stale quotes: post at the touch, leave it for ms, check whether the market trades through it
quotes:update end:last time by day from quotes
stale:{[ms]
  L:0D00:00:00.001*ms;
  p:select time:time+L,hr,end,b0:bid,a0:ask from quotes;
  p:aj[`time;p;select time,bid,ask from quotes];
  exec avg 1e-9<(bid-a0)|b0-ask from p where hr<>17,time<=end}
staleness:([]ms:100 200 500 1000 2000 5000 10000)
staleness:update prob:stale each ms from staleness

/ 4. does the last 5 seconds predict the next 5?
sig:update r:mid-5 xprev mid,f:(-5 xprev mid)-mid by day from grid
sigcor:exec r cor f from sig where hr<>17,day>split,not null r,not null f

/ 5. informed share the spread can pay for: half-spread over mean absolute 30 s move
share:select share:(0.5*avg spr)%avg a30 by hr from grid where not null a30

/ 6. events, minute by minute, against the median of ordinary days at the same clock time
special:2023.11.15 2023.11.23 2023.11.24 2023.12.08 2023.12.12 2023.12.13 2023.12.14
evt:{[d;c]                                         / d date, c New York clock as a timespan
  w:update m:("j"$("n"$time-0D07:00:00)-c) div 60000000000 from grid;
  w:0!select spr:avg spr,vol:sqrt avg d1*d1 by day,m from w where m within -10 29;
  b:select bspr:med spr,bvol:med vol by m from w where not day in special;
  (select from w where day=d) lj b}
payrolls:evt[2023.12.08;0D08:30:00]
cpi:evt[2023.12.12;0D08:30:00]
fed:evt[2023.12.13;0D14:00:00]
