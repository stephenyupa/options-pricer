"""Second sample: four pairs, October 1 to November 13, 2026 (HistData ticks). Nothing is re-tuned here."""
import sys,os,json; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from sim import *
from pair_data import *
rb=np.random.default_rng(5)
EV=[('Payrolls, Oct 2','2026-10-02',30600),('CPI, Oct 14','2026-10-14',30600),('Fed decision, Oct 28','2026-10-28',50400),('Payrolls, Nov 6','2026-11-06',30600),('CPI, Nov 10','2026-11-10',30600)]
evd=[e[1] for e in EV]; R={}; Gs={}; ev=[]; hourly=[]; pol=[]; exp=[]; D={}
def bs(f,n,k=4000): return [float(z) for z in np.quantile([f(rb.integers(0,n,n)) for _ in range(k)],[.025,.975])]
for s in PAIRS:
    d,n=ticks(s); G=grid(d); Gs[s]=G; D[s]=d; x=G[G.hr!=17]
    de=d.fxday.map(d.groupby('fxday').ts.max()).values; dur=np.clip(np.minimum(np.append(d.ts.values[1:],d.ts.values[-1]),de)-d.ts.values,0,60000)
    tw=lambda m:float((d.spr*dur)[m].sum()/dur[m].sum())
    b=x.assign(d2=x.d1**2).groupby('day').agg(s=('spr','mean'),v=('d2','mean'),a=('a30','mean')); sv,vv,av=b.s.values/2,b.v.values,b.a.values
    half=x.spr.mean()/2; vol=np.sqrt((x.d1**2).mean()); z=x[x.a30.notna()]
    R[s]=dict(ticks=n,seconds=len(d),days=len(b),half=float(half),vol1=float(vol),be=float((half/vol)**2),be_ci=bs(lambda i:sv[i].mean()**2/vv[i].mean(),len(b)),
      share=float(z.spr.mean()/2/z.a30.mean()),share_ci=bs(lambda i:sv[i].mean()/av[i].mean(),len(b)),tw=tw(d.hr!=17),roll=tw(d.hr==17))
    for h,q in G.groupby('hr'): hourly.append((s,h,(q.spr.mean()/2)**2/(q.d1**2).mean()))
    base=G[~G.day.isin(evd)]
    for nm,dy,c in EV:
        for lab,lo,hi in(('before',-60,0),('first',0,60)):
            w=G[(G.day==dy)&(G.clk>=c+lo)&(G.clk<c+hi)]; q=base[(base.clk>=c+lo)&(base.clk<c+hi)].groupby('day').agg(s=('spr','mean'),v=('d1',lambda u:np.sqrt((u**2).mean()))).median()
            ev.append(dict(pair=s,event=nm,win=lab,sx=w.spr.mean()/q.s,vx=np.sqrt((w.d1**2).mean())/q.v))
gu=D['GBPUSD'].midp.mean()/1e4; uj=D['USDJPY'].midp.mean()/100; usd=dict(EURUSD=100,GBPUSD=100,EURGBP=100*gu,USDJPY=1e4/uj)
NM=['Hedge every deal','Hold, no shading','Shade and hedge past 2m']
for s in PAIRS:
    M=Market(D[s],Gs[s],usd[s]); P=[prep(M,k) for k in range(20)]; r,_=run(P,[(0,0),(0,20),(.2,2)],.1); al=np.ones(len(M.days),bool); a=summ(r,al,usd[s])
    tot=((r['cap']+r['inv']-r['hc'])*usd[s]).mean(1); V=r['vol'].mean(1)
    for c in range(3): pol.append(dict(pair=s,policy=NM[c],pnl=float(a['pnl_m'][c]),ci=bs(lambda i:tot[i,c].sum()/V[i,c].sum(),len(tot)),hsd=float(a['hsd'][c]),cap=float(a['cap_m'][c]),pct=float(a['pnl_m'][c]/a['cap_m'][0]*100),unhedged=float(a['intern'][c])))
    if s=='EURUSD':
        p=P[0]; F=pd.DataFrame(dict(id=np.arange(p['I'].size),ms=p['t'].ravel(),uinf=p['U'][0].ravel(),uside=p['U'][1].ravel(),uhit=p['U'][2].ravel())).round(6)
        F.to_csv('data/rfq2026.csv',index=False); p['U']=F[['uinf','uside','uhit']].values.T.reshape(p['U'].shape)
        for c,o in enumerate([(0,0),(0,20),(.2,2)]):
            r0,_=run([p],[o],.1); q=summ(r0,al); exp+=[(f'EURUSD_pol{c}_pnl_per_m',q['pnl_m'][0]),(f'EURUSD_pol{c}_deals',r0['vol'].sum()),(f'EURUSD_pol{c}_hedged',r0['hv'].sum())]
