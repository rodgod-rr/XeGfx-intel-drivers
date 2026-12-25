#!/bin/bash
# Teste do caminho do app com o AMFI ligado, SEMPRE com o Mac iniciado pelo pendrive G15OC (so ele aceita a chave do app):
#   sudo bash g15/assina-teste.sh 1        instala o zip de ensaio assinado com a chave do app e tira o amfi_get_out_of_my_way do pendrive; reiniciar pelo pendrive
#   sudo bash g15/assina-teste.sh 2        confere e repete como atualizacao, em que o app escolhe a chave sozinho; reiniciar pelo pendrive
#   sudo bash g15/assina-teste.sh voltar   poe de novo a assinatura do G15; so depois disso o Mac pode iniciar pelo SSD
#   bash g15/assina-teste.sh rtx           no boot seguinte pelo pendrive: como ficam os kexts da RTX sem as opcoes dela
#   bash g15/assina-teste.sh estado
{
set -u; R=$(cd "$(dirname "$0")/.." && pwd); XB=$(cd "$R/../xegfx-build" && pwd); Z=${ZIP:-$XB/release/XeGfx-0.3.0-rc1.zip}; V=${PENDRIVE:-/Volumes/G15OC}; GB=/Library/GPUBundles
X="$R/../XeGfx-Setup/build/XeGfx Setup.app/Contents/MacOS/XeGfxSetup"; H="/Library/Application Support/XeGfx Setup Signing"; L=$XB/out/assina-teste.txt
diz() { echo "$(date +%H:%M:%S) $*" | tee -a "$L"; }; para() { diz "PAROU: $*"; exit 1; }
eu() { sudo -u "${SUDO_USER:?rode com sudo}" "$@"; }
quem() { codesign -dv --verbose=2 "$1" 2>&1 | sed -n 's/^Authority=//p' | head -1; }
itens() { ls -d /Library/Extensions/XeGfx*.kext $GB/NVMTLDriverXe.bundle $GB/nvmtl-xe/*.dylib; }
amfi() { sysctl -n kern.bootargs | tr ' ' '\n' | grep '^amfi' || echo "AMFI ligado"; }
confere() { local i q n=0; while IFS= read -r i; do q=$(quem "$i"); case "$q" in "$1"*) codesign --verify --strict "$i" 2>/dev/null || { diz "assinatura invalida: $i"; n=1; };; *) diz "$i assinado por '${q:-ninguem}'"; n=1;; esac; done < <(itens); return $n; }
estado() { diz "boot: $(amfi) | $("$X" --key) | $(cat /Library/XeGfx-G15/VERSAO) | Metal: $(${SUDO_USER:+sudo -u $SUDO_USER} "$X" --metal-test 2>&1 | tail -1)"; }
instala() { local t; t=$(mktemp -d /private/var/root/assina.XXXXXX) || exit 1; "$X" --install-script "$Z" "$@" > "$t/i.sh" || { cat "$t/i.sh"; para "o app nao escolheu a assinatura"; }; head -1 "$t/i.sh" | tee -a "$L"
  /bin/bash "$t/i.sh" 2>&1 | tee -a "$L" | tail -6; [ "${PIPESTATUS[0]}" = 0 ] || para "a instalacao falhou; o que havia antes continua, ou rode voltar"; confere "XeGfx Setup " || para "nem tudo ficou com a chave do app: rode voltar"; diz "tudo assinado com a chave do app"; }
simples() { local c="$V/EFI/OC/config.plist"; [ -f "$c" ] || { diz "sem o pendrive: o ultimo teste fica para depois"; return 0; }   # NVRM e NVRMFB do mux como em quem nao usa o mux
  eu /usr/bin/python3 -I - "$c" <<'P' | tee -a "$L"
import plistlib,sys,os
p=sys.argv[1]; raw=open(p,'rb').read(); g='7C436110-AB2A-4BBB-A880-FE41995C9F82'; b=plistlib.loads(raw)['NVRAM']['Add'][g]['boot-args']
fora=('nvrmdynpm=','nvregdwords=','nvrmnvpcf=','nvrmmux=','nvrmacpibl=','nvfbmuxpanel=','nvfbstandby=','-g15fan-rtxpm-corte'); n=' '.join(a for a in b.split() if not a.startswith(fora))
if n==b: print('pendrive: ja estava sem as opcoes da RTX'); sys.exit()
e=b.encode(); assert raw.count(e)==1; q=raw.replace(e,n.encode()); assert plistlib.loads(q)['NVRAM']['Add'][g]['boot-args']==n
open(p+'.antes-rtx','wb').write(raw); open(p+'.novo','wb').write(q); os.replace(p+'.novo',p); print('pendrive: sem as opcoes da RTX; copia em config.plist.antes-rtx')
P
}
rtx() { diz "opcoes da RTX neste boot: $(sysctl -n kern.bootargs | tr ' ' '\n' | grep -E '^(nvrm|nvreg|nvfb|nvaccel)' | tr '\n' ' ')"; for k in NVRM NVRMFB; do diz "$k $(dwarfdump --uuid "/Library/Extensions/$k.kext/Contents/MacOS/$k" | cut -d' ' -f2) carregado: $(kmutil showloaded --list-only 2>/dev/null | grep -c "[.]$k ")"; done
  diz "RTX: $(system_profiler SPDisplaysDataType 2>/dev/null | grep -E 'Chipset Model|Metal' | tr -s ' ' | tr '\n' ';') sono: $(ioreg -r -k NVRMGC6 -d1 -w0 | grep -oE '"NVRMGC6" = [A-Za-z]+')"; }
case "${1:-}" in estado) estado; exit;; rtx) estado; rtx; exit;; esac
[ "$(id -u)" = 0 ] || { sed -n 2,7p "$0"; exit 1; }
case "${1:-}" in 1|2) "$X" --key | grep -q '^key: accepted' || para "este boot nao aceita a chave do app: inicie pelo pendrive G15OC"; [ -f "$Z" ] || para "falta $Z";; esac
case "${1:-}" in
  1) [ -f "$V/EFI/OC/config.plist" ] || para "conecte o pendrive"; estado; instala --signer "$H/sign.sh"
     eu "$X" --efi undo "$V" && eu "$X" --efi apply "$V" --anchor --rescue | tee -a "$L"
     plutil -convert xml1 -o - "$V/EFI/OC/config.plist" | grep -q 'amfi_get_out' && para "o app nao tirou o argumento do pendrive: $("$X" --key)"
     sync; diz "PRONTO. Reinicie PELO PENDRIVE e rode: sudo bash g15/assina-teste.sh 2";;
  2) [ "$(amfi)" = "AMFI ligado" ] || para "este boot ainda tem $(amfi)"; estado; confere "XeGfx Setup " || para "o driver nao esta com a chave do app"
     instala; sync; diz "PRONTO. Reinicie PELO PENDRIVE; se a tela vier normal, rode: sudo bash g15/assina-teste.sh voltar";;
  voltar) estado; bash "$R/g15/instalar.sh" instalar 2>&1 | tee -a "$L" | tail -4; confere "G15 Hackintosh" || para "ainda ha itens sem a assinatura do G15: NAO inicie pelo SSD"; simples; sync
     diz "PRONTO. O SSD ja pode iniciar. Ultimo teste, opcional: reinicie PELO PENDRIVE mais uma vez (a RTX fica sem as opcoes dela), rode: bash g15/assina-teste.sh rtx ; depois volte ao SSD.";;
  *) sed -n 2,7p "$0"; exit 1;;
esac; exit
}
