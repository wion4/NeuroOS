/* Scripted IPC for the actual SDK. No host files, sockets or process access. */
#include "../user/abi.h"
#include "../user/large_file.h"
/* Windows x64 probes each guard page before a >4 KiB stack frame. The test DLL
 * is freestanding, so provide this ABI helper without pulling in the host CRT. */
__asm__(".text\n.globl __chkstk\n__chkstk:\n"
        "pushq %rcx\npushq %rax\nleaq 24(%rsp),%rcx\n"
        "1:\ncmpq $4096,%rax\njb 2f\nsubq $4096,%rcx\n"
        "testb $0,(%rcx)\nsubq $4096,%rax\njmp 1b\n"
        "2:\nsubq %rax,%rcx\ntestb $0,(%rcx)\npopq %rax\npopq %rcx\nretq\n");
static unsigned mode, sends, bulk_receives, legacy_receives;
static bool pending;
static struct fs_message request;
void large_sdk_reset(unsigned behavior) {
    mode = behavior;
    sends = bulk_receives = legacy_receives = 0;
    pending = false;
}
unsigned large_sdk_sends(void) { return sends; }
unsigned large_sdk_bulk_receives(void) { return bulk_receives; }
unsigned large_sdk_legacy_receives(void) { return legacy_receives; }
long call3(uint64_t call, uint64_t cap, uint64_t address, uint64_t bytes) {
    if (call == NOS_IPC_RECEIVE_BULK && cap == UINT64_MAX)
        return mode == 1 ? -38 : NOS_IPC_BULK_LIMIT;
    if (call == 7 && cap == 1) {
        if (mode == 7)
            return -1;
        if (pending || bytes != sizeof(request))
            return -16;
        request = *(const struct fs_message *)(uintptr_t)address;
        ++sends;
        pending = true;
        return 0;
    }
    if ((call == 8 || call == NOS_IPC_RECEIVE_BULK) && cap == 2 && pending) {
        struct fs_message *header = (void *)(uintptr_t)address;
        if (bytes < sizeof(*header))
            return -90;
        *header = (struct fs_message){.op = request.op};
        pending = false;
        if (call == NOS_IPC_RECEIVE_BULK) {
            ++bulk_receives;
            if (mode == 2) {
                header->status = -22;
                return sizeof(*header);
            }
            if (mode == 3)
                return 1;
            if (mode == 4)
                header->op = 999;
            if (mode == 5) {
                header->size = request.size + 1;
                return sizeof(*header);
            }
            if (mode == 6) {
                header->status = -5;
                return sizeof(*header);
            }
            header->size = request.size;
        } else {
            ++legacy_receives;
            header->size = request.size;
        }
        uint64_t offset = 0;
        for (unsigned i = 0; i < 8; ++i)
            offset |= (uint64_t)(uint8_t)request.data[i] << (8 * i);
        uint8_t *data = call == 8 ? (uint8_t *)header->data : (uint8_t *)(header + 1);
        for (unsigned i = 0; i < header->size; ++i)
            data[i] = (uint8_t)((offset + i) * 13 + 7);
        return (long)(sizeof(*header) + (call == 8 ? 0 : header->size));
    }
    return -38;
}
