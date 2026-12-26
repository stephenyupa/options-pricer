"""Is the dealer too profitable? Compare with a formula, then make the assumptions harsher.
Uses the settings chosen on the 2023 tuning days (shade 0.2, hedge past 2m)."""
import sys,os,json; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from sim import *
import pair_data as pr
def go(M,P,phi=.1,sel=None,hedge=1.,lag=0,sh=(.2,2)):
    P=[dict(p) for p in P]
    if lag:                                                     # dealer quotes around a mid that is lag ms old
        for p in P: p['old']=M.mid[np.maximum(np.searchsorted(M.ts,p['t']-lag,side='right')-1,0)]
    r=runx(P,sh,phi,hedge,lag); sel=np.ones(len(M.days),bool) if sel is None else sel
    tot=((r['cap']+r['inv']-r['hc'])*M.usd)[sel].mean(1); V=r['vol'][sel].mean(1); n=len(tot); rb=np.random.default_rng(3)
    b=[tot[i].sum()/V[i].sum() for i in(rb.integers(0,n,n) for _ in range(2000))]
    return dict(pnl=float(tot.sum()/V.sum()),lo=float(np.quantile(b,.025)),hi=float(np.quantile(b,.975)),days_up=int((tot>0).sum()),days=n)
def runx(P,cfg,phi,hedge,lag):
    """Same dealer as sim.run for one setting, with a hedging-cost multiple and stale quotes."""
    g,L=cfg; st=lambda k:np.stack([p[k] for p in P]); M,H,F,V=st('m'),st('h'),st('fs'),st('vol'); U=np.stack([p['U'] for p in P]); last=np.stack([p['last'] for p in P]); O=st('old') if lag else M
    S,D,_=M.shape; out={k:np.zeros((D,S)) for k in('cap','hc','inv','vol')}; side=np.where((U[:,0]<phi)&(F!=0),F,np.where(U[:,1]<.5,1.,-1.))
    for a in range(D):
        q=np.zeros(S); pm=M[:,a,0]
        for n in range(N):
            m,h,s=M[:,a,n],H[:,a,n],side[:,a,n]; out['inv'][a]+=q*(m-pm); pm=m
            sh=np.clip(g*q*V[:,a,n],-h,h); off=O[:,a,n]-m                  # how far the dealer's mid is from the market
            better=s*(sh-off); hit=U[:,2,a,n]<1/(1+ODDS*np.exp(-better/TH))
            out['cap'][a]+=np.where(hit,h-better,0); q=q-s*hit; ex=np.sign(q)*np.maximum(np.abs(q)-L,0); q=q-ex
            out['hc'][a]+=np.abs(ex)*h*hedge; out['vol'][a]+=hit
        out['inv'][a]+=q*(last[:,a,0]-pm); out['hc'][a]+=np.abs(q)*last[:,a,1]*hedge
    return out
if __name__=='__main__':
    res=[]; ms={}
    M=market2023(); ms['EURUSD 2023 test']=(M,np.array([k>SPLIT for k in M.days])); D={s:pr.ticks(s)[0] for s in pr.PAIRS}
    gu=D['GBPUSD'].midp.mean()/1e4; uj=D['USDJPY'].midp.mean()/100; usd=dict(EURUSD=100,GBPUSD=100,EURGBP=100*gu,USDJPY=1e4/uj)
    for s in pr.PAIRS: ms[s+' 2026']=(Market(D[s],pr.grid(D[s]),usd[s]),None)
    for nm,(M,sel) in ms.items():
        P=[prep(M,k) for k in range(20)]; z=slice(None) if sel is None else sel
        h=np.stack([p['h'][z] for p in P]).mean()*M.usd; fut=np.stack([np.abs(M.mid[np.searchsorted(M.ts,p['t']+HOR,side='right')-1]-p['m'])[z] for p in P]).mean()*M.usd
        res.append(dict(sample=nm,case='formula: half-spread less informed loss',pnl=float(h-.1*fut),be=float(h/fut)))
        for case,kw in {'no shading, never hedged':dict(sh=(0,1e9)),'base':{},'informed 20%':dict(phi=.2),'informed 30%':dict(phi=.3),'informed 40%':dict(phi=.4),'hedging costs double':dict(hedge=2),'quotes 1 s old':dict(lag=1000),'informed 20%, 1 s old, double cost':dict(phi=.2,lag=1000,hedge=2)}.items():
            res.append(dict(sample=nm,case=case,**go(M,P,sel=sel,**kw)))
    T=pd.DataFrame(res); T.to_csv('out/stress.csv',index=False); print(T.pivot(index='case',columns='sample',values='pnl').round(2).to_string()); print(T[T.case=='base'].round(2).to_string()); print(T[T.be.notna()][['sample','be']].round(3).to_string())
