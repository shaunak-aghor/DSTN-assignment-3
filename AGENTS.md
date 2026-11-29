# AGENTS.md

Instructions for everyone (people and AI agents) who writes code in this repository.

## 1. Project

An ext4 file system implemented in user space with FUSE (libfuse 3). It reads and writes an ext4
image file that is created by `mkfs.ext4`, and the result must stay a valid ext4 image for the
e2fsprogs tools. The design follows the presentation: Part 1 (layout, allocation,
extents, directories) and Part 2 (checksums and backups, bitmap backup, journaling, checkpointing,
crash recovery).

- The presentation: `docs/presentation/ext4_presentation.pdf` (LaTeX source in the same folder).
- Background on FUSE and the debugging workflow: `docs/fuse-book/`.
- Repository layout and milestones: `docs/PLAN.md`.

### The presentation is the specification

- **Always implement what the presentation describes**: the same on-disk structures, the same
  algorithms, the same order of steps, the same design choices (for example: linear directories,
  extent depth at most 1, one operation per transaction, quarantine of freed blocks instead of
  revoke records, the mount sequence of Section 2.5).
- Do not add features, optimisations or alternative algorithms that the presentation does not
  describe.
- If the presentation does not cover a detail, follow the ext4 documentation and the behaviour of
  `e2fsck`/`debugfs`, and write in a comment which source the code follows.
- If the code must differ from the presentation, discuss it first and note the reason in a comment
  and in `docs/PLAN.md`.

## 2. Language and build

- C11 (`-std=c11`), compiled with `gcc`. Only dependency: `libfuse3`.
- Warnings: `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`. Do not silence a warning with
  a cast unless the cast is correct; explain non-obvious casts in a comment.
- Debug build (default) uses `-O0 -g -fsanitize=address,undefined`.
- `make`, `make test` and `make check` must pass before every commit.

## 3. Architecture rules

- Layers, from top to bottom: FUSE glue, path, directory, file, allocation, metadata, block
  (presentation, "Software architecture"). **A layer calls only the layers below it.**
- Only `src/fuse/` may include `<fuse.h>`. Everything else is plain C and testable without mounting.
- Public functions are declared in `include/`. Functions used in one file only are `static`.
- All mount state is in one `struct fs` passed as the first argument. No global mutable variables.
- The daemon runs single-threaded (`-s`). Do not add locks or threads.

## 4. On-disk data

- On-disk structures are defined once, in `include/ext4_disk.h` and `include/jbd2_disk.h`, with
  fixed-width types (`uint32_t`, ...) and the field names of the ext4 documentation
  (`s_inodes_count`, `i_block`, `ee_len`, ...).
- **Never read an on-disk integer directly.** Use the helpers in `include/byteorder.h`:
  `le16(x)`, `le32(x)`, `set_le32(&x, v)` for ext4, and `be32(x)` for the journal (JBD2 is big-endian).
- Fields split into `_lo` and `_hi` are combined with helpers (`inode_size(ino)`,
  `sb_blocks_count(sb)`), never by hand at the call site.
- Check the size of every on-disk struct with `_Static_assert(sizeof(struct ...) == N, "...")`.
- Every metadata block that is modified gets its checksum recomputed just before it is written.
  Every metadata block that is read has its checksum verified.

## 5. Error handling

- Functions return `0` or a positive count on success and **`-errno`** on failure (`-ENOENT`,
  `-ENOSPC`, `-EIO`, ...). This is the convention of FUSE, so errors pass up unchanged.
- Check every return value. A corrupt structure or a checksum mismatch is `-EIO`, logged with the
  block or inode number. Never `abort()` or `exit()` because of the content of the image.
- A function that fails leaves the in-memory state as it was, or the open transaction is aborted.

## 6. Style

### Write simple, undergraduate-level code

The code must be easy to read for a student who knows basic C and has seen the presentation.

- **One step per line.** Do not combine several operations in one expression. Compute
  intermediate values in named local variables, in the same order as the steps in the presentation.
- No clever tricks: no nested ternary operators, no assignments inside conditions, no comma
  operators, no pointer arithmetic chains, no macros that hide control flow, no function pointers
  unless an interface needs them (FUSE callbacks, `dir_iterate`).
- Prefer plain `if`/`for`/`while` with clear conditions over compact expressions.
- Short functions that do one thing. If a function needs more than about 50 lines, split it into
  steps with descriptive names.
- Use basic principles only: arrays, structs, loops, functions. No external libraries apart from
  libfuse, no generic data structures that are not needed.

Example. Not like this:

```c
blk = le32(gd[(ino - 1) / ipg].bg_inode_table_lo) + ((ino - 1) % ipg) * isz / B;
```

But like this (presentation, "Locating inode n on disk"):

```c
uint32_t index_total = ino - 1;
uint32_t group = index_total / inodes_per_group;
uint32_t index = index_total % inodes_per_group;
uint32_t byte_offset = index * inode_size;
uint32_t table_start = gd_inode_table(fs, group);
uint32_t block = table_start + byte_offset / block_size;
uint32_t offset_in_block = byte_offset % block_size;
```

### Formatting and names

- 4-space indentation, no tabs, lines up to 100 characters, braces on the same line
  (`if (x) {`), and also around one-line bodies.
- Names: `snake_case`. Function names start with their module: `dir_add`, `ext_map`, `balloc_alloc`,
  `jnl_commit`. Constants and macros: `UPPER_CASE`.
- Units in names when they are not obvious: `blk` (block number), `ino` (inode number), `off`
  (byte offset), `lblk` (logical block in a file), `len` (count of blocks).
- One comment above each public function: what it does, the meaning of the arguments and the
  return value. Inside functions, comment the *reason*, not what the code says.
- Reference the presentation section or the ext4 documentation for format rules, for example
  `/* rec_len of the last entry reaches the end of the block (1.4) */`.

## 7. Logging

- Use `LOG_DEBUG`, `LOG_INFO`, `LOG_WARN`, `LOG_ERR` from `include/log.h`, never `printf`.
  Output goes to `stderr` and is enabled with `EXT4FUSE_LOG=1`.
- Every FUSE callback logs its arguments on entry and its result on exit.

## 8. Tests

- Every new function in a layer below FUSE gets a unit test in `tests/unit/`.
- Every new file operation gets an integration test in `tests/integration/`: mount a copy of the
  base image, run the operation, unmount, then `e2fsck -fn` must exit with 0 **and** `debugfs`
  must show the expected result.
- Never modify `tests/images/base.img`; tests work on a copy.
- A test that needs an image or another fixture **fails** when it is missing. Never `return`
  early without a failed `CHECK`: a skipped test counts as passed. `make test` creates the
  images before it runs the unit tests.
- Never run `debugfs -w`, `e2fsck` or the backup tool on an image while it is mounted.

## 9. Git

- One branch per feature, merged into `main` by pull request after review.
- Commit messages: imperative, with the layer as prefix, for example
  `dir: coalesce rec_len on remove`.
- Do not commit build output, images (`*.img`) or editor files.
