# Unreal AI Asset Bridge HTTP 命令测试文档

## 1. 文档目的

本文档记录当前插件 HTTP 接口的实际联调结果，确认以下命令已经可以在 PowerShell 中调用：

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`

本文档同时给出可复现的 PowerShell 示例，便于后续回归测试。

## 2. 测试环境

- 测试时间：`2026-03-23 02:11:01 +08:00`
- 最新增补测试：`2026-03-23 03:10:50 +08:00`
- 最新增补测试：2026-03-23 04:04:17 +08:00 
- 最新增补测试：`2026-03-23 04:33:44 +08:00`
- 最新增补测试：`2026-03-23 04:44:27 +08:00`
- 最新增补测试：`2026-03-23 05:55:22 +08:00`
- 最新增补测试：`2026-03-23 06:02:43 +08:00`
- 最新增补测试：`2026-03-23 19:26:33 +08:00`
- 最新增补测试：`2026-03-25 02:52:10 +08:00`
- 最新增补测试：`2026-03-25 03:25:09 +08:00`
- 最新增补测试：`2026-03-25 12:01:47 +08:00`
- 最新增补测试：`2026-03-25 12:25:28 +08:00`
- 最新增补测试：`2026-03-25 13:25:35 +08:00`
- 最新增补测试：`2026-03-25 19:02:41 +08:00`
- 最新增补测试：`2026-03-25 20:00:46 +08:00`
- 最新增补测试：`2026-03-26 00:37:11 +08:00`
- 最新增补测试：`2026-03-26 10:46:46 +08:00`
- 最新增补测试：`2026-03-26 11:17:10 +08:00`
- 最新增补测试：`2026-03-26 16:24:18 +08:00`
- 最新增补测试：`2026-03-26 18:08:32 +08:00`
- 最新增补测试：`2026-03-26 19:15:01 +08:00`
- 最新增补测试：`2026-03-27 00:35:31 +08:00`
- 宿主项目：`Pluging_Test_Project`
- Unreal Editor：`5.6.1-44394996+++UE5+Release-5.6`
- 编辑器进程：`UnrealEditor.exe`
- 编辑器路径：`F:\ue5\UE_5.6\Engine\Binaries\Win64\UnrealEditor.exe`
- 编辑器 PID：`12912`
- HTTP 地址：`http://127.0.0.1:31337`
- 鉴权方式：未启用 Token
- 后台烟测启动参数：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 若某资产类型在当前项目里没有可复用的合法样本，且裸建最小资产会触发引擎级 ensure、崩溃或无法保存，则该类型的真实烟测状态记为“保留”，并在文档中明确记录未进行烟测的原因与后续补测条件。

测试前确认：

- 编辑器进程已启动
- `127.0.0.1:31337` 端口可连通
- 插件 HTTP 服务状态为 `editor_http`

## 3. 总体结论

本轮测试结果：通过。

已确认：

- 插件 HTTP 服务可正常响应请求
- `ping` 可返回基础状态信息
- `list_assets` 可按资产类型列出资源
- `inspect_asset` 可返回单资产摘要和桥接能力
- `export_asset_json` 可导出 Blueprint、AnimMontage 以及 29 类常见资源的深度结构化 JSON
- `export_asset_json` 返回的 `export_json` 字段可被再次 `ConvertFrom-Json` 成功解析
- 普通 Blueprint 的 `apply_patch` 已可完成真实写回
- `apply_patch(dry_run=true)` 可返回 `preview_diff` 和 `after_preview_snapshot`
- `get_audit` 可查询正式写回生成的审计记录
- `revert_audit` 可基于历史 `audit_id` 恢复普通 Blueprint
- 普通角色蓝图的 `use_controller_rotation_yaw` 已通过真实写回与回滚验证
- `inspect_asset` 现可返回 `export_profile` 和 `supported_patch_roots`
- `Material` 已从 `summary_structured` 升级为 `deep_structured`
- `deep_structured` 现已扩展到 BP、AM 之外的常见可编辑资源类型
- `AnimBlueprint` 已升级为 `deep_structured`，并完成后台模式真实联调
- `WidgetBlueprint` 已补齐 UMG 控件树、slot 布局、控件/slot 属性与图表逻辑的后台模式真实联调
- `WidgetBlueprint` 已完成 Layer 2 图结构与 exact `/widget_tree` 写能力烟测，并确认 `/graphs/...` 与 `/widget_tree` 两条路由都具备审计与回滚链路
- `Blueprint` 已完成 Layer 2 变量声明写能力烟测，并确认变量声明的 add/remove/recreate 路由具备审计与回滚链路
- `Blueprint` 已完成 Layer 2 组件结构写能力烟测，并确认组件 add/remove/attachment 路由具备审计与回滚链路
- `AnimBlueprint` 已完成 Layer 2 `animation.groups` 写能力烟测，并确认 `animation.asset_overrides` 新路由已被 `dry_run` 正确识别为 `layer_2`
- `BehaviorTree` 已完成 Layer 2 `/root_decorators`、`/root_decorator_logic`、`/tree` 写能力烟测，并确认结构路由、审计 diff 与回滚链路都稳定落在 `layer_2`
- `StateTree` 已完成 Layer 2 exact `/global_tasks`、exact `/bindings` 与 exact `/states` 写能力烟测，并确认结构路由、审计 diff 与回滚链路稳定落在 `layer_2`；exact `/evaluators` 已接线但因缺少合法项目样本，live 烟测暂记保留
- `StateTree` exact `/states` 的 live 烟测同时暴露并修正了一个通用三层归层问题：`UnrealAssistantPatchLayering.cpp` 里 `...` 通配符此前会过早返回，导致 exact `/states` 被 `/states/...` 这类 Layer 1 模式误判；修复后，`/states` 的 `dry_run`、审计 diff 与回滚摘要都稳定落回 `layer_2`
- LevelSequence 已升级为 deep_structured，并完成后台模式真实联调
- NiagaraEmitter 已升级为 deep_structured，并完成后台模式真实联调
- NiagaraParameterCollection 已升级为 deep_structured，并完成项目内真实资产联调
- NiagaraParameterCollection 已完成 Layer 2 exact `/parameters` 写能力烟测，并确认它与 Layer 1 `/parameters/<parameter>/default_value` 混发时会被显式拒绝
- Material 已完成 Layer 2 exact `/graph/comments` 写能力烟测，并确认它与 Layer 1 `/defaults`、`/usage`、`/graph` 路由混发时会被显式拒绝
- MaterialFunction 已完成 Layer 2 exact `/graph/comments` 写能力烟测，并确认它与 Layer 1 `/defaults`、`/interface`、`/graph` 路由混发时会被显式拒绝
- AnimMontage 已完成 Layer 2 exact `/sections` 写能力烟测，并确认它与 Layer 1 `/defaults/*` 路由混发时会被显式拒绝
- AnimSequence 已完成 Layer 2 exact `/notifies` 写能力烟测，并确认它与 Layer 1 `/defaults`、`/additive`、`/root_motion` 路由混发时会被显式拒绝
- BlendSpace 已完成 Layer 2 exact `/samples` 写能力烟测，并确认它与 Layer 1 `/defaults`、`/axis_settings` 路由混发时会被显式拒绝
- CurveFloat 已升级为 deep_structured，并完成后台模式真实联调
- CurveLinearColor 已升级为 deep_structured，并完成后台模式真实联调
- CurveLinearColor 已完成 Layer 2 exact `/curves/r|g|b|a` 写能力烟测，并确认与 Layer 1 `/adjustments/*` 混发时会被显式拒绝
- MaterialParameterCollection 已完成 Layer 2 exact `/parameters` 写能力烟测，并确认与 Layer 1 `/parameters/scalar|vector/<parameter>/default_value` 混发时会被显式拒绝
- BlackboardData 已完成 Layer 2 exact `/keys` 写能力烟测，并确认与 Layer 1 `/keys/<key>/...` 混发时会被显式拒绝
- InputMappingContext 已完成 Layer 2 exact `/mappings` 写能力烟测，并确认与 Layer 1 `/defaults`、`/input_mode_filter/options`、`/mappings/<mapping>/...` 混发时会被显式拒绝
- StaticMesh 已完成 Layer 2 exact `/sockets`、exact `/material_slots`、exact `/collision` 写能力烟测，并确认与 Layer 1 `/defaults`、`/material_slots/<slot>/material`、`/sockets/<socket>/...`、`/collision/...` 混发时会被显式拒绝
- SkeletalMesh 已完成 Layer 2 exact `/sockets`、exact `/material_slots` 写能力烟测，并确认与 Layer 1 `/bounds`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/...` 混发时会被显式拒绝
- PhysicsAsset 已完成 Layer 2 exact `/bodies`、exact `/constraints` 写能力烟测，并确认与 Layer 1 `/bodies/<body>/...`、`/constraints/<constraint>/...` 混发时会被显式拒绝
- BehaviorTree 已升级为 deep_structured，并完成后台模式真实联调
- BlackboardData 已升级为 deep_structured，并完成后台模式真实联调
- StateTree 已升级为 deep_structured，并完成后台模式真实联调
- InputAction 已升级为 deep_structured，并完成项目内真实资产联调
- InputMappingContext 已升级为 deep_structured，并完成项目内真实资产联调
- DataAsset 已升级为 deep_structured，并完成项目内真实资产联调
- PrimaryDataAsset 已升级为 deep_structured，并完成项目内真实资产联调
- NiagaraEmitter 已完成 Layer 1 写能力闭环，并完成后台模式真实联调
- Material 已完成 Layer 1 写能力闭环，并完成后台模式真实联调

## 4. 测试用例汇总

| 用例 ID | 命令 | 测试目标 | 结果 |
|---|---|---|---|
| TC-001 | `ping` | 验证服务在线和可用命令列表 | 通过 |
| TC-002 | `list_assets` | 列出 `/Game` 下 Blueprint 资源 | 通过 |
| TC-003 | `list_assets` | 列出 `/Game` 下 AnimMontage 资源 | 通过 |
| TC-004 | `inspect_asset` | 检查 Blueprint 资产能力摘要 | 通过 |
| TC-005 | `inspect_asset` | 检查 AnimMontage 资产能力摘要 | 通过 |
| TC-006 | `export_asset_json` | 导出 Blueprint 为 `bridge_full` JSON | 通过 |
| TC-007 | `export_asset_json` | 导出 AnimMontage 为 `bridge_full` JSON | 通过 |
| TC-008 | `inspect_asset + export_asset_json` | 常见资源类型深度结构化扩展烟测 | 通过 |
| TC-009 | `inspect_asset + export_asset_json` | 验证 Material 深度结构化导出升级 | 通过 |
| TC-010 | `list_assets + inspect_asset + export_asset_json` | 验证 MaterialFunction 深度结构化导出 | 通过 |
| TC-011 | `list_assets + inspect_asset + export_asset_json` | 验证 MaterialParameterCollection 深度结构化导出 | 通过 |
| TC-012 | `list_assets + inspect_asset + export_asset_json` | 验证 TextureRenderTarget2D 深度结构化导出 | 通过 |
| TC-013 | `list_assets + inspect_asset + export_asset_json` | 验证 AnimBlueprint 深度结构化导出 | 通过 |
| TC-015 | list_assets + inspect_asset + export_asset_json | 验证 LevelSequence 深度结构化导出 | 通过 |
| TC-016 | list_assets + inspect_asset + export_asset_json | 验证 NiagaraEmitter 深度结构化导出 | 通过 |
| TC-017 | list_assets + inspect_asset + export_asset_json | 验证 NiagaraParameterCollection 深度结构化导出 | 通过 |
| TC-018 | list_assets + inspect_asset + export_asset_json | 验证 CurveFloat 深度结构化导出 | 通过 |
| TC-019 | list_assets + inspect_asset + export_asset_json | 验证 CurveLinearColor 深度结构化导出 | 通过 |
| TC-020 | list_assets + inspect_asset + export_asset_json | 验证 BehaviorTree 深度结构化导出 | 通过 |
| TC-021 | list_assets + inspect_asset + export_asset_json | 验证 BlackboardData 深度结构化导出 | 通过 |
| TC-022 | list_assets + inspect_asset + export_asset_json | 验证 StateTree 深度结构化导出 | 通过 |
| TC-023 | list_assets + inspect_asset + export_asset_json | 验证 InputAction 深度结构化导出 | 通过 |
| TC-024 | list_assets + inspect_asset + export_asset_json | 验证 InputMappingContext 深度结构化导出 | 通过 |
| TC-025 | list_assets + inspect_asset + export_asset_json | 验证 DataAsset 深度结构化导出 | 通过 |
| TC-026 | list_assets + inspect_asset + export_asset_json | 验证 PrimaryDataAsset 深度结构化导出 | 通过 |
| TC-027 | list_assets + inspect_asset + export_asset_json | 验证 WidgetBlueprint UMG 可读闭环补全 | 通过 |
| TC-028 | export_asset_json + apply_patch + get_audit + revert_audit | 验证普通 Blueprint 写能力闭环 | 通过 |
| TC-029 | export_asset_json + apply_patch + get_audit + revert_audit | 验证角色蓝图 `use_controller_rotation_yaw` 写回与回滚 | 通过 |
| TC-030 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 NiagaraSystem Layer 1 写能力闭环 | 通过 |
| TC-031 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 NiagaraEmitter Layer 1 写能力闭环 | 通过 |
| TC-032 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 Material Layer 1 写能力闭环 | 通过 |
| TC-033 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 MaterialFunction Layer 1 写能力闭环 | 通过 |
| TC-034 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 WidgetBlueprint Layer 2 图结构写能力闭环 | 通过 |
| TC-035 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 Blueprint Layer 2 变量声明写能力闭环 | 通过 |
| TC-036 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 Blueprint Layer 2 组件结构写能力闭环 | 通过 |
| TC-037 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 AnimBlueprint Layer 2 `animation.groups` 写能力闭环，并记录 `asset_overrides` live 补测保留 | 通过 |
| TC-038 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 BehaviorTree Layer 2 `/root_decorators`、`/root_decorator_logic`、`/tree` 写能力闭环 | 通过 |
| TC-039 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 StateTree Layer 2 exact `/global_tasks` 写能力闭环，并记录 `/evaluators` live 补测保留与 `/bindings` declared-only 拒绝 | 通过 |
| TC-040 | build + inspect_asset + export_asset_json | 记录 StateTree exact `/bindings` 源码接入后的 live 验证阻塞：hot-reload DLL 已生成，但当前编辑器仍加载旧模块 | 延期 |
| TC-041 | build | 记录 StateTree exact `/states` 源码接入后的编译校验与 live 验证阻塞：cpp 已编过，链接被运行中编辑器锁定 | 延期 |
| TC-042 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 StateTree Layer 2 exact `/bindings` 写能力闭环 | 通过 |
| TC-043 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 修正 exact `/states` 归层误判并验证 StateTree Layer 2 exact `/states` 写能力闭环 | 通过 |
| TC-044 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 ControlRigBlueprint Layer 2 exact `/hierarchy/elements` 写能力闭环，并记录 exact `/modules/references` 因缺少合法 `ModularRig` 样本而保留 live 补测；`/graphs/model_graphs` 改为导出只读摘要 | 通过 |
| TC-045 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 LevelSequence Layer 2 exact `/folders` 与 exact `/marked_frames` 写能力闭环，并将 `bindings`、`tracks` 调整为导出只读摘要 | 通过 |
| TC-046 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 NiagaraSystem Layer 2 exact `/user_parameters` 写能力闭环，并记录 `/emitters` 继续保持 declaration-only | 通过 |
| TC-047 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 NiagaraEmitter Layer 2 exact `/dependencies` 写能力闭环，并记录其余复杂结构块已收口为导出只读摘要 | 通过 |
| TC-048 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 NiagaraParameterCollection Layer 2 exact `/parameters` 写能力闭环，并记录 primitive-only contract、source material collection 阻断与 Layer 1 混发拒绝 | 通过 |
| TC-049 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 Material Layer 2 exact `/graph/comments` 写能力闭环，并记录其余图拓扑块已收口为导出只读摘要与 Layer 1 混发拒绝 | 通过 |
| TC-050 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 MaterialFunction Layer 2 exact `/graph/comments` 写能力闭环，并记录其余函数图结构块已收口为导出只读摘要与 Layer 1 混发拒绝 | 通过 |
| TC-051 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 AnimMontage Layer 2 exact `/sections` 写能力闭环，并记录 `notifies` 已收口为导出只读摘要与 Layer 1 混发拒绝 | 通过 |
| TC-052 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 AnimSequence Layer 2 exact `/notifies` 写能力闭环，并记录 named point notify contract 与 Layer 1 混发拒绝 | 通过 |
| TC-053 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 BlendSpace Layer 2 exact `/samples` 写能力闭环，并记录 primitive sample contract、axis 边界约束与 Layer 1 混发拒绝 | 通过 |
| TC-054 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 Skeleton Layer 2 exact `/sockets`、`/virtual_bones`、`/animation_notifies`、`/compatible_skeletons` 写能力闭环，并记录与 Layer 1 socket 路由的混发拒绝 | 通过 |
| TC-055 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 CurveFloat Layer 2 exact `/keys` 写能力闭环，并记录完整 key contract、浮点精度预览对齐与 Layer 1 混发拒绝 | 通过 |
| TC-056 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 CurveLinearColor Layer 2 exact `/curves/r|g|b|a` 写能力闭环，并记录回滚兼容、浮点语义对齐与 Layer 1 混发拒绝 | 通过 |
| TC-057 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 MaterialParameterCollection Layer 2 exact `/parameters` 写能力闭环，并记录浮点语义对齐与 Layer 1 混发拒绝 | 通过 |
| TC-058 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 BlackboardData Layer 2 exact `/keys` 写能力闭环，并记录 `/parent/asset_path` declaration-only 与 Layer 1 混发拒绝 | 通过 |
| TC-059 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 InputAction Layer 2 exact `/triggers`、exact `/modifiers` 写能力闭环，并记录与 Layer 1 路由混发拒绝 | 通过 |
| TC-060 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 InputMappingContext Layer 2 exact `/mappings` 写能力闭环，并记录与 Layer 1 路由混发拒绝 | 通过 |
| TC-061 | inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 StaticMesh Layer 2 exact `/sockets`、exact `/material_slots`、exact `/collision` 写能力闭环，并记录与 Layer 1 路由混发拒绝 | 通过 |
| TC-062 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 SkeletalMesh Layer 2 exact `/sockets`、exact `/material_slots` 写能力闭环，并记录 preview 计数字段对齐修正与 Layer 1 路由混发拒绝 | 通过 |
| TC-063 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 PhysicsAsset Layer 2 exact `/bodies`、exact `/constraints` 写能力闭环，并记录数组 canonicalize 约束、body/constraint 引用约束与 Layer 1 路由混发拒绝 | 通过 |
| TC-064 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 World Layer 2 exact `/streaming_levels` 写能力闭环，并记录 smoke 基线刷新、`package_name` canonicalize 与 Layer 1 路由混发拒绝 | 通过 |
| TC-065 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 WidgetBlueprint Layer 2 exact `/widget_tree` 写能力闭环，并记录 `bindings`、`animations` 已收口为导出只读摘要 | 通过 |
| TC-066 | build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit | 验证 NiagaraSystem Layer 2 exact `/emitters` 写能力闭环，并记录 handle 复制源约束与 Layer 1 路由混发拒绝 | 通过 |

## 5. 详细测试记录

### 5.1 `ping`

PowerShell：

```powershell
Invoke-RestMethod -Method Get -Uri "http://127.0.0.1:31337/api/v1/ping"
```

关键结果：

- `success = true`
- `project_name = Pluging_Test_Project`
- `service_mode = editor_http`
- `server_running = true`
- `http_port = 31337`
- `bind_address = 127.0.0.1`
- `available_commands = [ping, list_assets, inspect_asset, export_asset_json, apply_patch, get_audit, revert_audit]`
- `dry_run` 是请求顶层字段，正确形状是 `{ command, dry_run, payload }`，不要把它放进 `payload` 内。

结论：

- 插件服务已正常启动
- 当前普通 Blueprint 写能力闭环对应的 7 个命令都已注册

### 5.2 `list_assets`：Blueprint 列表

PowerShell：

```powershell
$body = @{
  command = "list_assets"
  payload = @{
    package_roots = @("/Game")
    class_paths = @("/Script/Engine.Blueprint")
    recursive = $true
    limit = 10
  }
} | ConvertTo-Json -Depth 20

Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $body
```

关键结果：

- `success = true`
- `summary = Listed 10 assets.`
- `truncated = true`
- 返回了多个 Blueprint 资源

实际命中示例：

- `/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame`
- `/Game/Variant_Combat/Blueprints/AI/BP_CombatEnemy`
- `/Game/Variant_Combat/Blueprints/AI/BP_CombatEnemySpawner`

结论：

- Blueprint 资产列表功能可正常使用
- `class_paths`、`package_roots`、`recursive`、`limit` 参数生效

### 5.3 `list_assets`：AnimMontage 列表

PowerShell：

```powershell
$body = @{
  command = "list_assets"
  payload = @{
    package_roots = @("/Game")
    class_paths = @("/Script/Engine.AnimMontage")
    recursive = $true
    limit = 10
  }
} | ConvertTo-Json -Depth 20

Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $body
```

关键结果：

- `success = true`
- `summary = Listed 4 assets.`
- `truncated = false`

实际命中示例：

- `/Game/Variant_Platforming/Anims/AM_Dash`
- `/Game/Variant_Combat/Anims/AM_ChargedAttack`
- `/Game/Variant_Combat/Anims/AM_ComboAttack`

结论：

- AnimMontage 资源可正常被发现

### 5.4 `inspect_asset`：Blueprint

测试资产：

- `/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame`

PowerShell：

```powershell
$body = @{
  command = "inspect_asset"
  payload = @{
    asset_path = "/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame"
  }
} | ConvertTo-Json -Depth 20

Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $body
```

关键结果：

- `success = true`
- `asset_class = /Script/Engine.Blueprint`
- `is_supported = true`
- `asset_type = Blueprint`
- `supported_export_modes = [metadata_only, editable_view, bridge_full]`
- `supported_patch_roots = [/defaults, /variables, /components, /graphs]`

结论：

- Blueprint 能被正确识别为支持类型
- 桥接层能力摘要与技术设计一致

### 5.5 `inspect_asset`：AnimMontage

测试资产：

- `/Game/Variant_Platforming/Anims/AM_Dash`

PowerShell：

```powershell
$body = @{
  command = "inspect_asset"
  payload = @{
    asset_path = "/Game/Variant_Platforming/Anims/AM_Dash"
  }
} | ConvertTo-Json -Depth 20

Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $body
```

关键结果：

- `success = true`
- `asset_class = /Script/Engine.AnimMontage`
- `is_supported = true`
- `asset_type = AnimMontage`
- `supported_export_modes = [metadata_only, editable_view, bridge_full]`
- `supported_patch_roots = [/defaults]`
- 后续更新（`2026-03-26`）：完成 Layer 2 收口后，`inspect_asset.supported_patch_roots` 已更新为 `[/defaults, /sections]`
- 后续更新（`2026-03-26`）：`inspect_asset.declared_patch_roots` 也已同步对齐为 `[/defaults, /sections]`；`notifies` 保留为深度导出只读摘要，不再作为正式 patch root

结论：

- AnimMontage 能被正确识别为支持类型
- 可写根路径限制与技术设计一致

### 5.6 `export_asset_json`：Blueprint 导出

测试资产：

- `/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame`

PowerShell：

```powershell
$body = @{
  command = "export_asset_json"
  payload = @{
    asset_path = "/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame"
    export_mode = "bridge_full"
  }
} | ConvertTo-Json -Depth 20

$resp = Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $body

$export = $resp.result.export_json | ConvertFrom-Json
$export
```

关键结果：

- `success = true`
- `summary = Exported BP_DoorFrame as bridge_full.`
- `asset_type = Blueprint`
- `export_mode = bridge_full`
- `export_json` 可成功再次解析

解析后的导出 JSON 顶层字段：

- `asset_path`
- `asset_type`
- `package_path`
- `asset_name`
- `metadata`
- `defaults`
- `variables`
- `components`
- `graphs`
- `editor_state`

本次导出摘要：

- `variable_count = 8`
- `component_count = 2`
- `first_component_id = Box`
- `graphs.ubergraph_pages[0].node_count = 39`
- `graphs.ubergraph_pages[0].link_count = 45`
- `graphs.ubergraph_pages[0].nodes[0].pins` 非空

结论：

- Blueprint 已可按设计导出为结构化 JSON
- 导出结果包含默认值、变量、组件、图表节点、pin 连线和编辑器状态
- 导出结果格式稳定，适合作为后续 patch 输入参考

### 5.7 `export_asset_json`：AnimMontage 导出

测试资产：

- `/Game/Variant_Platforming/Anims/AM_Dash`

PowerShell：

```powershell
$body = @{
  command = "export_asset_json"
  payload = @{
    asset_path = "/Game/Variant_Platforming/Anims/AM_Dash"
    export_mode = "bridge_full"
  }
} | ConvertTo-Json -Depth 20

$resp = Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $body

