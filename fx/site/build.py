import html,re
q=open('q/lib.q').read(); step=q[q.index('/ state s:'):q.index('runday:')].strip()
m=open('q/micro.q').read(); st=m[m.index('stale:{'):m.index('staleness:')].strip()
t=open('site/template.html').read().replace('__STEP__',html.escape(step)).replace('__STALE__',html.escape(st)).replace('__DATA__',open('site/data.json').read())
open('site/index.html','w').write(t)
