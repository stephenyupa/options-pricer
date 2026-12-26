/ lib.q - functions shared by both samples
/ Every timestamp is shifted so that midnight is 17:00 New York, the start of the FX day.
/ Prices are held in pips.

/ t has time,bid,ask; k is pips per unit of price (10000, or 100 for yen pairs)
enrich:{[k;t]
  t:update day:`date$time,hr:`hh$time-0D07:00:00,mid:0.5*k*bid+ask,spr:k*ask-bid from t;
  / seconds each quote was live, capped at 60 so that feed gaps do not dominate
  update dur:1e-9*"j"$0D00:00:00^0D00:01:00&(next time)-time by day from t}

/ one row per second, last quote at or before it (as-of join)
secs:{[t;d]
  s:0D00:00:01;
  x:exec time from t where day=d;
  a:s+s xbar first x;
  n:1+("j"$(s xbar last x)-a) div 1000000000;
  ([]time:a+s*til n;day:n#d)}
mkgrid:{[t]
  g:raze secs[t] each exec distinct day from t;
  g:aj[`time;g;select time,mid,spr from t];
  g:update hr:`hh$time-0D07:00:00 from g;
  g:update d1:mid-prev mid,a30:abs((-30 xprev mid)-mid) by day from g;
  update vol5:sqrt 300 mavg d1*d1 by day from g}      / pips per root second, last 5 minutes

/ client requests: f is a csv of times and uniform draws, phi the share who know the next 30 seconds
phi:0.1
loadrfq:{[f]
  r:("JJFFF";enlist",")0:f;
  r:update time:1970.01.01D00:00:00+0D00:00:00.001*ms from r;
  r:aj[`time;r;select time,mid,h:0.5*spr from quotes];
  r:aj[`time;r;select time,vol:vol5 from grid];
  l:aj[`time;select time:time+0D00:00:30 from r;select time,mid from quotes];
  r:update day:`date$time,mv:(l`mid)-mid from r;
  r:update fs:("j"$mv>1e-6)-"j"$mv< -1e-6 from r;
  / side 1: client buys, dealer sells
  update side:?[(uinf<phi)&fs<>0;fs;?[uside<0.5;1;-1]] from r}

/ state s: inventory (millions); last mid; P&L pips; dealt; hedged (millions)
/ request x: mid; half-spread; volatility; side; hit draw
step:{[g;L;s;x]
  q:s 0;
  mtm:q*x[0]-s 1;                                  / inventory gain since the last request
  sh:(neg x 1)|(x 1)&g*q*x 2;                      / long: shade both quotes down, never past mid
  p:1%1+3*exp neg x[3]*sh%0.1;                     / 25% hit ratio when quoting the touch
  k:x[4]<p;
  c:$[k;x[1]-x[3]*sh;0f];                          / spread earned against mid
  q:q-k*x 3;
  e:(signum q)*0|abs[q]-L;                         / hedge only what is past the limit
  (q-e;x 0;(mtm+c)-abs[e]*x 1;k;abs e)}

runday:{[g;L;d]
  t:select mid,h,vol,side,uhit from rfq where day=d;
  s:flip step[g;L]\[(0f;first t`mid;0f;0b;0f);flip value flip t];
  z:exec last mid,h:0.5*last spr from quotes where day=d;
  q:last s 0;                                      / flatten at the day's last quote
  `day`pnl`deals`hedged!(d;sum[s 2]+(q*z[`mid]-last s 1)-abs[q]*z`h;"j"$sum s 3;sum[s 4]+abs q)}
run:{[g;L] runday[g;L] each exec distinct day from quotes}
perm:{100*sum[x`pnl]%sum x`deals}                  / USD per 1m dealt, for pairs quoted in USD

/ results are collected in got, then compared with the Python reference
got:(`$())!`float$()
put:{[k;v] got[k]:"f"$v}
compare:{[f]
  e:`metric`ref xcol ("SF";enlist",")0:f;
  e:update got:got metric from e;
  e:update ok:(not null got)&1e-6>abs[got-ref]%1|abs ref from e;   / a null is less than everything in q
  show select from e where not ok;
  -1 string[sum e`ok]," of ",string[count e]," numbers match. ",$[all e`ok;"PASS";"FAIL"];}
