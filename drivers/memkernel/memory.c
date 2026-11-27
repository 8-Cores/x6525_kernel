#include "memory.h"
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/kernel.h>
#include <linux/highmem.h>

#include <asm/cpu.h>
#include <asm/io.h>
#include <asm/page.h>
#include <asm/pgtable.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 11, 0)
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#endif

#if (LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0))
#include <linux/mmap_lock.h>
#define MM_READ_LOCK(mm) mmap_read_lock(mm);
#define MM_READ_UNLOCK(mm) mmap_read_unlock(mm);
#else
#include <linux/rwsem.h>
#define MM_READ_LOCK(mm) down_read(&(mm)->mmap_sem);
#define MM_READ_UNLOCK(mm) up_read(&(mm)->mmap_sem);
#endif

static phys_addr_t translate_linear_address(struct mm_struct *mm, uintptr_t va)
{
	pgd_t *pgd;
#ifdef __PAGETABLE_P4D_FOLDED
	p4d_t *p4d;
#endif
	pmd_t *pmd;
	pte_t *pte;
	pud_t *pud;

	phys_addr_t page_addr;
	uintptr_t page_offset;

	pgd = pgd_offset(mm, va);
	if (pgd_none(*pgd) || pgd_bad(*pgd)) {
		return 0;
	}
#ifdef __PAGETABLE_P4D_FOLDED
	p4d = p4d_offset(pgd, va);
	if (p4d_none(*p4d) || p4d_bad(*p4d)) {
		return 0;
	}
	pud = pud_offset(p4d, va);
#else
	pud = pud_offset(pgd, va);
#endif
	if (pud_none(*pud) || pud_bad(*pud)) {
		return 0;
	}
	pmd = pmd_offset(pud, va);
	if (pmd_none(*pmd)) {
		return 0;
	}
	pte = pte_offset_kernel(pmd, va);
	if (pte_none(*pte)) {
		return 0;
	}
	if (!pte_present(*pte)) {
		return 0;
	}
	page_addr = (phys_addr_t)(pte_pfn(*pte) << PAGE_SHIFT);
	page_offset = va & (PAGE_SIZE - 1);

	return page_addr + page_offset;
}

#if !defined(ARCH_HAS_VALID_PHYS_ADDR_RANGE) || defined(MODULE)
static inline int memk_valid_phys_addr_range(phys_addr_t addr, size_t size)
{
	return addr + size <= __pa(high_memory);
}
#define IS_VALID_PHYS_ADDR_RANGE(x,y) memk_valid_phys_addr_range(x,y)
#else
#define IS_VALID_PHYS_ADDR_RANGE(x,y) valid_phys_addr_range(x,y)
#endif

static size_t read_physical_address(phys_addr_t pa, void *buffer, size_t size)
{
	void *mapped;

	if (!pfn_valid(__phys_to_pfn(pa))) {
		return 0;
	}
	if (!IS_VALID_PHYS_ADDR_RANGE(pa, size)) {
		return 0;
	}
	mapped = ioremap_cache(pa, size);
	if (!mapped) {
		return 0;
	}
	if (copy_to_user(buffer, mapped, size)) {
		iounmap(mapped);
		return 0;
	}
	iounmap(mapped);
	return size;
}

static size_t write_physical_address(phys_addr_t pa, void *buffer, size_t size)
{
	void *mapped;

	if (!pfn_valid(__phys_to_pfn(pa))) {
		return 0;
	}
	if (!IS_VALID_PHYS_ADDR_RANGE(pa, size)) {
		return 0;
	}
	mapped = ioremap_cache(pa, size);
	if (!mapped) {
		return 0;
	}
	if (copy_from_user(mapped, buffer, size)) {
		iounmap(mapped);
		return 0;
	}
	iounmap(mapped);
	return size;
}

