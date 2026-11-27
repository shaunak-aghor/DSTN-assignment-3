# ext4 in user space (DSTN Assignment 3)

An ext4 file system implemented in user space with FUSE, following the design in the project
presentation: on-disk layout, allocation, extents, directories, CRC32C checksums, metadata backups,
JBD2 journaling, checkpointing and crash recovery.

- `docs/fuse-book/`: how FUSE works, how we mount and debug the file system
- `docs/PLAN.md`: repository layout and milestones
- `AGENTS.md`: coding rules

## Requirements

```console
sudo apt install libfuse3-dev fuse3 pkg-config build-essential gdb valgrind e2fsprogs
```

## Build and test

```console
make            # debug build -> build/debug/ (ext4fuse, tools, libext4core.a)
make release    # optimised build -> build/release/
make test       # unit tests
make images     # test images in tests/images/
make check      # integration tests (mount, operate, unmount, e2fsck)
make help       # all targets
```

## Run

```console
mkdir -p mnt
cp tests/images/base.img /tmp/t.img
./build/debug/ext4fuse /tmp/t.img mnt -f -s     # terminal A
ls -l mnt                                       # terminal B
fusermount3 -u mnt
```
