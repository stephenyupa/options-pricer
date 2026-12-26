"""Load the 2026 HistData ticks: fix the clock, keep the last quote of each second, build the grid."""
from common import *
PAIRS=['EURUSD','GBPUSD','EURGBP','USDJPY']; H=3600000; DIR='data/2026/'
def ticks(s):
    d=pd.concat([pd.read_csv(f'{DIR}DAT_ASCII_{s}_T_2026{m}.csv',header=None,names=['t','Bid','Ask','x'],usecols=[0,1,2]) for m in(10,11)],ignore_index=True)
    n=len(d); t=pd.to_datetime(d.t.str[:15],format='%Y%m%d %H%M%S')
    t+=pd.to_timedelta(((t>='2026-10-25')&(t<'2026-11-01')).astype(int),unit='h')      # files run an hour behind New York that week
    d['ts']=(t+pd.Timedelta(hours=7)).values.astype('datetime64[ms]').astype('int64')    # shift so that midnight is 17:00 New York
    d=d.groupby('ts')[['Bid','Ask']].last().reset_index()                               # stamps are whole seconds: keep the last quote of each
    k=100 if 'JPY' in s else 1e4; d['spr']=(d.Ask-d.Bid)*k; d['midp']=(d.Ask+d.Bid)/2*k
    d['fxday']=pd.to_datetime(d.ts,unit='ms').dt.date.astype(str); d['hr']=((d.ts//H)%24-7)%24
    return d,n
def grid(d):
    g=[]
    for k,x in d.groupby('fxday'):
        S=np.arange((x.ts.min()//1000+1)*1000,x.ts.max()//1000*1000+1,1000); i=np.searchsorted(x.ts.values,S,side='right')-1
        g.append(pd.DataFrame(dict(day=k,ts=S,mid=x.midp.values[i],spr=x.spr.values[i])))
    G=pd.concat(g,ignore_index=True); G['hr']=((G.ts//H)%24-7)%24; B=G.groupby('day'); G['d1']=B.mid.diff(); G['a30']=(B.mid.shift(-30)-G.mid).abs()
    G['vol5']=np.sqrt((G.d1**2).groupby(G.day).transform(lambda s:s.rolling(300,min_periods=60).mean())); G['clk']=(G.ts//1000-7*3600)%86400; return G
