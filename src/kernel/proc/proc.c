/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab4 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/proc/proc.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-01  引入 Lab4 进程模块骨架。
 *   2026-12-19  实现首个用户进程、页表初始化与内核切换。
 *   2026-12-20  合入 Lab5/Lab6 骨架并保留本地进程实现。
 *   2026-12-21  实现多进程调度、生命周期、时钟等待与睡眠锁支持；修复调度中断状态、myproc 保护与锁序。
 *   2026-12-22  合入 Lab7 磁盘初始化上下文，首进程进入内核时调用 fs_init。
 *   2026-12-23  实现 Lab9 进程文件资源、cwd/标准流与 exec 接口适配。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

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

/* ------------本地变量----------- */

// 进程结构体数组 + 第一个用户进程的指针
static proc_t proc_list[N_PROC];
static proc_t *proczero;

// 全局pid + 保护它的锁
static int global_pid;
static spinlock_t pid_lk;

// 保护父子关系、wait 扫描和 exit 发布
static spinlock_t wait_lk;

// 每个CPU的轮转扫描起点, 避免最低槽位长期垄断
static int sched_next[NCPU];

static void proc_try_wakeup(proc_t *p);

/* 设置进程名称(仅用于debug) */
void proc_set_name(proc_t *p, const char *name)
{
    int i = 0;
    while (i < (int)sizeof(p->name) - 1 && name[i] != '\0')
    {
        p->name[i] = name[i];
        i++;
    }
    p->name[i] = '\0';
}

/* 获取一个pid */
static int alloc_pid()
{
    int tmp = 0;
    spinlock_acquire(&pid_lk);
    assert(global_pid > 0, "alloc_pid: overflow");
    tmp = global_pid++;
    spinlock_release(&pid_lk);
    return tmp;
}

/* 为首进程初始化cwd和标准输入输出文件 */
static void proc_init_first_files(proc_t *p)
{
    static char *paths[3] = {"/dev/stdin", "/dev/stdout", "/dev/stderr"};
    static uint32 modes[3] = {FILE_OPEN_READ, FILE_OPEN_WRITE, FILE_OPEN_WRITE};

    inode_t *root = inode_get(ROOT_INODE);
    if (root == NULL)
        panic("proc_return: get root inode failed");
    p->cwd = root;

    for (uint32 i = 0; i < 3; i++) {
        file_t *file = file_open(paths[i], modes[i]);
        if (file == NULL) {
            for (uint32 j = 0; j < i; j++) {
                if (p->open_file[j] != NULL) {
                    file_close(p->open_file[j]);
                    p->open_file[j] = NULL;
                }
            }
            if (p->cwd != NULL) {
                inode_put(p->cwd);
                p->cwd = NULL;
            }
            panic("proc_return: open standard file failed");
        }
        p->open_file[i] = file;
    }
}

/* 释放进程锁 + trap_user_return */
static void proc_return()
{
    proc_t *p = myproc();
    assert(p != NULL, "proc_return: no current proc");
    assert(spinlock_holding(&p->lk), "proc_return: proc lock not held");

    spinlock_release(&p->lk);

    // proczero首次进入内核时初始化文件系统 (此时已释放进程锁, 可睡眠等待磁盘)
    if (p->pid == 1) {
        fs_init();
        proc_init_first_files(p);
    }

    trap_user_return();

    panic("proc_return: returned");
}