$export = $resp.result.export_json | ConvertFrom-Json
$export
```

关键结果：

- `success = true`
- `summary = Exported AM_Dash as bridge_full.`
- `asset_type = AnimMontage`
- `export_mode = bridge_full`
- `export_json` 可成功再次解析

解析后的导出 JSON 顶层字段：

- `asset_path`
- `asset_type`
- `package_path`
- `asset_name`
- `metadata`
- `defaults`
- `sections`
- `notifies`

本次导出摘要：

- `section_count = 1`
- `notify_count = 2`
- `rate_scale = 1`
- `blend_in_time = 0.25`

结论：

- AnimMontage 已可按设计导出结构化 JSON
- 基础属性、Section、Notify 均已进入导出结果

### 5.8 常见资源类型扩展后烟测

测试时间：

- `2026-03-23 01:32 +08:00` 初始扩展烟测
- `2026-03-23 02:11 +08:00` 增补 `Material` 深度结构化验证

本轮新增烟测覆盖：

- `Material`
- `Texture2D`
- `MaterialInstance`
- `StaticMesh`
- `SkeletalMesh`
- `Skeleton`
- `AnimSequence`
- `BlendSpace`
- `World`
- `PhysicsAsset`
- `WidgetBlueprint`
- `NiagaraEmitter`
- `NiagaraParameterCollection`
- `NiagaraSystem`
- `CurveFloat`
- `CurveLinearColor`
- `BehaviorTree`
- `BlackboardData`
- `StateTree`
- `InputAction`
- `InputMappingContext`
- `DataAsset`
- `PrimaryDataAsset`
- `AnimBlueprint`
- `ControlRigBlueprint`

实际验证结果摘要：

| 资产类型 | 示例资产 | `export_profile` | 导出结果 |
|---|---|---|---|
| `Material` | `/Game/LevelPrototyping/Materials/M_PrototypeGrid` | `deep_structured` | 通过 |
| `MaterialFunction` | `/Game/LevelPrototyping/Materials/MF_ProcGrid` | `deep_structured` | 通过 |
| `MaterialParameterCollection` | `/Engine/ArtTools/RenderToTexture/Materials/MPC_R2T` | `deep_structured` | 通过 |
| `TextureRenderTarget2D` | `/Engine/ArtTools/RenderToTexture/Textures/TilingTexturePreview` | `deep_structured` | 通过 |
| `Texture2D` | `/Game/Characters/Mannequins/Textures/Manny/T_Manny_01_BN` | `deep_structured` | 通过 |
| `MaterialInstance` | `/Game/Characters/Mannequins/Materials/Manny/MI_Manny_01_New` | `deep_structured` | 通过 |
| `StaticMesh` | `/Game/LevelPrototyping/Interactable/Door/Assets/Meshes/SM_Door` | `deep_structured` | 通过 |
| `SkeletalMesh` | `/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple` | `deep_structured` | 通过 |
| `Skeleton` | `/Game/Characters/Mannequins/Meshes/SK_Mannequin` | `deep_structured` | 通过 |
| `AnimSequence` | `/Game/Characters/Mannequins/Anims/Death/MM_Death_Back_01` | `deep_structured` | 通过 |
| `BlendSpace` | `/Game/Characters/Mannequins/Anims/Unarmed/BS_Idle_Walk_Run` | `deep_structured` | 通过 |
| `World` | `/Game/ThirdPerson/Lvl_ThirdPerson` | `deep_structured` | 通过 |
| `PhysicsAsset` | `/Game/Characters/Mannequins/Rigs/PA_Mannequin` | `deep_structured` | 通过 |
| `WidgetBlueprint` | `/Game/Input/Touch/UI_Thumbstick` | `deep_structured` | 通过 |
| `NiagaraEmitter` | `/Niagara/DefaultAssets/Templates/Emitters/SimpleSpriteBurst` | `deep_structured` | 通过 |
| `NiagaraParameterCollection` | `/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke` | `deep_structured` | 通过 |
| `NiagaraSystem` | `/Game/LevelPrototyping/Interactable/JumpPad/Assets/NS_JumpPad` | `deep_structured` | 通过 |
| `CurveFloat` | `/Engine/Tutorial/ContentIntroCurve` | `deep_structured` | 通过 |
| `CurveLinearColor` | `/Engine/EngineSky/C_Sky_Cloud_Color` | `deep_structured` | 通过 |
| `BehaviorTree` | `/Game/UnrealAssistantSmoke/BT_UnrealAssistantSmoke` | `deep_structured` | 通过 |
| `BlackboardData` | `/Game/UnrealAssistantSmoke/BB_UnrealAssistantSmoke` | `deep_structured` | 通过 |
| `StateTree` | `/Game/Variant_Combat/Blueprints/AI/ST_CombatEnemy` | `deep_structured` | 通过 |
| `InputAction` | `/Game/Variant_Combat/Input/Actions/IA_ChargedAttack` | `deep_structured` | 通过 |
| `InputMappingContext` | `/Game/Variant_Combat/Input/IMC_Combat` | `deep_structured` | 通过 |
| `DataAsset` | `/Game/UnrealAssistantSmoke/DA_UnrealAssistantTextureCollection` | `deep_structured` | 通过 |
| `PrimaryDataAsset` | `/Game/UnrealAssistantSmoke/PDA_UnrealAssistantPrimaryLabel` | `deep_structured` | 通过 |
| `AnimBlueprint` | `/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed` | `deep_structured` | 通过 |
| LevelSequence | /Game/UnrealAssistantSmoke/LS_UnrealAssistantSmoke | deep_structured | 通过 |

观察：

- `inspect_asset` 已能稳定返回 `export_profile`
- 这 29 类资源已全部从摘要或通用导出升级为 `deep_structured`
- `inspect_asset` 已为每类资源返回非空 `supported_patch_roots`
- `export_asset_json` 返回的顶层字段已按类型拆分为稳定对象/数组

本轮验证到的 `supported_patch_roots`：

- `Material`：`/defaults`、`/usage`、`/graph`
- `MaterialFunction`：`/defaults`、`/interface`、`/graph`
- `MaterialParameterCollection`：`/defaults`、`/parameters/scalar`、`/parameters/vector`
- `TextureRenderTarget2D`：`/defaults`、`/sampling`
- `Texture2D`：`/defaults`、`/compression`、`/sampling`
- `MaterialInstance`：`/parent`、`/defaults`、`/base_property_overrides`、`/parameter_overrides`
- `StaticMesh`：`/defaults`、`/material_slots`、`/sockets`、`/collision`
- `SkeletalMesh`：`/defaults`、`/material_slots`、`/sockets`
- `Skeleton`：`/sockets`、`/virtual_bones`、`/animation_notifies`、`/compatible_skeletons`
- `AnimSequence`：`/defaults`、`/additive`、`/root_motion`、`/notifies`
- `BlendSpace`：`/defaults`、`/axis_settings`、`/samples`
- `World`：`/defaults`、`/world_settings`、`/streaming_levels`
- `PhysicsAsset`：`/defaults`、`/bodies`、`/constraints`
- `WidgetBlueprint`：`/defaults`、`/variables`、`/widget_tree`、`/graphs`
- `NiagaraEmitter`：`/defaults`、`/fixed_bounds`、`/dependencies`
- `NiagaraParameterCollection`：`/defaults`、`/parameters`、`/default_instance`
- `NiagaraSystem`：`/defaults`、`/fixed_bounds`、`/emitters`、`/user_parameters`
- `LevelSequence`：Layer 1 已执行 `/defaults`；Layer 2 已执行 exact `/folders`、exact `/marked_frames`；`bindings` 与 `tracks` 已回收为导出只读摘要，不再作为正式 patch root
- `CurveFloat`：`/defaults`、`/keys`
- `CurveLinearColor`：`/defaults`、`/adjustments`、`/curves/r`、`/curves/g`、`/curves/b`、`/curves/a`
- `BehaviorTree`：`/blackboard`、`/root_decorators`、`/root_decorator_logic`、`/tree`
- `BlackboardData`：`/parent`、`/keys`
- `StateTree`：`/parameters`、`/evaluators`、`/global_tasks`、`/states`
- `InputAction`：`/defaults`、`/player_mappable_settings`、`/triggers`、`/modifiers`
- `InputMappingContext`：`/defaults`、`/input_mode_filter`、`/mappings`
- `DataAsset`：`/defaults`、`/properties`
- `PrimaryDataAsset`：`/defaults`、`/primary_asset`、`/properties`
- `AnimBlueprint`：`/defaults`、`/variables`、`/animation/groups`、`/animation/asset_overrides`
- `ControlRigBlueprint`：Layer 1 已执行 `/defaults`、`/variables`、`/hierarchy`；Layer 2 已执行 exact `/hierarchy/elements`、exact `/modules/references`；`/graphs/model_graphs` 已回收为导出只读摘要，不再作为正式 patch root

本轮验证到的代表性顶层字段：

- `Material`：`metadata`、`defaults`、`usage`、`dependencies`、`parameters`、`graph`、`editor_state`
- `MaterialFunction`：`metadata`、`defaults`、`dependencies`、`parameters`、`interface`、`graph`、`editor_state`
- `MaterialParameterCollection`：`metadata`、`defaults`、`parameters`、`editor_state`
- `TextureRenderTarget2D`：`metadata`、`defaults`、`sampling`、`editor_state`
- `Texture2D`：`metadata`、`defaults`、`compression`、`sampling`
- `MaterialInstance`：`metadata`、`parent`、`defaults`、`base_property_overrides`、`parameter_overrides`
- `StaticMesh`：`metadata`、`defaults`、`bounds`、`lods`、`material_slots`、`sockets`、`collision`
- `SkeletalMesh`：`metadata`、`defaults`、`bounds`、`lods`、`material_slots`、`sockets`、`morph_targets`
- `Skeleton`：`metadata`、`defaults`、`bones`、`virtual_bones`、`sockets`、`animation_notifies`、`compatible_skeletons`
- `AnimSequence`：`metadata`、`defaults`、`additive`、`root_motion`、`bone_tracks`、`float_curves`、`attributes`、`sync_markers`、`notifies`
- `BlendSpace`：`metadata`、`defaults`、`axis_settings`、`samples`
- `World`：`metadata`、`defaults`、`world_settings`、`streaming_levels`
- `PhysicsAsset`：`metadata`、`defaults`、`bodies`、`constraints`
- `WidgetBlueprint`：`metadata`、`defaults`、`variables`、`widget_tree`、`bindings`、`animations`、`graphs`、`editor_state`
- `NiagaraEmitter`：`metadata`、`defaults`、`fixed_bounds`、`versioning`、`scripts`、`dependencies`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings`、`editor_state`
- `NiagaraParameterCollection`：`metadata`、`defaults`、`parameters`、`default_instance`、`editor_state`
- `NiagaraSystem`：`metadata`、`defaults`、`fixed_bounds`、`emitters`、`user_parameters`
- `CurveFloat`：`metadata`、`defaults`、`keys`、`editor_state`
- `CurveLinearColor`：`metadata`、`defaults`、`adjustments`、`curves`、`editor_state`
- `BehaviorTree`：`metadata`、`defaults`、`blackboard`、`root_decorators`、`root_decorator_logic`、`tree`、`editor_state`
- `BlackboardData`：`metadata`、`parent`、`defaults`、`keys`、`parent_keys`、`editor_state`
- `StateTree`：`metadata`、`defaults`、`schema`、`parameters`、`context_data`、`external_data`、`evaluators`、`global_tasks`、`bindings`、`states`、`runtime_summary`、`editor_state`
- `InputAction`：`metadata`、`defaults`、`player_mappable_settings`、`triggers`、`modifiers`、`runtime_summary`、`editor_state`
- `InputMappingContext`：`metadata`、`defaults`、`input_mode_filter`、`mappings`、`runtime_summary`、`editor_state`
- `DataAsset`：`metadata`、`defaults`、`primary_asset`、`properties`、`editor_state`
- `PrimaryDataAsset`：`metadata`、`defaults`、`primary_asset`、`properties`、`editor_state`
- `AnimBlueprint`：`metadata`、`defaults`、`variables`、`animation`、`graphs`、`editor_state`
- `ControlRigBlueprint`：`metadata`、`defaults`、`variables`、`hierarchy`、`modules`、`graphs`、`editor_state`

### 5.9 `inspect_asset + export_asset_json`：Material 深度结构化升级验证

测试时间：

- `2026-03-23 02:11 +08:00`

测试资产：

- `/Game/LevelPrototyping/Materials/M_PrototypeGrid`

关键结论：

- `inspect_asset.asset_type = Material`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /usage, /graph]`
- `export_asset_json` 返回的顶层字段包含 `defaults`、`usage`、`dependencies`、`parameters`、`graph`、`editor_state`
- `parameters` 下已包含 `scalar`、`vector`、`texture`、`static_switch` 等稳定分区
- `graph` 下已包含 `root_inputs`、`expressions`、`comments`

实际抽样结果：

- `expression_count = 46`
- `comment_count = 5`
- `dependent_function_count = 5`
- 抽样表达式节点可返回 `id`、`class`、`caption`、`parameter.default_value`、`inputs`、`outputs`

结论：

- `Material` 已不再只是摘要可读，而是能让 AI 看到材质参数、根输入连线、表达式节点和函数依赖

### 5.10 `list_assets + inspect_asset + export_asset_json`：MaterialFunction 深度结构化验证

测试时间：
- `2026-03-23 02:36 +08:00`

测试资产：
- `/Game/LevelPrototyping/Materials/MF_ProcGrid`

关键结论：
- `list_assets` 可按 `/Script/Engine.MaterialFunction` 正确列出目标资源
- `inspect_asset.asset_type = MaterialFunction`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /parameters, /interface/inputs, /interface/outputs, /graph/expressions]`
- 后续更新（`2026-03-26`）：完成 Layer 2 收口后，`inspect_asset.supported_patch_roots` 已更新为 `[/defaults, /interface, /graph]`
- 后续更新（`2026-03-26`）：`inspect_asset.declared_patch_roots` 也已同步对齐为 `[/defaults, /interface, /graph]`；`parameters`、输入输出定义集合、函数表达式图拓扑与函数调用拓扑保留为深度导出只读摘要，不再作为正式 patch root
- `export_asset_json` 返回的顶层字段包含 `defaults`、`dependencies`、`parameters`、`interface`、`graph`、`editor_state`
- `parameters` 下已包含 `scalar`、`vector`、`texture`、`static_switch` 等稳定分区
- `interface` 下已包含 `inputs`、`outputs`

实际抽样结果：
- `expression_count = 69`
- `comment_count = 7`
- `parameter_count = 2`
- `input_count = 2`
- `output_count = 2`
- `dependent_function_count = 4`

结论：
- `MaterialFunction` 已可让 AI 看到函数级参数、输入口、输出口、依赖函数和表达式图，适合用于复杂材质链分析

### 5.11 `list_assets + inspect_asset + export_asset_json`：MaterialParameterCollection 深度结构化验证

测试时间：
- `2026-03-23 02:46 +08:00`

测试资产：
- `/Engine/ArtTools/RenderToTexture/Materials/MPC_R2T`

关键结论：
- `list_assets` 可按 `/Script/Engine.MaterialParameterCollection` 正确列出目标资源
- `inspect_asset.asset_type = MaterialParameterCollection`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /parameters/scalar, /parameters/vector]`
- `export_asset_json` 返回的顶层字段包含 `defaults`、`parameters`、`editor_state`
- `parameters` 下已稳定拆分为 `scalar`、`vector`

实际抽样结果：
- `scalar_parameter_count = 2`
- `vector_parameter_count = 2`
- `sample_scalar = RenderMotionVectorMultiply`
- `sample_vector = CameraForwardAxis`

结论：
- `MaterialParameterCollection` 已可让 AI 直接读取全局材质参数表的名字、GUID、默认值和存储索引，适合做全局材质调参规划

### 5.12 `list_assets + inspect_asset + export_asset_json`：TextureRenderTarget2D 深度结构化验证

测试时间：
- `2026-03-23 02:50 +08:00`

测试资产：
- `/Engine/ArtTools/RenderToTexture/Textures/TilingTexturePreview`

关键结论：
- `inspect_asset.asset_type = TextureRenderTarget2D`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /sampling]`
- `export_asset_json` 返回的顶层字段包含 `defaults`、`sampling`、`editor_state`
- `defaults` 下已包含尺寸、清屏色、RT 格式、像素格式、Gamma、采样数、UAV 与 mip 设置
- `sampling` 下已包含地址模式和 mip 采样设置

实际抽样结果：
- `size_x = 1024`
- `size_y = 1024`
- `render_target_format = RTF_RGBA8`
- `pixel_format = PF_B8G8R8A8`
- `sample_count = RTSC_1`

结论：
- `TextureRenderTarget2D` 已可让 AI 读取渲染目标的核心运行配置，适合做离屏渲染、捕捉链路和贴图烘焙相关修改规划

### 5.13 `list_assets + inspect_asset + export_asset_json`：AnimBlueprint 深度结构化验证

测试时间：
- `2026-03-23 03:10 +08:00`

测试资产：
- `/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed`

测试方式：
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`

关键结论：
- `list_assets` 可按 `/Script/Engine.AnimBlueprint` 正确列出目标资源
- `inspect_asset.asset_type = AnimBlueprint`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /variables, /animation/groups, /animation/asset_overrides]`
- `export_asset_json` 返回的顶层字段包含 `metadata`、`defaults`、`variables`、`animation`、`graphs`、`editor_state`
- `defaults` 下已包含 `target_skeleton`、预览设置、模板标记、多线程更新开关以及动画蓝图继承关系
- `animation` 下已包含 `groups` 与 `asset_overrides`
- `graphs` 下已包含 `ubergraph_pages`、`function_graphs`、`delegate_signature_graphs`、`macro_graphs`、`implemented_interfaces`
- `graphs.*` 现已包含节点、pin、links 和递归 `subgraphs`
- 状态机图会以 `AnimationStateMachineGraph` 嵌套子图导出，过渡节点可直接读取前后状态与规则图路径

实际抽样结果：
- `variable_count = 6`
- `group_count = 1`
- `asset_override_count = 0`
- `ubergraph_page_count = 1`
- `function_graph_count = 1`
- `state_machine_graph_count = 2`
- `first_state_machine_node_count = 5`
- `first_state_machine_link_count = 5`
- `transition_node_count = 8`
- `first_transition.details.previous_state_name` 与 `next_state_name` 非空
- `first_transition.details.transition_rule_graph = /Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed:AnimGraph.AnimGraphNode_StateMachine_0.Locomotion.AnimStateTransitionNode_0.Transition`
- `first_ubergraph_name = EventGraph`
- `target_skeleton = /Game/Characters/Mannequins/Meshes/SK_Mannequin`

结论：
- `AnimBlueprint` 已不再只是图表清单级别可读，而是能让 AI 直接读取动画蓝图的目标骨架、变量、同步组、状态机子图、状态过渡连接和规则图路径，适合做动画状态机与资产替换规划

### 5.14 `list_assets + inspect_asset + export_asset_json`：ControlRigBlueprint 深度结构化验证

测试时间：
- `2026-03-23 03:30 +08:00`

测试资产：
- `/Game/Characters/Mannequins/Rigs/CR_Mannequin_Body`

测试方式：
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`

关键结论：
- `list_assets` 可按 `/Script/ControlRigDeveloper.ControlRigBlueprint` 正确列出目标资源
- `inspect_asset.asset_type = ControlRigBlueprint`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /variables, /hierarchy]`
- `inspect_asset.declared_patch_roots = [/defaults, /variables, /hierarchy/elements, /modules/references, /graphs/model_graphs]`
- 后续更新（`2026-03-26`）：完成 Layer 2 接入后，`inspect_asset.supported_patch_roots` 已更新为 `[/defaults, /variables, /hierarchy/elements, /modules/references]`
- 后续更新（`2026-03-26`）：`inspect_asset.declared_patch_roots` 也已同步对齐为 `[/defaults, /variables, /hierarchy/elements, /modules/references]`；`/graphs/model_graphs` 保留为导出只读摘要，不再作为正式 patch root
- `export_asset_json` 返回的顶层字段包含 `metadata`、`defaults`、`variables`、`hierarchy`、`modules`、`graphs`、`editor_state`
- `defaults` 下已包含 Control Rig 类型、预览网格、RigVM 运行与编译设置、图表显示设置
- `hierarchy` 下已包含层级计数、根元素列表以及每个元素的父子关系、变换与控制器摘要
- `modules` 下已包含模块引用、模块实例、模块连接和依赖蓝图列表
- `graphs` 下已包含 RigVM 图表清单、局部变量、输入输出参数、节点摘要和连线列表

实际抽样结果：
- `variable_count = 11`
- `hierarchy_total_count = 524`
- `hierarchy_control_count = 148`
- `root_element_count = 4`
- `model_graph_count = 95`
- `first_graph_name = RigVMFunctionLibrary`
- `first_graph_node_count = 35`
- `preview_mesh = /Game/Characters/Mannequins/Meshes/SKM_Manny_Simple`
- `control_rig_type = IndependentRig`

结论：
- `ControlRigBlueprint` 已不再只是 Asset Registry 级别可读，而是能让 AI 直接读取 RigVM 变量、层级元素、控制器摘要、模块关系和图表结构，适合做 Control Rig 规划与后续正式写回设计

### 5.15 `apply_patch + get_audit + revert_audit`：ControlRigBlueprint Layer 1 写能力烟测

测试时间：
- `2026-03-25 06:11 +08:00`

测试资产：
- `/Game/UnrealAssistantSmoke/CR_UnrealAssistantSmoke`

准备方式：
- 以后台模式启动 Unreal Editor：`-Unattended -NullRHI -ExecCmds=UnrealAssistant.CreateControlRigSmoke`
- smoke helper 会复制合法模板 Rig，并在样本里自动补建 `Control(SmokeControl)`，用于覆盖 `control/*` 路由

关键结论：
- `inspect_asset.can_patch = true`
- `inspect_asset.supported_patch_roots = [/defaults, /variables, /hierarchy]`
- `three_layer_model.status = active`
- `Control(SmokeControl)` 已真实出现在 `hierarchy.elements` 中，且导出 `control.shape_name`、`control.current_value`
- `apply_patch(dry_run=true)` 正确规划出 6 条 Layer 1 改动
- live apply 成功生成 `audit_id = f9c56882-4466-67a0-5ba6-5ba39b51d4c5`
- `get_audit(include_snapshots=true)` 返回的 `layer_summary.active_changed_layers = [layer_1]`
- `revert_audit` 已把 6 条改动全部恢复

实际烟测路径：
- `/defaults/item_type_display_name`
- `/variables/ShouldDoIKTrace/default_value`
- `/hierarchy/elements/Curve(applyHipfireOverridePose)/curve_value`
- `/hierarchy/elements/Bone(ankle_bck_l)/local_transform`
- `/hierarchy/elements/Control(SmokeControl)/control/shape_name`
- `/hierarchy/elements/Control(SmokeControl)/control/current_value`

live apply 结果：
- `item_type_display_name = UA ControlRig Layer1 Live`
- `ShouldDoIKTrace.default_value = True`
- `Curve(applyHipfireOverridePose).curve_value = 0.25`
- `Bone(ankle_bck_l).local_transform.location.x = 1.6127077341079712`
- `Control(SmokeControl).control.shape_name = ControlRig_Box_1mm`
- `Control(SmokeControl).control.current_value = 1.5`

revert 结果：
- `item_type_display_name = Control Rig`
- `ShouldDoIKTrace.default_value = False`
- `Curve(applyHipfireOverridePose).curve_value = 0`
- `Bone(ankle_bck_l).local_transform.location.x = 0.6127077341079712`
- `Control(SmokeControl).control.shape_name = Gizmo`
- `Control(SmokeControl).control.current_value = 0.0`

结论：
- `ControlRigBlueprint` 现在不仅可深度结构化读取，而且 Layer 1 的 defaults、变量默认值、curve、transform 和 control 值/显示字段都已经进入真实可写、可审计、可回滚状态。
- 后续更新（`2026-03-26`）：exact `/hierarchy/elements` 已完成 Layer 2 真实闭环，exact `/modules/references` 已完成代码接入但因缺少合法 `ModularRig` 样本继续保留 live 补测，`/graphs/model_graphs` 已退出正式 patch contract。

## 6. 测试观察

### 6.1 当前实现已可支撑“读能力闭环扩展版”

当前插件已经具备以下完整链路：

1. `ping` 确认服务在线
2. `list_assets` 找到候选资源
3. `inspect_asset` 判断桥接能力
4. `export_asset_json` 导出可供 AI 理解的稳定 JSON

这说明“先看懂资源，再形成修改计划”的阶段已经可用，而且深度结构化导出已经从两类核心资产扩展到常见项目资源。

### 6.2 `list_assets` 和 `inspect_asset` 的 `tags` 字段较大

实际测试中发现，部分 Blueprint 资产的 `tags` 中包含较大的注册表字段，例如：

- `FiBData`
- `ActorMetaData`

这不会导致命令失败，但会带来两个影响：

- 返回体较大，不利于终端直接阅读
- 后续 AI 调用时会增加无效上下文

建议后续将其作为优化项处理，例如：

- 增加 `include_tags` 开关
- 默认过滤噪声较大的 tags
- 仅保留对桥接判断有价值的摘要字段

## 7. 回归测试建议

后续每次新增功能或修改协议层后，建议至少回归以下内容：

1. `ping` 是否仍能返回正确命令列表
2. `list_assets` 是否仍能返回有效 `asset_path`
3. `inspect_asset` 是否仍能正确区分支持类型与 patch 根路径
4. `export_asset_json` 是否仍能导出可再次解析的合法 JSON
5. `deep_structured` 类型至少抽测 3 种，其中至少包含 1 个新增类型
6. `Material` 这类包含图结构的深度导出至少抽测 1 种
7. `generic` 至少抽测 1 种

## 8. 当前测试结论

截至本次测试，插件当前版本已经可以稳定完成：

- 服务探活
- 资源发现
- 资源能力检查
- Blueprint / AnimMontage 深度结构化导出
- 29 类常见资源深度结构化导出
- `AnimBlueprint` 深度结构化导出
- `ControlRigBlueprint` 深度结构化导出
- `ControlRigBlueprint` Layer 1 写能力闭环
- `ControlRigBlueprint` Layer 2 exact `/hierarchy/elements` 写能力闭环
- `LevelSequence` Layer 2 exact `/folders` 与 exact `/marked_frames` 写能力闭环
- `Material` 深度结构化导出
- `MaterialFunction` 深度结构化导出
- `MaterialParameterCollection` 深度结构化导出
- `TextureRenderTarget2D` 深度结构化导出
- `NiagaraEmitter` 深度结构化导出
- `NiagaraEmitter` Layer 2 exact `/dependencies` 写能力闭环
- `NiagaraParameterCollection` 深度结构化导出
- `CurveFloat` 深度结构化导出
- `CurveLinearColor` 深度结构化导出
- `BehaviorTree` 深度结构化导出
- `BlackboardData` 深度结构化导出
- `StateTree` 深度结构化导出
- `NiagaraSystem` Layer 1 写能力闭环
- `NiagaraSystem` Layer 2 exact `/emitters` 写能力闭环
- `NiagaraSystem` Layer 2 exact `/user_parameters` 写能力闭环
- `inspect_asset` 返回可供未来写回使用的 `supported_patch_roots`
- 未专门适配类型的通用兜底导出

可以进入下一阶段开发，即：

- `create_asset`
- `duplicate_asset`
- `apply_patch`
- 编译、保存、审计与回滚能力

### 5.15 list_assets + inspect_asset + export_asset_json：LevelSequence 深度结构化验证

测试时间：
- 2026-03-23 04:04:17 +08:00

测试资产：
- /Game/UnrealAssistantSmoke/LS_UnrealAssistantSmoke

PowerShell：
    $body = @{
      command = "list_assets"
      payload = @{
        package_roots = @("/Game/UnrealAssistantSmoke")
        class_paths = @("/Script/LevelSequence.LevelSequence")
        recursive = $true
        limit = 20
      }
    } | ConvertTo-Json -Depth 20

    Invoke-RestMethod -Method Post \
      -Uri "http://127.0.0.1:31337/api/v1/command" \
      -ContentType "application/json" \
      -Body $body

关键结果：
- list_assets 可正确列出 /Script/LevelSequence.LevelSequence
- inspect_asset.asset_type = LevelSequence
- inspect_asset.export_profile = deep_structured
- inspect_asset.supported_patch_roots = [/defaults, /bindings/spawnables, /bindings/possessables, /bindings/object_bindings, /tracks]
- 后续更新（`2026-03-26`）：完成 Layer 2 收口后，`inspect_asset.supported_patch_roots` 已更新为 `[/defaults, /folders, /marked_frames]`
- 后续更新（`2026-03-26`）：`inspect_asset.declared_patch_roots` 也已同步对齐为 `[/defaults, /folders, /marked_frames]`；`bindings` 与 `tracks` 保留为深度导出只读摘要，不再作为正式 patch root
- export_asset_json 顶层字段包含 metadata、defaults、bindings、tracks、folders、marked_frames、editor_state
- director_blueprint_name = LS_UnrealAssistantSmoke_DirectorBP
- playback_upper = 120000
- tick_resolution_numerator = 24000
- display_rate_numerator = 30

