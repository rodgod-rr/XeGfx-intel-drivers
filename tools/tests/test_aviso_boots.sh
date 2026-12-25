#!/bin/bash
# The installer's word about starts that were not confirmed: this start, still young, is not a hung one.
cd "$(dirname "$0")/../.." || exit 1; eval "$(sed -n '/^aviso_boots()/,/}'"'"'; }$/p' g15/instalar.sh)"; f=0
t() { local r; r=$(printf "$2" | aviso_boots "$3"); case "$r" in $4) echo "ok   $1";; *) echo "FAIL $1: $r"; f=1;; esac; }
t "clean" 'a\tb\nxegfx-boot-starts\t%%00\nxeintelfb-starts\t%%80\n' 100 ''
t "this start, 2 minutes old" 'xegfx-boot-starts\t%%01\nxeintelfb-starts\t%%01\n' 120 'Este boot ainda*'
t "one start, long ago" 'xegfx-boot-starts\t%%01\n' 4000 'AVISO*nvram -d xegfx-boot-starts'
t "two starts" 'xegfx-boot-starts\t%%02\nxeintelfb-starts\t%%01\n' 100 'AVISO*nvram -d xegfx-boot-starts -d xeintelfb-starts'
[ $f = 0 ] && echo "all ok"; exit $f
