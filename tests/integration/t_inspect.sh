#!/usr/bin/env bash
# ext4inspect (issue #20) must agree with dumpe2fs and debugfs on the same image.
source "$(dirname "$0")/lib.sh"

INSPECT="$BUILD/ext4inspect"
img=$(fresh_image)
echo "inspect me" >"$WORK_DIR/f.txt"
debugfs -w -f - "$img" >/dev/null 2>&1 <<EOF
mkdir docs
write $WORK_DIR/f.txt docs/f.txt
EOF

# Value of a "Name: value" line of ext4inspect or dumpe2fs.
field() {
    sed -n "s/^$1:[[:space:]]*\\([^[:space:]]*\\).*/\\1/p" | head -1
}

# 1. Superblock fields equal dumpe2fs -h.
ours=$("$INSPECT" "$img" sb) || fail "ext4inspect sb failed"
theirs=$(dumpe2fs -h "$img" 2>/dev/null)
for name in "Inode count" "Block count" "Reserved block count" "Free blocks" "Free inodes" \
            "First block" "Block size" "Blocks per group" "Inodes per group" "First inode" \
            "Inode size" "Filesystem UUID"; do
    a=$(echo "$ours" | field "$name")
    b=$(echo "$theirs" | field "$name")
    [ -n "$a" ] && [ "$a" = "$b" ] || fail "sb '$name': ext4inspect '$a', dumpe2fs '$b'"
done

# 2. Group lines equal dumpe2fs: block range, bitmap and inode table locations.
groups=$(echo "$ours" | field "Groups")
dump=$(dumpe2fs "$img" 2>/dev/null)
for ((g = 0; g < groups; g++)); do
    ours_g=$("$INSPECT" "$img" group "$g") || fail "ext4inspect group $g failed"
    theirs_g=$(echo "$dump" | sed -n "/^Group $g:/,/^Group $((g + 1)):/p")
    range=$(echo "$ours_g" | sed -n 's/^Group [0-9]*: (Blocks \([0-9-]*\)).*/\1/p')
    echo "$theirs_g" | grep -q "(Blocks $range)" || fail "group $g: range $range"
    for what in "Block bitmap at" "Inode bitmap at" "Inode table at"; do
        a=$(echo "$ours_g" | sed -n "s/.*$what \\([0-9-]*\\).*/\\1/p")
        b=$(echo "$theirs_g" | sed -n "s/.*$what \\([0-9-]*\\).*/\\1/p")
        [ "$a" = "$b" ] || fail "group $g '$what': ext4inspect '$a', dumpe2fs '$b'"
    done
done

# 3. Inode fields equal debugfs stat.
ino=$(debugfs_ino "$img" /docs/f.txt)
ours_i=$("$INSPECT" "$img" inode "$ino") || fail "ext4inspect inode failed"
theirs_i=$(debugfs -R "stat <$ino>" "$img" 2>/dev/null)
for pattern in 's/.*Type: \([a-z]*\).*/\1/p' 's/.*Mode: *\([0-7]*\).*/\1/p' \
               's/.*Size: \([0-9]*\).*/\1/p' 's/^Links: \([0-9]*\).*/\1/p' \
               's/.*Flags: \(0x[0-9a-f]*\).*/\1/p'; do
    a=$(echo "$ours_i" | sed -n "$pattern" | head -1)
    b=$(echo "$theirs_i" | sed -n "$pattern" | head -1)
    [ -n "$a" ] && [ "$a" = "$b" ] || fail "inode $ino ($pattern): '$a' vs '$b'"
done

# 4. Extents and directory entries name the same blocks and names as debugfs.
"$INSPECT" "$img" extents "$ino" | grep -q "physical $(debugfs -R "bmap <$ino> 0" "$img" 2>/dev/null)-" \
    || fail "extents of inode $ino do not start at the block of debugfs bmap"
"$INSPECT" "$img" dir 2 | grep -q " docs$" || fail "dir 2 does not list docs"

# 5. Bad arguments give exit status 2.
status=0
"$INSPECT" "$img" inode notanumber >/dev/null 2>&1 || status=$?
[ "$status" -eq 2 ] || fail "bad argument: exit status $status, expected 2"
status=0
"$INSPECT" "$img" sb extra >/dev/null 2>&1 || status=$?
[ "$status" -eq 2 ] || fail "sb with an extra argument: exit status $status, expected 2"

# 6. A large uid is printed in full (low and high 16 bits).
debugfs -w -R "sif <$ino> uid 70000" "$img" >/dev/null 2>&1
"$INSPECT" "$img" inode "$ino" | grep -q "User: 70000 " || fail "uid 70000 not printed"

# 7. A damaged directory block is reported with exit status 1, not printed silently.
root_blk=$(debugfs -R "bmap <2> 0" "$img" 2>/dev/null)
printf '\x05\x00' | dd of="$img" bs=1 seek=$((root_blk * 4096 + 4)) conv=notrunc status=none
status=0
"$INSPECT" "$img" dir 2 >/dev/null 2>&1 || status=$?
[ "$status" -eq 1 ] || fail "damaged directory: exit status $status, expected 1"

pass
