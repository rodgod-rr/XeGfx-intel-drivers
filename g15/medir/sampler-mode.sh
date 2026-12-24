#!/bin/bash
# O bit do SAMPLER_MODE (0xE18C) que o i915 liga sobrevive ao descanso da GPU? So LE registradores; muda e devolve debug.xeaccel_mmio_addr.
#   sudo bash g15/medir/sampler-mode.sh        (~8 s; manual da Intel, vol 14 "Sampler power context")
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
R=$(cd "$(dirname "$0")/../.." && pwd); A=$(sysctl -n debug.xeaccel_mmio_addr); trap 'sysctl debug.xeaccel_mmio_addr=$A >/dev/null' EXIT
sysctl debug.xeaccel_mmio_addr=$((0xE180)) >/dev/null || exit 1
le() { sysctl -b debug.xeaccel_mmio_win | /usr/bin/python3 -I -c 'import sys,struct
b=sys.stdin.buffer.read(); v=struct.unpack("<%dI"%(len(b)//4),b); print("%08x"%v[3] if any(v) else "dormindo", "e180=%08x e184=%08x e188=%08x e194=%08x"%(v[0],v[1],v[2],v[5]))'; }
echo "== GPU em carga"; sudo -u "${SUDO_USER:-$USER}" "$R/out/rajada" 3 >/dev/null 2>&1 & p=$!; sleep 1.5; for i in $(seq 1 12); do le; sleep 0.1; done | sort | uniq -c; wait $p
echo "== depois de 2 s parada, em carga de novo"; sleep 2; sudo -u "${SUDO_USER:-$USER}" "$R/out/rajada" 2 >/dev/null 2>&1 & p=$!; sleep 1.5; for i in $(seq 1 8); do le; sleep 0.05; done | sort | uniq -c; wait $p
echo "Esperado pelo i915: bits 0 e 15 ligados (........ 8001)."
