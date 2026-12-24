/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/lib/method.h（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-10  合并教师 Lab2 基础代码。
 *   2026-11-10  增加 print_lock/print_unlock 声明，配合 UART 中断回显串行化。
 *   2026-12-01  增加 myproc 声明。
 *   2026-12-22  合入教师 Lab8 接口声明。
 *   2026-12-23  合入教师 Lab9 接口声明并保留本项目扩展。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#pragma once

/* print.c: 标准输出与错误处理函数 */

void print_init(void);
void printf(const char *fmt, ...);
void print_lock(void);
void print_unlock(void);
void panic(const char *s);
void assert(bool condition, const char *warning);

/* console.c: 控制台 */

void cons_init();
uint32 cons_write(uint32 len, uint64 src, bool is_user_src);
uint32 cons_read(uint32 len, uint64 dst, bool is_user_dst);
void cons_edit(int c);

/* uart.c: UART驱动函数 */

void uart_init(void);
void uart_putc_sync(int c);
int uart_getc_sync(void);
void uart_intr(void);

/* cpu.c: 获得CPU信息 */

int mycpuid(void);
cpu_t *mycpu(void);
proc_t *myproc(void);

/* utils.c: 一些常用的工具函数 */

void memset(void *begin, uint8 data, uint32 n);
void memmove(void *dst, const void *src, uint32 n);
int strncmp(const char *p, const char *q, uint32 n);
int strlen(const char *str);
