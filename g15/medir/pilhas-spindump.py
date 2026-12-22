#!/usr/bin/env python3
# Para onde vai a CPU num spindump: cada amostra "running" e somada na funcao que executava (os quadros do kernel do proprio stackshot saem).
#   python3 g15/medir/pilhas-spindump.py out/energia-*/spindump.txt [processo ...]
import re,sys,collections
L=open(sys.argv[1],errors='replace').read().split('\n'); quer=sys.argv[2:] or ['WindowServer','kernel_task','com.apple.WebKit.GPU','com.apple.WebKit.WebContent']
R=re.compile(r'(\s*\*?)(\d+)(\s+)(.*)'); lim=lambda t:re.sub(r' *\[0x\w+\]| \((running|runnable|blocked)[^)]*\)','',t).strip()
def threads():
    p=None; i=0
    while i<len(L):
        m=re.match(r'Process: +(.+?) \[(\d+)\]',L[i])
        if m: p=m[1]
        elif re.match(r'  Thread 0x',L[i]): yield p,i
        i+=1
def pilhas(i):
    st=[]; i+=1
    while i<len(L) and not re.match(r'  Thread 0x|Process:',L[i]):
        m=R.match(L[i])
        if m:
            d=len(m[1]) ; 
            while st and st[-1][0]>=d: st.pop()
            st.append((d,m[4]))
            if '(running)' in m[4]: yield int(m[2]),[lim(t) for _,t in st]
        i+=1
tot=collections.defaultdict(collections.Counter)
for p,i in threads():
    if p not in quer: continue
    nome=re.search(r'DispatchQueue "([^"]+)"|Thread name "([^"]+)"',L[i]); nome=(nome[1] or nome[2]) if nome else L[i].split()[1]
    for n,s in pilhas(i):
        u=[f for f in s if '(kernel' not in f and f!='???'] if p!='kernel_task' else s
        f=(u or s)[-1]; mod=(re.search(r'\(([^()]+?)(?: \+ \d+)?\)$',f) or [0,'?'])[1]
        tot[p]['total']+=n; tot[p,'mod'][mod]+=n; tot[p,'thr'][nome[:44]]+=n; tot[p,'fn'][re.sub(r' \+ \d+(?= \()','',re.sub(r' \+ \d+\)$',')',f))[:90] if '???' not in f else f[:90]]+=n
        for g in set(re.sub(r' \+ \d+ \(.*','',x) for x in s if '???' not in x): tot[p,'inc'][g[:80]]+=n
for p in quer:
    print('==',p,tot[p]['total'],'amostras rodando');
    for k,q in (('thr',6),('mod',10),('fn',14)): print(' ',k+':',', '.join('%s %d'%x for x in tot[p,k].most_common(q)))
    import os
    if os.getenv('INC'): print('  inc:'); [print('     %4d %s'%(n,g)) for g,n in tot[p,'inc'].most_common(int(os.getenv('INC')))]