# triangle: EURGBP against EURUSD/GBPUSD on the shared seconds
T=Gs['EURGBP'][['day','ts','mid','spr','hr']].rename(columns=dict(mid='eg'))
for a,s in(('eu','EURUSD'),('gu','GBPUSD')): T=T.merge(Gs[s][['ts','mid']].rename(columns={'mid':a}),on='ts')
T['syn']=T.eu/T.gu*1e4; T['gap']=T.eg-T.syn; B=T.groupby('day'); T['g0']=T.gap-B.gap.transform(lambda u:u.rolling(600,min_periods=1).mean())
T['feg']=B.eg.shift(-5)-T.eg; T['fsy']=B.syn.shift(-5)-T.syn
ok=(T.hr!=17)&T.feg.notna(); tr=ok&(T.day<='2026-10-31'); te=ok&(T.day>'2026-10-31'); sl=lambda y,m:float((T.g0*T[y])[m].sum()/(T.g0[m]**2).sum())
be=sl('feg',tr); cd=[np.corrcoef(T.g0[te&(T.day==k)],T.feg[te&(T.day==k)])[0,1] for k in sorted(set(T.day[te]))]; pr=(be*T.g0)[te]
R['tri']=dict(gap_sd=float(T.g0[ok].std()),beta_eg=be,beta_syn=sl('fsy',tr),beta_eg_test=sl('feg',te),beta_syn_test=sl('fsy',te),corr_train=float(np.corrcoef(T.g0[tr],T.feg[tr])[0,1]),corr_test=float(np.corrcoef(T.g0[te],T.feg[te])[0,1]),neg_days=int((np.array(cd)<0).sum()),days=len(cd),
  pred_abs=float(pr.abs().mean()),pred_p99=float(pr.abs().quantile(.99)),half=float(T.spr[te].mean()/2),over=float((pr.abs()>T.spr[te]/2).mean()))
z=T[te]; qs=pd.qcut(z.g0,10); tb=z.groupby(qs,observed=True).agg(gap=('g0','mean'),move=('feg','mean')); R['tri']['bins']=tb.round(4).values.tolist()
for s in PAIRS: exp+=[(f'{s}_{k}',R[s][k]) for k in('ticks','half','vol1','be','share','tw','roll')]
E_=pd.DataFrame(ev); f=E_[(E_.win=='first')]; exp+=[(f"{r.pair}_{r.event.replace(',','').replace(' decision','').replace(' ','')}_{k}",getattr(r,k)) for r in f[f.pair=='EURUSD'].itertuples() for k in('sx','vx')]
exp+=[('tri_corr_test',R['tri']['corr_test']),('tri_beta_eg',be)]
pd.DataFrame(exp,columns=['metric','value']).to_csv('q/expected2026.csv',index=False)
R['usd']=usd; json.dump(dict(R=R,pol=pol,ev=ev,hourly=[[a,int(b),round(float(c),3)] for a,b,c in hourly]),open('out/pairs.json','w'),indent=1,default=float)
print(pd.DataFrame({k:v for k,v in R.items() if k in PAIRS}).to_string()); print({k:v for k,v in R['tri'].items()}); print(pd.DataFrame(pol).round(3).to_string()); print(E_.pivot_table(index=['event','win'],columns='pair',values=['sx','vx'],sort=False).round(1).to_string())
