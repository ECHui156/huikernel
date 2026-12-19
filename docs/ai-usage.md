# AI 工具使用记录（Lab4）

本文件用于记录 Lab4 过程中 AI 工具的使用情况，包括使用的工具、对应任务、关键提示摘要、AI 输出、人工审查与验证结果。提交时可将关键条目整理到 `prompts.md` 与 `reflection.md`。

## 1. 使用规范

- 只记录实际发生的 AI 协作，不补写、不虚构提示或结果。
- 记录提示时保留关键约束即可，不必粘贴整段对话；避免写入个人信息或敏感内容。
- AI 输出必须经人工审查，并通过构建/测试或其他可观察结果验证后再采纳。
- 被拒绝、修改或导致失败的 AI 建议同样记录，便于后续反思。
- 涉及 `前置Spec.md` D1–D3 的内容，应记录 AI 是否遵守已写明的决策，以及是否需要修订决策或代码。

## 2. 工具与环境

| 项目 | 内容 |
| --- | --- |
| 小组/成员 | 惠子谋 |
| 主要 AI 工具及版本 | Claude Code（模型：DeepSeek-V4.1-Flash） |
| 使用日期范围 | 2026-12-19 |
| 关联分支 | `lab-4` |

## 3. 使用记录

| 日期 | 阶段/任务 | 关联决策或文件 | 提示摘要 | AI 给出的关键内容 | 采纳与人工修改 | 验证方法与结果 |
| --- | --- | --- | --- | --- | --- | --- |
| 2026-12-19 | 阅读仓库并梳理 `前置Spec.md` 填写要点 | `前置Spec.md` D1–D3 | 阅读仓库，介绍如何填写 D1–D3 的所有“学生填写”区域，仅对话、不修改文件 | 梳理了 `ecall` 返回 PC、U→S→U 流程、首进程可运行条件及对应源码依据 | 经人工核对后用于填写 Spec | 对照 `trap_user.c`、`trampoline.S`、`proc.c`、`mem/type.h` 等源码确认 |
| 2026-12-19 | 填写 `前置Spec.md` | `前置Spec.md` D1–D3 | 填写所有“学生填写”区域，内容精简 | 给出 D1–D3 六个区域的精简决策与验证描述 | 已采用并写入提交目录 | 官方测试一、二及自主测试均验证通过 |
| 2026-12-19 | 实现 D1、D2 涉及的 TODO | `前置Spec.md` D1/D2；`src/kernel/trap/trap_user.c` | 先读并理解 README、前置 Spec，实现 D1、D2 涉及的 TODO 并记录在 AI 使用文档中 | 在 `trap_user_handler` 中记录 `sepc`、仅对 U-mode ecall 的保存 PC 加 4、分派 `SYS_helloworld` 并接入时钟/UART 中断分支；在 `trap_user_return` 中准备下次进入信息并设置返回状态，经高地址跳板调用 `user_return` | 已采用并提交 | `make target && make target/kernel/trap/trap_user.o` 编译通过（`-Wall -Werror`）；D3 完成后官方测试一、二与自主测试验证通过 |
| 2026-12-19 | 实现 D3 涉及的 TODO | `前置Spec.md` D3；`src/kernel/proc/proc.c`、`src/kernel/mem/kvm.c` | 实现 D3 涉及的 TODO | 实现 `proc_pgtbl_init`、`proc_make_first`，并在 `kvm_init` 增加 `TRAMPOLINE` 与 `KSTACK(0)` 映射 | 已采用并提交 | `make build` 通过；官方测试一输出两行 `proczero: hello world` 后保持用户循环；官方测试二显示时钟标记与 UART 回显；自主测试输出 5 行 |
| 2026-12-19 | 完成 Lab4 提交材料与证据 | `docs/lab-4需提交文件/`、`前置Spec.md` | 完成所有还需处理的事项，并按 `Spec提交模板.md` 在 `docs/` 新建提交文件夹 | 修复 D3 重复文字；生成 `prompts.md`、`reflection.md`、`tests/self-test.md` 与三张真实运行截图；整理提交模板清单 | 已核对并补填组员（惠子谋）与模型信息 | 测试一/二与自主测试均在真实 QEMU 输出上捕获并渲染；自主测试使用临时副本连续 5 次系统调用 |

