/*
 * 来源：ECNU OSLab 2026 课程实验框架
 * https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/loader/kernel.ld（other/lab9 @ a5b97aa）
 *
 * 本项目保留上游原有功能实现。
 * 2026-12-24：HuiKernel 项目组仅补充来源声明。
 *
 * 原有许可及版权声明保持有效，详见 LICENSE。
 */

OUTPUT_ARCH( "riscv" )
ENTRY( _entry )

SECTIONS
{
  . = 0x80000000;

  .text : {
    *(.text .text.*)
    . = ALIGN(0x1000);
    _trampoline = .;
    *(trampsec)
    . = ALIGN(0x1000);
    ASSERT(. - _trampoline == 0x1000, "error: trampoline larger than one page");
    PROVIDE(KERNEL_DATA = .);
  }

  .rodata : {
    . = ALIGN(16);
    *(.srodata .srodata.*) /* do not need to distinguish this from .rodata */
    . = ALIGN(16);
    *(.rodata .rodata.*)
  }

  .data : {
    . = ALIGN(16);
    *(.sdata .sdata.*) /* do not need to distinguish this from .data */
    . = ALIGN(16);
    *(.data .data.*)
  }

  .bss : {
    . = ALIGN(16);
    *(.sbss .sbss.*) /* do not need to distinguish this from .bss */
    . = ALIGN(16);
    *(.bss .bss.*)
  }

  . = ALIGN(4096);
  PROVIDE(ALLOC_BEGIN = .);
  PROVIDE(ALLOC_END = 0x80000000 + 128M);
}
