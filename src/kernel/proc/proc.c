#include "mod.h"

// 这个文件通过make build生成, 是proczero对应的ELF文件
#include "../../user/initcode.h"
#define initcode target_user_initcode
#define initcode_len target_user_initcode_len

// in trampoline.S
extern char trampoline[];

// in swtch.S
extern void swtch(context_t *old, context_t *new);

// in trap/trap_user.c
extern void trap_user_return();

// 第一个用户进程
static proc_t proczero;

// 获得一个初始化过的用户页表
// 完成trapframe和trampoline的映射
pgtbl_t proc_pgtbl_init(uint64 trapframe)
{
    assert(trapframe % PGSIZE == 0, "proc_pgtbl_init: trapframe not page-aligned");

    pgtbl_t pgtbl = (pgtbl_t)pmem_alloc(true);
    memset(pgtbl, 0, PGSIZE);

    // trapframe 与 trampoline 仅由 S-mode 跳板访问，不能加 PTE_U
    vm_mappages(pgtbl, TRAPFRAME, trapframe, PGSIZE, PTE_R | PTE_W);
    vm_mappages(pgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

    return pgtbl;
}

/*
    第一个用户态进程的创建
    它的代码和数据位于initcode.h的initcode数组

    第一个进程的用户地址空间布局:
    trapoline   (1 page)
    trapframe   (1 page)
    ustack      (1 page)
    .......
                        <--heap_top
    code + data (1 page)
    empty space (1 page) 最低的4096字节 不分配物理页，同时不可访问

	注意: 用用户空间的地址映射需要标记 PTE_U
*/
void proc_make_first()
{
    proczero.pid = 0;

    // trapframe 物理页与用户页表
    uint64 trapframe_pa = (uint64)pmem_alloc(false);
    proczero.tf = (trapframe_t *)trapframe_pa;
    proczero.pgtbl = proc_pgtbl_init(trapframe_pa);

    // 用户栈：TRAPFRAME 下方一页，栈向低地址增长
    uint64 ustack_pa = (uint64)pmem_alloc(false);
    vm_mappages(proczero.pgtbl, TRAPFRAME - PGSIZE, ustack_pa, PGSIZE,
                PTE_R | PTE_W | PTE_U);
    proczero.ustack_npage = 1;

    // 用户代码+数据：复制裸二进制镜像到一页并映射到 USER_BASE
    assert(initcode_len <= PGSIZE, "proc_make_first: initcode too large");
    uint64 code_pa = (uint64)pmem_alloc(false);
    memmove((void *)code_pa, initcode, initcode_len);
    vm_mappages(proczero.pgtbl, USER_BASE, code_pa, PGSIZE,
                PTE_R | PTE_W | PTE_X | PTE_U);
    proczero.heap_top = USER_BASE + PGSIZE;
    proczero.heap_base = proczero.heap_top;
    proczero.mmap = NULL;

    // 用户入口与初始用户栈顶
    proczero.tf->user_to_kern_epc = USER_BASE;
    proczero.tf->sp = TRAPFRAME;

    // 内核栈与首次切换入口
    proczero.kstack = KSTACK(0);
    proczero.ctx.sp = proczero.kstack + PGSIZE;
    proczero.ctx.ra = (uint64)trap_user_return;

    // 让当前CPU知道正在服务 proczero，然后切换到其内核执行流
    mycpu()->proc = &proczero;
    swtch(&mycpu()->ctx, &proczero.ctx);
}