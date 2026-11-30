#!/bin/bash
# 20pc, the import half: a run's pipeline-cache export (gpu_export_mb + gpu_export_z, the loader's copy in xnulog.bin's
# second half) -> gpu2/tools/m2vpack.py -> a md1 root carrying it as /redwood/lib/NativeAdrenoMetal.m2vpack (the plug-in's
# requestedPath; it imports the pack into the shared cache directory before the device opens).
#   pc-pack.sh RUN_LOG_DIR SOURCE_ROOT_TREE NAME [RUN_ROOT_TREE] [EARLIER.m2vpack]
#     e.g. pc-pack.sh ~/iceland-xnu-logs/<run>-20pc1 ~/ipsw/work/ipad-root-20s/root 20pc2
# Build ID (after UniXNU's pipeline pack, which tags a pack by translator build + Turnip LC_UUID): the sha256 of the
# plug-in (RedwoodMetal: bridge, translator, frontend) and of Turnip (libvulkan_freedreno.dylib) in the tree the run used
# (RUN_ROOT_TREE, default SOURCE_ROOT_TREE) must equal the target tree's, else the pack is refused (compiled pipelines of
# another translator / driver build would be wrong or wasted). The ID goes beside the pack (NativeAdrenoMetal.m2vpack.id).
# EARLIER.m2vpack: merged under the new export (m2vpack --base: a later export's file wins).
# -> ~/ipsw/work/ipad-root-NAME/ (tree, root.apfs, NAME.m2vexp, NAME.m2vpack, BUILD-ID) and ~/ipsw/work/ipad-root/root-NAME.apfs
set -euo pipefail
RUN=$1 SRC=$2 NAME=$3 RUNTREE=${4:-$2} BASEPACK=${5:-}
F=$(cd "$(dirname "$0")/../../.." && pwd)
W=~/ipsw/work
buildid() {     # TREE
	local b=$1/Extensions/RedwoodMetal.bundle
	echo "plugin $(sha256sum "$b/RedwoodMetal" | cut -c1-16) turnip $(sha256sum "$b/libvulkan_freedreno.dylib" | cut -c1-16)"
}
exec 9>${ICELAND_ROOT}/build/kit.lock; flock -n 9 || { echo "kit lock held - refusing"; exit 1; }
ID=$(buildid "$SRC"); RID=$(buildid "$RUNTREE")
[ "$ID" = "$RID" ] || { echo "build ID differs: the run's $RID, the target's $ID - refusing (rebuild the export with this plug-in)"; exit 1; }
D=$W/ipad-root-$NAME
rm -rf "$D"; mkdir -p "$D"
echo "$ID" > "$D/BUILD-ID"
python3 -I "$F/base/tools/iceland/xnulog.py" export "$RUN/after/xnulog.bin" "$D/$NAME.m2vexp"
python3 -I "$F/gpu2/tools/m2vpack.py" ${BASEPACK:+--base "$BASEPACK"} "$D/$NAME.m2vpack" "$D/$NAME.m2vexp"
cp -a "$SRC" "$D/root"
install -m 644 "$D/$NAME.m2vpack" "$D/root/lib/NativeAdrenoMetal.m2vpack"
install -m 644 "$D/BUILD-ID" "$D/root/lib/NativeAdrenoMetal.m2vpack.id"
chmod -R go-w "$D/root"
python3 -I "$F/userland-ipad/tools/mkapfs.py" -z --plain fw -o "$D/root.apfs" redwood="$D/root" | tail -1
cp "$D/root.apfs" "$W/ipad-root/root-$NAME.apfs"
echo "build ID: $ID"
sha256sum "$D/$NAME.m2vpack" "$W/ipad-root/root-$NAME.apfs"
