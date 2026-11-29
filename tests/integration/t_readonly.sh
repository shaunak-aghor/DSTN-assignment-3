#!/usr/bin/env bash
# Read-only mount (issue #21): build an image with debugfs, mount it, and compare
# every name, inode number, size, mode, link count, file content and symlink target
# with what debugfs reports for the same image.
source "$(dirname "$0")/lib.sh"

img=$(fresh_image)
data="$WORK_DIR/data"
mkdir -p "$data"

# Source files: small, large (several extents) and sparse (depth-1 extent tree).
echo "hello from a small file" >"$data/small.txt"
head -c 3000000 /dev/urandom >"$data/large.bin"
python3 - "$data/sparse.bin" <<'EOF'
import sys
with open(sys.argv[1], "wb") as f:
    for i in range(8):
        f.seek(i * 1024 * 1024)
        f.write(bytes([i + 1]) * 4096)
    f.truncate(9 * 1024 * 1024)
EOF
long_target="docs/notes/$(printf 'x%.0s' $(seq 1 100))"

debugfs -w -f - "$img" >/dev/null 2>&1 <<EOF
mkdir docs
mkdir docs/notes
mkdir empty
write $data/small.txt docs/notes/small.txt
write $data/large.bin docs/large.bin
write $data/sparse.bin sparse.bin
symlink fast docs/notes/small.txt
symlink slow $long_target
symlink dirlink docs
ln docs/notes/small.txt hardlink.txt
EOF
# debugfs "ln" does not change the link count; set it as the kernel would.
small_ino=$(debugfs_ino "$img" /docs/notes/small.txt)
debugfs -w -R "sif <$small_ino> links_count 2" "$img" >/dev/null 2>&1
assert_fsck_clean "$img"

# Mounted read-only on purpose: this test checks reading, and that writes are refused.
mount_fs "$img" -o ro

# 1. Every path: inode number, type, size, mode and link count equal debugfs.
count=0
while IFS= read -r -d '' path; do
    rel=${path#"$MNT"}
    [ -n "$rel" ] || rel=/
    ino=$(stat -c %i "$path")
    expected_ino=$(debugfs_ino "$img" "$rel")
    [ "$ino" = "$expected_ino" ] || fail "$rel: inode $ino, debugfs $expected_ino"

    dstat=$(debugfs -R "stat $(debugfs_quote "$rel")" "$img" 2>/dev/null)
    size=$(stat -c %s "$path")
    links=$(stat -c %h "$path")
    mode=$(stat -c %a "$path")
    expected_size=$(echo "$dstat" | sed -n 's/.*Size: \([0-9]*\).*/\1/p' | head -1)
    expected_links=$(echo "$dstat" | sed -n 's/^Links: \([0-9]*\).*/\1/p')
    expected_mode=$(echo "$dstat" | sed -n 's/.*Mode: *0*\([0-7]*\).*/\1/p')
    [ "$size" = "$expected_size" ] || fail "$rel: size $size, debugfs $expected_size"
    [ "$links" = "$expected_links" ] || fail "$rel: links $links, debugfs $expected_links"
    [ "$mode" = "$expected_mode" ] || fail "$rel: mode $mode, debugfs $expected_mode"
    count=$((count + 1))
done < <(find "$MNT" -print0 2>/dev/null)
# lost+found (mode 0700, owner root) is not entered: default_permissions refuses it.
[ "$count" -ge 12 ] || fail "only $count paths found"

# 2. The directory listing equals the one of debugfs (names only, without . and ..).
ours=$(ls -A "$MNT/docs" | sort | tr '\n' ' ')
theirs=$(debugfs -R "ls docs" "$img" 2>/dev/null | tr -s ' ' '\n' | grep -v '^$' \
         | grep -v '^(' | grep -v '^[0-9]*$' | grep -vx '\.' | grep -vx '\.\.' | sort | tr '\n' ' ')
[ "$ours" = "$theirs" ] || fail "ls docs: '$ours', debugfs '$theirs'"

# 3. File contents: byte for byte equal to the source and to debugfs.
cmp "$MNT/docs/notes/small.txt" "$data/small.txt" || fail "small.txt differs"
cmp "$MNT/docs/large.bin" "$data/large.bin" || fail "large.bin differs"
cmp "$MNT/sparse.bin" "$data/sparse.bin" || fail "sparse.bin differs"
cmp "$MNT/hardlink.txt" "$data/small.txt" || fail "hardlink.txt differs"
assert_debugfs_cat "$img" /docs/large.bin "$MNT/docs/large.bin"

# One 20-byte read at an unaligned offset that crosses a block boundary (direct_io).
dd if="$MNT/docs/large.bin" bs=20 skip=4090 count=1 iflag=skip_bytes status=none >"$WORK_DIR/part.ours"
dd if="$data/large.bin" bs=20 skip=4090 count=1 iflag=skip_bytes status=none >"$WORK_DIR/part.src"
cmp "$WORK_DIR/part.ours" "$WORK_DIR/part.src" || fail "unaligned read differs"

# 4. Symbolic links: targets, and paths that go through them.
[ "$(readlink "$MNT/fast")" = "docs/notes/small.txt" ] || fail "readlink fast"
[ "$(readlink "$MNT/slow")" = "$long_target" ] || fail "readlink slow"
cmp "$MNT/fast" "$data/small.txt" || fail "reading through fast link"
cmp "$MNT/dirlink/notes/small.txt" "$data/small.txt" || fail "reading through dirlink"

# 5. Errors and the read-only mount.
if ls "$MNT/missing" >/dev/null 2>&1; then
    fail "missing path exists"
fi
if touch "$MNT/new" 2>/dev/null; then
    fail "writing to a read-only mount succeeded"
fi

unmount_fs
assert_fsck_clean "$img"
pass
