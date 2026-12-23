# Lab9 提交模板

复制本模板到提交目录并补全。两位组员都应参与至少一项 Spec 决策和一次 AI 代码审查或测试；可以按前置 Spec 中的里程碑分阶段记录进度。

## 组员与分工

| 成员 | 负责的 Spec 决策 | 负责的 AI 审查/测试 |
|---|---|---|
| A | D1 / D2 / D3 中的一项或两项 |  |
| B | D1 / D2 / D3 中的另一项或两项 |  |

## 必交文件

- [ ] `前置Spec.md`：保留原有问题与约束，完成 D1、D2、D3 的所有“学生填写”区域。
- [ ] `prompts.md`：至少 2 次关键 AI 协作摘要，分别写清目标、提供的上下文、AI 的修改和本组审查结果。
- [ ] `tests/official-test-1.png`：`test_1.c`，包含 exec 参数输出和正常退出。
- [ ] `tests/official-test-2.png`：`test_2.c`，包含普通文件、dup、读写、lseek、fstat 和目录项结果。
- [ ] `tests/official-test-3.png`：`test_3.c`，包含 cwd、目录、硬链接及 unlink 结果。
- [ ] `tests/official-test-4.png`：`test_4.c`，包含 `/dev` 与 zero/null/gpt0 设备结果。
- [ ] `tests/self-test.md` 与 `tests/self-test.png`：一项 file、路径、链接或 exec 失败边界测试，包含预期和实际结果。
- [ ] `reflection.md`：记录一次“Spec 决策问题”或“AI 代码质量问题”的判断、证据和修正。

以上四张截图应包含实际关键输出及 wait 正确回收后的结果；不能仅截 `test sucess` 横幅。`test_3` 须显示完整的 `hello world!`。

## 分阶段进度记录

| 阶段 | 当前状态 | 已通过测试/证据 | 仍存在的问题 |
|---|---|---|---|
| 准备工作 | 未开始 / 进行中 / 完成 |  |  |
| 文件对象 | 未开始 / 进行中 / 完成 |  |  |
| 路径与链接 | 未开始 / 进行中 / 完成 |  |  |
| 进程文件资源 | 未开始 / 进行中 / 完成 |  |  |
| exec | 未开始 / 进行中 / 完成 |  |  |
| 系统调用与整合 | 未开始 / 进行中 / 完成 |  |  |
