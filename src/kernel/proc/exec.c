/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab9 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/proc/exec.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-23  合入教师 Lab9 骨架；实现 proc_exec 提交式 ELF 装载、入口范围与权限检查。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

/* 以下 load_segment、prepare_heap、prepare_stack 由 ECNU OSLab 2026 Lab9 框架提供。 */

/*
	将ELF文件中的segment放入内存中制定位置
	inode逻辑区域: [seg_start, seg_start + len)
	进程地址空间: [va_start, va_start + len), 对应的物理页是存在的
*/
static void load_segment(inode_t *ip, pgtbl_t pgtbl, 
	uint64 seg_start, uint64 va_start, uint32 len)
{
	assert(va_start % PGSIZE == 0, "load_segment: va aligned!");

	pte_t *pte;
	uint64 pa;
	uint32 read_len, cut_len;

	for (read_len = 0; read_len < len; read_len += PGSIZE)
	{
		/* 获取物理内存地址 */
		pte = vm_getpte(pgtbl, va_start + read_len, false);
		pa = PTE_TO_PA(*pte);
		assert(pa != 0, "load_segment: invalid pa!");

		/* 读入segment的一部分 */
		cut_len = MIN(len - read_len, PGSIZE);
		if (inode_read_data(ip, (uint32)seg_start + read_len, cut_len, (void*)pa, false) != cut_len)
			panic("load_segment: read fail!");
	}
}

/* 将程序的代码区和数据区读入用户堆中, 返回new_heap_top */
static uint64 prepare_heap(pgtbl_t new_pgtbl, inode_t *ip, elf_header_t *eh)
{
	program_header_t ph;
	uint64 new_heap_top = USER_BASE, old_heap_top = USER_BASE;
	
	for (uint32 off = eh->ph_off; off < eh->ph_off + eh->ph_ent_num * sizeof(ph); off += sizeof(ph))
	{
		// 读入一个program header
		if (inode_read_data(ip, off, sizeof(ph), &ph, false) != sizeof(ph))
			return -1;
		
		// 判断是否有必要载入
		if (ph.type != ELF_PROG_LOAD)
			continue;
		
		// program header参数的合法性检查
		if (ph.mem_size < ph.file_size)
			return -1;
		if (ph.va + ph.mem_size < ph.va)
			return -1;
		if (ph.va % PGSIZE != 0)
			return -1;
		
		// 根据 ELF program header 映射本段所需权限
		int perm = 0;
		if (ph.flags & ELF_PROG_FLAG_READ) perm |= PTE_R;
		if (ph.flags & ELF_PROG_FLAG_WRITE) perm |= PTE_W;
		if (ph.flags & ELF_PROG_FLAG_EXEC) perm |= PTE_X;
		new_heap_top = uvm_heap_grow(new_pgtbl, old_heap_top,
						ph.va + ph.mem_size - old_heap_top, perm);
		if (new_heap_top != ph.va + ph.mem_size)
			return -1;
		old_heap_top = new_heap_top;

		// segment读入
		load_segment(ip, new_pgtbl, ph.off, ph.va, ph.file_size);
	}

	return new_heap_top;
}

/* 准备栈空间用于存储输入参数(4KB), 设置arg_count, 返回sp */
static uint64 prepare_stack(pgtbl_t new_pgtbl, char **argv, int *arg_count)
{
	uint64 ustack_page;
	uint64 sp = TRAPFRAME, sp_base = TRAPFRAME - PGSIZE;
	uint64 sp_list[ELF_MAXARGS + 1];
	uint32 argc, arg_len;

	ustack_page = (uint64)pmem_alloc(false);
	vm_mappages(new_pgtbl, sp_base, ustack_page, PGSIZE, PTE_R | PTE_W | PTE_U);
	
	for (argc = 0; argv[argc] != NULL; argc++)
	{
		if (argc >= ELF_MAXARGS)
			return -1;
		
		arg_len = strlen(argv[argc]) + 1;
		sp -= ALIGN_UP(arg_len, 16);
		if (sp < sp_base)
			return -1;
		
		uvm_copyout(new_pgtbl, sp, (uint64)argv[argc], arg_len);

		sp_list[argc] = sp;
	}
	sp_list[argc] = 0;

	arg_len = (argc + 1) * sizeof(uint64);
	sp -= ALIGN_UP(arg_len, 16);
	if (sp < sp_base)
		return -1;

	uvm_copyout(new_pgtbl, sp, (uint64)sp_list, arg_len);

	*arg_count = argc;

	return sp;
}