结论：
- LevelSequence 已从无专用导出升级为 deep_structured
- 即使在最小空序列上，也能稳定导出播放配置、绑定容器、轨道容器、文件夹容器、标记帧容器和编辑器状态
- 后续更新（`2026-03-26`）：exact `/folders` 与 exact `/marked_frames` 已完成 Layer 2 真实闭环；`bindings` 与 `tracks` 继续保留为只读导出摘要，不进入当前 patch contract
- 后续继续补第五批动画编排结构等类型时，可以沿用同样的后台真实烟测方式验证新资产类型

### 5.16 list_assets + inspect_asset + export_asset_json：NiagaraEmitter 深度结构化验证

测试时间：
- `2026-03-23 04:33:44 +08:00`

测试资产：
- `/Niagara/DefaultAssets/Templates/Emitters/SimpleSpriteBurst`
- 补充抽样：`/Niagara/VectorFields/VectorFieldArrowEmitter`

关键结果：
- `inspect_asset.asset_type = NiagaraEmitter`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /fixed_bounds]`
- `inspect_asset.declared_patch_roots = [/defaults, /fixed_bounds, /scripts, /dependencies, /renderers, /event_handlers, /simulation_stages]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`fixed_bounds`、`versioning`、`scripts`、`dependencies`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings`、`editor_state`
- `SimpleSpriteBurst.defaults.renderer_count = 1`
- `SimpleSpriteBurst.renderers[0].class = /Script/Niagara.NiagaraSpriteRendererProperties`
- `SimpleSpriteBurst.scripts` 已稳定拆分为 `particle_spawn`、`particle_update`、`emitter_spawn`、`emitter_update`、`gpu_compute`
- `VectorFieldArrowEmitter.metadata.versioning_enabled = true`
- `VectorFieldArrowEmitter.versioning.available_versions.Count = 2`

结论：
- `NiagaraEmitter` 已从无专用导出升级为 deep_structured
- AI 现在可以直接读取 Niagara 发射器的默认参数、版本信息、脚本引用、渲染器配置、事件处理器、Simulation Stage 和渲染器绑定
- 对于启用了版本控制的发射器，JSON 已可稳定暴露 exposed version 与 available_versions

### 5.17 list_assets + inspect_asset + export_asset_json：NiagaraParameterCollection 深度结构化验证

测试时间：
- `2026-03-23 04:33:44 +08:00`

测试资产：
- `/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke`

测试方式：
- 先通过命令行 Python 在 `/Game/UnrealAssistantSmoke` 下创建最小 NPC 烟测资产
- 再以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`

关键结果：
- `list_assets` 可正确列出 `/Script/Niagara.NiagaraParameterCollection`
- `inspect_asset.asset_type = NiagaraParameterCollection`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /parameters, /default_instance]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`parameters`、`default_instance`、`editor_state`
- `defaults.namespace = NPC_UnrealAssistantSmoke`
- `defaults.full_namespace = NPC.NPC_UnrealAssistantSmoke.`
- `defaults.parameter_count = 0`
- `default_instance.is_default_instance = true`

结论：
- `NiagaraParameterCollection` 已从无专用导出升级为 deep_structured
- 即使在最小空集合上，也能稳定导出命名空间、参数容器和默认实例结构
- 后续补充带参数的 NPC 测试资产后，可继续沿用同一链路验证默认值与覆盖参数写出

### 5.18 list_assets + inspect_asset + export_asset_json：CurveFloat 深度结构化验证

测试时间：
- `2026-03-23 04:44:27 +08:00`

测试资产：
- `/Engine/Tutorial/ContentIntroCurve`

测试方式：
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`
- `list_assets` 使用 `class_paths = [/Script/Engine.CurveFloat]` 进行全局筛选

关键结果：
- `list_assets` 可正确列出 `/Script/Engine.CurveFloat` 资产，抽样包含 `/Engine/Tutorial/ContentIntroCurve`
- `inspect_asset.asset_type = CurveFloat`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /keys]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`keys`、`editor_state`
- `defaults` 下已包含事件曲线标记、key 数量、默认值存在性、时间范围、数值范围和前后外推模式
- `keys` 下已稳定包含 `time`、`value`、`interp_mode`、`tangent_mode`、`tangent_weight_mode` 及切线权重字段

实际抽样结果：
- `key_count = 3`
- `is_event_curve = false`
- `pre_infinity_extrap = RCCE_Constant`
- `post_infinity_extrap = RCCE_Constant`
- 首个 key 样例：`time = -0.00180319`、`value = 0.593322`、`interp_mode = RCIM_Cubic`

结论：
- `CurveFloat` 已从无专用导出升级为 `deep_structured`
- AI 现在可以直接读取单通道曲线的关键帧、插值方式、切线与外推模式，足以做曲线用途判断和后续修改规划

### 5.19 list_assets + inspect_asset + export_asset_json：CurveLinearColor 深度结构化验证

测试时间：
- `2026-03-23 04:44:27 +08:00`

测试资产：
- `/Engine/EngineSky/C_Sky_Cloud_Color`

测试方式：
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`
- `list_assets` 使用 `class_paths = [/Script/Engine.CurveLinearColor]` 进行全局筛选

关键结果：
- `list_assets` 可正确列出 `/Script/Engine.CurveLinearColor` 资产
- `inspect_asset.asset_type = CurveLinearColor`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /adjustments, /curves/r, /curves/g, /curves/b, /curves/a]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`adjustments`、`curves`、`editor_state`
- `defaults` 下已包含总 key 数、RGBA 各通道 key 数、全局时间范围和 alpha key 标记
- `adjustments` 下已包含 Hue、Saturation、Brightness、Vibrance、Alpha 调整参数
- `curves` 下已稳定拆分为 `r/g/b/a` 四个 RichCurve 通道，每个通道都带完整 key 结构

实际抽样结果：
- `total_key_count = 20`
- `has_alpha_keys = true`
- `key_counts = { r = 6, g = 6, b = 6, a = 2 }`
- `adjust_hue = 0`
- `r` 通道首个 key：`time = -0.788811`、`value = 0.05395`、`interp_mode = RCIM_Cubic`

结论：
- `CurveLinearColor` 已从无专用导出升级为 `deep_structured`
- AI 现在可以直接读取颜色曲线的 RGBA 四通道关键帧与颜色调整参数，能较准确理解它是如何随时间驱动颜色变化的

### 5.20 list_assets + inspect_asset + export_asset_json：BehaviorTree 深度结构化验证

测试时间：
- `2026-03-23 05:09:30 +08:00`

测试资产：
- `/Game/UnrealAssistantSmoke/BT_UnrealAssistantSmoke`

测试方式：
- 先通过命令行 Python 在 `/Game/UnrealAssistantSmoke` 下创建最小 `BehaviorTree` 烟测资产
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`

关键结果：
- `list_assets` 可正确列出 `/Script/AIModule.BehaviorTree`
- `inspect_asset.asset_type = BehaviorTree`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /blackboard, /root_decorators, /root_decorator_logic, /tree]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`blackboard`、`root_decorators`、`root_decorator_logic`、`tree`、`editor_state`
- `defaults.has_root_node = false`
- `defaults.total_node_count = 0`
- `editor_state.has_graph = false`

结论：
- `BehaviorTree` 已从无专用导出升级为 `deep_structured`
- 即使在最小空行为树资产上，也能稳定导出树骨架、根装饰器容器、黑板引用槽位和编辑器状态
- 当项目中存在实际节点树时，AI 可以沿同一 JSON 结构继续理解根节点、子节点、装饰器、Service 和树深度统计

### 5.21 list_assets + inspect_asset + export_asset_json：BlackboardData 深度结构化验证

测试时间：
- `2026-03-23 05:09:30 +08:00`

测试资产：
- `/Game/UnrealAssistantSmoke/BB_UnrealAssistantSmoke`

测试方式：
- 先通过命令行 Python 在 `/Game/UnrealAssistantSmoke` 下创建最小 `BlackboardData` 烟测资产，并写入对象类型 key
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`

关键结果：
- `list_assets` 可正确列出 `/Script/AIModule.BlackboardData`
- `inspect_asset.asset_type = BlackboardData`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/parent, /keys]`
- `export_asset_json` 顶层字段包含 `metadata`、`parent`、`defaults`、`keys`、`parent_keys`、`editor_state`
- `defaults.local_key_count = 2`
- `defaults.total_key_count = 2`
- 首个 key 为 `TargetActor`
- 首个 key 类型为 `/Script/AIModule.BlackboardKeyType_Object`
- 首个 key 的 `BaseClass = /Script/Engine.Actor`

结论：
- `BlackboardData` 已从无专用导出升级为 `deep_structured`
- AI 现在可以直接读取黑板父链、key 列表、key 类型、支持的比较操作和关键类型属性，足以为行为树修改规划准备稳定上下文

### 5.22 list_assets + inspect_asset + export_asset_json：StateTree 深度结构化验证

测试时间：
- `2026-03-23 05:26:05 +08:00`

测试资产：
- `/Game/Variant_Combat/Blueprints/AI/ST_CombatEnemy`
- 补充抽样：`/Game/Variant_SideScrolling/Blueprints/AI/ST_SideScrollingNPC`

测试方式：
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`
- `list_assets` 使用 `class_paths = [/Script/StateTreeModule.StateTree]` 对 `/Game` 做全局筛选

关键结果：
- `list_assets` 可正确列出两个项目内 `StateTree` 资产：`ST_CombatEnemy` 与 `ST_SideScrollingNPC`
- `inspect_asset.asset_type = StateTree`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/parameters, /evaluators, /global_tasks, /states]`
- 当前 `inspect_asset.declared_patch_roots = [/parameters, /context_data, /external_data, /evaluators, /global_tasks, /bindings, /states]`
- 这里出现 `/states`，表示 `/states/...` 下已有 Layer 1 路由可写，并不等于 exact `/states` 结构替换已经开放
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`schema`、`parameters`、`context_data`、`external_data`、`evaluators`、`global_tasks`、`bindings`、`states`、`runtime_summary`、`editor_state`
- `ST_CombatEnemy.defaults.total_state_count = 21`
- `ST_CombatEnemy.defaults.global_task_count = 1`
- `ST_CombatEnemy.defaults.binding_count = 22`
- `ST_CombatEnemy.schema.class = /Script/GameplayStateTreeModule.StateTreeAIComponentSchema`
- `ST_CombatEnemy.states[0].name = Root`
- `ST_CombatEnemy.states[0].children = [Dead, Select Behaviors at Random, Launched, Default]`
- `ST_CombatEnemy.global_tasks[0].node_struct = /Script/Pluging_Test_Project.StateTreeGetPlayerInfoTask`
- `ST_SideScrollingNPC.defaults.total_state_count = 5`
- `ST_SideScrollingNPC.defaults.binding_count = 4`

结论：
- `StateTree` 已从 `generic` 兜底升级为 `deep_structured`
- AI 现在可以直接读取 StateTree 的根参数、上下文数据、全局任务、编辑期绑定、递归状态层级、每个状态的条件/任务/转移，以及编译后的运行时摘要
- 对于项目中的实际 AI 状态树，JSON 已足以支撑“理解行为结构并规划修改方案”的读能力闭环

### 5.23 list_assets + inspect_asset + export_asset_json：InputAction 深度结构化验证

测试时间：
- `2026-03-23 05:55:22 +08:00`

测试资产：
- `/Game/Variant_Combat/Input/Actions/IA_ChargedAttack`
- 补充抽样：`/Game/Variant_SideScrolling/Input/Actions/IA_Drop`

测试方式：
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`
- `list_assets` 使用 `class_paths = [/Script/EnhancedInput.InputAction]` 对 `/Game` 做全局筛选

关键结果：
- `list_assets` 可正确列出 10 个项目内 `InputAction` 资产
- `inspect_asset.asset_type = InputAction`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /player_mappable_settings, /triggers, /modifiers]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`player_mappable_settings`、`triggers`、`modifiers`、`runtime_summary`、`editor_state`
- `IA_ChargedAttack.defaults.value_type = Boolean`
- `IA_ChargedAttack.defaults.trigger_count = 2`
- `IA_ChargedAttack.triggers[0].object_class = /Script/EnhancedInput.InputTriggerPressed`
- `IA_ChargedAttack.triggers[1].object_class = /Script/EnhancedInput.InputTriggerReleased`
- `IA_Drop.defaults.value_type = Axis1D`
- `IA_Drop.defaults.modifier_count = 1`

结论：
- `InputAction` 已从 `generic` 兜底升级为 `deep_structured`
- AI 现在可以直接读取输入动作的值类型、输入消费策略、玩家可映射设置、触发器链、修饰器链和运行时摘要
- 对布尔动作、轴向动作和带修饰器/触发器的输入动作，JSON 已足以支撑“理解输入语义并规划修改方案”的读能力闭环

### 5.24 list_assets + inspect_asset + export_asset_json：InputMappingContext 深度结构化验证

测试时间：
- `2026-03-23 05:55:22 +08:00`

测试资产：
- `/Game/Variant_Combat/Input/IMC_Combat`
- 补充抽样：`/Game/Variant_SideScrolling/Input/IMC_SideScroller`

测试方式：
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`
- `list_assets` 使用 `class_paths = [/Script/EnhancedInput.InputMappingContext]` 对 `/Game` 做全局筛选

关键结果：
- `list_assets` 可正确列出 5 个项目内 `InputMappingContext` 资产
- `inspect_asset.asset_type = InputMappingContext`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /input_mode_filter, /mappings]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`input_mode_filter`、`mappings`、`runtime_summary`、`editor_state`
- `IMC_Combat.defaults.mapping_count = 16`
- `IMC_Combat.defaults.unique_action_count = 5`
- `IMC_Combat.defaults.registration_tracking_mode = Untracked`
- `IMC_Combat.mappings[0].action.reference = /Game/Input/Actions/IA_Move`
- `IMC_Combat.mappings[0].key.name = W`
- `IMC_Combat.mappings[0].modifiers.Count = 1`
- `IMC_SideScroller.defaults.mapping_count = 9`
- `IMC_SideScroller.defaults.unique_action_count = 4`

结论：
- `InputMappingContext` 已从 `generic` 兜底升级为 `deep_structured`
- AI 现在可以直接读取输入映射上下文的输入模式过滤设置、注册跟踪策略、完整按键映射表、每条映射关联的 Action/Key/Trigger/Modifier/玩家映射设置
- 对实际项目内的输入映射上下文，JSON 已足以支撑“理解控制方案布局并规划映射调整方案”的读能力闭环

### 5.25 list_assets + inspect_asset + export_asset_json：DataAsset 深度结构化验证

测试时间：
- `2026-03-23 06:02:43 +08:00`

测试资产：
- `/Game/UnrealAssistantSmoke/DA_UnrealAssistantTextureCollection`

测试方式：
- 先通过命令行 Python Commandlet 在 `/Game/UnrealAssistantSmoke` 下创建 `TextureCollection` 烟测资产，并写入两个 `Texture2D` 引用
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`
- `list_assets` 使用实际子类路径 `class_paths = [/Script/Engine.TextureCollection]`

关键结果：
- `list_assets` 可正确列出 `/Game/UnrealAssistantSmoke/DA_UnrealAssistantTextureCollection`
- `inspect_asset.asset_class = /Script/Engine.TextureCollection`
- `inspect_asset.asset_type = DataAsset`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /properties]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`primary_asset`、`properties`、`editor_state`
- `defaults.object_class = /Script/Engine.TextureCollection`
- `defaults.editable_property_count = 1`
- `defaults.class_hierarchy = [/Script/Engine.TextureCollection, /Script/Engine.DataAsset, /Script/CoreUObject.Object]`
- `properties[0].name = Textures`
- `properties[0].type = array<object:/Script/Engine.Texture>`
- `properties[0].value = [/Game/Characters/Mannequins/Textures/Manny/T_Manny_01_BN, /Game/Characters/Mannequins/Textures/Manny/T_Manny_01_D]`

结论：
- `DataAsset` 已从 `generic` 兜底升级为 `deep_structured`
- 桥接层现在会按“继承自 `UDataAsset`”识别实际子类，并导出类层级、可编辑属性清单与属性值
- 对常见配置型资源，AI 已能直接读取属性结构和资源引用，而不再只能依赖 Asset Registry tags 做浅层判断

### 5.26 list_assets + inspect_asset + export_asset_json：PrimaryDataAsset 深度结构化验证

测试时间：
- `2026-03-23 06:02:43 +08:00`

测试资产：
- `/Game/UnrealAssistantSmoke/PDA_UnrealAssistantPrimaryLabel`

测试方式：
- 先通过命令行 Python Commandlet 在 `/Game/UnrealAssistantSmoke` 下创建 `PrimaryAssetLabel` 烟测资产，并设置 `bIsRuntimeLabel = true`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`
- `list_assets` 使用实际子类路径 `class_paths = [/Script/Engine.PrimaryAssetLabel]`

关键结果：
- `list_assets` 可正确列出 `/Game/UnrealAssistantSmoke/PDA_UnrealAssistantPrimaryLabel`
- `inspect_asset.asset_class = /Script/Engine.PrimaryAssetLabel`
- `inspect_asset.asset_type = PrimaryDataAsset`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /primary_asset, /properties]`
- `export_asset_json` 顶层字段包含 `metadata`、`defaults`、`primary_asset`、`properties`、`editor_state`
- `defaults.object_class = /Script/Engine.PrimaryAssetLabel`
- `defaults.editable_property_count = 7`
- `defaults.is_primary_data_asset = true`
- `primary_asset.id.id = PrimaryAssetLabel:PDA_UnrealAssistantPrimaryLabel`
- `primary_asset.id.type = PrimaryAssetLabel`
- `properties` 包含 `Rules`、`bLabelAssetsInMyDirectory`、`bIsRuntimeLabel`、`bIncludeRedirectors`、`ExplicitAssets`、`ExplicitBlueprints`、`AssetCollection`
- `bIsRuntimeLabel = true`

结论：
- `PrimaryDataAsset` 已从 `generic` 兜底升级为 `deep_structured`
- 桥接层现在可以直接导出主资产 ID、主资产类型/名称、类层级和可编辑属性集合
- 对 Asset Manager 体系下的主资产配置，AI 已能基于 JSON 判断资源身份和配置骨架，并规划后续修改方案

### 5.27 `list_assets + inspect_asset + export_asset_json`：WidgetBlueprint UMG 可读闭环补全验证

测试时间：

- `2026-03-23 17:54 +08:00`

测试资产：

- `/Game/Input/Touch/UI_Thumbstick`

测试方式：

- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 通过 HTTP 顺序执行 `list_assets -> inspect_asset -> export_asset_json`

关键结论：

- `list_assets` 可按 `/Script/UMGEditor.WidgetBlueprint` 正确列出目标资源
- `inspect_asset.asset_type = WidgetBlueprint`
- `inspect_asset.export_profile = deep_structured`
- `inspect_asset.supported_patch_roots = [/defaults, /variables, /widget_tree, /graphs]`
- `inspect_asset.declared_patch_roots = [/defaults, /variables, /widget_tree, /bindings, /animations, /graphs]`
- `export_asset_json` 返回的顶层字段包含 `metadata`、`defaults`、`variables`、`widget_tree`、`bindings`、`animations`、`graphs`、`editor_state`
- `widget_tree.root` 已稳定返回，并且根控件上同时包含 `slot` 字段与 `properties` 字段
- 子控件现在会导出 `slot.class`、`slot.object_path`、`slot.parent_widget_name`、`slot.content_widget_name`、`slot.index_in_parent`
- `slot.layout` 已对常见 `PanelSlot` 输出稳定化布局字段；本次样例中 `OverlaySlot` 可直接读到 `padding`、`horizontal_alignment`、`vertical_alignment`
- 控件自身与 slot 自身的可编辑反射属性都已导出，AI 不再只能看控件名字和层级
- `graphs` 块仍然保留，说明 UMG 的界面结构和蓝图逻辑现在可以一起阅读

实际抽样结果：

- `list_assets.count = 1`
- `list_assets.items[0].asset_path = /Game/Input/Touch/UI_Thumbstick`
- `root_widget_name = Overlay_16`
- `total_widget_count = 4`
- 控件树结构为 `Overlay_16 -> Container -> Background -> Stick`
- `root.slot` 字段存在，但值为 `null`，符合根控件没有父 slot 的语义
- `root.properties` 已存在，包含 `Visibility`、`RenderOpacity`、`Navigation` 等控件级属性
- `Container.class = /Script/UMG.SizeBox`
- `Container.slot.layout.kind = OverlaySlot`
- `Container.slot.layout` 字段为 `kind`、`padding`、`horizontal_alignment`、`vertical_alignment`
- `Container.properties` 已包含 `WidthOverride`、`HeightOverride`、`MinDesiredWidth`、`MaxDesiredWidth` 等 SizeBox 关键属性
- `Container.slot.properties` 已包含 `Padding`、`HorizontalAlignment`、`VerticalAlignment`
- `graphs.ubergraph_pages` 数量为 `1`
- `graphs.function_graphs` 数量为 `1`

结论：

- `WidgetBlueprint` 现在已经不只是“能列出控件树”，而是能让 AI 同时读取控件层级、容器布局语义、控件属性、slot 属性和蓝图图表逻辑，UMG 已进入真正可读的闭环
- 对当前已适配的常见 `PanelSlot`，AI 可以直接基于 JSON 判断控件排版方式；遇到较少见的 slot 类型时，仍然至少可以读取其通用反射属性

### 5.27A `inspect_asset + apply_patch + get_audit + revert_audit`：WidgetBlueprint Layer 1 写能力烟测

测试时间：

- `2026-03-25 14:42 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/WBP_UnrealAssistantSmoke`

准备方式：

- 先以短会话后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds=UnrealAssistant.CreateWidgetBlueprintSmoke`
- smoke helper 会复制合法模板 `/Game/Input/Touch/UI_Thumbstick`，并把 `Container` 的基线值重置为 `WidthOverride=200`、`HorizontalAlignment=HAlign_Left`、`Padding.Left=0`
- 再以后台常驻会话启动 Unreal Editor，并通过 HTTP 执行 `inspect_asset -> apply_patch(dry_run=true) -> apply_patch -> get_audit(include_snapshots=true) -> revert_audit -> export_asset_json`
- 注意：`dry_run` 是请求根级字段，不在 `payload` 内

关键结论：

- `inspect_asset.can_patch = true`
- `inspect_asset.supported_patch_roots = [/defaults, /variables, /widget_tree]`
- `inspect_asset.declared_patch_roots = [/defaults, /variables, /widget_tree, /bindings, /animations, /graphs]`
- `three_layer_model.status = active`
- `three_layer_model.layers[layer_1].status = active`
- 根级 `dry_run=true` 时，`WidgetBlueprint patch dry-run planned 5 change(s).`，且真实资产状态保持不变
- live apply 成功生成 `audit_id = 5d2bfca8-4bb9-81ed-f42b-8490d9c016da`
- `get_audit(include_snapshots=true)` 返回 `layer_summary.active_changed_layers = [layer_1]`
- `revert_audit` 已把 5 条改动全部恢复，生成回滚审计 `e1068ae2-4d26-5bf0-ebc0-36a07bb95893`

实际烟测路径：

- `/defaults/palette_category`
- `/variables/TrackInput/default_value`
- `/widget_tree/widgets/Container/properties/WidthOverride`
- `/widget_tree/widgets/Container/slot/properties/HorizontalAlignment`
- `/widget_tree/widgets/Container/slot/properties/Padding/Left`

live apply 结果：

- `palette_category = UA Widget Layer1 Live`
- `TrackInput.default_value = true`
- `Container.WidthOverride = 240`
- `Container.slot.HorizontalAlignment = HAlign_Fill`
- `Container.slot.Padding.Left = 8`

revert 结果：

- `palette_category = ""`
- `TrackInput.default_value = false`
- `Container.WidthOverride = 200`
- `Container.slot.HorizontalAlignment = HAlign_Left`
- `Container.slot.Padding.Left = 0`

结论：

- `WidgetBlueprint` 现在不仅是可读闭环，而且 Layer 1 的默认字段、变量默认值、控件属性、slot 枚举属性和 slot 结构体叶子字段都已经进入真实可写、可审计、可回滚状态
- `WidgetBlueprint` 的正式 Layer 2 contract 现已收口到 exact `/widget_tree` 与 `/graphs/...`；`bindings`、`animations` 保留为导出只读摘要，不再作为当前正式 patch root

### 5.27B `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：WidgetBlueprint Layer 2 图结构写能力烟测

测试时间：

- `2026-03-25 12:01:47 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/WBP_UnrealAssistantSmoke`

测试方式：

- 先执行 `inspect_asset`，确认 `supported_patch_roots` 已包含 `/graphs`
- 再执行 `export_asset_json(bridge_full)`，读取 `EventGraph.graph_guid = 35963217-4a21-89db-73ca-87a924d23909`
- 对路径 `/graphs/ubergraph_pages/35963217-4a21-89db-73ca-87a924d23909/nodes` 执行根级 `dry_run=true` 的 `apply_patch`
- 正式执行 `apply_patch`，向 `EventGraph` 新增 comment 节点 `0e5d2524-5c74-4fa1-96c8-66da0f7da001`
- 再次导出确认节点已真实出现
- 用 `get_audit(include_snapshots=true)` 验证审计快照里的 `layer_2` 标记与前后图结构快照
- 最后执行 `revert_audit`，再次导出确认 comment 节点已被移除

测试写入路径：

- `/graphs/ubergraph_pages/35963217-4a21-89db-73ca-87a924d23909/nodes`

测试写入值：

```json
{
  "node_id": "0e5d2524-5c74-4fa1-96c8-66da0f7da001",
  "node_type": "Comment",
  "position": {
    "x": 120,
    "y": 1480
  },
  "size": {
    "width": 360,
    "height": 120
  },
  "comment": "UA WidgetBlueprint Layer2 Graph Smoke"
}
```

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /variables, /widget_tree, /graphs]`
- `inspect_asset.declared_patch_roots = [/defaults, /variables, /widget_tree, /graphs]`
- 根级 `dry_run=true` 时，`WidgetBlueprint patch dry-run planned 1 change(s).`
- `dry_run.result.layer_summary.active_changed_layers = [layer_2]`
- dry-run 命中的变更路径为 `/graphs/ubergraph_pages/35963217-4a21-89db-73ca-87a924d23909/nodes/0e5d2524-5c74-4fa1-96c8-66da0f7da001`
- 正式写回成功生成 `audit_id = 9f622d8e-4a16-d9bb-7233-1ebb2b33cf63`
- live apply 后再次导出结果：`EventGraph` 节点数从 `60` 变为 `61`，且 comment 节点真实存在
- `get_audit(include_snapshots=true)` 返回 `active_changed_layers = [layer_2]`
- `get_audit(...).diff.changes[0].layer_id = layer_2`
- `get_audit(...).before_snapshot` 中该 comment 节点不存在，`after_snapshot` 中该 comment 节点存在
- `revert_audit.success = true`
- `revert_audit.result.audit_id = a1c52cd4-486a-96a3-fb85-01ac4a16b2c4`
- 回滚后的再次导出结果：`EventGraph` 节点数恢复为 `60`，comment 节点已移除

结论：

- `WidgetBlueprint` 的 `/graphs/...` 路由已经进入正式 Layer 2 contract，并具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- 当前未纳入正式 Widget 专属 Layer 2 patch contract 的结构只剩 `bindings` 与 `animations`，它们继续保留为导出只读摘要

### 5.27C `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：WidgetBlueprint Layer 2 exact `/widget_tree` 写能力烟测

