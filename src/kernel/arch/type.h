/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/arch/type.h（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-26  Lab3 阶段合入并调整文件格式。
 *   2026-10-27  补充 MSTATUS_MPIE 定义，支持 M-mode 返回 S-mode 后保持中断使能。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#pragma once

/* 基本类型定义 */

typedef char int8;
typedef short int16;
typedef int int32;
typedef long long int64;
typedef unsigned char uint8;
typedef unsigned short uint16;
typedef unsigned int uint32;
typedef unsigned long long uint64;
typedef unsigned long long reg;

typedef enum
{
    false = 0,
    true = 1
} bool;

#ifndef NULL
#define NULL ((void *)0)
#endif


/* OS 全局变量 */

#define NCPU 2 // 最大CPU数量


/* RISC-V 架构常量与宏定义 */

/* Machine Status Register (mstatus) */
#define MSTATUS_MPP_MASK (3L << 11)
#define MSTATUS_MPP_M (3L << 11)
#define MSTATUS_MPP_S (1L << 11)
#define MSTATUS_MPP_U (0L << 11)
#define MSTATUS_MPIE (1L << 7)
#define MSTATUS_MIE (1L << 3)

/* Supervisor Status Register (sstatus) */
#define SSTATUS_SPP (1L << 8)
#define SSTATUS_SPIE (1L << 5)
#define SSTATUS_UPIE (1L << 4)
#define SSTATUS_SIE (1L << 1)
#define SSTATUS_UIE (1L << 0)

/* Supervisor Interrupt Enable (sie) */
#define SIE_SEIE (1L << 9) // S-mode 外设中断
#define SIE_STIE (1L << 5) // S-mode 时钟中断
#define SIE_SSIE (1L << 1) // S-mode 软件中断

/* Machine-mode Interrupt Enable (mie) */
#define MIE_MEIE (1L << 11) // M-mode 外设中断
#define MIE_MTIE (1L << 7)  // M-mode 时钟中断
#define MIE_MSIE (1L << 3)  // M-mode 软件中断
