#!/usr/bin/env bash
# create, write, append, overwrite, truncate and unlink through the mount (issue #30).
# After unmounting, e2fsck must be clean and debugfs must read the same bytes.
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
src="$WORK_DIR/src"
mkdir -p "$src"
head -c 3000000 /dev/urandom >"$src/big.bin"
printf 'hello\n' >"$src/small.txt"

mount_fs "$img"

# Create and write, then append.
printf 'hello\n' >"$MNT/small.txt"
printf 'second line\n' >>"$MNT/small.txt"
printf 'second line\n' >>"$src/small.txt"
cmp "$MNT/small.txt" "$src/small.txt" || fail "small.txt after append"

# A large copy: one long extent when the disk has room for it.
cp "$src/big.bin" "$MNT/big.bin"
cmp "$MNT/big.bin" "$src/big.bin" || fail "big.bin after cp"

# Overwrite in the middle without truncating, across a block boundary.
printf 'XXXXXXXXXXXXXXXXXXXX' | dd of="$MNT/big.bin" bs=1 seek=8190 conv=notrunc status=none
printf 'XXXXXXXXXXXXXXXXXXXX' | dd of="$src/big.bin" bs=1 seek=8190 conv=notrunc status=none
cmp "$MNT/big.bin" "$src/big.bin" || fail "big.bin after overwrite"

# A sparse write far after the end leaves a hole that reads as zeros.
printf 'end' | dd of="$MNT/sparse.bin" bs=1 seek=5000000 status=none
[ "$(stat -c %s "$MNT/sparse.bin")" = 5000003 ] || fail "sparse.bin size"
[ "$(head -c 4096 "$MNT/sparse.bin" | tr -d '\0' | wc -c)" = 0 ] || fail "hole is not zero"

# Truncate down into a block, then up again: the cut part reads as zeros.
truncate -s 5000 "$MNT/big.bin"
truncate -s 9000 "$MNT/big.bin"
head -c 5000 "$src/big.bin" >"$src/expect.bin"
head -c 4000 /dev/zero >>"$src/expect.bin"
cmp "$MNT/big.bin" "$src/expect.bin" || fail "big.bin after truncate"

# Open with O_TRUNC empties the file.
printf 'new' >"$MNT/small.txt"
[ "$(cat "$MNT/small.txt")" = new ] || fail "O_TRUNC write"

# Unlink frees the inode and its blocks.
cp "$src/big.bin" "$MNT/gone.bin"
rm "$MNT/gone.bin"
[ ! -e "$MNT/gone.bin" ] || fail "gone.bin still exists"
if rm "$MNT/missing" 2>/dev/null; then
    fail "rm of a missing file succeeded"
fi

unmount_fs
assert_fsck_clean "$img"
assert_debugfs_cat "$img" /big.bin "$src/expect.bin"
printf 'new' >"$src/new.txt"
assert_debugfs_cat "$img" /small.txt "$src/new.txt"
[ -z "$(debugfs_ino "$img" /gone.bin)" ] || fail "debugfs still sees gone.bin"
pass
