#!/usr/bin/env bash
# rename through the mount (issue #32): same directory, across directories,
# replacing files and empty directories, and the error cases.
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
mount_fs "$img"

mkdir -p "$MNT/a/sub" "$MNT/b" "$MNT/empty"
printf 'one' >"$MNT/a/f1"
printf 'two' >"$MNT/a/f2"
printf 'keep' >"$MNT/b/target"
ino_f1=$(stat -c %i "$MNT/a/f1")

# Same directory: the name changes, the inode stays.
mv "$MNT/a/f1" "$MNT/a/renamed"
[ "$(stat -c %i "$MNT/a/renamed")" = "$ino_f1" ] || fail "inode changed"
[ ! -e "$MNT/a/f1" ] || fail "old name still exists"

# Across directories, replacing an existing file (its inode is freed).
mv "$MNT/a/f2" "$MNT/b/target"
[ "$(cat "$MNT/b/target")" = two ] || fail "replaced file content"

# A directory to another parent: its ".." and both parents' link counts change.
links_a=$(stat -c %h "$MNT/a")
links_b=$(stat -c %h "$MNT/b")
mv "$MNT/a/sub" "$MNT/b/sub"
[ "$(stat -c %h "$MNT/a")" = $((links_a - 1)) ] || fail "links of a"
[ "$(stat -c %h "$MNT/b")" = $((links_b + 1)) ] || fail "links of b"
[ "$(stat -c %i "$MNT/b/sub/..")" = "$(stat -c %i "$MNT/b")" ] || fail ".. of moved dir"

# A directory replaces an empty directory.
mkdir "$MNT/b/sub/inner"
mv -T "$MNT/b/sub" "$MNT/empty"
[ -d "$MNT/empty/inner" ] || fail "directory did not replace the empty one"

# Errors.
if mv -T "$MNT/empty" "$MNT/empty/inner/x" 2>/dev/null; then fail "moved into itself"; fi
mkdir "$MNT/full" && printf 'x' >"$MNT/full/file"
if mv -T "$MNT/a" "$MNT/full" 2>/dev/null; then fail "replaced a non-empty directory"; fi
if mv -T "$MNT/a/renamed" "$MNT/full" 2>/dev/null; then fail "file replaced a directory"; fi
if mv "$MNT/missing" "$MNT/x" 2>/dev/null; then fail "renamed a missing name"; fi

# Two names of one inode: rename of one onto the other does nothing.
# mv refuses "the same file" itself, so call rename(2) directly; it must succeed.
ln "$MNT/a/renamed" "$MNT/a/hard"
python3 -c 'import os, sys; os.rename(sys.argv[1], sys.argv[2])' \
    "$MNT/a/hard" "$MNT/a/renamed" || fail "same-inode rename failed"
[ -e "$MNT/a/hard" ] || fail "same-inode rename removed the old name"
[ "$(stat -c %h "$MNT/a/renamed")" = 2 ] || fail "hard-link rename changed the count"

# A trailing slash requires a directory.
if mv -T "$MNT/a/renamed/" "$MNT/a/y" 2>/dev/null; then fail "renamed a file named with a slash"; fi
if python3 -c 'import os, sys; os.rename(sys.argv[1], sys.argv[2])' \
    "$MNT/a/renamed" "$MNT/a/y/" 2>/dev/null; then fail "file renamed to a name with a slash"; fi

unmount_fs
assert_fsck_clean "$img"
[ "$(debugfs_ino "$img" /a/renamed)" = "$ino_f1" ] || fail "debugfs: /a/renamed"
assert_debugfs_type "$img" /empty/inner directory
[ -z "$(debugfs_ino "$img" /a/sub)" ] || fail "debugfs still sees /a/sub"
pass
