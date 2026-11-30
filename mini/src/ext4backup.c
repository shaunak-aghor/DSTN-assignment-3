#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "disk.h"

// dump only allocated blocks: header followed by (blkno, 4k data) pairs
static int save(const char *image, const char *out)
{
    uint8_t bm[BS], blk[BS];
    uint32_t total, saved = 0;
    FILE *f;

    if (fs_load(image, 0) < 0) {
        fprintf(stderr, "cannot read %s\n", image);
        return 1;
    }

    iread(JOURNAL_INO, F.jinode);
    bread(bmap(F.jinode, 0), F.jsb);
    if (rb32(F.jsb, 28) != 0) {
        fprintf(stderr, "the journal is not empty: mount and unmount the image first\n");
        return 1;
    }

    f = fopen(out, "wb");
    if (!f) {
        return 1;
    }

    total = r32(F.sb, 4);
    fwrite("EXT4BKP1", 1, 8, f);
    fwrite(&total, 4, 1, f);

    for (uint32_t g = 0; g < F.groups; g++) {
        load_bitmap(g, 0, bm);
        for (uint32_t i = 0; i < F.bpg && g * F.bpg + i < total; i++) {
            uint32_t b = g * F.bpg + i;
            if (!(bm[i / 8] & (1u << (i % 8)))) {
                continue;
            }
            bread(b, blk);
            fwrite(&b, 4, 1, f);
            fwrite(blk, 1, BS, f);
            saved++;
        }
    }

    fclose(f);
    printf("saved %u of %u blocks\n", saved, total);
    return 0;
}

// restore image from backup file, everything else stays 0
static int restore(const char *backup, const char *image)
{
    uint8_t blk[BS];
    char magic[8];
    uint32_t total, b;
    FILE *f = fopen(backup, "rb");
    int fd;

    if (!f) {
        return 1;
    }

    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "EXT4BKP1", 8) != 0 ||
        fread(&total, 4, 1, f) != 1) {
        fprintf(stderr, "%s is not a backup\n", backup);
        return 1;
    }

    fd = open(image, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || ftruncate(fd, (off_t)total * BS) < 0) {
        return 1;
    }

    while (fread(&b, 4, 1, f) == 1 && fread(blk, 1, BS, f) == BS) {
        if (pwrite(fd, blk, BS, (off_t)b * BS) != BS) {
            return 1;
        }
    }

    close(fd);
    fclose(f);
    return 0;
}

int main(int argc, char *argv[])
{
    if (argc == 4 && strcmp(argv[1], "save") == 0) {
        return save(argv[2], argv[3]);
    }
    if (argc == 4 && strcmp(argv[1], "restore") == 0) {
        return restore(argv[2], argv[3]);
    }
    fprintf(stderr, "usage: %s save IMAGE OUT | restore BACKUP IMAGE\n", argv[0]);
    return 2;
}
