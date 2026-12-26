/ pairs.q - 2026 sample: four pairs, October 1 to November 13, 2026 (HistData ticks). Nothing is re-tuned.
pairs:`EURUSD`GBPUSD`EURGBP`USDJPY
k:pairs!1e4 1e4 1e4 1e2
nraw:(`$())!`long$()

/ stamps are whole seconds of New York time, except October 25 to 31 when the files run an hour behind
rd:{[s;m] flip `t`bid`ask!("*FF ";",")0:`$":data/2026/DAT_ASCII_",string[s],"_T_2026",string[m],".csv"}
ld:{[s]
  r:raze rd[s] each 10 11;
  nraw[s]:count r;
  v:"J"$9_'r`t;                                    / HHMMSSmmm as one number
  sec:(3600*v div 10000000)+(60*(v div 100000) mod 100)+(v div 1000) mod 100;
  d:"D"$8#'r`t;
  sec:sec+3600*7+d within 2026.10.25 2026.10.31;
  r:select last bid,last ask by time:("p"$d)+0D00:00:01*sec from r;     / keep the last quote of each second
  update `s#time from enrich[k s;0!r]}
Q:pairs!ld each pairs
G:mkgrid each Q

/ 1. what the spread pays for, pair by pair, outside the 17:00 hour
{[s]
  x:select from G[s] where hr<>17;
  half:0.5*avg x`spr; vol:sqrt exec avg d1*d1 from x;
  put[`$string[s],"_ticks";nraw s];
  put[`$string[s],"_half";half];
  put[`$string[s],"_vol1";vol];
  put[`$string[s],"_be";xexp[half%vol;2]];
  put[`$string[s],"_share";exec (0.5*avg spr)%avg a30 from x where not null a30];
  put[`$string[s],"_tw";exec dur wavg spr from Q[s] where hr<>17];
  put[`$string[s],"_roll";exec dur wavg spr from Q[s] where hr=17]} each pairs;

/ 2. EUR/USD in the first minute after each release, against the median of other days
ev:([]nm:`PayrollsOct2`CPIOct14`FedOct28`PayrollsNov6`CPINov10;
  day:2026.10.02 2026.10.14 2026.10.28 2026.11.06 2026.11.10;
  at:0D08:30:00 0D08:30:00 0D14:00:00 0D08:30:00 0D08:30:00)
minute1:{[g;c] select spr:avg spr,vol:sqrt avg d1*d1 by day from g where within["n"$time-0D07:00:00;(c;c+0D00:00:59)]}
{[r]
  w:minute1[G`EURUSD;r`at];
  b:exec med spr,med vol from w where not day in ev`day;
  put[`$"EURUSD_",string[r`nm],"_sx";(w[r`day;`spr])%b`spr];
  put[`$"EURUSD_",string[r`nm],"_vx";(w[r`day;`vol])%b`vol]} each ev;

/ 3. triangle: does EUR/GBP move toward EUR/USD divided by GBP/USD?
tri:select time,day,hr,eg:mid from G`EURGBP
tri:tri ij 1!select time,eu:mid from G`EURUSD
tri:tri ij 1!select time,gu:mid from G`GBPUSD
tri:update gap:eg-1e4*eu%gu from tri
tri:update g0:gap-600 mavg gap,feg:(-5 xprev eg)-eg by day from tri
tri:select from tri where hr<>17,not null feg
put[`tri_beta_eg;exec sum[g0*feg]%sum g0*g0 from tri where day<=2026.10.31]
put[`tri_corr_test;exec g0 cor feg from tri where day>2026.10.31]

/ 4. the dealer on EUR/USD with the settings chosen on 2023 data
quotes:Q`EURUSD
grid:G`EURUSD
rfq:loadrfq `:data/rfq2026.csv
{[n;t]
  put[`$"EURUSD_",n,"_pnl_per_m";perm t];
  put[`$"EURUSD_",n,"_deals";sum t`deals];
  put[`$"EURUSD_",n,"_hedged";sum t`hedged]}'[("pol0";"pol1";"pol2");(run[0f;0f];run[0f;20f];run[0.2;2f])];
compare `:q/expected2026.csv;
