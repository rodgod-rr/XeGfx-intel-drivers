#!/usr/bin/env python3
"""A lista fixa de provas de cada versao. Nenhuma sai sem ela: tools/release.sh pergunta aqui.

  python3 g15/provas.py                   a lista e o que esta versao ja passou
  python3 g15/provas.py codigo            antes de instalar: testes do codigo, do app e o pacote (~2 min, sozinho)
  python3 g15/provas.py mac               depois de instalar e reiniciar: o que esta em uso, imagens, cache vazio, WebGL, video, falhas (~1 min, sozinho)
  python3 g15/provas.py feito jogo [nota]     voce fez e deu certo (sono, noite, dia e energia: ele confere no log antes de aceitar)
  python3 g15/provas.py falhou jogo nota      voce fez e deu errado
  python3 g15/provas.py dispensa dia motivo   quem publica decidiu sair sem ela: fica escrito, nao vira ok (uma que falhou nao se dispensa)
  python3 g15/provas.py provocado X.panic motivo   aquela queda foi de proposito, num teste: deixa de contar, e a prova de falhas diz que houve
  python3 g15/provas.py pronto [--final]      diz o que falta (beta, ou versao oficial com --final)

A versao e a do pacote ($XB/pacote). Se o codigo do driver mudar depois do pacote, as provas dele nao valem para o codigo novo. Resultados em out/provas/."""
import glob, json, os, re, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor
RAIZ = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')); XB = os.path.abspath(os.environ.get('XB') or os.path.join(RAIZ, '../xegfx-build')); PACOTE = os.path.join(XB, 'pacote')
APP = os.path.join(RAIZ, '../XeGfx-Setup'); INST = '/Library/XeGfx-G15/VERSAO'; GPU = '/Library/GPUBundles'; HOJE = time.strftime('%Y%m%d-%H%M%S')
# (nome, quem faz, so na versao oficial, o que e)
LISTA = [
    ('testes', 'codigo', 0, 'os testes do codigo em tools/tests, menos o que trava a tela (test_gc6_guard)'),
    ('app', 'codigo', 0, 'os testes do XeGfx Setup, e a copia dele no repositorio igual'),
    ('pacote', 'codigo', 0, 'o pacote inteiro, feito de codigo comitado, e o codigo do driver igual ao dele'),
    ('instalado', 'mac', 0, 'o que esta em uso e o do pacote, e a partida foi confirmada'),
    ('imagem', 'mac', 0, 'desenhos conferidos ponto a ponto na UHD'),
    ('cache-vazio', 'mac', 0, 'os mesmos desenhos com o cache dos shaders vazio, como na primeira vez'),
    ('webgl', 'mac', 0, 'uma pagina WebGL2 que ja derrubou o navegador'),
    ('video', 'mac', 0, 'H.264 e HEVC de 10 bits pela placa: abrir, gravar e baixa latencia'),
    ('falhas', 'mac', 0, 'nenhum envio perdido, panico ou programa caido com o nosso driver desde a instalacao'),
    ('navegador', 'voce', 0, 'YouTube em tela cheia 2 min no Safari e no Chrome, entrando e saindo'),
    ('jogo', 'voce', 0, 'abrir um jogo Unity (Hollow Knight) e jogar 2 min com a tela na Intel'),
    ('sono', 'voce', 0, 'fechar a tampa por 2 min e abrir: imagem, som e janelas normais'),
    ('memoria', 'voce', 0, 'out/copia-viva intel, com tudo salvo: um programa sai com outro ainda usando a memoria dele (issue 32); se falhar, o Mac cai'),
    ('energia', 'voce', 0, 'python3 g15/medir/medir.py uso parado janela --hz 60,120 (~26 min, Claude fechado), cada taxa comparada com a mesma da versao anterior'),
    ('noite', 'voce', 1, 'uma noite dormindo com esta versao (4 h ou mais)'),
    ('dia', 'voce', 1, 'um dia de uso normal com esta versao'),
]
FOLGA = .6      # W: de uma medida para outra, com o mesmo driver, ja muda isto (60 Hz, 29/12)
TAXAS = 60, 120  # Hz da tela: a energia se mede nas duas, e uma nunca se compara com a outra
AMB = dict(os.environ, LC_ALL='C')
def roda(cmd, seg=60, **amb):
    """(codigo, texto). O programa que passar do tempo e parado: o grupo dele, que so tem o que esta prova abriu."""
    p = subprocess.Popen(cmd, cwd=RAIZ, env=dict(AMB, **amb), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, start_new_session=True, shell=isinstance(cmd, str), universal_newlines=True, errors='replace')
    try: return p.communicate(timeout=seg)[0], p.returncode
    except subprocess.TimeoutExpired:
        os.killpg(p.pid, 9); return p.communicate()[0] + f'\npassou de {seg} s', 124
