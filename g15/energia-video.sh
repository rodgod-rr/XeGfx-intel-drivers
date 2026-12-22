#!/bin/bash
# Para onde vai a CPU enquanto um video toca: consumo e despertares por processo (powermetrics) e pilhas de todos os processos e do
# kernel (spindump), mais os contadores do driver. ~50 s. Rode no app Terminal com o YouTube TOCANDO e o Claude parado ou fechado:
#   sudo bash g15/energia-video.sh
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); O=$R/out/energia-$(date +%H%M%S); mkdir -p "$O"
c() { sysctl debug.xegfx_eb debug.xegfx_spin debug.xeaccel_iop_ok debug.xeaccel_drm_calls debug.xegfx_mem; ps -Ao pid,time,comm; }
echo "volte para o video; comeco em 10 s e nao mexa ate acabar (~40 s)"; sleep 10
{ date; pmset -g batt; } > "$O/estado.txt"
ioreg -r -c AppleSmartBattery -d 1 | grep -E '"(Voltage|InstantAmperage|Amperage|ExternalConnected)"' >> "$O/estado.txt"
date +%s > "$O/t0"; c > "$O/antes.txt"
powermetrics -i 12000 -n 1 --samplers tasks,cpu_power,gpu_power,interrupts --show-process-energy > "$O/powermetrics.txt" 2>&1
c > "$O/depois.txt"; date +%s > "$O/t1"
spindump -notarget 10 5 -o "$O/spindump.txt" > /dev/null 2>&1
/usr/bin/log show --last 10m --style compact --predicate 'eventMessage CONTAINS "startSession" OR eventMessage CONTAINS "decoder session"' 2>/dev/null | tail -20 > "$O/decoder.txt"
kmutil showloaded 2>/dev/null | grep -iE 'xegfx|nullmoth|g15' > "$O/kexts.txt"
[ -n "$SUDO_UID" ] && chown -R "$SUDO_UID" "$O"; ls -la "$O" | awk 'NR>3{print $5,$9}'; echo "gravado em $O. Pode me avisar no Claude."
