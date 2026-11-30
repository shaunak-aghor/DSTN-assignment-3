#!/usr/bin/env bash
# Journal recovery at mount (issue #38). The reference is e2fsck, which replays the
# same logs with its own implementation of JBD2.
source "$(dirname "$0")/lib.sh"

crash_daemon() {
    kill -9 "$DAEMON_PID"
    wait "$DAEMON_PID" 2>/dev/null || true
    DAEMON_PID=""
    fusermount3 -u "$MNT" 2>/dev/null || fusermount3 -uz "$MNT"
}

# Mount and unmount: the mount sequence replays the journal (2.5).
recover_with_daemon() {
    mount_fs "$1"
    unmount_fs
}

# Compare blocks [first, first + n) of two images.
same_blocks() {
    cmp -s <(dd if="$1" bs=4096 skip="$3" count="$4" status=none) \
           <(dd if="$2" bs=4096 skip="$3" count="$4" status=none)
}

# --- 1. our own log after a crash -------------------------------------------------
img=$(fresh_image)
head -c 300000 /dev/urandom >"$WORK_DIR/r.bin"
mount_fs "$img"
mkdir "$MNT/docs"
cp "$WORK_DIR/r.bin" "$MNT/docs/r.bin"
ln -s docs/r.bin "$MNT/link"
mv "$MNT/docs" "$MNT/docs2"
crash_daemon
recover_with_daemon "$img"
assert_fsck_clean "$img"
assert_debugfs_cat "$img" /docs2/r.bin "$WORK_DIR/r.bin"
assert_debugfs_type "$img" /link symlink
debugfs -R logdump "$img" 2>/dev/null | grep -q "Journal starts at block 0" || fail "log not empty"

# --- 2. a log written by debugfs (older tag format) with a revoke record -----------
img=$(fresh_image)
head -c 4096 /dev/zero | tr '\0' 'A' >"$WORK_DIR/blkA"
head -c 4096 /dev/zero | tr '\0' 'B' >"$WORK_DIR/blkB"
debugfs -w -f - "$img" >/dev/null 2>&1 <<EOF2
jo
jw -b 30000 $WORK_DIR/blkA
jw -b 30001 $WORK_DIR/blkB
jc
jo
jw -r 30001
jc
EOF2
cp "$img" "$WORK_DIR/reference.img"
e2fsck -fy "$WORK_DIR/reference.img" >/dev/null 2>&1 || true
recover_with_daemon "$img"
assert_fsck_clean "$img"
same_blocks "$img" "$WORK_DIR/reference.img" 30000 2 || fail "replay differs from e2fsck"
[ "$(dd if="$img" bs=4096 skip=30000 count=1 status=none | head -c 4)" = AAAA ] \
    || fail "block 30000 was not replayed"
[ "$(dd if="$img" bs=4096 skip=30001 count=1 status=none | tr -d '\0' | wc -c)" = 0 ] \
    || fail "revoked block 30001 was replayed"

# --- 3. the last transaction is incomplete: its commit block is destroyed ----------
img=$(fresh_image)
mount_fs "$img"
mkdir "$MNT/first"
mkdir "$MNT/second"
crash_daemon
last_commit=$(debugfs -R logdump "$img" 2>/dev/null \
              | sed -n 's/.*type 2 (commit block) at block \([0-9]*\).*/\1/p' | tail -1)
[ -n "$last_commit" ] || fail "no commit block in the log"
disk_block=$(debugfs -R "bmap <8> $last_commit" "$img" 2>/dev/null)
dd if=/dev/zero of="$img" bs=4096 seek="$disk_block" count=1 conv=notrunc status=none
cp "$img" "$WORK_DIR/reference.img"
e2fsck -fy "$WORK_DIR/reference.img" >/dev/null 2>&1 || true
recover_with_daemon "$img"
assert_fsck_clean "$img"
assert_debugfs_type "$img" /first directory
[ -z "$(debugfs_ino "$img" /second)" ] || fail "the incomplete transaction was replayed"
[ -z "$(debugfs_ino "$WORK_DIR/reference.img" /second)" ] || fail "e2fsck disagrees"

# A damaged log must not be half-replayed: the mount fails and the log stays.
log_kept() {
    ! debugfs -R logdump "$1" 2>/dev/null | grep -q "Journal starts at block 0"
}
crashed_image() {
    local img
    img=$(fresh_image)
    mount_fs "$img"
    mkdir "$MNT/a"
    crash_daemon
    echo "$img"
}

# --- 4. a logged copy in a committed transaction is damaged ------------------------
img=$(crashed_image)
# The first copy follows the first descriptor block.
desc_j=$(debugfs -R logdump "$img" 2>/dev/null \
         | sed -n 's/.*type 1 (descriptor block) at block \([0-9]*\).*/\1/p' | head -1)
[ -n "$desc_j" ] || fail "no descriptor block in the log"
copy_j=$((desc_j + 1))
disk_block=$(debugfs -R "bmap <8> $copy_j" "$img" 2>/dev/null)
printf 'XXXX' | dd of="$img" bs=1 seek=$((disk_block * 4096 + 100)) conv=notrunc status=none
if "$DAEMON" "$img" "$MNT" -f >/dev/null 2>&1; then fail "mounted with a damaged copy"; fi
log_kept "$img" || fail "the log was cleared after a damaged copy"

# --- 5. the journal superblock is damaged ------------------------------------------
img=$(crashed_image)
jsb_block=$(debugfs -R "bmap <8> 0" "$img" 2>/dev/null)
printf '\xff' | dd of="$img" bs=1 seek=$((jsb_block * 4096 + 0x18)) conv=notrunc status=none
if "$DAEMON" "$img" "$MNT" -f >/dev/null 2>&1; then fail "mounted with a damaged journal sb"; fi
cmp -s <(printf '\xff') <(dd if="$img" bs=1 skip=$((jsb_block * 4096 + 0x18)) count=1 \
    status=none) || fail "the damaged journal superblock was rewritten"
pass
