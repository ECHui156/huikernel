/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab4 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/proc/method.h（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-01  接入 Lab4 进程接口声明。
 *   2026-12-20  合入 Lab6 骨架接口声明。
 *   2026-12-23  合入 Lab9 骨架并增加 proc_set_name 声明。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#pragma once

// proc.c: 进程管理相关

void proc_init();                                   // 进程模块初始化
void proc_set_name(proc_t *p, const char *name);    // 设置有界进程名
proc_t *proc_alloc();                               // 进程申请
void proc_free(proc_t *p);                          // 进程释放

pgtbl_t proc_pgtbl_init(uint64 trapframe);          // 页表初始化
void proc_make_first();                             // 创建第一个用户进程
int proc_fork();                                    // 复制子进程
int proc_wait(uint64 addr);                         // 等待子进程退出
void proc_exit(int exit_state);                     // 进程退出
void proc_yield();                                  // 进程放弃CPU
void proc_sleep(void *sleep_space, spinlock_t *lk); // 进程睡眠
void proc_wakeup(void *sleep_space);                // 进程唤醒
void proc_sched();                                  // 进程切换到调度器
void proc_scheduler();                              // 调度器选择合适的进程执行

// exec.c: 重置进程以执行ELF文件

int proc_exec(char *path, char **argv);             // 准备新进程