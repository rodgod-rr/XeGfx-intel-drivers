#!/bin/bash
# Pendrive de teste do XeGfx (G15XEGFX). Nunca mexe no G15OC (socorro) nem na EFI do disco, que so e lida.
#   sudo bash g15/pendrive.sh formatar diskN     so aceita pendrive USB vazio (sem particao); FAT32, nome G15XEGFX
#   sudo bash g15/pendrive.sh preparar           copia a EFI do disco e adapta; comeca no modo manual
#   sudo bash g15/pendrive.sh manual|nativo      manual: estagios a mao | nativo: area de trabalho no XeGfx (xegfxboot=1)
#   sudo bash g15/pendrive.sh rtx-corta|rtx-normal   RTX sem energia desde o boot (para medir consumo) | como antes
#   sudo bash g15/pendrive.sh nvidia|sem-nvidia      RTX como 2a GPU Metal (NullMoth, Intel compoe) | volta ao -nvoff
#   sudo bash g15/pendrive.sh arg X=1 | sem-arg X | ver
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
NOME=G15XEGFX; UUID=${EFIUUID:-CFD11AC9-931E-4F31-89E8-37CD6D11AF6B}; A=$(cd "$(dirname "$0")" && pwd)
campo() { diskutil info "$1" 2>/dev/null | awk -v c="$2:" '{l=$0; sub(/^ +/,"",l); if (index(l,c)==1) {v=substr(l,length(c)+1); gsub(/^ +| +$/,"",v); print v; exit}}'; }
vazio() { [ "$(campo "$1" Protocol)" = USB ] && [ "$(campo "$1" Whole)" = Yes ] && [ "$(campo "$1" 'Content (IOContent)')" = None ] && [ "$(diskutil list "$1" | grep -cE '^ +[1-9][0-9]*:')" = 0 ]; }
monta() { diskutil mount "$1" >/dev/null && campo "$1" "Mount Point"; }
acha() { PD=$(diskutil list external physical | awk -v n="$NOME" '$0 ~ " "n" " {print $NF; exit}')
  [ -n "$PD" ] || { echo "pendrive $NOME nao conectado"; exit 1; }
  M=$(monta "$PD"); [ -n "$M" ] && [ -d "$M" ] || { echo "nao montou o $NOME"; exit 1; }; C=$M/EFI/OC/config.plist; }
[ "${1:-}" = vazio ] && { vazio "${2:?disco}" && echo "vazio, pode formatar" || echo "NAO esta vazio"; exit; }
[ "$(id -u)" = 0 ] || { sed -n 2,8p "$0"; echo "rode com sudo"; exit 1; }
case "${1:-}" in
  formatar)
    D=${2:?diga o disco, ex.: disk7}; case $D in disk[0-9]|disk[0-9][0-9]) ;; *) echo "disco invalido: $D"; exit 1;; esac
    vazio "$D" || { echo "$D nao e um pendrive USB vazio: nao formato"; diskutil list "$D"; exit 1; }
    diskutil info "$D" | grep -E 'Media Name|Disk Size'; diskutil eraseDisk FAT32 $NOME MBRFormat "$D";;
  preparar)
    acha; DE=$(diskutil list internal | grep -oE 'disk[0-9]+s[0-9]+' | sort -u | while read -r d; do [ "$(campo "$d" 'Disk / Partition UUID')" = "$UUID" ] && echo "$d"; done | head -1)
    [ -n "$DE" ] || { echo "EFI do disco nao achada"; exit 1; }; JA=$(campo "$DE" Mounted); S=$(monta "$DE")/EFI
    [ -f "$S/OC/config.plist" ] || { echo "falta $S/OC/config.plist"; exit 1; }
    T=$(mktemp /private/tmp/g15-xegfx-diaria.XXXXXX) && cp "$S/OC/config.plist" "$T" || exit 1
    mkdir -p "$M/EFI/BOOT" "$M/EFI/OC"; rsync -rt --delete --exclude '.*' "$S/BOOT/" "$M/EFI/BOOT/" && rsync -rt --delete --exclude '.*' --exclude config.plist "$S/OC/" "$M/EFI/OC/"; rc=$?
    [ "$JA" = Yes ] || diskutil unmount "$DE" >/dev/null
    [ $rc = 0 ] && /usr/bin/python3 -I "$A/config-pendrive.py" preparar "$T" "$C" && plutil -lint "$C" >/dev/null; rc=$?
    rm -f "$T"; [ $rc = 0 ] || { rm -f "$C"; echo "falhou: o pendrive ficou sem config e nao da boot"; exit 1; }
    sync; echo "pendrive pronto (modo manual): F12 -> pendrive";;
  manual|nativo|arg|sem-arg|rtx-corta|rtx-normal|nvidia|sem-nvidia|ver)
    acha; [ -f "$C" ] || { echo "rode preparar antes"; exit 1; }
    if [ "$1" = rtx-corta ]; then   # a tabela antes do config: sem ela o OpenCore pararia no boot
      S=$A/../../../acpi/opt/SSDT-RTXBOOT.aml; [ "$(head -c 4 "$S" 2>/dev/null)" = SSDT ] || { echo "falta $S"; exit 1; }
      cp "$S" "$M/EFI/OC/ACPI/SSDT-RTXBOOT.aml" && cmp "$S" "$M/EFI/OC/ACPI/SSDT-RTXBOOT.aml" || { echo "nao copiou a tabela"; exit 1; }
    fi
    /usr/bin/python3 -I "$A/config-pendrive.py" "$1" "$C" "$C" "${2:-}" || exit 1
    # tentativa nativa nova: solta as guardas que sobraram de uma que nao terminou
    [ "$1" = nativo ] && { nvram -d xegfx-boot-starts; nvram -d 7C436110-AB2A-4BBB-A880-FE41995C9F82:xeintelfb-starts; } 2>/dev/null; sync;;
  *) sed -n 2,8p "$0"; exit 1;;
esac
