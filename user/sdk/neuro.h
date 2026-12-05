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
#endif
