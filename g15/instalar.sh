#!/bin/bash
# XeGfx no G15 5530, driver da UHD. Os kexts casam apenas com o device-id falso (ffff) que a EFI do XeGfx poe na UHD, no SSD
# (uso diario desde 21/12/2026) ou num pendrive de teste; numa EFI sem o id falso nada do XeGfx e carregado.
#   bash g15/instalar.sh estado             (sem sudo)
#   sudo bash g15/instalar.sh ensaio        monta a colecao nova numa pasta temporaria; nao troca nada
#   sudo bash g15/instalar.sh instalar      backup, copia, assina (com ASSINA=<script>, ou ad hoc se nao houver) e refaz a colecao auxiliar
#   sudo bash g15/instalar.sh plugin        so troca o plugin Metal e as bibliotecas (nao mexe nos kexts); vale em qualquer boot
#   sudo bash g15/instalar.sh mux           BETA: troca os kexts NVRM e NVRMFB do NullMoth 3.3 a 3.4.1 pelos que acendem a tela do notebook pelo mux
#   sudo bash g15/instalar.sh mux-voltar    repoe os kexts do NullMoth que estavam antes
#   sudo bash g15/instalar.sh voltar        tira tudo e repoe o que havia antes do XeGfx (com a EFI do XeGfx, a UHD fica sem aceleracao)
#   sudo PACOTE=<pasta de um pacote anterior> bash g15/instalar.sh instalar   volta so a versao
# No Recovery (se o Mac nao subir):
#   bash "/Volumes/<disco de dados>/Library/XeGfx-G15/instalar.sh" voltar "/Volumes/<disco de dados>"
# Nada e apagado: o que sai vai para /Library/XeGfx-G15/retirados.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
A=$(cd "$(dirname "$0")" && pwd); ACAO=${1:-}; RAIZ=${2:-}; RAIZ=${RAIZ%/}
[ -f "$A/SHA256SUMS" ] && PACOTE=${PACOTE:-$A}   # rodando de dentro do zip de lancamento
PACOTE=${PACOTE:-$(cd "$A/../../xegfx-build/pacote" 2>/dev/null && pwd -P)}
ASSINA=${ASSINA:-$(cd "$A/../../../tools" 2>/dev/null && pwd)/macos-amfi-assina.sh}
EXT=$RAIZ/Library/Extensions; GB=$RAIZ/Library/GPUBundles; BASE=$RAIZ/Library/XeGfx-G15; BK=$BASE/backup
KC=$RAIZ/Library/KernelCollections/AuxiliaryKernelExtensions.kc; LD=$RAIZ/Library/LaunchDaemons/g15.xegfx.plist
KB=/System/Library/KernelCollections/BootKernelExtensions.kc; KS=/System/Library/KernelCollections/SystemKernelExtensions.kc
KER=/System/Library/Kernels/kernel; KARG=(--allow-missing-kdk); [ -f "$KER" ] && KARG+=(--kernel "$KER")
KX="XeGfx XeGfxAccel XeGfxIntelFB XeGfxAGDC"; VELHOS="NMXGPU NMXAccel"   # o porte de 08/12, que disputa a mesma classe
LOG=/private/tmp/g15-xegfx-kmutil.log; FORA=$BASE/retirados/$(date +%Y%m%d-%H%M%S)

raiz() { [ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }; }
# numa mesma execucao a mesma peca pode sair duas vezes (instalar que falha e desfaz): a segunda ganha outro nome
tira() { local i d n; for i in "$@"; do [ -e "$i" ] || continue; d=$FORA/$(basename "$i"); n=1; while [ -e "$d" ]; do n=$((n + 1)); d=$FORA/$(basename "$i").$n; done
  mkdir -p "$FORA" && mv "$i" "$d" || { echo "nao consegui tirar $i"; return 1; }; done; }
