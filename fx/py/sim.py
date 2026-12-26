"""Dealer simulation on real EUR/USD quotes. Client requests are simulated; every price is a real tick.
All prices in pips. 1 pip on EUR 1m = $100."""
import sys,os,json; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from common import *
SPLIT='2023-12-01'; N=2000; TH=0.1; ODDS=3.0; HOR=30000; USD=100
class Market:
    """Quotes for one pair plus the one-second grid built from them."""
    def __init__(k,d,G,usd=USD):
        k.ts=d.ts.values; k.mid=d['midp'].values; k.spr=d.spr.values; day=d.fxday.values; k.gt=G.ts.values; k.gv=G.vol5.values; k.usd=usd
        k.days=sorted(set(day)); k.idx={x:np.where(day==x)[0] for x in k.days}
def market2023():
    d=load(); d['midp']=d.mid.values*1e4; return Market(d,pd.read_pickle('out/grid.pkl'))
def arrivals(M,seed):
    r=np.random.default_rng(1000+seed); I=[]
    for k in M.days:
        x=M.idx[k]; x=x[(M.ts[x]<=M.ts[x[-1]]-300000)&(M.ts[x]>=M.ts[x[0]]+120000)]   # need 5 min of markout and 2 min of volatility history
        I.append(np.sort(r.choice(x,N,replace=False)))
    return np.array(I),r.random((3,len(M.days),N))
def prep(M,seed):
    I,U=arrivals(M,seed); t=M.ts[I]; fut=M.mid[np.searchsorted(M.ts,t+HOR,side='right')-1]
    vol=M.gv[np.searchsorted(M.gt,t,side='right')-1]
    return dict(I=I,t=t,m=M.mid[I],h=M.spr[I]/2,fs=np.sign(np.round(fut-M.mid[I],6)),vol=vol,U=U,days=M.days,
       last=np.array([[M.mid[M.idx[k][-1]],M.spr[M.idx[k][-1]]/2,M.ts[M.idx[k][-1]]] for k in M.days]))
def run(P,cfgs,phi,keep=False):
    """cfgs: list of (g skew, L inventory limit in EUR m). Returns daily and hourly P&L arrays [seed,cfg]."""
    S=len(P); C=len(cfgs); g=np.array([c[0] for c in cfgs])[None]; L=np.array([c[1] for c in cfgs],float)[None]
    st=lambda k:np.stack([p[k] for p in P])
    M,H,F,V,T=st('m'),st('h'),st('fs'),st('vol'),st('t'); U=np.stack([p['U'] for p in P]); last=np.stack([p['last'] for p in P])
    days=P[0]['days']; D=len(days); cap=np.zeros((D,S,C)); hc=np.zeros((D,S,C)); inv=np.zeros((D,S,C)); vol=np.zeros((D,S,C)); hv=np.zeros((D,S,C)); q2=np.zeros((D,S,C)); hr=np.zeros((D*24,S,C)); path=[]
    side=np.where((U[:,0]<phi)&(F!=0),F,np.where(U[:,1]<.5,1.,-1.))    # +1 client buys
    for a in range(D):
        q=np.zeros((S,C)); pm=M[:,a,0]; t0=T[:,a,0].min()//86400000*86400000
        for n in range(N):
            m=M[:,a,n]; h=H[:,a,n][:,None]; s=side[:,a,n][:,None]; hb=a*24+((T[:,a,n]-t0)//3600000).astype(int)
            dm=q*(m-pm)[:,None]; inv[a]+=dm; pm=m
            sh=np.clip(g*q*V[:,a,n][:,None],-h,h)                       # shift both quotes down when long
            pr=1/(1+ODDS*np.exp(-s*sh/TH)); hit=U[:,2,a,n][:,None]<pr
            c=np.where(hit,h-s*sh,0.); q=q-s*hit
            ex=np.sign(q)*np.maximum(np.abs(q)-L,0); q=q-ex; k=np.abs(ex)*h
            cap[a]+=c; hc[a]+=k; vol[a]+=hit; hv[a]+=np.abs(ex); q2[a]+=q*q
            hr[hb,np.arange(S)]+=dm+c-k
            if keep: path.append((days[a],T[0,a,n],m[0],s[0,0],*hit[0].astype(int),*q[0],*(dm+c-k)[0]))
        lm,lh=last[:,a,0][:,None],last[:,a,1][:,None]; dm=q*(lm-pm[:,None]); k=np.abs(q)*lh
        inv[a]+=dm; hc[a]+=k; hv[a]+=np.abs(q); hr[a*24+23]+=dm-k
    return dict(cap=cap,hc=hc,inv=inv,vol=vol,hv=hv,q2=q2/N,hr=hr,side=side),path
def summ(r,sel,USD=USD):
    c,k,i,v,w=[r[x][sel] for x in('cap','hc','inv','vol','hv')]; tot=(c+i-k)*USD; V=v.sum(0)
    h=r['hr'].reshape(len(sel),24,*r['cap'].shape[1:])[sel].reshape(-1,*r['cap'].shape[1:])*USD
    return dict(pnl_m=(tot.sum(0)/V).mean(0),cap_m=(c.sum(0)*USD/V).mean(0),hc_m=(k.sum(0)*USD/V).mean(0),inv_m=(i.sum(0)*USD/V).mean(0),
      daily=tot.mean(0).mean(0),hsd=h.std(0).mean(0),ratio=(h.mean(0)/np.where(h.std(0)>1e-9,h.std(0),np.nan)).mean(0),intern=(1-w.sum(0)/V).mean(0),rmsq=np.sqrt(r['q2'][sel].mean(0)).mean(0),deals=v.mean((0,1)))
if __name__=='__main__':
    M=market2023(); days=M.days; SEEDS=20; P=[prep(M,s) for s in range(SEEDS)]; tr=np.array([k<=SPLIT for k in days]); te=~tr
    gs=[0,.05,.1,.2,.4,.8,1.6]; Ls=[0,2,5,10,20,40]; cf=[(g,L) for g in gs for L in Ls]
    r,_=run(P,cf,.1); A=pd.DataFrame(cf,columns=['g','L']); 
    for nm,sel in(('train',tr),('test',te)):
        for k,v in summ(r,sel).items(): A[f'{k}_{nm}']=v
    A.to_csv('out/grid_search.csv',index=False)
    print(A[['g','L']+[c for c in A if c.endswith('train')]].round(3).to_string()); print(A[['g','L']+[c for c in A if c.endswith('test')]].round(3).to_string())
