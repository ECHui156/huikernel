/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab4 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/trap/trap_user.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-01  创建 Lab4 用户态 Trap 处理骨架。
 *   2026-12-19  实现首次用户态 Trap/返回、ecall 与时钟/UART 中断处理。
 *   2026-12-20  修正 scause 完整原因码判断；改造为系统调用分发与页故障栈扩展。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

// in trampoline.S
extern char trampoline[];  // 内核和用户切换的代码
extern char user_vector[]; // 用户触发陷阱进入内核
extern char user_return[]; // 内核处理完毕返回用户

// in trap.S
extern char kernel_vector[]; // 内核态trap处理流程, 进入内核后应当切换中断处理入口

// in trap_kernel.c
extern char *interrupt_info[16]; // 中断错误信息
extern char *exception_info[16]; // 异常错误信息

// scause去掉最高中断位后的S-mode中断原因码
#define IRQ_S_SOFTWARE 1 // S-mode软件中断 (M-mode时钟中断转发过来)
#define IRQ_S_EXTERNAL 9 // S-mode外设中断 (PLIC)

// 在user_vector()里面调用
// 用户态trap处理的核心逻辑
void trap_user_handler()
{
    uint64 sepc = r_sepc();       // 记录了发生异常时的PC值
    uint64 sstatus = r_sstatus(); // 与特权模式和中断相关的状态信息
    uint64 scause = r_scause();   // 引发trap的原因
    uint64 stval = r_stval();     // 发生trap时保存的附加信息

    // 确认trap来自U-mode且此时trap处于关闭状态
    assert(!(sstatus & SSTATUS_SPP), "trap_user_handler: not from u-mode");
    assert(intr_get() == 0, "trap_user_handler: interrupt enabled");

    proc_t *p = myproc();
    assert(p != NULL && p->tf != NULL, "trap_user_handler: no current proc");
    trapframe_t *tf = p->tf;

    // 先记录用户PC；只有U-mode ecall分支才需要将其前进4字节
    tf->user_to_kern_epc = sepc;

    // 内核处理期间若再次trap，应进入内核trap入口
    w_stvec((uint64)kernel_vector);

    // 使用完整原因码，避免截断低4位导致不同异常编号混淆
    uint64 trap_id = scause & ~(1ULL << 63);

    if (scause & (1ULL << 63)) {
        // 中断：返回后从被打断的指令继续执行，不修改保存的PC
        switch (trap_id) {
        case IRQ_S_SOFTWARE: // S-mode软件中断: 时钟中断
            timer_interrupt_handler();
            break;

        case IRQ_S_EXTERNAL: // S-mode外设中断: UART
            external_interrupt_handler();
            break;

        default:
            if (trap_id < 16)
                printf("\nunexpected interrupt: %s\n", interrupt_info[trap_id]);
            else
                printf("\nunexpected interrupt: unknown cause\n");
            printf("trap_id = %p, sepc = %p, stval = %p\n", trap_id, sepc, stval);
            panic("trap_user_handler");
        }
    } else if (scause == 8) {
        // U-mode ecall：越过当前的4字节ecall指令后由系统调用表分发
        tf->user_to_kern_epc += 4;
        syscall();
    } else if (trap_id == 13 || trap_id == 15) {
        // Load/Store Page Fault：尝试按合法栈扩展处理，成功后保持sepc重试
        printf("page fault occured! trap id = %d\n", (int)trap_id);
        uint64 old_npage = p->ustack_npage;
        uint64 new_npage = uvm_ustack_grow(p->pgtbl, old_npage, stval);
        if (new_npage == (uint64)-1) {
            if (trap_id < 16)
                printf("\nunexpected exception: %s\n", exception_info[trap_id]);
            else
                printf("\nunexpected exception: unknown cause\n");
            printf("trap_id = %p, sepc = %p, stval = %p\n", trap_id, sepc, stval);
            panic("trap_user_handler");
        }
        printf("ustack_npage: %d -> %d\n", (int)old_npage, (int)new_npage);
        p->ustack_npage = new_npage;
    } else {
        // 其他异常暂不支持
        if (trap_id < 16)
            printf("\nunexpected exception: %s\n", exception_info[trap_id]);
        else
            printf("\nunexpected exception: unknown cause\n");
        printf("trap_id = %p, sepc = %p, stval = %p\n", trap_id, sepc, stval);
        panic("trap_user_handler");
    }

    trap_user_return();
}

// 调用user_return()
// 内核态返回用户态
void trap_user_return()
{
    proc_t *p = myproc();
    assert(p != NULL && p->tf != NULL, "trap_user_return: no current proc");
    trapframe_t *tf = p->tf;

    // 返回准备期间关闭中断，避免切换过程中被打断
    intr_off();

    // 准备下一次从用户态进入内核所需的信息
    tf->user_to_kern_satp = r_satp();         // 内核页表
    tf->user_to_kern_sp = p->kstack + PGSIZE; // 进程内核栈顶
    tf->user_to_kern_trapvector = (uint64)trap_user_handler;
    tf->user_to_kern_hartid = r_tp();

    // 设置返回U-mode所需的状态与PC
    uint64 sstatus = r_sstatus();
    sstatus &= ~SSTATUS_SPP;
    sstatus |= SSTATUS_SPIE;
    w_sstatus(sstatus);
    w_sepc(tf->user_to_kern_epc);

    // 设置用户态trap入口，使用两张页表共有的高地址跳板
    w_stvec(TRAMPOLINE + ((uint64)user_vector - (uint64)trampoline));

    // 通过高地址跳板返回用户态：user_return(TRAPFRAME, 用户页表SATP)
    uint64 user_satp = MAKE_SATP(p->pgtbl);
    uint64 user_ret = TRAMPOLINE + ((uint64)user_return - (uint64)trampoline);
    ((void (*)(uint64, uint64))user_ret)(TRAPFRAME, user_satp);
}