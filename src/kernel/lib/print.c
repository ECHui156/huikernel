/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/lib/print.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-09-28  完成 Lab1 printf/assert 等基础输出实现。
 *   2026-11-10  增加 print_lock/print_unlock，串行化 UART 回显与输出。
 *   2026-12-19  修正 %p 与 %x 的格式化对应关系。
 *   2026-12-23  合入教师 Lab9 框架并保留本地实现。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

/* 标准输出和报错机制 */

#include "mod.h"

static char digits[] = "0123456789abcdef";

/* printf的自旋锁 */
static spinlock_t print_lk;

/* 初始化uart + 初始化printf锁 */
void print_init(void)
{
    uart_init();
    cons_init();
    spinlock_init(&print_lk, "printf");
}

/* 供UART中断回显等其它输出路径使用, 保证与printf共享UART的原子性 */
void print_lock(void)
{
    spinlock_acquire(&print_lk);
}

void print_unlock(void)
{
    spinlock_release(&print_lk);
}

/* %d %p */
static void printint(int xx, int base, int sign)
{
    char buf[16];
    int i;
    uint32 x;

    if (sign && (sign = xx < 0))
        x = -xx;
    else
        x = xx;

    i = 0;
    do
    {
        buf[i++] = digits[x % base];
    } while ((x /= base) != 0);

    if (sign)
        buf[i++] = '-';

    while (--i >= 0)
        uart_putc_sync(buf[i]);
}

/* %x */
static void printptr(uint64 x)
{
    uart_putc_sync('0');
    uart_putc_sync('x');
    for (int i = 0; i < (sizeof(uint64) * 2); i++, x <<= 4)
        uart_putc_sync(digits[x >> (sizeof(uint64) * 8 - 4)]);
}

/*
    标准化输出, 需要支持:
    1. %d (32位有符号数,以10进制输出)
    2. %p (32位无符号数,以16进制输出)
    3. %x (64位无符号数,以0x开头的16进制输出)
    4. %c (单个字符)
    5. %s (字符串)
    提示: stdarg.h中的va_list中包括你需要的参数地址
*/
void printf(const char *fmt, ...)
{
    va_list ap;
    char *s;
    int i;

    va_start(ap, fmt);
    spinlock_acquire(&print_lk);

    for (i = 0; fmt[i] != '\0'; i++)
    {
        if (fmt[i] != '%')
        {
            uart_putc_sync(fmt[i]);
            continue;
        }

        i++;
        switch (fmt[i])
        {
        case 'd':
            printint(va_arg(ap, int), 10, 1);
            break;
        case 'p':
            printptr(va_arg(ap, uint64));
            break;
        case 'x':
            printint(va_arg(ap, uint32), 16, 0);
            break;
        case 'c':
            uart_putc_sync((char)va_arg(ap, int));
            break;
        case 's':
            s = va_arg(ap, char *);
            for (; *s; s++)
                uart_putc_sync(*s);
            break;
        case '%':
            uart_putc_sync('%');
            break;
        default:
            uart_putc_sync('%');
            uart_putc_sync(fmt[i]);
            break;
        }
    }

    spinlock_release(&print_lk);
    va_end(ap);
}



/* 如果发生panic, UART的停止标志 */
volatile int panicked = 0;

/* 报错并终止输出 */
void panic(const char *s)
{
    printf("panic! %s\n", s);
    panicked = 1;
    while (1)
        ;
}

/* 如果不满足条件, 则调用panic */
void assert(bool condition, const char *warning)
{
    if (!condition)
        panic(warning);
}
