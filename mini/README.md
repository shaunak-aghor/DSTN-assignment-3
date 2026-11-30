# mini ext4fuse

A small version of the ext4 FUSE file system: same on-disk format, simpler code.

```
mini/
├── Makefile
├── include/
│   ├── ext4.h          on-disk constants, field helpers, shared state
│   ├── disk.h
│   ├── journal.h
│   ├── dir.h
│   └── ops.h
└── src/
    ├── disk.c          CRC32C, superblock (restore from the group 1 backup), descriptors,
    │                   inodes, bitmaps, block and inode allocation, extents
    ├── journal.c       transactions, JBD2 commit, checkpoint, recovery at mount
    ├── dir.c           directory entries and path lookup
    ├── ops.c           getattr, read, write, truncate, create, mkdir, unlink, rmdir,
    │                   rename, link, symlink, readlink, chmod, chown, utimens
    ├── main.c          FUSE callbacks, logging, main -> build/ext4fuse
    └── ext4backup.c    backup of the used blocks -> build/ext4backup
```

## 1. Install the tools (once)

```console
sudo apt install build-essential libfuse3-dev fuse3 e2fsprogs
```

## 2. Build: what `make` does

`make` runs three commands. You can type them yourself:

```console
mkdir -p build
gcc -Wall -O2 -D_FILE_OFFSET_BITS=64 -Iinclude -I/usr/include/fuse3 -o build/ext4fuse \
    src/main.c src/ops.c src/dir.c src/journal.c src/disk.c -lfuse3
gcc -Wall -O2 -Iinclude -o build/ext4backup src/ext4backup.c src/journal.c src/disk.c
```

- The first builds the FUSE daemon `build/ext4fuse`. `-Iinclude` finds our headers,
  `-I/usr/include/fuse3` finds `fuse.h`, `-lfuse3` links libfuse, and `-D_FILE_OFFSET_BITS=64`
  allows offsets past 2 GiB.
- The second builds the backup tool `build/ext4backup`. It does not need FUSE.

## 3. Make an image: what `make image` does

`make image` runs `../scripts/mkimg.sh test.img 128M 8192`. By hand that is:

```console
truncate -s 128M test.img
mkfs.ext4 -q -F -b 4096 -I 256 -g 8192 -L dstn \
  -O ^dir_index,^flex_bg,^64bit,^resize_inode,^ext_attr,^orphan_file,^inline_data,^fast_commit,^metadata_csum_seed \
  -E lazy_itable_init=0,lazy_journal_init=0,root_owner=$(id -u):$(id -g) \
  test.img
e2fsck -fn test.img
```

- `truncate` makes an empty 128 MiB file.
- `mkfs.ext4` writes an ext4 file system into it: 4 KiB blocks (`-b`), 256-byte inodes (`-I`),
  8192 blocks per group (`-g`, so 4 groups, with superblock backups in groups 1 and 3).
  `-O ^feature` turns off the features this code does not implement. `root_owner` makes you
  the owner of `/`, so you can create files without sudo.
- `e2fsck -fn` checks the new image (`-f` force, `-n` change nothing).

To look inside: `dumpe2fs -h test.img` (superblock), `debugfs -R "ls -l /" test.img` (files).

## 4. Clean: what `make clean` does

```console
rm -rf build test.img
```

## 5. Mount

```console
mkdir -p mnt
./build/ext4fuse test.img mnt -f
```

- `test.img` is the image, `mnt` the empty directory where the files appear.
- `-f` keeps the daemon in the foreground, so its log is printed in this terminal. Stop it with
  `fusermount3 -u mnt` from another terminal (or Ctrl-C here).
- Without `-f` the daemon runs in the background and the log is lost.
- `-d` also prints every request the kernel sends (very verbose).

The daemon checks the superblock and the journal before mounting. The log starts like this:

```
superblock: magic 0xEF53 found, checksum ok, 32768 blocks, 4 groups, 26605 free blocks, 32757 free inodes
journal: magic 0xC03B3998 found, 4096 blocks
journal: log is empty, nothing to replay
mount: ready
```

## 6. Use it and watch the log

In a second terminal:

```console
mkdir mnt/docs
echo hi > mnt/docs/a.txt
cat mnt/docs/a.txt
ln -s docs/a.txt mnt/link
mv mnt/docs/a.txt mnt/docs/b.txt
chmod 600 mnt/docs/b.txt
rm mnt/docs/b.txt
rmdir mnt/docs
df -h mnt
```

The first terminal shows each operation, its result, and the journal transaction that saved it:

```
journal: transaction 1 committed and checkpointed (7 blocks)
create directory /docs: ok
journal: transaction 2 committed and checkpointed (5 blocks)
create file /docs/a.txt: ok
journal: transaction 3 committed and checkpointed (4 blocks)
write 3 bytes to /docs/a.txt at offset 0
open file /docs/a.txt: ok
read 3 bytes from /docs/a.txt at offset 0
symlink /link -> docs/a.txt
...
remove directory /docs: ok
```

A failed operation prints the reason, for example `remove directory /docs: Directory not empty`,
and `journal: operation failed, N changed blocks dropped`: nothing of it reaches the disk.

## 7. Unmount and check

```console
fusermount3 -u mnt
e2fsck -fn test.img
```

The daemon prints `unmount: image closed cleanly`, and `e2fsck` must report no errors.

## 8. Crash and recovery

Every operation is written to the journal first, then to its real place, then the journal is
marked empty. To see a crash, kill the daemon while it works:

```console
./build/ext4fuse test.img mnt -f &
cp -r /usr/include/linux mnt/ &
sleep 1; kill -9 %1               # the daemon dies without unmounting
fusermount3 -u mnt                # remove the dead mount
debugfs -R logdump test.img       # "Journal starts at block 0" = log empty, else a transaction is waiting
./build/ext4fuse test.img mnt -f        # the next mount replays the log if needed
```

If the kill came between the commit and the checkpoint, the mount prints
`journal: log is not empty ... recovering` and `journal: replayed transaction N (M blocks)`.
Either way `e2fsck -fn test.img` is clean after the next unmount.

## 9. Superblock restore

```console
dd if=/dev/zero of=test.img bs=1024 seek=1 count=1 conv=notrunc    # destroy the superblock
e2fsck -fn test.img                                                # now reports a bad superblock
./build/ext4fuse test.img mnt -f
```

The log shows `superblock: bad magic number or checksum, looking for a backup` and
`superblock restored from the backup in group 1`, and the files are all there.

## 10. Backup

Unmount first, then:

```console
./build/ext4backup save test.img test.bkp       # prints "saved N of 32768 blocks"
ls -l test.img test.bkp                   # the backup holds only the used blocks
./build/ext4backup restore test.bkp copy.img
e2fsck -fn copy.img
debugfs -R "ls -l /" copy.img
```

`save` refuses an image whose journal is not empty: mount and unmount it once first.

## Problems

| Message | Fix |
|---|---|
| `fuse.h: No such file or directory` | `sudo apt install libfuse3-dev` |
| `cannot mount test.img` | read the log lines above it; `e2fsck -fn test.img` |
| `Transport endpoint is not connected` | the daemon died: `fusermount3 -u mnt` |
| `Device or resource busy` | a shell is inside `mnt`: `cd` out, then unmount |

## Limits

- 4 KiB blocks and 256-byte inodes only (the format `make image` creates).
- At most 4 extents per file (no extent tree), so large fragmented files fail with `EFBIG`.
- New symlinks up to 59 characters.
- The log holds at most one transaction; recovery replays only this program's log.
- No orphan list and no revoke records.
