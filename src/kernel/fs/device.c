/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab9 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/fs/device.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-23  合入教师 Lab9 骨架；实现设备表初始化、/dev 节点创建、打开检查与读写分发，完善已删除 cwd 和打开模式校验。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"
#include "../mem/method.h"
#include "../syscall/type.h"

device_t device_table[N_DEVICE];

/* 以下六个设备回调由 ECNU OSLab 2026 Lab9 框架提供。 */
/* 标准输入设备 */
static uint32 device_stdin_read(uint32 len, uint64 dst, bool is_user_dst)
{
	return cons_read(len, dst, is_user_dst);
}

/* 标准输出设备 */
static uint32 device_stdout_write(uint32 len, uint64 src, bool is_user_src)
{
	return cons_write(len, src, is_user_src);
}

/* 标准错误输出设备 */
static uint32 device_stderr_write(uint32 len, uint64 src, bool is_user_src)
{
	printf("ERROR: ");
	return cons_write(len, src, is_user_src);
}

/* 无限0流 */
static uint32 device_zero_read(uint32 len, uint64 dst, bool is_user_dst)
{
	uint32 write_len = 0, cut_len = 0;

	uint64 src = (uint64)pmem_alloc(true);
	proc_t *p = myproc();

	while (write_len < len)
	{
		cut_len = MIN(len - write_len, PGSIZE);
		
		if (is_user_dst)
			uvm_copyout(p->pgtbl, dst, src, cut_len);
		else
			memmove((void*)dst, (void*)src, cut_len);

		dst += cut_len;
		write_len += cut_len;
	}

	pmem_free(src, true);

	return write_len;
}

/* 空设备读取 */
static uint32 device_null_read(uint32 len, uint64 dst, bool is_user_dst)
{
	return 0;
}

/* 空设备写入 */
static uint32 device_null_write(uint32 len, uint64 src, bool is_user_src)
{
	return len;
}

/* 彩蛋: 笨蛋GPT */
static uint32 device_gpt0_write(uint32 len, uint64 src, bool is_user_src)
{
	char tmp[STR_MAXLEN + 1];
	proc_t *p = myproc();

	if (len > STR_MAXLEN)
		return 0;

	tmp[len] = '\0';

	if (is_user_src)
		uvm_copyin(p->pgtbl, (uint64)tmp, src, len);
	else
		memmove(tmp, (void*)src, len);

	if (strncmp(tmp, "Hello", len) == 0) {
		printf("Hi, I am gpt0!\n");
	} else if (strncmp(tmp, "Guess who I am", len) == 0) {
		printf("Your procid is %d and name is %s.\n", p->pid, p->name);
	} else if (strncmp(tmp, "How many free memory left", len) == 0) {
		uint32 kernel_free_pages, user_free_pages;
		pmem_stat(&kernel_free_pages, &user_free_pages);
		printf("We have %d free pages in kernel space, %d free pages in user space!\n",
			kernel_free_pages, user_free_pages);
	} else if (strncmp(tmp, "Good job", len) == 0) {
		printf("Thanks for your kind words!\n");
	} else {
		printf("Sorry, I can not understand it.\n");
	}

	return len;
}

/* 以下设备注册与管理函数由 HuiKernel 项目组基于教师设备表接口实现或修改。 */
/* 注册设备 */
static void device_register(uint32 index, char* name,
	uint32(*read)(uint32, uint64, bool),
	uint32(*write)(uint32, uint64, bool))
{
	assert(index < N_DEVICE, "device_register: invalid index");
	assert(name != NULL, "device_register: name is NULL");

	memset(device_table[index].name, 0, MAXLEN_FILENAME);
	uint32 len = MIN(strlen(name), MAXLEN_FILENAME - 1);
	memmove(device_table[index].name, name, len);
	device_table[index].name[len] = '\0';
	device_table[index].read = read;
	device_table[index].write = write;
}

