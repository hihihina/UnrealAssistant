# Unreal 需求原子化 Skill 说明（CN）

本文档是仓库内可直接阅读的副本，供其他智能体在未自动发现 `.codex/skills/unreal-task-atomizer/` 时参考。

规范源文件：

- [SKILL.md](e:/Users/saber/Desktop/Pluging_Test_Project/Plugins/UnrealAssistant/.codex/skills/unreal-task-atomizer/SKILL.md)
- [plan-template.md](e:/Users/saber/Desktop/Pluging_Test_Project/Plugins/UnrealAssistant/.codex/skills/unreal-task-atomizer/references/plan-template.md)
- [openai.yaml](e:/Users/saber/Desktop/Pluging_Test_Project/Plugins/UnrealAssistant/.codex/skills/unreal-task-atomizer/agents/openai.yaml)

## 1. 目的

当用户要求“先分析需求、拆成原子任务、给我审阅方案、哪些你做哪些我做、先别直接开发”时，智能体必须先输出基于项目真实事实的可审阅方案，再进入真实开发。

这份 skill 的目标不是“写一个好看的计划”，而是把需求拆成：

- 不可再继续细分的原子任务
- 明确 owner 的执行项
- 明确边界、阻塞、风险与前置条件
- 经用户审阅批准后才能执行的实施合同

## 2. 触发场景

出现以下任一意图时，应优先使用本规范：

- 用户明确说“先拆需求”
- 用户要求“原子任务”
- 用户要求“先给我审阅方案”
- 用户要求区分“哪些你能做，哪些要我来做”
- 用户要求识别需要 Unreal Editor 手工操作或去 Fab 找资源的部分
- 用户明确说“先不要开发”

## 3. 核心原则

### 3.1 证据优先

先查项目，再规划。不要把本地可发现的事实甩给用户判断。

必须优先查证的内容包括但不限于：

- 真实类名、字段名、函数名
- 真实资产路径、Widget、Blueprint、系统入口
- 真实 patch roots、writer、导出器、当前层级状态
- 真实 smoke 样本是否存在

禁止直接写：

- “如果项目里有 X / 如果没有 X”
- “可能在 Character，也可能在 Weapon”
- “也许已有现成 UI”

除非已经完成本地查证，并且明确说明“查了哪些位置、为什么仍然无法判断”。

### 3.2 先审阅，后开发

在用户明确批准前，只允许输出方案，不允许直接开始实施代码或资产改动。

### 3.3 原子任务必须可验收

一个原子任务必须同时满足：

- 只有一个 owner
- 只有一个主要交付物
- 只有一个清晰验收标准
- 没有隐藏的“顺便再做”
- 没有未说明的创意决策或资源依赖

## 4. 标准工作流

1. 识别真实交付目标、目标玩法线/资产类型/代码区域，以及明确的非目标。
2. 做 evidence pass，读取最少但必要的项目材料：
   - `Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md`
   - `Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md`
   - `Layer1层工程文档.md`
   - `layer2层工程文档.md`
   - `Unreal_AI_Asset_Bridge_Agent_Guide_CN.md`
   - 相关 writer / exporter / C++ 源码 / 目标玩法代码 / 相关资产
3. 先建立项目事实：
   - 现有类、字段、函数、资源、系统入口是否存在
   - 需求中的功能是否已有部分实现
   - 阻塞是否真实存在
4. 再做任务分类：
   - 已支持的资产 patch
   - 新的插件或项目源码实现
   - 构建、烟测、审计、回滚验证
   - Unreal Editor 人工操作
   - Fab 外部资源获取
   - 暂不支持或阻断范围
5. 拆成原子任务。
6. 为每个任务指定 owner。
7. 标出依赖、边界、风险、阻塞。
8. 输出审阅包并停下，等待用户批准。

## 5. Owner 约定

- `Codex`
  说明：能在当前工作区、现有桥接能力、现有工具链内直接完成。
- `User-Editor`
  说明：必须由用户在 Unreal Editor 里执行，或必须由用户做内容/视觉确认。
- `User-Fab`
  说明：必须由用户去 Fab 搜索、下载、导入或确认外部资源。
- `Shared-Decision`
  说明：需要用户对存在明显取舍的方案做决定。
- `Blocked`
  说明：当前不能安全推进，必须明确阻塞原因。

## 6. 按请求类型的查证规则

### 6.1 UI / HUD 请求

至少检查：

- PlayerController
- Character / Pawn
- PlayerState
- Weapon / Inventory / Attribute / Ability 相关类
- 现有 WidgetBlueprint / HUD / UI Manager / GameMode 挂载入口

目标是先找出：

- 血量、体力、弹药等值到底由谁权威持有
- UI 目前由谁创建
- 现有视觉资产能否复用

### 6.2 Gameplay 请求

优先找权威状态所有者，而不是凭经验猜。

### 6.3 资产桥接请求

优先检查：

- 当前资产类型是否支持
- 当前支持到 Layer 1 / Layer 2 的哪些根
- writer / exporter / smoke 样本 / 文档记录是否已闭环

## 7. 项目边界规则

- 资产命令和运行时命令是两套体系，不可混淆。
- Layer 3 视为阻断区，不可在计划里当作正常写入面。
- 若某资产仍是 `partial`，必须明确说明“现在支持什么，不支持什么”。
- 如果没有合法 smoke 样本，不能伪造“已可烟测”的结论。
- 如果请求触及引擎源码、引擎资产或高风险迁移，必须明确提示风险并等待批准。

## 8. 输出合同

输出必须遵循模板文档：

- [Unreal_AI_Task_Atomizer_Plan_Template_CN.md](e:/Users/saber/Desktop/Pluging_Test_Project/Plugins/UnrealAssistant/Unreal_AI_Task_Atomizer_Plan_Template_CN.md)

最少应包含：

- `需求目标`
- `项目事实`
- `范围与边界`
- `原子任务表`
- `需要你来做的事`
- `风险/阻塞`
- `建议执行顺序`
- `停在这里等你审阅`

## 9. 给其他智能体的执行要求

如果读取到本文档：

- 先按本文档做事实发现，不要立刻进入实施
- 输出计划时附带关键文件证据
- 不要要求用户回答本地已经可以查出的事实
- 用户批准后，再把批准方案当作执行清单
