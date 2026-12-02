#!/bin/bash
# INSTALL72 e02: ip72-payload.sh = install7-1/scripts/ip71-payload.sh (0c9cf28b, not edited) with: line install-7.2-args-tablet.toml
# (ARGSSHA from the env), OUT private/install-s0/install-7.2, kernel kit2-dpa3 83ad67cd (kernel-dc d8d64e6b), PREV = install-7.1
# kit3-59 (the installed 0814c58d, userdata.json 8a0c15db), the line rule 7.0b + icekit3=59 + icedpa=79.
set -eu
H=${ICELAND_ROOT}/build/install-s0/install7-2
S=${ICELAND_ROOT}/build/install-s0/install7-1/scripts/ip71-payload.sh
N=$H/scripts/ip72-payload.sh
[ "$(sha256sum $S | cut -d' ' -f1)" = 0c9cf28b3ab8468804a9e56754d1c68df0712ccb8cb58f83ff0d4f5fda19714b ] || { echo "ip71 is not 0c9cf28b"; exit 1; }
sed -e 's#^WORD=${WORD:?}; TAG=${TAG:?}; TOMLNAME=install-7.1-$TAG-args-tablet.toml .*#TOMLNAME=install-7.2-args-tablet.toml   \# install-7.2: 7.1 kit3-59 fc041f70 + icedpa=79#' \
    -e 's#^ARGSF=$B/install-s0/install7-1/$TOMLNAME .*#ARGSF=$B/install-s0/install7-2/$TOMLNAME   \# install-7.2 (e01-mk-line72.py)#' \
    -e 's#^OUT=${OUT:-$B/private/install-s0/install-7.1-$TAG}#OUT=${OUT:-$B/private/install-s0/install-7.2}#' \
    -e 's#^PREV=$B/private/install-s0/install-7.0b .*#PREV=$B/private/install-s0/install-7.1-kit3-59                     \# install-7.2: the installed kit (7.1 kit3-59)#' \
    -e 's/^PREVJSONSHA=1cc008b19cc4204ca076715b87a6877d4db6810b612cbaaeb96f6903467f1cac .*/PREVJSONSHA=8a0c15db449e859e52ce1f900394bd112fa474aa12d31929299050f20c994ae7   # 7.1 kit3-59 userdata.json/' \
    -e 's/^PREVMBSHA=6f16f18afd40e882d52a88123994130c92b74759110933263fbc4f3dd70b715e .*/PREVMBSHA=0814c58d9de641d236aab1ed5fd71eecc42d373fd4d06ee5e7c0e8ea6c1aeea1     # 7.1 macos-boot.img = what the tablet holds/' \
    -e 's/install71-$TAG-adt-variant.toml/install72-adt-variant.toml/' \
    -e 's/^KHEAD=${KHEAD:-e49591f0}/KHEAD=${KHEAD:-83ad67cd}/' \
    -e 's#^KERNEL=${KERNEL:-$B/private/kit2-gpu/build-e49591f-lxpwr-drv2-strong-pmk/kernel-dc/kernel.macho}.*#KERNEL=${KERNEL:-$B/private/kit2-gpu/build-83ad67c-lxpwr-drv2-strong-pmk/kernel-dc/kernel.macho}   \# xnu kit2-dpa3 (kit2-g3 + DPA1-3), lxpwr drv2 strong-pmk#' \
    -e 's/^KSHA=${KSHA:-35bba1d6c5dd2932708e550ce5675bc95b3b572893b0ae206977ddbcab8c0758}/KSHA=${KSHA:-d8d64e6b09410df91e56c042a9b1853ff311c3e4e6c108334df01abafbdc265f}/' \
    -e "s/'macos-boot': (0x100000, 536870912, '6f16f18afd40e882'),   # install-7.1: 7.0b's range/'macos-boot': (0x100000, 536870912, '0814c58d9de641d2'),   # install-7.2: 7.1's range/" \
    -e "s/ + \[__import__('os').environ\['WORD'\]\]:   # install-7.1: 7.0b + the one word/ + ['icekit3=59', 'icedpa=79']:   # install-7.2: 7.0b + 7.1's icekit3=59 + icedpa=79/" \
    -e 's/^print("args file = allg1 0bfcd070 minus %s, rate word hbr2 (7.0b), + %s (7.1)" % (" ".join(_ro), __import__("os").environ\["WORD"\]))/print("args file = allg1 0bfcd070 minus %s, rate word hbr2 (7.0b), + icekit3=59 (7.1) + icedpa=79 (7.2)" % " ".join(_ro))/' \
    -e 's/kernel kit2-g3 e49591f0, add-on 817222e9, trust 65f5b992, line install-7.1-TAG, ADT as 7.0b) is install-7.1;/kernel kit2-dpa3 83ad67cd, add-on 817222e9, trust 65f5b992, line install-7.2-args-tablet.toml, ADT as 7.1) is install-7.2;/' \
    -e 's/(7.0b 6f16f18a there now)/(7.1 0814c58d there now)/' \
    -e 's/kernel head   kit2-g3 $KHEAD/kernel head   kit2-dpa3 $KHEAD/' \
    -e 's/(install-7.0b, installed 01 Dec 22:38)/(install-7.1 kit3-59, the installed kit)/' \
    -e 's#install7-1/scripts/s4-slot-i711-local.sh) is NOT run#install7-2/scripts/s4-slot-i720-local.sh) is NOT run#' \
    $S > $N
sed -i -e '170,$ { /^[[:space:]]*#/! s/install-7\.0b/install-7.1/g; /^[[:space:]]*#/! s/7\.0b/7.1/g }' $N
bash -n $N && echo "bash -n OK $(sha256sum $N | cut -c1-16)"
diff $S $N > $H/logs/ip72-vs-ip71.diff || true
echo "changed lines: $(grep -c '^>' $H/logs/ip72-vs-ip71.diff)"
# what must be there / must be gone (code lines only)
for p in 'TOMLNAME=install-7.2-args-tablet.toml' 'install-s0/install7-2/$TOMLNAME' 'install-s0/install-7.2}' 'install-7.1-kit3-59                     #' \
         'PREVJSONSHA=8a0c15db' 'PREVMBSHA=0814c58d' 'install72-adt-variant.toml' 'KHEAD=${KHEAD:-83ad67cd}' 'build-83ad67c-lxpwr' 'KSHA=${KSHA:-d8d64e6b' \
         "'0814c58d9de641d2'" "['icekit3=59', 'icedpa=79']" 's4-slot-i720-local.sh'; do
  grep -qF -- "$p" $N || { echo "MISSING edit: $p"; exit 1; }
done
if grep -v '^\s*#' $N | grep -nE "WORD|\\\$TAG|6f16f18a|e49591f|35bba1d6|7\.0b|i711|kit2-g3 [\$e]"; then echo "STALE text left"; exit 1; fi
echo "all edits present, no stale text"
