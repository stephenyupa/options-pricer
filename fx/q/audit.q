/ audit.q - check every simulated fill against the real quote at that moment
/ Uses quotes, grid and rfq from whichever sample is loaded. Prices are in pips.

/ rebuild one day's fills with prices, from the inventory path alone
fillsday:{[g;L;d]
  t:select time,mid,h,vol,side,uhit from rfq where day=d;
  s:flip step[g;L]\[(0f;first t`mid;0f;0b;0f);flip value flip delete time from t];
  t:update day:d,qafter:s 0,hit:s 3,hedged:s 4 from t;
  t:update q0:0f^prev qafter from t;                         / inventory before each request
  t:update sh:(neg h)|h&g*q0*vol from t;                     / shading applied to that quote
  t:update px:(mid+side*h)-sh from t;
  t:update hq:(q0-side*hit)-qafter from t;                   / signed amount sold to the market
  select from t where hit}

audit:{[g;L]
  f:raze fillsday[g;L] each exec distinct day from quotes;
  / the independent look-up: last raw quote at or before the fill, in price units
  f:aj[`time;f;select time,qtime:time,bid,ask from quotes];
  k:1e4;
  f:update m:0.5*k*bid+ask,b:k*bid,a:k*ask from f;
  f:update edge:side*px-m from f;                            / earned against mid, client buys: sell above mid
  f:aj[`time;f;select time,mark:mid from quotes];
  l:aj[`time;select time:time+0D00:00:05 from f;select time,mid from quotes];
  f:update mo5:edge-side*(l`mid)-m from f;
  / cash account: client leg at px, hedge leg at bid or ask, leftovers closed at the day's last quote
  f:update cash:(side*px)+(b*0|hq)-a*0|neg hq from f;
  c:select cash:sum cash,rest:last qafter by day from f;
  z:select lb:last 1e4*bid,la:last 1e4*ask by day from quotes;
  p:exec sum cash+(lb*0|rest)-la*0|neg rest from c lj z;
  `fills`quoteAfterFill`maxAgeSec`midMismatch`negativeEdge`worstEdge`outsideTwoSpreads`avgEdge`avgMarkout5s`cashPnl`simPnl!(
    count f;
    exec sum qtime>time from f;
    exec 1e-9*max "j"$time-qtime from f;
    exec sum 1e-6<abs m-mid from f;
    exec sum edge< -1e-9 from f;
    exec min edge from f;
    exec sum edge>1e-6+a-b from f;
    exec avg edge from f;
    exec avg mo5 from f;
    p;
    sum exec pnl from run[g;L])}

/ nothing from the future, every mid matches the raw quote, no fill worse than mid, cash agrees with the simulator
verdict:{[r]
  ok:all (0=r`quoteAfterFill;0=r`midMismatch;0=r`negativeEdge;0=r`outsideTwoSpreads;1e-6>abs r[`cashPnl]-r`simPnl);
  -1 string[r`fills]," fills checked. ",$[ok;"PASS";"FAIL"];}
