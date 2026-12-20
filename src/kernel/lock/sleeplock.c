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