le = lambda f: open(f, encoding='utf-8').read().strip() if os.path.exists(f) else ''
versao = lambda: le(PACOTE + '/VERSAO')
def uuid(f): m = re.search(r'\n\s+uuid (\S+)', roda(['otool', '-l', f])[0]); return m[1] if m else None
def segundos(t): return time.mktime(time.strptime(t[:19], '%Y-%m-%d %H:%M:%S'))

# ---- o que cada versao ja passou
arq = lambda: f'{RAIZ}/out/provas/{versao()}.tsv'
def estado():
    r = {}
    for l in le(arq()).split('\n'):
        p = l.split('\t')
        if len(p) == 4: r[p[0]] = p
    return r
def grava(nome, certo, nota):
    os.makedirs(os.path.dirname(arq()), exist_ok=True); nota = re.sub(r'\s+', ' ', nota)[:300]
    como = certo if isinstance(certo, str) else 'ok' if certo else 'FALHOU'
    with open(arq(), 'a', encoding='utf-8') as f: f.write(f'{nome}\t{como}\t{time.strftime("%d/%m %H:%M")}\t{nota}\n')
    print(f'{como:<6} {nome}: {nota}', flush=True); return certo
def mostra(final=True):
    e = estado(); print(f'versao {versao()}\n'); falta = []
    for nome, quem, so_final, oque in LISTA:
        r = e.get(nome)
        if (not r or r[1] not in ('ok', 'pulada')) and (final or not so_final): falta.append(nome)
        print(f'  {(r[1] if r else "falta"):<7}{nome:<12}{ {"codigo": "sozinho", "mac": "sozinho", "voce": "voce"}[quem] + (", so oficial" if so_final else ""):<20}{oque}' + (f'\n{"":>21}{r[2]}: {r[3]}' if r and (r[1] != 'ok' or quem == 'voce') else ''))
    return falta

# ---- antes de instalar
def codigo():
    lento = {'test_gc6_guard.sh', 'test_xegfx_mux.sh'}; t = sorted(os.path.basename(f) for f in glob.glob(f'{RAIZ}/tools/tests/*.sh'))
    with ThreadPoolExecutor(6) as x:
        app = x.submit(roda, f'cd "{APP}" && bash tests/run.sh', 240)
        r = dict(zip([i for i in t if i not in lento], x.map(lambda i: roda(['bash', 'tools/tests/' + i], 240), [i for i in t if i not in lento])))
        a = app.result()
    r['test_xegfx_mux.sh'] = roda(['bash', 'tools/tests/test_xegfx_mux.sh'], 240)
    ruins = [i for i, v in r.items() if v[1]]
    for i in ruins: print(f'--- {i}\n' + '\n'.join([l for l in r[i][0].split('\n') if l and not l.startswith('ok')][-8:]))
    certo = grava('testes', not ruins, f'{len(r) - len(ruins)} de {len(r)}' + (': ' + ', '.join(ruins) if ruins else ''))
    dif = [d for d in ('Sources', 'tests', 'lang', 'tools', 'README.md', 'build.sh', 'vendor', 'rescue') if roda(['diff', '-rq', '-x', '__pycache__', f'{APP}/{d}', f'{RAIZ}/app/{d}'])[1]]
    certo &= grava('app', not a[1] and not dif, a[0].strip().split('\n')[-1] + (f'; diferente do repositorio: {", ".join(dif)}' if dif else ', copia igual'))
    v = versao(); c = re.search(r'g([0-9a-f]{7,})$', v); soma = roda(f'cd "{PACOTE}" && shasum -a 256 -c SHA256SUMS')
    mudou = roda(['git', 'diff', '--name-only', c[1] if c else v, '--', 'shim', 'xkpi', 'kexts', 'plugin', 'video/src', 'video/vt', 'translator', 'build', 'package'])
    ruim = [x for x, y in (('soma errada', soma[1]), ('feito de codigo nao comitado', 'dirty' in v), (f'commit desconhecido: {v}', mudou[1]), ('o codigo mudou depois do pacote: ' + ', '.join(mudou[0].split()[:4]), not mudou[1] and mudou[0].strip())) if y]
    return certo & grava('pacote', not ruim, '; '.join(ruim) or f'{os.path.basename(os.path.realpath(PACOTE))}, {soma[0].count(": OK")} arquivos conferidos')

