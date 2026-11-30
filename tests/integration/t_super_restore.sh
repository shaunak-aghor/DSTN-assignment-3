#!/usr/bin/env bash
# A damaged primary superblock is restored from a verified sparse-super backup (#41).
source "$(dirname "$0")/lib.sh"

# An image with some files, written through the daemon.
make_image() {
    local img
    img=$(fresh_image)
    mount_fs "$img"
    mkdir "$MNT/docs"
    cp "$WORK_DIR/data" "$MNT/docs/data.bin"
    printf 'hello\n' >"$MNT/hello.txt"
    unmount_fs
    echo "$img"
}

head -c 200000 /dev/urandom >"$WORK_DIR/data"
printf 'hello\n' >"$WORK_DIR/hello"

# --- 1. the primary superblock is zeroed (the slide's test) ------------------------
img=$(make_image)
dd if=/dev/zero of="$img" bs=1024 seek=1 count=1 conv=notrunc status=none
if e2fsck -fn "$img" >/dev/null 2>&1; then fail "the damaged image passes e2fsck"; fi

mount_fs "$img"
cmp "$MNT/docs/data.bin" "$WORK_DIR/data" || fail "file content after restore"
[ "$(cat "$MNT/hello.txt")" = hello ] || fail "small file after restore"
unmount_fs
assert_fsck_clean "$img"
assert_debugfs_cat "$img" /hello.txt "$WORK_DIR/hello"
[ "$(dumpe2fs -h "$img" 2>/dev/null | sed -n 's/^Filesystem magic number:[[:space:]]*//p')" = 0xEF53 ] \
    || fail "primary superblock not rewritten"

# --- 2. the primary descriptor table is damaged too: the backup copy is used ------
img=$(make_image)
dd if=/dev/zero of="$img" bs=1024 seek=1 count=1 conv=notrunc status=none
dd if=/dev/zero of="$img" bs=4096 seek=1 count=1 conv=notrunc status=none
mount_fs "$img"
cmp "$MNT/docs/data.bin" "$WORK_DIR/data" || fail "file content with the backup GDT"
unmount_fs
assert_fsck_clean "$img"

# --- 3. no valid backup: the mount fails cleanly -----------------------------------
img=$(fresh_image)
dd if=/dev/zero of="$img" bs=1024 seek=1 count=1 conv=notrunc status=none
for g in 1 3; do
    dd if=/dev/zero of="$img" bs=4096 seek=$((g * 8192)) count=1 conv=notrunc status=none
done
status=0
"$DAEMON" "$img" "$MNT" -f >/dev/null 2>&1 || status=$?
[ "$status" -ne 0 ] || fail "mounted an image without any valid superblock"
pass
