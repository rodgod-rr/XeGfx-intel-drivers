#!/bin/bash
# A process hands GPU memory to another one and ends first (issue 32, "pmap_recycle_page: page is referenced"): the driver keeps the pages
# until the last user lets go. The code itself, over a model of macOS's memory. g15/medir/copia-viva.m does the same on a real Mac.
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT; C="$R/tools/tests/host/xg_copies_test.cpp"; X="$R/shim/src/xnu/xg_vm.cpp"; M="$R/xkpi/src/i915/xg_i915_map.c"
fn() { awk -v f="$2" 'index($0, f "(") == 1 && !p {if ($0 ~ /;$/) next; print prev; p=1} p{print} p&&/^}/{exit} {prev=$0}' "$1" > "$T/one"; [ -s "$T/one" ] || { echo "not found: $2" >&2; exit 1; }; cat "$T/one"; }
{ echo 'extern "C" int xg_vm_x_copies(xg_vm_xmem_t); int xg_vm_alone = -1; unsigned int xg_vm_left_n; unsigned long long xg_vm_left_bytes, xg_vm_left_made, xg_vm_left_back;'
  for f in xg_vm_x_map_user xg_vm_refs xg_vm_look xg_vm_x_copies xg_vm_alone_of xg_vm_x_copies_init; do fn "$X" $f; done
  fn "$X" xg_vm_x_release | sed 's/xm->md->complete();/(void)0;/'; } | sed 's/^extern "C" //' > "$T/real_xnu.cpp"
{ sed -n '/^struct xg_map {/,/^#define XG_LEFT_PERIOD/p' "$M"; for f in xg_map_put xg_map_free xg_left_worker xg_map_munmap xg_map_close; do fn "$M" $f; done
  fn "$M" xg_i915_map_init | sed 's/xg_i915_map_init/xg_i915_map_init_test/; /xg_fd_map/d; /xg_i915_peek_init/d'; } > "$T/real_map.c"
F="-std=c++17 -g -Wall -Wno-unused-function -Wno-invalid-offsetof -Wno-unused-parameter -fno-sanitize-recover=all"
( c++ $F -O1 -fsanitize=thread -I"$T" "$C" -o "$T/t" && "$T/t" ) & a=$!; c++ $F -O1 -fsanitize=address,undefined -I"$T" "$C" -o "$T/a"; "$T/a" > /dev/null; wait $a
: > "$T/n"; k=0; mut() { k=$((k+1)); local D="$T/m$k"; mkdir -p "$D"; cp "$T"/real_* "$D/"; perl -0pi -e "$3" "$D/$2"; cmp -s "$T/$2" "$D/$2" && { echo "the mistake did not go in: $1"; exit 1; }
  { if ! c++ $F -w -O0 -fsanitize=address -I"$D" "$C" -o "$D/o" 2> "$D/e"; then echo "DOES NOT BUILD: $1"; elif ( perl -e 'alarm 40; exec @ARGV or die' "$D/o" ) > "$D/l" 2>&1; then echo "NOT CAUGHT: $1"; else echo "caught: $1"; fi >> "$T/n"; } & [ $((k % 6)) = 0 ] && wait || true; }
mut "0.3.2-beta.2: given back without asking" real_map.c 's/if \(others == 0\)/if (1)/'
mut "counted before its own mapping ends" real_xnu.cpp 's/\tif \(xm->map != nullptr\) \{\n\t\txm->map->release\(\);\n\t\txm->map = nullptr;\n\t\}\n//'
mut "the long record, which has no count for one block" real_xnu.cpp 's/vm_region_top_info_data_t/vm_region_extended_info_data_t/; s/VM_REGION_TOP_INFO,/VM_REGION_EXTENDED_INFO,/'
mut "one page of one block looked at" real_xnu.cpp 's/n == 1 \? len\[0\] : PAGE_SIZE;/PAGE_SIZE;/'
mut "looked at with another cache mode" real_xnu.cpp 's/xm->cache = cache;//'
mut "one more user is let through" real_xnu.cpp 's/refs > xg_vm_alone \?/refs > xg_vm_alone + 1 ?/'
mut "not known taken for nobody" real_xnu.cpp 's/return -1;\t\/\* no addresses/return 0;\t\/* no addresses/'
mut "nobody looks again" real_map.c 's/\tschedule_delayed_work\(&xg_left_work, XG_LEFT_PERIOD\);\n\}\n+static void\nxg_left_worker/}\nstatic void\nxg_left_worker/'
mut "looked at only once" real_map.c 's/\tif \(more\)\n\t\tschedule_delayed_work[^\n]*\n//'
mut "the worker never stops" real_map.c 's/if \(more\)/if (1)/'
mut "a copy still in use is given back by the worker" real_map.c 's/if \(xg_vm_x_copies\(m->xm\) == 0\)/if (1)/'
mut "the look stays mapped" real_xnu.cpp 's/\tif \(xm->look\)\n\t\txm->look->release\(\);\n//'
mut "the pin is lost" real_map.c 's/\ti915_gem_object_unpin_pages\(m->obj\);\n//'
mut "the counters drift" real_map.c 's/\t\t\txg_vm_left_bytes -= m->size;\n//'
mut "a mapping of its own (kIOMapUnique), as in the first try on the G15" real_xnu.cpp 's/kIOMapAnywhere \| kIOMapReadOnly/kIOMapAnywhere | kIOMapUnique | kIOMapReadOnly/'
mut "the same, and the test of the count believes anything" real_xnu.cpp 's/kIOMapAnywhere \| kIOMapReadOnly/kIOMapAnywhere | kIOMapUnique | kIOMapReadOnly/; s/\*after > 0 && \*with == \*after \+ 1/true/'
mut "the look comes before the writable one" real_xnu.cpp 's/other \? xg_vm_look\(md, len, XG_VM_CACHE_WB\) : nullptr;/nullptr;/' 
wait; sort "$T/n" | /usr/bin/grep -v '^caught' && exit 1; n=$(/usr/bin/grep -c '^caught' "$T/n"); [ "$n" = $k ] || { echo "only $n of $k ran"; exit 1; }; echo "ok: $n mistakes put in on purpose, all caught"