# ---- depois de instalar e reiniciar
DESENHOS = [(['out/alinha4'], r'^OK'), (['out/amostras'], r'\b0 com erro'), (['out/stagein-formatos'], None), (['out/half3-stagein'], r'64 de 64'), (['out/indices'], r'ruins 0 de'), (['out/posicao-buffer'], r'total ruins 0 de')] + \
           [(['out/pontos', a, b], r'errados +0 +ok') for a, b in (('ref', '4'), ('sujo', '4'), ('pc', '8'), ('pr', '4'), ('ambos', '16'))]
def desenhos(**amb):
    ruins = []
    for cmd, certo in DESENHOS + ([] if amb else [(['out/mpsgraph-matriz'], 'all right'), (['out/solta-superficie'], 'failed 0'), (['out/pagina-solta', '20'], r'^ok'), (['out/copia-pixel', 'certo'], r'\b22 of 22 '), (['out/dois-processos'], 'errados na tela 0 de')]):
        t, c = roda(cmd, 60, **amb)
        if c or (certo and not re.search(certo, t, re.M)) or (not certo and re.search(r'wrong|bad|fail', t, re.I)): ruins.append(' '.join(cmd)); print(f'--- {ruins[-1]} (saiu com {c})\n' + '\n'.join(t.strip().split('\n')[-4:]))
    return ruins, len(DESENHOS) + (0 if amb else 5)
def video(d):
    sys_v = roda(['git', 'log', '-1', '--format=%h', '--', 'video'])[0].strip() + ('-novo' if roda(['git', 'status', '--porcelain', 'video'])[0].strip() else ''); b = f'{RAIZ}/out/provas/bin-{sys_v}'
    if sys_v.endswith('-novo') or not os.path.exists(b + '/pronto'):
        print('compilando as provas de video (so na primeira vez)...', flush=True); t, c = roda(['bash', 'video/build.sh'], 240, XEVIDEO_OUT=b)
        if c: return False, 'as provas de video nao compilam: ' + t[-160:]
        open(b + '/pronto', 'w').close()
    P = dict(XEVT_PLUGIN='1'); r = []      # XEVT_PLUGIN: o que esta instalado, nao uma copia dentro da prova
    def passo(nome, cmd, certo=None, **amb):
        t, c = roda(cmd, 60, **amb); bom = not c and (not certo or re.search(certo, t)); r.append((nome, bool(bom)))
        if not bom: print(f'--- {nome} (saiu com {c})\n' + '\n'.join(t.strip().split('\n')[-4:]))
    with ThreadPoolExecutor(2) as x:      # os filmes de prova, pelos codificadores da Apple
        list(x.map(lambda c: roda(c, 90), [[b + '/h264ref', 'gen', d + '/a.h264', d + '/a.nv12', '40', '1280', '720'], [b + '/hevcref', 'gen', d + '/b.h265', d + '/b.yuv', '40', '1280', '720', '10bit', f'mov={d}/b.mov']]))
    if not os.path.exists(b + '/h264mov'): roda(['swiftc', '-O', '-o', b + '/h264mov', 'video/tools/h264mov.swift'], 90)
    roda([b + '/h264mov', d + '/a.h264', d + '/a.mov'])
    for n, f in (('abrir H.264', 'a'), ('abrir HEVC 10 bits', 'b')):
        roda([b + '/xevtmovtest', f'{d}/{f}.mov', 'ref', f'{d}/{f}.md5']); passo(n, [b + '/xevtmovtest', f'{d}/{f}.mov', f'{d}/{f}.md5'], r'hardware yes[\s\S]*\b0 different, 0 errors', **P)
    for n, k in (('gravar H.264', 'h264'), ('gravar HEVC', 'hevc')):
        passo(n, [b + '/xevtenctest', k, d + '/a.nv12', '1280', '720', f'{d}/e.{k}', '4000', '40'], r'org\.xegfx[\s\S]*40 in, 40 out', **P); passo(n + ', qualidade', [b + '/encpsnr', k, f'{d}/e.{k}', d + '/a.nv12', '1280', '720'], r'\b0 bad')
    # a chave so nesta prova: no xe-live de fabrica ela vem desligada, e ai quem recusa e o macOS (-12902)
    passo('baixa latencia', ['out/enc-baixa-latencia'], r'H\.264 baixa latencia, exige hardware +erro +0 +codificador org\.xegfx\S+ +quadros 10', XEVT_LOWLAT='1')
    passo('baixa latencia desligada', ['out/enc-baixa-latencia'], r'H\.264 baixa latencia, exige hardware +erro +-12902', XEVT_LOWLAT='0')
    # issue 66: dois videos ao mesmo tempo no mesmo programa, e um que comeca entre duas imagens-chave
    roda([b + '/h264ref', 'gen', d + '/c.h264', d + '/c.nv12', '40', '960', '540'], 90); roda([b + '/h264mov', d + '/c.h264', d + '/c.mov'])
    for n, o in (('dois H.264 juntos', 'c'), ('H.264 e HEVC juntos', 'b')): passo(n, [b + '/xevtpair', 'pair', d + '/a.mov', f'{d}/{o}.mov', '10'], r'hardware yes, 20 sessions, 0 with', **P)
    passo('comeco no meio', [b + '/xevtpair', 'middle', d + '/a.mov', '3', '20'], r'hardware yes, 18 samples, 0 pictures, 18 errors', **P)
    ruins = [n for n, c in r if not c]; return not ruins, f'{len(r) - len(ruins)} de {len(r)}' + (': falhou ' + ', '.join(ruins) if ruins else '')
