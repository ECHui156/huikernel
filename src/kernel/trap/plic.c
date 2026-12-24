/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab3 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/trap/plic.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-26  创建 Lab3 PLIC 初始化与 UART 中断支持。
 *   2026-12-22  增加 VirtIO 磁盘中断优先级与使能。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

// PLIC初始化
void plic_init()
{
    // 设置UART与VirtIO磁盘中断优先级
    *(uint32 *)(PLIC_PRIORITY(UART_IRQ)) = 1;
    *(uint32 *)(PLIC_PRIORITY(VIRTIO_IRQ)) = 1;
}

// PLIC核心初始化
void plic_inithart()
{
    int hartid = mycpuid();
    // 使能UART与VirtIO磁盘中断
    *(uint32 *)PLIC_SENABLE(hartid) = (1U << UART_IRQ) | (1U << VIRTIO_IRQ);
    // 设置响应阈值
    *(uint32 *)PLIC_SPRIORITY(hartid) = 0;
}

// 获取中断号
int plic_claim(void)
{
    int hartid = mycpuid();
    int irq = *(uint32 *)PLIC_SCLAIM(hartid);
    return irq;
}

// 确认该中断号对应中断已经完成
void plic_complete(int irq)
{
    int hartid = mycpuid();
    *(uint32 *)PLIC_SCLAIM(hartid) = irq;
}