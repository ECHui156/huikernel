/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/lib/type.h（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-10  合并教师 Lab2 基础代码。
 *   2026-10-27  修正 IER 收发中断位定义。
 *   2026-12-01  增加 CPU 字段、对齐宏及进程类型依赖，适配 Lab4。
 *   2026-12-23  合入教师 Lab9 框架并保留本地修正。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#pragma once
#include "../arch/type.h"
#include "../proc/type.h"
#include <stdarg.h>

// the UART control registers.
// some have different meanings for
// read vs write.
// see http://byterunner.com/16550.html

#define RHR 0 // receive holding register (for input bytes)
#define THR 0 // transmit holding register (for output bytes)
#define IER 1 // interrupt enable register
#define IER_TX_ENABLE (1 << 1) // bit1: THR empty interrupt
#define IER_RX_ENABLE (1 << 0) // bit0: received data available interrupt
#define FCR 2 // FIFO control register
#define FCR_FIFO_ENABLE (1 << 0)
#define FCR_FIFO_CLEAR (3 << 1) // clear the content of the two FIFOs
#define ISR 2                   // interrupt status register
#define LCR 3                   // line control register
#define LCR_EIGHT_BITS (3 << 0)
#define LCR_BAUD_LATCH (1 << 7) // special mode to set baud rate
#define LSR 5                   // line status register
#define LSR_RX_READY (1 << 0)   // input is waiting to be read from RHR
#define LSR_TX_IDLE (1 << 5)    // THR can accept another character to send

// 读写寄存器的宏定义
#define Reg(reg) ((volatile unsigned char *)(UART_BASE + reg))
#define ReadReg(reg) (*(Reg(reg)))
#define WriteReg(reg, v) (*(Reg(reg)) = (v))

// UART 相关
#define UART_BASE 0x10000000ul
#define UART_IRQ 10

// 帮助
#define MAX(a, b) ((a) > (b) ? (a) : (b)) // 取大
#define MIN(a, b) ((a) < (b) ? (a) : (b)) // 取小
#define ALIGN_UP(addr, refer) (((addr) + (refer) - 1) & ~((refer) - 1)) // 向上对齐
#define ALIGN_DOWN(addr, refer) ((addr) & ~((refer) - 1))               // 向下对齐

// CPU
typedef struct cpu
{
    int noff;       // 关中断的深度
    int origin;     // 第一次关中断前的状态
    proc_t *proc;   // cpu上运行的进程
    context_t ctx;  // 内核自身上下文
} cpu_t;


#define CONSOLE_INPUT_BUF 128

// console
typedef struct console
{
    spinlock_t lk;
    char buf[CONSOLE_INPUT_BUF];
    int read_idx;
    int writ_idx;
    int edit_idx;
} console_t;
