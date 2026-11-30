# 6. Debugging

There are two kinds of bugs, and they need different tools:

- **The daemon misbehaves:** it crashes, hangs, or returns a wrong error. Use logs, `gdb` and
  sanitizers (Sections 6.1 to 6.4).
- **The image ends up wrong:** a bitmap bit is missing, a checksum is wrong, a directory entry has a
  bad `rec_len`. Use the e2fsprogs tools as a **reference** (Sections 6.5 to 6.7).

## 6.1 Our own log

Every callback logs one line on entry and the result on exit, to `stderr`, when the environment
variable `EXT4FUSE_LOG` is set. The planned format:

```console
A$ EXT4FUSE_LOG=1 ./build/debug/ext4fuse disk.img mnt -f -s
[ops] mkdir /docs mode=0755
[dir] add "docs" -> ino 12 in dir 2, block 1234 (split entry "lost+found")
[jnl] T5 commit: 4 blocks (1234, 2, 33, 37)
[ops] mkdir /docs -> 0
```

The log levels and the macro are defined in `include/log.h` (see `AGENTS.md`).

## 6.2 The kernel's view: `-d`

`-d` prints every FUSE request and reply (Chapter 2.3). Use it when you are not sure **which**
callback the kernel calls for a command, or with which arguments. For example, `echo hi > f` on a
new file should show a `LOOKUP` that fails with `ENOENT`, then `CREATE`, `WRITE`, `FLUSH` and
`RELEASE`.

```console
A$ ./build/debug/ext4fuse disk.img mnt -d -s 2> fuse.log
B$ echo hi > mnt/f ; fusermount3 -u mnt
A$ grep opcode fuse.log
```

From the program side, `strace` (install with `sudo apt install strace`) shows the system calls
and the errno that the program received:

```console
B$ strace -e trace=mkdir mkdir mnt/a/b
mkdir("mnt/a/b", 0777)                  = -1 ENOENT (No such file or directory)
```

## 6.3 gdb

Run the daemon itself under gdb, in the foreground and single-threaded:

```console
A$ gdb --args ./build/debug/ext4fuse disk.img mnt -f -s
(gdb) break dir_add
(gdb) run
B$ mkdir mnt/x                      # blocks: the daemon is stopped at the breakpoint
(gdb) bt
(gdb) print *de
(gdb) x/16xb buf + off             # raw bytes of a directory entry
(gdb) continue
```

While the daemon is stopped, the command in terminal B waits. That is expected. If you quit gdb,
the mount is left broken; see Section 6.8.

A crash (segmentation fault) inside gdb stops at the faulting line. Use `bt` to see the call chain.

## 6.4 Memory errors: sanitizers and valgrind

Debug builds use AddressSanitizer and UndefinedBehaviorSanitizer
(`-fsanitize=address,undefined`). They report out-of-bounds accesses, use after free and integer
overflow at the faulting line, which is the usual cause of corrupted images. The report goes to the
daemon's `stderr` in terminal A.

`valgrind` is an alternative for a non-sanitized build:

```console
A$ valgrind --leak-check=full ./build/debug/ext4fuse disk.img mnt -f -s
```

## 6.5 The reference tools

`e2fsprogs` reads and writes the same format. It is the reference for every result.

| Tool | Use |
|---|---|
| `e2fsck -fn disk.img` | Full check, **read-only** (`-n`): reports every inconsistency. Exit code 0 means clean. |
| `dumpe2fs -h disk.img` | Superblock fields |
| `dumpe2fs disk.img` | Every group: bitmap, inode table locations, free counts, flags |
| `debugfs -R "ls -l /docs" disk.img` | Directory listing with inode numbers |
| `debugfs -R "stat <12>" disk.img` | One inode: mode, size, links, flags, checksum, extent tree |
| `debugfs -R "ex <12>" disk.img` | Extent tree of inode 12 |
| `debugfs -R "bd 1234" disk.img` | Hex dump of block 1234 |
| `debugfs -R "icheck 1234" disk.img` | Which inode owns block 1234 |
| `debugfs -R "testb 1234" disk.img` | Is block 1234 marked used in the bitmap |
| `debugfs -R "logdump" disk.img` | Contents of the journal |
| `hexdump -C -s $((1024)) -n 256 disk.img` | Raw bytes at any byte offset |

Example output:

