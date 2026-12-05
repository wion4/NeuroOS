#ifndef NEUROOS_SDK_H
#define NEUROOS_SDK_H
#include <stddef.h>
#include <stdint.h>
long nos_write(const void *buffer, size_t bytes);
void nos_yield(void);
uint64_t nos_ticks(void);
_Noreturn void nos_exit(int status);
long nos_file_read(const char *name, unsigned offset, void *data, unsigned bytes);
long nos_file_write(const char *name, const void *data, unsigned bytes);
long nos_file_pwrite(const char *name, unsigned offset, const void *data, unsigned bytes);
long nos_file_size(const char *name);
/* Optional immutable large-file namespace. Reads are bounded to 4096 bytes;
 * return a short count at EOF. Size output is unchanged on failure. */
long nos_large_size(const char *name, uint64_t *size);
long nos_large_read(const char *name, uint64_t offset, void *buffer, unsigned bytes);
#define NOS_VM_WRITABLE 1u
/* Private zeroed, non-executable pages. Current limit: eight regions totaling
 * 64 MiB per process. Sizes round up to 4096; errors preserve output. */
struct nos_vm_region {
    uint64_t handle, address, bytes;
    uint32_t flags, reserved;
};
long nos_vm_alloc(uint64_t bytes, struct nos_vm_region *out);
long nos_vm_query(uint64_t handle, struct nos_vm_region *out);
long nos_vm_seal(uint64_t handle);
long nos_vm_free(uint64_t handle);
/* Eager verified copy of an immutable file range into a sealed RO/NX region.
 * This is a bounded resident window, not a demand-paged or shared mmap. */
struct nos_file_view {
    struct nos_vm_region memory;
    uint64_t offset, bytes;
};
long nos_large_map(const char *name, uint64_t offset, uint64_t bytes, struct nos_file_view *out);
long nos_large_unmap(struct nos_file_view *view);
#endif