测试时间：

- `2026-03-27 02:38:00 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/WBP_UnrealAssistantSmoke`

测试方式：

- 先重新编译插件并重启无头编辑器，确保最新 `WidgetBlueprint` exact `/widget_tree` writer、导出侧 contract 对齐与 preview/live 比较修正已经进入当前 editor_http 会话
- 先执行 `inspect_asset`，确认 `supported_patch_roots = [/defaults, /variables, /widget_tree, /graphs]`，且 `declared_patch_roots` 也已同步对齐
- 再执行 `export_asset_json(bridge_full)`，读取当前基线 `widget_tree.root = Overlay_16`，确认根下只有既有子控件 `Container`
- 对 exact `/widget_tree` 执行根级 `dry_run=true` 的 `replace`，仅在根 `Overlay` 下新增一个不参与现有图引用的 `Spacer` 子控件 `Layer2SmokeSpacer`
- 正式执行 `apply_patch`，再次导出确认 `Layer2SmokeSpacer` 已真实出现
- 用 `get_audit(include_snapshots=true)` 验证审计记录中的 `layer_2` 变更摘要与前后 `widget_tree` 快照
- 最后执行 `revert_audit`，再次导出确认 `Layer2SmokeSpacer` 已被移除，且 smoke 资产恢复到基线

测试写入路径：

- `/widget_tree`

测试写入值（新增子控件的关键结构片段）：

```json
{
  "name": "Layer2SmokeSpacer",
  "class": "/Script/UMG.Spacer",
  "label": "Layer2SmokeSpacer",
  "visibility": "SelfHitTestInvisible",
  "render_opacity": 1,
  "is_variable": false,
  "slot": {
    "class": "/Script/UMG.OverlaySlot",
    "properties": {
      "Padding": {
        "Left": 0,
        "Top": 0,
        "Right": 0,
        "Bottom": 0
      },
      "HorizontalAlignment": "HAlign_Right",
      "VerticalAlignment": "VAlign_Bottom"
    }
  },
  "properties": {
    "Size": {
      "x": 12,
      "y": 12
    }
  },
  "children": [],
  "named_slots": []
}
```

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /variables, /widget_tree, /graphs]`
- `inspect_asset.declared_patch_roots = [/defaults, /variables, /widget_tree, /graphs]`
- 根级 `dry_run=true` 时，`WidgetBlueprint patch dry-run planned 1 change(s).`
- `dry_run.warnings = []`
- 正式写回成功生成 `audit_id = 042fbb59-48a0-df7f-3239-c99b86ff0e64`
- `apply_patch.warnings = []`
- live apply 后再次导出结果：`widget_tree.root.children = [Container, Layer2SmokeSpacer]`
- `get_audit(include_snapshots=true)` 返回 `active_changed_layers = [layer_2]`，且结构 diff 命中 `/widget_tree`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- 回滚后的再次导出结果：`widget_tree.root.children = [Container]`

结论：

- `WidgetBlueprint` 的 formal Layer 2 contract 已正式收口为 exact `/widget_tree` 与 `/graphs/...`
- 为保证 exact `/widget_tree` 的导出即回填稳定性，本轮同时修正了 `is_variable` 导出兼容、瞬态 `properties.Slot` 引用剔除，以及 preview/live 默认字段补齐导致的假阳性告警
- `bindings` 与 `animations` 继续保留为深度导出只读摘要，不再作为当前正式 patch root

### 5.28 `export_asset_json + apply_patch + get_audit + revert_audit`：普通 Blueprint 写能力闭环验证

测试时间：

- `2026-03-23 19:26:33 +08:00`

测试资产：

- `/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame`

测试组件：

- `Box`

测试写入路径：

- `/components/Box/properties/component_tags`

测试写入值：

- `UA_SmokeTag_20260323112347`

测试方式：

- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 先用 `list_assets + export_asset_json` 动态选择可写普通 Blueprint
- 对目标组件执行 `apply_patch(dry_run=true)`
- 正式执行 `apply_patch`
- 记录返回的 `audit_id`
- 调用 `get_audit`
- 再调用 `revert_audit`
- 最后再次 `export_asset_json` 确认标签已恢复

PowerShell 关键请求示例：

```powershell
$patchBody = @{
  command = "apply_patch"
  payload = @{
    asset_path = "/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame"
    patch = @(
      @{
        op = "add"
        path = "/components/Box/properties/component_tags"
        value = "UA_SmokeTag_20260323112347"
      }
    )
  }
} | ConvertTo-Json -Depth 20

Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $patchBody
```

```powershell
$revertBody = @{
  command = "revert_audit"
  payload = @{
    audit_id = "2cca32bf-4748-39ed-1acf-1ba84f4dfa04"
  }
} | ConvertTo-Json -Depth 20

Invoke-RestMethod -Method Post `
  -Uri "http://127.0.0.1:31337/api/v1/command" `
  -ContentType "application/json" `
  -Body $revertBody
```

关键结果：

- `dry_run.success = true`
- `dry_run.result.planned_change_count = 1`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 2cca32bf-4748-39ed-1acf-1ba84f4dfa04`
- `get_audit.success = true`
- `get_audit.result.count = 1`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 0e41cc42-430c-804f-c02e-3c9d3fa66b07`
- 正式写回后的再次导出结果中，`Box.properties.component_tags` 已包含烟测标签
- 回滚后的再次导出结果中，烟测标签已消失

结论：

- 普通 Blueprint 已完成最小写能力闭环
- `apply_patch`、`get_audit`、`revert_audit` 已通过真实 HTTP 联调
- 当前写入方案已具备 `dry_run -> 正式写入 -> 审计 -> 回滚` 的完整链路

### 5.28A `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：Blueprint Layer 2 变量声明写能力烟测

测试时间：

- `2026-03-25 12:25:28 +08:00`

测试资产：

- `/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame`

测试方式：

- 先执行 `inspect_asset`，确认 `supported_patch_roots` 仍为 `/defaults`、`/variables`、`/components`、`/graphs`
- 再确认 `three_layer_model.layers[layer_2].active_route_patterns` 已包含 `/variables/<variable>` 与 `/graphs/<graph_family>/<graph_name_or_guid>/...`
- 对路径 `/variables/UA_Layer2SmokeBool_20260325` 执行根级 `dry_run=true` 的 `apply_patch`
- 正式执行 `apply_patch(add)`，新增一个 `bool` 变量声明
- 再次导出确认新变量真实出现
- 读取新增变量的 `audit_id`，确认 `layer_summary.active_changed_layers = [layer_2]`
- 接着执行一次 `apply_patch(remove)` 删除该变量，再读取对应审计记录
- 对“删除变量”的审计执行 `revert_audit`，确认回滚会通过 `replace /variables/<variable>` 路由把变量声明重建回来
- 最后对“新增变量”的审计再次执行 `revert_audit`，把资产恢复到原始基线

测试写入路径：

- `/variables/UA_Layer2SmokeBool_20260325`

测试写入值：

```json
{
  "type": "bool",
  "default_value": true
}
```

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /variables, /components, /graphs]`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/variables/<variable>, /graphs/<graph_family>/<graph_name_or_guid>/...]`
- 根级 `dry_run=true` 时，`Blueprint patch dry-run planned 1 change(s).`
- `dry_run.result.layer_summary.active_changed_layers = [layer_2]`
- dry-run 命中的变更路径为 `/variables/UA_Layer2SmokeBool_20260325`
- 正式新增变量成功生成 `audit_id = 3c2a0ecc-489d-c5bf-be76-78a183b4d301`
- add 后再次导出结果：变量数量从 `8` 变为 `9`，`UA_Layer2SmokeBool_20260325.type = bool`，`default_value = true`
- `get_audit(include_snapshots=true)` 对新增变量返回 `before_exists = false`、`after_exists = true`，并将该变更标记为 `layer_2`
- 正式删除变量成功生成 `audit_id = be785dbb-43c6-b978-08c6-b5b18667a0c0`
- remove 后再次导出结果：变量数量恢复为 `8`，新增变量已消失
- `get_audit(include_snapshots=true)` 对删除变量返回 `before_exists = true`、`after_exists = false`，并将该变更标记为 `layer_2`
- `revert_audit(audit_id = be785dbb-43c6-b978-08c6-b5b18667a0c0)` 成功生成 `205cc08a-4798-8bb8-cfe8-e28e505ee8bb`
- 回滚删除后再次导出结果：变量重新出现，`type = bool`，`default_value = true`
- `revert_audit(audit_id = 3c2a0ecc-489d-c5bf-be76-78a183b4d301)` 成功生成 `9e38520d-4fc1-f3f0-617e-afbdee5ab77e`
- 最终再次导出结果：变量数量回到 `8`，`UA_Layer2SmokeBool_20260325` 已完全清理

结论：

- `Blueprint` 现已不只是图结构可写，变量声明集合也已经进入 Layer 2 partial，并具备 `dry_run -> add -> 审计 -> remove -> 回滚重建 -> 回滚清理` 的完整链路
- 当前 `Blueprint` Layer 2 剩余的主要缺口已经收缩到变量重命名/更丰富类型声明、组件重命名/原位替换，以及接口/集合类结构 writer

### 5.28B `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：Blueprint Layer 2 组件结构写能力烟测

测试时间：

- `2026-03-25 13:25:35 +08:00`

测试资产：

- `/Game/LevelPrototyping/Interactable/Door/BP_DoorFrame`

测试方式：

- 先执行 `inspect_asset`，确认 `supported_patch_roots` 为 `/defaults`、`/variables`、`/components`、`/graphs`
- 先导出当前 Blueprint，确认基线组件仅有 `Box` 与 `DefaultSceneRoot`
- 对 `/components/UA_Layer2SmokeScene_20260325_C` 正式执行 `apply_patch(add)`，新增一个 `SceneComponent`
- 再对 `/components/UA_Layer2SmokeScene_20260325_C/attachment` 正式执行 `apply_patch(replace)`，把父节点从 `DefaultSceneRoot` 改到 `Box`
- 再对 `/components/UA_Layer2SmokeScene_20260325_C` 正式执行 `apply_patch(remove)`，确认组件能被删除
- 读取 add、attachment、remove 三条审计记录，确认都被标记为 `layer_2`
- 对 remove 审计执行 `revert_audit`，确认组件会按快照重新创建并恢复到 `Box` 下
- 对 attachment 审计执行 `revert_audit`，确认组件父节点回到 `DefaultSceneRoot`
- 最后对 add 审计执行 `revert_audit`，把资产恢复到原始基线

测试写入路径：

- `/components/UA_Layer2SmokeScene_20260325_C`
- `/components/UA_Layer2SmokeScene_20260325_C/attachment`

测试写入值：

```json
{
  "class": "/Script/Engine.SceneComponent",
  "parent_id": "DefaultSceneRoot",
  "properties": {
    "component_tags": [
      "UA_Layer2Smoke_C"
    ]
  }
}
```

```json
{
  "parent_id": "Box",
  "attach_socket": null
}
```

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /variables, /components, /graphs]`
- 基线组件列表为 `Box, DefaultSceneRoot`
- 新增组件成功生成 `audit_id = 31c3534c-4b10-732d-3e6b-f6a051c365cc`
- add 后再次导出结果：组件列表变为 `Box, DefaultSceneRoot, UA_Layer2SmokeScene_20260325_C`，新组件 `parent_id = DefaultSceneRoot`，并带有 `component_tags = [UA_Layer2Smoke_C]`
- 改挂接成功生成 `audit_id = 3c73a6b8-4886-f129-b51b-1bb39ad1c738`
- attachment 后再次导出结果：`UA_Layer2SmokeScene_20260325_C.parent_id = Box`，`Box.child_ids` 已包含该组件，`attach_socket = None`
- 删除组件成功生成 `audit_id = 92bd3c14-4d27-92a1-d47b-60a4f75292f0`
- remove 后再次导出结果：组件列表恢复为 `Box, DefaultSceneRoot`
- `get_audit(include_snapshots=true)` 对 add、attachment、remove 三条审计都返回 `count = 1`，且 `layer_summary.active_changed_layers = [layer_2]`
- `revert_audit(audit_id = 92bd3c14-4d27-92a1-d47b-60a4f75292f0)` 成功生成 `a5542202-4ff8-4b40-1fea-6a844fc86955`
- 回滚删除后再次导出结果：组件被重建回来，`parent_id = Box`，`component_tags = [UA_Layer2Smoke_C]`
- `revert_audit(audit_id = 3c73a6b8-4886-f129-b51b-1bb39ad1c738)` 成功生成 `c7aff9ca-4dc7-ea9d-1e3b-159f4611c922`
- 回滚挂接后再次导出结果：组件父节点恢复为 `DefaultSceneRoot`
- `revert_audit(audit_id = 31c3534c-4b10-732d-3e6b-f6a051c365cc)` 成功生成 `1dc3f556-4c6e-dbc7-bcbd-d4bd53c6df7a`
- 最终再次导出结果：组件列表回到 `Box, DefaultSceneRoot`，烟测组件已完全清理

结论：

- `Blueprint` 现在已经不只是图结构和变量声明可写，组件结构也已进入 Layer 2 partial
- `/components/<component>` 与 `/components/<component>/attachment` 现已具备 `新增 -> 改挂接 -> 删除 -> 审计 -> 回滚重建 -> 回滚清理` 的完整链路

### 5.28C `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：AnimBlueprint Layer 2 `animation.groups` 写能力烟测

测试时间：

- `2026-03-25 14:07:00 +08:00`

测试资产：

- `/Game/Variant_Combat/Anims/ABP_Manny_Combat`

测试方式：

- 先执行 `inspect_asset`，确认 `supported_patch_roots = [/defaults, /variables, /animation/groups, /animation/asset_overrides, /graphs]`
- 先导出当前 AnimBlueprint，确认基线 `animation.groups = [Locomotion, Sprint]`
- 对 `/animation/groups/UA_Layer2SmokeGroup_20260325` 先做根级 `dry_run=true`，确认 `preview_diff.changes[0].layer_id = layer_2`
- 正式执行 `apply_patch(add)` 新增一个 group，并再次导出确认 group 数量从 `2` 变成 `3`
- 再执行 `apply_patch(replace)` 修改该 group 的颜色，并再次导出确认颜色变更生效
- 再执行 `apply_patch(remove)` 删除该 group，并再次导出确认 group 数量回到 `2`
- 分别读取 add 与 remove 的审计记录，确认 `layer_summary.active_changed_layers = [layer_2]`
- 对 remove 审计执行 `revert_audit`，确认 group 按删除前快照恢复
- 对 replace 审计执行 `revert_audit`，确认颜色回到 add 之后的版本
- 最后对 add 审计执行 `revert_audit`，把资产恢复到原始基线
- 额外对 `/animation/asset_overrides/11111111-2222-3333-4444-555555555555` 执行一次 `dry_run=true`，确认新路由会被识别成 `layer_2` 的结构写入，而不是声明层

测试写入路径：

- `/animation/groups/UA_Layer2SmokeGroup_20260325`
- `/animation/asset_overrides/11111111-2222-3333-4444-555555555555`

测试写入值：

```json
{
  "color": {
    "r": 1.0,
    "g": 0.25,
    "b": 0.25,
    "a": 1.0
  }
}
```

```json
{
  "color": {
    "r": 0.2,
    "g": 0.85,
    "b": 0.35,
    "a": 1.0
  }
}
```

```json
{
  "animation_asset": "/Game/Characters/Mannequins/Anims/Death/MM_Death_Back_01"
}
```

关键结果：

- `inspect_asset.capabilities.supported_patch_roots = [/defaults, /variables, /animation/groups, /animation/asset_overrides, /graphs]`
- 基线 `group_count = 2`
- 根级 `dry_run=true` 时，`AnimBlueprint patch dry-run planned 1 change(s).`
- `preview_diff.changes[0].path = /animation/groups/UA_Layer2SmokeGroup_20260325`
- `preview_diff.changes[0].layer_id = layer_2`
- add 成功生成 `audit_id = a4d15bce-41b3-5f66-34b7-8d8d1806571b`
- add 后再次导出结果：`group_count = 3`，且 `UA_Layer2SmokeGroup_20260325.color = (1.0, 0.25, 0.25, 1.0)`
- replace 成功生成 `audit_id = 93ab94d0-4485-32df-4406-f282d39b587e`
- replace 后再次导出结果：`UA_Layer2SmokeGroup_20260325.color = (0.2, 0.85, 0.35, 1.0)`
- remove 成功生成 `audit_id = 78ad0c21-4fb8-77da-7fff-27a014fa9f4e`
- remove 后再次导出结果：`group_count = 2`
- `get_audit(include_snapshots=true)` 对 add 与 remove 两条审计都返回 `active_changed_layers = [layer_2]`
- add 审计快照里 `before_has_group = false`，`after_has_group = true`
- remove 审计快照里 `before_has_group = true`，`after_has_group = false`
- `revert_audit(audit_id = 78ad0c21-4fb8-77da-7fff-27a014fa9f4e)` 成功生成 `1f76d907-42fa-3f75-c16d-9f8ba6b52e3e`
- 回滚删除后再次导出结果：该 group 恢复，颜色保持为 replace 后的 `(0.2, 0.85, 0.35, 1.0)`
- `revert_audit(audit_id = 93ab94d0-4485-32df-4406-f282d39b587e)` 成功生成 `551dc8db-4f70-d786-ef5e-cf8d8940ac55`
- 回滚 replace 后再次导出结果：该 group 颜色恢复为 add 之后的 `(1.0, 0.25, 0.25, 1.0)`
- `revert_audit(audit_id = a4d15bce-41b3-5f66-34b7-8d8d1806571b)` 成功生成 `da250e9a-4c05-2b1b-2244-88ab8f46e671`
- 最终再次导出结果：`group_count = 2`，烟测 group 已完全清理
- 对 `/animation/asset_overrides/11111111-2222-3333-4444-555555555555` 的根级 `dry_run=true` 返回 `planned_change_count = 1`
- `asset_overrides` 的 `preview_diff.changes[0].layer_id = layer_2`
- `asset_overrides` 的 `preview_diff.changes[0].matching_pattern = /animation/asset_overrides/<entry>`

补测保留说明：

- 当前项目内现有 4 个 `AnimBlueprint` 的 `animation.asset_overrides` 都为空
- `AnimParentNodeAssetOverride` 的 live 语义依赖“子 AnimBlueprint 继承父蓝图中的资产播放节点”这一合法样本
- 在缺少这种真实继承样本的前提下，直接正式写一个 override 只能证明容器可写，不能证明运行语义正确，因此本轮只记录“代码接入 + `dry_run` 路由验证通过”，正式 live 烟测保留到后续补样本后完成

结论：

- `AnimBlueprint` 已不只是图结构可写，`animation.groups` 也已经进入 Layer 2 可执行闭环
- `/animation/groups/<group>` 已具备 `dry_run -> add -> replace -> remove -> 审计 -> 回滚恢复 -> 回滚清理` 的完整链路
- `/animation/asset_overrides/<entry>` 已完成三层模型接线、路由激活与 `dry_run` 预览验证；当前唯一剩余缺口是项目内缺少合法 live 样本

### 5.29 `export_asset_json + apply_patch + get_audit + revert_audit`：角色蓝图 `use_controller_rotation_yaw` 写回验证

测试时间：

- `2026-03-23 19:40 +08:00`

测试资产：

- `/Game/ThirdPerson/Blueprints/BP_ThirdPersonCharacter`

测试写入路径：

- `/defaults/use_controller_rotation_yaw`

测试方式：

- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 先导出当前角色蓝图，确认 `defaults.use_controller_rotation_yaw = false`
- 通过 `apply_patch(dry_run=true)` 预览把它改为 `true`
- 正式执行 `apply_patch`
- 用 `get_audit(include_snapshots=true)` 读取审计快照
- 再用 `revert_audit` 按审计回滚
- 最后再次导出确认值恢复为 `false`

关键结果：

- `before_value = false`
- `dry_run.success = true`
- `dry_run.preview_diff.changes[0].before = false`
- `dry_run.preview_diff.changes[0].after = true`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 9f6d259f-4dac-bf47-e851-29be02429a64`
- `get_audit.items[0].before_snapshot.defaults.use_controller_rotation_yaw = false`
- `get_audit.items[0].after_snapshot.defaults.use_controller_rotation_yaw = true`
- 正式写回后的再次导出结果：`after_apply_value = true`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 6cdb7db4-4127-c0df-d87e-53bf2b92b771`
- 回滚后的再次导出结果：`after_revert_value = false`

结论：

- 普通角色蓝图的控制器旋转开关已进入正式可写范围
- 智能体现在可以基于命令行把 `Use Controller Rotation Yaw` 从关闭改为开启，并保留审计与回滚链路

### 5.30 `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`NiagaraSystem` Layer 1 写回验证

测试时间：

- `2026-03-25 02:52:10 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke`

测试准备：

- 先通过后台命令 `UnrealAssistant.CreateNiagaraSystemSmoke` 创建或刷新烟测资产
- `NiagaraSystem` 烟测资产创建方式已从非法裸建改为复制合法模板系统 `/Niagara/DefaultAssets/DefaultSystem.DefaultSystem`

测试写入路径：

- `/defaults/determinism`
- `/defaults/random_seed`
- `/defaults/warmup_time`
- `/defaults/warmup_tick_delta`
- `/defaults/has_fixed_tick_delta`
- `/defaults/fixed_tick_delta_time`
- `/fixed_bounds/enabled`
- `/fixed_bounds/box/min/x`
- `/fixed_bounds/box/min/y`
- `/fixed_bounds/box/min/z`
- `/fixed_bounds/box/max/x`
- `/fixed_bounds/box/max/y`
- `/fixed_bounds/box/max/z`

测试方式：

- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 先执行 `inspect_asset`，确认 `asset_type = NiagaraSystem`、`supported_patch_roots = [/defaults, /fixed_bounds]`
- 再执行 `export_asset_json`，记录初始 warmup 与 fixed bounds 值
- 对上述 13 条 Layer 1 路由执行 `apply_patch(dry_run=true)`
- 正式执行 `apply_patch`
- 用 `get_audit(include_snapshots=true)` 读取审计快照
- 再用 `revert_audit` 按审计回滚
- 最后再次导出确认所有值恢复

关键结果：

- `inspect_asset.success = true`
- `inspect_asset.result.three_layer_model.status = active`
- `inspect_asset.result.supported_patch_roots = [/defaults, /fixed_bounds]`
- 初始导出结果：`determinism = false`、`random_seed = 7`、`warmup_time = 2.5`、`warmup_tick_delta = 0.1`、`fixed_bounds.enabled = 0`
- `dry_run.success = true`
- `dry_run.result.planned_change_count = 13`
- dry-run 后再次导出结果未变化
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 4970b311-4910-f60c-58c9-019028b80049`
- 正式写回后的再次导出结果：`determinism = true`、`random_seed = 99`、`warmup_time = 3.0`、`warmup_tick_delta = 0.2`、`fixed_bounds.enabled = 1`
- `get_audit.success = true`
- `get_audit.result.items[0].before_snapshot.defaults.warmup_time = 2.5`
- `get_audit.result.items[0].after_snapshot.defaults.warmup_time = 3.0`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = d5384b25-432e-a04f-cc64-2da1b65f2ce4`
- 回滚后的再次导出结果：`determinism = false`、`random_seed = 7`、`warmup_time = 2.5`、`warmup_tick_delta = 0.1`、`fixed_bounds.enabled = 0`

结论：

- `NiagaraSystem` 已完成 Layer 1 最小写能力闭环
- 当前 `/defaults` 与 `/fixed_bounds` 下的 13 条安全路由已经具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- 本轮同时验证了两个关键兼容点：`fixed_bounds.enabled` 回滚时兼容审计快照里的 `0/1` 布尔值，`warmup_tick_delta -> warmup_time` 的写入顺序可以避免 warmup 时间在回滚时被错误量化

### 5.31 `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`NiagaraEmitter` Layer 1 写回验证

测试时间：

- `2026-03-25 03:25:09 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/NE_UnrealAssistantSmoke`

测试准备：

- 先通过后台命令 `UnrealAssistant.CreateNiagaraEmitterSmoke` 创建或刷新烟测资产
- `NiagaraEmitter` 烟测资产创建方式已固定为复制合法模板发射器 `/Niagara/DefaultAssets/Templates/Emitters/SimpleSpriteBurst.SimpleSpriteBurst`

测试写入路径：

- `/defaults/local_space`
- `/defaults/determinism`
- `/defaults/random_seed`
- `/defaults/calculate_bounds_mode`
- `/defaults/requires_persistent_ids`
- `/defaults/allocation_mode`
- `/defaults/pre_allocation_count`
- `/fixed_bounds/box/min/x`
- `/fixed_bounds/box/min/y`
- `/fixed_bounds/box/min/z`
- `/fixed_bounds/box/max/x`
- `/fixed_bounds/box/max/y`
- `/fixed_bounds/box/max/z`

测试方式：

- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 先执行 `inspect_asset`，确认 `asset_type = NiagaraEmitter`、`supported_patch_roots = [/defaults, /fixed_bounds]`
- 再执行 `export_asset_json`，记录初始 defaults 与 fixed bounds 值
- 对上述 13 条 Layer 1 路由执行 `apply_patch(dry_run=true)`
- 正式执行 `apply_patch`
- 用 `get_audit(include_snapshots=true)` 读取审计快照
- 再用 `revert_audit` 按审计回滚
- 最后再次导出确认所有值恢复

关键结果：

- `inspect_asset.success = true`
- `inspect_asset.result.three_layer_model.status = active`
- `inspect_asset.result.supported_patch_roots = [/defaults, /fixed_bounds]`
- 初始导出结果：`local_space = false`、`determinism = false`、`random_seed = 7`、`calculate_bounds_mode = Dynamic`、`requires_persistent_ids = 0`、`allocation_mode = AutomaticEstimate`、`pre_allocation_count = 0`
- 初始导出结果：`fixed_bounds.min = (-10, -20, -30)`、`fixed_bounds.max = (40, 50, 60)`
- `dry_run.success = true`
- `dry_run.result.planned_change_count = 13`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 4b215255-498b-29fd-002c-988fc1df8de0`
- 正式写回后的再次导出结果：`local_space = true`、`determinism = true`、`random_seed = 99`、`calculate_bounds_mode = Fixed`、`requires_persistent_ids = 1`、`allocation_mode = ManualEstimate`、`pre_allocation_count = 128`
- 正式写回后的再次导出结果：`fixed_bounds.min = (-15, -25, -35)`、`fixed_bounds.max = (45, 55, 65)`
- `get_audit.success = true`
- `get_audit.result.items[0].before_snapshot.defaults.local_space = false`
- `get_audit.result.items[0].after_snapshot.defaults.local_space = true`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 959826e9-45e4-d5d1-eafd-89b4e8e8be5c`
- 回滚后的再次导出结果与初始基线完全一致

