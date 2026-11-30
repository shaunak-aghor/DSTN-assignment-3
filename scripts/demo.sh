#!/usr/bin/env bash
# Demo for the presentation: mount, file operations, a crash and its recovery,
# superblock restore, and the bitmap-guided backup. Each step pauses for Enter
# (set DEMO_NOPAUSE=1 to run straight through).
#
#   make && scripts/demo.sh            uses build/debug
#   MODE=release scripts/demo.sh       uses build/release
set -euo pipefail

cd "$(dirname "$0")/.."
BUILD="build/${MODE:-debug}"
DAEMON="$BUILD/ext4fuse"
BACKUP="$BUILD/ext4backup"
WORK=$(mktemp -d /tmp/ext4fuse-demo-XXXXXX)
MNT="$WORK/mnt"
IMG="$WORK/demo.img"
DAEMON_PID=""
E2FSCK=$(command -v e2fsck || echo /usr/sbin/e2fsck)
DEBUGFS=$(command -v debugfs || echo /usr/sbin/debugfs)

cleanup() {
    if mountpoint -q "$MNT" 2>/dev/null; then
        fusermount3 -u "$MNT" 2>/dev/null || fusermount3 -uz "$MNT"
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT

step() {
    echo
    echo "=== $* ==="
    if [ "${DEMO_NOPAUSE:-0}" != 1 ]; then
        read -r -p "(press Enter)" _
    fi
}

run() {
    echo "\$ $*"
    "$@"
}

mount_fs() {
    EXT4FUSE_LOG=1 "$DAEMON" "$IMG" "$MNT" -f -s 2>"$WORK/daemon.log" &
    DAEMON_PID=$!
    for _ in $(seq 1 50); do
        if mountpoint -q "$MNT"; then
            return 0
        fi
        sleep 0.1
    done
    echo "mount failed:" >&2
    cat "$WORK/daemon.log" >&2
    exit 1
}

unmount_fs() {
    fusermount3 -u "$MNT"
    wait "$DAEMON_PID" 2>/dev/null || true
    DAEMON_PID=""
}

crash_fs() {
    kill -9 "$DAEMON_PID"
    wait "$DAEMON_PID" 2>/dev/null || true
    DAEMON_PID=""
    fusermount3 -u "$MNT" 2>/dev/null || fusermount3 -uz "$MNT"
}

if [ ! -x "$DAEMON" ] || [ ! -x "$BACKUP" ]; then
    echo "build first: make (or make release and MODE=release)" >&2
    exit 2
fi
mkdir -p "$MNT"

step "1. Create a 128 MiB ext4 image with our feature set"
run scripts/mkimg.sh "$IMG" 128M 8192

step "2. Mount it with ext4fuse"
mount_fs
run df -h "$MNT"

step "3. File operations through the mount"
run mkdir -p "$MNT/docs/notes"
run sh -c "head -c 1000000 /dev/urandom > '$MNT/docs/big.bin'"
run sh -c "echo 'hello ext4' > '$MNT/docs/notes/hello.txt'"
run mv "$MNT/docs/notes" "$MNT/docs/renamed"
run ln "$MNT/docs/renamed/hello.txt" "$MNT/hard"
run ln -s docs/renamed/hello.txt "$MNT/soft"
run chmod 600 "$MNT/hard"
run ls -li "$MNT" "$MNT/docs" "$MNT/docs/renamed"
run cat "$MNT/soft"
cp "$MNT/docs/big.bin" "$WORK/big.copy"

step "4. Unmount and let e2fsck check the image"
unmount_fs
run "$E2FSCK" -fn "$IMG"

step "5. Crash: write, then kill -9 the daemon (no unmount, no checkpoint)"
mount_fs
run mkdir "$MNT/after-crash"
run sh -c "echo 'committed before the crash' > '$MNT/after-crash/file.txt'"
crash_fs
echo "daemon killed; the journal is not empty:"
"$DEBUGFS" -R logdump "$IMG" 2>/dev/null | head -5

step "6. Recovery: the next mount replays the journal"
mount_fs
grep -E "recovery" "$WORK/daemon.log" || true
run cat "$MNT/after-crash/file.txt"
unmount_fs
run "$E2FSCK" -fn "$IMG"

step "7. Superblock restore: zero the primary superblock and mount again"
run dd if=/dev/zero of="$IMG" bs=1024 seek=1 count=1 conv=notrunc status=none
mount_fs
grep -E "superblock restore" "$WORK/daemon.log" || true
run cmp "$MNT/docs/big.bin" "$WORK/big.copy"
unmount_fs
run "$E2FSCK" -fn "$IMG"

step "8. Bitmap-guided backup: only used blocks are saved"
run "$BACKUP" save "$IMG" "$WORK/demo.bkp"
run ls -l "$IMG" "$WORK/demo.bkp"
run "$BACKUP" restore "$WORK/demo.bkp" "$WORK/restored.img"
run "$E2FSCK" -fn "$WORK/restored.img"
run "$DEBUGFS" -R "cat /docs/renamed/hello.txt" "$WORK/restored.img"

echo
echo "Demo finished."
