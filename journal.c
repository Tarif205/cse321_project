#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>

/* ================= CONFIG ================= */

#define BLOCK_SIZE 4096
#define NUM_INODES 64

/* VSFS layout (from mkfs.c) */
#define JOURNAL_BLOCK_IDX    1
#define JOURNAL_BLOCKS       16

#define INODE_BITMAP_BLOCK   (JOURNAL_BLOCK_IDX + JOURNAL_BLOCKS)   // 17
#define DATA_BITMAP_BLOCK    (INODE_BITMAP_BLOCK + 1)               // 18
#define INODE_TABLE_BLOCK    (DATA_BITMAP_BLOCK + 1)                // 19

/* Journal storage */
#define JOURNAL_HEADER_BLOCK JOURNAL_BLOCK_IDX        // block 1
#define JOURNAL_DATA_BLOCK   (JOURNAL_BLOCK_IDX + 1)  // block 2

#define JOURNAL_MAGIC 0xDEADBEEF

/* ================= STRUCTURES ================= */

struct inode {
    int valid;
    int size;
    int direct[5];
};

struct journal_header {
    int magic;
    int committed;
};

static int fs_fd;

/* ================= BLOCK I/O ================= */

void read_block(int block, void *buf) {
    lseek(fs_fd, block * BLOCK_SIZE, SEEK_SET);
    read(fs_fd, buf, BLOCK_SIZE);
}

void write_block(int block, void *buf) {
    lseek(fs_fd, block * BLOCK_SIZE, SEEK_SET);
    write(fs_fd, buf, BLOCK_SIZE);
}

/* ================= JOURNAL ================= */

/*
 * Write the corrected bitmap into the journal
 * and mark journal as committed
 */
void journal_write_bitmap(void *bitmap) {
    char hdr_block[BLOCK_SIZE];
    struct journal_header *hdr =
        (struct journal_header *)hdr_block;

    hdr->magic = JOURNAL_MAGIC;
    hdr->committed = 1;

    write_block(JOURNAL_DATA_BLOCK, bitmap);
    write_block(JOURNAL_HEADER_BLOCK, hdr_block);
}

/*
 * Replay journal if a crash happened mid-repair
 */
void journal_replay_if_needed(void *bitmap) {
    char hdr_block[BLOCK_SIZE];
    struct journal_header *hdr =
        (struct journal_header *)hdr_block;

    read_block(JOURNAL_HEADER_BLOCK, hdr_block);

    if (hdr->magic == JOURNAL_MAGIC && hdr->committed) {
        write_block(INODE_BITMAP_BLOCK, bitmap);

        hdr->committed = 0;
        write_block(JOURNAL_HEADER_BLOCK, hdr_block);
    }
}

/* ================= MAIN ================= */

int main(int argc, char *argv[]) {
    if (argc != 2) {
        printf("usage: %s vsfs.img\n", argv[0]);
        return 1;
    }

    fs_fd = open(argv[1], O_RDWR);
    if (fs_fd < 0) {
        perror("open");
        return 1;
    }

    /* Read inode table */
    char inode_block[BLOCK_SIZE];
    read_block(INODE_TABLE_BLOCK, inode_block);
    struct inode *inodes = (struct inode *)inode_block;

    /* Build a NEW inode bitmap from inode table */
    unsigned char new_bitmap[BLOCK_SIZE];
    memset(new_bitmap, 0, BLOCK_SIZE);

    for (int i = 0; i < NUM_INODES; i++) {
        if (inodes[i].valid) {
            new_bitmap[i / 8] |= (1 << (i % 8));
        }
    }

    /* Replay any previous unfinished journal */
    journal_replay_if_needed(new_bitmap);

    /* Read current bitmap */
    unsigned char old_bitmap[BLOCK_SIZE];
    read_block(INODE_BITMAP_BLOCK, old_bitmap);

    /* Compare old vs rebuilt bitmap */
    if (memcmp(old_bitmap, new_bitmap, BLOCK_SIZE) == 0) {
        printf("Journal: filesystem already consistent\n");
        close(fs_fd);
        return 0;
    }

    /* Journal the fix */
    journal_write_bitmap(new_bitmap);

    /* Apply the fix */
    write_block(INODE_BITMAP_BLOCK, new_bitmap);

    /* Clear journal */
    char hdr_block[BLOCK_SIZE];
    struct journal_header *hdr =
        (struct journal_header *)hdr_block;
    memset(hdr_block, 0, BLOCK_SIZE);
    write_block(JOURNAL_HEADER_BLOCK, hdr_block);

    printf("Journal: filesystem repaired\n");

    close(fs_fd);
    return 0;
}