## 4. 单次协作详细记录模板

### AI-20261219-03 · 2026-12-19 · 实现 D1、D2 涉及的 TODO

- **版本与范围**：`lab-4`（起点 `bc45efe`）；关联 `前置Spec.md` D1、D2；修改 `src/kernel/trap/trap_user.c`。
- **工具与模型**：Claude Code；DeepSeek-V4.1-Flash。
- **场景与输入**：用户提示：“先读并理解 README、前置 Spec ，实现D1,D2涉及的TODO并记录在AI使用文档中”。上下文包含 `README.md`、`前置Spec.md`、`src/kernel/trap/trampoline.S`、`src/kernel/proc/type.h`、`src/kernel/mem/type.h` 等。
- **AI 成果**：
  - `trap_user_handler`：读取 `scause`，区分中断（最高位为 1）与异常；先保存 `sepc` 到 `tf->user_to_kern_epc`，仅在 U-mode ecall（`scause == 8`）分支加 4；按 `tf->a7` 分派 `SYS_helloworld` 输出 `proczero: hello world\n`；时钟/UART 中断调用既有的 `timer_interrupt_handler`/`external_interrupt_handler`；将 `stvec` 切换为 `kernel_vector`。
  - `trap_user_return`：关闭中断，填写 `user_to_kern_satp/sp/trapvector/hartid`，设置 `sepc`、`sstatus` 与高地址 `stvec`，以 `TRAPFRAME` 和用户页表 SATP 调用高地址 `user_return`。
- **人工处置**：已采纳；已核对 `kstack` 字段按页起点、栈顶为 `kstack + PGSIZE` 的约定。
- **验证**：`make target && make target/kernel/trap/trap_user.o` 在 `-Wall -Werror` 下编译通过；D3 完成后已运行官方测试一/二与自主测试，结果见 `AI-20261219-04`、`AI-20261219-05`。
- **关联**：本记录；代码文件 `src/kernel/trap/trap_user.c`；已提交（`685a4eb`）。

### AI-20261219-04 · 2026-12-19 · 实现 D3 涉及的 TODO

- **版本与范围**：`lab-4`（起点 `bc45efe`）；关联 `前置Spec.md` D3；修改 `src/kernel/proc/proc.c`、`src/kernel/mem/kvm.c`。
- **工具与模型**：Claude Code；DeepSeek-V4.1-Flash。
- **场景与输入**：用户提示：“实现D3涉及的TODO”。上下文包含 `README.md`、`前置Spec.md`、`src/kernel/proc/type.h`、`src/kernel/mem/type.h`、`src/kernel/trap/trampoline.S` 及已完成的 D1/D2 实现。
- **AI 成果**：
  - `proc_pgtbl_init`：从内核区申请并清零用户页表根；映射 `TRAPFRAME`（trapframe 物理页，`PTE_R|PTE_W`，不加 `PTE_U`）和 `TRAMPOLINE`（`trampoline` 物理页，`PTE_R|PTE_X`，不加 `PTE_U`）。
  - `proc_make_first`：设置 `pid=0`；分配 trapframe、用户页表；在 `TRAPFRAME - PGSIZE` 映射一页用户栈（`PTE_R|PTE_W|PTE_U`，`ustack_npage=1`）；复制 `initcode` 裸二进制到 `USER_BASE`（检查长度不超过一页，权限 `PTE_R|PTE_W|PTE_X|PTE_U`，`heap_top=USER_BASE+PGSIZE`）；设置 `tf->user_to_kern_epc=USER_BASE`、`tf->sp=TRAPFRAME`、`kstack=KSTACK(0)`、`ctx.sp=kstack+PGSIZE`、`ctx.ra=trap_user_return`；设置 `mycpu()->proc=&proczero` 后调用 `swtch`。
  - `kvm_init`：增加高地址 `TRAMPOLINE -> trampoline` 映射（`PTE_R|PTE_X`）及 `KSTACK(0)` 内核栈页映射（`PTE_R|PTE_W`）。
