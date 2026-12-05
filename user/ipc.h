#ifndef NEUROOS_IPC_H
#define NEUROOS_IPC_H
/* Explicit bulk entry points. Existing syscalls 7/8/16 retain their 64-byte ABI. */
#define NOS_IPC_BULK_LIMIT 8192u
#define NOS_IPC_SEND_BULK 23u
#define NOS_IPC_RECEIVE_BULK 24u
#endif
