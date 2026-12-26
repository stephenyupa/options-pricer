"""Python reference engine. Every number and chart on the page comes from this file.
The scripts in q/ express the same definitions in q."""
import sys,os,json; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from common import *
SPLIT='2023-12-01'; rng_boot=np.random.default_rng(7)
d=load(); ts=d.ts.values; mid=d.mid.values*1e4; spr=d.spr.values; day=d.fxday.values
days=np.array(sorted(set(day))); dayend=d.groupby('fxday').ts.max(); dend=d.fxday.map(dayend).values
R={}
def boot(x,f=np.mean,n=4000):
    x=np.asarray(x); b=[f(x[rng_boot.integers(0,len(x),len(x))]) for _ in range(n)]
    return [float(np.quantile(b,.025)),float(np.quantile(b,.975))]
# ---------- 1. spread by New York hour, time weighted (gap between quotes capped at 60 s)
dur=np.clip(np.minimum(np.append(ts[1:],ts[-1]),dend)-ts,0,60000)
q=pd.DataFrame(dict(day=day,hr=d.ny.dt.hour.values,spr=spr,dur=dur,w=spr*dur))
h=q.groupby('hr').agg(n=('spr','size'),w=('w','sum'),dur=('dur','sum')); h['twspr']=h.w/h.dur
# ---------- 1-second grid, last quote at or before each second
g=[]
for k,x in d.groupby('fxday'):
    G=np.arange((x.ts.min()//1000+1)*1000,x.ts.max()//1000*1000+1,1000)
    i=np.searchsorted(x.ts.values,G,side='right')-1
    g.append(pd.DataFrame(dict(day=k,ts=G,mid=x.mid.values[i]*1e4,spr=x.spr.values[i])))
G=pd.concat(g,ignore_index=True); G['hr']=((G.ts//3600000)%24-7)%24
B=G.groupby('day'); G['d1']=B.mid.diff()
G['vol5']=np.sqrt((G.d1**2).groupby(G.day).transform(lambda s:s.rolling(300,min_periods=60).mean()))
# ---------- 2. volatility and break-even holding time
v=G.assign(d2=G.d1**2).groupby('hr').agg(vol1=('d2',lambda s:np.sqrt(s.mean())),half=('spr',lambda s:s.mean()/2))
v['breakeven_s']=(v.half/v.vol1)**2
h=h.join(v); h[['n','twspr','vol1','half','breakeven_s']].to_csv('out/hourly.csv')
nr=G.hr!=17
sig=[]
for tau in [1,2,5,10,20,30,60,120,300,600,1800]:
    x=B.mid.shift(-tau)-G.mid; dd=(x**2)[nr].groupby(G.day[nr]).mean()
    sig.append((tau,float(np.sqrt((x**2)[nr].mean())),*[float(z) for z in boot(dd.dropna(),lambda a:np.sqrt(a.mean()))]))
pd.DataFrame(sig,columns=['tau','rms','lo','hi']).to_csv('out/horizon.csv',index=False)
half=G.spr[nr].mean()/2; vol1=np.sqrt((G.d1**2)[nr].mean())
bd=G[nr].assign(d2=G.d1**2).groupby('day').agg(s=('spr','mean'),v=('d2','mean')); be=(bd.s/2)**2/bd.v
R['half_ex_roll']=half; R['vol1']=vol1; R['breakeven_s']=float((half/vol1)**2); I=[rng_boot.integers(0,len(bd),len(bd)) for _ in range(4000)]; R['breakeven_ci']=[float(z) for z in np.quantile([(bd.s.values[i].mean()/2)**2/bd.v.values[i].mean() for i in I],[.025,.975])]
R['tw_all']=float(q.w.sum()/q.dur.sum()); R['tw_ex_roll']=float(q.w[q.hr!=17].sum()/q.dur[q.hr!=17].sum()); R['tw_roll']=float(h.twspr[17])
# ---------- 3. events
EV=[('Payrolls, Dec 8','2023-12-08','08:30'),('CPI, Dec 12','2023-12-12','08:30'),('Fed decision, Dec 13','2023-12-13','14:00')]
base_days=[k for k in days if k not in {'2023-11-15','2023-11-23','2023-11-24','2023-12-08','2023-12-12','2023-12-13','2023-12-14'}]
G['clk']=(G.ts//1000-7*3600)%86400; ev=[]
for name,dy,hm in EV:
    c=int(hm[:2])*3600+int(hm[3:])*60
    W=G[(G.clk>=c-600)&(G.clk<c+1800)].copy(); W['m']=(W.clk-c)//60
    b=W[W.day.isin(base_days)].groupby(['day','m']).agg(s=('spr','mean'),v=('d1',lambda s:np.sqrt((s**2).mean()))).groupby('m').median()
    e=W[W.day==dy].groupby('m').agg(spr=('spr','mean'),mx=('spr','max'),vol=('d1',lambda s:np.sqrt((s**2).mean())),mid=('mid','last'))
    e['base_spr']=b.s; e['base_vol']=b.v; e['event']=name; ev.append(e.reset_index())
    w=W[(W.day==dy)&(W.clk>=c-1)]; m0=w.mid.iloc[0]; w1=w[w.clk<c+60]
    z=W[W.day==dy].copy(); z['s']=z.clk-c; z['r']=z.mid-m0; z[(z.s>=-60)&(z.s<=300)][['s','spr','r']].assign(event=name).to_csv(f'out/ev_sec_{dy}.csv',index=False)
    R['ev_'+dy]=dict(peak=float(w.spr.max()),peak_s=int(w.clk[w.spr.idxmax()]-c),move1=float(w1.mid.iloc[-1]-m0),move30=float(w.mid.iloc[-1]-m0),
        pre=float(e.set_index('event') .spr.iloc[0]) , base=float(b.s.loc[0:5].mean()),
        spr_m1=float(e.spr.loc[-1]), spr_0=float(e.spr.loc[0]), spr_1=float(e.spr.loc[1]), spr_5=float(e.spr.loc[5]),
        back=int(next((m for m in range(0,30) if e.spr.loc[m]<=1.25*b.s.loc[m]),-1)), vol0=float(e.vol.loc[0]),vol15=float(e.vol.loc[10:20].mean()),bvol=float(b.v.loc[10:20].mean()))
pd.concat(ev).to_csv('out/events.csv',index=False)
# ---------- 4. stale quotes: post at touch, hold for L ms, does the market trade through?
b=d.Bid.values*1e4; a=d.Ask.values*1e4; st=[]
hrs=d.ny.dt.hour.values
for L in [100,200,500,1000,2000,5000,10000]:
    i=np.searchsorted(ts,ts+L,side='right')-1; ok=(ts+L<=dend)&(hrs!=17)
    k=np.maximum(0,b[i]-a)+np.maximum(0,b-a[i]); x=pd.DataFrame(dict(day=day[ok],p=(k[ok]>1e-9),k=k[ok])).groupby('day').mean()
    st.append((L,float((k[ok]>1e-9).mean()),float(k[ok].mean()),float(k[ok&(k>1e-9)].mean()),*boot(x.p)))
pd.DataFrame(st,columns=['ms','prob','loss','loss_if_hit','lo','hi']).to_csv('out/stale.csv',index=False)
# ---------- 5. short-horizon signal: last 5 s move -> next 5 s move; fit on train, score on test
r5=G.mid-B.mid.shift(5); f5=B.mid.shift(-5)-G.mid; ok=r5.notna()&f5.notna()&nr; tr=ok&(G.day<=SPLIT); te=ok&(G.day>SPLIT)
beta=float((r5[tr]*f5[tr]).sum()/(r5[tr]**2).sum()); p=beta*r5
dc=[np.corrcoef(r5[te&(G.day==k)],f5[te&(G.day==k)])[0,1] for k in days if k>SPLIT]
dct=[np.corrcoef(r5[tr&(G.day==k)],f5[tr&(G.day==k)])[0,1] for k in days if k<=SPLIT]
R['sig']=dict(beta=beta,corr_train=float(np.corrcoef(r5[tr],f5[tr])[0,1]),corr_test=float(np.corrcoef(r5[te],f5[te])[0,1]),r2_test=float(1-((f5-p)[te]**2).sum()/(f5[te]**2).sum()),
  pred_abs=float(p[te].abs().mean()),pred_p99=float(p[te].abs().quantile(.99)),half_test=float(G.spr[te].mean()/2),days_pos_test=int((np.array(dc)>0).sum()),n_test=len(dc),days_pos_train=int((np.array(dct)>0).sum()),n_train=len(dct),ci=boot(dc))
qs=pd.qcut(r5[te],20,duplicates='drop'); z=pd.DataFrame(dict(x=r5[te],y=f5[te],h=G.spr[te]/2)).groupby(qs,observed=True).mean(); z.to_csv('out/signal.csv',index=False)
G.to_pickle('out/grid.pkl'); json.dump(R,open('out/stats.json','w'),indent=1); print(json.dumps(R,indent=1)); print(h.round(3).to_string())
for f in ['horizon','stale','signal']: print(pd.read_csv(f'out/{f}.csv').round(4).to_string())