/* 进程模块初始化 */
void proc_init()
{
    spinlock_init(&pid_lk, "pid");
    spinlock_init(&wait_lk, "wait");
    global_pid = 1;
    proczero = NULL;

    for (int i = 0; i < NCPU; i++)
        sched_next[i] = 0;

    for (int i = 0; i < N_PROC; i++)
    {
        proc_t *p = &proc_list[i];
        spinlock_init(&p->lk, "proc");

        p->pid = 0;
        p->name[0] = '\0';
        p->state = UNUSED;
        p->parent = NULL;
        p->exit_code = 0;
        p->sleep_space = NULL;

        p->pgtbl = NULL;
        p->heap_top = 0;
        p->heap_base = 0;
        p->ustack_npage = 0;
        p->mmap = NULL;
        p->tf = NULL;

        p->kstack = 0;
        memset(&p->ctx, 0, sizeof(context_t));

        p->cwd = NULL;
        for (int j = 0; j < N_OPEN_FILE_PER_PROC; j++)
            p->open_file[j] = NULL;
    }
}

/*
    申请一个UNUSED进程结构体(返回时带锁)
    并执行通用的初始化逻辑
*/
proc_t *proc_alloc()
{
    for (int i = 0; i < N_PROC; i++)
    {
        proc_t *p = &proc_list[i];
        spinlock_acquire(&p->lk);
        if (p->state == UNUSED)
        {
            p->pid = alloc_pid();
            proc_set_name(p, "proc");
            p->parent = NULL;
            p->exit_code = 0;
            p->sleep_space = NULL;

            p->pgtbl = NULL;
            p->heap_top = 0;
            p->heap_base = 0;
            p->ustack_npage = 0;
            p->mmap = NULL;

            p->cwd = NULL;
            for (int j = 0; j < N_OPEN_FILE_PER_PROC; j++)
                p->open_file[j] = NULL;

            p->tf = (trapframe_t *)pmem_alloc(false);
            memset(p->tf, 0, PGSIZE);

            // 内核栈按PCB槽位规划, 由kvm_init预先映射
            p->kstack = KSTACK(i);
            memset(&p->ctx, 0, sizeof(context_t));
            p->ctx.ra = (uint64)proc_return;
            p->ctx.sp = p->kstack + PGSIZE;

            // 状态由调用者在初始化完成后发布为RUNNABLE
            return p;
        }
        spinlock_release(&p->lk);
    }

    return NULL;
}

/*
    回收一个进程结构体并释放它包含的资源
    tips: 调用者需要持有进程锁
*/
void proc_free(proc_t *p)
{
    assert(p != NULL, "proc_free: p is NULL");
    assert(spinlock_holding(&p->lk), "proc_free: proc lock not held");
    assert(p->state == ZOMBIE, "proc_free: process is not ZOMBIE");
    assert(p->cwd == NULL, "proc_free: cwd not cleared");
    for (int i = 0; i < N_OPEN_FILE_PER_PROC; i++)
        assert(p->open_file[i] == NULL, "proc_free: open_file not cleared");

    if (p->pgtbl != NULL)
    {
        // 释放页表、用户物理页(含trapframe)和页表页
        uvm_destroy_pgtbl(p->pgtbl);
        p->pgtbl = NULL;
    }
    p->tf = NULL;

    mmap_region_t *m = p->mmap;
    while (m != NULL)
    {
        mmap_region_t *next = m->next;
        mmap_region_free(m);
        m = next;
    }
    p->mmap = NULL;

    p->pid = 0;
    p->name[0] = '\0';
    p->parent = NULL;
    p->exit_code = 0;
    p->sleep_space = NULL;
    p->heap_top = 0;
    p->heap_base = 0;
    p->ustack_npage = 0;
    p->kstack = 0;
    memset(&p->ctx, 0, sizeof(context_t));

    // 最后发布UNUSED，避免其他核提前分配尚未清理完的槽位
    p->state = UNUSED;
}

