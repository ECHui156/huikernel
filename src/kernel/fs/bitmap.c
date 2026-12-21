#include "mod.h"

extern super_block_t sb;

/*
	查询一个block中的所有bit, 找到空闲bit, 设置1并返回
	如果没有空闲bit, 返回-1
	valid_count 为该bitmap块中有效的bit数量 (最后一块可能不足整块)
*/
static uint32 bitmap_search_and_set(uint32 bitmap_block_num, uint32 valid_count)
{
    buffer_t *buf = buffer_get(bitmap_block_num);
    if (buf == NULL)
        return (uint32)-1;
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
                return index;
            }
        }
    }

    buffer_put(buf);
    return (uint32)-1;
}

/*
	将block中第index个bit设为0
	若该bit原本已为0 (如重复释放) 则不写回磁盘
*/
static void bitmap_clear(uint32 bitmap_block_num, uint32 index)
{
    uint32 byte = index / BIT_PER_BYTE;
    uint32 shift = index % BIT_PER_BYTE;
    uint8 mask = (uint8)(1U << shift);

    buffer_t *buf = buffer_get(bitmap_block_num);
    if (buf == NULL)
        return;
    if (buf->data[byte] & mask) {
        buf->data[byte] = (uint8)(buf->data[byte] & ~mask);
        buffer_write(buf);
    }
    buffer_put(buf);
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
        uint32 index = bitmap_search_and_set(sb.data_bitmap_firstblock + block, valid_count);
        if (index != (uint32)-1)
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
        uint32 index = bitmap_search_and_set(sb.inode_bitmap_firstblock + block, valid_count);
        if (index != (uint32)-1)
            return offset + index;
    }
    return (uint32)-1;
}

/* 释放一个block, 将data_bitmap对应bit设为0 */
void bitmap_free_block(uint32 block_num)
{
    if (block_num < sb.data_firstblock ||
        block_num >= sb.data_firstblock + sb.data_blocks)
        return;

    uint32 index = block_num - sb.data_firstblock;
    uint32 bitmap_block = sb.data_bitmap_firstblock + index / BIT_PER_BLOCK;
    bitmap_clear(bitmap_block, index % BIT_PER_BLOCK);
}

/* 释放一个inode, 将inode_bitmap对应bit设为0 */
void bitmap_free_inode(uint32 inode_num)
{
    if (inode_num >= sb.total_inodes)
        return;

    uint32 bitmap_block = sb.inode_bitmap_firstblock + inode_num / BIT_PER_BLOCK;
    bitmap_clear(bitmap_block, inode_num % BIT_PER_BLOCK);
}

/* 打印某个bitmap中所有分配出去的bit */
void bitmap_print(bool print_data_bitmap)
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
            return;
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
}