```console
$ debugfs -R "ls -l /" disk.img
      2   40755 (2)      0      0    4096 28-Nov-2026 00:26 .
      2   40755 (2)      0      0    4096 28-Nov-2026 00:26 ..
     11   40700 (2)      0      0   16384 28-Nov-2026 00:26 lost+found
     12   40755 (2)      0      0    4096 28-Nov-2026 00:26 docs
$ debugfs -R "stat <2>" disk.img | head -3
Inode: 2   Type: directory    Mode:  0755   Flags: 0x80000
Generation: 0    Version: 0x00000000:00000000
User:     0   Group:     0   Project:     0   Size: 4096
$ e2fsck -fn disk.img
Pass 1: Checking inodes, blocks, and sizes
Pass 2: Checking directory structure
Pass 3: Checking directory connectivity
Pass 4: Checking reference counts
Pass 5: Checking group summary information
disk.img: 12/8192 files (0.0% non-contiguous), 4627/32768 blocks
```

The `e2fsck` passes map directly to our layers: pass 1 checks inodes and extents (1.1, 1.3), pass 2
directory entries (1.4), pass 3 connectivity (`..`), pass 4 link counts (1.4), pass 5 bitmaps and
free counts (1.2).

## 6.6 The basic test: operation, then e2fsck

Every test follows the same cycle:

```console
$ cp tests/images/base.img /tmp/t.img                 # fresh copy, never the original
$ ./build/debug/ext4fuse /tmp/t.img mnt -f -s &
$ mkdir mnt/docs && echo hello > mnt/docs/a.txt      # the operations under test
$ fusermount3 -u mnt ; wait
$ e2fsck -fn /tmp/t.img                               # 1. image is consistent
$ debugfs -R "cat /docs/a.txt" /tmp/t.img             # 2. the content is right
hello
```

The second check reads the result **with a different implementation**. If `debugfs` sees the same
files as our daemon and `e2fsck` reports no error, the operation is correct.

We also test in the other direction: build an image with `debugfs -w` (or the kernel), and check
that our daemon reads it correctly.

```console
$ debugfs -w -R "mkdir docs" /tmp/t.img
$ debugfs -w -R "write /etc/services docs/services" /tmp/t.img
$ ./build/debug/ext4fuse /tmp/t.img mnt -f -s &
$ cmp mnt/docs/services /etc/services && echo same
```

## 6.7 Comparing with the real kernel driver

The Linux ext4 driver can mount the same image through a loop device. This needs `sudo`:

```console
$ sudo mount -o loop /tmp/t.img /mnt/ref
$ ls -li /mnt/ref ; sudo umount /mnt/ref
```

Use this only to compare behaviour, and never while our daemon has the image mounted.

## 6.8 Crash testing

The journal (2.3 to 2.5) is correct only if the image is consistent after a crash at **any** point.
A crash of our daemon is easy to cause:

```console
$ ./build/debug/ext4fuse /tmp/t.img mnt -f -s &
$ cp -r /usr/include/linux mnt/ &
$ sleep 0.3 ; kill -9 %1                    # crash in the middle of the copy
$ fusermount3 -u mnt                        # remove the dead mount
$ e2fsck -fn /tmp/t.img                     # usually reports errors: journal not replayed yet
$ ./build/debug/ext4fuse /tmp/t.img mnt -f -s &   # mount runs the recovery
$ fusermount3 -u mnt ; wait
$ e2fsck -fn /tmp/t.img                     # must be clean now
```

`kill -9` stops at a random point. We decided not to build a crash-injection test suite (issue
#40); `tests/integration/t_recovery.sh` checks recovery after `kill -9`, from a log written by
`debugfs`, with a destroyed commit block, and with a damaged log, and `scripts/demo.sh` shows it.

## 6.9 A broken mount

If the daemon crashed, or you quit gdb, the mount point stays in the mount table without a daemon:

```console
$ ls mnt
ls: cannot access 'mnt': Transport endpoint is not connected
$ fusermount3 -u mnt          # remove it
$ fusermount3 -uz mnt         # if it is still busy: lazy unmount
```

If `fusermount3 -u` says "Device or resource busy", a program (often a shell whose current
directory is inside `mnt`) still uses it. `cd` out, or use `-z`.

If a command hangs, the daemon is probably stopped in gdb or in an infinite loop. Interrupt the
daemon, or unmount with `-z`.