- **人工处置**：已采纳；已核对用户栈位置与 `kstack` 为页起点、栈顶为 `kstack + PGSIZE` 的约定。
- **验证**：
  - `make build`：通过（`-Wall -Werror`，无警告）。
  - `timeout 5s make run`：输出 `cpu 0 is booting!` 和恰好两行 `proczero: hello world`，之后保持用户循环且无重复输出。
  - UART 交互：通过管道输入 `a` + 回车，观察到 `a` 回显，程序继续运行。
  - 时钟中断：在临时目录副本中把 `TIMER_TEST` 改为 1 运行，观察到两行 hello world 后持续输出 `cpu 0:di da`，程序未卡死、无重复系统调用；未修改原工作树的 `TIMER_TEST=0`。
  - 时钟分支的临时标记已在官方测试二截图中验证（见 `AI-20261219-05`），测试后已移除；副核 `started` 等待因 `main.c` 当前骨架行为未改动，未视为失败。
- **关联**：本记录；代码文件 `src/kernel/proc/proc.c`、`src/kernel/mem/kvm.c`；已提交（`685a4eb`）。

### AI-20261219-05 · 2026-12-19 · 整理 Lab4 提交材料与真实运行截图

- **版本与范围**：`lab-4`（起点 `bc45efe` 工作树）；按 `Spec提交模板.md` 在 `docs/lab-4需提交文件/` 整理提交材料；修正 `前置Spec.md` D3 第 3 条重复拼接文字。
- **工具与模型**：Claude Code；DeepSeek-V4.1-Flash。
- **场景与输入**：用户提示：“完成所有还需处理的事项，对于Spec提交模板.md中提到需要提交的文件，在docs/中新建一个文件夹‘lab-4需提交文件’放置”。
- **AI 成果**：
  - 复制完成后的 `前置Spec.md` 到提交目录，编写 `prompts.md`、`reflection.md`、`tests/self-test.md`，并复制/补全 `Spec提交模板.md` 清单。
  - 实际运行 QEMU 捕获终端输出并渲染为 `tests/official-test-1.png`、`tests/official-test-2.png`、`tests/self-test.png`；其中官方测试二使用临时副本在时钟分支加入一次调试输出并输入 `a`、回车、`b`；自主测试使用临时副本连续调用 5 次 `SYS_helloworld`。
- **人工处置**：已核对并补填组员（惠子谋）与模型信息；提交材料已整理并提交。
- **验证**：
  - `official-test-1`：两行 `proczero: hello world` 后无重复输出。
  - `official-test-2`：显示 `proczero: timer interrupt` 及 UART 回显 `a`、`b`（回车后换行）。
  - `self-test`：恰好 5 行 `proczero: hello world`，无重复输出。
  - 原工作树 `src/user/initcode.c` 与 `TIMER_TEST=0` 保持不变，未保留临时调试输出。
- **关联**：`docs/lab-4需提交文件/`；`docs/ai-usage.md`；已提交（`2cfcf2b`）。

### 记录 N：<任务名称>

- **日期**：
- **AI 工具**：
- **关联文件 / 决策**：
- **目标**：
- **提示摘要（含约束）**：
- **AI 输出要点**：
- **人工审查与修改**：
- **验证方法与结果**：
- **遗留问题 / 反思**：

## 5. 汇总与反思

- **有效使用 AI 的环节**：梳理前置 Spec 决策、实现 D1–D3 的 TODO、整理提交材料与编写验证文档。
- **AI 输出中的错误或越界行为**：整理时发现 D3 第 3 条存在重复拼接文字并修正；`trap_user_return` 的 `kstack` 栈顶约定经源码核对确认；未发现篡改测试或预期结果的情况。
- **Spec 修订记录（如有）**：清理 D3 决策第 3 条重复文字，其余 D1–D3 决策保持不变；`前置Spec.md` 与提交目录副本一致。
- **后续改进**：提交前及时将记录状态更新为最终结果，并核对组员/模型信息与截图格式要求。
