# Lab5 AI 协作摘要（prompts.md）

- 使用工具：Claude Code（实际模型：DeepSeek-V4.1-Flash）
- 完整使用台账：`docs/ai-usage.md`

## 1. 实现 D1、D2 相关 TODO（2026-12-20）

- **提示摘要**：根据 `README.md`、`前置Spec.md` 等相关文件，完成 D1、D2 相关 TODO。
- **AI 关键输出与修改**：
  - `src/kernel/mem/uvm.c`：实现 `uvm_copyin`、`uvm_copyout`、`uvm_copyin_str`（按页查询用户页表、检查权限、跨页分段复制）；实现 `uvm_heap_grow`、`uvm_heap_ungrow`、`uvm_ustack_grow`（按字节堆顶维护页映射，合法缺页连续补齐栈页）。
  - `src/kernel/syscall/sysfunc.c`：实现 `sys_copyin`、`sys_copyout`、`sys_copyinstr`、`sys_brk`，其中 `sys_copyin_str` 使用 `STR_MAXLEN + 1` 容量并保证缓冲区终止。
  - `src/kernel/trap/trap_user.c`：ecall 改为调用 `syscall()` 分发；增加 13/15 号页故障栈扩展处理，成功后更新 `ustack_npage` 并保持 `sepc` 重试。
  - `src/kernel/proc/type.h`、`src/kernel/proc/proc.c`：增加并初始化 `heap_base` 与 `mmap = NULL`。
- **采纳与验证**：在临时副本中构建并运行官方测试 1、测试 2（堆、栈）通过；记录见 `docs/ai-usage.md` 的 `AI-20261220-02`。

## 2. 实现 D3 相关 TODO（2026-12-20）

- **提示摘要**：根据 `README.md`、`前置Spec.md` 等相关文件，完成 D3 相关 TODO，并将相关内容记录进入 `docs/ai-usage.md`。
- **AI 关键输出与修改**：
  - `src/kernel/mem/mmap.c`：实现 `mmap_init`、`mmap_region_alloc`、`mmap_region_free`，维护受自旋锁保护的空闲节点链。
  - `src/kernel/mem/uvm.c`：实现 `uvm_mmap_find`、`uvm_mmap`、`uvm_munmap`（自动选址、有序链插入、相邻合并、拆分/裁剪、释放页表与物理页），并实现 `destroy_pgtbl` 递归销毁与 `uvm_copy_pgtbl` 独立复制。
  - `src/kernel/mem/method.h`：将 `uvm_mmap` 声明同步改为返回 `uint64`。
  - `src/kernel/syscall/sysfunc.c`：实现 `sys_mmap`、`sys_munmap` 的参数校验、页数换算、重叠/覆盖检查与调试输出。
  - `src/kernel/main.c`：正常启动路径在 `proc_make_first()` 前调用 `mmap_init()`。
- **采纳与验证**：在临时副本中按 README 运行测试 3（节点池）、测试 4（mmap/munmap 全部阶段）及页表复制/销毁测试通过；记录见 `docs/ai-usage.md` 的 `AI-20261220-03`。
