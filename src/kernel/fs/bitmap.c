/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab7 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/fs/bitmap.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-21  合入教师 Lab7 骨架。
 *   2026-12-22  实现 bitmap 跨块分配、释放、打印与失败状态传播，配合 buffer 失败路径修复。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

extern super_block_t sb;

typedef enum {
    BITMAP_FOUND,
    BITMAP_FULL,
    BITMAP_ERROR
} bitmap_result_t;

/*
	扫描一个bitmap块中的有效bit, 找到第一个空闲bit, 设置1、写回并输出块内索引
	valid_count 为该bitmap块中有效的bit数量 (最后一块可能不足整块)
	返回 BITMAP_FOUND / BITMAP_FULL / BITMAP_ERROR (buffer_get 失败)
*/
static bitmap_result_t bitmap_search_and_set(uint32 bitmap_block_num,
                                             uint32 valid_count,
                                             uint32 *index_out)
{
    if (index_out == NULL)
        return BITMAP_ERROR;

    buffer_t *buf = buffer_get(bitmap_block_num);
    if (buf == NULL)
        return BITMAP_ERROR;
    uint32 byte_count = (valid_count + BIT_PER_BYTE - 1) / BIT_PER_BYTE;

    for (uint32 byte = 0; byte < byte_count; byte++) {
        uint8 cur = buf->data[byte];
        for (uint32 shift = 0; shift < BIT_PER_BYTE; shift++) {
            uint32 index = byte * BIT_PER_BYTE + shift;
            if (index >= valid_count)
                break;
            if (!(cur & (1U << shift))) {
                buf->data[byte] = (uint8)(cur | (1U << shift));
                buffer_write(buf);
                buffer_put(buf);
                *index_out = index;
                return BITMAP_FOUND;
            }
        }
    }

    buffer_put(buf);
    return BITMAP_FULL;
}

/*
	将block中第index个bit设为0
	成功清除并写回返回true
	已空闲(重复释放)、索引非法或获取buffer失败返回false, 不写回磁盘
*/
static bool bitmap_clear(uint32 bitmap_block_num, uint32 index)
{
    if (index >= BIT_PER_BLOCK)
        return false;

    uint32 byte = index / BIT_PER_BYTE;
    uint32 shift = index % BIT_PER_BYTE;
    uint8 mask = (uint8)(1U << shift);

    buffer_t *buf = buffer_get(bitmap_block_num);
    if (buf == NULL)
        return false;

    if (!(buf->data[byte] & mask)) {
        buffer_put(buf);
        return false;
    }

    buf->data[byte] &= (uint8)~mask;
    buffer_write(buf);
    buffer_put(buf);
    return true;
}

/*
	获取一个空闲block, 将data_bitmap对应bit设为1
	返回这个block的全局序号
*/
uint32 bitmap_alloc_block()
{
    for (uint32 block = 0; block < sb.data_bitmap_blocks; block++) {
        uint32 offset = block * BIT_PER_BLOCK;
        if (offset >= sb.data_blocks)
            break;

        uint32 valid_count = MIN(BIT_PER_BLOCK, sb.data_blocks - offset);
        uint32 index;
        bitmap_result_t result = bitmap_search_and_set(
            sb.data_bitmap_firstblock + block, valid_count, &index);
        if (result == BITMAP_ERROR)
            return (uint32)-1;
        if (result == BITMAP_FULL)
            continue;
        return sb.data_firstblock + offset + index;
    }
    return (uint32)-1;
}

/*
	获取一个空闲inode, 将inode_bitmap对应bit设为1
	返回这个inode的全局序号
*/
uint32 bitmap_alloc_inode()
{
    for (uint32 block = 0; block < sb.inode_bitmap_blocks; block++) {
        uint32 offset = block * BIT_PER_BLOCK;
        if (offset >= sb.total_inodes)
            break;

        uint32 valid_count = MIN(BIT_PER_BLOCK, sb.total_inodes - offset);
        uint32 index;
        bitmap_result_t result = bitmap_search_and_set(
            sb.inode_bitmap_firstblock + block, valid_count, &index);
        if (result == BITMAP_ERROR)
            return (uint32)-1;
        if (result == BITMAP_FULL)
            continue;
        return offset + index;
    }
    return (uint32)-1;
}

/* 尝试释放一个block, 将data_bitmap对应bit设为0; 成功返回true */
bool bitmap_try_free_block(uint32 block_num)
{
    if (block_num < sb.data_firstblock)
        return false;

    uint32 index = block_num - sb.data_firstblock;
    if (index >= sb.data_blocks)
        return false;

    uint32 bitmap_block = sb.data_bitmap_firstblock + index / BIT_PER_BLOCK;
    return bitmap_clear(bitmap_block, index % BIT_PER_BLOCK);
}

/* 释放一个block, 将data_bitmap对应bit设为0 */
void bitmap_free_block(uint32 block_num)
{
    (void)bitmap_try_free_block(block_num);
}

/* 尝试释放一个inode, 将inode_bitmap对应bit设为0; 成功返回true */
bool bitmap_try_free_inode(uint32 inode_num)
{
    if (inode_num >= sb.total_inodes)
        return false;

    uint32 bitmap_block = sb.inode_bitmap_firstblock + inode_num / BIT_PER_BLOCK;
    return bitmap_clear(bitmap_block, inode_num % BIT_PER_BLOCK);
}

/* 释放一个inode, 将inode_bitmap对应bit设为0 */
void bitmap_free_inode(uint32 inode_num)
{
    (void)bitmap_try_free_inode(inode_num);
}

/* 打印某个bitmap中所有分配出去的bit; 成功遍历返回true */
bool bitmap_try_print(bool print_data_bitmap)
{
    uint32 first_block, bitmap_blocks, total_bits;
    uint32 global_base, current_bit = 0;

    if (print_data_bitmap) {
		printf("data bitmap alloced bits:\n");
        first_block = sb.data_bitmap_firstblock;
        bitmap_blocks = sb.data_bitmap_blocks;
        total_bits = sb.data_blocks;
        global_base = sb.data_firstblock;
    } else {
		printf("inode bitmap alloced bits:\n");
		first_block = sb.inode_bitmap_firstblock;
        bitmap_blocks = sb.inode_bitmap_blocks;
        total_bits = sb.total_inodes;
        global_base = 0;
    }

    for (uint32 block = 0; block < bitmap_blocks; block++)
	{
        uint32 bitmap_block_num = first_block + block;
        uint32 bits_in_this_block = BIT_PER_BLOCK;

        // 最后一个 block 可能不满
        if (current_bit + BIT_PER_BLOCK > total_bits)
            bits_in_this_block = total_bits - current_bit;

        buffer_t *buf = buffer_get(bitmap_block_num);
        if (buf == NULL) {
            printf("buffer_get failed\n");
            return false;
        }

        // 遍历该 block 中的有效 bit
        for (uint32 byte = 0; byte < bits_in_this_block / BIT_PER_BYTE; byte++)
		{
            for (uint32 shift = 0; shift < BIT_PER_BYTE; shift++)
			{
                if (current_bit >= total_bits)
					break;

                uint8 mask = (uint8)(1U << shift);
                if (buf->data[byte] & mask)
                    printf("%d ", global_base + current_bit);
                current_bit++;
            }
        }
        buffer_put(buf);
    }
	printf("over!\n\n");
    return true;
}

/* 打印某个bitmap中所有分配出去的bit */
void bitmap_print(bool print_data_bitmap)
{
    (void)bitmap_try_print(print_data_bitmap);
}
