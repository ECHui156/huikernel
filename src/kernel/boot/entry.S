/*
 * 来源：ECNU OSLab 2026 课程实验框架
 * https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/boot/entry.S（other/lab1 @ 00f7ec8）
 *
 * 本项目保留上游原有功能实现。
 * 2026-12-24：HuiKernel 项目组仅补充来源声明。
 *
 * 原有许可及版权声明保持有效，详见 LICENSE。
 */

# kernel.ld 将_entry作为整个OS的起点放置到0x80000000处
# qemu会自动跳转到0x80000000处并开始执行
# 注意: 此时是M-mode

.section .text
.global _entry
_entry:
        # CPU_stack 定义于start.c中
        # sp = CPU_stack + ((hartid + 1) * 4096)
        # 将sp置于当前CPU的内核栈的栈顶
        la sp, CPU_stack
        li a0, 4096
        csrr a1, mhartid
        addi a1, a1, 1
        mul a0, a0, a1
        add sp, sp, a0
        # 跳转到start
        call start
spin:
        j spin
