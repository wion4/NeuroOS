#ifndef NEUROOS_LARGE_FILE_H
#define NEUROOS_LARGE_FILE_H
#include "fs.h"

/* Read-only data files in the optional extent after the 64 MiB FS3 volume.
 * Offsets and lengths are little-endian uint64_t in data[0..7]. Requests
 * have offset=0 and zero remaining data. READ returns at most 32 bytes.
 * READ_BLOCK uses the same request and a header + up to 4096-byte bulk body.
 * The existing 64-byte IPC message and mutable FS3 protocol stay compatible. */
#define FS_LARGE_STAT 14u
#define FS_LARGE_READ 15u
#define FS_LARGE_READ_BLOCK 16u
#define LARGE_FILE_BLOCK 4096u
#define LARGE_FILE_BASE_SECTOR 131072u
#define LARGE_FILE_COUNT 32u
#define LARGE_FILE_MAGIC UINT64_C(0x31464c4f5255454e)
#define LARGE_FILE_MAX_SECTORS (1u << 28)

struct large_files {
    void *context;
    bool (*read)(void *, uint32_t sector, void *buffer);
    uint8_t header[LARGE_FILE_BLOCK];
    uint8_t cache[LARGE_FILE_BLOCK], checksum_sector[512];
    uint64_t cache_block;
    uint32_t count;
    int mounted; /* 1 valid, 0 absent, -5 invalid/unreadable. */
};
struct large_file_reply {
    struct fs_message header;
    uint8_t data[LARGE_FILE_BLOCK];
};
_Static_assert(sizeof(struct large_file_reply) == 4160, "Large-file block reply ABI");
int large_files_mount(struct large_files *, void *context, bool (*read)(void *, uint32_t, void *),
                      uint32_t sectors);
void large_files_handle(struct large_files *, const struct fs_message *, struct fs_message *);
void large_files_block(struct large_files *, const struct fs_message *, struct large_file_reply *);

/* Ordinary SDK clients need only a bounded caller-owned buffer. */
long nos_large_size(const char *name, uint64_t *size);
long nos_large_read(const char *name, uint64_t offset, void *buffer, unsigned bytes);
#endif
