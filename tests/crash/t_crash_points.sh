#!/usr/bin/env bash
# Crash scenarios for one transaction (issue #40, presentation 2.5, cases A to E).
# For each crash point: run one operation, let the daemon exit at that point, mount
# again (recovery), and check that the image is clean and the operation is either
# fully present or fully absent, as the presentation's table says.
source "$(dirname "$0")/../integration/lib.sh"

# run_case POINT COUNT EAGER EXPECT OPERATION...
#   POINT/COUNT: where to crash; EAGER=1 checkpoints after every commit;
#   EXPECT: present or absent (is /a there after recovery?).
run_case() {
    local point=$1
    local count=$2
    local eager=$3
    local expect=$4
    local img
    shift 4

    img=$(fresh_image)
    EXT4FUSE_CRASH_AT=$point EXT4FUSE_CRASH_COUNT=$count EXT4FUSE_EAGER_CHECKPOINT=$eager \
        mount_fs "$img"
    "$@" 2>/dev/null || true

    # The daemon must have exited at the crash point.
    wait "$DAEMON_PID" 2>/dev/null || true
    DAEMON_PID=""
    grep -q "crash test: exiting at '$point'" "$DAEMON_LOG" || fail "$point: no crash happened"
    fusermount3 -u "$MNT" 2>/dev/null || fusermount3 -uz "$MNT"

    # Mount again: recovery replays the log (2.5); unmount cleanly.
    mount_fs "$img"
    unmount_fs
    assert_fsck_clean "$img"

    if [ "$expect" = present ]; then
        assert_debugfs_type "$img" /a directory
    else
        [ -z "$(debugfs_ino "$img" /a)" ] || fail "$point: /a exists but must be absent"
    fi
    echo "  $point: ok ($expect)"
}

# One transaction: mkdir /a. It is the first commit after mounting.
run_case data             1 0 absent  mkdir "$MNT/a"   # A: new data only
run_case descriptor       1 0 absent  mkdir "$MNT/a"   # B: copies, no commit
run_case commit           1 0 present mkdir "$MNT/a"   # C: complete in the log
run_case checkpoint_home  1 1 present mkdir "$MNT/a"   # D: homes partly written
run_case checkpoint_jsb   1 1 present mkdir "$MNT/a"   # homes done, s_start not reset
run_case after_checkpoint 1 1 present mkdir "$MNT/a"   # E: log empty

# A later transaction: mkdir /a, then a file; crash at the commit of the third one
# (mkdir, create, write). Everything before it must be there too.
img=$(fresh_image)
EXT4FUSE_CRASH_AT=descriptor EXT4FUSE_CRASH_COUNT=3 mount_fs "$img"
mkdir "$MNT/a" && printf 'data' >"$MNT/a/f" 2>/dev/null || true
wait "$DAEMON_PID" 2>/dev/null || true
DAEMON_PID=""
fusermount3 -u "$MNT" 2>/dev/null || fusermount3 -uz "$MNT"
mount_fs "$img"
unmount_fs
assert_fsck_clean "$img"
assert_debugfs_type "$img" /a/f regular
# The write's transaction had no commit: the file exists (create) but is empty.
[ "$(debugfs -R "stat /a/f" "$img" 2>/dev/null | sed -n 's/.*Size: \([0-9]*\).*/\1/p' | head -1)" = 0 ] \
    || fail "write without commit is visible"
echo "  third transaction without commit: ok"
pass
