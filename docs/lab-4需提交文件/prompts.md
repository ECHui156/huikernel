# Lab4 AI 协作摘要（prompts.md）

- 使用工具：Claude Code（实际模型:DeepSeek-V4.1-Flash）
- 完整使用台账：`docs/ai-usage.md`

## 1. 梳理前置 Spec 填写方法（2026-12-19）

- **提示摘要**：阅读仓库，介绍 `前置Spec.md` 中 D1、D2、D3 所有“学生填写”区域如何填写；仅对话，不自主填写。
- **AI 关键输出**：结合 `README.md`、`trampoline.S`、`trap_user.c`、`proc.c`、`mem/type.h` 等说明：`scause` 判据与 `ecall` 仅前进一次、U→S→U 各节点职责和保存/恢复位置、`proc_make_first` 的字段与映射来源。
- **采纳与验证**：小组核对源码后用于填写 Spec；未修改测试预期或断言。

## 2. 填写 `前置Spec.md`（2026-12-19）

- **提示摘要**：在指导下，对学生在提示词中完成的“学生填写”部分，进行精简与用语标准化后，填写所有“学生填写”部分，内容精简。
- **AI 关键输出**：完成 D1–D3 六个填写区域，保留原问题和其他章节；D3 中一处重复拼接文字在后续整理时修正。
- **采纳与验证**：与框架事实及 `KSTACK(0)`、`TRAPFRAME`、`TRAMPOLINE` 等定义逐项对照。

## 3. 实现 D1、D2 涉及代码（2026-12-19）

- **提示摘要**：先读并理解 README、前置 Spec，实现 D1、D2 涉及的 TODO，并记录在 AI 使用文档中。
- **AI 修改**：`src/kernel/trap/trap_user.c`
  - `trap_user_handler`：读取 `scause`，先保存 `sepc`；仅 U-mode `ecall`（`scause == 8`）将保存的 PC 加 4 一次；分派 `SYS_helloworld` 输出 `proczero: hello world\n`；时钟/UART 中断调用既有处理函数且不修改 PC；将 `stvec` 切为 `kernel_vector`。
  - `trap_user_return`：关闭中断，填写下次进入内核的 `tf->user_to_kern_*` 字段，设置 `sstatus`、`sepc` 与高地址 `stvec`，经高地址跳板调用 `user_return(TRAPFRAME, 用户页表 SATP)`。
- **验证**：`make target/kernel/trap/trap_user.o` 在 `-Wall -Werror` 下编译通过；D3 完成后由官方测试一与用户态中断测试验证。

## 4. 实现 D3 涉及代码（2026-12-19）

- **提示摘要**：实现 D3 涉及的 TODO。
- **AI 修改**：`src/kernel/proc/proc.c`、`src/kernel/mem/kvm.c`
  - 实现 `proc_pgtbl_init`、`proc_make_first`：准备用户页表、trapframe、用户栈、裸二进制镜像映射和首次 `swtch`，权限按 `TRAPFRAME`/`TRAMPOLINE` 不加 `PTE_U`、用户页加 `PTE_U` 处理。
  - `kvm_init` 增加内核页表的 `TRAMPOLINE` 和 `KSTACK(0)` 映射。
- **验证**：`make build` 通过；`make run` 输出恰好两行 `proczero: hello world` 后保持用户循环；临时副本开启时钟调试输出可见 `cpu 0:di da`；UART 输入 `a` 后可见回显并能继续运行。