结论：

- `NiagaraEmitter` 已完成 Layer 1 最小写能力闭环
- 当前 `/defaults` 与 `/fixed_bounds` 下的 13 条安全路由已经具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- 本轮同时验证了 `fixed_bounds` 预览快照已和真实 live 写入完全对齐，不再出现 preview 只改 defaults、live 才改 bounds 的错位

### 5.32 `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`Material` Layer 1 写回验证

测试时间：

- `2026-03-25 11:48:13 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke`

测试准备：

- 先通过后台命令 `UnrealAssistant.CreateMaterialSmoke` 创建或刷新烟测资产
- `Material` 烟测资产创建方式已固定为优先复制 `/Game/LevelPrototyping/Materials/M_PrototypeGrid.M_PrototypeGrid`
- 若项目模板材质缺失，则自动回退复制 `/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial`

测试写入路径：

- `/defaults/two_sided`
- `/usage/used_with_nanite`
- `/graph/root_inputs/metallic/constant`
- `/graph/expressions/0/properties/DefaultValue`

测试方式：

- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 先执行 `inspect_asset`，确认 `asset_type = Material`、`supported_patch_roots = [/defaults, /usage, /graph]`
- 再执行 `export_asset_json`，记录初始 defaults、usage、root_inputs 与 expressions 值
- 对上述 4 条 Layer 1 路由执行 `apply_patch(dry_run=true)`
- 正式执行 `apply_patch`
- 用 `get_audit(include_snapshots=true)` 读取审计快照
- 再用 `revert_audit` 按审计回滚
- 最后再次导出确认所有值恢复

关键结果：

- `inspect_asset.success = true`
- `inspect_asset.result.three_layer_model.status = active`
- `inspect_asset.result.supported_patch_roots = [/defaults, /usage, /graph]`
- 初始导出结果：`defaults.two_sided = false`
- 初始导出结果：`usage.used_with_nanite = 0`
- 初始导出结果：`graph.root_inputs[metallic].constant = 0.15`
- 初始导出结果：`graph.expressions[0].id = 082ecb9d-4641-f7a3-5f7d-8da5c048af20`
- 初始导出结果：`graph.expressions[0].properties.DefaultValue = 5`
- `dry_run.success = true`
- `dry_run.result.planned_change_count = 4`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = a83ece92-4e2e-a47e-c045-b4abe930d618`
- 正式写回后的再次导出结果：`defaults.two_sided = true`
- 正式写回后的再次导出结果：`usage.used_with_nanite = 1`
- 正式写回后的再次导出结果：`graph.root_inputs[metallic].constant = 0.35`
- 正式写回后的再次导出结果：`graph.expressions[0].properties.DefaultValue = 6`
- `get_audit.success = true`
- `get_audit.result.items[0].before_snapshot.defaults.two_sided = false`
- `get_audit.result.items[0].after_snapshot.defaults.two_sided = true`
- `revert_audit.success = true`
- 回滚后的再次导出结果：`defaults.two_sided = false`
- 回滚后的再次导出结果：`usage.used_with_nanite = 0`
- 回滚后的再次导出结果：`graph.root_inputs[metallic].constant = 0.15`
- 回滚后的再次导出结果：`graph.expressions[0].properties.DefaultValue = 5`

结论：

- `Material` 已完成 Layer 1 最小写能力闭环
- 当前 `/defaults`、`/usage` 与 `/graph` 下的安全属性路由已经具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- 本轮同时验证了材质表达式 `properties` 导出块、writer、审计快照与回滚链已经完全对齐，不再是“读能力能看见、写能力却没有稳定寻址”的半接通状态

### 5.33 `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`MaterialFunction` Layer 1 写回验证

测试时间：

- `2026-03-25 04:55:21 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke`

测试准备：

- 先通过后台命令 `UnrealAssistant.CreateMaterialFunctionSmoke` 创建或刷新烟测资产
- `MaterialFunction` 烟测资产创建方式已固定为优先复制 `/Engine/Functions/Engine_MaterialFunctions02/Utility/MakeFloat2.MakeFloat2`
- 若首选模板缺失，则自动回退复制 `/Engine/Functions/Engine_MaterialFunctions01/Vectors/MF_RotateVector_90.MF_RotateVector_90`
- 本轮同时确认：`apply_patch` 的 `dry_run` 必须是请求根级字段，不是 `payload` 内字段

测试写入路径：

- `/defaults/description`
- `/interface/inputs/e0ef11b5-4025-ea0d-e4c1-6088885b1ea0/properties/SortPriority`
- `/interface/outputs/d1a2d5d4-4b45-28b9-818f-86bef60ff809/properties/Description`
- `/graph/expressions/0a0de39e-4f3d-d85c-419e-8a9a24880f16/properties/Desc`

测试方式：

- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended`
- 先执行 `inspect_asset`，确认 `asset_type = MaterialFunction`、`supported_patch_roots = [/defaults, /interface, /graph]`
- 再执行 `export_asset_json`，记录初始 defaults、interface 与 graph 值
- 对上述 4 条 Layer 1 路由执行根级 `dry_run=true` 的 `apply_patch`
- 再次导出确认 dry-run 不会污染真实资产
- 正式执行 `apply_patch`
- 用 `get_audit(include_snapshots=true)` 读取审计快照
- 再用 `revert_audit` 按审计回滚
- 最后再次导出确认所有值恢复

关键结果：

- `inspect_asset.success = true`
- `inspect_asset.result.three_layer_model.status = active`
- `inspect_asset.result.supported_patch_roots = [/defaults, /interface, /graph]`
- 初始导出结果：`defaults.description = UnrealAssistant smoke baseline`
- 初始导出结果：输入 `X` 的 `expression_id = e0ef11b5-4025-ea0d-e4c1-6088885b1ea0`
- 初始导出结果：输入 `X.properties.SortPriority = 10`
- 初始导出结果：输出 `Result.properties.Description = SmokeOutput`
- 初始导出结果：表达式 `0a0de39e-4f3d-d85c-419e-8a9a24880f16.properties.Desc = ""`
- `dry_run.success = true`
- `dry_run.result.dry_run = true`
- `dry_run.result.planned_change_count = 2`
- dry-run 后再次导出结果与初始基线一致，确认不会污染真实资产
- `apply_patch.success = true`
- `apply_patch.result.audit_id = ebad8626-4980-8544-6ba7-4bad343965dc`
- 正式写回后的再次导出结果：`defaults.description = UA MaterialFunction Layer1 Live`
- 正式写回后的再次导出结果：输入 `X.properties.SortPriority = 17`
- 正式写回后的再次导出结果：输出 `Result.properties.Description = SmokeOutputLive`
- 正式写回后的再次导出结果：表达式 `AppendVector.properties.Desc = SmokeGraphLive`
- `get_audit.success = true`
- `get_audit.result.items[0].before_snapshot.defaults.description = UnrealAssistant smoke baseline`
- `get_audit.result.items[0].after_snapshot.defaults.description = UA MaterialFunction Layer1 Live`
- `get_audit.result.items[0].diff.changes` 同时记录了 `/defaults`、`/interface/inputs`、`/interface/outputs` 与 `/graph/expressions` 四条 Layer 1 路由
- `revert_audit.success = true`
- 回滚后的再次导出结果：`defaults.description = UnrealAssistant smoke baseline`
- 回滚后的再次导出结果：输入 `X.properties.SortPriority = 10`
- 回滚后的再次导出结果：输出 `Result.properties.Description = SmokeOutput`
- 回滚后的再次导出结果：表达式 `AppendVector.properties.Desc = ""`

结论：

- `MaterialFunction` 已完成 Layer 1 最小写能力闭环
- 当前 `/defaults`、`/interface` 与 `/graph` 下的安全属性路由已经具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- 本轮同时验证了接口节点和普通表达式节点的 `properties` 导出块、writer、审计快照与回滚链已经完全对齐，不再是“读能力能看见、写能力却无法稳定寻址”的半接通状态

### 5.34 `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`BehaviorTree` Layer 2 结构写能力验证

测试时间：

- `2026-03-25 15:09 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/BT_UnrealAssistantSmokeNode`

测试写入路径：

- `/root_decorators`
- `/root_decorator_logic`
- `/tree`

测试方式：

- 先执行 `export_asset_json`，确认基线为 `1 root decorator / 0 root decorator logic / 1 tree child`
- 用顶层 `dry_run=true` 执行一次三路组合 patch，验证 `/root_decorators`、`/root_decorator_logic`、`/tree` 都被识别为 `layer_2`
- 正式执行 `apply_patch`
- 再次 `export_asset_json`，确认 root decorator、logic 和 child 数量都按目标结构变化
- 用 `get_audit(include_snapshots=true)` 读取审计快照和 diff
- 最后用 `revert_audit` 按审计回滚，并再次导出确认恢复基线

关键结果：

- 基线导出结果：`root_decorator_count = 1`
- 基线导出结果：`root_decorator_logic_count = 0`
- 基线导出结果：`tree.root_node.child_count = 1`
- `dry_run.success = true`
- `dry_run.result.dry_run = true`
- `dry_run.result.planned_change_count = 3`
- `dry_run.result.layer_summary.active_changed_layers = [layer_2]`
- `dry_run.result.preview_diff.changes` 三条路径都标记为 `layer_2`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 97831f41-4501-0fd5-5739-8cba0c9f0767`
- `apply_patch.result.save_result.reason = BehaviorTree auto-save is disabled in settings.`
- 正式写回后的再次导出结果：`root_decorator_count = 2`
- 正式写回后的再次导出结果：`root_decorator_logic_count = 3`
- 正式写回后的再次导出结果：`tree.root_node.child_count = 2`
- 正式写回后的再次导出结果：`root_decorators[*].properties.NodeName = [UA_L2_RootCooldownA, UA_L2_RootCooldownB]`
- 正式写回后的再次导出结果：`tree.root_node.children[*].node.properties.NodeName = [UA_L2_WaitTaskA, UA_L2_WaitTaskB]`
- 正式写回后的再次导出结果：`tree.root_node.children[*].node.properties.WaitTime = [0.25, 1.5]`
- `get_audit.success = true`
- `get_audit.result.items[0].diff.count = 3`
- `get_audit.result.items[0].diff.changes` 三条路径都记录为 `/root_decorators`、`/root_decorator_logic`、`/tree`
- `get_audit.result.items[0].diff.changes[*].layer_id = layer_2`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].before_snapshot.defaults.root_decorator_count = 1`
- `get_audit.result.items[0].after_snapshot.defaults.root_decorator_count = 2`
- `get_audit.result.items[0].before_snapshot.tree.root_node.child_count = 1`
- `get_audit.result.items[0].after_snapshot.tree.root_node.child_count = 2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 95896bcf-47b0-5cf4-f507-9f83a0a210cc`
- `revert_audit.result.source_audit_id = 97831f41-4501-0fd5-5739-8cba0c9f0767`
- 回滚后的再次导出结果：`root_decorator_count = 1`
- 回滚后的再次导出结果：`root_decorator_logic_count = 0`
- 回滚后的再次导出结果：`tree.root_node.child_count = 1`

结论：

- `BehaviorTree` 已完成 Layer 2 结构写能力闭环
- 当前 `/root_decorators`、`/root_decorator_logic`、`/tree` 三条结构根路由已经具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- 本轮同时修正了一个三层模型路由错位点：`/tree` 现在不会再被 `Layer 1` 的 `/tree/root_node/.../properties/<field>` 模式误判，结构审计与回滚都稳定只归属 `layer_2`

### 5.35 `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`StateTree` Layer 2 exact `/global_tasks` 写能力验证

测试时间：

- `2026-03-25 19:02:41 +08:00`

测试资产：

- `/Game/Variant_Combat/Blueprints/AI/ST_CombatEnemy`

测试写入路径：

- `/global_tasks`

补充拒绝验证路径：

- `/bindings`

测试方式：

- 先执行 `inspect_asset`，确认 `three_layer_model.layers[1].status = partial`，且 `active_route_patterns = [/evaluators, /global_tasks]`
- 再执行 `export_asset_json`，确认基线 `global_task_count = 1`、`evaluator_count = 0`、`binding_count = 22`
- 用顶层 `dry_run=true` 对 exact `/global_tasks` 执行一次整数组 `replace`，在现有第一个 global task 基础上复制出一条新增任务，确认该根路由被识别为 `layer_2`
- 正式执行 `apply_patch`，再导出一次确认 `global_task_count` 从 `1` 变成 `2`
- 用 `get_audit(include_snapshots=true)` 读取审计快照、diff 与 `layer_summary`
- 最后执行 `revert_audit`，再次导出确认 `global_task_count` 回到 `1`
- 额外对 exact `/bindings` 执行一次根级 `dry_run=true` 的 `replace`，确认当前返回 declared-only / not executable yet，而不是误判为可执行结构路由

关键结果：

- `inspect_asset.supported_patch_roots = [/parameters, /evaluators, /global_tasks, /states]`
- `inspect_asset.three_layer_model.layers[layer_2].status = partial`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/evaluators, /global_tasks]`
- 基线导出结果：`global_task_count = 1`
- 基线导出结果：`evaluator_count = 0`
- 基线导出结果：`binding_count = 22`
- `dry_run.success = true`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.layer_summary.active_changed_layers = [layer_2]`
- `dry_run.result.preview_diff.changes[0].path = /global_tasks`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = c29a0e94-4c43-a66d-b23d-5680b2f58aee`
- 正式写回后的再次导出结果：`global_task_count = 2`
- `get_audit.success = true`
- `get_audit.result.items[0].diff.count = 1`
- `get_audit.result.items[0].diff.changes[0].path = /global_tasks`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].before_snapshot.defaults.global_task_count = 1`
- `get_audit.result.items[0].after_snapshot.defaults.global_task_count = 2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = b93de6b5-43e8-37c8-0f85-2887de46a54f`
- 回滚后的再次导出结果：`global_task_count = 1`
- 对 exact `/bindings` 的根级 `dry_run=true` 返回 `success = false`
- `/bindings` 返回 `code = LAYER_NOT_EXECUTABLE`
- `/bindings` 返回 `message = Path '/bindings' belongs to Structural Topology Layer (layer_2) on StateTree, but that route is declared only and not executable yet.`

补测保留说明：

- 当前项目内已抽样的两个真实 `StateTree` 资产 `evaluators` 都为空，当前会话下 `ST_CombatEnemy.evaluator_count = 0`
- 当前 schema 虽然允许 evaluator，但项目里没有可复用的非空 evaluator live 样本，无法在不裸造新结构的前提下验证 exact `/evaluators` 的真实运行语义
- 按本轮约束，不用“裸建最小 evaluator”来硬凑烟测，因此 exact `/evaluators` 目前只记录“代码接入 + 路由激活”，待拿到合法 evaluator 样本后再补正式 live 烟测

结论：

- `StateTree` 已不再是纯 declaration-only；Layer 2 已进入 `partial`
- exact `/global_tasks` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- exact `/bindings` 当前会稳定返回 declared-only / not executable yet；exact `/states` 仍同属未开放结构根
- exact `/evaluators` 已在三层模型中激活，但本轮仍保留 live 烟测缺口，原因是当前项目没有合法 evaluator 样本

### 5.35A `build + inspect_asset + export_asset_json`：`StateTree` exact `/bindings` 源码接入后的 live 验证阻塞记录

测试时间：

- `2026-03-25 20:00:46 +08:00`

测试资产：

- `/Game/Variant_Combat/Blueprints/AI/ST_CombatEnemy`

测试目的：

- 确认源码侧新增的 root `parameters.id` 导出与 exact `/bindings` 结构 writer 是否已经进入当前 editor_http 会话
- 如果尚未进入当前会话，就把真实阻塞点记录下来，不伪造 smoke 结果

执行步骤：

- 确认源码已新增 exact `/bindings` 结构 writer，并把 StateTree 根参数导出补齐到 `EditorData->GetRootParametersGuid()`
- 使用 `Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -ForceHotReload '-ModuleWithSuffix=UnrealAssistant,1001'` 生成 hot-reload DLL
- 读取 `Plugins/UnrealAssistant/Binaries/Win64/UnrealEditor.modules`，确认 `UnrealAssistant -> UnrealEditor-UnrealAssistant-1001.dll`
- 检查运行中 `UnrealEditor.exe` 实际加载的插件模块名
- 对 `ST_CombatEnemy` 执行 `inspect_asset`
- 对同资产执行 `export_asset_json(export_mode=bridge_full)`，精确读取顶层 `parameters.id`

关键结果：

- hot-reload 构建产物已生成：`UnrealEditor.modules.Modules.UnrealAssistant = UnrealEditor-UnrealAssistant-1001.dll`
- 运行中编辑器实际加载模块仍是：`UnrealEditor-UnrealAssistant.dll`
- `inspect_asset.supported_patch_roots = [/parameters, /evaluators, /global_tasks, /states]`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/evaluators, /global_tasks]`
- `export_asset_json.parameters.id = null`
- 当前 editor_http 会话尚未反映源码侧的 exact `/bindings` 与 root `parameters.id` 变更

阻塞说明：

- 当前仓库存在未提交的项目内容资产改动，本轮为了避免误伤这些脏资产，没有强制关闭或重启 `UnrealEditor.exe`
- 插件当前没有现成的 HTTP 路由或控制台桥接来强制重载 `UnrealAssistant` 模块
- 因此 exact `/bindings` 的 live `dry_run -> apply_patch -> get_audit -> revert_audit` 烟测本轮延期，不在文档里记为通过

结论：

- `StateTree` exact `/bindings` 已在源码侧接线，StateTree 根 `parameters.id` 导出缺口也已补齐
- 当前阻塞不在 writer 逻辑，而在运行中的 editor_http 会话仍使用旧 DLL
- 该阻塞已在 `2026-03-26` 通过关闭无头编辑器并重启会话解除；后续 exact `/bindings`、exact `/states` 已完成 live 闭环，当前执行位置也已继续推进到 `ControlRigBlueprint` 并完成其 Layer 2 contract 收口

### 5.35B `build`：`StateTree` exact `/states` 源码接入后的编译校验与 live 烟测保留

测试时间：

- `2026-03-25 20:56:44 +08:00`

测试资产：

- `/Game/Variant_Combat/Blueprints/AI/ST_CombatEnemy`

测试目的：

- 确认 exact `/states` 递归 structure writer、transition/state link 还原和结构后校验已经进入可编译状态
- 如果当前会话无法安全加载新模块，就把阻塞点明确记录下来，不伪造 live smoke 结果

执行步骤：

- 在源码侧接入 exact `/states` 的 recursive canonicalize/apply，并补上 `ValidateStateTree` 与 binding cleanup 收尾
- 运行 `Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -FromMsBuild`
- 读取 `Plugins/UnrealAssistant/Intermediate/Build/Win64/x64/UnrealEditor/Development/UnrealAssistant/UnrealAssistantStateTreeWriter.cpp.obj` 时间戳，确认 `StateTreeWriter` 已重新编译
- 记录链接阶段对 `UnrealEditor-UnrealAssistant.dll` 的文件锁错误

关键结果：

- 构建日志已执行 `Compile [x64] UnrealAssistantStateTreeWriter.cpp`
- `UnrealAssistantStateTreeWriter.cpp.obj.LastWriteTime = 2026/03/25 20:56:44`
- 链接阶段失败：`LNK1104`，无法打开 `Plugins/UnrealAssistant/Binaries/Win64/UnrealEditor-UnrealAssistant.dll`
- 锁定该 DLL 的进程仍是运行中的 `F:\ue5\UE_5.6\Engine\Binaries\Win64\UnrealEditor.exe`

阻塞说明：

- 当前编辑器会话仍持有旧插件模块，没有安全的远程 reload 入口
- 当前仓库存在未提交的项目内容资产改动，本轮没有强制关闭或重启编辑器
- 因此 exact `/states` 的 live `dry_run -> apply_patch -> get_audit -> revert_audit` 烟测继续保留，不在文档里记为通过

结论：

- `StateTree` exact `/states` 已完成源码侧结构 writer 接入，并通过对象级编译校验
- 当前缺口不在 C++ 语法或 writer 路由接线，而在运行中的 editor 会话无法安全替换插件 DLL
- 在获得安全的编辑器重载/重启窗口前，`StateTree /bindings` 与 `StateTree /states` 的 live 烟测一并延期

### 5.35C `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`StateTree` Layer 2 exact `/bindings` 写能力验证

测试时间：

- `2026-03-25 21:37:36 +08:00`

测试资产：

- `/Game/Variant_Combat/Blueprints/AI/ST_CombatEnemy`

测试写入路径：

- `/bindings`

测试方式：

- 先执行 `inspect_asset`，确认新的 editor_http 会话已经加载到最新插件代码，且 `supported_patch_roots = [/parameters, /evaluators, /global_tasks, /bindings, /states]`
- 再执行 `export_asset_json`，确认基线 `binding_count = 22`
- 选取最后一条只服务于调试文本任务 `ReferenceActor` 的 binding（`index = 21`，`target_struct = 0e0c6dc6-445b-2318-8734-6c9bb6e74689`，`target_path = ReferenceActor`），用顶层 `dry_run=true` 对 exact `/bindings` 执行一次整数组 `replace`
- 正式执行 `apply_patch`，再次导出确认 `binding_count` 从 `22` 变成 `21`
- 用 `get_audit(include_snapshots=true)` 读取审计快照、diff 与 `layer_summary`
- 最后执行 `revert_audit`，再次导出确认 `binding_count` 回到 `22`

关键结果：

- `inspect_asset.supported_patch_roots = [/parameters, /evaluators, /global_tasks, /bindings, /states]`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/evaluators, /global_tasks, /bindings, /states]`
- 基线导出结果：`binding_count = 22`
- `dry_run.success = true`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.layer_summary.active_changed_layers = [layer_2]`
- `dry_run.result.preview_diff.changes[0].path = /bindings`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 9ebd0e6c-48c3-1797-10ba-b78fcf4a5540`
- 正式写回后的再次导出结果：`binding_count = 21`
- `get_audit.success = true`
- `get_audit.result.items[0].status = success`
- `get_audit.result.items[0].diff.changes[0].path = /bindings`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `revert_audit.success = true`
- 回滚后的再次导出结果：`binding_count = 22`

结论：

- exact `/bindings` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- `StateTree` Layer 2 当前剩余的 live 缺口只剩 exact `/evaluators`，原因仍是项目内缺少合法非空 evaluator 样本

### 5.35D `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：修正 exact `/states` 归层误判并验证 `StateTree` Layer 2 exact `/states` 写能力

测试时间：

- `2026-03-26 00:36:03 +08:00`

测试资产：

- `/Game/Variant_Combat/Blueprints/AI/ST_CombatEnemy`

测试写入路径：

- `/states`

测试目的：

- 修正 exact `/states` 在三层审计里被误记为 `layer_1` 的归层问题
- 在修复后完成 exact `/states` 的真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 烟测闭环

执行步骤：

- 在 `UnrealAssistantPatchLayering.cpp` 中修正 `...` 通配符匹配逻辑，不再让 exact `/states` 这类短根路径误命中 `/states/...` 的 Layer 1 模式
- 关闭后台 `UnrealEditor.exe`，重新运行 `Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -FromMsBuild`
- 再以后台模式重启 Unreal Editor，确认 HTTP 服务重新加载到新 DLL
- 先尝试用 exact `/states` 交换 `Root/Launched` 下两个子状态顺序，确认 `dry_run` 与审计 diff 已经稳定归到 `layer_2`；随后编译器真实报出 `State 'Wait For Landing': Failed to resolve transition, there's no selectable next state.`，说明 exact `/states` 已进入真实结构语义校验
- 为了完成 compile-safe 的正式烟测，最终对 exact `/states` 执行一次整棵状态树 `replace`，只把 `Root/Default.description` 改成 `UA_StateTreeStatesSmoke_20260326`
- 注意：在 Windows PowerShell 5.1 下，这类包含中文节点名/描述的整树 `/states` 请求体需要按 UTF-8 bytes 发送；直接把大字符串 body 交给 `Invoke-RestMethod` 会触发插件端 `Request body is not valid JSON`
- 正式执行 `apply_patch`，再导出一次确认 `Root/Default.description` 已变更
- 用 `get_audit(include_snapshots=true)` 读取审计快照、diff 与 `layer_summary`
- 最后执行 `revert_audit`，再次导出确认 `Root/Default.description` 已恢复为空字符串

关键结果：

- 重编后的 `dry_run.success = true`
- `dry_run.result.layer_summary.active_changed_layers = [layer_2]`
- `dry_run.result.preview_diff.changes[0].path = /states`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `dry_run.result.preview_diff.changes[0].matching_pattern = /states`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = b61f9132-4c8a-4059-2874-e8948ffaca92`
- `apply_patch.result.compile_result.success = true`
- `apply_patch.result.compile_result.reason = StateTree compiled successfully.`
- 正式写回后的再次导出结果：`Root/Default.description = UA_StateTreeStatesSmoke_20260326`
- `get_audit.success = true`
- `get_audit.result.items[0].status = success`
- `get_audit.result.items[0].diff.changes[0].path = /states`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `get_audit.result.items[0].diff.changes[0].matching_pattern = /states`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `revert_audit.success = true`
- 回滚后的再次导出结果：`Root/Default.description = ""`

结论：

- exact `/states` 已具备 `dry_run -> 正式写入 -> 编译 -> 审计 -> 回滚 -> 导出复查` 的完整链路
- `UnrealAssistantPatchLayering.cpp` 中的 `...` 通配符已修正，不会再把 exact `/states` 错记到 `layer_1`
- `StateTree` 当前唯一保留项仍是 exact `/evaluators` 的 live 补测，阻塞原因保持不变：项目内没有合法非空 evaluator 样本

### 5.35E `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`ControlRigBlueprint` Layer 2 exact `/hierarchy/elements` 写能力验证，并记录 exact `/modules/references` live 补测保留

测试时间：

- `2026-03-26 01:40:35 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/CR_UnrealAssistantSmoke`

补充抽样：

- `/Game/Characters/Mannequins/Rigs/CR_Mannequin_Body`
- `/Game/Characters/Mannequins/Rigs/CR_Mannequin_FootIK`
- `/Game/Characters/Mannequins/Rigs/CR_Mannequin_Procedural`

测试写入路径：

- exact `/hierarchy/elements`

补充验证路径：

- exact `/modules/references`

测试目的：

- 完成 `ControlRigBlueprint` Layer 2 contract 的正式收口，并验证 exact `/hierarchy/elements` 的真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环
- 记录 exact `/modules/references` 在当前项目中的真实 live 阻塞条件，避免把“代码已接入”误记成“烟测已通过”
- 把 `graphs/model_graphs` 从正式 patch contract 中回收为导出只读摘要，避免在当前导出粒度下承诺不可安全写回的 RigVM 图拓扑

执行步骤：

