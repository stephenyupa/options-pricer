/ check.q - 2023 sample against the Python reference
hrv:{[t;c;x] first ?[t;enlist(=;`hr;x);();c]}
{[n;t]
  put[`$n,"_train_pnl_per_m";perm select from t where day<=split];
  put[`$n,"_test_pnl_per_m";perm select from t where day>split];
  put[`$n,"_deals";sum t`deals];
  put[`$n,"_hedged";sum t`hedged]}'[("pol0";"pol1";"pol2");(pol0;pol1;pol2)];
put[`ticks;count quotes]
put[`tw_spread_all;exec dur wavg spr from quotes]
put[`tw_spread_17h;hrv[hourly;`twspr;17]]
put[`tw_spread_8h;hrv[hourly;`twspr;8]]
put[`vol1_8h;hrv[hourly;`vol1;8]]
put[`breakeven_s_8h;hrv[hourly;`breakeven;8]]
put[`rms_60s;rms 60]
put[`stale_prob_1000ms;stale 1000]
put[`signal_corr_test;sigcor]
put[`informed_share_8h;hrv[share;`share;8]]
compare `:q/expected.csv;
