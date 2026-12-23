#!/bin/bash
# Does AMFI accept this Mac's key on this boot? Signs a small program with it and asks the kernel. Changes nothing installed: sudo bash tests/key.sh
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
export PATH=/usr/bin:/bin:/usr/sbin:/sbin; H="/Library/Application Support/XeGfx Setup Signing"; [ -f "$H/sign.sh" ] || { echo "no key on this Mac"; exit 1; }
D=$(mktemp -d /private/var/root/xegfx-key.XXXXXX); trap 'rm -rf "$D"' EXIT
clang "$(cd "$(dirname "$0")" && pwd)/platform.c" -o "$D/p" && /bin/bash "$H/sign.sh" "$D/p" || exit 1
"$D/p" | tee "$D/out"; sysctl -n kern.bootargs | grep -oE 'amfi[^ ]*' || echo "AMFI on (no boot argument)"
grep -q 'platform 1' "$D/out" && echo "ACCEPTED: AMFI trusts this key" || { echo "NOT accepted on this boot"; exit 1; }
