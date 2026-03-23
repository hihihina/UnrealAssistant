# Unreal AI Asset Bridge 智能体使用指南

## 1. 文档目的

本文档面向通过本地 HTTP 接口调用 UnrealAssistant 插件的智能体。

目标：

- 让智能体知道当前插件已经实现了哪些命令
- 让智能体知道应该按什么顺序调用这些命令
- 让智能体知道不同资源会返回什么层级的导出结果
- 让智能体知道当前仍然是“读能力优先”阶段，不要假设已经具备写能力

本文档会随着插件功能更新持续维护。

## 2. 当前阶段定位

当前插件处于“读能力闭环扩展版”阶段。

已经可用：

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`

当前重点：

- 发现资源
- 判断资源桥接能力
- 导出稳定 JSON 供智能体理解
- 区分深度结构化导出、摘要结构化导出、通用兜底导出

当前尚未实现：

- `create_asset`
- `duplicate_asset`
- `apply_patch`
- `compile_asset`
- `save_asset`
- 审计回滚相关正式命令

因此，当前智能体应把插件视为“资源发现 + 资源阅读 + 结构化导出工具”，而不是“资源修改工具”。

## 3. 接口入口

默认本地地址：

- `http://127.0.0.1:31337`

路由：

- `GET /api/v1/ping`
- `POST /api/v1/command`

默认鉴权：

- 默认不需要 Token
- 若项目启用了 Token，则请求头需要带上 `X-UnrealAssistant-Token`

## 4. 请求格式

所有命令请求都使用 JSON 对象。

推荐格式：

```json
{
  "request_id": "optional-client-id",
  "command": "list_assets",
  "dry_run": false,
  "payload": {}
}
```

字段说明：

- `request_id`
  可选。若未提供，插件会自动生成。
- `command`
  必填。命令名。
- `dry_run`
  当前阶段大多数读命令会忽略此字段，但建议保留协议兼容性。
- `payload`
  可选对象。建议始终传对象，而不是省略或传其他类型。

## 5. 响应格式

统一响应结构：

```json
{
  "request_id": "...",
  "success": true,
  "summary": "...",
  "result": {},
  "errors": [],
  "warnings": []
}
```

智能体应遵循以下规则：

- 先检查 `success`
- 再读取 `errors`
- 成功后只消费 `result`
- 不要只根据 `summary` 判断成功失败

## 6. 推荐工作流

### 6.1 通用工作流

推荐顺序：

1. 调用 `ping`
2. 调用 `list_assets` 找候选资源
3. 调用 `inspect_asset` 判断导出能力
4. 调用 `export_asset_json` 获取结构化内容

### 6.2 智能体必须读取的能力字段

对 `inspect_asset` 的结果，至少要读取：

- `is_supported`
- `asset_type`
- `export_profile`
- `supported_export_modes`
- `supported_patch_roots`
- `capabilities.can_patch`

其中：

- `is_supported=true` 表示当前资源可以被桥接层导出
- `export_profile` 决定导出深度
- `supported_patch_roots` 为空时，表示当前仅支持读取，不应构造写入计划
- `supported_patch_roots` 非空时，表示该类型已经具备“面向未来写回”的稳定路径设计，但不代表桥接层已经提供正式 `apply_patch` 命令

### 6.3 不推荐行为

当前阶段不要：

- 跳过 `inspect_asset` 就直接解释 `export_asset_json`
- 把所有资源都当成 Blueprint 或 Montage 处理
- 要求插件直接修改 `.uasset`
- 假设插件已经支持任意 Blueprint Graph 编辑

## 7. 命令说明

### 7.1 `ping`

作用：

- 判断插件是否在线
- 获取服务模式、端口、可用命令列表

### 7.2 `list_assets`

作用：

- 基于资源注册表列出资源摘要

推荐输入字段：

- `package_roots`
- `class_paths`
- `name_contains`
- `tags`
- `recursive`
- `limit`

返回重点：

- `asset_path`
- `object_path`
- `asset_name`
- `asset_class`
- `package_path`
- `tags`

使用建议：

- 如果已知资源类型，尽量传 `class_paths`
- `limit` 建议控制在需要的最小范围
- 先用 `list_assets` 拿真实 `asset_path`，不要手写猜测路径

### 7.3 `inspect_asset`

作用：

- 获取单个资源的元数据摘要
- 判断资源在桥接层中的导出档位

必填输入：

- `asset_path`

返回重点：

