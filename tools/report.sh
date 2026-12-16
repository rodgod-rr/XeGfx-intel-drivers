#!/bin/bash
# bash tools/report.sh > report.txt: data for a test report. No sudo, changes nothing.
# Only named fields are printed, and the result is filtered for UUIDs, MAC addresses, the user and the host name.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
s() { sysctl -n "$1" 2>/dev/null; }
{
echo "model    $(s hw.model) | $(s machdep.cpu.brand_string)"
echo "macOS    $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
echo "GPUs"; ioreg -r -c IOPCIDevice -d1 -w0 2>/dev/null | awk '/<class IOPCIDevice/{v=d=c=""} /"vendor-id" =/{v=$NF} /"device-id" =/{d=$NF} /"class-code" =/{c=$NF}
  /^[ |]*}$/{ if (c ~ /^<0000(03|38)/ || c ~ /^<00[0-9a-f][0-9a-f]03/) print "  vendor " v " device " d " class " c }' | sort -u
echo "screens"; system_profiler SPDisplaysDataType 2>/dev/null | grep -E '^ +(Resolution|UI Looks like|Connection Type|Metal Support|Metal|Chipset Model|Device ID):' | sed 's/^ */  /'
echo "panel"; ioreg -lw0 -r -c XeGfxIntelFramebuffer -d1 2>/dev/null | grep -oE '"XeFB[A-Za-z]+" = "[^"]*"' | sed 's/^/  /'
ioreg -rc AppleIntelPanelA -d1 2>/dev/null | grep -q AppleIntelPanelA && echo "  PNLF backlight device: yes" || echo "  PNLF backlight device: no"
echo "boot args (xegfx only): $(s kern.bootargs | tr ' ' '\n' | grep -E '^-?xe(gfx|intelfb)' | tr '\n' ' ')"
echo "kexts"; kmutil showloaded 2>/dev/null | grep -oE '(org\.watchthelight|com\.nullmoth)\.[A-Za-z.]+ \([^)]*\)' | sed 's/^/  /'
echo "counters"; sysctl -a 2>/dev/null | grep -E '^debug\.(xegfx|nvaccel)_' | grep -vE '^debug\.xegfx_log' | cut -c1-200 | sed 's/^/  /'
echo "log (last 150 lines)"; sysctl -b debug.xegfx_log 2>/dev/null | tr -d '\000' | tail -150 | sed 's/^/  /'
} | sed -E -e 's/[0-9A-Fa-f]{8}-([0-9A-Fa-f]{4}-){3}[0-9A-Fa-f]{12}/<uuid>/g' -e 's/([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}/<mac>/g' -e 's#/Users/[^/ ]+#/Users/<user>#g' \
  -e "s/$(id -un)/<user>/g" -e "s/$(hostname -s | sed 's/[^A-Za-z0-9-]/./g')/<host>/g"
