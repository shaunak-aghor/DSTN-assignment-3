#!/usr/bin/env bash
# chmod, chown, utimens and statfs through the mount (issue #33); compared with
# debugfs and dumpe2fs after unmounting.
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
mount_fs "$img"

printf 'x' >"$MNT/f"
mkdir "$MNT/d"
ln -s f "$MNT/l"

# chmod changes only the permission bits.
chmod 640 "$MNT/f"
chmod 1750 "$MNT/d"
[ "$(stat -c %a "$MNT/f")" = 640 ] || fail "mode of f"
[ "$(stat -c %a "$MNT/d")" = 1750 ] || fail "mode of d"
[ "$(stat -c %F "$MNT/f")" = "regular file" ] || fail "type of f changed"

# chown to the current owner and group works for a normal user.
chown "$(id -u):$(id -g)" "$MNT/f" || fail "chown to self"

# touch -d: times with nanoseconds, before 1970, and after 2038 (epoch bits).
touch -m -d '2001-02-03 04:05:06.123456789 UTC' "$MNT/f"
[ "$(TZ=UTC0 stat -c %y "$MNT/f")" = "2001-02-03 04:05:06.123456789 +0000" ] \
    || fail "mtime with ns: $(TZ=UTC0 stat -c %y "$MNT/f")"
touch -m -d '1965-01-01 00:00:00 UTC' "$MNT/d"
[ "$(stat -c %Y "$MNT/d")" = -157766400 ] || fail "mtime before 1970: $(stat -c %Y "$MNT/d")"
touch -a -d '2100-01-01 00:00:00 UTC' "$MNT/d"
[ "$(stat -c %X "$MNT/d")" = 4102444800 ] || fail "atime after 2038: $(stat -c %X "$MNT/d")"

# The symlink itself changes, not its target: chown -h and touch -h do not follow.
f_mtime=$(stat -c %Y "$MNT/f")
chown -h "$(id -u):$(id -g)" "$MNT/l" || fail "chown -h on the link"
touch -h -m -d '1999-09-09 09:09:09 UTC' "$MNT/l" || fail "touch -h on the link"
[ "$(stat -c %Y "$MNT/l")" = 936868149 ] || fail "mtime of the link: $(stat -c %Y "$MNT/l")"
[ "$(stat -c %Y "$MNT/f")" = "$f_mtime" ] || fail "touch -h changed the target"
[ "$(readlink "$MNT/l")" = f ] || fail "link target changed"

# statfs: df reports the superblock counts, which the allocator keeps up to date.
head -c 1000000 /dev/urandom >"$MNT/big"
df_free=$(stat -f -c %f "$MNT")
df_files=$(stat -f -c %d "$MNT")

unmount_fs
assert_fsck_clean "$img"

dstat=$(debugfs -R "stat /f" "$img" 2>/dev/null)
echo "$dstat" | grep -q "Mode:  0640" || fail "debugfs mode of f"
# 981173106 s = 0x3a7b8372; 123456789 ns << 2 = 0x1d6f3454
echo "$dstat" | grep -q "mtime: 0x3a7b8372:1d6f3454" || fail "debugfs mtime of f: $(echo "$dstat" | grep mtime)"
debugfs -R "stat /d" "$img" 2>/dev/null | grep -q "Mode:  01750" || fail "debugfs mode of d"
[ "$df_free" = "$(dumpe2fs -h "$img" 2>/dev/null | sed -n 's/^Free blocks:[[:space:]]*//p')" ] \
    || fail "df free blocks $df_free"
[ "$df_files" = "$(dumpe2fs -h "$img" 2>/dev/null | sed -n 's/^Free inodes:[[:space:]]*//p')" ] \
    || fail "df free inodes $df_files"
pass