- `asset_class`
- `is_supported`
- `asset_type`
- `export_profile`
- `supported_export_modes`
- `supported_patch_roots`
- `capabilities`

`export_profile` 当前可能值：

- `deep_structured`
- `summary_structured`
- `generic`

使用建议：

- 总是在调用 `export_asset_json` 之前先调用它
- 如果 `export_profile=deep_structured`，可以对导出结构做更深入的语义理解
- 如果 `export_profile=summary_structured`，应把结果视为“可读摘要”，而不是可写快照
- 如果 `export_profile=generic`，应优先消费元数据和 Asset Registry tags，不要假设存在类型专用字段
- 即使 `capabilities.can_patch=true`，当前阶段也仍应把结果理解为“可生成修改计划的结构化快照”，而不是“桥接层已经能直接写回”

### 7.4 `export_asset_json`

作用：

- 将支持的资源导出为稳定 JSON

必填输入：

- `asset_path`

可选输入：

- `export_mode`

当前支持：

- `metadata_only`
- `editable_view`
- `bridge_full`

返回重点：

- `asset_type`
- `export_mode`
- `export_json`

注意：

- `export_json` 是字符串形式的 JSON，需要再做一次 JSON 解析
- 智能体不应把它当普通文本处理，应该先反序列化
- `editable_view` 与 `bridge_full` 在只读资源类型上通常返回相同结构，不代表当前资源可编辑

## 8. 当前支持的导出档位

### 8.1 深度结构化导出 `deep_structured`

适用类型：

- `Blueprint`
- `AnimMontage`
- `AnimBlueprint`
- `ControlRigBlueprint`
- `LevelSequence`
- `Texture2D`
- `TextureRenderTarget2D`
- `Material`
- `MaterialFunction`
- `MaterialParameterCollection`
- `MaterialInstance`
- `StaticMesh`
- `SkeletalMesh`
- `Skeleton`
- `AnimSequence`
- `BlendSpace`
- `CurveFloat`
- `CurveLinearColor`
- `BehaviorTree`
- `BlackboardData`
- `StateTree`
- `InputAction`
- `InputMappingContext`
- `DataAsset`
- `PrimaryDataAsset`
- `World`
- `PhysicsAsset`
- `WidgetBlueprint`
- `NiagaraEmitter`
- `NiagaraParameterCollection`
- `NiagaraSystem`：`defaults`、`fixed_bounds`、`emitters`、`user_parameters`
- `LevelSequence`：`defaults.playback`、`defaults.counts`、`bindings`、`tracks`、`folders`、`marked_frames`、`editor_state`

特点：

- 字段是为桥接层手工设计的稳定结构
- 输出更接近“可供未来写回”的桥接快照
- `inspect_asset` 会返回非空 `supported_patch_roots`
- 当前这些 patch roots 的意义是“修改意图可落在这些稳定路径上”，不代表桥接层已经具备正式写回执行命令

#### Blueprint 当前可读取

- 基础元数据
- 默认值 `defaults`
- Blueprint 新定义变量默认值 `variables`
- 组件信息 `components`
- 常见组件属性白名单字段
- `graphs` 下的 `ubergraph_pages`、`function_graphs`、`delegate_signature_graphs`、`macro_graphs`
- 图表内节点、pin、links 与节点级语义细节
- 编辑器状态 `editor_state`

#### AnimMontage 当前可读取

- 基础元数据
- 默认值 `defaults`
- `sections`
- `notifies`

#### AnimBlueprint 当前可读取

- 基础元数据
- 默认值 `defaults`
- Blueprint 变量默认值 `variables`
- 动画蓝图同步组与父节点资产覆盖 `animation`
- 图表清单、节点、pin、links、递归子图与接口信息 `graphs`
- 状态机图、状态过渡前后状态、Transition Rule 图路径
- 编辑器状态 `editor_state`

#### ControlRigBlueprint 当前可读取

- 基础元数据
- 默认值 `defaults`
- RigVM 成员变量 `variables`
- 层级元素与变换快照 `hierarchy`
- 模块引用与模块连接信息 `modules`
- RigVM 图表、节点、连线与局部变量摘要 `graphs`
- 编辑器状态 `editor_state`

#### WidgetBlueprint 当前可读取

