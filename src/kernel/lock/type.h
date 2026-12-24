/*
 * 来源：ECNU OSLab 2026 课程实验框架
 * https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/lock/type.h（other/lab9 @ a5b97aa）
 *
 * 本项目保留上游原有功能实现。
 * 2026-12-24：HuiKernel 项目组仅补充来源声明。
 *
 * 原有许可及版权声明保持有效，详见 LICENSE。
 */

#pragma once
#include "../arch/type.h"

/* 自旋锁 */
typedef struct spinlock
{
    int locked; // 是否上锁
    char *name; // 锁的名字
    int cpuid;  // 持有该锁的CPU
} spinlock_t;

/* 睡眠锁 */
typedef struct sleeplock
{
    spinlock_t lock; // 保护下面的字段
    int locked; // 是否上锁
    char *name; // 锁的名字
    int pid; // 持有该锁的进程ID
} sleeplock_t;