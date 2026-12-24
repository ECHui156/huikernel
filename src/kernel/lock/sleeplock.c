/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab6 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/lock/sleeplock.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-20  合入教师 Lab6 骨架。
 *   2026-12-21  实现睡眠锁初始化、持有判断、获取、释放与唤醒；修复持有状态读取同步。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"
#include "../proc/method.h"

// 睡眠锁初始化
void sleeplock_init(sleeplock_t *lk, char *name)
{
    spinlock_init(&lk->lock, name);
    lk->locked = 0;
    lk->name = name;
    lk->pid = 0;
}

// 检查当前进程是否持有睡眠锁
bool sleeplock_holding(sleeplock_t *lk)
{
    proc_t *p = myproc();

    spinlock_acquire(&lk->lock);
    bool held = p != NULL && lk->locked && lk->pid == p->pid;
    spinlock_release(&lk->lock);

    return held;
}

// 当前进程尝试获取睡眠锁, 失败进入睡眠状态
void sleeplock_acquire(sleeplock_t *lk)
{
    proc_t *p = myproc();
    assert(p != NULL, "sleeplock_acquire: no current proc");

    spinlock_acquire(&lk->lock);
    while (lk->locked)
    {
        // 以睡眠锁对象地址为等待通道, 交接内部自旋锁后阻塞
        proc_sleep(lk, &lk->lock);
    }
    lk->locked = 1;
    lk->pid = p->pid;
    spinlock_release(&lk->lock);
}

// 释放睡眠锁, 唤醒其他等待睡眠锁的进程
void sleeplock_release(sleeplock_t *lk)
{
    proc_t *p = myproc();
    assert(p != NULL, "sleeplock_release: no current proc");

    spinlock_acquire(&lk->lock);
    assert(lk->locked && lk->pid == p->pid, "sleeplock_release: not owner");
    lk->locked = 0;
    lk->pid = 0;
    spinlock_release(&lk->lock);

    proc_wakeup(lk);
}