/* 确保绝对路径目录/dev存在且类型正确 */
static void device_ensure_dev_dir()
{
	inode_t *dev = path_to_inode("/dev");
	if (dev == NULL) {
		dev = path_create_inode("/dev", INODE_TYPE_DIR,
		                        INODE_MAJOR_DEFAULT, INODE_MINOR_DEFAULT);
		assert(dev != NULL, "device_init: create /dev failed");
		inode_put(dev);
		return;
	}

	inode_lock(dev);
	bool valid = (dev->disk_info.type == INODE_TYPE_DIR);
	inode_unlock(dev);
	inode_put(dev);
	assert(valid, "device_init: /dev is not a directory");
}

/* 确保绝对路径设备节点存在且类型/设备号匹配 */
static void device_ensure_node(char *path, uint16 major)
{
	inode_t *ip = path_to_inode(path);
	if (ip == NULL) {
		ip = path_create_inode(path, INODE_TYPE_DIVICE, major,
		                       INODE_MINOR_DEFAULT);
		assert(ip != NULL, "device_init: create device node failed");
		inode_put(ip);
		return;
	}

	inode_lock(ip);
	bool valid = (ip->disk_info.type == INODE_TYPE_DIVICE &&
	              ip->disk_info.major == major &&
	              ip->disk_info.minor == INODE_MINOR_DEFAULT);
	inode_unlock(ip);
	inode_put(ip);
	assert(valid, "device_init: existing device node mismatch");
}

/* 初始化device_table并确保/dev下设备节点存在 */
void device_init()
{
	memset(device_table, 0, sizeof(device_table));
	device_register(INODE_MAJOR_STDIN, "stdin", device_stdin_read, NULL);
	device_register(INODE_MAJOR_STDOUT, "stdout", NULL, device_stdout_write);
	device_register(INODE_MAJOR_STDERR, "stderr", NULL, device_stderr_write);
	device_register(INODE_MAJOR_ZERO, "zero", device_zero_read, NULL);
	device_register(INODE_MAJOR_NULL, "null", device_null_read, device_null_write);
	device_register(INODE_MAJOR_GPT0, "gpt0", NULL, device_gpt0_write);

	device_ensure_dev_dir();
	device_ensure_node("/dev/stdin", INODE_MAJOR_STDIN);
	device_ensure_node("/dev/stdout", INODE_MAJOR_STDOUT);
	device_ensure_node("/dev/stderr", INODE_MAJOR_STDERR);
	device_ensure_node("/dev/zero", INODE_MAJOR_ZERO);
	device_ensure_node("/dev/null", INODE_MAJOR_NULL);
	device_ensure_node("/dev/gpt0", INODE_MAJOR_GPT0);
}

/* 检查文件major字段的合法性 */
bool device_open_check(uint16 major, uint32 open_mode)
{
	if (major <= INODE_MAJOR_DEFAULT || major >= N_DEVICE)
		return false;
	if (device_table[major].name[0] == '\0')
		return false;

	uint32 allowed = FILE_OPEN_READ | FILE_OPEN_WRITE | FILE_OPEN_CREATE;
	if ((open_mode & ~allowed) != 0)
		return false;
	if ((open_mode & (FILE_OPEN_READ | FILE_OPEN_WRITE)) == 0)
		return false;

	if ((open_mode & FILE_OPEN_READ) && device_table[major].read == NULL)
		return false;
	if ((open_mode & FILE_OPEN_WRITE) && device_table[major].write == NULL)
		return false;
	return true;
}

/* 从设备文件中读取数据 */
uint32 device_read_data(uint16 major, uint32 len, uint64 dst, bool is_user_dst)
{
	if (!device_open_check(major, FILE_OPEN_READ))
		return 0;
	return device_table[major].read(len, dst, is_user_dst);
}

/* 向设备文件写入数据 */
uint32 device_write_data(uint16 major, uint32 len, uint64 src, bool is_user_src)
{
	if (!device_open_check(major, FILE_OPEN_WRITE))
		return 0;
	return device_table[major].write(len, src, is_user_src);
}
