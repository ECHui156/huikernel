/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab3 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/trap/trap_kernel.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-26  创建 Lab3 内核 Trap 处理骨架。
 *   2026-10-27  实现 S-mode 软件/外设中断分发、PLIC 处理与时钟 tick 更新。
 *   2026-12-01  接入 Lab4 Trap/返回路径框架。
 *   2026-12-19  关闭调试时钟输出并适配用户态 Trap。
 *   2026-12-20  修复 scause 原因码截断并增加异常表边界检查。
 *   2026-12-21  实现 Lab6 时钟抢占与调度返回现场恢复。
 *   2026-12-22  增加 VirtIO 磁盘中断分发。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"
#include "../proc/method.h"

// 中断信息
char *interrupt_info[16] = {
    "U-mode software interrupt",      // 0
    "S-mode software interrupt",      // 1
    "reserved-1",                     // 2
    "M-mode software interrupt",      // 3
    "U-mode timer interrupt",         // 4
    "S-mode timer interrupt",         // 5
    "reserved-2",                     // 6
    "M-mode timer interrupt",         // 7
    "U-mode external interrupt",      // 8
    "S-mode external interrupt",      // 9
    "reserved-3",                     // 10
    "M-mode external interrupt",      // 11
    "reserved-4",                     // 12
    "reserved-5",                     // 13
    "reserved-6",                     // 14
    "reserved-7",                     // 15
};

// 异常信息
char *exception_info[16] = {
    "Instruction address misaligned", // 0
    "Instruction access fault",       // 1
    "Illegal instruction",            // 2
    "Breakpoint",                     // 3
    "Load address misaligned",        // 4
    "Load access fault",              // 5
    "Store/AMO address misaligned",   // 6
    "Store/AMO access fault",         // 7
    "Environment call from U-mode",   // 8
    "Environment call from S-mode",   // 9
    "reserved-1",                     // 10
    "Environment call from M-mode",   // 11
    "Instruction page fault",         // 12
    "Load page fault",                // 13
    "reserved-2",                     // 14
    "Store/AMO page fault",           // 15
};

// 实现位于 trap.S
// 它是完整的内核态trap处理流程
extern void kernel_vector();

// scause去掉最高中断位后的S-mode中断原因码
#define IRQ_S_SOFTWARE 1 // S-mode软件中断 (M-mode时钟中断转发过来)
#define IRQ_S_EXTERNAL 9 // S-mode外设中断 (PLIC)

// 时钟中断测试:
// 0 - 不输出
// 1 - 每个tick输出一次"di da" (测试1)
// 2 - 每个tick输出一次ticks (测试2)
#define TIMER_TEST 0

// 初始化trap中各个核心共享的东西
void trap_kernel_init()
{
    // PLIC初始化
    plic_init();

    // 系统时钟创建
    timer_create();
}

// 初始化trap中各个核心独有的东西
void trap_kernel_inithart()
{
    // PLIC核心初始化
    plic_inithart();

    // 填写内核态中断处理函数
    w_stvec((uint64)kernel_vector);

    // 使能S-mode软件中断(接收M-mode转发的时钟中断)和外设中断(UART)
    w_sie(r_sie() | SIE_SSIE | SIE_SEIE);

    // 打开中断
    intr_on();
}

// 在kernel_vector()里面调用
// 内核态trap处理的核心逻辑
void trap_kernel_handler()
{
    uint64 sepc = r_sepc();       // 记录了发生异常时的PC值
    uint64 sstatus = r_sstatus(); // 与特权模式和中断相关的状态信息
    uint64 scause = r_scause();   // 引发trap的原因
    uint64 stval = r_stval();     // 发生trap时保存的附加信息 (不同trap类型不一样)

    // 确认trap来自S-mode且此时trap处于关闭状态
    assert(sstatus & SSTATUS_SPP, "trap_kernel_handler: not from s-mode");
    assert(intr_get() == 0, "trap_kernel_handler: interreput enabled");

    // 使用完整原因码，避免截断低4位导致不同异常编号混淆
    uint64 trap_id = scause & ~(1ULL << 63);

    /* 高位bit标识了是中断还是异常 */
    if (scause & (1ULL << 63)) {
        // 1-中断处理
        switch (trap_id) // 中断产生原因分类
        {
        case IRQ_S_SOFTWARE: // S-mode软件中断: 时钟中断
            timer_interrupt_handler();
            break;

        case IRQ_S_EXTERNAL: // S-mode外设中断: UART
            external_interrupt_handler();
            break;

        default: // 例外处理
            if (trap_id < 16)
                printf("\nunexpected interrupt: %s\n", interrupt_info[trap_id]);
            else
                printf("\nunexpected interrupt: unknown cause\n");
            printf("trap_id = %p, sepc = %p, stval = %p\n", trap_id, sepc, stval);
            panic("trap_kernel_handler");
        }
    } else {
        // 2-异常处理
        switch (trap_id) // 异常产生原因分类
        {

        default: // 例外处理
            if (trap_id < 16)
                printf("\nunexpected exception: %s\n", exception_info[trap_id]);
            else
                printf("\nunexpected exception: unknown cause\n");
            printf("trap_id = %p, sepc = %p, stval = %p\n", trap_id, sepc, stval);
            panic("trap_kernel_handler");
        }
    }

    // 若时钟路径发生过调度，返回前恢复本次进入时保存的CSR现场
    w_sepc(sepc);
    w_sstatus(sstatus);
}

// 外设中断处理 (基于PLIC，识别并处理UART与VirtIO磁盘中断)
void external_interrupt_handler()
{
    // 向PLIC领取中断号, 没有中断时返回0
    int irq = plic_claim();

    if (irq == 0)
        return;

    if (irq == UART_IRQ)
        uart_intr();
    else if (irq == VIRTIO_IRQ)
        virtio_disk_intr();
    else
    {
        printf("unexpected external interrupt: irq = %d\n", irq);
        panic("external_interrupt_handler: unexpected irq");
    }

    // 告知PLIC该中断处理完成
    plic_complete(irq);
}

// 时钟中断处理 (基于CLINT)
void timer_interrupt_handler()
{
    // 由于sys_timer是共享资源, 但每个CPU都能收到时钟中断
    // 所以只需要指定一个CPU(CPU-0)负责更新时钟
    if(mycpuid() == 0)
    {
        uint64 before = timer_get_ticks();
        timer_update();
        // 自检: 每次时钟中断ticks必须恰好加1
        assert(timer_get_ticks() == before + 1, "timer_interrupt_handler: ticks update failed");
    }

#if TIMER_TEST == 1
    // 测试1: 每个tick输出一次滴答
    printf("cpu %d:di da\n", mycpuid());
#elif TIMER_TEST == 2
    // 测试2: 只让CPU-0输出系统时钟, 避免重复
    if (mycpuid() == 0)
        printf("ticks = %d\n", (int)timer_get_ticks());
#endif

    // 清除 SSIP bit (S-mode software interrupt pending)
    // 宣布 S-mode 软件中断处理完成
    // 在 trap.S 里面有对应的两条命令, 去找找
    w_sip(r_sip() & ~2);

    // 时钟中断处理后促使当前RUNNING进程让出CPU
    proc_yield();
}