#!/bin/bash
# makes a clean ext4 image for testing
set -e

if [ $# -ne 3 ]; then
    echo "usage: $0 <out> <size> <blocks_per_group>"
    exit 1
fi

OUT=$1
SIZE=$2
BPG=$3

PATH="$PATH:/usr/sbin:/sbin"

mkdir -p "$(dirname "$OUT")"
rm -f "$OUT"
truncate -s "$SIZE" "$OUT"

# disable extra ext4 features we dont support
mkfs.ext4 -q -F -b 4096 -I 256 -g "$BPG" -L dstn \
    -O ^dir_index,^flex_bg,^64bit,^resize_inode,^ext_attr,^orphan_file,^inline_data,^fast_commit,^metadata_csum_seed \
    -E lazy_itable_init=0,lazy_journal_init=0,root_owner="$(id -u):$(id -g)" \
    "$OUT"

e2fsck -fn "$OUT" > /dev/null 2>&1
echo "created $OUT ($SIZE, $BPG blocks per group)"
