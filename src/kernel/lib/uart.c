/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab1 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/lib/uart.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-10  合并教师 Lab2 基础代码。
 *   2026-10-27  适配 Lab3 UART 中断与输入回显。
 *   2026-11-10  修复 UART 中断源识别及输出串行化问题。
 *   2026-12-23  合入教师 Lab9 框架并保留本地修正。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

/* low-level driver routines for 16550a UART. */

#include "mod.h"

// from printf.c 终止输出的标志
extern volatile int panicked;

// uart 初始化
void uart_init(void)
{
  	// 关闭中断
	WriteReg(IER, 0x00);

	// 进入设置比特率的模式
	WriteReg(LCR, LCR_BAUD_LATCH);

	// 设置比特率的低位和高位，最终设置为38.4K
	WriteReg(0, 0x03);
  	WriteReg(1, 0x00);

	// 设置传输字节长度为8bit,不校验
	WriteReg(LCR, LCR_EIGHT_BITS);

	// 清零和使能FIFO模式
	WriteReg(FCR, FCR_FIFO_ENABLE | FCR_FIFO_CLEAR);

	// 使能输出队列和接收队列的中断
	WriteReg(IER, IER_TX_ENABLE | IER_RX_ENABLE);
}

// 单个字符输出
void uart_putc_sync(int c)
{
	// 关闭中断
	push_off();

	// 如果错误发生则卡住
	while (panicked)
		;

	// 等待TX队列进入idle状态
	while ((ReadReg(LSR) & LSR_TX_IDLE) == 0)
		;

	// 输出
	WriteReg(THR, c);

	// 开启中断
	pop_off();
}

// 单个字符输入
// 失败返回-1
int uart_getc_sync(void)
{
	if (ReadReg(LSR) & 0x01)
		return ReadReg(RHR);
	else
		return -1;
}

// 中断处理(键盘输入->屏幕输出)
void uart_intr(void)
{
	// 读取IIR判断中断来源:
	// bit0 = 0表示有中断, bits[3:1]是中断类型:
	//   001 = 发送队列空, 010 = 接收数据可用
	// (打开FIFO时bit6~7另有含义, 这里只关心低4位)
	int iir = ReadReg(ISR);
	if (iir & 0x01)
		return; // 没有待处理的中断

	int source = (iir >> 1) & 0x07;

	// 发送队列空中断: 输出使用轮询方式, 关闭发送中断避免反复触发
	if (source == 0x01)
	{
		WriteReg(IER, ReadReg(IER) & ~IER_TX_ENABLE);
		return;
	}

	// 只有"接收数据可用"(010)或FIFO字符超时(110)才需要读取RHR
	if (source != 0x02 && source != 0x06)
		return;

	// 回显与printf共用print_lk, 避免多核下字符级交错
	print_lock();

	while (1)
	{
		int c = uart_getc_sync();
		if (c == -1)
			break;

		cons_edit(c);
	}

	print_unlock();
}