# o macOS passa o relatorio para Retired minutos depois da queda: as duas pastas contam
RELATOS = tuple(d + s for d in ('/Library/Logs/DiagnosticReports', os.path.expanduser('~/Library/Logs/DiagnosticReports')) for s in ('', '/Retired'))
PROVOCADOS = f'{RAIZ}/out/provas/provocados.tsv'
provocados = lambda: {l.split('\t')[0]: l.split('\t')[-1] for l in le(PROVOCADOS).split('\n') if l}
def caidos(desde):
    """Panicos, e programas que cairam com o nosso driver carregado. As nossas proprias provas (a pasta do repositorio e as temporarias) nao contam."""
    r = []; vistos = set(provocados())
    for d in RELATOS:
        for f in glob.glob(d + '/*.panic') + glob.glob(d + '/*.ips'):
            if os.path.basename(f) in vistos: continue
            vistos.add(os.path.basename(f))
            try:
                if os.path.getmtime(f) < desde: continue
                t = open(f, encoding='utf-8', errors='replace').read()
            except OSError: continue
            p = re.search(r'"procPath"\s*:\s*"([^"]+)"', t); p = p[1].replace('\\/', '/') if p else ''
            if f.endswith('.panic') or 'panicString' in t: r.append('panico ' + os.path.basename(f))
            elif re.search(r'"bug_type"\s*:\s*"309"', t) and re.search(r'NVMTLDriverXe|libvulkan_intel|libnmxvt|libnvmtl_translate', t) and not re.search(r'^/(private/)?(tmp|var/folders)/|/XeGfx-341/|/xegfx-build/', p): r.append(os.path.basename(f))
    return r
def depropos(desde):
    """As quedas de proposito desta versao, para a nota."""
    p = provocados(); n = sorted({os.path.basename(f) for d in RELATOS for f in glob.glob(d + '/*.panic') if os.path.basename(f) in p and os.path.getmtime(f) >= desde})
    return ''.join(f'; de proposito: {x} ({p[x]})' for x in n)