/* 以下 proc_exec 实现由 HuiKernel 项目组基于教师提供的 ELF 装载接口完成。 */

/*
	执行ELF文件
	输入路径和参数
	成功返回argc, 失败返回-1
*/
int proc_exec(char *path, char **argv)
{
	if (path == NULL || argv == NULL)
		return -1;

	proc_t *p = myproc();
	assert(p != NULL, "proc_exec: no current proc");

	// 先构造全新的地址空间, 提交前不修改旧进程资源
	trapframe_t *new_tf = (trapframe_t *)pmem_alloc(false);
	pgtbl_t new_pgtbl = proc_pgtbl_init((uint64)new_tf);

	inode_t *ip = path_to_inode(path);
	if (ip == NULL)
		goto fail_pgtbl;

	inode_lock(ip);
	bool valid = (ip->disk_info.type == INODE_TYPE_DATA);
	elf_header_t eh;
	memset(&eh, 0, sizeof(eh));
	if (valid) {
		if (ip->disk_info.size < sizeof(elf_header_t) ||
		    inode_read_data(ip, 0, (uint32)sizeof(elf_header_t), &eh, false) !=
		        (uint32)sizeof(elf_header_t))
			valid = false;
	}
	if (valid && eh.magic != ELF_MAGIC)
		valid = false;
	if (valid && eh.ph_ent_size != sizeof(program_header_t))
		valid = false;
	if (valid && eh.ph_ent_num == 0)
		valid = false;
	if (valid) {
		uint64 ph_bytes = (uint64)eh.ph_ent_num * (uint64)sizeof(program_header_t);
		if (eh.ph_off > (uint64)ip->disk_info.size ||
		    ph_bytes > (uint64)ip->disk_info.size - eh.ph_off)
			valid = false;
	}
	if (!valid) {
		inode_unlock(ip);
		inode_put(ip);
		goto fail_pgtbl;
	}

	uint64 new_heap_top = prepare_heap(new_pgtbl, ip, &eh);
	inode_unlock(ip);
	inode_put(ip);
	if (new_heap_top == (uint64)-1)
		goto fail_pgtbl;

	// 检查入口地址位于有效加载范围内且指向用户可执行页面
	if (new_heap_top <= USER_BASE || eh.entry < USER_BASE ||
	    eh.entry >= new_heap_top || eh.entry >= VA_MAX)
		goto fail_pgtbl;

	pte_t *entry_pte = vm_getpte(new_pgtbl, eh.entry, false);
	if (entry_pte == NULL || (*entry_pte & PTE_V) == 0 ||
	    PTE_CHECK(*entry_pte) || (*entry_pte & PTE_U) == 0 ||
	    (*entry_pte & PTE_X) == 0)
		goto fail_pgtbl;

	int argc = 0;
	uint64 new_sp = prepare_stack(new_pgtbl, argv, &argc);
	if (new_sp == (uint64)-1)
		goto fail_pgtbl;

	// 新地址空间、栈和寄存器全部就绪, 在此一次性提交
	new_tf->user_to_kern_epc = eh.entry;
	new_tf->sp = new_sp;
	new_tf->a1 = new_sp;
	new_tf->a0 = (uint64)argc;

	pgtbl_t old_pgtbl = p->pgtbl;
	mmap_region_t *old_mmap = p->mmap;

	p->pgtbl = new_pgtbl;
	p->tf = new_tf;
	p->heap_top = new_heap_top;
	p->heap_base = new_heap_top;
	p->ustack_npage = 1;
	p->mmap = NULL;

	const char *name = path;
	for (const char *s = path; *s != '\0'; s++) {
		if (*s == '/')
			name = s + 1;
	}
	if (name[0] == '\0')
		name = path;
	proc_set_name(p, name);

	// 提交后销毁旧资源, 不再访问旧用户地址
	uvm_destroy_pgtbl(old_pgtbl);
	mmap_region_t *m = old_mmap;
	while (m != NULL) {
		mmap_region_t *next = m->next;
		mmap_region_free(m);
		m = next;
	}

	return argc;

fail_pgtbl:
	uvm_destroy_pgtbl(new_pgtbl);
	return -1;
}
