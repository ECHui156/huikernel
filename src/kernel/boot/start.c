/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/boot/start.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-09-28  完成 Lab1 M-mode 到 S-mode 启动流程。
 *   2026-10-26  引入 Trap 头文件并适配 Lab3 启动阶段。
 *   2026-10-27  实现 medeleg/mideleg 委托、MPIE 使能与 timer_init 调用。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "../arch/mod.h"
#include "../trap/mod.h"

// 每个CPU在运行操作系统时需要一个初始的函数栈
__attribute__((aligned(16))) uint8 CPU_stack[4096 * NCPU];

extern void main();

void start()
{
    // 暂时不开启分页，使用物理地址
    w_satp(0);

    // 切换到S-mode后无法访问M-mode的寄存器
    // 所以需要将hartid存到可访问的寄存器tp
    // 之后可以用mycpuid函数访问它
    int id = r_mhartid();
    w_tp(id);

    // 委托S-mode处理所有trap (异常和S/U-mode中断)
    // M-mode时钟中断(MIE_MTIE)不能委托, 仍由timer_vector处理
    w_medeleg(0xffff);
    w_mideleg(0xffff);

    // 修改mstatus寄存器，假装上一个状态是S-mode
    uint64 status = r_mstatus();
    status &= ~MSTATUS_MPP_MASK;
    status |= MSTATUS_MPP_S;
    // mret会把MIE设置为MPIE, 需要保证进入S-mode后M-mode中断仍然使能
    status |= MSTATUS_MPIE;
    w_mstatus(status);

    // 设置M-mode的返回地址
    w_mepc((uint64)main);

    // 时钟中断初始化 (唯一需要在M-mode处理的中断)
    // 每个CPU都要设置自己的MTIMECMP、mscratch和mtvec
    // 放在mepc设置之后, 保证此时中断到来也能正确返回main
    timer_init();

    // 触发状态迁移，回到上一个状态（M-mode->S-mode）
    asm volatile("mret");
}