/*
    获得一个初始化过的用户页表
    完成trapframe和trampoline的映射
*/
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
*/
void proc_make_first()
{
    proc_t *p = proc_alloc();
    assert(p != NULL, "proc_make_first: no free proc");
    proczero = p;
    proc_set_name(proczero, "proczero");

    // trapframe物理页由proc_alloc申请, 这里建立用户页表
    proczero->pgtbl = proc_pgtbl_init((uint64)proczero->tf);

    // 用户栈：TRAPFRAME 下方一页，栈向低地址增长
    uint64 ustack_pa = (uint64)pmem_alloc(false);
    vm_mappages(proczero->pgtbl, TRAPFRAME - PGSIZE, ustack_pa, PGSIZE,
                PTE_R | PTE_W | PTE_U);
    proczero->ustack_npage = 1;

    // 用户代码+数据：复制裸二进制镜像到一页并映射到 USER_BASE
    assert(initcode_len <= PGSIZE, "proc_make_first: initcode too large");
    uint64 code_pa = (uint64)pmem_alloc(false);
    memmove((void *)code_pa, initcode, initcode_len);
    vm_mappages(proczero->pgtbl, USER_BASE, code_pa, PGSIZE,
                PTE_R | PTE_W | PTE_X | PTE_U);
    proczero->heap_top = USER_BASE + PGSIZE;
    proczero->heap_base = proczero->heap_top;
    proczero->mmap = NULL;

    // 用户入口与初始用户栈顶
    proczero->tf->user_to_kern_epc = USER_BASE;
    proczero->tf->sp = TRAPFRAME;

    // 所有必要资源就绪后发布, 由调度器首次经proc_return切入用户态
    proczero->state = RUNNABLE;
    spinlock_release(&proczero->lk);
}

/* 深拷贝父进程的mmap区域描述链表 */
static mmap_region_t *proc_copy_mmap(mmap_region_t *src)
{
    mmap_region_t *head = NULL;
    mmap_region_t **tail = &head;

    for (mmap_region_t *cur = src; cur != NULL; cur = cur->next)
    {
        mmap_region_t *node = mmap_region_alloc();
        node->begin = cur->begin;
        node->npages = cur->npages;
        node->next = NULL;
        *tail = node;
        tail = &node->next;
    }

    return head;
}

/*
    父进程产生子进程
    UNUSED -> RUNNABLE
*/
int proc_fork()
{
    proc_t *parent = myproc();
    assert(parent != NULL, "proc_fork: no current proc");

    // 统一锁序: wait_lk 在子进程锁之前
    spinlock_acquire(&wait_lk);
    proc_t *child = proc_alloc();
    if (child == NULL)
    {
        spinlock_release(&wait_lk);
        return -1;
    }

    proc_set_name(child, parent->name);
    child->parent = parent;

    // 建立独立用户页表并复制父进程用户地址空间
    child->pgtbl = proc_pgtbl_init((uint64)child->tf);
    uvm_copy_pgtbl(parent->pgtbl, child->pgtbl,
                   parent->heap_top, parent->ustack_npage, parent->mmap);

    child->heap_top = parent->heap_top;
    child->heap_base = parent->heap_base;
    child->ustack_npage = parent->ustack_npage;
    child->mmap = proc_copy_mmap(parent->mmap);

    // 继承用户现场, 修改子进程的fork返回值为0
    memmove(child->tf, parent->tf, sizeof(trapframe_t));
    child->tf->a0 = 0;

    // 继承父进程的cwd与打开文件引用, 空槽保持为空
    if (parent->cwd != NULL)
        child->cwd = inode_dup(parent->cwd);
    else
        child->cwd = NULL;
    for (int i = 0; i < N_OPEN_FILE_PER_PROC; i++) {
        if (parent->open_file[i] != NULL)
            child->open_file[i] = file_dup(parent->open_file[i]);
        else
            child->open_file[i] = NULL;
    }

    child->state = RUNNABLE;
    int pid = child->pid;
    spinlock_release(&child->lk);
    spinlock_release(&wait_lk);
    return pid;
}

/*
    进程主动放弃CPU控制权
    RUNNING->RUNNABLE
*/
void proc_yield()
{
    proc_t *p = myproc();
    if (p == NULL)
        return;

    spinlock_acquire(&p->lk);
    if (p->state == RUNNING)
    {
        p->state = RUNNABLE;
        proc_sched();
    }
    spinlock_release(&p->lk);
}

