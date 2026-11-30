#!/usr/bin/env bash
# Orphan inodes (issue #39, presentation 2.5).
source "$(dirname "$0")/lib.sh"

free_inodes() {
    dumpe2fs -h "$1" 2>/dev/null | sed -n 's/^Free inodes:[[:space:]]*//p'
}

# --- 1. unlink while open: readable until the last close, then freed -------------
# libfuse (high-level API) renames the file to .fuse_hidden* and unlinks it at the
# last close; the inode is free afterwards.
img=$(fresh_image)
before=$(free_inodes "$img")
head -c 100000 /dev/urandom >"$WORK_DIR/data"
mount_fs "$img"
cp "$WORK_DIR/data" "$MNT/f"
exec 3<"$MNT/f"
rm "$MNT/f"
[ ! -e "$MNT/f" ] || fail "name still exists after rm"
cmp <(cat <&3) "$WORK_DIR/data" || fail "open file not readable after unlink"
exec 3<&-
unmount_fs
assert_fsck_clean "$img"
[ "$(free_inodes "$img")" = "$before" ] || fail "inode not freed at the last close"

# --- 2. an orphan list left on disk (here by a crash in the unit test's way) -------
# A deleted-but-open inode on the orphan list must be deleted by the next mount.
img=$(fresh_image)
before=$(free_inodes "$img")
debugfs -w -R "write $WORK_DIR/data g" "$img" >/dev/null 2>&1
ino=$(debugfs_ino "$img" /g)
debugfs -w -f - "$img" >/dev/null 2>&1 <<EOF2
unlink g
sif <$ino> links_count 0
sif <$ino> dtime 0
ssv last_orphan $ino
EOF2
cp "$img" "$WORK_DIR/reference.img"
e2fsck -fy "$WORK_DIR/reference.img" >/dev/null 2>&1 || true
mount_fs "$img"
unmount_fs
assert_fsck_clean "$img"
[ "$(free_inodes "$img")" = "$before" ] || fail "orphan not deleted at mount"
[ "$(free_inodes "$img")" = "$(free_inodes "$WORK_DIR/reference.img")" ] \
    || fail "free inodes differ from e2fsck's orphan processing"
grep -q "orphan inodes finished" "$DAEMON_LOG" || fail "no orphan cleanup in the log"

# --- 2b. a list of two: each inode is finished in its own transaction ---------------
img=$(fresh_image)
before=$(free_inodes "$img")
debugfs -w -R "write $WORK_DIR/data g1" "$img" >/dev/null 2>&1
debugfs -w -R "write $WORK_DIR/data g2" "$img" >/dev/null 2>&1
ino1=$(debugfs_ino "$img" /g1)
ino2=$(debugfs_ino "$img" /g2)
debugfs -w -f - "$img" >/dev/null 2>&1 <<EOF2
unlink g1
unlink g2
sif <$ino1> links_count 0
sif <$ino2> links_count 0
sif <$ino2> dtime 0
sif <$ino1> dtime $ino2
ssv last_orphan $ino1
EOF2
mount_fs "$img"
unmount_fs
assert_fsck_clean "$img"
[ "$(free_inodes "$img")" = "$before" ] || fail "orphan list of two not finished"
grep -q "2 orphan inodes finished" "$DAEMON_LOG" || fail "expected two orphans in the log"

# --- 3. an unfinished truncate (link count 1, blocks past i_size), as Linux leaves it
img=$(fresh_image)
debugfs -w -R "write $WORK_DIR/data t" "$img" >/dev/null 2>&1
ino=$(debugfs_ino "$img" /t)
debugfs -w -f - "$img" >/dev/null 2>&1 <<EOF2
sif <$ino> size 4096
sif <$ino> dtime 0
ssv last_orphan $ino
EOF2
mount_fs "$img"
unmount_fs
assert_fsck_clean "$img"
[ "$(debugfs -R "stat <$ino>" "$img" 2>/dev/null | sed -n 's/.*Blockcount: \([0-9]*\).*/\1/p')" = 8 ] \
    || fail "truncate orphan was not cut to one block"
head -c 4096 "$WORK_DIR/data" >"$WORK_DIR/first_block"
assert_debugfs_cat "$img" /t "$WORK_DIR/first_block"
pass
