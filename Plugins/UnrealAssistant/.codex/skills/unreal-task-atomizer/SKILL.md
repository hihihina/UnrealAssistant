---
name: unreal-task-atomizer
description: Decompose Unreal Engine and UnrealAssistant change requests into reviewable atomic tasks before implementation, using real project evidence rather than hypothetical branches. Use when the user wants to analyze requirements first, split work into irreducible tasks, identify what Codex can implement versus what requires manual Unreal Editor work, Fab resource sourcing, sample assets, approvals, or user decisions, and pause for review before making real code or asset changes. Trigger especially on requests such as “先拆需求”, “原子任务”, “先给我审阅方案”, “哪些你能做哪些要我做”, “去 Fab 找资源”, or “先别开发”.
---

# Unreal Task Atomizer

## Purpose

Return a reviewable implementation plan before editing code or assets.
Default to the user's language. Prefer Chinese when the user is writing in Chinese.
Treat the approved atomic plan as the execution contract for the following implementation work.
Base the plan on observed project facts. Do not offload discoverable facts to the user.

## Workflow

1. Inspect the request and identify the real deliverable, target asset or code area, and explicit non-goals.
2. Run an evidence pass before decomposing. Read only the minimum relevant project sources and docs needed to answer discoverable questions:
   - `Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md` for asset vs runtime boundaries.
   - `Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md` for supported asset types and patch roots.
   - `Layer1层工程文档.md` and `layer2层工程文档.md` for current implementation status and smoke constraints.
   - `Unreal_AI_Asset_Bridge_Agent_Guide_CN.md` when agent workflow behavior matters.
   - The owning C++ writer, exporter, and source files for the touched asset type or subsystem.
   - The actual gameplay, UI, asset, or module files that may already contain the needed fields, classes, asset paths, or integration points.
3. Establish concrete project facts before planning:
   - locate existing classes, assets, subsystems, and data owners
   - identify real field names, function names, asset paths, patch roots, and hook points
   - confirm whether the requested capability already exists partially
   - confirm whether a blocker is real by inspecting the workspace instead of speculating
4. Classify the request into one or more work buckets:
   - existing supported asset patch
   - new plugin or source implementation
   - smoke, build, or validation work
   - manual Unreal Editor operation
   - external resource acquisition such as Fab
   - unsupported or blocked scope
5. Decompose the request into atomic tasks. Stop splitting when each task has:
   - exactly one owner
   - exactly one deliverable
   - exactly one acceptance check
   - no hidden "and then"
   - no dependence on unstated creative or resource choices
6. Label each atomic task with one owner:
   - `Codex`
   - `User-Editor`
   - `User-Fab`
   - `Shared-Decision`
   - `Blocked`
7. Mark dependencies explicitly. If task B needs task A or a user-supplied asset, say so.
8. Flag boundary issues early:
   - do not present runtime live-object control as available if it belongs to the unimplemented runtime command system
   - do not plan writes into Layer 3
   - do not assume a legal smoke asset exists
   - do not hide external asset sourcing or manual editor work inside a Codex task
9. Return the review package and stop. Do not start implementation in the same turn unless the user explicitly approves and asks to proceed.

## Atomic Task Rules

Use these splitting rules.

- Split by owner whenever a step changes from Codex work to user, editor, or Fab work.
- Split by artifact whenever work touches different primary artifacts: plugin C++ source, project C++ source, a specific asset class contract, smoke asset selection, docs, or commits.
- Split testing from implementation when the test can fail independently.
- Split external prerequisites into their own tasks: picking a sample asset, creating a legal test asset, running the editor, downloading Fab content, confirming licensing, and similar work.
- Keep one atomic task small enough that it can be accepted or rejected without partially accepting the neighboring work.
- Merge only when the same owner can complete the combined work with one clear acceptance condition.

## Evidence-first Rules

Follow these rules before presenting any plan.

- Resolve discoverable facts by inspecting the project. Do not ask the user to judge facts that exist in local code, assets, docs, config, or content paths.
- Do not write branches such as “如果项目里有 X / 如果没有 X” until you have actually searched for X.
- When the request is UI-related, inspect the real gameplay data owners first: character, pawn, controller, player state, weapon, ability, attribute, HUD, UI manager, widget, and related components if they exist.
- When the request is gameplay-related, inspect the authoritative state owner first instead of assuming it lives on the obvious class.
- When the request is asset-bridge-related, inspect the real writer, exporter, matrix entry, docs, and sample assets first.
- If a fact is still unknown after reasonable inspection, say exactly what was checked and why the ambiguity remains.
- Only escalate to the user when the missing information is not discoverable locally, is genuinely a design choice, or requires external action.