def mac():
    ligou = time.time() - int(re.search(r'sec = (\d+)', roda(['sysctl', '-n', 'kern.boottime'])[0])[1]); ruim = []
    if le(INST) != versao(): ruim.append(f'instalada {le(INST) or "nenhuma"}, pacote {versao()}')
    uso = roda(['kmutil', 'showloaded', '--list-only'])[0]
    for k in sorted(os.listdir(PACOTE + '/kexts')):
        u = uuid(f'{PACOTE}/kexts/{k}/Contents/MacOS/{k[:-5]}')
        if not u or u not in uso: ruim.append(f'{k} em uso nao e o do pacote (falta reiniciar?)')
    for f in ['NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe'] + ['nvmtl-xe/' + x for x in os.listdir(PACOTE + '/nvmtl-xe') if x.endswith('.dylib')]:
        if uuid(f'{PACOTE}/{f}') != uuid(f'{GPU}/{f}'): ruim.append(f'{os.path.basename(f)} instalado nao e o do pacote')
    g = [l.split('\t')[0] for l in roda(['nvram', '-p'])[0].split('\n') if re.match(r'(xegfx-boot|xeintelfb|nvrm-gc6)-starts\t', l) and not l.endswith('%00')]
    if g: ruim.append(f'partida ainda nao confirmada ({", ".join(g)}), o Mac ligou ha {ligou / 60:.0f} min')
    certo = grava('instalado', not ruim, '; '.join(ruim) or f'kexts, plugin e bibliotecas iguais, partida confirmada; {roda(["sw_vers", "-productVersion"])[0].strip()}')
    if [x for x in ruim if 'partida' not in x]: print('PAREI: o resto so vale com esta versao em uso'); return False
    antes = int(roda(['sysctl', '-n', 'debug.xeaccel_iop_fail'])[0] or 0); d = f'{RAIZ}/out/provas/tmp-{HOJE}'; os.makedirs(d)
    ruins, q = desenhos(); certo &= grava('imagem', not ruins, f'{q - len(ruins)} de {q}' + (': falhou ' + ', '.join(ruins) if ruins else ''))
    ruins, q = desenhos(NVMTL_PROCESS_ENV='1', NVMTL_AIRCACHE=d + '/aircache'); novos = sum(len(f) for _, _, f in os.walk(d)); certo &= grava('cache-vazio', not ruins and novos > 20, f'{q - len(ruins)} de {q}, {novos} arquivos refeitos' + (': falhou ' + ', '.join(ruins) if ruins else ''))
    t, c = roda(['out/webgl-pontos', '16'], 40); certo &= grava('webgl', not c and 'contexto vivo' in t, t.strip().split('\n')[-1])
    certo &= grava('video', *video(d)); depois = int(roda(['sysctl', '-n', 'debug.xeaccel_iop_fail'])[0] or 0); x = caidos(os.path.getmtime(INST))
    roda(['/usr/bin/trash', d]); return certo & grava('falhas', not depois and not x, f'envios perdidos {depois}' + (f' ({depois - antes} nestas provas)' if depois else '') + (', ' + ', '.join(x[:5]) if x else ', nada caiu desde a instalacao') + depropos(os.path.getmtime(INST)))

# ---- o que voce faz: o que da para conferir no log e conferido
def dormiu():
    """Segundos dormidos desde a instalacao: de cada 'Entering Sleep' ate acordar."""
    desde = os.path.getmtime(INST); ini = None; r = []
    for l in roda("pmset -g log | grep -aE '(Entering Sleep|Wake from)'", 60)[0].split('\n'):
        if not re.match(r'\d{4}-', l): continue
        t = segundos(l)
        if t < desde: continue
        if 'Entering Sleep' in l: ini = t
        elif ini: r.append(t - ini); ini = None
    return r
