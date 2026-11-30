#!/usr/bin/env bash
# Integration test for ext4backup save and restore (Issue #42).
source "$(dirname "$0")/lib.sh"

EXT4BACKUP="$BUILD/ext4backup"
img=$(fresh_image)
bkp="$WORK_DIR/backup.bkp"
restored="$WORK_DIR/restored.img"
payload="$WORK_DIR/payload.bin"

# Populate the image with a file using debugfs -w before taking the backup.
dd if=/dev/urandom bs=4096 count=12 status=none of="$payload"
debugfs -w -R "write $payload /hello.bin" "$img" >/dev/null 2>&1
assert_fsck_clean "$img"

"$EXT4BACKUP" save "$img" "$bkp"
[ -s "$bkp" ] || fail "backup file is empty"

img_size=$(stat -c %s "$img")
bkp_size=$(stat -c %s "$bkp")
if [ "$bkp_size" -ge $((img_size / 2)) ]; then
    fail "backup size ($bkp_size) is too large compared to image ($img_size)"
fi

"$EXT4BACKUP" restore "$bkp" "$restored"
assert_fsck_clean "$restored"

debugfs -R "cat /hello.bin" "$restored" > "$WORK_DIR/got.bin" 2>/dev/null
cmp -s "$payload" "$WORK_DIR/got.bin" || fail "restored file contents differ"
