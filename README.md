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

Options: `-o ro` (or `-r`) opens the image read-only. `EXT4FUSE_LOG=1` prints info logs,
`EXT4FUSE_LOG=2` debug logs, to stderr. `EXT4FUSE_EAGER_CHECKPOINT=1` checkpoints after every
operation.

At mount the daemon validates the superblock (and restores it from a backup group if it is
damaged), loads the group descriptors, replays the journal if it is not empty, and finishes the
inodes left on the orphan list. Every operation is one journal transaction.

## Tools

```console
./build/debug/ext4inspect IMG sb                 # superblock; also: group N, inode N, extents N, dir N, block N
./build/debug/ext4backup save IMG OUT.bkp        # bitmap-guided backup: only used blocks
./build/debug/ext4backup restore OUT.bkp NEW.img
```

Run the tools only on an image that is not mounted.

## Demo

```console
make && scripts/demo.sh                          # press Enter between steps
DEMO_NOPAUSE=1 MODE=release scripts/demo.sh      # after make release, without pauses
```

The demo creates an image, mounts it, runs file operations, kills the daemon after a write,
shows the journal replay on the next mount, zeroes the primary superblock and mounts again,
and saves and restores a backup. `e2fsck -fn` checks the image after each step.

## Release check

```console
make release && make MODE=release test check     # the same tests on the optimised build (CI runs both)
```