- 先修正 `ControlRigBlueprint` Layer 2 writer 的 hierarchy reorder 逻辑，避免 `URigHierarchyController::ReorderElement` 在“已在目标位置”时返回 `false` 被误判为失败
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateControlRigSmoke"`
- 对 `/Game/UnrealAssistantSmoke/CR_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots` / `declared_patch_roots` 已同步对齐到 `[/defaults, /variables, /hierarchy/elements, /modules/references]`
- 对 exact `/hierarchy/elements` 执行整棵 hierarchy `replace`，仅新增 `Curve(UA_Layer2HierarchySmoke_20260326)`，并把其 `curve_value` 设为 `0.375`
- 在正式 `apply_patch` 后再次导出，确认 smoke curve 已真实进入 hierarchy，随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要与前后快照
- 最后执行 `revert_audit`，再次导出确认 smoke curve 已被移除，hierarchy element 总数恢复基线
- 再对 exact `/modules/references` 发起 `dry_run`，尝试把 `module_path = AddControl` 的引用类改到 `/ControlRigModules/Modules56/AddControl.AddControl_C`
- 扫描当前项目内所有 `/Game` `ControlRigBlueprint` 样本，确认它们都属于 `IndependentRig`，没有任何一个可暴露 `ModularRigController`

关键结果：

- `build.success = true`
- `inspect_asset.supported_patch_roots = [/defaults, /variables, /hierarchy/elements, /modules/references]`
- `inspect_asset.declared_patch_roots = [/defaults, /variables, /hierarchy/elements, /modules/references]`
- `inspect_asset.three_layer_model.layer_2.status = active`
- exact `/hierarchy/elements` 的 `dry_run.success = true`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 54d37aaf-4c42-9b04-ed9e-c7b835aa0773`
- 正式写回后的再次导出结果：新增 `Curve(UA_Layer2HierarchySmoke_20260326)`，hierarchy element 总数 `293 -> 294`
- `get_audit.success = true`
- `get_audit.result.items[0].diff.changes[0].path = /hierarchy/elements`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = d6bfacc5-4eb9-89fb-77fa-3a94cf823c3d`
- 回滚后的再次导出结果：`Curve(UA_Layer2HierarchySmoke_20260326)` 已消失，hierarchy element 总数 `294 -> 293`
- exact `/modules/references` 的 `dry_run.success = false`
- exact `/modules/references` 的错误码：`INVALID_PATCH_PATH`
- exact `/modules/references` 的错误信息：`ControlRigBlueprint does not expose a modular rig controller.`
- 当前项目内已抽样的 4 个 `/Game` `ControlRigBlueprint` 资产都属于 `IndependentRig`

结论：

- exact `/hierarchy/elements` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`ControlRigBlueprint` 的 Layer 2 contract 已真正进入可执行状态
- exact `/modules/references` 的 writer 已接入并处于激活状态，但当前项目没有合法 `ModularRig` 样本，因此 live 烟测继续保留，不在文档里误记为通过
- `graphs/model_graphs` 已从正式 patch contract 中移除，当前只保留导出只读摘要，避免后续再对 `ControlRigBlueprint` 的 Layer 2 范围返工

### 5.35F `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`LevelSequence` Layer 2 exact `/folders` 与 exact `/marked_frames` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/LS_UnrealAssistantSmoke`

测试写入路径：

- exact `/folders`
- exact `/marked_frames`

测试目的：

- 完成 `LevelSequence` Layer 2 contract 的正式收口，并验证 exact `/folders` 与 exact `/marked_frames` 的真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环
- 把 `bindings` 与 `tracks` 从正式 patch contract 中回收为导出只读摘要，避免在当前导出粒度下承诺不可稳定重建的对象身份与轨道拓扑写回

执行步骤：

- 先扩展 `LevelSequence` 导出与 writer：exact `/folders` 通过递归 folder tree 重建现有 folder 组织结构，exact `/marked_frames` 通过完整 marked-frame 数组替换执行结构写回
- 将 `UnrealAssistant.CreateLevelSequenceSmoke` 的基线刷新逻辑补齐为“清空 root folders 与 marked frames”，确保烟测资产每次都回到 `folder_count = 0`、`marked_frame_count = 0`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateLevelSequenceSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/LS_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots` / `declared_patch_roots` 已同步对齐到 `[/defaults, /folders, /marked_frames]`
- 再对 exact `/folders` 与 exact `/marked_frames` 发起同一请求的真实结构烟测：新增根文件夹 `UA_Layer2FolderSmoke_20260326`、子文件夹 `UA_Layer2FolderChild_20260326`，并新增标记帧 `UA_Layer2Marked_20260326 @ frame 220`
- 正式写回后再次导出，确认文件夹树和标记帧都已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `folders` 与 `marked_frames` 两个结构块都已恢复为空数组基线

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /folders, /marked_frames]`
- `inspect_asset.declared_patch_roots = [/defaults, /folders, /marked_frames]`
- `inspect_asset.three_layer_model.layer_2.status = active`
- 基线导出结果：`folder_count = 0`、`marked_frame_count = 0`
- `dry_run.success = true`
- `dry_run.result.planned_change_count = 2`
- `dry_run.result.preview_diff.changes[*].path = [/folders, /marked_frames]`
- `dry_run.result.preview_diff.changes[*].layer_id = [layer_2, layer_2]`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 1db1f6df-441b-eb81-7afc-7e957bc280ec`
- 正式写回后的再次导出结果：`folder_count = 1`、`marked_frame_count = 1`
- 正式写回后的结构抽样：`root_folder_name = UA_Layer2FolderSmoke_20260326`、`child_folder_name = UA_Layer2FolderChild_20260326`、`marked_frame_label = UA_Layer2Marked_20260326`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[*].path = [/folders, /marked_frames]`
- `get_audit.result.items[0].diff.changes[*].layer_id = [layer_2, layer_2]`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 044387d8-44ca-7bfc-5bc9-f89cef699d65`
- `revert_audit.result.source_audit_id = 1db1f6df-441b-eb81-7afc-7e957bc280ec`
- 回滚后的再次导出结果：`folder_count = 0`、`marked_frame_count = 0`

结论：

- exact `/folders` 与 exact `/marked_frames` 已同时具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`LevelSequence` 的 Layer 2 contract 已进入真实可执行状态
- `bindings` 与 `tracks` 继续保留为深度导出只读摘要，不进入当前 patch contract；当前原因不是“读不到”，而是对象身份与轨道重建规则还不够 canonical

### 5.35G `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`NiagaraSystem` Layer 2 exact `/user_parameters` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke`

测试写入路径：

- exact `/user_parameters`

测试目的：

- 完成 `NiagaraSystem` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/user_parameters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `NiagaraSystem` 的 Layer 2 contract 收口为“exact `/user_parameters` 可执行、`/emitters` 继续 declaration-only”，避免在当前导出粒度下过早承诺 Emitter Handle 身份与系统结构关系重建

执行步骤：

- 先扩展 `NiagaraSystem` 导出与 writer：导出阶段把 exposed user parameter 名称统一重定向到 canonical `User.*`，并追加 `type_name`、`value_format`、`write_supported`，writer 侧则把 exact `/user_parameters` 定义为“完整数组替换”的结构路由
- 将 `UnrealAssistant.CreateNiagaraSystemSmoke` 的基线刷新逻辑补齐为“清空现有 exposed user parameters，只保留 `User.SmokeFloat = 0.25`”，并在基线刷新后主动请求 Niagara compile，确保每次 live 烟测都回到稳定初始态
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateNiagaraSystemSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/defaults, /fixed_bounds, /user_parameters]`，且 `declared_patch_roots` 仍然保留 `/emitters`
- 对 exact `/user_parameters` 发起真实结构烟测：把基线里的 `User.SmokeFloat = 0.250000` 更新为 `0.750000`，同时新增 `User.SecondaryFloat = 1.500000`；请求里复用导出的 canonical `type_name = NiagaraFloat`
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认两个 exposed user parameters 已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/user_parameters` 已恢复到单参数基线

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /fixed_bounds, /user_parameters]`
- `inspect_asset.declared_patch_roots = [/defaults, /fixed_bounds, /emitters, /user_parameters]`
- `inspect_asset.three_layer_model.layer_2.status = partial`
- 基线导出结果：`user_parameter_count = 1`、`name = User.SmokeFloat`、`type_name = NiagaraFloat`、`value_format = niagara_pin_default`、`write_supported = true`、`value = 0.250000`
- `dry_run.success = true`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /user_parameters`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.result.audit_id = 1e8bab77-4524-0e67-6739-acb10052c62d`
- 正式写回后的再次导出结果：`user_parameter_count = 2`
- 正式写回后的结构抽样：`User.SecondaryFloat = 1.500000`、`User.SmokeFloat = 0.750000`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /user_parameters`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 4d90fd5b-4aeb-7b0e-b837-bbba0ad52bba`
- `revert_audit.result.source_audit_id = 1e8bab77-4524-0e67-6739-acb10052c62d`
- 回滚后的再次导出结果：`user_parameter_count = 1`、`User.SmokeFloat = 0.250000`

结论：

- exact `/user_parameters` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`NiagaraSystem` 已从“Layer 1 可执行”推进到“Layer 2 partial 可执行”
- `NiagaraSystem` 当前正式收口的 Layer 2 contract 只有 exact `/user_parameters`；`/emitters` 继续保持 declaration-only，不在本轮误记为通过
- 为避免后续返工，exact `/user_parameters` 目前要求复用导出的 canonical `type_name`，并只对稳定的 pin-default-capable exposed parameter 类型开放新增/改值；rename-like 变更按 remove+add 处理，且当前不能与 `Layer 1` 的 `/defaults`、`/fixed_bounds` 在同一次 `apply_patch` 中混发
- 后续补充进展见 `5.35Z`：exact `/emitters` 已在 `2026-03-27` 完成正式 smoke 收口，`NiagaraSystem` 的 Layer 2 状态已从 `partial` 推进到 `active`

### 5.35H `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`NiagaraEmitter` Layer 2 exact `/dependencies` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/NE_UnrealAssistantSmoke`

测试写入路径：

- exact `/dependencies`

测试目的：

- 完成 `NiagaraEmitter` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/dependencies` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `NiagaraEmitter` 的 Layer 2 contract 收口为“exact `/dependencies` 可执行，其余复杂结构块统一保留为导出只读摘要”，避免在当前阶段对 Renderer / SimulationStage / EventHandler / Script 图关系承诺不可稳定重建的对象身份与子类初始化规则

执行步骤：

- 先扩展 `NiagaraEmitter` 导出与 writer：exact `/dependencies` 通过完整数组替换执行结构写回，并把正式 patch root 收口为 `[/defaults, /fixed_bounds, /dependencies]`
- 将 `UnrealAssistant.CreateNiagaraEmitterSmoke` 的基线刷新逻辑补齐为“清空 `EmitterDependencies`”，确保烟测资产每次都回到 `dependency_count = 0`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateNiagaraEmitterSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/NE_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots` / `declared_patch_roots` 已同步对齐到 `[/defaults, /fixed_bounds, /dependencies]`
- 对 exact `/dependencies` 发起真实结构烟测：从空数组基线新增一条 `binding_mode = Self` 的依赖项；导出中的 canonical 结果会稳定显示为 `emitter_name = None`
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认依赖数组已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/dependencies` 已恢复到空数组基线
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/dependencies` 与 `Layer 1` 的 `/defaults/local_space`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /fixed_bounds, /dependencies]`
- `inspect_asset.declared_patch_roots = [/defaults, /fixed_bounds, /dependencies]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layer_2.status = partial`
- 基线导出结果：`dependency_count = 0`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /dependencies`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 632f8c2e-4636-07f9-a83c-afab983ba795`
- 正式写回后的再次导出结果：`dependency_count = 1`
- 正式写回后的结构抽样：`binding_mode = Self`、`emitter_name = None`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /dependencies`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 1fe33042-4b34-901a-32bd-dfafc5aaa4f7`
- `revert_audit.result.source_audit_id = 632f8c2e-4636-07f9-a83c-afab983ba795`
- 回滚后的再次导出结果：`dependency_count = 0`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/dependencies` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`NiagaraEmitter` 已从“Layer 1 可执行”推进到“Layer 2 partial 可执行”
- `NiagaraEmitter` 当前正式收口的 Layer 2 contract 只有 exact `/dependencies`；`scripts`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings` 与 `versioning` 已统一改记为导出只读摘要，不再作为正式 patch root
- exact `/dependencies` 当前按完整数组替换执行，`Self` 依赖在导出里会稳定显示为 `emitter_name = None`；同时它必须与 `Layer 1` 的 `/defaults`、`/fixed_bounds` 分开发送，混发会被显式拒绝

### 5.35I `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`NiagaraParameterCollection` Layer 2 exact `/parameters` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke`

测试写入路径：

- exact `/parameters`

测试目的：

- 完成 `NiagaraParameterCollection` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/parameters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `NiagaraParameterCollection` 的 Layer 2 contract 收口为“exact `/parameters` 可执行，但只接受稳定 primitive 参数定义类型”，避免在当前阶段对 Data Interface / UObject 参数定义和 linked source material collection 做出不可稳定重建的承诺

执行步骤：

- 先扩展 `NiagaraParameterCollection` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 active，exact `/parameters` 通过完整数组替换执行结构写回，并在导出结果里补充 `parameters[*].write_supported`
- 扩展 exact `/parameters` 的解析规则，接受导出稳定别名对应的 primitive 类型：`Bool`、`Float`、`Integer`、`Vector 2D`、`Vector`、`Vector 4`、`Color`、`Quat`
- 对 `/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/parameters]`、`declared_patch_roots = [/parameters]`，并记录当前两参数基线
- 对 exact `/parameters` 发起真实结构烟测：把基线中的 `SmokeFloat / SmokeColor` 两项整体替换为 `SmokeIntLive / SmokeFloatLive / SmokeColorLive` 三项，验证新增、删除、重排与默认值同步写回
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认三项参数定义和默认实例值都已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/parameters` 已恢复到两参数基线
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/parameters` 与 `Layer 1` 的 `/parameters/0/default_value`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/parameters]`
- `inspect_asset.declared_patch_roots = [/parameters]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layer_2.status = active`
- `inspect_asset.three_layer_model.layers[layer_1].active_route_patterns = [/parameters/<parameter>/default_value]`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/parameters]`
- 基线导出结果：`parameter_count = 2`
- 基线导出结构抽样：`NPC.NPC_UnrealAssistantSmoke.SmokeFloat`、`type = 浮点`、`default_value = 0.25 `；`NPC.NPC_UnrealAssistantSmoke.SmokeColor`、`type = 线性颜色`、`default_value = R: 0.1 G: 0.2 B: 0.3 A: 1 `
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /parameters`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = e347aeb4-4958-0924-c564-fd9fa1117e06`
- 正式写回后的再次导出结果：`parameter_count = 3`
- 正式写回后的结构抽样：`NPC.NPC_UnrealAssistantSmoke.SmokeIntLive = 7 `、`NPC.NPC_UnrealAssistantSmoke.SmokeFloatLive = 1.5 `、`NPC.NPC_UnrealAssistantSmoke.SmokeColorLive = R: 0.9 G: 0.1 B: 0.4 A: 1 `
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /parameters`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 35db5ad0-4882-5ad8-a2ab-d1b5b685a36c`
- `revert_audit.result.source_audit_id = e347aeb4-4958-0924-c564-fd9fa1117e06`
- 回滚后的再次导出结果：`parameter_count = 2`，且恢复为 `SmokeFloat / SmokeColor` 基线
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/parameters` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`NiagaraParameterCollection` 已从“Layer 1 可执行”推进到“Layer 2 partial 可执行”
- `NiagaraParameterCollection` 当前正式收口的 Layer 2 contract 只有 exact `/parameters`；Data Interface / UObject 类型参数定义仍不纳入当前结构写面
- exact `/parameters` 当前按完整数组替换执行，只接受稳定 primitive 参数定义类型；若资产链接了 `source_material_collection`，该路由会被显式阻断并要求改走源 `MaterialParameterCollection`
- exact `/parameters` 必须与 `Layer 1` 的 `/parameters/<parameter>/default_value` 分开发送，混发会被显式拒绝

### 5.35J `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`Material` Layer 2 exact `/graph/comments` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke`

测试写入路径：

- exact `/graph/comments`

测试目的：

- 完成 `Material` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/graph/comments` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `Material` 的 Layer 2 contract 收口为“exact `/graph/comments` 可执行，其余图拓扑块统一保留为导出只读摘要”，避免在当前阶段对表达式身份、图连线和函数调用拓扑做出不可稳定重建的承诺

执行步骤：

- 先扩展 `Material` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 active，exact `/graph/comments` 通过完整数组替换执行结构写回，并把 `parameters`、表达式集合、图连线与函数调用拓扑从正式 patch contract 回收为导出只读摘要
- 将 `UnrealAssistant.CreateMaterialSmoke` 的基线刷新逻辑补齐为“固定 `/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke` 的 comment 集合为单一 baseline comment”，确保每次 live 烟测都回到 `comment_count = 1`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateMaterialSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/defaults, /usage, /graph]`、`declared_patch_roots = [/defaults, /usage, /graph]`，并记录当前 comment 基线
- 对 exact `/graph/comments` 发起真实结构烟测：把基线中的单一 baseline comment 整体替换为 `UA Material Comment Live A / UA Material Comment Live B` 两项，验证 comment 新增、属性更新与数组替换
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 comment 集合已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/graph/comments` 已恢复到单一 baseline comment
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/graph/comments` 与 `Layer 1` 的 `/defaults/two_sided`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /usage, /graph]`
- `inspect_asset.declared_patch_roots = [/defaults, /usage, /graph]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layer_2.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/graph/comments]`
- 基线导出结果：`comment_count = 1`
- 基线导出结构抽样：`id = 59f6c4c8-6c7d-4d5c-8de7-0fbe9a6c2f41`、`text = UA Material Comment Baseline`、`font_size = 18`、`group_mode = true`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /graph/comments`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = d50dbde5-427b-f0a6-ee35-30bbd276492f`
- 正式写回后的再次导出结果：`comment_count = 2`
- 正式写回后的结构抽样：`59f6c4c8-6c7d-4d5c-8de7-0fbe9a6c2f41 -> UA Material Comment Live A`、`a4d0d5e1-8b66-47b0-8a7d-c0e19a4db8dd -> UA Material Comment Live B`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /graph/comments`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = aa9a66f7-4b43-3309-a36b-7f9d8d90521c`
- `revert_audit.result.source_audit_id = d50dbde5-427b-f0a6-ee35-30bbd276492f`
- 回滚后的再次导出结果：`comment_count = 1`，且恢复为 `UA Material Comment Baseline`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/graph/comments` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`Material` 已从“Layer 1 可执行”推进到“Layer 2 partial 可执行”
- `Material` 当前正式收口的 Layer 2 contract 只有 exact `/graph/comments`；表达式集合、图连线、函数调用拓扑与参数节点集合已统一收口为导出只读摘要
- exact `/graph/comments` 当前按完整数组替换执行，并依赖 `UnrealAssistant.CreateMaterialSmoke` 将 smoke 资产 comment 基线固定重置到单一 baseline comment
- exact `/graph/comments` 必须与 `Layer 1` 的 `/defaults`、`/usage`、`/graph/root_inputs/<input>/constant`、`/graph/expressions/<expression>/properties/<field>` 分开发送，混发会被显式拒绝

### 5.35K `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`MaterialFunction` Layer 2 exact `/graph/comments` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke`

测试写入路径：

- exact `/graph/comments`

测试目的：

- 完成 `MaterialFunction` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/graph/comments` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `MaterialFunction` 的 Layer 2 contract 收口为“exact `/graph/comments` 可执行，其余函数图结构块统一保留为导出只读摘要”，避免在当前阶段对参数定义集合、输入输出定义集合、函数表达式图拓扑和函数调用拓扑做出不可稳定重建的承诺

执行步骤：

- 先扩展 `MaterialFunction` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 active，exact `/graph/comments` 通过完整数组替换执行结构写回，并把 `parameters`、输入输出定义集合、函数表达式图拓扑与函数调用拓扑从正式 patch contract 回收为导出只读摘要
- 将 `UnrealAssistant.CreateMaterialFunctionSmoke` 的基线刷新逻辑补齐为“固定 `/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke` 的 comment 集合为单一 baseline comment”，确保每次 live 烟测都回到 `comment_count = 1`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateMaterialFunctionSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/defaults, /interface, /graph]`、`declared_patch_roots = [/defaults, /interface, /graph]`，并记录当前 comment 基线
- 对 exact `/graph/comments` 发起真实结构烟测：把基线中的单一 baseline comment 整体替换为 `UA MaterialFunction Comment Live A / UA MaterialFunction Comment Live B` 两项，验证 comment 新增、属性更新与数组替换
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 comment 集合已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/graph/comments` 已恢复到单一 baseline comment
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/graph/comments` 与 `Layer 1` 的 `/defaults/description`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /interface, /graph]`
- `inspect_asset.declared_patch_roots = [/defaults, /interface, /graph]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layer_2.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/graph/comments]`
- 基线导出结果：`comment_count = 1`
- 基线导出结构抽样：`id = 1f0a4b90-4b44-4cf9-a6c2-f09b7d1e5ab3`、`text = UA MaterialFunction Comment Baseline`、`font_size = 18`、`group_mode = true`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /graph/comments`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 472c974c-49bc-efc5-5b81-b783952b582a`
- 正式写回后的再次导出结果：`comment_count = 2`
- 正式写回后的结构抽样：`1f0a4b90-4b44-4cf9-a6c2-f09b7d1e5ab3 -> UA MaterialFunction Comment Live A`、`9c5d4d0e-2a0a-4d35-9d53-746d4b7ad5a1 -> UA MaterialFunction Comment Live B`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /graph/comments`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 482dd975-4707-e5a0-8893-caa9e0138c51`
- `revert_audit.result.source_audit_id = 472c974c-49bc-efc5-5b81-b783952b582a`
- 回滚后的再次导出结果：`comment_count = 1`，且恢复为 `UA MaterialFunction Comment Baseline`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/graph/comments` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`MaterialFunction` 已从“Layer 1 可执行”推进到“Layer 2 partial 可执行”
- `MaterialFunction` 当前正式收口的 Layer 2 contract 只有 exact `/graph/comments`；参数定义集合、输入输出定义集合、函数表达式图拓扑与函数调用拓扑已统一收口为导出只读摘要
- exact `/graph/comments` 当前按完整数组替换执行，并依赖 `UnrealAssistant.CreateMaterialFunctionSmoke` 将 smoke 资产 comment 基线固定重置到单一 baseline comment
- exact `/graph/comments` 必须与 `Layer 1` 的 `/defaults`、`/interface/inputs|outputs/<entry>/properties/<field>`、`/graph/expressions/<expression>/properties/<field>` 分开发送，混发会被显式拒绝

### 5.35L `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`AnimMontage` Layer 2 exact `/sections` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/AM_UnrealAssistantSmoke`

测试写入路径：

- exact `/sections`

测试目的：

- 完成 `AnimMontage` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/sections` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `AnimMontage` 的 Layer 2 contract 收口为“exact `/sections` 可执行，`notifies` 继续保留为导出只读摘要”，避免在当前阶段对 notify / notify-state 的对象身份和结构级回滚重建做出不可稳定的承诺

执行步骤：

- 先扩展 `AnimMontage` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 partial active，exact `/sections` 通过完整数组替换执行结构写回，并把 `supported_patch_roots` / `declared_patch_roots` 收紧到 `/defaults`、`/sections`
- 新增 `UnrealAssistant.CreateAnimMontageSmoke`，将 `/Game/UnrealAssistantSmoke/AM_UnrealAssistantSmoke` 固定重置到两段 section 基线：`UA_SmokeStart -> UA_SmokeLoop`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateAnimMontageSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/AM_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/defaults, /sections]`、`declared_patch_roots = [/defaults, /sections]`，并记录当前两段 section 基线
- 对 exact `/sections` 发起真实结构烟测：把基线中的 `UA_SmokeStart / UA_SmokeLoop` 两项整体替换为 `UA_SmokeStartLive / UA_SmokeMiddleLive / UA_SmokeEndLive` 三项，验证 section 新增、跳转关系更新与完整数组替换
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 section 集合已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/sections` 已恢复到两段基线
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/sections` 与 `Layer 1` 的 `/defaults/rate_scale`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /sections]`
- `inspect_asset.declared_patch_roots = [/defaults, /sections]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layer_2.status = partial`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/sections]`
- 基线导出结果：`section_count = 2`
- 基线导出结构抽样：`UA_SmokeStart -> UA_SmokeLoop`、`start_time = 0`；`UA_SmokeLoop -> ""`、`start_time = 0.05000000074505806`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /sections`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 9a128515-4ae1-e480-81c6-b48071a2ea96`
- 正式写回后的再次导出结果：`section_count = 3`
- 正式写回后的结构抽样：`UA_SmokeStartLive -> UA_SmokeMiddleLive`、`UA_SmokeMiddleLive -> UA_SmokeEndLive`、`UA_SmokeEndLive -> ""`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /sections`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 63ce40e6-46cc-fa91-2902-d38bf67d4f43`
- `revert_audit.result.source_audit_id = 9a128515-4ae1-e480-81c6-b48071a2ea96`
- 回滚后的再次导出结果：`section_count = 2`，且恢复为 `UA_SmokeStart / UA_SmokeLoop` 基线
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/sections` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`AnimMontage` 已从“Layer 1 可执行”推进到“Layer 2 partial 可执行”
- `AnimMontage` 当前正式收口的 Layer 2 contract 只有 exact `/sections`；`notifies` 已统一收口为导出只读摘要
- exact `/sections` 当前按完整数组替换执行，并依赖 `UnrealAssistant.CreateAnimMontageSmoke` 将 smoke 资产 section 基线固定重置到两段 baseline section
- exact `/sections` 必须与 `Layer 1` 的 `/defaults/rate_scale`、`/defaults/enable_auto_blend_out`、`/defaults/blend_in/blend_time`、`/defaults/blend_out/blend_time` 分开发送，混发会被显式拒绝

### 5.35M `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`AnimSequence` Layer 2 exact `/notifies` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/AS_UnrealAssistantSmoke`

测试写入路径：

- exact `/notifies`

测试目的：

- 完成 `AnimSequence` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/notifies` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `AnimSequence` 的 Layer 2 contract 收口为“exact `/notifies` 可执行，但只接受稳定的 named point notify”，避免在当前阶段对 notify object / notify state 的对象身份、持续时长和结构级回滚重建做出不可稳定的承诺

执行步骤：

