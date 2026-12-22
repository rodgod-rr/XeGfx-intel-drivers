# Tempo por funcao numa saida do `sample` (inclusivo, sem contar recursao). uso: amostra-soma.py ARQ FILTRO [quantas]
import re,sys
inc={}; st=[]; tot=0
for l in open(sys.argv[1],errors='replace'):
    if l.startswith('Total number'): break
    m=re.match(r'^([ +!:|]*?)(\d+) (\S+)',l)
    if not m: continue
    d=len(m[1]); n=int(m[2]); f=m[3]
    while st and st[-1][0]>=d: st.pop()
    if sys.argv[2] in f:
        k=re.sub(r'_RNv?[A-Za-z_]*Cs\w+?_12metal2vulkan','m2v:',f)[-100:]
        if k not in [x[1] for x in st]: inc[k]=inc.get(k,0)+n
        st.append((d,k))
for f,n in sorted(inc.items(),key=lambda x:-x[1])[:int(sys.argv[3]) if len(sys.argv)>3 else 30]: print(n,f)
