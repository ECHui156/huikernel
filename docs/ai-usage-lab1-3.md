# Lab1–Lab3 大模型使用情况说明

本说明用于记录 Lab1、Lab2、Lab3 阶段的大模型使用情况（不展开具体对话记录）。

## 使用范围

- **Lab1**：机器启动、`printf`/`panic`/`assert`、自旋锁与多核启动握手等代码。
- **Lab2**：物理内存管理（`pmem`）、内核页表与通用页表操作（`vm_getpte`/`vm_mappages`/`vm_unmappages`）等代码。
- **Lab3**：trap 委托与入口、时钟中断、PLIC/UART 中断处理、回显与锁保护等代码。

## 使用方式与贡献

Lab1、Lab2、Lab3 中的绝大多数代码均由大模型辅助撰写或生成；小组负责提出实验需求、提供框架上下文、检查生成结果，并通过 `make build`、QEMU 运行和实验测试进行验证与调试。