- 先扩展 `AnimSequence` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 partial active，exact `/notifies` 通过完整数组替换执行结构写回，并把 `supported_patch_roots` 更新为 `/defaults`、`/additive`、`/root_motion`、`/notifies`
- 新增 `UnrealAssistant.CreateAnimSequenceSmoke`，将 `/Game/UnrealAssistantSmoke/AS_UnrealAssistantSmoke` 固定重置到单轨两项 named notify 基线：`UA_SmokeNotifyStart / UA_SmokeNotifyEnd`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateAnimSequenceSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/AS_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/defaults, /additive, /root_motion, /notifies]`、`declared_patch_roots = [/defaults, /additive, /root_motion, /notifies, /sync_markers, /curves, /attribute_tracks]`，并记录当前两项 named notify 基线
- 对 exact `/notifies` 发起真实结构烟测：把基线中的 `UA_SmokeNotifyStart / UA_SmokeNotifyEnd` 两项整体替换为 `UA_SmokeNotifyLiveA / UA_SmokeNotifyLiveB / UA_SmokeNotifyLiveC` 三项，并额外验证 `track_index` / `track_name` 的双轨编排
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 notify 集合与轨道编排已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/notifies` 已恢复到两项基线
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/notifies` 与 `Layer 1` 的 `/defaults/rate_scale`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /additive, /root_motion, /notifies]`
- `inspect_asset.declared_patch_roots = [/defaults, /additive, /root_motion, /notifies, /sync_markers, /curves, /attribute_tracks]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layer_2.status = partial`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/notifies]`
- 基线导出结果：`notify_count = 2`
- 基线导出结构抽样：`UA_SmokeNotifyStart`、`time = 0.10000000149011612`、`track_name = UA_SmokeTrack`；`UA_SmokeNotifyEnd`、`time = 0.30000001192092896`、`track_name = UA_SmokeTrack`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /notifies`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 1b3f9e28-49bf-8b5b-af9b-6e8f97044341`
- 正式写回后的再次导出结果：`notify_count = 3`
- 正式写回后的结构抽样：`UA_SmokeNotifyLiveA`、`track_index = 0`、`track_name = UA_PrimaryTrack`；`UA_SmokeNotifyLiveB`、`track_index = 1`、`track_name = UA_SecondaryTrack`；`UA_SmokeNotifyLiveC`、`track_index = 0`、`track_name = UA_PrimaryTrack`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /notifies`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 1feb8193-4421-b17b-3289-b18223f1affa`
- `revert_audit.result.source_audit_id = 1b3f9e28-49bf-8b5b-af9b-6e8f97044341`
- 回滚后的再次导出结果：`notify_count = 2`，且恢复为 `UA_SmokeNotifyStart / UA_SmokeNotifyEnd` 基线
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/notifies` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`AnimSequence` 已从“Layer 1 可执行”推进到“Layer 2 partial 可执行”
- `AnimSequence` 当前正式收口的 Layer 2 contract 只有 exact `/notifies`；当前 contract 只接受带 `track_index` 与 `track_name` 的 named point notify
- exact `/notifies` 当前按完整数组替换执行，并依赖 `UnrealAssistant.CreateAnimSequenceSmoke` 将 smoke 资产 notify 基线固定重置到单轨两项 named notify
- exact `/notifies` 必须与 `Layer 1` 的 `/defaults`、`/additive`、`/root_motion` 分开发送，混发会被显式拒绝

### 5.35N `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`BlendSpace` Layer 2 exact `/samples` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/BS_UnrealAssistantSmoke`

测试写入路径：

- exact `/samples`

测试目的：

- 完成 `BlendSpace` Layer 2 contract 的第一条正式结构写回路由，并验证 exact `/samples` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `BlendSpace` 的 Layer 2 contract 收口为“exact `/samples` 可执行，但只接受稳定的 `animation`、`sample_value`、`rate_scale` 三元组”，避免在当前阶段对轴范围联动、底层采样缓存和派生三角剖分重建做出不可稳定的承诺

执行步骤：

- 先扩展 `BlendSpace` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 `active`，exact `/samples` 通过完整数组替换执行结构写回，并把 `supported_patch_roots` / `declared_patch_roots` 更新为 `/defaults`、`/axis_settings`、`/samples`
- 新增 `UnrealAssistant.CreateBlendSpaceSmoke`，将 `/Game/UnrealAssistantSmoke/BS_UnrealAssistantSmoke` 固定重置到三角基线样本：`MM_Idle @ (-180,0)`、`MF_Unarmed_Walk_Fwd @ (180,0)`、`MF_Unarmed_Walk_Bwd @ (0,600)`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateBlendSpaceSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/BS_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/defaults, /axis_settings, /samples]`、`declared_patch_roots = [/defaults, /axis_settings, /samples]`，并记录当前 3 项 sample 基线
- 对 exact `/samples` 发起真实结构烟测：把基线中的 3 个样本整体替换为 4 个样本，保留原三角布局并新增 `MF_Unarmed_Walk_Left @ (-180,600,0)`，同时调整 4 个样本的 `rate_scale`
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 sample 集合已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/samples` 已恢复到 3 项基线
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/samples` 与 `Layer 1` 的 `/defaults/loop`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /axis_settings, /samples]`
- `inspect_asset.declared_patch_roots = [/defaults, /axis_settings, /samples]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layer_2.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/samples]`
- 基线导出结果：`sample_count = 3`
- 基线导出结构抽样：`MM_Idle @ (-180,0,0), rate_scale = 1.0`；`MF_Unarmed_Walk_Fwd @ (180,0,0), rate_scale = 1.15`；`MF_Unarmed_Walk_Bwd @ (0,600,0), rate_scale = 0.85`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /samples`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 99188f53-4e0d-ea47-bf36-0bbe876c9486`
- 正式写回后的再次导出结果：`sample_count = 4`
- 正式写回后的结构抽样：`MM_Idle @ (-180,0,0), rate_scale = 0.95`；`MF_Unarmed_Walk_Fwd @ (180,0,0), rate_scale = 1.05`；`MF_Unarmed_Walk_Bwd @ (0,600,0), rate_scale = 0.9`；`MF_Unarmed_Walk_Left @ (-180,600,0), rate_scale = 1.2`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /samples`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 4e1976fa-4d78-4ff4-99fe-5abbd9887dd3`
- `revert_audit.result.source_audit_id = 99188f53-4e0d-ea47-bf36-0bbe876c9486`
- 回滚后的再次导出结果：`sample_count = 3`，且恢复为 `MM_Idle / MF_Unarmed_Walk_Fwd / MF_Unarmed_Walk_Bwd` 基线
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/samples` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`BlendSpace` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `BlendSpace` 当前正式收口的 Layer 2 contract 只有 exact `/samples`；当前 contract 只接受稳定的 `animation`、`sample_value`、`rate_scale` 三元组
- exact `/samples` 当前按完整数组替换执行，并要求 `sample_value` 留在当前 `axis_settings` 边界内、`sample_value.z = 0`

### 5.35O `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`Skeleton` Layer 2 exact `/sockets`、exact `/virtual_bones`、exact `/animation_notifies`、exact `/compatible_skeletons` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/SKEL_UnrealAssistantSmoke`

测试写入路径：

- exact `/sockets`
- exact `/virtual_bones`
- exact `/animation_notifies`
- exact `/compatible_skeletons`

测试目的：

- 完成 `Skeleton` Layer 2 contract 的正式结构写回路由，并验证 4 条 exact 结构根的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `Skeleton` 的 Layer 2 contract 收口为“socket 集合、virtual bone 集合、notify 定义集合与 compatible skeleton 集合可整体替换”，同时明确它们与 `Layer 1` `/sockets/<socket>/...` 必须分开发送，避免后续返工

执行步骤：

- 先扩展 `Skeleton` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 `active`，exact `/sockets`、`/virtual_bones`、`/animation_notifies`、`/compatible_skeletons` 通过完整数组替换执行结构写回，并把 `supported_patch_roots` / `declared_patch_roots` 更新为上述 4 条根路径
- 新增 `UnrealAssistant.CreateSkeletonSmoke` 的 Layer 2 基线重置逻辑，将 `/Game/UnrealAssistantSmoke/SKEL_UnrealAssistantSmoke` 固定重置到单一 socket `SmokeSocketRoot`、单一 virtual bone `VB SmokeRootPelvis`、单一 notify `UA_SkeletonSmokeNotifyBaseline` 与单一 compatible skeleton
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateSkeletonSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/SKEL_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/sockets, /virtual_bones, /animation_notifies, /compatible_skeletons]`、`declared_patch_roots` 同步对齐，并记录当前四组结构基线
- 对 4 条 exact 结构根发起真实结构烟测：把 socket 集合整体替换为 `SmokeSocketPelvis + SmokeSocketSpine`，把 virtual bone 集合整体替换为 `VB SmokeRootPelvis + VB SmokePelvisSpine01`，把 notify 集合整体替换为 `UA_SkeletonSmokeNotifyLiveA + UA_SkeletonSmokeNotifyLiveB`，再把 compatible skeleton 集合整体替换为两条 Skeleton 引用
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 4 组集合都已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 与前后快照
- 最后执行 `revert_audit`，再次导出确认 4 组集合全部恢复到 smoke 基线
- 额外补一条混发拒绝验证：在同一 `apply_patch` 请求里同时提交 exact `/sockets` 与 `Layer 1` `/sockets/SmokeSocketRoot/bone_name`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/sockets, /virtual_bones, /animation_notifies, /compatible_skeletons]`
- `inspect_asset.declared_patch_roots = [/sockets, /virtual_bones, /animation_notifies, /compatible_skeletons]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/sockets, /virtual_bones, /animation_notifies, /compatible_skeletons]`
- 基线导出结果：`socket_count = 1`、`virtual_bone_count = 1`、`animation_notify_count = 1`、`compatible_skeleton_count = 1`
- 基线导出结构抽样：`SmokeSocketRoot -> root`；`VB SmokeRootPelvis = root -> pelvis`；`UA_SkeletonSmokeNotifyBaseline`；`/Engine/EditorMeshes/SkeletalMesh/DefaultSkeletalMesh_Skeleton.DefaultSkeletalMesh_Skeleton`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 4`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 3f5a6889-47b1-ba90-8759-8499b57adeca`
- 正式写回后的再次导出结果：`socket_count = 2`、`virtual_bone_count = 2`、`animation_notify_count = 2`、`compatible_skeleton_count = 2`
- 正式写回后的结构抽样：`SmokeSocketPelvis -> pelvis`、`SmokeSocketSpine -> spine_01`；`VB SmokePelvisSpine01 = pelvis -> spine_01`；`UA_SkeletonSmokeNotifyLiveA / UA_SkeletonSmokeNotifyLiveB`；`/Engine/EditorMeshes/SkeletalMesh/DefaultSkeletalMesh_Skeleton.DefaultSkeletalMesh_Skeleton` 与 `/Engine/EngineMeshes/SkeletalCube_Skeleton.SkeletalCube_Skeleton`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 5b0ee6f3-4f83-1fb8-c953-daaede0d4b8e`
- `revert_audit.result.source_audit_id = 3f5a6889-47b1-ba90-8759-8499b57adeca`
- 回滚后的再次导出结果：4 组集合都恢复到 `SmokeSocketRoot / VB SmokeRootPelvis / UA_SkeletonSmokeNotifyBaseline / 单一 compatible skeleton` 基线
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/sockets`、exact `/virtual_bones`、exact `/animation_notifies` 与 exact `/compatible_skeletons` 已全部具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`Skeleton` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `Skeleton` 当前正式收口的 Layer 2 contract 就是上述 4 条 exact 结构根，且都按完整数组替换执行；`/slots` 因真实导出顶层不存在对应结构块，继续不进入正式 patch contract
- 4 条 exact 结构根必须与 `Layer 1` `/sockets/<socket>/...` 分开发送；exact `/compatible_skeletons` 使用导出同形的 Skeleton 对象路径字符串，并显式拒绝对目标 Skeleton 自引用
- 这些 exact Layer 2 结构根必须与 `Layer 1` `/sockets/<socket>/...` 分开发送，混发会被显式拒绝

### 5.35P `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`CurveFloat` Layer 2 exact `/keys` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/CF_UnrealAssistantSmoke`

测试写入路径：

- exact `/keys`

测试目的：

- 完成 `CurveFloat` Layer 2 contract 的正式结构写回路由，并验证 exact `/keys` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `CurveFloat` 的 Layer 2 contract 收口为“exact `/keys` 可执行，但只接受完整 key 结构数组”，同时修正 preview/live 仅因浮点精度扩展造成的误告警，避免后续返工

执行步骤：

- 先扩展 `CurveFloat` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 `active`，exact `/keys` 通过完整数组替换执行结构写回，并把 `supported_patch_roots` / `declared_patch_roots` 更新为 `/defaults`、`/keys`
- 新增 `UnrealAssistant.CreateCurveFloatSmoke`，将 `/Game/UnrealAssistantSmoke/CF_UnrealAssistantSmoke` 固定重置到 3 个 key 的基线曲线：`(0, 0, RCIM_Linear)`、`(0.5, 1, RCIM_Cubic/RCTM_User)`、`(1, 0.25, RCIM_Constant)`，同时固定 `default_value = 0.15`、`pre_infinity_extrap = RCCE_Constant`、`post_infinity_extrap = RCCE_Linear`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateCurveFloatSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/CF_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 `supported_patch_roots = [/defaults, /keys]`、`declared_patch_roots = [/defaults, /keys]`，并记录当前 3 个 key 的结构基线
- 对 exact `/keys` 发起真实结构烟测：把基线中的 3 个 key 整体替换为 4 个 key，并同时覆盖 `Linear / Cubic(User) / Cubic(Break) / Constant` 四种稳定组合
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 key 集合与导出摘要已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/keys` 已恢复到 3 个 key 的 smoke 基线
- 额外补一条混发拒绝验证：在同一 `apply_patch` 请求里同时提交 exact `/keys` 与 `Layer 1` 的 `/defaults/default_value`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /keys]`
- `inspect_asset.declared_patch_roots = [/defaults, /keys]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/keys]`
- 基线导出结果：`key_count = 3`、`default_value = 0.15`、`time_range = [0, 1]`、`value_range = [0, 1]`
- 基线导出结构抽样：`time = 0, value = 0, interp_mode = RCIM_Linear`；`time = 0.5, value = 1, interp_mode = RCIM_Cubic, tangent_mode = RCTM_User, arrive_tangent = 0.5, leave_tangent = -0.5`；`time = 1, value = 0.25, interp_mode = RCIM_Constant`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /keys`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 76083180-4c45-67ad-c23c-dd8c0a3e9c17`
- 正式写回后的再次导出结果：`key_count = 4`、`time_range = [0, 1.4]`、`value_range = [0.2, 1.1]`
- 正式写回后的结构抽样：`time = 0, value = 0.2, interp_mode = RCIM_Linear`；`time = 0.35, value = 0.9, interp_mode = RCIM_Cubic, tangent_mode = RCTM_User`；`time = 0.8, value = 0.4, interp_mode = RCIM_Cubic, tangent_mode = RCTM_Break`；`time = 1.4, value = 1.1, interp_mode = RCIM_Constant`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /keys`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.result.audit_id = 39237412-4ca8-800d-c11e-2c8e7a00a1e9`
- `revert_audit.result.source_audit_id = 76083180-4c45-67ad-c23c-dd8c0a3e9c17`
- 回滚后的再次导出结果：`key_count = 3`、`default_value = 0.15`、`time_range = [0, 1]`、`value_range = [0, 1]`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/keys` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`CurveFloat` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `CurveFloat` 当前正式收口的 Layer 2 contract 只有 exact `/keys`；当前 contract 只接受完整 key 结构数组，duplicate time 会被显式拒绝
- exact `/keys` 当前按完整数组替换执行，且 writer 已通过语义比对消除了 preview/live 之间仅由浮点精度扩展造成的误告警
- exact `/keys` 必须与 `Layer 1` 的 `/defaults/is_event_curve`、`/defaults/default_value`、`/defaults/pre_infinity_extrap`、`/defaults/post_infinity_extrap` 分开发送，混发会被显式拒绝

### 5.35Q `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`CurveLinearColor` Layer 2 exact `/curves/r|g|b|a` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/CLC_UnrealAssistantSmoke`

测试写入路径：

- exact `/curves/r`
- exact `/curves/a`

测试目的：

- 完成 `CurveLinearColor` Layer 2 contract 的正式结构写回路由，并验证 exact `/curves/*` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `CurveLinearColor` 的 Layer 2 contract 收口为“exact `/curves/r|g|b|a` 可执行，且与 Layer 1 `/adjustments/*` 严格分开发送”
- 修复两类闭环问题：`revert_audit` 回放完整 channel 对象时的输入兼容，以及 preview/live 仅因浮点表示扩展造成的误告警

执行步骤：

