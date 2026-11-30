#!/usr/bin/env bash
# Hard links and symbolic links through the mount (issue #31).
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
mount_fs "$img"

printf 'content\n' >"$MNT/file"
mkdir "$MNT/dir"

# ln: same inode, two links; both names read the same data.
ln "$MNT/file" "$MNT/dir/second"
[ "$(stat -c %i "$MNT/file")" = "$(stat -c %i "$MNT/dir/second")" ] || fail "different inodes"
[ "$(stat -c %h "$MNT/file")" = 2 ] || fail "link count is not 2"
cmp "$MNT/file" "$MNT/dir/second" || fail "contents differ"
if ln "$MNT/dir" "$MNT/dirlink" 2>/dev/null; then fail "hard link to a directory"; fi

# ln -s with a short (fast) and a long (slow) target.
long=$(printf 'dir/%s' "$(printf 'n%.0s' $(seq 1 120))")
ln -s file "$MNT/short"
ln -s "$long" "$MNT/long"
[ "$(readlink "$MNT/short")" = file ] || fail "readlink short"
[ "$(readlink "$MNT/long")" = "$long" ] || fail "readlink long"
cmp "$MNT/short" "$MNT/file" || fail "reading through the short link"

# Removing one of two names keeps the file.
rm "$MNT/file"
[ "$(stat -c %h "$MNT/dir/second")" = 1 ] || fail "link count after rm"
[ "$(cat "$MNT/dir/second")" = content ] || fail "content after rm of the first name"
if cat "$MNT/short" 2>/dev/null; then fail "dangling link can be read"; fi

unmount_fs
assert_fsck_clean "$img"
assert_debugfs_type "$img" /short symlink
assert_debugfs_type "$img" /long symlink
debugfs -R "stat /short" "$img" 2>/dev/null | grep -q 'Fast link dest: "file"' \
    || fail "debugfs does not see a fast link"
[ "$(debugfs -R "stat /dir/second" "$img" 2>/dev/null | sed -n 's/^Links: \([0-9]*\).*/\1/p')" = 1 ] \
    || fail "debugfs link count"
pass