- 基础元数据
- 默认值 `defaults`
- Widget Blueprint 变量默认值 `variables`
- `widget_tree` 下的控件层级、父子关系与命名
- 每个控件的 `slot`，包括 slot 类、父子指向、索引与稳定化布局字段 `layout`
- 常见容器 slot 的布局语义，如 `CanvasPanelSlot`、`OverlaySlot`、`BorderSlot`、`SizeBoxSlot`、`GridSlot`
- 控件自身与 slot 自身的可编辑反射属性 `properties`
- `bindings`
- `animations`
- `graphs` 下的 `ubergraph_pages`、`function_graphs`、`delegate_signature_graphs`、`macro_graphs`
- 图表内节点、pin、links 与递归子图
- 编辑器状态 `editor_state`

#### 其他深度结构化类型当前可读取

- `Texture2D`：`defaults`、`compression`、`sampling`
- `TextureRenderTarget2D`：`defaults`、`sampling`、`editor_state`
- `Material`：`defaults`、`usage`、`dependencies`、`parameters`、`graph`、`editor_state`
- `MaterialFunction`：`defaults`、`dependencies`、`parameters`、`interface`、`graph`、`editor_state`
- `MaterialParameterCollection`：`defaults`、`parameters`、`editor_state`
- `MaterialInstance`：`parent`、`defaults`、`base_property_overrides`、`parameter_overrides`
- `StaticMesh`：`defaults`、`bounds`、`lods`、`material_slots`、`sockets`、`collision`
- `SkeletalMesh`：`defaults`、`bounds`、`lods`、`material_slots`、`sockets`、`morph_targets`
- `Skeleton`：`bones`、`virtual_bones`、`sockets`、`animation_notifies`、`compatible_skeletons`
- `AnimSequence`：`defaults`、`additive`、`root_motion`、`bone_tracks`、`float_curves`、`attributes`、`sync_markers`、`notifies`
- `BlendSpace`：`defaults`、`axis_settings`、`samples`
- `CurveFloat`：`defaults`、`keys`、`editor_state`
- `CurveLinearColor`：`defaults`、`adjustments`、`curves`、`editor_state`
- `BehaviorTree`：`defaults`、`blackboard`、`root_decorators`、`root_decorator_logic`、`tree`、`editor_state`
- `BlackboardData`：`parent`、`defaults`、`keys`、`parent_keys`、`editor_state`
- `StateTree`：`defaults`、`schema`、`parameters`、`context_data`、`external_data`、`evaluators`、`global_tasks`、`bindings`、`states`、`runtime_summary`、`editor_state`
- `InputAction`：`defaults`、`player_mappable_settings`、`triggers`、`modifiers`、`runtime_summary`、`editor_state`
- `InputMappingContext`：`defaults`、`input_mode_filter`、`mappings`、`runtime_summary`、`editor_state`
- `DataAsset`：`defaults`、`primary_asset`、`properties`、`editor_state`
- `PrimaryDataAsset`：`defaults`、`primary_asset`、`properties`、`editor_state`
- `World`：`defaults`、`world_settings`、`streaming_levels`
- `PhysicsAsset`：`defaults`、`bodies`、`constraints`
- `WidgetBlueprint`：`defaults`、`variables`、`widget_tree`（控件树、slot 布局、控件与 slot 属性）、`bindings`、`animations`、`graphs`、`editor_state`
- `NiagaraEmitter`：`defaults`、`fixed_bounds`、`versioning`、`scripts`、`dependencies`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings`、`editor_state`
- `NiagaraParameterCollection`：`defaults`、`parameters`、`default_instance`、`editor_state`
- `NiagaraSystem`：`defaults`、`fixed_bounds`、`emitters`、`user_parameters`
- `LevelSequence`：`defaults.playback`、`defaults.counts`、`bindings`、`tracks`、`folders`、`marked_frames`、`editor_state`

### 8.2 摘要结构化导出 `summary_structured`

当前版本暂无专用类型。

特点：

- 这是保留给未来中间档导出的协议档位
- 适合智能体理解资源用途、引用关系、关键配置
- 当前仍应视为只读导出，不应推导为可写接口

### 8.3 通用兜底导出 `generic`

适用类型：

- 其他尚未做类型专用摘要的资源

常见示例：

- `EnvQuery`
- `PrimaryAssetLabel`
- `SoundCue`

特点：

- 一定会返回基础元数据
- 会返回 `asset_registry_tags`
- 在资源能加载时，会返回 `object_summary`
- 智能体不应假设存在 Blueprint、Montage、Mesh 等专用字段

## 9. 智能体调用策略建议

### 9.1 目标是“理解资源”

建议流程：

1. `list_assets`
2. `inspect_asset`
3. 读取 `export_profile`
4. 再调用 `export_asset_json`

### 9.2 目标是“挑选合适资源”

建议先用 `class_paths` 缩小范围，例如：

- Blueprint：`/Script/Engine.Blueprint`
- AnimMontage：`/Script/Engine.AnimMontage`
- AnimBlueprint：`/Script/Engine.AnimBlueprint`
- ControlRigBlueprint：`/Script/ControlRigDeveloper.ControlRigBlueprint`
- LevelSequence：`/Script/LevelSequence.LevelSequence`
- CurveFloat：`/Script/Engine.CurveFloat`
- CurveLinearColor：`/Script/Engine.CurveLinearColor`
- BehaviorTree：`/Script/AIModule.BehaviorTree`
- BlackboardData：`/Script/AIModule.BlackboardData`
- StateTree：`/Script/StateTreeModule.StateTree`
- InputAction：`/Script/EnhancedInput.InputAction`
- InputMappingContext：`/Script/EnhancedInput.InputMappingContext`
- DataAsset 子类示例：`/Script/Engine.TextureCollection`
- PrimaryDataAsset 子类示例：`/Script/Engine.PrimaryAssetLabel`
- NiagaraEmitter：`/Script/Niagara.NiagaraEmitter`
- NiagaraParameterCollection：`/Script/Niagara.NiagaraParameterCollection`
- NiagaraSystem：`/Script/Niagara.NiagaraSystem`
- Texture2D：`/Script/Engine.Texture2D`
- TextureRenderTarget2D：`/Script/Engine.TextureRenderTarget2D`
- MaterialFunction：`/Script/Engine.MaterialFunction`
- MaterialParameterCollection：`/Script/Engine.MaterialParameterCollection`
- StaticMesh：`/Script/Engine.StaticMesh`
- SkeletalMesh：`/Script/Engine.SkeletalMesh`
- World：`/Script/Engine.World`

说明：

- `DataAsset` 与 `PrimaryDataAsset` 是按“继承关系”识别的深度结构化类型，`list_assets` 时应填写实际子类路径，而不是泛指基类

### 9.3 目标是“为未来写入做准备”

建议流程：

1. `inspect_asset`
2. 检查 `capabilities.can_patch`
3. 检查 `supported_patch_roots`
4. 仅当两者明确可用时，才围绕导出 JSON 形成修改计划

当前注意：

- 新增的深度结构化资源类型现在大多会返回 `can_patch=true`
- 这些 `supported_patch_roots` 代表“修改计划可落点”，不是“桥接层已经具备正式写回命令”
- 当前仍然没有正式 `apply_patch` / `save_asset` / `compile_asset` 命令

## 10. 错误处理建议

如果请求失败：

- 先看 `errors[*].code`
- 再看 `errors[*].hint`
- 不要只依赖 `summary`

常见错误：

- `INVALID_REQUEST`
  说明请求 JSON 结构或字段类型不正确
- `ASSET_NOT_FOUND`
  说明路径错误，应重新通过 `list_assets` 获取
- `ASSET_LOAD_FAILED`
  说明资源在注册表中存在，但当前无法正常加载
- `UNSUPPORTED_ASSET`
  当前版本理论上很少出现，因为未知类型会走 `generic` 兜底；若出现，优先检查资源是否解析正确

## 11. 当前最佳实践

- 先用 `list_assets` 获取真实路径，不要手写猜测路径
- 总是把 `export_json` 当成 JSON 字符串再次解析
- 总是先看 `inspect_asset.export_profile`，再决定后续理解策略
- 对 `generic` 导出，只消费稳定元数据和 tags，不要脑补不存在的专用结构
- 对 `summary_structured` 导出，优先用于理解资源用途、依赖和配置
- 对 `deep_structured` 导出，可以形成精确到 patch root 的修改计划，但当前默认仍不做“桥接层已可直接写回”的假设

## 12. 文档维护规则

当插件新增以下任一能力时，本文档必须同步更新：

- 新命令
- 新的 `export_profile`
- 新的结构化资源类型
- 某个资源类型的导出字段明显扩展
- 任意正式写能力

更新时至少检查以下内容是否同步：

- 第 2 节“当前阶段定位”
- 第 7 节“命令说明”
- 第 8 节“当前支持的导出档位”
- 第 9 节“智能体调用策略建议”
- 第 12 节“文档维护规则”