- 扩展 `CurveLinearColor` 导出与 writer：将三层模型中的 Layer 2 从 declaration-only 提升为 `active`，并把 `supported_patch_roots` / `declared_patch_roots` 对齐为 `/adjustments`、`/curves/r`、`/curves/g`、`/curves/b`、`/curves/a`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 先对 `/Game/UnrealAssistantSmoke/CLC_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录基线曲线
- 对 exact `/curves/r` 与 exact `/curves/a` 发起结构烟测：先 `apply_patch(dry_run=true)`，再正式 `apply_patch`
- 正式写回后执行 `get_audit(include_snapshots=true)`，确认审计 diff 与按层摘要稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认曲线 key 集合恢复到 smoke 基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/curves/r` 与 `Layer 1` `/adjustments/adjust_hue`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/adjustments, /curves/r, /curves/g, /curves/b, /curves/a]`
- `inspect_asset.declared_patch_roots = [/adjustments, /curves/r, /curves/g, /curves/b, /curves/a]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/curves/r, /curves/g, /curves/b, /curves/a]`
- 基线导出结构抽样：`curves.r.keys = [{time=0,value=0.1}, {time=0.5,value=0.8}, {time=1,value=0.4}]`，`curves.a.keys = [{time=0,value=1.0}, {time=1,value=0.9}]`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 2`
- `dry_run.result.preview_diff.changes[*].path = [/curves/r, /curves/a]`
- `dry_run.result.preview_diff.changes[*].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 4d3a011e-40fa-301f-e46b-dd8b3525b7b8`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `revert_audit.success = true`
- 回滚后的再次导出结果恢复到基线：`curves.r.keys[0].value = 0.1`、`curves.r.keys[1].value = 0.8`、`curves.a.keys[1].value = 0.9`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`、`errors[0].message` 明确要求 exact `/curves/*` 与 `/adjustments/*` 分开发送

结论：

- exact `/curves/r|g|b|a` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`CurveLinearColor` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `CurveLinearColor` 当前正式收口的 Layer 2 contract 是 exact `/curves/r|g|b|a`；当前 contract 以完整 key 数组替换为主，并兼容审计回放使用的完整 channel 对象
- `CurveLinearColor` writer 已通过结构语义比对消除了 preview/live 仅因浮点表示扩展造成的误告警，`apply_patch.warnings` 恢复为空数组
- exact `/curves/*` 必须与 Layer 1 `/adjustments/*` 分开发送，混发会被显式拒绝

### 5.35R `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`MaterialParameterCollection` Layer 2 exact `/parameters` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/MPC_UnrealAssistantSmoke`

测试写入路径：

- exact `/parameters`

测试目的：

- 完成 `MaterialParameterCollection` Layer 2 contract 的正式结构写回路由，并验证 exact `/parameters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `MaterialParameterCollection` 的 Layer 2 contract 收口为“exact `/parameters` 可执行，且与 Layer 1 `/parameters/scalar|vector/<parameter>/default_value` 严格分开发送”
- 修复 preview/live 仅因浮点表示与派生索引字段差异导致的假阳性告警，恢复 `apply_patch.warnings = []`

执行步骤：

- 扩展 `MaterialParameterCollection` 三层模型与 writer：将 Layer 2 从 declaration-only 提升为 `active`，并把 `supported_patch_roots` / `declared_patch_roots` 对齐为 `/parameters`
- 为 exact `/parameters` 补齐结构语义比对：按参数定义语义（`name`、`id`、`default_value`）比对 preview/live，避免浮点表示扩展与派生索引字段导致误告警
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateMaterialParameterCollectionSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/MPC_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录基线参数定义
- 对 exact `/parameters` 发起结构烟测：先执行 `apply_patch(dry_run=true)`，再执行正式 `apply_patch`
- 正式写回后执行 `get_audit(include_snapshots=true)`，确认审计 diff 与按层摘要稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认参数定义集合恢复到 smoke 基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/parameters` 与 Layer 1 `/parameters/scalar/SmokeScalarLive/default_value`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/parameters]`
- `inspect_asset.declared_patch_roots = [/parameters]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/parameters]`
- 基线导出结构抽样：`scalar = [{name=SmokeScalar, default_value=0.25}]`；`vector = [{name=SmokeColor, default_value={r=0.1,g=0.2,b=0.3,a=1.0}}]`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /parameters`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = ac3bee56-44c7-1e6e-57bc-a797d263179f`
- 正式写回后的结构抽样：`scalar = [SmokeScalarLive, SmokeScalarExtra]`；`vector = [SmokeColorLive, SmokeTint]`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /parameters`
- `get_audit.result.items[0].diff.changes[0].layer_id = layer_2`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- `revert_audit.result.audit_id = b9f185b0-4a29-46c5-7a70-ddb50f0be6ec`
- `revert_audit.result.source_audit_id = ac3bee56-44c7-1e6e-57bc-a797d263179f`
- 回滚后的再次导出结果恢复到基线：`scalar = [SmokeScalar]`、`vector = [SmokeColor]`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/parameters` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`MaterialParameterCollection` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `MaterialParameterCollection` 当前正式收口的 Layer 2 contract 是 exact `/parameters`；当前 contract 按完整 `scalar + vector` 参数定义数组替换执行
- writer 已通过结构语义比对消除了 preview/live 的假阳性告警，`apply_patch.warnings` 与 `revert_audit.warnings` 均恢复为空数组
- exact `/parameters` 必须与 Layer 1 `/parameters/scalar|vector/<parameter>/default_value` 分开发送，混发会被显式拒绝

### 5.35S `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`BlackboardData` Layer 2 exact `/keys` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/BB_UnrealAssistantSmoke`

测试写入路径：

- exact `/keys`

测试目的：

- 完成 `BlackboardData` Layer 2 contract 的正式结构写回路由，并验证 exact `/keys` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `BlackboardData` 的 Layer 2 contract 收口为“exact `/keys` 可执行，且与 Layer 1 `/keys/<key>/...` 严格分开发送”
- 明确 `parent` 继承切换仍保持 declaration-only，不误标为可执行

执行步骤：

- 扩展 `BlackboardData` 三层模型与 writer：将 Layer 2 从 declaration-only 提升为 `partial`，并把 active route 收口为 exact `/keys`（`/parent/asset_path` 继续 declaration-only）
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 对 `/Game/UnrealAssistantSmoke/BB_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录基线 key 集合
- 对 exact `/keys` 发起结构烟测：先执行 `apply_patch(dry_run=true)`，再执行正式 `apply_patch`
- 正式写回后执行 `get_audit(include_snapshots=true)`，确认审计 diff 与按层摘要稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认 key 集合恢复到 smoke 基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/keys` 与 Layer 1 `/keys/0/description`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/keys]`
- `inspect_asset.declared_patch_roots = [/parent, /keys]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].status = partial`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/keys]`
- 基线导出结构抽样：`defaults.local_key_count = 2`，`keys[0].name = TargetActor_L2Live`，`keys[1].name = SelfActor`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /keys`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = c6b292c7-458f-6669-0574-2f8b08899eaf`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].layer_summary.layers[layer_2].changed_paths = [/keys]`
- `revert_audit.success = true`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`
- 混发拒绝信息明确要求 exact `/keys` 与 Layer 1 `/keys/<key>/description|category|instance_synced|key_type/properties/<field>` 分开发送

结论：

- exact `/keys` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`BlackboardData` 已从“Layer 1 可执行”推进到“Layer 2 partial（/keys active）”
- `BlackboardData` 当前正式收口的 Layer 2 contract 是 exact `/keys`；当前 contract 按完整 key 数组替换执行
- `/parent/asset_path` 继续保持 declaration-only，后续需要单独的父表继承切换策略
- exact `/keys` 必须与 Layer 1 `/keys/<key>/...` 分开发送，混发会被显式拒绝

### 5.35T `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`InputAction` Layer 2 exact `/triggers`、exact `/modifiers` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/Variant_Combat/Input/Actions/IA_ChargedAttack`（exact `/triggers`）
- `/Game/Variant_SideScrolling/Input/Actions/IA_Drop`（exact `/modifiers`）

测试写入路径：

- exact `/triggers`
- exact `/modifiers`

测试目的：

- 完成 `InputAction` Layer 2 contract 的正式结构写回路由，并验证 exact `/triggers` 与 exact `/modifiers` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `InputAction` 的 Layer 2 contract 收口为“exact `/triggers|/modifiers` 可执行，且与 Layer 1 路由严格分开发送”

执行步骤：

- 扩展 `InputAction` 三层模型与 writer：将 Layer 2 从 declaration-only 提升为 `active`，并把 active routes 收口为 exact `/triggers` 与 exact `/modifiers`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen`
- 对两个项目内真实 `InputAction` 样本执行 `inspect_asset` 与 `export_asset_json`，记录基线 trigger/modifier 集合
- 先分别执行 exact `/triggers` 与 exact `/modifiers` 的 `apply_patch(dry_run=true)`，确认 preview diff 稳定落在 `layer_2` 且 dry-run 不改 live
- 再分别执行正式 `apply_patch`，随后分别执行 `get_audit(include_snapshots=true)` 验证按层摘要
- 分别执行 `revert_audit` 并再次导出，确认两个资产都恢复到基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/triggers` 与 Layer 1 `/triggers/0/properties/ActuationThreshold`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /player_mappable_settings, /triggers, /modifiers]`
- `inspect_asset.declared_patch_roots = [/defaults, /player_mappable_settings, /triggers, /modifiers]`
- `inspect_asset.three_layer_model.layers[layer_2].status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/triggers, /modifiers]`
- `IA_ChargedAttack` 基线：`triggers = [Pressed(0.5), Released(0.5)]`
- exact `/triggers`：`dry_run.success = true`、`warnings = []`、`planned_change_count = 1`、`preview_diff.changes[0].path = /triggers`、`layer_id = layer_2`
- exact `/triggers` dry-run 后导出确认 live 未变：仍为 `Pressed(0.5), Released(0.5)`
- exact `/triggers` 正式写回：`apply_patch.success = true`、`warnings = []`、`audit_id = b9974787-4906-5f45-0810-edad35eda0b0`
- exact `/triggers` 写回后：`triggers = [Released(0.6), Pressed(0.35)]`
- `get_audit`（triggers）：`active_changed_layers = [layer_2]`、`changed_paths = [/triggers]`
- `revert_audit`（triggers）后导出恢复基线：`Pressed(0.5), Released(0.5)`
- `IA_Drop` 基线：`modifiers = [DeadZone(Lower=0.2, Upper=1.0, Type=Axial)]`
- exact `/modifiers`：`dry_run.success = true`、`warnings = []`、`planned_change_count = 1`、`preview_diff.changes[0].path = /modifiers`、`layer_id = layer_2`
- exact `/modifiers` dry-run 后导出确认 live 未变：仍为 `Lower=0.2, Upper=1.0, Type=Axial`
- exact `/modifiers` 正式写回：`apply_patch.success = true`、`warnings = []`、`audit_id = c8ecc6d4-4f48-c36a-26e8-b7b0cf3274cf`
- exact `/modifiers` 写回后：`DeadZone(Lower=0.15, Upper=0.95, Type=Axial)`
- `get_audit`（modifiers）：`active_changed_layers = [layer_2]`、`changed_paths = [/modifiers]`
- `revert_audit`（modifiers）后导出恢复基线：`Lower=0.2, Upper=1.0, Type=Axial`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/triggers` 与 exact `/modifiers` 都已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`InputAction` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `InputAction` 当前正式收口的 Layer 2 contract 是 exact `/triggers|/modifiers`，按完整数组替换执行
- exact `/triggers|/modifiers` 必须与 Layer 1 `/defaults/*`、`/player_mappable_settings/<field>`、`/triggers/<trigger>/properties/<field>`、`/modifiers/<modifier>/properties/<field>` 分开发送，混发会被显式拒绝

### 5.35U `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`InputMappingContext` Layer 2 exact `/mappings` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/Variant_Combat/Input/IMC_Combat`

测试写入路径：

- exact `/mappings`

测试目的：

- 完成 `InputMappingContext` Layer 2 contract 的正式结构写回路由，并验证 exact `/mappings` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `InputMappingContext` 的 Layer 2 contract 收口为“exact `/mappings` 可执行，且与 Layer 1 `/defaults`、`/input_mode_filter/options`、`/mappings/<mapping>/...` 严格分开发送”

执行步骤：

- 扩展 `InputMappingContext` 三层模型与 writer：将 Layer 2 从 declaration-only 提升为 `active`，并把 active route 收口为 exact `/mappings`
- 在 smoke 前已完成 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -NoHotReloadFromIDE` 编译校验
- 使用已加载新模块的后台编辑器会话，对 `/Game/Variant_Combat/Input/IMC_Combat` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录基线 mapping 顺序
- 对 exact `/mappings` 发起结构烟测：交换前两条 mapping 的顺序，先执行 `apply_patch(dry_run=true)`，再执行正式 `apply_patch`
- dry-run 后再次导出，确认 live 资产仍保持基线顺序
- 正式写回后执行 `get_audit(include_snapshots=true)`，确认审计 diff 与按层摘要稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认 mapping 顺序恢复到基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/mappings` 与 Layer 1 `/defaults/context_description`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /input_mode_filter, /mappings]`
- `inspect_asset.declared_patch_roots = [/defaults, /input_mode_filter, /mappings]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/mappings]`
- 基线导出结构抽样：`mappings[0].key.name = W`，`mappings[1].key.name = S`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /mappings`
- `dry_run.result.preview_diff.changes[0].layer_id = layer_2`
- dry-run 后再次导出确认 live 未变：`mappings[0].key.name = W`，`mappings[1].key.name = S`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = d7950738-4b3d-04c7-368c-9986666cfdb0`
- 正式写回后的顺序抽样：`mappings[0].key.name = S`，`mappings[1].key.name = W`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].layer_summary.layers[layer_2].changed_paths = [/mappings]`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- `revert_audit.result.audit_id = 2eeeca0e-4f17-bb6c-16f0-b9bd1b03b528`
- 回滚后的再次导出结果恢复到基线：`mappings[0].key.name = W`，`mappings[1].key.name = S`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`
- 混发拒绝信息明确要求 exact `/mappings` 与 Layer 1 `/defaults`、`/input_mode_filter/options`、`/mappings/<mapping>/...` 分开发送

结论：

- exact `/mappings` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`InputMappingContext` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `InputMappingContext` 当前正式收口的 Layer 2 contract 是 exact `/mappings`，按完整 mapping 数组替换执行
- exact `/mappings` 必须与 Layer 1 `/defaults`、`/input_mode_filter/options`、`/mappings/<mapping>/...` 分开发送，混发会被显式拒绝

### 5.35V `inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`StaticMesh` Layer 2 exact `/sockets`、exact `/material_slots`、exact `/collision` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/SM_UnrealAssistantSmoke`

测试写入路径：

- exact `/sockets`
- exact `/material_slots`
- exact `/collision`

测试目的：

- 完成 `StaticMesh` Layer 2 contract 的正式结构写回路由，并验证 exact `/sockets`、exact `/material_slots` 与 exact `/collision` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `StaticMesh` 的 Layer 2 contract 收口为“socket 集合、section 材质映射集合与 simple collision 集合可整体替换，并与 Layer 1 路由严格分开发送”

执行步骤：

- 使用已加载新模块的后台编辑器会话，对 `/Game/UnrealAssistantSmoke/SM_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录 smoke 基线
- 基线由 `UnrealAssistant.CreateStaticMeshSmoke` 预先固定为 2 个 material slots、2 个 sockets 与 `1 sphere + 1 box + 1 capsule + 1 convex` 的 simple collision 组合
- 在同一 `apply_patch` 请求里同时提交 exact `/sockets`、exact `/material_slots` 与 exact `/collision`：先执行根级 `dry_run=true`，再执行正式 `apply_patch`
- dry-run 后再次导出，确认 live 资产仍保持 `SmokeSlotA -> SmokeSlotB`、`SmokeSocketAlt + SmokeSocketBase` 与基线碰撞参数不变
- 正式写回后执行 `get_audit(include_snapshots=true)`，确认 3 条结构 diff 与按层摘要都稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认 sockets、material slot 顺序/section 归属与 collision 结构都恢复到 smoke 基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/sockets` 与 Layer 1 `/defaults/light_map_resolution`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /material_slots, /sockets, /collision]`
- `inspect_asset.declared_patch_roots = [/defaults, /material_slots, /sockets, /collision]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/sockets, /collision, /material_slots]`
- 基线导出结构抽样：`material_slot_count = 2`、`socket_count = 2`、`sphere_count = 1`、`box_count = 1`、`capsule_count = 1`、`convex_count = 1`；`SmokeSlotA.sections = [{lod_index=0, section_index=0}]`，`SmokeSlotB.sections = []`
- 基线 socket 抽样：`SmokeSocketAlt(tag = AltSmokeTag)`、`SmokeSocketBase(tag = BaseSmokeTag)`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 3`
- `dry_run.result.preview_diff.changes[*].path = [/sockets, /material_slots, /collision]`
- `dry_run.result.preview_diff.changes[*].layer_id = [layer_2, layer_2, layer_2]`
- dry-run 后再次导出确认 live 未变：仍为 `SmokeSlotA -> SmokeSlotB`、`SmokeSocketAlt + SmokeSocketBase`，且 `collision.double_sided_geometry = false`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = d1167fd5-429c-e933-423c-0e87cba1b28e`
- 正式写回后的结构抽样：socket 集合变为 `SmokeSocketAlt`、`SmokeSocketBase`、`SmokeSocketLive`；material slot 顺序变为 `SmokeSlotB -> SmokeSlotA`，且 `LOD0 Section0` 归属 `SmokeSlotB`
- 正式写回后的 collision 抽样：`double_sided_geometry = true`；`sphere.radius = 22`、`box.(x,y,z) = (34,24,18)`、`capsule.(radius,length) = (9,28)`、`convex.transform.location = (0,26,2)`
- `get_audit.success = true`
- `get_audit.result.count = 1`
- `get_audit.result.items[0].diff.changes[*].path = [/sockets, /material_slots, /collision]`
- `get_audit.result.items[0].diff.changes[*].layer_id = [layer_2, layer_2, layer_2]`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- `revert_audit.result.audit_id = 743f00f5-45bf-210f-e855-86a9d567e75b`
- `revert_audit.result.source_audit_id = d1167fd5-429c-e933-423c-0e87cba1b28e`
- 回滚后的再次导出结果恢复到基线：`SmokeSlotA -> SmokeSlotB`、`SmokeSocketAlt + SmokeSocketBase`，且 `collision.double_sided_geometry = false`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`
- 混发拒绝信息明确要求 exact `/sockets|/material_slots|/collision` 与 Layer 1 `/defaults`、`/material_slots/<slot>/material`、`/sockets/<socket>/...`、`/collision/...` 分开发送

结论：

- exact `/sockets`、exact `/material_slots` 与 exact `/collision` 已全部具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`StaticMesh` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `StaticMesh` 当前正式收口的 Layer 2 contract 是 exact `/sockets`、exact `/material_slots`、exact `/collision`；exact `/sockets` 会按名字 canonicalize，exact `/material_slots` 保留 slot 顺序并要求 render section 覆盖唯一完整，exact `/collision` 当前只覆盖稳定 simple collision 集合与共享 `BodySetup` 标志
- 这些 exact Layer 2 结构根必须与 Layer 1 `/defaults`、`/material_slots/<slot>/material`、`/sockets/<socket>/...`、`/collision/...` 分开发送，混发会被显式拒绝

### 5.35W `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`SkeletalMesh` Layer 2 exact `/sockets`、exact `/material_slots` 写能力验证

测试时间：

- `2026-03-26`

测试资产：

- `/Game/UnrealAssistantSmoke/SKM_UnrealAssistantSmoke`

测试写入路径：

- exact `/sockets`
- exact `/material_slots`

测试目的：

- 完成 `SkeletalMesh` Layer 2 contract 的正式结构写回路由，并验证 exact `/sockets`、exact `/material_slots` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `SkeletalMesh` 的 Layer 2 contract 收口为“mesh-owned socket 集合与 section 材质映射集合可整体替换，并与 Layer 1 路由严格分开发送”
- 修正 `dry_run` 预览快照未同步刷新 `defaults.socket_count|material_slot_count` 导致的 preview/live 假阳性告警

执行步骤：

- 使用已加载新模块的后台编辑器会话，对 `/Game/UnrealAssistantSmoke/SKM_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录 smoke 基线
- 基线由 `UnrealAssistant.CreateSkeletalMeshSmoke` 预先固定为 2 个 material slots、2 个 mesh-owned sockets，以及 3 个 LOD 各 2 个 render section 全部归属 `SmokeSlotA` 的 section 映射
- 在同一 `apply_patch` 请求里同时提交 exact `/sockets` 与 exact `/material_slots`：先执行根级 `dry_run=true`，再执行正式 `apply_patch`
- dry-run 后再次导出，确认 live 资产仍保持 `SmokeSlotA -> SmokeSlotB` 与 `SmokeSocketAlt + SmokeSocketBase` 基线不变
- 正式写回后执行 `get_audit(include_snapshots=true)`，确认 2 条结构 diff 与按层摘要都稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认 socket 集合与 material slot 顺序/section 归属都恢复到 smoke 基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/sockets` 与 Layer 1 `/bounds/positive_extension`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/bounds, /lods, /material_slots, /sockets]`
- `inspect_asset.declared_patch_roots = [/bounds, /lods, /material_slots, /sockets]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/sockets, /material_slots]`
- 基线导出结构抽样：`material_slot_count = 2`、`socket_count = 2`；`SmokeSlotA.sections = [[0,0],[0,1],[1,0],[1,1],[2,0],[2,1]]`，`SmokeSlotB.sections = []`
- 基线 socket 抽样：`SmokeSocketAlt -> pelvis`、`SmokeSocketBase -> root`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 2`
- `dry_run.result.after_preview_snapshot.defaults.socket_count = 3`
- `dry_run.result.preview_diff.changes[*].path = [/sockets, /material_slots]`
- `dry_run.result.preview_diff.changes[*].layer_id = [layer_2, layer_2]`
- dry-run 后再次导出确认 live 未变：仍为 `SmokeSlotA -> SmokeSlotB`、`SmokeSocketAlt + SmokeSocketBase`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 7d9ac5cf-4680-df3e-b445-e3a871d074d0`
- 正式写回后的结构抽样：socket 集合变为 `SmokeSocketAlt`、`SmokeSocketBase`、`SmokeSocketLive`；material slot 顺序变为 `SmokeSlotB -> SmokeSlotA`，且全部 render section 归属 `SmokeSlotB`
- `get_audit.success = true`
- `get_audit.result.count = 1`
- `get_audit.result.items[0].diff.changes[*].path = [/sockets, /material_slots]`
- `get_audit.result.items[0].diff.changes[*].layer_id = [layer_2, layer_2]`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- `revert_audit.result.audit_id = 38ffee49-4e4d-4a4e-9b87-58b327fdf5c7`
- `revert_audit.result.source_audit_id = 7d9ac5cf-4680-df3e-b445-e3a871d074d0`
- 回滚后的再次导出结果恢复到基线：`SmokeSlotA -> SmokeSlotB`、`SmokeSocketAlt + SmokeSocketBase`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`
- 混发拒绝信息明确要求 exact `/sockets|/material_slots` 与 Layer 1 `/bounds`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/...` 分开发送

结论：

- exact `/sockets` 与 exact `/material_slots` 已全部具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`SkeletalMesh` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `SkeletalMesh` 当前正式收口的 Layer 2 contract 是 exact `/sockets`、exact `/material_slots`；exact `/sockets` 只允许 mesh-owned sockets 并按名字 canonicalize，exact `/material_slots` 保留 slot 顺序并要求 render section 覆盖唯一完整
- 这两条 exact Layer 2 结构根必须与 Layer 1 `/bounds`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/...` 分开发送，混发会被显式拒绝

### 5.35X `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`PhysicsAsset` Layer 2 exact `/bodies`、exact `/constraints` 写能力验证

测试时间：

- `2026-03-27 00:35:31 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/PA_UnrealAssistantSmoke`

测试写入路径：

- exact `/bodies`
- exact `/constraints`

测试目的：

- 完成 `PhysicsAsset` Layer 2 contract 的正式结构写回路由，并验证 exact `/bodies`、exact `/constraints` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `PhysicsAsset` 的 Layer 2 contract 收口为“body 集合与 constraint 集合可整体替换，但只复用已物化对象并保持最终引用关系自洽”
- 验证 exact `/bodies|/constraints` 与 Layer 1 `/bodies/<body>/...`、`/constraints/<constraint>/...` 必须严格分开发送

执行步骤：

- 使用已加载新模块的后台编辑器会话，对 `/Game/UnrealAssistantSmoke/PA_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录 smoke 基线
- 基线由 `UnrealAssistant.CreatePhysicsAssetSmoke` 预先固定为 `22` 个 bodies、`23` 个 constraints，且 `foot_l.consider_for_bounds = true`、`spine_02.disable_collision = true`
- 在同一 `apply_patch` 请求里同时提交 exact `/bodies` 与 exact `/constraints`：先执行根级 `dry_run=true`，再执行正式 `apply_patch`
- 本轮结构补丁会从 `/bodies` 中移除 `hand_l`，从 `/constraints` 中移除同名 `hand_l` constraint，同时把保留条目 `foot_l.consider_for_bounds` 改为 `false`、`spine_02.disable_collision` 改为 `false`
- dry-run 后再次导出，确认 live 资产仍保持 `22 bodies / 23 constraints` 基线不变
- 正式写回后执行 `get_audit(include_snapshots=true)`，确认 2 条结构 diff 与按层摘要都稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认 body/constraint 集合、计数字段与保留条目字段都恢复到 smoke 基线
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/bodies` 与 Layer 1 `/bodies/foot_l/consider_for_bounds`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/bodies, /constraints]`
- `inspect_asset.declared_patch_roots = [/bodies, /constraints]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/bodies, /constraints]`
- 基线导出结构抽样：`body_count = 22`、`constraint_count = 23`；`hand_l` body 与 `hand_l` constraint 都存在；`foot_l.consider_for_bounds = true`；`spine_02.disable_collision = true`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 2`
- `dry_run.result.after_preview_snapshot.defaults.body_count = 21`
- `dry_run.result.after_preview_snapshot.defaults.constraint_count = 22`
- dry-run 后再次导出确认 live 未变：仍为 `22 bodies / 23 constraints`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = ed792dcd-4613-a8ce-3b29-f69f7d928d9a`
- 正式写回后的结构抽样：`body_count = 21`、`constraint_count = 22`；`hand_l` body 与 `hand_l` constraint 都已移除；`foot_l.consider_for_bounds = false`；`spine_02.disable_collision = false`
- `get_audit.success = true`
- `get_audit.result.count = 1`
- `get_audit.result.items[0].diff.changes[*].path = [/bodies, /constraints]`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- `revert_audit.result.audit_id = 1883359c-4c16-210d-3564-0f814c6ce29e`
- `revert_audit.result.source_audit_id = ed792dcd-4613-a8ce-3b29-f69f7d928d9a`
- 回滚后的再次导出结果恢复到基线：`22 bodies / 23 constraints`，且 `hand_l` body、`hand_l` constraint、`foot_l.consider_for_bounds = true`、`spine_02.disable_collision = true` 全部恢复
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`
- 混发拒绝信息明确要求 exact `/bodies|/constraints` 与 Layer 1 `/bodies/<body>/...`、`/constraints/<constraint>/...` 分开发送

结论：

- exact `/bodies` 与 exact `/constraints` 已全部具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`PhysicsAsset` 已从“Layer 1 可执行”推进到“Layer 2 active”
- `PhysicsAsset` 当前正式收口的 Layer 2 contract 是 exact `/bodies`、exact `/constraints`；exact `/bodies` 只复用已物化 body setup、按 body 名 canonicalize 并强制保持 primitive count 摘要一致，exact `/constraints` 只复用已物化 constraint template、按 `name + child_bone + parent_bone` canonicalize，并要求最终约束只引用最终 `/bodies` 内仍存在的 body
- 这两条 exact Layer 2 结构根必须与 Layer 1 `/bodies/<body>/...`、`/constraints/<constraint>/...` 分开发送，混发会被显式拒绝

### 5.35Y `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`World` Layer 2 exact `/streaming_levels` 写能力验证

测试时间：

- `2026-03-27 01:24:43 +08:00`

测试资产：

- `/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke`

测试写入路径：

- exact `/streaming_levels`

测试目的：

- 完成 `World` Layer 2 contract 的正式结构写回路由，并验证 exact `/streaming_levels` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `World` 的 Layer 2 contract 收口为“streaming level 集合可整体替换，且 exact 结构路由必须与 Layer 1 `/world_settings/...`、`/streaming_levels/<level>/properties/...` 分开发送”
- 验证 smoke 基线刷新逻辑可稳定重建 `2` 个 streaming levels，并确认完整数组替换会同步覆盖成员集合、load/visibility flags 与 level transform

执行步骤：

- 编译最新插件模块后，以后台无头编辑器启动 `UnrealAssistant.CreateWorldSmoke`，先把 `/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke` 的 smoke 基线固定到 persistent world + `W_UnrealAssistantSmoke_SubA` / `W_UnrealAssistantSmoke_SubB` 两个 streaming levels
- 使用已加载新模块的后台编辑器会话，对 `/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 Layer 2 路由激活并记录 smoke 基线
- 对 exact `/streaming_levels` 发起结构烟测：先执行根级 `dry_run=true`，将两条 baseline streaming levels 替换为“仅保留 `W_UnrealAssistantSmoke_SubB`，同时改写其 `should_be_loaded|should_be_visible|should_be_visible_in_editor = true` 与 transform”
- dry-run 后再次导出，确认 live 资产仍保持 `2` 个 streaming levels 的基线不变
- 再执行正式 `apply_patch`，随后执行 `get_audit(include_snapshots=true)`，确认结构 diff 与按层摘要稳定落在 `layer_2`
- 执行 `revert_audit` 并再次导出，确认 `SubA + SubB` 两条 streaming levels、计数字段与 baseline flags/transform 全部恢复
- 额外补一条混发拒绝验证：在同一次 `apply_patch` 中同时提交 exact `/streaming_levels` 与 Layer 1 `/world_settings/world_to_meters`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/world_settings, /streaming_levels]`
- `inspect_asset.declared_patch_roots = [/world_settings, /streaming_levels]`
- `inspect_asset.three_layer_model.status = active`
- `inspect_asset.three_layer_model.layers[layer_2].status = active`
- `inspect_asset.three_layer_model.layers[layer_2].active_route_patterns = [/streaming_levels]`
- 基线导出结构抽样：`level_count = 3`、`streaming_level_count = 2`；`streaming_levels = [W_UnrealAssistantSmoke_SubA, W_UnrealAssistantSmoke_SubB]`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.layer_summary.active_changed_layers = [layer_2]`
- `dry_run.result.layer_summary.layers[layer_2].changed_paths = [/streaming_levels]`
- dry-run 后再次导出确认 live 未变：仍为 `level_count = 3`、`streaming_level_count = 2`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = c1cfb4a5-4790-65f7-6036-74beb26e6fe4`
- 正式写回后的结构抽样：`level_count = 2`、`streaming_level_count = 1`；仅保留 `W_UnrealAssistantSmoke_SubB`，且其 `should_be_loaded = true`、`should_be_visible = true`、`should_be_visible_in_editor = true`、`level_transform.location = (-120, 85, 25)`、`rotation.yaw = -5`、`scale.x = 1.05`
- `get_audit.success = true`
- `get_audit.result.count = 1`
- `get_audit.result.items[0].diff.changes[*].path = [/streaming_levels]`
- `get_audit.result.items[0].diff.changes[*].layer_id = [layer_2]`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- `revert_audit.result.audit_id = 284da612-44cb-e28e-f538-37ae10b05aa9`
- `revert_audit.result.source_audit_id = c1cfb4a5-4790-65f7-6036-74beb26e6fe4`
- 回滚后的再次导出结果恢复到基线：`level_count = 3`、`streaming_level_count = 2`，且 `W_UnrealAssistantSmoke_SubA` / `W_UnrealAssistantSmoke_SubB` 的 baseline flags 与 transform 全部恢复
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`
- 混发拒绝信息明确要求 exact `/streaming_levels` 与 Layer 1 `/world_settings/...`、`/streaming_levels/<level>/properties/...` 分开发送

结论：

- exact `/streaming_levels` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`World` 已从“结构范围已定义”推进到“Layer 2 active”
- `World` 当前正式收口的 Layer 2 contract 是 exact `/streaming_levels`；该路由按完整数组替换执行、按 `package_name` canonicalize，并在引用现有 World 资产时物化新增 `ULevelStreamingDynamic`
- exact `/streaming_levels` 必须与 Layer 1 `/world_settings/...`、`/streaming_levels/<level>/properties/...` 分开发送，混发会被显式拒绝

### 5.35Z `build + inspect_asset + export_asset_json + apply_patch + get_audit + revert_audit`：`NiagaraSystem` Layer 2 exact `/emitters` 写能力验证

测试时间：

- `2026-03-27`

测试资产：

- `/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke`

测试写入路径：

- exact `/emitters`

测试目的：

- 补齐 `NiagaraSystem` 的第二条正式 Layer 2 结构写回路由，并验证 exact `/emitters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环
- 将 `NiagaraSystem` 的 Layer 2 contract 从“exact `/user_parameters` 可执行、`/emitters` declaration-only”推进到“exact `/emitters` + exact `/user_parameters` 均可执行”，同时明确 emitter 复制源约束与 Layer 1 混发拒绝规则

执行步骤：

- 先扩展 `NiagaraSystem` writer 与三层模型元数据：将 exact `/emitters` 接入正式 Layer 2 structure writer，并把 `supported_patch_roots` 与 `declared_patch_roots` 对齐到 `[/defaults, /fixed_bounds, /emitters, /user_parameters]`
- 重新执行 `F:\ue5\UE_5.6\Engine\Build\BatchFiles\Build.bat Pluging_Test_ProjectEditor Win64 Development e:\Users\saber\Desktop\Pluging_Test_Project\Pluging_Test_Project.uproject -WaitMutex -NoHotReloadFromIDE`
- 以后台模式启动 Unreal Editor：`-NoSplash -NullRHI -Unattended -NoSound -NoLoadingScreen -ExecCmds="UnrealAssistant.CreateNiagaraSystemSmoke"`
- 先对 `/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke` 执行 `inspect_asset` 与 `export_asset_json`，确认 exact `/emitters` 已进入 `supported_patch_roots`，并记录基线单发射器 `Fountain`
- 对 exact `/emitters` 发起真实结构烟测：把基线里的 `Fountain` 保留并改名为 `Layer2SmokeEmitterPrimary`、切换 `enabled = false`，同时复用导出的 `instance_object + version` 复制新增 `Layer2SmokeEmitterCopy`
- 先执行 `apply_patch(dry_run=true)` 验证结构预览、按层 diff 和计划变更数量；再执行正式 `apply_patch`
- 正式写回后再次导出，确认 emitter handle 集合已真实落盘；随后执行 `get_audit(include_snapshots=true)` 读取按层审计摘要、diff 路径和前后快照
- 最后执行 `revert_audit`，再次导出确认 `/emitters` 已恢复到单发射器 `Fountain` 基线
- 额外补一条混发拒绝验证：在同一 `apply_patch(dry_run=true)` 请求里同时提交 exact `/emitters` 与 Layer 1 `/defaults/random_seed`，确认返回 `INVALID_REQUEST`

关键结果：

- `inspect_asset.supported_patch_roots = [/defaults, /fixed_bounds, /emitters, /user_parameters]`
- `inspect_asset.declared_patch_roots = [/defaults, /fixed_bounds, /emitters, /user_parameters]`
- 基线导出结果：`emitters = [Fountain]`
- `dry_run.success = true`
- `dry_run.warnings = []`
- `dry_run.result.planned_change_count = 1`
- `dry_run.result.preview_diff.changes[0].path = /emitters`
- `apply_patch.success = true`
- `apply_patch.warnings = []`
- `apply_patch.result.audit_id = 0bb8b4c4-470d-99a6-515d-6a878ec9b322`
- 正式写回后的结构抽样：`emitters = [Layer2SmokeEmitterPrimary, Layer2SmokeEmitterCopy]`；其中 `Layer2SmokeEmitterPrimary.enabled = false`，新增副本 `Layer2SmokeEmitterCopy.enabled = true`
- 正式写回后的 id 抽样：保留匹配到现有 handle 的 `Layer2SmokeEmitterPrimary.id = 71e025f7-49a6-4554-fd50-5f98775debc0`，新增副本生成新 handle id `168da0eb-43f8-0b8c-4eaa-0c82c2b282d3`
- `get_audit.success = true`
- `get_audit.result.items[0].layer_summary.active_changed_layers = [layer_2]`
- `get_audit.result.items[0].diff.changes[0].path = /emitters`
- `revert_audit.success = true`
- `revert_audit.warnings = []`
- `revert_audit.result.audit_id = 06d9d83b-42ae-d456-f5b3-b6a705118f22`
- `revert_audit.result.source_audit_id = 0bb8b4c4-470d-99a6-515d-6a878ec9b322`
- 回滚后的再次导出结果：`emitters = [Fountain]`
- 混发拒绝结果：`apply_patch.success = false`、`errors[0].code = INVALID_REQUEST`

结论：

- exact `/emitters` 已具备 `dry_run -> 正式写入 -> 审计 -> 回滚 -> 导出复查` 的完整链路，`NiagaraSystem` 已从“Layer 2 partial”推进到“Layer 2 active”
- `NiagaraSystem` 当前正式收口的 Layer 2 contract 为 exact `/emitters` 与 exact `/user_parameters`；其中 exact `/emitters` 按完整数组替换执行，新增条目当前要求复用导出的 `instance_object` 或 `source_emitter` 之一并提供稳定 `version`
- exact `/emitters|/user_parameters` 必须与 Layer 1 `/defaults`、`/fixed_bounds` 分开发送，混发会被显式拒绝
