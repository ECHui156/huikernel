/*
 * 来源：ECNU OSLab 2026 课程实验框架
 * https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/loader/user.ld（other/lab9 @ a5b97aa）
 *
 * 本项目保留上游原有功能实现。
 * 2026-12-24：HuiKernel 项目组仅补充来源声明。
 *
 * 原有许可及版权声明保持有效，详见 LICENSE。
 */

OUTPUT_ARCH( "riscv" )
ENTRY( main )

SECTIONS
{
    . = 0x1000;

    .text : {
        *(.text .text.*)
    }

    .rodata : {
        . = ALIGN(16);
        *(.srodata .srodata.*)
        . = ALIGN(16);
        *(.rodata .rodata.*)
        . = ALIGN(0x1000);
    }

    .data : {
        . = ALIGN(16);
        *(.sdata .sdata.*)
        . = ALIGN(16);
        *(.data .data.*)
    }

    .bss : {
        . = ALIGN(16);
        *(.sbss .sbss.*)
        . = ALIGN(16);
        *(.bss .bss.*)
    }
}