"""Tune on Nov 15 - Dec 1, score on Dec 4 - Dec 15, then write the tables behind the charts."""
import sys,os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from sim import *
M=market2023(); days=M.days; ts,mid=M.ts,M.mid; d=load(); G=pd.read_pickle('out/grid.pkl'); SEEDS=20; P=[prep(M,s) for s in range(SEEDS)]; tr=np.array([k<=SPLIT for k in days]); te=~tr; rb=np.random.default_rng(11)
A=pd.read_csv('out/grid_search.csv'); best=A.loc[A.ratio_train.idxmax()]; g,L=float(best.g),float(best.L); print('chosen on train',g,L)
R=json.load(open('out/stats.json')); POL=[(0,0),(0,20),(g,L)]; NM=['Hedge every deal','Hold, no skew','Skew and hedge past limit']
def ci(r,sel,c):                                  # resample days
    tot=((r['cap']+r['inv']-r['hc'])*USD)[sel][:,:,c].mean(1); V=r['vol'][sel][:,:,c].mean(1); n=len(tot)
    b=[tot[i].sum()/V[i].sum() for i in (rb.integers(0,n,n) for _ in range(4000))]; return np.quantile(b,[.025,.975])
r,_=run(P,POL,.1); rows=[]
for nm,sel in(('train',tr),('test',te)):
    s=summ(r,sel)
    for c in range(3): lo,hi=ci(r,sel,c); rows.append(dict(set=nm,policy=NM[c],lo=lo,hi=hi,**{k:float(v[c]) for k,v in s.items()}))
T=pd.DataFrame(rows); T.to_csv('out/policies.csv',index=False); print(T.round(3).to_string())
tot=((r['cap']+r['inv']-r['hc'])*USD).mean(1); pd.DataFrame(tot,columns=NM,index=days).to_csv('out/daily.csv')
# spread of outcomes across simulated client flow, test days
z=((r['cap']+r['inv']-r['hc'])*USD)[te].sum(0)/r['vol'][te].sum(0); R['seed_range']=[[float(x) for x in np.quantile(z[:,c],[.05,.95])] for c in range(3)]; print('seed 5-95',R['seed_range'])
tx=[]
for phi in [0,.05,.1,.15,.2,.25,.3,.4]:
    r2,_=run(P,[POL[1],POL[2]],phi); s=summ(r2,te)
    for c in(0,1): lo,hi=ci(r2,te,c); tx.append(dict(phi=phi,policy=NM[c+1],pnl=float(s['pnl_m'][c]),lo=lo,hi=hi,hsd=float(s['hsd'][c])))
tx=pd.DataFrame(tx); tx.to_csv('out/toxicity.csv',index=False); print(tx.round(2).to_string())
# markouts, dealer view, by client type (all requests, dealt at the touch)
mk=[]
for tau in [0,1,2,5,10,20,30,60,120,300]:
    for k,lab in((1,'Informed'),(0,'Uninformed')):
        v=[]
        for p in P:
            f=mid[np.searchsorted(ts,p['t']+tau*1000,side='right')-1]-p['m']; inf=(p['U'][0]<.1)&(p['fs']!=0); sd=np.where(inf,p['fs'],np.where(p['U'][1]<.5,1,-1)); x=(p['h']-sd*f)*USD
            sel=inf if k else ~inf; v.append(x[sel].mean())
        mk.append(dict(tau=tau,client=lab,markout=np.mean(v)))
mk=pd.DataFrame(mk); mk.to_csv('out/markout.csv',index=False); print(mk.pivot(index='tau',columns='client',values='markout').round(2))
# break-even informed share by hour: half-spread / mean absolute 30 s move. No client simulation involved.
G['a30']=(G.groupby('day').mid.shift(-30)-G.mid).abs(); ok=G.a30.notna()
hh=[]
for h,x in G[ok].groupby('hr'):
    dd=x.groupby('day').agg(s=('spr','mean'),a=('a30','mean')); n=len(dd); b=[(dd.s.values[i].mean()/2)/dd.a.values[i].mean() for i in (rb.integers(0,n,n) for _ in range(2000))]
    hh.append((h,x.spr.mean()/2/x.a30.mean(),*np.quantile(b,[.025,.975])))
hh=pd.DataFrame(hh,columns=['hr','share','lo','hi']); hh.to_csv('out/share_by_hour.csv',index=False); print(hh.round(3).T.to_string())
x=G[ok&(G.hr!=17)]; R['share_all']=float(x.spr.mean()/2/x.a30.mean())
R['chosen']=dict(g=g,L=L); json.dump(R,open('out/stats.json','w'),indent=1)
# request file for the q run: seed 0
p=P[0]; F=pd.DataFrame(dict(id=np.arange(p['I'].size),ms=p['t'].ravel(),uinf=p['U'][0].ravel(),uside=p['U'][1].ravel(),uhit=p['U'][2].ravel())); F.round(9).to_csv('data/rfq.csv',index=False)
e=[]
for c,(pp,n) in enumerate(zip(POL,NM)):
    r0,path=run([p],[pp],.1,keep=True); s=summ(r0,te); s1=summ(r0,tr)
    e+= [(f'pol{c}_train_pnl_per_m',s1['pnl_m'][0]),(f'pol{c}_test_pnl_per_m',s['pnl_m'][0]),(f'pol{c}_deals',r0['vol'].sum()),(f'pol{c}_hedged',r0['hv'].sum())]
    if c==2: pd.DataFrame(path,columns=['day','ms','mid','side','hit','q','pnl']).to_csv('out/path_seed0.csv',index=False)
h=pd.read_csv('out/hourly.csv').set_index('hr'); hz=pd.read_csv('out/horizon.csv').set_index('tau'); stl=pd.read_csv('out/stale.csv').set_index('ms')
e+=[('ticks',len(d)),('tw_spread_all',R['tw_all']),('tw_spread_17h',h.twspr[17]),('tw_spread_8h',h.twspr[8]),('vol1_8h',h.vol1[8]),('breakeven_s_8h',h.breakeven_s[8]),('rms_60s',hz.rms[60]),('stale_prob_1000ms',stl.prob[1000]),('signal_corr_test',R['sig']['corr_test']),('informed_share_8h',hh.set_index('hr').share[8])]
pd.DataFrame(e,columns=['metric','value']).to_csv('q/expected.csv',index=False); print(pd.DataFrame(e).to_string())
ev=pd.read_csv('out/events.csv'); x=ev[ev.m==0]; print(x.assign(sr=x.spr/x.base_spr,vr=x.vol/x.base_vol)[['event','spr','base_spr','sr','vol','base_vol','vr']]); print(ev[ev.m==-1].assign(sr=lambda x:x.spr/x.base_spr)[['event','spr','sr']])
