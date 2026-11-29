#!/usr/bin/env bash
# Journal and checkpoint (issues #35, #36, #37).
#  1. A crash (kill -9) leaves our transactions in the log; the home blocks still have
#     the old state; e2fsck replays our log and the result is clean and complete.
#  2. A clean unmount checkpoints: the log is empty and the recover flag is clear.
#  3. Many operations fill the log; checkpoints happen while mounted.
source "$(dirname "$0")/lib.sh"

# Wait for the daemon to die after kill -9 and remove the dead mount.
crash_daemon() {
    kill -9 "$DAEMON_PID"
    wait "$DAEMON_PID" 2>/dev/null || true
    DAEMON_PID=""
    fusermount3 -u "$MNT" 2>/dev/null || fusermount3 -uz "$MNT"
}

# --- 1. crash, logdump, replay by e2fsck -----------------------------------------
img=$(fresh_image)
mount_fs "$img"
mkdir "$MNT/docs"
printf 'journaled\n' >"$MNT/docs/a.txt"
ln -s docs/a.txt "$MNT/link"
crash_daemon

dump=$(debugfs -R logdump "$img" 2>/dev/null)
commits=$(echo "$dump" | grep -c "type 2 (commit block)")
# mkdir, create, write and symlink: one transaction each (2.3).
[ "$commits" -eq 4 ] || fail "expected 4 committed transactions, logdump shows $commits"
echo "$dump" | grep -q "No magic number" || fail "logdump did not find the end of the log"
[ -z "$(debugfs_ino "$img" /docs)" ] || fail "home blocks changed before the checkpoint"
dumpe2fs -h "$img" 2>/dev/null | grep -q needs_recovery || fail "recover flag not set while mounted"

e2fsck -fy "$img" >/dev/null 2>&1 || true
assert_fsck_clean "$img"
printf 'journaled\n' >"$WORK_DIR/a.txt"
assert_debugfs_cat "$img" /docs/a.txt "$WORK_DIR/a.txt"
assert_debugfs_type "$img" /link symlink

# --- 2. clean unmount: checkpoint, empty log ---------------------------------------
img=$(fresh_image)
mount_fs "$img"
mkdir "$MNT/d"
printf 'x' >"$MNT/d/f"
unmount_fs
assert_fsck_clean "$img"
debugfs -R logdump "$img" 2>/dev/null | grep -q "Journal starts at block 0" \
    || fail "log not empty after a clean unmount"
if dumpe2fs -h "$img" 2>/dev/null | grep -q needs_recovery; then
    fail "recover flag still set after a clean unmount"
fi
assert_debugfs_type "$img" /d/f regular

# --- 3. fill the log: checkpoints while mounted -----------------------------------
img=$(fresh_image)
mount_fs "$img"
for i in $(seq 1 400); do
    printf '%s' "$i" >"$MNT/file_$i"
done
rm "$MNT"/file_1*
log_copy="$WORK_DIR/daemon_fill.log"
unmount_fs
cp "$DAEMON_LOG" "$log_copy"
assert_fsck_clean "$img"
# 800 transactions do not fit in a 1024-block log: at least one checkpoint while
# mounted, plus the one at unmount.
checkpoints=$(grep -c "checkpoint wrote" "$log_copy" || true)
[ "$checkpoints" -ge 2 ] || fail "expected checkpoints while mounted, found $checkpoints"
[ "$(debugfs -R 'ls /' "$img" 2>/dev/null | grep -o 'file_[0-9]*' | wc -l)" = 289 ] \
    || fail "wrong number of files after the checkpoints"
pass
