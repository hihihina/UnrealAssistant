# Atomic Plan Template

Use this structure when returning the review package before implementation.
Adjust the wording to match the user's language. Default to Chinese for this project.

## 1. 需求目标

- State the real deliverable in one or two sentences.
- State the direct success condition.

## 2. 项目事实

- List the concrete facts discovered from the project before planning.
- Include real class names, asset paths, fields, functions, modules, widgets, hook points, patch roots, and sample assets when relevant.
- Add file references for the most important evidence.
- State what was searched but not found.
- Do not write hypothetical branches here.

Example prompts for this section:

- Which class actually owns health, stamina, and ammo?
- Which code path currently creates HUD or widgets?
- Which asset type and patch roots are already supported?
- Which smoke assets already exist?

## 3. 范围与边界

- State what is in scope.
- State what is out of scope.
- Call out asset vs runtime boundary when relevant.
- Call out Layer 1, Layer 2, and blocked Layer 3 status when relevant.

## 4. 原子任务表

Use a compact table when possible.

| ID | 原子任务 | Owner | 依赖 | 验收标准 | 备注 |
| --- | --- | --- | --- | --- | --- |
| A1 | 真实发现项目中的现有实现与数据归属 | Codex | 无 | 明确真实类、字段、资产、入口点或 patch roots | 只做分析，不改代码 |
| A2 | 确认可自动完成的部分与必须人工完成的部分 | Codex | A1 | 每项任务 owner 明确且不含假设分支 | 不能把可发现事实甩给用户 |
| A3 | 选择合法 smoke 样本或确认缺口 | User-Editor | A1 | 给出可用样本路径或确认缺样本 | 没有合法样本就不要假造 |
| A4 | 去 Fab 搜索可授权参考资源 | User-Fab | 无 | 给出候选资源和选择结果 | 仅在外部资源必需时出现 |
| A5 | 实施代码或资产改动 | Codex | A2,A3 | 改动完成且与批准方案一致 | 不要跨出批准范围 |
| A6 | 构建、dry-run、audit、revert 或 smoke | Codex | A5 | 验证结果清晰记录 | 如果缺样本则转为 Blocked |

Owner values:

- `Codex`: Codex can complete the task inside the workspace or supported toolchain.
- `User-Editor`: The user must act inside Unreal Editor or make a content decision.
- `User-Fab`: The user must source or choose external assets.
- `Shared-Decision`: The user must choose between non-trivial tradeoffs.
- `Blocked`: The task cannot proceed safely yet.

## 5. 需要你来做的事

- List only the non-Codex tasks.
- Be explicit about paths, asset types, or decisions needed from the user.
- Mention Fab, licensing, or editor operations directly instead of hiding them.

Only include user tasks that are genuinely not discoverable or executable by Codex.

## 6. 风险/阻塞

- State unsupported roots, missing legal samples, runtime-command gaps, Layer 3 boundaries, or engine-risk items.
- Distinguish "can do later" from "cannot do safely now".
- If a fact is unknown, state what was inspected and why it remains unknown.

## 7. 建议执行顺序

1. Order the atomic tasks by dependency.
2. Keep user-owned prerequisites before implementation.
3. Keep validation and docs as separate final tasks when they can fail independently.

## 8. 停在这里等你审阅

- Ask for approval on the plan, not on vague direction.
- If needed, ask for only the smallest missing decision, sample asset, or Fab choice.
- Do not ask the user to answer questions that local project inspection should have answered already.
