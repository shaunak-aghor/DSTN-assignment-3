#!/usr/bin/env bash
# Helpers for integration tests (AGENTS.md, section 8).
#
# A test script sources this file, then for example:
#     img=$(fresh_image)
#     mount_fs "$img"
#     mkdir "$MNT/docs"
#     unmount_fs
#     assert_fsck_clean "$img"
#     assert_debugfs_type "$img" /docs directory
#
# make check sets BUILD (build directory) and BASE_IMG (clean test image).
# Every helper exits the script with status 1 on failure, so a failed check
# is never counted as a pass.

set -euo pipefail
# Keep "stop on error" inside $(...) too; bash turns it off there by default.
shopt -s inherit_errexit

BUILD=${BUILD:?BUILD must be set (make check sets it)}
BASE_IMG=${BASE_IMG:?BASE_IMG must be set (make check sets it)}
DAEMON="$BUILD/ext4fuse"

# The e2fsprogs tools live in /usr/sbin, which is not always on PATH.
PATH="$PATH:/usr/sbin:/sbin"

TEST_NAME=$(basename "$0" .sh)
WORK_DIR=$(mktemp -d "/tmp/ext4fuse-${TEST_NAME}-XXXXXX")
MNT="$WORK_DIR/mnt"
DAEMON_PID=""
DAEMON_LOG="$WORK_DIR/daemon.log"
mkdir -p "$MNT"

# Print a message and stop the test with a failure.
fail() {
    echo "FAIL [$TEST_NAME]: $*" >&2
    if [ -s "$DAEMON_LOG" ]; then
        echo "--- daemon log (last 20 lines) ---" >&2
        tail -n 20 "$DAEMON_LOG" >&2
    fi
    exit 1
}

# Always unmount and remove the work directory, also after a failure.
cleanup() {
    if mountpoint -q "$MNT" 2>/dev/null; then
        fusermount3 -u "$MNT" 2>/dev/null || fusermount3 -uz "$MNT" 2>/dev/null || true
    fi
    if [ -n "$DAEMON_PID" ]; then
        kill "$DAEMON_PID" 2>/dev/null || true
        wait "$DAEMON_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

# Copy the base image to a new file in the work directory and print its path.
# Called as img=$(fresh_image); a failure returns 1, which stops the caller.
fresh_image() {
    local img

    if ! img=$(mktemp "$WORK_DIR/image-XXXXXX.img"); then
        echo "FAIL [$TEST_NAME]: mktemp failed" >&2
        return 1
    fi
    if ! cp "$BASE_IMG" "$img"; then
        echo "FAIL [$TEST_NAME]: cannot copy $BASE_IMG" >&2
        return 1
    fi
    echo "$img"
}

# Start the daemon in the background on image $1 and wait until the mount exists.
# Extra arguments are passed to the daemon as FUSE options.
mount_fs() {
    local img=$1
    local tries=0
    shift

    EXT4FUSE_LOG=${EXT4FUSE_LOG:-1} "$DAEMON" "$img" "$MNT" -f "$@" >"$DAEMON_LOG" 2>&1 &
    DAEMON_PID=$!

    # Poll for the mount instead of sleeping a fixed time (no sleep-and-hope).
    while ! mountpoint -q "$MNT"; do
        if ! kill -0 "$DAEMON_PID" 2>/dev/null; then
            DAEMON_PID=""
            fail "daemon exited before the mount appeared"
        fi
        tries=$((tries + 1))
        if [ "$tries" -gt 100 ]; then
            fail "mount did not appear within 10 seconds"
        fi
        sleep 0.1
    done
}

# Unmount and wait for the daemon to exit; it must exit with status 0.
unmount_fs() {
    local status=0

    fusermount3 -u "$MNT" || fail "fusermount3 -u failed"
    wait "$DAEMON_PID" || status=$?
    DAEMON_PID=""
    if [ "$status" -ne 0 ]; then
        fail "daemon exited with status $status"
    fi
}

# e2fsck in read-only mode must report no problem (exit status 0).
assert_fsck_clean() {
    local img=$1
    local out

    if ! out=$(e2fsck -fn "$img" 2>&1); then
        echo "$out" >&2
        fail "e2fsck -fn reported problems in $img"
    fi
}

# Print path $1 as one debugfs argument: in double quotes, with every '"' doubled
# (the quoting rule of the debugfs command parser).
debugfs_quote() {
    local path=$1
    local escaped=${path//\"/\"\"}

    printf '"%s"' "$escaped"
}

# The content of file $2 in image $1, read by debugfs, must equal the file $3.
assert_debugfs_cat() {
    local img=$1
    local path=$2
    local expected_file=$3

    # debugfs prints nothing and exits 0 for a missing file, so check that it exists.
    assert_debugfs_type "$img" "$path" regular

    if ! debugfs -R "cat $(debugfs_quote "$path")" "$img" 2>/dev/null >"$WORK_DIR/debugfs.out"; then
        fail "debugfs cat $path failed"
    fi
    if ! cmp -s "$WORK_DIR/debugfs.out" "$expected_file"; then
        fail "debugfs cat $path differs from $expected_file"
    fi
}

# The type of path $2 in image $1, as shown by debugfs stat, must be $3
# (regular, directory or symlink).
assert_debugfs_type() {
    local img=$1
    local path=$2
    local expected=$3
    local actual

    actual=$(debugfs -R "stat $(debugfs_quote "$path")" "$img" 2>/dev/null | sed -n 's/.*Type: \([a-z]*\).*/\1/p')
    if [ "$actual" != "$expected" ]; then
        fail "debugfs: $path has type '$actual', expected '$expected'"
    fi
}

# Print the inode number of path $2 in image $1 as shown by debugfs.
debugfs_ino() {
    local img=$1
    local path=$2

    debugfs -R "stat $(debugfs_quote "$path")" "$img" 2>/dev/null | sed -n 's/^Inode: \([0-9]*\).*/\1/p'
}

# Report success; call at the end of every test.
pass() {
    echo "ok [$TEST_NAME]"
}