/*
    当父进程退出时, 让它的所有子进程认proczero为父
    因为proczero永不退出, 可以回收子进程的资源
*/
static void proc_reparent(proc_t *parent)
{
    assert(parent != NULL, "proc_reparent: parent is NULL");
    assert(spinlock_holding(&wait_lk), "proc_reparent: wait_lk not held");

    bool wake_proczero = false;
    for (int i = 0; i < N_PROC; i++)
    {
        proc_t *c = &proc_list[i];
        if (c == parent)
            continue;

        spinlock_acquire(&c->lk);
        if (c->parent == parent)
        {
            c->parent = proczero;
            if (c->state == ZOMBIE)
                wake_proczero = true;
        }
        spinlock_release(&c->lk);
    }

    if (wake_proczero)
    {
        spinlock_acquire(&proczero->lk);
        proc_try_wakeup(proczero);
        spinlock_release(&proczero->lk);
    }
}

/*
    唤醒等待呼叫的进程
    由proc_exit调用
    tips: 调用者需要持有p的进程锁
*/
static void proc_try_wakeup(proc_t *p)
{
    assert(p != NULL, "proc_try_wakeup: p is NULL");
    assert(spinlock_holding(&p->lk), "proc_try_wakeup: p->lk not held");

    if (p->state == SLEEPING && p->sleep_space == p)
    {
        p->sleep_space = NULL;
        p->state = RUNNABLE;
    }
}

/*
    进程退出
    RUNNING -> ZOMBIE
*/
void proc_exit(int exit_code)
{
    proc_t *p = myproc();
    assert(p != NULL, "proc_exit: no current proc");
    assert(p != proczero, "proc_exit: proczero cannot exit");

    // 与wait/reparent保持一致的锁顺序: wait_lk -> p->lk -> 目标进程锁
    spinlock_acquire(&wait_lk);
    spinlock_acquire(&p->lk);
    assert(p->state == RUNNING, "proc_exit: process is not RUNNING");

    p->exit_code = exit_code;
    p->state = ZOMBIE;

    proc_reparent(p);

    proc_t *parent = p->parent;
    if (parent != NULL)
    {
        assert(parent != p, "proc_exit: self parent");
        spinlock_acquire(&parent->lk);
        proc_try_wakeup(parent);
        spinlock_release(&parent->lk);
    }

    // 切出时只保留当前进程锁
    spinlock_release(&wait_lk);
    proc_sched();
    panic("proc_exit: returned");
}

/*
    父进程等待一个子进程进入ZOMBIE状态
    1. 如果等到: 释放子进程, 返回子进程的pid, 将子进程的退出状态传出到user_addr
    2. 如果发现没孩子: 返回-1
    3. 如果没等到: 父进程进入睡眠状态
*/
int proc_wait(uint64 user_addr)
{
    proc_t *p = myproc();
    assert(p != NULL, "proc_wait: no current proc");

    spinlock_acquire(&wait_lk);
    for (;;)
    {
        bool have_child = false;

        for (int i = 0; i < N_PROC; i++)
        {
            proc_t *c = &proc_list[i];
            if (c == p)
                continue;

            spinlock_acquire(&c->lk);
            if (c->parent == p)
            {
                have_child = true;
                if (c->state == ZOMBIE)
                {
                    int pid = c->pid;
                    int exit_code = c->exit_code;
                    file_t *files[N_OPEN_FILE_PER_PROC];
                    for (int j = 0; j < N_OPEN_FILE_PER_PROC; j++) {
                        files[j] = c->open_file[j];
                        c->open_file[j] = NULL;
                    }
                    inode_t *cwd = c->cwd;
                    c->cwd = NULL;

                    proc_free(c);
                    spinlock_release(&c->lk);
                    spinlock_release(&wait_lk);

                    // wait(0)表示忽略退出状态, 不能写零地址
                    if (user_addr != 0)
                        uvm_copyout(p->pgtbl, user_addr,
                                    (uint64)&exit_code, (uint32)sizeof(exit_code));

                    for (int j = 0; j < N_OPEN_FILE_PER_PROC; j++) {
                        if (files[j] != NULL)
                            file_close(files[j]);
                    }
                    if (cwd != NULL)
                        inode_put(cwd);
                    return pid;
                }
            }
            spinlock_release(&c->lk);
        }

        if (!have_child)
        {
            spinlock_release(&wait_lk);
            return -1;
        }

        // proc_sleep 释放wait_lk并阻塞, 返回前重新获取wait_lk
        proc_sleep(p, &wait_lk);
    }
}

