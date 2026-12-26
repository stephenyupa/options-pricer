import pandas as pd,json
o='out/'; r=lambda f:pd.read_csv(o+f)
h=r('hourly.csv'); s=r('share_by_hour.csv'); e=r('events.csv'); e['sx']=e.spr/e.base_spr; e['vx']=e.vol/e.base_vol
p=r('policies.csv'); t=r('toxicity.csv'); st=r('stale.csv')
D=dict(hour=[dict(h=int(a),s=round(b,3),b=round(c,2)) for a,b,c in zip(h.hr,h.twspr,h.breakeven_s)],
 share=[dict(h=int(a),v=round(b*100,1),lo=round(c*100,1),hi=round(d*100,1)) for a,b,c,d in s.values if a not in(16,17,18)],
 ev={k:[[int(m),round(x,2),round(v,2)] for m,x,v in g[['m','sx','vx']].values] for k,g in e.groupby('event',sort=False)},
 stale=[[int(a),round(b*100,1),round(c*100,1),round(d*100,1),round(l,2)] for a,b,c,d,l in st[['ms','prob','lo','hi','loss_if_hit']].values],
 pol=p[['set','policy','pnl_m','lo','hi','hsd','intern']].round(2).to_dict('records'),
 tox=[[round(a*100),round(b,2),round(c,2),round(d,2)] for a,b,c,d in t[t.policy.str.startswith('Skew')][['phi','pnl','lo','hi']].values])
json.dump(D,open('site/data.json','w'),separators=(',',':')); print(len(open('site/data.json').read()))
P=json.load(open('out/pairs.json')); D=json.load(open('site/data.json'))
D['pp']=[dict(pair=x['pair'],pol=x['policy'],v=round(x['pnl'],2),lo=round(x['ci'][0],2),hi=round(x['ci'][1],2),risk=round(x['hsd'])) for x in P['pol'] if x['policy']!='Hedge every deal']
json.dump(D,open('site/data.json','w'),separators=(',',':'))
S=pd.read_csv('out/stress.csv').set_index(['sample','case']); D=json.load(open('site/data.json'))
g=lambda s,c:[round(float(S.loc[(s,c),k]),2) for k in('pnl','lo','hi')]
D['st']=[dict(n=n,a=g('EURUSD 2023 test',c),b=g('EURUSD 2026',c)) for n,c in(('Base case','base'),('Hedging costs double','hedging costs double'),('20% informed','informed 20%'),('30% informed','informed 30%'),('Quotes 1 s old','quotes 1 s old'))]
json.dump(D,open('site/data.json','w'),separators=(',',':'))
