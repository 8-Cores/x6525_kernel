#include "process.h"
#include <linux/sched.h>
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/version.h>
#include <linux/err.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 11, 0)
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#endif

#if (LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0))
#include <linux/mmap_lock.h>
#define MM_READ_LOCK(mm) mmap_read_lock(mm)
#define MM_READ_UNLOCK(mm) mmap_read_unlock(mm)
#else
#include <linux/rwsem.h>
#define MM_READ_LOCK(mm) down_read(&(mm)->mmap_sem)
#define MM_READ_UNLOCK(mm) up_read(&(mm)->mmap_sem)
#endif

static struct mm_struct *get_process_mm(pid_t pid)
{
	struct pid *pid_struct;
	struct task_struct *task;
	struct mm_struct *mm;

	pid_struct = find_get_pid(pid);
	if (!pid_struct)
		return NULL;

	task = get_pid_task(pid_struct, PIDTYPE_PID);
	put_pid(pid_struct);
	if (!task)
		return NULL;

	mm = get_task_mm(task);
	put_task_struct(task);
	return mm;
}

uintptr_t get_module_base(pid_t pid, char *name)
{
	struct mm_struct *mm;
	struct vm_area_struct *vma;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 1, 0)
	struct vma_iterator vmi;
#endif
	uintptr_t module_base = 0;

	mm = get_process_mm(pid);
	if (!mm)
		return 0;

	MM_READ_LOCK(mm);

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 1, 0)
	vma_iter_init(&vmi, mm, 0);
	for_each_vma(vmi, vma)
#else
	for (vma = mm->mmap; vma; vma = vma->vm_next)
#endif
	{
		char buf[ARC_PATH_MAX];
		char *path_nm;

		if (!vma->vm_file)
			continue;

		path_nm = file_path(vma->vm_file, buf, sizeof(buf));
		if (IS_ERR_OR_NULL(path_nm))
			continue;

		if (!strcmp(kbasename(path_nm), name)) {
			module_base = vma->vm_start;
			break;
		}
	}

	MM_READ_UNLOCK(mm);
	mmput(mm);
	return module_base;
}

int get_module_maps(pid_t pid, const char *name,
		    struct ModuleMapEntry *entries, size_t capacity,
		    size_t *total)
{
	struct mm_struct *mm;
	struct vm_area_struct *vma;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 1, 0)
	struct vma_iterator vmi;
#endif
	size_t found = 0;

	if (!name || !total || (capacity && !entries))
		return -EINVAL;

	*total = 0;
	mm = get_process_mm(pid);
	if (!mm)
		return -ESRCH;

	MM_READ_LOCK(mm);

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 1, 0)
	vma_iter_init(&vmi, mm, 0);
	for_each_vma(vmi, vma)
#else
	for (vma = mm->mmap; vma; vma = vma->vm_next)
#endif
	{
		char buf[ARC_PATH_MAX];
		char *path_nm;

		if (!vma->vm_file)
			continue;

		path_nm = file_path(vma->vm_file, buf, sizeof(buf));
		if (IS_ERR_OR_NULL(path_nm))
			continue;

		if (strcmp(kbasename(path_nm), name))
			continue;

		if (found < capacity) {
			entries[found].start = vma->vm_start;
			entries[found].end = vma->vm_end;
			entries[found].pgoff = vma->vm_pgoff;
			entries[found].flags = vma->vm_flags;
		}
		found++;
	}

	MM_READ_UNLOCK(mm);
	mmput(mm);

	*total = found;
	return 0;
}
