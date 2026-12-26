"""Second, separate calculation: plain loops, cash accounting, no shared code with sim.py."""
import csv,bisect,datetime as dt,math
T=[];B=[];A=[];
with open('data/eurusd_ticks_raw.csv') as f:
    for r in csv.DictReader(f):
        x=r['DateTime']; t=int((dt.datetime(int(x[:4]),int(x[4:6]),int(x[6:8]),int(x[9:11]),int(x[12:14]),int(x[15:17]))-dt.datetime(1970,1,1)).total_seconds())*1000+int(x[18:21])
        T.append(t);B.append(float(r['Bid']));A.append(float(r['Ask']))
D=86400000; last={}
for i,t in enumerate(T): last[t//D]=i
def vol(t):                                       # rms 1 s change over the last 300 whole seconds
    s=t//1000; d0=t//D; first=bisect.bisect_left(T,d0*D); s0=(T[first]//1000+1)
    m=[(B[i]+A[i])/2 for i in (bisect.bisect_right(T,k*1000)-1 for k in range(max(s-300,s0),s+1))]
    c=[(y-x)**2 for x,y in zip(m,m[1:])]; return 1e4*math.sqrt(sum(c)/len(c))
R=list(csv.DictReader(open('data/rfq.csv'))); g,L=0.2,2; split=int(dt.datetime(2023,12,4).timestamp()*0)+ (dt.datetime(2023,12,4)-dt.datetime(1970,1,1)).days
cash=q=0.; cur=None; out={'tr':[0.,0],'te':[0.,0]}
def close(day):
    global cash,q
    i=last[day]; cash+=(B[i] if q>0 else A[i])*q*1e6; k='te' if day>=split else 'tr'; out[k][0]+=cash; cash=q=0.
for r in R:
    t=int(r['ms']); day=t//D
    if cur is not None and day!=cur: close(cur)
    cur=day; i=bisect.bisect_right(T,t)-1; m=(A[i]+B[i])/2; h=(A[i]-B[i])/2
    j=bisect.bisect_right(T,t+30000)-1; mv=round(((A[j]+B[j])/2-m)*1e4,6)
    side=(1 if mv>0 else -1) if float(r['uinf'])<.1 and mv!=0 else (1 if float(r['uside'])<.5 else -1)
    sh=max(-h,min(h,g*q*vol(t)/1e4)); p=1/(1+3*math.exp(-side*sh*1e4/.1))
    if float(r['uhit'])<p:
        px=m+side*h-sh; cash+=side*px*1e6; q-=side; out['te' if day>=split else 'tr'][1]+=1
        if abs(q)>L: x=q-math.copysign(L,q); cash+=x*(B[i] if x>0 else A[i])*1e6; q-=x
close(cur)
for k,(c,n) in out.items(): print(k,'P&L per EUR 1m, USD:',c/n,'deals',n)
