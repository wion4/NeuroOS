#include "file.h"
#include "abi.h"
#include "large_file.h"
#include "vm.h"
static long send_request(struct fs_message *q) {
    long n;
    while ((n = send_message(1, q, sizeof(*q))) == -11)
        yield();
    return n;
}
long nos_fs_request(struct fs_message *q, struct fs_message *r) {
    long n = send_request(q);
    if (n < 0)
        return n;
    while ((n = receive_message(2, r, sizeof(*r))) == -11)
        yield();
    return n == sizeof(*r) ? r->status : n < 0 ? n : -5;
}
const char *nos_file_path(const char *path) {
    if (!path)
        return 0;
    while (path[0] == '/' || (path[0] == '.' && path[1] == '/')) {
        if (path[0] == '/')
            ++path;
        else
            path += 2;
    }
    return path;
}
static bool name_copy(struct fs_message *q, const char *name) {
    name = nos_file_path(name);
    if (!name)
        return false;
    unsigned n = 0;
    while (name[n] && n < 15) {
        q->name[n] = name[n];
        ++n;
    }
    return n && !name[n];
}
long nos_file_read(const char *name, unsigned offset, void *data, unsigned bytes) {
    struct fs_message q = {.op = FS_READ, .offset = offset}, r;
    if (!name_copy(&q, name))
        return -22;
    unsigned done = 0;
    while (done < bytes) {
        q.size = bytes - done;
        if (q.size > 32)
            q.size = 32;
        long e = nos_fs_request(&q, &r);
        if (e)
            return e;
        if (r.size > q.size)
            return -5;
        for (unsigned i = 0; i < r.size; ++i)
            ((char *)data)[done + i] = r.data[i];
        done += r.size;
        q.offset += r.size;
        if (r.size < q.size)
            break;
    }
    return done;
}
long nos_file_size(const char *name) {
    struct fs_message q = {.op = FS_STAT}, r;
    if (!name_copy(&q, name))
        return -22;
    long e = nos_fs_request(&q, &r);
    return e ? e : (long)r.size;
}
static long update(const char *name, unsigned offset, const void *data, unsigned bytes,
                   bool replace) {
    struct fs_message q = {.op = FS_BEGIN}, r;
    if (!name_copy(&q, name))
        return -22;
    if (offset > FS_FILE_LIMIT || bytes > FS_FILE_LIMIT - offset)
        return -27;
    long e = nos_fs_request(&q, &r);
    if (e)
        return e;
    q.op = FS_CREATE;
    e = nos_fs_request(&q, &r);
    if (e && e != -17)
        goto abort;
    if (replace) {
        q.op = FS_TRUNCATE;
        e = nos_fs_request(&q, &r);
        if (e)
            goto abort;
    }
    q.op = FS_WRITE;
    unsigned done = 0;
    while (done < bytes) {
        q.offset = offset + done;
        q.size = bytes - done;
        if (q.size > 32)
            q.size = 32;
        for (unsigned i = 0; i < q.size; ++i)
            q.data[i] = ((const char *)data)[done + i];
        e = nos_fs_request(&q, &r);
        if (e)
            goto abort;
        done += q.size;
    }
    q.op = FS_COMMIT;
    q.size = 0;
    e = nos_fs_request(&q, &r);
    if (e)
        goto abort;
    return bytes;
abort:
    q.op = FS_ABORT;
    q.size = 0;
    (void)nos_fs_request(&q, &r);
    return e;
}
long nos_file_write(const char *name, const void *data, unsigned bytes) {
    return update(name, 0, data, bytes, true);
}
long nos_file_pwrite(const char *name, unsigned offset, const void *data, unsigned bytes) {
    return update(name, offset, data, bytes, false);
}
long nos_large_size(const char *name, uint64_t *size) {
    struct fs_message q = {.op = FS_LARGE_STAT}, r;
    if (!size || !name_copy(&q, name))
        return -22;
    long e = nos_fs_request(&q, &r);
    if (e)
        return e;
    if (r.op != q.op || r.offset || r.size != 8)
        return -5;
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= (uint64_t)(uint8_t)r.data[i] << (8 * i);
    *size = value;
    return 0;
}
static long large_read_legacy(struct fs_message q, uint64_t offset, void *buffer, unsigned bytes) {
    struct fs_message r;
    q.op = FS_LARGE_READ;
    unsigned done = 0;
    while (done < bytes) {
        uint64_t position = offset + done;
        for (unsigned i = 0; i < 8; ++i)
            q.data[i] = (char)(position >> (8 * i));
        q.size = bytes - done > 32 ? 32 : bytes - done;
        long e = nos_fs_request(&q, &r);
        if (e)
            return e;
        if (r.op != q.op || r.offset || r.size > q.size)
            return -5;
        for (unsigned i = 0; i < r.size; ++i)
            ((char *)buffer)[done + i] = r.data[i];
        done += r.size;
        if (r.size < q.size)
            break;
    }
    return done;
}
long nos_large_read(const char *name, uint64_t offset, void *buffer, unsigned bytes) {
    struct fs_message q = {.op = FS_LARGE_READ_BLOCK, .size = bytes};
    if (!name_copy(&q, name) || (bytes && !buffer) || bytes > LARGE_FILE_BLOCK)
        return -22;
    if (bytes > UINT64_MAX - offset)
        return -75;
    if (!bytes)
        return 0;
    if (ipc_bulk_limit() < (long)sizeof(struct large_file_reply))
        return large_read_legacy(q, offset, buffer, bytes);
    for (unsigned i = 0; i < 8; ++i)
        q.data[i] = (char)(offset >> (8 * i));
    long n = send_request(&q);
    if (n < 0)
        return n;
    struct large_file_reply r;
    while ((n = receive_bulk(2, &r, sizeof(r))) == -11)
        yield();
    if (n < 0)
        return n;
    if (n < (long)sizeof(r.header) || r.header.op != q.op || r.header.offset)
        return -5;
    if (r.header.status) {
        if (n != (long)sizeof(r.header) || r.header.size)
            return -5;
        if (r.header.status == -22 || r.header.status == -38)
            return large_read_legacy(q, offset, buffer, bytes);
        return r.header.status;
    }
    if (r.header.size > bytes || n != (long)(sizeof(r.header) + r.header.size))
        return -5;
    for (unsigned i = 0; i < r.header.size; ++i)
        ((uint8_t *)buffer)[i] = r.data[i];
    return r.header.size;
}
long nos_vm_alloc(uint64_t bytes, struct nos_vm_region *out) {
    if (!out)
        return -22;
    struct nos_vm_region request = {.bytes = bytes};
    long result = call3(NOS_VM_SYSCALL, NOS_VM_ALLOC, (uintptr_t)&request, sizeof(request));
    if (!result)
        *out = request;
    return result;
}
long nos_vm_query(uint64_t handle, struct nos_vm_region *out) {
    if (!out)
        return -22;
    struct nos_vm_region request = {.handle = handle};
    long result = call3(NOS_VM_SYSCALL, NOS_VM_QUERY, (uintptr_t)&request, sizeof(request));
    if (!result)
        *out = request;
    return result;
}
long nos_vm_seal(uint64_t handle) { return call3(NOS_VM_SYSCALL, NOS_VM_SEAL, handle, 0); }
long nos_vm_free(uint64_t handle) { return call3(NOS_VM_SYSCALL, NOS_VM_FREE, handle, 0); }
long nos_large_map(const char *name, uint64_t offset, uint64_t bytes, struct nos_file_view *out) {
    if (!out || !bytes)
        return -22;
    if (bytes > UINT64_MAX - offset)
        return -75;
    uint64_t length;
    long error = nos_large_size(name, &length);
    if (error)
        return error;
    if (offset > length || bytes > length - offset)
        return -22;
    struct nos_vm_region memory;
    error = nos_vm_alloc(bytes, &memory);
    if (error)
        return error;
    for (uint64_t done = 0; done < bytes;) {
        unsigned count =
            bytes - done > LARGE_FILE_BLOCK ? LARGE_FILE_BLOCK : (unsigned)(bytes - done);
        long n =
            nos_large_read(name, offset + done, (uint8_t *)(uintptr_t)memory.address + done, count);
        if (n != (long)count) {
            error = n < 0 ? n : -5;
            goto failed;
        }
        done += count;
    }
    error = nos_vm_seal(memory.handle);
    if (error)
        goto failed;
    memory.flags = 0;
    *out = (struct nos_file_view){.memory = memory, .offset = offset, .bytes = bytes};
    return 0;
failed:
    (void)nos_vm_free(memory.handle);
    return error;
}
long nos_large_unmap(struct nos_file_view *view) {
    if (!view)
        return -22;
    long error = nos_vm_free(view->memory.handle);
    if (!error)
        *view = (struct nos_file_view){0};
    return error;
}
