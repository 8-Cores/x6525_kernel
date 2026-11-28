#ifndef MEMKERNEL_PROC_H
#define MEMKERNEL_PROC_H

#include <linux/kernel.h>
#include "comm.h"

#define ARC_PATH_MAX 256

uintptr_t get_module_base(pid_t pid, char *name);
int get_module_maps(pid_t pid, const char *name,
		    struct ModuleMapEntry *entries, size_t capacity,
		    size_t *total);

#endif
