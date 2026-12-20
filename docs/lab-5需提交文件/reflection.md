# Lab5 反思：一次 Spec 与代码审查发现

## 背景

在完成 D3 的 mmap 与用户页表生命周期实现后，复核 `前置Spec.md` 与 `README.md` 时，重点检查了 `sys_mmap` 的返回约定、`uvm_mmap` 的骨架声明，以及 D1/D2 中的边界条件是否真正落实到代码中。

## 发现

1. **`uvm_mmap` 骨架返回类型与系统调用契约冲突**
   - 教师骨架在 `mem/method.h` 与 `uvm.c` 中把 `uvm_mmap` 声明为 `void`；
   - 但 `sys_mmap(begin, len)` 的成功契约要求返回实际映射起始地址，特别是 `begin == 0` 自动选址时，用户事先无法知道最终地址，只能由 `uvm_mmap` 选择并向上返回；
   - 如果只修改 `sys_mmap` 而保留 `void`，自动选址成功时用户会错误得到 0，测试中无法验证自动选址结果。
   - 因此同步将 `mem/method.h` 声明和 `uvm.c` 定义改为 `uint64 uvm_mmap(...)`，成功返回最终 `begin`，并在 `uvm_mmap` 内部完成显式地址校验、自动选址、有序链合并与页映射。

2. **D1 字符串复制边界需由调用方预留终止符**
   - `uvm_copyin_str` 返回 `void`，最多复制 `maxlen` 字节；达到上限且未遇到 `\0` 时不保证目标字符串终止；
   - 若在仅有 `maxlen` 字节的缓冲区外写 `dst[maxlen] = 0`，会造成内核越界写；
   - 因此 `sys_copyinstr` 使用 `char buf[STR_MAXLEN + 1]`，调用 `uvm_copyin_str(..., STR_MAXLEN)` 后在自身容量内设置 `buf[STR_MAXLEN] = '\0'`，并避免依赖错误返回值；边界行为已通过 `test 1` 与自测打印字符串验证。

3. **mmap 内部失败与系统调用层非法参数的区分**
   - `sys_mmap` 在调用 `uvm_mmap` 前检查零长度、未页对齐、越界和与已有区域重叠，非法时返回 `-1` 且不修改进程链表；
   - `uvm_mmap`/`uvm_munmap` 内部按骨架约定对非法状态 panic；通过边界自测验证了重叠请求、部分未映射 munmap 均返回 `-1`，原映射保持不变。

## 处理与验证

- 在临时副本中运行官方测试 4 的全部 14 个 `sys_mmap`/`sys_munmap` 阶段，区域链依次覆盖预期合并与拆分，自动选址请求正确将 `[0,13)` 扩展为 `[0,23)`，最终回到 `empty`。
- 边界自测中检查 `sys_mmap(0, 10*PGSIZE)` 返回 `MMAP_BEGIN`（`mmap_auto: PASS`），重叠 mmap 返回 `-1`（`mmap_overlap: PASS`），部分未映射区间的 munmap 返回 `-1`（`munmap_unmapped_part: PASS`）。
- 页表生命周期自拟测试验证复制后的用户页物理地址独立、修改副本不影响原表、trapframe 独立而 trampoline 共享、销毁副本后原表完整（输出 `lifecycle test passed`）。

## 结论

Spec 中的接口契约和边界条件必须逐条对照代码检查：`uvm_mmap` 的返回类型、字符串缓冲区的终止符归属、系统调用层与内部内存层的错误处理边界都会直接影响用户可见行为和内存安全。实现阶段按已写清的决策修正代码，并通过真实 QEMU 运行结果验证，而不是修改 Spec 去迁就骨架。