def confere(nome):
    if le(INST) != versao(): return f'esta versao nao esta instalada ({le(INST)})', ''
    if nome == 'sono': s = dormiu(); return ('' if s and max(s) >= 60 else 'nao achei nenhum sono de 1 min ou mais desde a instalacao'), f'{len(s)} descidas, a maior de {max(s or [0]) / 60:.0f} min'
    if nome == 'noite': s = sum(dormiu()); return ('' if s >= 4 * 3600 else 'so achei %.1f h de sono desde a instalacao' % (s / 3600)), f'{s / 3600:.1f} h dormindo'
    if nome == 'dia': s = (time.time() - os.path.getmtime(INST) - sum(dormiu())) / 3600; return ('' if s >= 6 else f'so {s:.1f} h acordado desde a instalacao'), f'{s:.1f} h acordado'
    if nome == 'memoria':
        t = roda(['sysctl', '-n', 'debug.xegfx_copies'])[0].strip(); n = dict(re.findall(r'(alone|now|made|back) (-?\d+)', t))
        return ('' if int(n.get('made', 0)) > 0 and n['made'] == n['back'] and int(n['alone']) > 0 else 'nesta partida o driver nao segurou e devolveu a memoria de ninguem: out/copia-viva intel'), t
    if nome == 'energia':
        def taxa(t): m = re.search(r'^\d[\d.]*\t(\d+)', t, re.M); return int(m[1]) if m else 0
        def achados(desta):
            r = {}
            for f in sorted(glob.glob(f'{RAIZ}/out/medir/uso-*.tsv')):
                t = open(f, encoding='utf-8').read(3000); c = os.path.basename(f).split('-')[1]
                if (f'# versao={versao()}\n' in t) == desta and re.search(r'^# minutos=([5-9]|\d\d)', t, re.M): r.setdefault((c, taxa(t)), []).append(f)
            return r
        a, o, n = achados(True), achados(False), []; faltam = [(c, h) for h in TAXAS for c in ('parado', 'janela') if (c, h) not in a]
        if faltam: return 'falta a medida de ' + ', '.join(f'{c} a {h} Hz' for c, h in faltam) + f': python3 g15/medir/medir.py uso parado janela --hz {",".join(map(str, dict.fromkeys(h for _, h in faltam)))}', ''
        for c, h in ((c, h) for h in TAXAS for c in ('parado', 'janela')):
            nome = f'{c} {h} Hz'
            if (c, h) not in o: print(f'{nome}: primeira versao medida, fica de referencia'); n.append(nome + ' de referencia'); continue
            t = roda([sys.executable, 'g15/medir/medir.py', 'compara', o[c, h][-1], a[c, h][-1]])[0]; print(f'{nome}:\n{t}'); w = re.search(r'W do processador.*', t); n.append(nome + ' ' + re.sub(r'\s+', ' ', w[0].split('processador')[1]) if w else nome + ' sem conta')
        sobe = [x for x in n if 'B MAIOR' in x and float(re.search(r'B-A \+(\d+,\d+)', x)[1].replace(',', '.')) > FOLGA]; return (f'gasta mais que a versao anterior (mais de {FOLGA} W)' if sobe else ''), '; '.join(n)
    return '', ''
def main():
    a = [x for x in sys.argv[1:] if x != '--final']; final = '--final' in sys.argv; modo = a[0] if a else ''; nomes = [x[0] for x in LISTA if x[1] == 'voce']
    if not versao(): sys.exit(f'nao achei o pacote em {PACOTE}')
    if modo == 'codigo': sys.exit(not codigo())
    if modo == 'mac': sys.exit(not mac())
    if modo in ('feito', 'falhou'):
        if len(a) < 2 or a[1] not in nomes: sys.exit('qual? ' + ', '.join(nomes))
        nota = ' '.join(a[2:]); ruim, prova = confere(a[1]) if modo == 'feito' else ('', '')
        if ruim: sys.exit(f'nao gravei: {ruim}' + (f' ({prova})' if prova else ''))
        grava(a[1], modo == 'feito', '; '.join(x for x in (nota, prova) if x) or 'dito por quem testou'); return
    if modo == 'dispensa':
        if len(a) < 3 or a[1] not in nomes: sys.exit('qual, e por que? ' + ', '.join(nomes))
        r = estado().get(a[1])
        if r and r[1] == 'FALHOU': sys.exit(f'nao gravei: {a[1]} falhou nesta versao ({r[3]})')
        grava(a[1], 'pulada', ' '.join(a[2:])); return
    if modo == 'provocado':
        if len(a) < 3 or not a[1].endswith('.panic') or not any(os.path.exists(f'{d}/{a[1]}') for d in RELATOS): sys.exit('qual relatorio .panic, e por que? So vale um que exista')
        with open(PROVOCADOS, 'a', encoding='utf-8') as f: f.write(f'{a[1]}\t{time.strftime("%d/%m %H:%M")}\t{re.sub(chr(92) + "s+", " ", " ".join(a[2:]))[:200]}\n')
        print(f'de proposito: {a[1]}'); return
    if modo not in ('', 'pronto'): sys.exit(__doc__)
    falta = mostra(final or not modo); print(f'\n{"versao oficial" if final or not modo else "beta"}: ' + ('PRONTO' if not falta else 'falta ' + ', '.join(falta)))
    if modo: sys.exit(bool(falta))
if __name__ == '__main__': main()
