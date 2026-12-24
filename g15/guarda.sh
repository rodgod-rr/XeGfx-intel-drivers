#!/bin/bash
# Servico do boot com o XeGfx, pelo SSD ou pendrive (boot-arg -g15xegfx ou -xegfxteste). Sem esses boot-args sai logo, sem fazer nada.
# Guarda os logs em /Library/XeGfx-G15/logs e, no boot nativo, confirma o boot quando ha quadros na tela por 3 min.
# Nunca reinicia a maquina: para voltar ao normal, use uma EFI sem o XeGfx.
# Com /Library/XeGfx-G15/sem-sonda (modo medida) a guarda sai logo depois do CONFIRMADO.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
BA=" $(sysctl -n kern.bootargs) "
case "$BA" in *" -g15xegfx "*|*" -xegfxteste "*) ;; *) exit 0;; esac
D=/Library/XeGfx-G15/logs/$(date +%Y%m%d-%H%M%S); mkdir -p "$D"
diz() { echo "$(date '+%T') $*" >> "$D/guarda.log"; }
# a guarda de boot da NVIDIA contaria as quedas do WindowServer daqui contra a RTX e a desligaria no boot normal
launchctl bootout system/com.nullmoth.bootguard 2>/dev/null
diz "boot-args:$BA"; diz "guardas: $(nvram -p | grep -E 'xegfx|nullmoth-nv' | tr '\t\n' '= ')"
kmutil showloaded 2>/dev/null | grep -vE 'com\.apple\.(iokit|driver|kpi|kec|filesystems)' > "$D/kexts.txt"
s() { sysctl -n "$1" 2>/dev/null; }
bons=0; ws0=; case "$BA" in *" xegfxboot=1 "*) NAT=1;; *) NAT=;; esac
for i in $(seq 1 720); do
  ws=$(pgrep -x WindowServer | head -1); q=$(s debug.xeaccel_iop_ok)
  sysctl -b debug.xegfx_log > "$D/xegfx.log.n" 2>/dev/null && mv -f "$D/xegfx.log.n" "$D/xegfx.log"
  ruim=$(grep -aciE 'GPU HANG|wedged|resetting' "$D/xegfx.log" 2>/dev/null)
  diz "estagio=$(s debug.xegfx_stage) quadros=$q falhas=$(s debug.xeaccel_iop_fail) windowserver=$ws hang=${ruim:-0}"
  dmesg > "$D/dmesg.n" 2>/dev/null && mv -f "$D/dmesg.n" "$D/dmesg.txt"
  if [ -n "$NAT" ]; then
    if [ -n "$ws" ] && [ "$ws" = "$ws0" ] && [ "${q:-0}" -ge 60 ] && [ "${ruim:-0}" = 0 ]; then bons=$((bons+1)); else bons=0; fi
    # zero e -s, nunca -d: apagar nao chega a NVRAM sem um desligamento limpo (N-283), e depois de um corte seco o boot seguinte subiria sem Metal
    [ "$bons" = 36 ] && { nvram xegfx-boot-starts=%00 2>/dev/null; nvram -s 2>/dev/null; diz "CONFIRMADO: area de trabalho no XeGfx por 3 min ($(nvram xegfx-boot-starts 2>/dev/null | tr '\t' '='))"
      # modo medida: sem as sondas a cada 5 s (dmesg, logs, sync) depois de confirmar o boot
      [ -f /Library/XeGfx-G15/sem-sonda ] && { diz "sem-sonda: a guarda sai depois da confirmacao"; chmod -R a+rX /Library/XeGfx-G15/logs; exit 0; }; }
  fi
  ws0=$ws; [ $((i % 6)) = 0 ] && { cp /private/tmp/nvmtl*.log "$D/" 2>/dev/null
    ioreg -r -c XeGfxBoot -d1 > "$D/boot-nativo.txt" 2>/dev/null; ioreg -r -c XeGfxResident -d1 -w0 > "$D/residente.txt" 2>/dev/null; }
  chmod -R a+rX /Library/XeGfx-G15/logs; sync; sleep 5
done
