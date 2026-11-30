#!/usr/bin/env bash
# A damaged primary superblock is restored from a verified sparse-super backup.
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
dd if=/dev/zero of="$img" bs=1024 seek=1 count=1 conv=notrunc status=none

mount_fs "$img"
ls "$MNT" >/dev/null || fail "mount after superblock restoration failed"
unmount_fs

assert_fsck_clean "$img"
pass
