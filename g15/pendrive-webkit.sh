#!/bin/bash
# XeGfxWebKit (kexts/XeGfxWebKit, plugin Lilu opcional) SO no pendrive de teste G15XEGFX. Nunca no G15OC nem na EFI do
# disco. Deixa o processo de GPU do Safari (com.apple.WebKit.GPU) mapear o NVMTLDriverXe e as libs de nvmtl-xe, que o
# sandbox dele recusa (deny file-map-executable). Entra pelo OpenCore (Kernel.Add, no fim, depois do Lilu): o Sandbox.kext
# carrega antes de /Library/Extensions. Copia o config.plist em EFI/G15/webkit-antes/ na 1a vez.
# Depois do boot: ioreg -l -d1 -w0 | grep XeGfxWebKit   e   log show --last 10m --predicate 'eventMessage CONTAINS "xwk"'
# Desligar sem tirar: boot-arg -xegfxwebkitoff (sudo bash g15/pendrive.sh arg ...).
# Uso:
#   sudo bash g15/pendrive-webkit.sh instalar   poe ou atualiza o kext e a entrada (compile antes: bash build/build_xegfxwebkit.sh)
#   sudo bash g15/pendrive-webkit.sh voltar     tira o kext e a entrada (o resto do config fica)
#   sudo bash g15/pendrive-webkit.sh estado
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
R=$(cd "$(dirname "$0")/.." && pwd); NOME=G15XEGFX; K=${XWK_KEXT:-$R/out/XeGfxWebKit.kext}; BIN=Contents/MacOS/XeGfxWebKit
campo() { diskutil info "$1" 2>/dev/null | awk -v c="$2:" '{l=$0; sub(/^ +/,"",l); if (index(l,c)==1) {v=substr(l,length(c)+1); gsub(/^ +| +$/,"",v); print v; exit}}'; }
[ "$(id -u)" = 0 ] || { sed -n 2,12p "$0"; echo "rode com sudo"; exit 1; }
PD=$(diskutil list external physical | awk -v n="$NOME" '$0 ~ " "n" " {print $NF; exit}')
[ -n "$PD" ] || { echo "pendrive $NOME nao conectado"; exit 1; }
diskutil mount "$PD" >/dev/null; M=$(campo "$PD" "Mount Point")
[ -n "$M" ] && [ -f "$M/EFI/OC/config.plist" ] || { echo "nao achei $NOME/EFI/OC/config.plist"; exit 1; }
[ "$(campo "$PD" "Volume Name")" = "$NOME" ] || { echo "o volume nao e o $NOME: nao mexo"; exit 1; }
C=$M/EFI/OC/config.plist; D=$M/EFI/OC/Kexts/XeGfxWebKit.kext; B=$M/EFI/G15/webkit-antes
entrada() { /usr/bin/python3 -I - "$C" "$1" <<'PY'
import plistlib, sys
p, acao = sys.argv[1], sys.argv[2]
c = plistlib.load(open(p, 'rb')); a = c['Kernel']['Add']
tem = [k for k in a if k.get('BundlePath') == 'XeGfxWebKit.kext']
lilu = [i for i, k in enumerate(a) if k.get('BundlePath') == 'Lilu.kext' and k.get('Enabled')]
if acao == 'por' and not lilu:
    print('sem Lilu ativo no Kernel.Add: nao ponho'); sys.exit(1)
if acao == 'tirar' and tem:
    c['Kernel']['Add'] = [k for k in a if k.get('BundlePath') != 'XeGfxWebKit.kext']
    plistlib.dump(c, open(p, 'wb')); plistlib.load(open(p, 'rb')); print('entrada tirada'); sys.exit(0)
if acao == 'por' and not tem:
    a.append({'Arch': 'x86_64', 'BundlePath': 'XeGfxWebKit.kext',
              'Comment': 'XeGfxWebKit: Safari (WebKit.GPU) mapeia o plugin Metal do XeGfx', 'Enabled': True,
              'ExecutablePath': 'Contents/MacOS/XeGfxWebKit', 'MaxKernel': '', 'MinKernel': '',
              'PlistPath': 'Contents/Info.plist'})
    plistlib.dump(c, open(p, 'wb')); plistlib.load(open(p, 'rb'))
print('entrada no config:', 'sim' if tem or acao == 'por' else 'nao')
PY
}
estado() { echo "  XeGfxWebKit no $NOME: $(md5 -q "$D/$BIN" 2>/dev/null | cut -c1-8 || echo nenhum)  (compilado: $(md5 -q "$K/$BIN" 2>/dev/null | cut -c1-8))"; entrada ver; }
case "${1:-}" in
  instalar)
    [ -f "$K/$BIN" ] || { echo "falta $K (compile: bash build/build_xegfxwebkit.sh)"; exit 1; }
    if [ ! -f "$B/config.plist" ]; then mkdir -p "$B" && cp "$C" "$B/config.plist" || exit 1; fi
    rm -rf "$D" && cp -R "$K" "$M/EFI/OC/Kexts/" || exit 1
    entrada por || { cp "$B/config.plist" "$C"; rm -rf "$D"; echo "falhou: devolvido"; exit 1; }
    sync; echo "instalado:"; estado; echo "Reinicie pelo pendrive.";;
  voltar)   # so a entrada sai; o resto do config (boot-args etc.) fica como esta. Copia antiga em $B.
    entrada tirar && rm -rf "$D" || exit 1
    sync; echo "tirado:"; estado;;
  estado) estado;;
  *) sed -n 2,12p "$0";;
esac
