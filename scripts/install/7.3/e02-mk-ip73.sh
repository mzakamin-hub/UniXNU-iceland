#!/bin/bash
# INSTALL73 e02: ip73-payload.sh = install7-2/scripts/ip72-payload.sh (2a08d1a8, not edited) with: line install-7.3-args-tablet.toml
# (ARGSSHA from the env), OUT private/install-s0/install-7.3, add-on addon-kit2-g3-1 63de8aab / a70bb083, PREV = install-7.2 (8d206739,
# userdata.json 01ea1fd6), the line rule 7.2's + icegpu_uifloor=1000. Kernel unchanged (kit2-dpa3 83ad67cd, d8d64e6b).
set -eu
H=${ICELAND_ROOT}/build/install-s0/install7-3
S=${ICELAND_ROOT}/build/install-s0/install7-2/scripts/ip72-payload.sh
N=$H/scripts/ip73-payload.sh
[ "$(sha256sum $S | cut -d' ' -f1)" = 2a08d1a8561d397dcfe16a5945bb7dffa5c4b1eeea861e28a59cd5b43b34396b ] || { echo "ip72 is not 2a08d1a8"; exit 1; }
sed -e 's#^TOMLNAME=install-7.2-args-tablet.toml .*#TOMLNAME=install-7.3-args-tablet.toml   \# install-7.3: 7.2 98e2e512 + icegpu_uifloor=1000#' \
    -e 's#^ARGSF=$B/install-s0/install7-2/$TOMLNAME .*#ARGSF=$B/install-s0/install7-3/$TOMLNAME   \# install-7.3 (e01-mk-line73.py)#' \
    -e 's#^OUT=${OUT:-$B/private/install-s0/install-7.2}#OUT=${OUT:-$B/private/install-s0/install-7.3}#' \
    -e 's#^PREV=$B/private/install-s0/install-7.1-kit3-59 .*#PREV=$B/private/install-s0/install-7.2                            \# install-7.3: the installed kit (7.2)#' \
    -e 's/^PREVJSONSHA=8a0c15db449e859e52ce1f900394bd112fa474aa12d31929299050f20c994ae7 .*/PREVJSONSHA=01ea1fd68a28c49e6f4a548b8a56d9e4bf90a6efa0bac0e55c7a8ec8896283c8   # 7.2 userdata.json/' \
    -e 's/^PREVMBSHA=0814c58d9de641d236aab1ed5fd71eecc42d373fd4d06ee5e7c0e8ea6c1aeea1 .*/PREVMBSHA=8d206739d7dc92844703222bc6258e74499fa3248a613c31a68a46879be5d8b8     # 7.2 macos-boot.img = what the tablet holds/' \
    -e 's/install72-adt-variant.toml/install73-adt-variant.toml/' \
    -e 's#^ADDON_DIR=${ADDON_DIR:-$B/private/install6-gpu/addon-kit2-nm2-1}#ADDON_DIR=${ADDON_DIR:-$B/private/install6-gpu/addon-kit2-g3-1}   \# install-7.3: G3 add-on (7.2 had the NM2 add-on)#' \
    -e 's/^ADDON_SHA256=${ADDON_SHA256:-817222e9246b0a0f77c398caee5202609b36b42f89e2eaceee936f75eadc1eac}/ADDON_SHA256=${ADDON_SHA256:-63de8aab1787fd01b0ce24ea596aebe2751ae8fc296bb972594a57164b30e360}/' \
    -e 's/^TRUST_SHA256=${TRUST_SHA256:-65f5b992f8eb39079c8474100bcffb11f2ef9cdc584f08304a231a9fdf1f7ecd}/TRUST_SHA256=${TRUST_SHA256:-a70bb0834f84e727ba660bf3f36c50545c7a1ba580e5ef46cdcc29763903e369}/' \
    -e "s/'macos-boot': (0x100000, 536870912, '0814c58d9de641d2'),   # install-7.2: 7.1's range/'macos-boot': (0x100000, 536870912, '8d206739d7dc9284'),   # install-7.3: 7.2's range/" \
    -e "s/ + \['icekit3=59', 'icedpa=79'\]:   # install-7.2: .*/ + ['icekit3=59', 'icedpa=79', 'icegpu_uifloor=1000']:   # install-7.3: 7.2 + icegpu_uifloor=1000/" \
    -e 's/^print("args file = allg1 0bfcd070 minus %s, rate word hbr2 (7.1), + icekit3=59 (7.1) + icedpa=79 (7.2)" % " ".join(_ro))/print("args file = allg1 0bfcd070 minus %s, rate word hbr2 (7.0b), + icekit3=59 (7.1) + icedpa=79 (7.2) + icegpu_uifloor=1000 (7.3)" % " ".join(_ro))/' \
    -e 's/kernel kit2-dpa3 83ad67cd, add-on 817222e9, trust 65f5b992, line install-7.2-args-tablet.toml, ADT as 7.1) is install-7.2;/kernel kit2-dpa3 83ad67cd, add-on 63de8aab, trust a70bb083, line install-7.3-args-tablet.toml, ADT as 7.2) is install-7.3;/' \
    -e 's/(7.1 0814c58d there now)/(7.2 8d206739 there now)/' \
    -e 's/(install-7.1 kit3-59, the installed kit)/(install-7.2, the installed kit)/' \
    -e 's#install7-2/scripts/s4-slot-i720-local.sh) is NOT run#install7-3/scripts/s4-slot-i730-local.sh) is NOT run#' \
    $S > $N
sed -i -e '170,$ { /^[[:space:]]*#/! s/install-7\.1/install-7.2/g; /^[[:space:]]*#/! s/\([ (]\)7\.1\([ :)]\)/\17.2\2/g; /^[[:space:]]*#/! s/(7\.1 build)/(7.2 build)/g; /^[[:space:]]*#/! s/ 7\.1'"'"'/ 7.2'"'"'/g }' $N
# the args-file print names each step's own version; undo the relabel there
sed -i 's/rate word hbr2 (7.0b), + icekit3=59 (7.2) + icedpa=79 (7.2) + icegpu_uifloor=1000 (7.3)/rate word hbr2 (7.0b), + icekit3=59 (7.1) + icedpa=79 (7.2) + icegpu_uifloor=1000 (7.3)/' $N
bash -n $N && echo "bash -n OK $(sha256sum $N | cut -c1-16)"
diff $S $N > $H/logs/ip73-vs-ip72.diff || true
echo "changed lines: $(grep -c '^>' $H/logs/ip73-vs-ip72.diff)"
for p in 'TOMLNAME=install-7.3-args-tablet.toml' 'install-s0/install7-3/$TOMLNAME' 'install-s0/install-7.3}' 'install-7.2                            #' \
         'PREVJSONSHA=01ea1fd6' 'PREVMBSHA=8d206739' 'install73-adt-variant.toml' 'addon-kit2-g3-1}' 'ADDON_SHA256:-63de8aab' 'TRUST_SHA256:-a70bb083' \
         "'8d206739d7dc9284'" "'icedpa=79', 'icegpu_uifloor=1000']" 's4-slot-i730-local.sh' 'KSHA=${KSHA:-d8d64e6b'; do
  grep -qF -- "$p" $N || { echo "MISSING edit: $p"; exit 1; }
done
if grep -nv '^\s*#' $N | grep -E '0814c58d|8a0c15db|817222e9|65f5b992|nm2-1|i720|kit3-59|install-7\.1|\(7\.1 | 7\.1'"'"; then echo "STALE text left"; exit 1; fi
echo "all edits present, no stale text"
