#!/usr/bin/env bash
# Create an ext4 image with only the features that ext4fuse supports (docs/PLAN.md).
# The root directory belongs to the user who runs this script, so that user can
# create files in a mounted test image (the daemon uses -o default_permissions).
#
#   scripts/mkimg.sh OUT SIZE BLOCKS_PER_GROUP
#   scripts/mkimg.sh tests/images/base.img 128M 8192
set -euo pipefail

if [ $# -ne 3 ]; then
    echo "usage: $0 OUT SIZE BLOCKS_PER_GROUP" >&2
    exit 2
fi
out=$1 size=$2 bpg=$3

mkfs=$(command -v mkfs.ext4 || echo /usr/sbin/mkfs.ext4)

mkdir -p "$(dirname "$out")"
rm -f "$out"
truncate -s "$size" "$out"
"$mkfs" -q -F -b 4096 -I 256 -g "$bpg" -L dstn \
    -O ^dir_index,^flex_bg,^64bit,^resize_inode,^ext_attr,^orphan_file,^inline_data,^fast_commit,^metadata_csum_seed \
    -E lazy_itable_init=0,lazy_journal_init=0,root_owner="$(id -u):$(id -g)" \
    "$out"

# The image must be clean before any test uses it.
e2fsck=$(command -v e2fsck || echo /usr/sbin/e2fsck)
"$e2fsck" -fn "$out" > /dev/null 2>&1
echo "created $out ($size, $bpg blocks per group)"
