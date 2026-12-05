#ifndef NEUROOS_VM_H
#define NEUROOS_VM_H
#include "sdk/neuro.h"
#define NOS_VM_SYSCALL 25u
#define NOS_VM_ALLOC 0u
#define NOS_VM_QUERY 1u
#define NOS_VM_SEAL 2u
#define NOS_VM_FREE 3u
#define NOS_VM_SLOTS 8u
#define NOS_VM_QUOTA (UINT64_C(64) * 1024 * 1024)
#define NOS_VM_BASE (UINT64_C(1) << 40)
#define NOS_VM_STRIDE (UINT64_C(1) << 30)
_Static_assert(sizeof(struct nos_vm_region) == 32, "Memory region ABI");
#endif