/*
    进程等待sleep_space对应的资源, 进入睡眠状态
    RUNNING -> SLEEPING
*/
void proc_sleep(void *sleep_space, spinlock_t *lock)
{
    proc_t *p = myproc();
    assert(p != NULL, "proc_sleep: no current proc");
    assert(lock != NULL && spinlock_holding(lock), "proc_sleep: lock not held");

    // 先取得进程锁, 再登记等待对象/状态并交接条件锁
    spinlock_acquire(&p->lk);
    assert(p->state == RUNNING, "proc_sleep: process is not RUNNING");
    p->sleep_space = sleep_space;
    p->state = SLEEPING;
    spinlock_release(lock);

    // 切出时只持当前进程锁
    proc_sched();

    // 恢复运行时持进程锁, 清理通道后重新获取原条件锁
    p->sleep_space = NULL;
    spinlock_release(&p->lk);
    spinlock_acquire(lock);
}

/*
    唤醒所有等待sleep_space的进程
    SLEEPING -> RUNNABLE
*/
void proc_wakeup(void *sleep_space)
{
    for (int i = 0; i < N_PROC; i++)
    {
        proc_t *p = &proc_list[i];
        spinlock_acquire(&p->lk);
        if (p->state == SLEEPING && p->sleep_space == sleep_space)
        {
            p->sleep_space = NULL;
            p->state = RUNNABLE;
        }
        spinlock_release(&p->lk);
    }
}

/*
    用户进程切换到调度器
    tips: 调用者保证持有当前进程的锁
*/
void proc_sched()
{
    proc_t *p = myproc();
    assert(p != NULL, "proc_sched: no current proc");
    assert(p->state != RUNNING, "proc_sched: process is still RUNNING");
    assert(spinlock_holding(&p->lk), "proc_sched: proc lock not held");
    assert(mycpu()->noff == 1, "proc_sched: holding extra spinlocks");
    assert(intr_get() == 0, "proc_sched: interrupts enabled");

    // 跨核切换后需要用当前CPU的mycpu()恢复切出前的中断状态来源
    int saved_origin = mycpu()->origin;
    swtch(&p->ctx, &mycpu()->ctx);
    mycpu()->origin = saved_origin;
}

/*
    调度器
    RUNNABLE->RUNNING
*/
void proc_scheduler()
{
    int cpuid = mycpuid();
    for (;;)
    {
        // 调度器空闲扫描时允许中断, 以便接收时钟并唤醒/抢占
        intr_on();

        int start = sched_next[cpuid];
        for (int n = 0; n < N_PROC; n++)
        {
            int i = (start + n) % N_PROC;
            proc_t *p = &proc_list[i];
            spinlock_acquire(&p->lk);
            if (p->state == RUNNABLE)
            {
                p->state = RUNNING;
                sched_next[cpuid] = (i + 1) % N_PROC;
                mycpu()->proc = p;
                swtch(&mycpu()->ctx, &p->ctx);

                // 进程通过proc_sched切回时仍持有p->lk, 在此完成交接
                mycpu()->proc = NULL;
                spinlock_release(&p->lk);
                break;
            }
            spinlock_release(&p->lk);
        }
    }
}
