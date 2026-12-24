/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab3 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/trap/timer.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-26  创建 Lab3 M-mode 时钟与 S-mode ticks 基础实现。
 *   2026-10-27  实现 timer_create/update/get_ticks 的锁保护与 tick 统计。
 *   2026-12-20  合入教师 Lab6 骨架接口。
 *   2026-12-21  实现 timer_wait 睡眠等待并接入进程唤醒。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"
#include "../proc/method.h"

/*-------------------- 工作在M-mode --------------------*/

// in trap.S M-mode时钟中断处理流程()
extern void timer_vector();

// 每个CPU在时钟中断中需要的临时空间
static uint64 mscratch[NCPU][5];

// 时钟初始化
void timer_init()
{
    // 获取当前cpuid
    int hartid = r_tp();

    // 设置初始值 cmp_time = cur_time + time_interval
    *(uint64*)CLINT_MTIMECMP(hartid) = *(uint64*)CLINT_MTIME + INTERVAL;

    // cur_mscratch 指向当前CPU的msrcatch数组
    uint64* cur_mscratch = mscratch[hartid];

    // cur_mscratch[1] [2] [3]先空着, 在trap.S里使用
    cur_mscratch[3] = CLINT_MTIMECMP(hartid); // cmp_time
    cur_mscratch[4] = INTERVAL;               // interval

    // 存放到临时寄存器, 便于与trap.S中的timer_vector协作
    w_mscratch((uint64)cur_mscratch);

    // 设置 M-mode 中断处理函数
    w_mtvec((uint64)timer_vector);

    // 打开 M-mode 中断总开关
    w_mstatus(r_mstatus() | MSTATUS_MIE);

    // 打开 M-mode 时钟中断分开关
    w_mie(r_mie() | MIE_MTIE);
}

/*--------------------- 工作在S-mode --------------------*/

// 全局系统时钟
static timer_t sys_timer;

// 时钟创建
void timer_create()
{
    sys_timer.ticks = 0;
    spinlock_init(&sys_timer.lk, "timer");
}

// 时钟更新
void timer_update()
{
    // ticks是多个CPU共享的, 且自增是"读-改-写"操作, 必须加锁
    spinlock_acquire(&sys_timer.lk);
    sys_timer.ticks++;
    // 每tick唤醒时钟通道等待者, 由等待者在条件锁下重查是否到期
    proc_wakeup(&sys_timer);
    spinlock_release(&sys_timer.lk);
}

// 获取滴答数量 (不把sys_timer暴露出去, 只提供安全的访问接口)
uint64 timer_get_ticks()
{
    spinlock_acquire(&sys_timer.lk);
    uint64 ticks = sys_timer.ticks;
    spinlock_release(&sys_timer.lk);
    return ticks;
}

// 让进程睡眠ntick个时钟周期
void timer_wait(uint64 ntick)
{
    if (ntick == 0)
        return;

    spinlock_acquire(&sys_timer.lk);
    uint64 start = sys_timer.ticks;
    while (sys_timer.ticks - start < ntick)
    {
        // 以sys_timer为等待通道, sys_timer.lk为条件锁睡眠
        proc_sleep(&sys_timer, &sys_timer.lk);
    }
    spinlock_release(&sys_timer.lk);
}
