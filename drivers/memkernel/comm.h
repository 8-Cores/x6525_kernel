#ifndef MEMKERNEL_COMM_H
#define MEMKERNEL_COMM_H

struct CopyMemory
{
	pid_t pid;
	uintptr_t addr;
	void *buffer;
	size_t size;
};

struct ModuleBase
{
	pid_t pid;
	char *name;
	uintptr_t base;
};

struct ModuleMapEntry
{
	uintptr_t start;
	uintptr_t end;
	unsigned long pgoff;
	unsigned long flags;
};

struct ModuleMaps
{
	pid_t pid;
	char *name;
	struct ModuleMapEntry *entries;
	size_t capacity;
	size_t count;
};

enum Operations
{
	OP_READ_MEM = 0x801,
	OP_WRITE_MEM = 0x802,
	OP_MODULE_BASE = 0x803,
	OP_MODULE_MAPS = 0x804,
};

#define MEMKERNEL_MAX_MODULE_MAPS 512

#endif
