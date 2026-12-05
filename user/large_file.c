/* Immutable large-file reader. No allocation, writes, or model-specific policy. */
#include "large_file.h"
#define HEADER_BYTES 64u
#define RECORD_BYTES 64u
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }
static void put64(char *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        p[i] = (char)(value >> (i * 8));
}
static uint32_t crc(const uint8_t *p, unsigned bytes, bool header) {
    uint32_t c = ~0u;
    for (unsigned i = 0; i < bytes; ++i) {
        c ^= header && i >= 12 && i < 16 ? 0 : p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            c = (c >> 1) ^ (0xedb88320u & -(c & 1));
    }
    return ~c;
}
static bool empty(const uint8_t *p, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i)
        if (p[i])
            return false;
    return true;
}
static bool valid_name(const char *name) {
    if (!name[0] || name[0] == '.')
        return false;
    bool ended = false;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!c)
            ended = true;
        else if (ended || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                            (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'))
            return false;
    }
    return ended;
}
static bool same_name(const uint8_t *a, const char *b) {
    for (unsigned i = 0; i < 16; ++i)
        if (a[i] != (uint8_t)b[i])
            return false;
    return true;
}
static const uint8_t *record(const struct large_files *f, unsigned i) {
    return f->header + HEADER_BYTES + i * RECORD_BYTES;
}
static bool read_block(struct large_files *f, uint64_t block, uint8_t *buffer) {
    uint64_t sector = LARGE_FILE_BASE_SECTOR + block * 8;
    for (unsigned i = 0; i < 8; ++i)
        if (!f->read(f->context, (uint32_t)(sector + i), buffer + i * 512))
            return false;
    return true;
}
static bool header_valid(const struct large_files *f, uint32_t sectors) {
    const uint8_t *h = f->header;
    uint64_t blocks = get64(h + 16);
    if (get64(h) != LARGE_FILE_MAGIC || get32(h + 8) != 1 ||
        get32(h + 12) != crc(h, LARGE_FILE_BLOCK, true) || !blocks ||
        blocks > (sectors - LARGE_FILE_BASE_SECTOR) / 8 || get32(h + 24) > LARGE_FILE_COUNT ||
        get32(h + 28) != LARGE_FILE_BLOCK || !empty(h + 32, HEADER_BYTES - 32))
        return false;
    unsigned count = get32(h + 24);
    if (!empty(h + HEADER_BYTES + count * RECORD_BYTES,
               LARGE_FILE_BLOCK - HEADER_BYTES - count * RECORD_BYTES))
        return false;
    /* Canonical sequential layout makes overlap/aliasing impossible and bounds
     * both the checksum table and each payload before accepting any request. */
    uint64_t next = 1;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *r = record(f, i);
        uint64_t size = get64(r + 16), table = get64(r + 24), start = get64(r + 32);
        if (!valid_name((const char *)r) || !empty(r + 40, RECORD_BYTES - 40) ||
            size > (uint64_t)(LARGE_FILE_MAX_SECTORS - LARGE_FILE_BASE_SECTOR) * 512)
            return false;
        uint64_t data_blocks = (size + LARGE_FILE_BLOCK - 1) / LARGE_FILE_BLOCK;
        uint64_t table_blocks = (data_blocks + 1023) / 1024;
        if (next > blocks || table != next || table_blocks > blocks - next)
            return false;
        next += table_blocks;
        if (start != next || data_blocks > blocks - next)
            return false;
        next += data_blocks;
        for (unsigned j = 0; j < i; ++j)
            if (same_name(record(f, j), (const char *)r))
                return false;
    }
    return next == blocks;
}
int large_files_mount(struct large_files *f, void *context, bool (*read)(void *, uint32_t, void *),
                      uint32_t sectors) {
    if (!f || !read)
        return -22;
    *f = (struct large_files){.context = context, .read = read, .cache_block = UINT64_MAX};
    if (sectors > LARGE_FILE_MAX_SECTORS)
        sectors = LARGE_FILE_MAX_SECTORS;
    if (sectors <= LARGE_FILE_BASE_SECTOR)
        return 0;
    f->mounted = -5;
    if (sectors - LARGE_FILE_BASE_SECTOR < 8 || !read_block(f, 0, f->header))
        return -5;
    if (empty(f->header, sizeof(f->header))) {
        f->mounted = 0;
        return 0;
    }
    if (!header_valid(f, sectors))
        return -5;
    f->count = get32(f->header + 24);
    f->mounted = 1;
    return 1;
}
static bool load_data(struct large_files *f, const uint8_t *r, uint64_t index) {
    uint64_t block = get64(r + 32) + index;
    if (f->cache_block == block)
        return true;
    /* Invalidate before IO: a failed replacement cannot leave a valid tag on
     * a partially overwritten cache. CRC covers the complete padded block. */
    f->cache_block = UINT64_MAX;
    uint64_t checksum = (LARGE_FILE_BASE_SECTOR / 8 + get64(r + 24)) * 8 + index / 128;
    if (!f->read(f->context, (uint32_t)checksum, f->checksum_sector) ||
        !read_block(f, block, f->cache) ||
        crc(f->cache, sizeof(f->cache), false) != get32(f->checksum_sector + index % 128 * 4))
        return false;
    f->cache_block = block;
    return true;
}
void large_files_handle(struct large_files *f, const struct fs_message *q, struct fs_message *out) {
    *out = (struct fs_message){.op = q->op, .status = -22};
    if ((q->op != FS_LARGE_STAT && q->op != FS_LARGE_READ) || q->offset || q->status ||
        !valid_name(q->name) || !empty((const uint8_t *)q->data + 8, 24) || q->size > 32 ||
        (q->op == FS_LARGE_STAT && (q->size || !empty((const uint8_t *)q->data, 8))))
        return;
    if (f->mounted <= 0) {
        out->status = f->mounted < 0 ? -5 : -2;
        return;
    }
    const uint8_t *r = 0;
    for (unsigned i = 0; i < f->count; ++i)
        if (same_name(record(f, i), q->name)) {
            r = record(f, i);
            break;
        }
    if (!r) {
        out->status = -2;
        return;
    }
    uint64_t size = get64(r + 16);
    if (q->op == FS_LARGE_STAT) {
        put64(out->data, size);
        out->size = 8;
        out->status = 0;
        return;
    }
    uint64_t offset = get64((const uint8_t *)q->data);
    unsigned bytes =
        offset < size ? (size - offset < q->size ? (unsigned)(size - offset) : q->size) : 0;
    for (unsigned done = 0; done < bytes;) {
        unsigned within = (unsigned)(offset % LARGE_FILE_BLOCK), n = LARGE_FILE_BLOCK - within;
        if (n > bytes - done)
            n = bytes - done;
        if (!load_data(f, r, offset / LARGE_FILE_BLOCK)) {
            f->mounted = -5;
            *out = (struct fs_message){.op = q->op, .status = -5};
            return;
        }
        for (unsigned i = 0; i < n; ++i)
            out->data[done + i] = (char)f->cache[within + i];
        offset += n;
        done += n;
    }
    out->size = bytes;
    out->status = 0;
}
void large_files_block(struct large_files *f, const struct fs_message *q,
                       struct large_file_reply *out) {
    *out = (struct large_file_reply){.header = {.op = q->op, .status = -22}};
    if (q->op != FS_LARGE_READ_BLOCK || q->size > LARGE_FILE_BLOCK)
        return;
    struct fs_message part = *q, response;
    part.op = FS_LARGE_READ;
    unsigned done = 0;
    uint64_t position = get64((const uint8_t *)q->data);
    do {
        part.size = q->size - done > 32 ? 32 : q->size - done;
        /* Preserve the rest of the original request for canonical validation. */
        put64(part.data, position);
        large_files_handle(f, &part, &response);
        if (response.status) {
            out->header.status = response.status;
            return; /* Header size stays zero; no partial body is published. */
        }
        for (unsigned i = 0; i < response.size; ++i)
            out->data[done + i] = (uint8_t)response.data[i];
        done += response.size;
        if (response.size < part.size)
            break;
        position += response.size;
    } while (done < q->size);
    out->header.status = 0;
    out->header.size = done;
}