lista() { kmutil inspect -a x86_64 -A "$1" 2>/dev/null | awk -F'\t' '$1 ~ /^[A-Za-z]+\.[A-Za-z0-9.-]+$/ {print $1}' | sort -u; }
# kexts da colecao em uso que moram fora de /Library/Extensions (ex.: RemoteVirtualInterface.kext, da Apple, em /Library/Apple): o kmutil
# so le a pasta que recebe, entao estes vao um a um (issue 5)
de_fora() { kmutil inspect -a x86_64 -A "$KC" 2>/dev/null | awk -F'\t' -v e="$EXT/" '$1 ~ /^[A-Za-z]+\.[A-Za-z0-9.-]+$/ && $3 ~ /^\// && index($3, e) != 1 {print $3}' | sort -u; }
# $1 = pasta de kexts, $2 = com|sem, $3 = arquivo novo. Confere contra a colecao em uso: nada do dia a dia pode sumir.
monta() {
  rm -f "$3"; local fora=() k
  while IFS= read -r k; do [ -d "$k" ] && fora+=(--bundle-path "$k"); done < <(de_fora)
  kmutil create -n aux --volume-root / "${KARG[@]}" -B "$KB" -S "$KS" --repository "$1" "${fora[@]}" -A "$3" -z >"$LOG" 2>&1 \
    || { tail -15 "$LOG"; echo "kmutil falhou"; return 1; }
  local nova velha b; nova=$(lista "$3"); velha=$(lista "$KC")
  [ -n "$nova" ] && [ -n "$velha" ] || { echo "nao consegui ler as colecoes"; return 1; }
  for b in $velha; do case $b in org.watchthelight.*|com.nullmoth.NMXGPU|com.nullmoth.NMXAccel) continue;; esac
    echo "$nova" | grep -qx "$b" || { echo "FALTA na colecao nova: $b"; return 1; }; done
  for b in $KX; do
    if echo "$nova" | grep -qx "org.watchthelight.$b"; then [ "$2" = com ] || { echo "$b ainda na colecao"; return 1; }
    else [ "$2" = sem ] || { echo "FALTA na colecao nova: $b (log $LOG)"; return 1; }; fi; done
  echo "colecao nova conferida: $(echo "$nova" | wc -l | tr -d ' ') kexts, os do dia a dia continuam"
}
confere_pacote() {
  [ -n "$PACOTE" ] && [ -f "$PACOTE/SHA256SUMS" ] || { echo "falta o pacote (bash g15/empacotar.sh)"; exit 1; }
  ( cd "$PACOTE" && shasum -a 256 -c SHA256SUMS --quiet ) || { echo "pacote alterado: rode g15/empacotar.sh de novo"; exit 1; }
}
# Um certificado proprio aceito pelo AMFI e coisa de cada maquina; sem ele, so quem pediu instala com assinatura ad hoc
confere_assina() {
  [ -f "$ASSINA" ] || [ "${ADHOC:-}" = 1 ] || { echo "sem script de assinatura ($ASSINA). Com AMFI ligado o plugin ad hoc nao carrega e a tela pode ficar preta."
    echo "Se o AMFI desta maquina aceita assinatura ad hoc, rode com ADHOC=1."; exit 1; }
}
estado() {
  local k; for k in $KX $VELHOS; do printf '%-14s %s\n' "$k" "$([ -d "$EXT/$k.kext" ] && codesign -dv --verbose=2 "$EXT/$k.kext" 2>&1 | grep -m1 -oE 'Authority=.*|adhoc|not signed at all' || echo ausente)"; done
  printf 'plugin         %s\n' "$([ -d "$GB/NVMTLDriverXe.bundle" ] && echo instalado || echo ausente)"
  printf 'na colecao     %s\n' "$(lista "$KC" | grep watchthelight | tr '\n' ' ')"
  printf 'carregados     %s\n' "$(kmutil showloaded 2>/dev/null | grep -oE 'org.watchthelight[A-Za-z.]*' | tr '\n' ' ')"
  printf 'backup         %s\n' "$([ -d "$BK" ] && ls "$BK" | tr '\n' ' ' || echo nao)"
}
voltar() {
  [ -f "$BK/AuxiliaryKernelExtensions.kc" ] || { echo "sem backup em $BK: nada a desfazer"; exit 1; }
  local k; for k in $KX; do tira "$EXT/$k.kext"; done
  tira "$GB/NVMTLDriverXe.bundle" "$GB/nvmtl-xe" "$GB/nvmtl-xe-allow.txt" "$LD" "$BASE/VERSAO"
  for k in $VELHOS; do [ -d "$BK/$k.kext" ] && [ ! -d "$EXT/$k.kext" ] && ditto "$BK/$k.kext" "$EXT/$k.kext"; done
  # no sistema rodando, refaz (kexts do dia a dia podem ter mudado desde o backup); no Recovery, repoe a copia
  if [ -z "$RAIZ" ] && monta "$EXT" sem "$KC.g15-new"; then mv -f "$KC.g15-new" "$KC"; echo "colecao refeita sem o XeGfx"
  else cp -p "$BK/AuxiliaryKernelExtensions.kc" "$KC.g15-new" && mv -f "$KC.g15-new" "$KC" && echo "colecao do backup reposta" || { echo "ERRO ao repor a colecao"; exit 1; }; fi
  mkdir -p "$FORA"; mv "$BK" "$FORA/backup-usado"; sync
  [ -z "$RAIZ" ] && { nvram -d xegfx-boot-starts; nvram -d 7C436110-AB2A-4BBB-A880-FE41995C9F82:xeintelfb-starts; } 2>/dev/null
  echo "pronto: reinicie. Com a EFI do XeGfx a UHD fica sem aceleracao; reinstale um pacote ou use uma EFI sem o id falso"
}
# Le o "nvram -p" e recebe os segundos ligado. Um boot sozinho no contador, com menos de 5 min, e o de agora, que ainda vai ser confirmado.
aviso_boots() { awk -v up="$1" '($1=="xegfx-boot-starts" || $1=="xeintelfb-starts") && $2!="%00" && $2!="%80" {l=l " -d " $1; if ($2!="%01") v=1}
  END { if (l=="") exit; if (!v && up<300) print "Este boot ainda nao foi confirmado: espere ate 5 minutos ligado antes de reiniciar."
        else print "AVISO: ha boots contados como travados; sem isto o proximo pode subir sem Metal:\n  sudo nvram" l }'; }
# BETA, mux: so o binario dos dois kexts do NullMoth muda; o Info.plist, o NVAccel, o NVRMAGDC e o plugin oficiais ficam.
NK="NVRM NVRMFB"; NG=$BASE/nullmoth-antes; NMV=$RAIZ/Library/NullMoth/driver-version
uuid() { otool -l "$1" 2>/dev/null | awk '/^ *uuid /{print $2; exit}'; }   # nao muda ao assinar
mux_nosso() { local k; for k in $NK; do [ -n "$(uuid "$EXT/$k.kext/Contents/MacOS/$k")" ] && [ "$(uuid "$EXT/$k.kext/Contents/MacOS/$k")" = "$(uuid "$N/$k")" ] || return 1; done; }
mux_repoe() { local k; for k in $NK; do rm -rf "$EXT/$k.kext.novo"; ditto "$NG/$k.kext" "$EXT/$k.kext.novo" && tira "$EXT/$k.kext" && mv "$EXT/$k.kext.novo" "$EXT/$k.kext" || return 1; done; }
mux() {
  local k v; N=$PACOTE/nullmoth-mux; [ -d "$N" ] || { echo "este pacote nao traz os kexts do mux"; exit 1; }
  [ -d "$EXT/XeGfx.kext" ] || { echo "o XeGfx nao esta instalado: use instalar antes"; exit 1; }
  for k in $NK NVAccel; do [ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$EXT/$k.kext/Contents/Info.plist" 2>/dev/null)" = "com.nullmoth.$k" ] \
    || { echo "falta o $k do NullMoth: instale antes o NullMoth 3.4.1. Nada foi trocado."; exit 1; }; done
  v=$(cat "$NMV" 2>/dev/null); case "$v" in 3.3|3.4|3.4.1) ;; *) echo "o NullMoth instalado e '${v:-desconhecido}'; estes kexts sao para o 3.3, 3.4 e 3.4.1. Nada foi trocado."; exit 1;; esac
  mux_nosso && { echo "os kexts do mux ja estao instalados"; return 0; }
  # a copia e sempre do que esta instalado agora; uma copia de antes (NullMoth atualizado depois) vai para retirados
  rm -rf "$NG.novo"; mkdir -p "$NG.novo"
  for k in $NK; do ditto "$EXT/$k.kext" "$NG.novo/$k.kext" && diff -r "$EXT/$k.kext" "$NG.novo/$k.kext" >/dev/null || { echo "copia do $k falhou. Nada foi trocado."; exit 1; }; done
  cp -p "$KC" "$NG.novo/" && cmp -s "$KC" "$NG.novo/$(basename "$KC")" || { echo "copia da colecao falhou. Nada foi trocado."; exit 1; }
  tira "$NG" && mv "$NG.novo" "$NG" || { echo "nao guardei a copia. Nada foi trocado."; exit 1; }
  for k in $NK; do rm -rf "$EXT/$k.kext.novo"; ditto "$EXT/$k.kext" "$EXT/$k.kext.novo" && cp "$N/$k" "$EXT/$k.kext.novo/Contents/MacOS/$k" && chmod 755 "$EXT/$k.kext.novo/Contents/MacOS/$k" \
    || { rm -rf "$EXT/NVRM.kext.novo" "$EXT/NVRMFB.kext.novo"; echo "preparo do $k falhou. Nada foi trocado."; exit 1; }; done
  for k in $NK; do tira "$EXT/$k.kext" && mv "$EXT/$k.kext.novo" "$EXT/$k.kext" || { mux_desfaz "troca do $k"; exit 1; }; done
  assina_itens "$EXT/NVRM.kext" "$EXT/NVRMFB.kext" || { mux_desfaz "assinatura"; exit 1; }
  monta "$EXT" com "$KC.g15-new" && mv -f "$KC.g15-new" "$KC" || { mux_desfaz "colecao"; exit 1; }
  sync; echo "Kexts do mux instalados (BETA). Para ligar: boot-args xegfxmux=1 nvfbmuxpanel=1 nvrmmux=1 nvrmacpibl=1 (antes num pendrive). Reinicie; depois: sudo $BASE/xegfx-mux nvidia"
  echo "Voltar: sudo bash $BASE/instalar.sh mux-voltar (se o Mac nao subir, use antes o boot-arg -nvoff)"
}
mux_desfaz() { echo "$1: desfazendo"; mux_repoe && tira "$NG" && echo "ficaram os kexts do NullMoth de antes; a colecao em uso nao foi trocada" || echo "NAO consegui repor: rode mux-voltar antes de reiniciar"; }
mux_voltar() {
  [ -d "$NG/NVRM.kext" ] && [ -d "$NG/NVRMFB.kext" ] || { echo "sem copia em $NG: nada a desfazer"; exit 1; }
  mux_repoe || { echo "ERRO ao repor os kexts; a copia continua em $NG"; exit 1; }
  if [ -z "$RAIZ" ] && monta "$EXT" com "$KC.g15-new"; then mv -f "$KC.g15-new" "$KC"; tira "$NG"; echo "NullMoth de antes reposto. Reinicie."
  else cp -p "$NG/$(basename "$KC")" "$KC.g15-new" && mv -f "$KC.g15-new" "$KC" || { echo "ERRO ao repor a colecao; a copia continua em $NG"; exit 1; }
    echo "NullMoth de antes e a colecao da copia repostos. Se outro kext (XeGfx) foi atualizado depois dela, reinstale-o. A copia continua em $NG."; fi; sync
}
assina_itens() {
  for i in "$@"; do xattr -cr "$i"; chown -R root:wheel "$i"; chmod -R go-w,a+rX "$i"; done
  if [ -f "$ASSINA" ]; then bash "$ASSINA" "$@"; else codesign -f -s - "$@" 2>/dev/null || { echo "codesign falhou"; return 1; }; fi
}
poe_userland() {
  local vivo=; [ -f "$GB/nvmtl-xe/xe-live" ] && vivo=$(cat "$GB/nvmtl-xe/xe-live"); local vd=; [ -f "$GB/nvmtl-xe/video-direct" ] && vd=1; local ml=; [ -f "$GB/nvmtl-xe/ml-on-intel" ] && ml=1   # as chaves ligadas continuam depois de atualizar
  tira "$GB/NVMTLDriverXe.bundle" "$GB/nvmtl-xe" || return 1
  ditto "$PACOTE/NVMTLDriverXe.bundle" "$GB/NVMTLDriverXe.bundle" && ditto "$PACOTE/nvmtl-xe" "$GB/nvmtl-xe" || return 1
  echo '!*' > "$GB/nvmtl-xe-allow.txt"; chmod 644 "$GB/nvmtl-xe-allow.txt"
  chown -R root:wheel "$GB/nvmtl-xe"; chmod -R go-w,a+rX "$GB/nvmtl-xe"
  [ -z "$vivo" ] || { echo "$vivo" > "$GB/nvmtl-xe/xe-live" && chmod 644 "$GB/nvmtl-xe/xe-live" && echo "xe-live mantido: $vivo"; }
  [ -z "$vd" ] || { : > "$GB/nvmtl-xe/video-direct" && chmod 644 "$GB/nvmtl-xe/video-direct" && echo "video-direct mantido"; }
  [ -z "$ml" ] || { : > "$GB/nvmtl-xe/ml-on-intel" && chmod 644 "$GB/nvmtl-xe/ml-on-intel" && echo "ml-on-intel mantido"; }
  assina_itens "$GB/NVMTLDriverXe.bundle" "$GB"/nvmtl-xe/*.dylib || return 1
  mkdir -p "$GB/nvmtl-xe/aircache" "$GB/nvmtl-xe/spvcache"; chown _windowserver:wheel "$GB/nvmtl-xe/aircache" "$GB/nvmtl-xe/spvcache"
  install -m 755 -o root -g wheel "$A/instalar.sh" "$A/guarda.sh" "$PACOTE/xgprobe" "$PACOTE/mtlprobe" "$PACOTE/mtlbench" "$BASE/"
  local mux=$A/xegfx-mux; [ -f "$mux" ] || mux=$A/../tools/xegfx-mux   # no zip, ou no repositorio
  [ ! -f "$mux" ] || [ "$mux" -ef "$BASE/xegfx-mux" ] || install -m 755 -o root -g wheel "$mux" "$BASE/"   # beta: so faz algo com xegfxmux=1
  [ ! -f "$PACOTE/VERSAO" ] || install -m 644 -o root -g wheel "$PACOTE/VERSAO" "$BASE/VERSAO"   # o XeGfx Setup le daqui a versao instalada
}
case "$ACAO" in
  estado) estado;;
  ensaio)
    raiz; confere_pacote; T=$(mktemp -d /private/tmp/xegfx-ensaio.XXXXXX) && mkdir "$T/ext" || exit 1
    for k in "$EXT"/*.kext; do n=$(basename "$k" .kext); case " $VELHOS $KX " in *" $n "*) ;; *) ditto "$k" "$T/ext/$n.kext";; esac; done
    for k in $KX; do ditto "$PACOTE/kexts/$k.kext" "$T/ext/$k.kext"; done
    chown -R root:wheel "$T/ext"; chmod -R go-w,a+rX "$T/ext"
    monta "$T/ext" com "$T/aux.kc" && echo "ensaio ok: nada foi instalado (copia em $T, some no proximo boot)";;
  instalar)
    raiz; [ -z "$RAIZ" ] || { echo "instalar so no sistema rodando"; exit 1; }
    confere_pacote; confere_assina
    NOPD=; case "$(sysctl -n kern.bootargs)" in *-g15xegfx*|*-xegfxteste*) NOPD=1;; esac
    if [ -n "$NOPD" ]; then
      echo "atualizando o XeGfx em uso: a versao nova entra no proximo boot"
    fi
    mkdir -p "$BASE"
    if [ ! -f "$BK/AuxiliaryKernelExtensions.kc" ]; then
      tira "$BK" "$BK.novo"; mkdir -p "$BK.novo"
      cp -p "$KC" "$BK.novo/" && cmp -s "$KC" "$BK.novo/AuxiliaryKernelExtensions.kc" || { echo "backup falhou"; exit 1; }
      for k in $VELHOS; do [ ! -d "$EXT/$k.kext" ] || ditto "$EXT/$k.kext" "$BK.novo/$k.kext" || { echo "backup do $k falhou"; exit 1; }; done
      mv "$BK.novo" "$BK"
    fi
    install -m 755 -o root -g wheel "$A/instalar.sh" "$BASE/" || exit 1   # o voltar, antes de mexer em algo
    falha() { echo "$1: desfazendo"; voltar; exit 1; }
    for k in $VELHOS $KX; do tira "$EXT/$k.kext" || falha "retirada do $k"; done
    for k in $KX; do ditto "$PACOTE/kexts/$k.kext" "$EXT/$k.kext" || falha "copia do $k"; done
    itens=(); for k in $KX; do itens+=("$EXT/$k.kext"); done
    assina_itens "${itens[@]}" || falha "assinatura dos kexts"
    poe_userland || falha "plugin"
    install -m 644 -o root -g wheel "$A/g15.xegfx.plist" "$LD" || falha "servico"
    monta "$EXT" com "$KC.g15-new" || falha "colecao"
    mv -f "$KC.g15-new" "$KC" || falha "troca da colecao"; sync; estado
    [ -z "$RAIZ" ] && nvram -p 2>/dev/null | aviso_boots $(( $(date +%s) - $(sysctl -n kern.boottime | sed "s/.*{ sec = \([0-9]*\).*/\1/") ))
    if [ -n "$NOPD" ]; then echo; echo "Instalado. Reinicie para usar a versao nova."
    else echo; echo "Instalado e desligado: so entra com a EFI do XeGfx. Reinicie com a EFI de agora e confira o uso normal antes de testar."; fi;;
  plugin)
    raiz; confere_pacote; confere_assina
    [ -d "$EXT/XeGfx.kext" ] || { echo "o XeGfx nao esta instalado: use instalar"; exit 1; }
    poe_userland || { echo "falhou: rode de novo ou use voltar"; exit 1; }
    sync; echo "plugin trocado: $(cat "$PACOTE/VERSAO")";;
  mux) raiz; [ -z "$RAIZ" ] || { echo "mux so no sistema rodando"; exit 1; }; confere_pacote; confere_assina; mux;;
  mux-voltar) raiz; mux_voltar;;
  voltar) raiz; voltar; [ -n "$RAIZ" ] || estado;;
  *) sed -n 2,14p "$0"; exit 1;;
esac