## Discovery Heuristics

Use targeted discovery based on request type.

### UI or HUD requests

- inspect existing HUD, widget, UI manager, player controller, pawn, character, player state, weapon, inventory, and attribute code
- inspect existing `WidgetBlueprint` or HUD assets before proposing new ones
- identify the actual source of values such as health, stamina, ammo, cooldown, score, quest state, and so on
- identify the actual screen entry point where UI is created or registered

### Gameplay or feature requests

- inspect the authoritative subsystem before planning: ability system, actor component, weapon component, save system, game instance, game mode, or state tree/behavior tree ownership
- identify the real write path, not just the real read path

### Asset or editor tooling requests

- inspect the supported asset type, patch roots, current layer status, writer/exporter implementation, and legal smoke assets
- identify whether the change is asset-side, editor-only, or runtime-side before decomposing

## Capability Routing

Classify each task before assigning ownership.

### `Codex`

Assign to `Codex` when the task can be completed entirely from the workspace or existing supported tools, for example:

- inspect the real project state and produce an evidence-backed plan
- inspect and explain Unreal or plugin C++ source
- modify plugin code, project code, or docs
- change supported asset data through the existing asset bridge contract
- run build, export, dry-run, audit, revert, and documented smoke workflows
- update engineering docs and create repository commits

### `User-Editor`

Assign to `User-Editor` when a human must operate Unreal Editor or make a design or content decision, for example:

- create or select a legal smoke asset when the project has no suitable sample
- confirm a visual, layout, or art-direction choice
- perform an editor-only action that is not exposed through the bridge
- validate behavior that requires human inspection in the editor

### `User-Fab`

Assign to `User-Fab` when the task requires external assets or marketplace decisions, for example:

- search Fab for a sample asset pack
- download or import licensed content
- choose between alternative third-party assets

### `Shared-Decision`

Assign to `Shared-Decision` when Codex can describe tradeoffs but the user must choose, for example:

- risky engine-source changes
- destructive migrations
- choosing between incompatible implementation directions

### `Blocked`

Assign to `Blocked` when the request cannot be safely completed yet, and state the blocker precisely.

## Project-specific Guardrails

- Treat asset commands and runtime commands as separate systems. The runtime command system is not formally implemented yet.
- Treat Layer 3 as blocked even inside assets.
- Check the matrix and layer docs before promising asset-side writes for a given asset type.
- If a route is `partial`, say exactly which root is supported and which part still needs implementation or legal samples.
- Planning must be evidence-backed. Cite the files, classes, assets, or docs that support the plan.
- If smoke cannot be run because no legal sample exists and creating one would violate the agreed workflow, keep smoke as an explicit blocked or user-owned task and record the reason.
- If the request touches engine source or engine assets, call out the higher risk and require explicit approval before destructive or wide-scope edits.

## Output Contract

Use the response structure from [references/plan-template.md](./references/plan-template.md).

Always include:

- `需求目标`
- `项目事实`
- `范围与边界`
- `原子任务表`
- `需要你来做的事`
- `风险/阻塞`
- `建议执行顺序`
- `停在这里等你审阅`

The `项目事实` section must list the concrete findings used to build the plan:

- real classes, assets, fields, functions, modules, or paths discovered in the project
- what was searched
- what was not found after inspection
- file references for key evidence

Do not return a hypothetical plan when the missing facts are discoverable locally.

When the task touches assets, add:

- target asset type
- expected patch roots or unsupported roots
- whether the task is Layer 1, Layer 2, runtime, or blocked Layer 3

When the task touches code, add:

- owning modules or files
- build or smoke validation expectation
- whether docs and commit steps are separate tasks

## Approval Handoff

After the user reviews the plan:

- revise only the affected atomic tasks instead of rewriting the whole plan blindly
- preserve stable task ids when possible
- start real development only after the user clearly approves execution
- use the approved plan as the implementation checklist and update the user if scope changes
