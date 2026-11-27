# 7. Daily workflow cheat sheet

## Once

```console
sudo apt install libfuse3-dev fuse3 pkg-config build-essential gdb valgrind e2fsprogs
make images                        # creates tests/images/base.img with mkfs.ext4
```

## Edit, build, test

```console
make                               # debug build with sanitizers -> build/debug/ext4fuse
make test                          # unit tests, no mount needed
make check                         # integration tests: mount, operate, unmount, e2fsck
```

## Run by hand (two terminals)

```console
A$ cp tests/images/base.img /tmp/t.img
A$ mkdir -p mnt
A$ EXT4FUSE_LOG=1 ./build/debug/ext4fuse /tmp/t.img mnt -f -s
B$ ls -li mnt ; mkdir mnt/d ; echo hi > mnt/d/f ; cat mnt/d/f
B$ fusermount3 -u mnt
A$ e2fsck -fn /tmp/t.img && debugfs -R "ls -l /d" /tmp/t.img
```

## When something is wrong

| Symptom | Command |
|---|---|
| Which callback runs? | `./build/debug/ext4fuse IMG mnt -d -s` |
| Which errno does the program get? | `strace -e trace=%file mkdir mnt/x` |
| Crash or wrong value in our code | `gdb --args ./build/debug/ext4fuse IMG mnt -f -s` |
| Image inconsistent | `e2fsck -fn IMG`, then `debugfs -R "stat <N>"`, `"ex <N>"`, `"bd B"` |
| Our view of a structure | `./build/debug/ext4inspect IMG inode 12` versus `debugfs -R "stat <12>" IMG` |
| `Transport endpoint is not connected` | `fusermount3 -u mnt` (or `-uz`) |
| `Device or resource busy` on unmount | `cd` out of `mnt`, then `fusermount3 -u mnt` |

## Rules

1. Never test on `tests/images/base.img` itself; copy it first.
2. Never run `debugfs -w`, `e2fsck` or `ext4backup` on a mounted image.
3. Always run the daemon with `-f -s` during development.
4. An operation is correct only if `e2fsck -fn` is clean **and** `debugfs` shows the expected
   result.
