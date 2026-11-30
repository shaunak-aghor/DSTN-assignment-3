#!/usr/bin/env bash
# mkdir, rmdir and rm -r through the mount, with link counts (issue #30).
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
mount_fs "$img"

root_links=$(stat -c %h "$MNT")
mkdir -p "$MNT/a/b/c"
mkdir "$MNT/a/b2"

# A directory has 2 links plus one per subdirectory; the root gained one (1.4).
[ "$(stat -c %h "$MNT/a")" = 4 ] || fail "links of a: $(stat -c %h "$MNT/a")"
[ "$(stat -c %h "$MNT/a/b/c")" = 2 ] || fail "links of a/b/c"
[ "$(stat -c %h "$MNT")" = $((root_links + 1)) ] || fail "links of /"

# Errors: existing name, non-empty directory, rmdir of a file, mkdir in a file.
if mkdir "$MNT/a" 2>/dev/null; then fail "mkdir of an existing name"; fi
if rmdir "$MNT/a" 2>/dev/null; then fail "rmdir of a non-empty directory"; fi
printf 'x' >"$MNT/a/file"
if rmdir "$MNT/a/file" 2>/dev/null; then fail "rmdir of a file"; fi
if mkdir "$MNT/a/file/sub" 2>/dev/null; then fail "mkdir inside a file"; fi

# Many entries: the directory needs several blocks.
for i in $(seq 1 300); do
    printf '%s' "$i" >"$MNT/a/b2/entry_with_a_long_name_$i"
done
[ "$(ls "$MNT/a/b2" | wc -l)" = 300 ] || fail "300 entries"
[ "$(stat -c %s "$MNT/a/b2")" -gt 4096 ] || fail "a/b2 did not grow"

rmdir "$MNT/a/b/c"
[ "$(stat -c %h "$MNT/a/b")" = 2 ] || fail "links of a/b after rmdir"

unmount_fs
assert_fsck_clean "$img"
assert_debugfs_type "$img" /a/b2 directory
[ "$(debugfs -R "ls /a/b2" "$img" 2>/dev/null | grep -o 'entry_with_a_long_name_[0-9]*' | wc -l)" = 300 ] \
    || fail "debugfs does not list 300 entries"

# Remove everything again and check the image.
mount_fs "$img"
rm -r "$MNT/a"
[ "$(stat -c %h "$MNT")" = "$root_links" ] || fail "links of / after rm -r"
unmount_fs
assert_fsck_clean "$img"
[ -z "$(debugfs_ino "$img" /a)" ] || fail "debugfs still sees /a"
pass
