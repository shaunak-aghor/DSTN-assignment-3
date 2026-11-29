#!/usr/bin/env bash
# The daemon mounts a copy of the base image, the root is a directory,
# and after unmounting the image is still clean.
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
mount_fs "$img"

[ -d "$MNT" ] || fail "mount point is not a directory"
ls "$MNT" >/dev/null || fail "ls on the mount failed"

unmount_fs
assert_fsck_clean "$img"
pass
