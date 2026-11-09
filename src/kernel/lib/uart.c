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

		if (c == '\r' || c == '\n')
		{
			// 回车/换行: 回到行首并换到下一行
			uart_putc_sync('\r');
			uart_putc_sync('\n');
		}
		else if (c == '\b' || c == 0x7f)
		{
			// Backspace/DEL: 退格, 用空格覆盖原字符, 再退格
			uart_putc_sync('\b');
			uart_putc_sync(' ');
			uart_putc_sync('\b');
		}
		else
		{
			// 普通字符直接回显
			uart_putc_sync(c);
		}
	}

	print_unlock();
}
