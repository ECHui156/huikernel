/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/main.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-09-28  完成 Lab1 双核启动入口与初始化。
 *   2026-10-10  合并教师 Lab2 基础代码并保留本地实现。
 *   2026-10-12  完成 Lab2 物理内存与页表初始化接入。
 *   2026-10-26  引入 Lab3 中断与异常初始化框架。
 *   2026-10-27  接入 Lab3 时钟与 Trap 初始化。
 *   2026-12-01  接入 Lab4 首进程初始化。
 *   2026-12-20  合入 Lab5/Lab6 骨架，接入 mmap 与进程模块初始化。
 *   2026-12-21  合入 Lab7 骨架并调整 Lab6 初始化顺序。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "arch/mod.h"
#include "lib/mod.h"
#include "mem/mod.h"
#include "trap/mod.h"
#include "proc/mod.h"
#include "fs/mod.h"

// cpu-0完成所有初始化后置1, 两个CPU再各自继续
volatile static int started = 0;

int main()
{
    int cpuid = mycpuid();

    if (cpuid == 0)
    {
        print_init();
        printf("cpu %d is booting!\n", cpuid);

        // 物理内存 + 内核页表
        pmem_init();
        kvm_init();
        kvm_inithart();

        // 初始化 mmap 节点仓库，早于首次节点申请
        mmap_init();
        virtio_disk_init();

        // 初始化进程模块并创建第一个用户进程 proczero
        proc_init();
        proc_make_first();

        // trap初始化: PLIC、系统时钟(共享) 以及本CPU的中断入口(独有)
        trap_kernel_init();
        trap_kernel_inithart();

        __sync_synchronize();
        started = 1;
    }
    else
    {
        // 等待cpu-0完成内核页表、进程和trap的共享初始化
        while (started == 0)
            ;
        __sync_synchronize();

        // 每个CPU都要开启自己的MMU和中断
        kvm_inithart();
        printf("cpu %d is booting!\n", cpuid);
        trap_kernel_inithart();
    }

    // 之后的工作全部交给调度器
    proc_scheduler();

    panic("main: never back!");
    return 0;
}