static ssize_t gup_process_memory(
	pid_t pid,
	uintptr_t addr,
	void *buffer,
	size_t size,
	bool iswrite)
{
	struct task_struct *task;
	struct mm_struct *mm;
	struct pid *pid_struct;
	struct page *page = NULL;
	void *kaddr;
	size_t done = 0;
	unsigned int gup_flags;

	if (size <= 0 || buffer == NULL) {
		return -1;
	}

	pid_struct = find_get_pid(pid);
	if (!pid_struct) {
		return -1;
	}
	task = get_pid_task(pid_struct, PIDTYPE_PID);
	put_pid(pid_struct);
	if (!task) {
		return -1;
	}
	mm = get_task_mm(task);
	if (!mm) {
		put_task_struct(task);
		return -1;
	}

	gup_flags = FOLL_FORCE;
	if (iswrite) {
		gup_flags |= FOLL_WRITE;
	}

	MM_READ_LOCK(mm);
	while (done < size) {
		unsigned long va = addr + done;
		unsigned long page_off = va & (PAGE_SIZE - 1);
		size_t chunk = min(size - done, (size_t)(PAGE_SIZE - page_off));
		int ret;

		page = NULL;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 9, 0)
		ret = get_user_pages_remote(mm, va, 1, gup_flags, &page, NULL, NULL);
#else
		ret = get_user_pages_remote(task, mm, va, 1, gup_flags, &page, NULL, NULL);
#endif

		if (ret <= 0 || !page) {
			break;
		}

		kaddr = kmap(page);
		if (!kaddr) {
			put_page(page);
			break;
		}

		if (iswrite) {
			if (copy_from_user((char *)kaddr + page_off, (char *)buffer + done, chunk)) {
				kunmap(page);
				put_page(page);
				break;
			}
			set_page_dirty_lock(page);
		} else {
			if (copy_to_user((char *)buffer + done, (char *)kaddr + page_off, chunk)) {
				kunmap(page);
				put_page(page);
				break;
			}
		}

		kunmap(page);
		put_page(page);

		done += chunk;
	}
	MM_READ_UNLOCK(mm);
	mmput(mm);
	put_task_struct(task);

	return (done > 0 ? (ssize_t)done : -1);
}

ssize_t readwrite_process_memory(
	pid_t pid,
	uintptr_t addr,
	void *buffer,
	size_t size,
	bool iswrite)
{
	struct task_struct *task;
	struct mm_struct *mm;
	struct pid *pid_struct;
	phys_addr_t pa;
	size_t max_chunk;
	size_t count = 0;
	size_t total_size = size;
	void *orig_buffer = buffer;
	uintptr_t orig_addr = addr;
	ssize_t gup_ret;

	if (size <= 0 || buffer == NULL) {
		return -1;
	}

	pid_struct = find_get_pid(pid);
	if (!pid_struct) {
		return -1;
	}
	task = get_pid_task(pid_struct, PIDTYPE_PID);
	put_pid(pid_struct);
	if (!task) {
		return -1;
	}
	mm = get_task_mm(task);
	put_task_struct(task);
	if (!mm) {
		return -1;
	}

	MM_READ_LOCK(mm);
	while(size > 0)
	{
		pa = translate_linear_address(mm, addr);
		if (!pa)
			break;

		max_chunk = min(PAGE_SIZE - (addr & (PAGE_SIZE - 1)), min(size, PAGE_SIZE));

		if (iswrite
			? !write_physical_address(pa, buffer, max_chunk)
			: !read_physical_address(pa, buffer, max_chunk))
		{
			break;
		}

		count += max_chunk;
		size -= max_chunk;
		buffer += max_chunk;
		addr += max_chunk;
	}
	MM_READ_UNLOCK(mm);
	mmput(mm);

	if (count == total_size) {
		return count;
	}

	gup_ret = gup_process_memory(pid, orig_addr + count, orig_buffer + count, total_size - count, iswrite);
	
	if (gup_ret > 0) {
		count += gup_ret;
	}

	return (count > 0 ? (ssize_t)count : -1);
}
