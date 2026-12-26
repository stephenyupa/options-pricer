import numpy as np,pandas as pd
def load(p='data/eurusd_ticks_raw.csv'):
    d=pd.read_csv(p)
    t=pd.to_datetime(d.DateTime,format='%Y%m%d %H:%M:%S.%f')
    d['fxday']=t.dt.date.astype(str)              # stamp is UTC+2, so midnight = 17:00 New York
    d['ny']=t-pd.Timedelta(hours=7)               # New York local time (EST all sample)
    d['ts']=t.values.astype('datetime64[ms]').astype('int64')
    d['mid']=(d.Bid+d.Ask)/2; d['spr']=(d.Ask-d.Bid)*1e4
    return d
def asof(ts,x,q):                                 # last value at or before q
    i=np.searchsorted(ts,q,side='right')-1
    return np.where(i>=0,x[np.maximum(i,0)],np.nan)
