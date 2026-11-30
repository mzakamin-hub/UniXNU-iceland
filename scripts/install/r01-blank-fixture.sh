#!/bin/bash
# INST69 r01: rebuild runs/s8/lun0-fixture/blank-userdata (gone with runs/s8 on 29 Nov) the way the stand-in reads a userdata
# folder (userdata-nbd.py Disk: userdata.json's image {file, bytes} + its ranges; Lun0: the image is the dump's userdata size):
# a sparse all-zero userdata.img of the partition's size (25169659 x 4096 = 103094923264 B; the old one was 0.0 GB on disk,
# 13 Nov) and a manifest with no ranges. = the tablet's userdata before W1 (no inner GPT): v9wq's "blank" case (U-Boot must
# offer no macOS entry). Creates only that folder; refuses if it exists. No tablet, nothing outside the folder.
set -euo pipefail
F=${ICELAND_ROOT}/build/runs/s8/lun0-fixture
D=$F/blank-userdata
L0=$F/lun0-sfdisk.txt
[ "$(sha256sum $L0 | cut -c1-8)" = 137c1fde ] || { echo "the fixture dump is not 137c1fde"; exit 1; }
[ -e $D ] && { echo "$D exists: not touched"; exit 3; }
blocks=$(sed -n 's/.*: start= *36683776, size= *\([0-9]*\),.*name="userdata".*/\1/p' $L0)
[ "$blocks" = 25169659 ] || { echo "userdata in the dump is not 36683776 + 25169659 ($blocks)"; exit 1; }
bytes=$(( blocks * 4096 ))
mkdir -p $D
truncate -s $bytes $D/userdata.img
cat > $D/userdata.json <<EOF
{"tool": "install-s0/install6-9/scripts/r01-blank-fixture.sh", "format": 1,
 "plan": "the blank LUN 0 userdata of v9wq's blank case: all zeros, no inner GPT (rebuilt 30 Nov 2026 by INST69)",
 "userdata": {"name": "userdata", "lun": 0, "first_lba": 36683776, "blocks": $blocks, "block_bytes": 4096, "bytes": $bytes},
 "ranges": [], "image": {"file": "userdata.img", "bytes": $bytes}}
EOF
python3 -I -c 'import json,sys; m=json.load(open(sys.argv[1])); assert m["image"]["bytes"]==int(sys.argv[2]) and m["ranges"]==[]' $D/userdata.json $bytes
echo "blank-userdata: $D: userdata.img $bytes B (sparse, $(du -k $D/userdata.img | cut -f1) KiB on disk), userdata.json $(sha256sum $D/userdata.json | cut -c1-8)"
