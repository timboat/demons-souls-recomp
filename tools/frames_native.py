import re,sys,statistics
f=sys.argv[1]; mind=int(sys.argv[2]) if len(sys.argv)>2 else 500
ms=[];n=0
for l in open(f,errors='replace'):
    m=re.match(r'\[hitch\] \d+: (\d+) ms since the last present \(mono_us=\d+, (\d+) draws\)',l)
    if m and int(m.group(2))>=mind: ms.append(int(m.group(1)))
if not ms: print('no frames'); sys.exit()
ms2=sorted(ms); N=len(ms)
tot=sum(ms)
pct=lambda p: ms2[min(N-1,int(N*p))]
print(f'frames {N}  time {tot/1000:.1f}s  avg fps {N/(tot/1000):.1f}  median {pct(.5)} ms  p95 {pct(.95)}  p99 {pct(.99)}  max {ms2[-1]}  >50ms {sum(m>50 for m in ms)}')
low=sorted(ms,reverse=True)[:max(1,N//100)]; print(f'1% low fps {1000/(sum(low)/len(low)):.1f}')
