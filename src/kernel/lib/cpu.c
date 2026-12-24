/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/lib/cpu.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-10  合并教师 Lab2 基础代码并保留本地模块。
 *   2026-12-01  增加 myproc 以支持 Lab4 进程上下文。
 *   2026-12-21  修复 myproc 读取缺少关中断保护的问题。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

static cpu_t cpus[NCPU];

cpu_t *mycpu(void)
{
    int hartid = r_tp();
    return &cpus[hartid];
}

int mycpuid(void)
{
    int hartid = r_tp();
    return hartid;
}

proc_t *myproc(void)
{
    push_off();
    proc_t *p = mycpu()->proc;
    pop_off();
    return p;
}