# Unreal AI Asset Bridge 技术设计文档

状态：Draft v0.1  
项目代号：UnrealAssistant  
适用宿主：Unreal Engine 5.6 Editor 项目  
对应规格：[Unreal_AI_Asset_Bridge_Function_Spec_CN.md](./Unreal_AI_Asset_Bridge_Function_Spec_CN.md)

## 1. 文档目标

本文档用于将功能规格收敛为可实现的技术方案，明确：

- MVP 阶段的默认技术选型
- 插件模块划分与源码目录结构
- 请求协议、导出模型、Patch 模型、审计模型
- 每个功能命令的具体实现方式
- Blueprint 与 AnimMontage 两类核心资产的读写实现路线
- Undo、审计、回滚、UI、测试与迭代顺序

本文档不是最终 API 文档，而是实现阶段的设计基线。后续编码、测试、接口联调应以本文档为准。

补充说明：

- 本文档负责“怎么实现”，不负责“当前先做哪个资产”。
- 当前逐资产开发顺序以 [Layer1层工程文档.md](./Layer1层工程文档.md) 为准。
- 单个资产的三层归属、真实导出块和当前初始化状态，以 [Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md](./Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md) 为准。

## 2. 设计结论

为避免在实现前长期停留在开放问题上，MVP 阶段直接采用以下默认方案。

### 2.1 总体定位

- 插件为 `Editor Only` 插件，不提供 Runtime 运行时功能。
- 所有资产修改均在 Unreal Editor / UnrealEditor-Cmd 进程内，通过 Unreal Engine API 执行。
- 插件的主要入口是机器接口，UI 只承担调试、审计查看和人工兜底作用。

### 2.2 对规格中开放问题的收敛

1. 在线传输方式  
   选择：`本地 HTTP + 单请求统一 JSON 协议`  
   原因：对外部 AI、脚本和命令行最友好；UE 5.6 自带 `HTTPServer` 模块；调试成本最低。

2. 批处理与兜底方式  
   选择：`Commandlet + RequestFile/ResponseFile`  
   原因：天然适配 `UnrealEditor-Cmd.exe`；不依赖常驻服务；适合 CI 与离线执行。

3. 审计存储格式  
   选择：`扁平 JSON 文件`  
   原因：实现简单、可直接检查、易于 diff 和备份；MVP 不引入 SQLite。

4. Patch 模型  
   选择：`自定义结构化 Patch，语义上参考 RFC6902，但路径绑定桥接模型而不是原始 JSON 结构`  
   原因：桥接路径必须支持组件 ID、变量名、只读字段限制和类型校验，不能直接照搬原始 RFC6902。

5. MVP Blueprint 导出深度  
   选择：`默认值 + 变量默认值 + 组件模板 + 选定元数据`  
   原因：这是规格中“可读、可 diff、可回写”的最小闭环，同时覆盖碰撞配置场景。

6. 回滚粒度  
   选择：`完整的“支持范围内快照”回滚`  
   原因：实现稳定、语义清晰；先不做任意子树精确回滚。

### 2.3 MVP 非目标

以下内容保持非目标，设计中不预留复杂实现：

- 任意 Blueprint Graph 的双向编辑
- 通用任意 UObject 序列化
- 多用户并发协同编辑
- 默认开放到局域网或互联网
- 删除资产
- 复杂 Montage Section/Notify 批量改写

## 3. 插件形态与源码结构

### 3.1 UE 模块设计

MVP 采用“少模块、强分层”的策略：物理上尽量少拆分 UE 模块，逻辑上明确分层。

建议模块：

1. `UnrealAssistant`  
   类型：`Editor`  
   责任：主插件模块，包含传输层、调度层、资产适配器、审计、UI。

2. `UnrealAssistantTests`  
   类型：`Developer` 或 `Editor`  
   责任：自动化测试、回归测试、命令行烟测。

理由：

- MVP 中 HTTP、Commandlet、Blueprint 修改、UI 都依赖 Editor API。
- 过早拆成多个 UE 模块会增加 `Build.cs` 和加载时序复杂度。
- 分层通过目录、接口和服务对象保证，而不是依赖过多物理模块。

### 3.2 建议目录

```text
Plugins/UnrealAssistant/
  UnrealAssistant.uplugin
  Unreal_AI_Asset_Bridge_Function_Spec_CN.md
  Unreal_AI_Asset_Bridge_Technical_Design_CN.md
  Source/
    UnrealAssistant/
      UnrealAssistant.Build.cs
      Public/
        UnrealAssistantModule.h
        Settings/UnrealAssistantSettings.h
        Protocol/UnrealAssistantProtocolTypes.h
        Protocol/UnrealAssistantErrorTypes.h
      Private/
        UnrealAssistantModule.cpp
        Settings/
        Transport/
          UnrealAssistantHttpServer.cpp
          UnrealAssistantCommandlet.cpp
          UnrealAssistantFileRequestRunner.cpp
        Protocol/
          UnrealAssistantJsonSerializer.cpp
        Application/
          UnrealAssistantService.cpp
          UnrealAssistantCommandDispatcher.cpp
          Commands/
        Assets/
          UnrealAssistantAssetResolver.cpp
          UnrealAssistantAssetRegistryQuery.cpp
          Adapters/
            IUnrealAssistantAssetAdapter.h
            UnrealAssistantBlueprintAdapter.cpp
            UnrealAssistantAnimMontageAdapter.cpp
          Patch/
            UnrealAssistantPatchParser.cpp
            UnrealAssistantPatchValidator.cpp
            UnrealAssistantPatchExecutor.cpp
        Audit/
          UnrealAssistantAuditStore.cpp
          UnrealAssistantRollbackService.cpp
        UI/
          SUnrealAssistantConsole.cpp
          SUnrealAssistantRequestList.cpp
          SUnrealAssistantAuditList.cpp
    UnrealAssistantTests/
      ...
```

### 3.3 Build.cs 关键依赖

`UnrealAssistant.Build.cs` 建议最少依赖：

- `Core`
- `CoreUObject`
- `Engine`
- `Projects`
- `Json`
- `JsonUtilities`
- `Slate`
- `SlateCore`
- `ToolMenus`
- `AssetRegistry`
- `AssetTools`
- `UnrealEd`
- `Kismet`
- `KismetCompiler`
- `BlueprintGraph`
- `SubobjectDataInterface`
- `HTTPServer`
- `DeveloperSettings`
- `MessageLog`

按需补充：

- `EditorSubsystem`
- `EditorFramework`
- `WorkspaceMenuStructure`
- `WorkspaceMenuStructureModule`
- `ApplicationCore`

## 4. 核心分层设计

### 4.1 传输层

责任：

- 接收外部请求
- 完成鉴权、基础协议解析、统一响应包装
- 将执行切回 Game Thread
- 将结果返回给 HTTP、Commandlet 或文件调用方

实现对象：

- `FUnrealAssistantHttpServer`
- `UUnrealAssistantCommandlet`
- `FUnrealAssistantFileRequestRunner`

### 4.2 桥接层

责任：

- 反序列化请求
- 路由命令
- 校验输入
- 解析 Patch
- 生成 preview diff
- 组织审计数据

实现对象：

- `FUnrealAssistantService`
- `FUnrealAssistantCommandDispatcher`
- `FUnrealAssistantJsonSerializer`
- `FUnrealAssistantPatchParser`
- `FUnrealAssistantPatchValidator`
- `FUnrealAssistantPatchExecutor`

### 4.3 Unreal 执行层

责任：

- 查询资产
- 加载资产
- 导出桥接 JSON
- 修改 Blueprint/Montage
- 编译、保存、刷新注册表
- 恢复快照

实现对象：

- `FUnrealAssistantAssetResolver`
- `IUnrealAssistantAssetAdapter`
- `FUnrealAssistantBlueprintAdapter`
- `FUnrealAssistantAnimMontageAdapter`
- `FUnrealAssistantRollbackService`

### 4.4 审计与 UI 层

责任：

- 落盘审计记录
- 查询审计
- 回滚入口
- 显示服务状态和请求历史

实现对象：

- `FUnrealAssistantAuditStore`
- `SUnrealAssistantConsole`

## 5. 运行模式设计

### 5.1 Editor 常驻服务模式

启动方式：

- 插件在 `PostEngineInit` 阶段启动
- 若设置 `bAutoStartHttpServer=true`，则自动绑定本地端口

行为：

- 提供 HTTP 接口
- 使用当前编辑器会话的事务系统
- UI Tab 中展示请求与审计状态

适用场景：

- AI 助手持续调用
- 人机协作迭代调试

### 5.2 Commandlet 模式

启动方式：

```text
UnrealEditor-Cmd.exe <Project>.uproject -run=UnrealAssistant -RequestFile="..." -ResponseFile="..."
```

行为：

- 单次执行一个请求
- 不启动 HTTP 服务
- 适合批处理、脚本链路、CI 烟测

适用场景：

- 自动化任务
- 离线修复
- 兜底执行

### 5.3 文件请求模式

文件请求模式不是额外开常驻轮询进程，而是复用 Commandlet：

- 输入：一个 JSON 请求文件
- 输出：一个 JSON 响应文件

这样实现最简单，也最符合“本地 JSON 请求文件兜底模式”的规格要求。

## 6. 配置设计

使用 `UDeveloperSettings` 暴露插件配置，类名建议为 `UUnrealAssistantSettings`。

建议配置项：

- `bAutoStartHttpServer`
- `HttpPort`
- `HttpBindAddress`
- `AuthToken`
- `bRequireAuthToken`
- `bAutoCompileBlueprints`
- `bAutoSaveOnApply`
- `bAllowRollback`
- `AuditRootRelativePath`
- `RecentRequestLimit`
- `AllowedPackageRoots`
- `bEnableDebugTab`

默认值建议：

- `HttpBindAddress = 127.0.0.1`
- `bRequireAuthToken = false`
- `bAutoCompileBlueprints = true`
- `bAutoSaveOnApply = false`
- `AllowedPackageRoots = ["/Game"]`

说明：

- `AllowedPackageRoots` 是重要安全限制。MVP 默认只允许编辑 `/Game` 下资产，不允许写 `/Engine` 和其他插件内容。
- `bAutoSaveOnApply=false` 更安全，先允许 AI 改动和编译，通过事务和审计可回退；后续可按项目需要打开自动保存。

## 7. 协议与数据结构

### 7.1 请求结构

统一请求结构：

```json
{
  "request_id": "uuid-or-empty",
  "command": "apply_patch",
  "dry_run": false,
  "payload": {}
}
```

规则：

- 若 `request_id` 为空，插件自动生成 UUID。
- `command` 为字符串枚举。
- `dry_run` 默认 `false`。
- `payload` 由具体命令决定。

### 7.2 响应结构

统一响应结构：

```json
{
  "request_id": "uuid",
  "success": true,
  "summary": "Patch applied successfully.",
  "result": {},
  "errors": [],
  "warnings": []
}
```

补充字段约定：

- `result.duration_ms`
- `result.command`
- `result.asset_path`
- `result.compile_result`
- `result.save_result`
- `result.preview_diff`

### 7.3 错误结构

错误对象：

```json
{
  "code": "INVALID_PATCH_PATH",
  "message": "Path /components/Foo/properties/bar is not writable.",
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "path": "/components/Foo/properties/bar",
  "hint": "Use export_asset_json first to inspect writable fields."
}
```

建议错误码：

- `INVALID_REQUEST`
- `AUTH_FAILED`
- `ASSET_NOT_FOUND`
- `UNSUPPORTED_ASSET_TYPE`
- `INVALID_PACKAGE_PATH`
- `NAME_CONFLICT`
- `INVALID_PATCH_PATH`
- `UNSUPPORTED_OPERATION`
- `TYPE_MISMATCH`
- `READ_ONLY_FIELD`
- `COMPILE_FAILED`
- `SAVE_FAILED`
- `AUDIT_NOT_FOUND`
- `ROLLBACK_FAILED`
- `INTERNAL_ERROR`

### 7.4 审计结构

每次正式写操作生成一份 JSON 审计记录，推荐字段：

```json
{
  "audit_id": "uuid",
  "request_id": "uuid",
  "timestamp_utc": "2026-03-22T09:30:12Z",
  "command": "apply_patch",
  "operation": "update_asset",
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "asset_class": "/Script/Engine.Blueprint",
  "mode": "editor_http",
  "user": "saber",
  "machine": "DESKTOP-XXXX",
  "dry_run": false,
  "before_snapshot": {},
  "after_snapshot": {},
  "diff": {
    "changes": []
  },
  "compile_result": {},
  "save_result": {},
  "status": "success",
  "errors": [],
  "warnings": []
}
```

落盘目录：

```text
Saved/UnrealAIAudit/YYYY-MM-DD/<timestamp>_<request_id>.json
```

MVP 不建立数据库。`get_audit` 通过扫描目录并缓存头部信息实现。

### 7.5 最近请求记录

内存中维护最近请求环形缓冲区，用于 UI 展示和调试：

- `request_id`
- `command`
- `mode`
- `asset_path`
- `start_time`
- `duration_ms`
- `status`
- `summary`

## 8. 桥接 JSON 设计

### 8.1 设计原则

- JSON 不是 UObject 原始镜像
- 仅暴露桥接层明确支持且可安全回写的字段
- 字段命名统一为 `snake_case`
- 字段顺序稳定
- 数组顺序稳定
- 可编辑字段与只读字段显式分离

### 8.2 导出模型的稳定性策略

稳定性要求通过以下策略保证：

1. 手写序列化顺序  
   不使用完全自动的 `FJsonObjectConverter` 直接输出导出模型，而是使用显式写字段顺序的序列化器。

2. 排序规则固定  
   - 组件按 `id` 排序
   - 变量按变量名排序
   - Tags 默认按字典序排序

3. 只暴露支持字段  
   避免导出瞬态、噪声大、难回写的编辑器内部状态。

4. 组件寻址基于稳定 ID  
   Patch 路径使用组件 `id`，而不是数组下标。

### 8.3 Blueprint 导出结构

建议 Blueprint 导出结构：

```json
{
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "asset_type": "Blueprint",
  "package_path": "/Game/ThirdPerson/Blueprints",
  "asset_name": "BP_Hero",
  "metadata": {
    "asset_class": "/Script/Engine.Blueprint",
    "generated_class": "/Game/ThirdPerson/Blueprints/BP_Hero.BP_Hero_C",
    "parent_class": "/Script/Engine.Character",
    "compile_status": "UpToDate"
  },
  "defaults": {
    "tags": [],
    "actor_hidden_in_game": false
  },
  "variables": {
    "move_speed": {
      "type": "float",
      "default_value": 600.0
    }
  },
  "components": [
    {
      "id": "CapsuleComponent",
      "display_name": "CapsuleComponent",
      "class": "/Script/Engine.CapsuleComponent",
      "origin": "native_inherited",
      "properties": {
        "generate_overlap_events": true,
        "collision_enabled": "QueryAndPhysics",
        "collision_profile_name": "Pawn"
      }
    }
  ],
  "editor_state": {
    "is_dirty": false
  }
}
```

字段约束：

- `metadata` 只读
- `editor_state` 只读
- `defaults` 可写
- `variables.*.default_value` 可写
- `components[*].properties.*` 按白名单可写

### 8.4 AnimMontage 导出结构

建议 AnimMontage 导出结构：

```json
{
  "asset_path": "/Game/Animations/AM_Attack",
  "asset_type": "AnimMontage",
  "package_path": "/Game/Animations",
  "asset_name": "AM_Attack",
  "metadata": {
    "asset_class": "/Script/Engine.AnimMontage",
    "skeleton": "/Game/Characters/Hero/SK_Hero_Skeleton"
  },
  "defaults": {
    "rate_scale": 1.0,
    "enable_auto_blend_out": true,
    "blend_in": {
      "blend_time": 0.25
    },
    "blend_out": {
      "blend_time": 0.2
    }
  },
  "sections": [
    {
      "name": "Default",
      "start_time": 0.0,
      "next_section": ""
    }
  ],
  "notifies": [
    {
      "name": "Footstep",
      "time": 0.42
    }
  ]
}
```

MVP 中：

- `defaults` 可写
- `sections` 与 `notifies` 先以检查为主
- 新增/删除 Notify、Section Patch 延后为 Phase 2

## 9. Patch 模型设计

### 9.1 Patch 结构

```json
{
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "patch": [
    {
      "op": "replace",
      "path": "/components/CapsuleComponent/properties/collision_profile_name",
      "value": "Pawn"
    }
  ]
}
```

MVP 支持：

- `replace`
- `add`
- `remove`

### 9.2 Patch 路径语法

Blueprint 可写路径约定：

- `/defaults/<field_name>`
- `/variables/<variable_name>/default_value`
- `/components/<component_id>/properties/<field_name>`

只读路径：

- `/metadata/...`
- `/editor_state/...`
- `/components/<component_id>/class`
- `/components/<component_id>/origin`

AnimMontage 可写路径约定：

- `/defaults/rate_scale`
- `/defaults/enable_auto_blend_out`
- `/defaults/blend_in/blend_time`
- `/defaults/blend_out/blend_time`

### 9.3 为什么不用原始 RFC6902

MVP 不直接采用原始 RFC6902 的原因：

- RFC6902 路径通常绑定真实 JSON 树下标，不适合组件 ID 寻址
- Unreal 可写字段必须经过白名单与类型校验
- 某些路径在 JSON 中存在，但在桥接层定义为只读
- 需要为每个路径编译出“可执行计划”，映射到具体 UObject/FProperty

因此实现为“借用 RFC6902 的操作词，但路径语义由桥接层定义”的自定义 Patch。

### 9.4 Patch 校验流程

统一流程：

1. 解析 `asset_path`
2. 加载资产并导出当前快照
3. 解析每个 `op`
4. 将 `path` 解析为桥接路径 token
5. 根据资产适配器白名单解析目标字段
6. 校验目标字段是否存在
7. 校验字段是否可写
8. 校验 `op` 是否允许用于该字段类型
9. 校验 `value` 类型是否匹配
10. 编译出 `ExecutablePatchPlan`

`ExecutablePatchPlan` 中每个步骤至少包含：

- `op`
- `bridge_path`
- `asset_type`
- `target_kind`
- `resolved_object_selector`
- `resolved_property_route`
- `old_value`
- `new_value`

### 9.5 Dry-run 设计

Dry-run 不直接修改 Unreal 资产，而是：

1. 导出当前桥接快照
2. 在内存中的快照模型上应用 `ExecutablePatchPlan`
3. 生成 `preview_diff`
4. 返回 `after_preview_snapshot`

正式 Apply 时再对真实资产执行同一份已校验的计划。

优点：

- Dry-run 没有副作用
- Diff 与真实 apply 使用同一套校验结果
- 避免为了预览而修改资产再回滚

## 10. Unreal 资产执行模型

### 10.1 通用适配器接口

定义统一接口 `IUnrealAssistantAssetAdapter`：

- `bool CanHandle(const FAssetData&)`
- `FString GetAssetTypeName()`
- `TSharedRef<FJsonObject> ExportSnapshot(UObject* Asset, const FExportOptions&)`
- `FValidationResult ValidatePatch(UObject* Asset, const FPatchRequest&)`
- `FPreviewResult PreviewPatch(UObject* Asset, const FExecutablePatchPlan&)`
- `FApplyResult ApplyPatch(UObject* Asset, const FExecutablePatchPlan&, const FApplyOptions&)`
- `FCompileResult CompileIfNeeded(UObject* Asset)`
- `FSaveResult SaveIfNeeded(UObject* Asset, const FSaveOptions&)`
- `FRestoreResult RestoreSnapshot(UObject* Asset, const FJsonObject& Snapshot)`

说明：

- “导出、校验、预览、执行、恢复” 都以适配器为边界。
- 桥接层不直接理解 Blueprint/Montage 内部结构。

### 10.2 资产解析与加载

统一由 `FUnrealAssistantAssetResolver` 实现：

- 使用 `IAssetRegistry` 解析路径与元数据
- 使用 `UEditorAssetSubsystem` 或 `LoadObject` 加载实际对象
- 校验包路径是否位于 `AllowedPackageRoots`

统一支持输入：

- `asset_path`
- `object_path`

统一输出：

- `FAssetData`
- `UObject*`

### 10.3 Game Thread 约束

所有资产读写、Blueprint 编译、保存、事务操作都必须回到 Game Thread。

实现方式：

- HTTP 层只负责接收请求和反序列化
- 执行时通过 `AsyncTask(ENamedThreads::GameThread, ...)` 或等价调度切回主线程
- 命令执行完成后再通过 Promise/Future 将结果返回给 HTTP 回调

## 11. Blueprint 适配器设计

### 11.1 加载与基础校验

目标类型：

- `UBlueprint`

基础校验：

- 资产必须可加载为 `UBlueprint`
- `GeneratedClass` 必须存在
- 所在包路径必须位于允许根目录内

### 11.2 Blueprint 导出实现

#### A. 基础元数据

来源：

- `UBlueprint`
- `UBlueprintGeneratedClass`
- `FAssetData`

导出内容：

- `asset_path`
- `package_path`
- `asset_name`
- `generated_class`
- `parent_class`
- `compile_status`

#### B. 默认值 `defaults`

读取来源：

- `Blueprint->GeneratedClass->GetDefaultObject()`

实现方式：

- 只导出白名单中的 Actor/对象默认值
- 使用反射读取 `FProperty`
- 对复杂值进行桥接转换

MVP 白名单建议：

- `tags`
- `actor_hidden_in_game`
- `can_be_damaged`
- 其他经测试证明稳定可写的基础字段

#### C. 变量默认值 `variables`

读取来源：

- `Blueprint->NewVariables`
- `GeneratedClass` 上同名 `FProperty`
- `CDO` 上对应属性值

实现方式：

- 只导出 Blueprint 新定义变量
- 仅支持以下值类型：
  - `bool`
  - `int32`
  - `int64`
  - `float`
  - `double`
  - `FName`
  - `FString`
  - `FText`
  - `UEnum` 对应枚举
  - `TSoftObjectPtr`
  - 指向资产的对象引用

#### D. 组件模板 `components`

组件发现采用 `USubobjectDataSubsystem`，而不是只遍历 `SimpleConstructionScript`。

原因：

- 可以覆盖 Blueprint 自定义组件
- 可以覆盖原生继承组件
- 与编辑器组件树的理解方式更一致

实现步骤：

1. 调用 `USubobjectDataSubsystem::Get()`
2. 调用 `K2_GatherSubobjectDataForBlueprint(Blueprint, Handles)`
3. 对每个 `Handle` 调用 `K2_FindSubobjectDataFromHandle`
4. 从 `FSubobjectData` 获取：
   - `GetVariableName()`
   - `GetDisplayString()`
   - `GetObjectForBlueprint(Blueprint)`
   - `IsNativeComponent()`
   - `IsBlueprintInheritedComponent()`

组件 ID 规则：

1. 优先使用 `GetVariableName()`
2. 若为空，则退化到对象名
3. 若仍不稳定，则生成 `ClassName_<Hash>`

MVP 组件属性白名单建议：

- `generate_overlap_events`
- `collision_enabled`
- `collision_profile_name`
- `can_character_step_up_on`
- `component_tags`
- 必要时补充少量已验证的基础对象引用

#### E. 组件属性桥接

采用“桥接属性路由表”而不是任意反射写入。

示例：

- `generate_overlap_events` -> `bGenerateOverlapEvents`
- `collision_enabled` -> `BodyInstance.CollisionEnabled`
- `collision_profile_name` -> `BodyInstance.CollisionProfileName`
- `can_character_step_up_on` -> `CanCharacterStepUpOn`

每条路由需定义：

- `bridge_name`
- `property_chain`
- `json_type`
- `allowed_ops`
- `is_writable`

这能保证：

- Patch 校验清晰
- 只支持经过验证的字段
- 避免 AI 通过任意属性路径破坏资产

### 11.3 Blueprint 修改实现

修改目标主要分三类：

1. CDO 默认值
2. Blueprint 变量默认值
3. 组件模板属性

统一修改步骤：

1. `Blueprint->Modify()`
2. 目标 UObject `Modify()`
3. 解析到目标 `FProperty`
4. 调用 `PreEditChange`
5. 写入值
6. 构造 `FPropertyChangedEvent`
7. 调用 `PostEditChangeProperty`
8. `FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint)`

说明：

- 不能只改导出 JSON，再写回文件。
- 必须用 Unreal Editor 的对象编辑与通知链路。

### 11.4 Blueprint 编译

Blueprint 修改后必须编译。

实现方式：

- 调用 `FKismetEditorUtilities::CompileBlueprint(Blueprint, Flags, &CompilerLog)`

返回结果至少包含：

- `success`
- `status`
- `messages`
- `warning_count`
- `error_count`

MVP 建议使用：

- 默认编译
- `SkipGarbageCollection` 作为可选编译标志，而不是默认开启

### 11.5 Blueprint 保存

实现方式：

- 获取 `Blueprint->GetPackage()`
- 调用 `UEditorLoadingAndSavingUtils::SavePackages({Package}, /*bOnlyDirty=*/false)`

保存策略：

- `apply_patch` 和 `create_asset` 默认遵循设置项 `bAutoSaveOnApply`
- `save_asset` 命令始终显式保存

### 11.6 Blueprint 回滚

回滚不依赖二进制恢复，而是基于“支持范围内快照恢复”。

实现方式：

1. 读取审计中的 `before_snapshot`
2. 导出当前快照
3. 根据 `before_snapshot` 调用 `RestoreSnapshot`
4. 编译 Blueprint
5. 按配置保存
6. 生成新的回滚审计记录

优点：

- 不触碰 `.uasset` 原始字节
- 与 Patch 逻辑一致
- 仅恢复桥接层声明支持的字段

## 12. AnimMontage 适配器设计

### 12.1 支持范围

MVP 支持：

- 基础属性导出
- Blend 设置导出与修改
- `rate_scale` 导出与修改
- Section 检查
- Notify 检查

Phase 2 再扩展：

- 新增/删除 Notify
- Section Patch
- Slot Track Patch

### 12.2 导出实现

目标类型：

- `UAnimMontage`

数据来源：

- `UAnimMontage` 本体
- `CompositeSections`
- `Notifies`

MVP 导出字段：

- `rate_scale`
- `enable_auto_blend_out`
- `blend_in`
- `blend_out`
- `sections`
- `notifies`
- `skeleton`

### 12.3 创建实现

创建新 Montage：

- 使用 `UAnimMontageFactory`
- 设置 `TargetSkeleton`
- 可选设置 `SourceAnimation`
- 调用 `IAssetTools::CreateAsset`

复制 Montage：

- 使用 `UEditorAssetSubsystem::DuplicateAsset` 或 `IAssetTools::DuplicateAsset`

### 12.4 修改实现

MVP 只允许修改白名单字段：

- `/defaults/rate_scale`
- `/defaults/enable_auto_blend_out`
- `/defaults/blend_in/blend_time`
- `/defaults/blend_out/blend_time`

原因：

- 这些字段反射路径稳定
- 不涉及复杂轨道重建
- 易于验证和回滚

## 13. 命令级技术设计

### 13.1 `ping`

作用：

- 健康检查
- 返回服务可用命令与环境信息

实现：

- 不访问资产
- 直接返回插件版本、引擎版本、项目名、HTTP 状态、设置摘要

返回结果建议：

- `engine_version`
- `project_name`
- `plugin_version`
- `available_commands`
- `service_mode`
- `uptime_seconds`

### 13.2 `list_assets`

作用：

- 基于路径、类、名称、标签列出资产

输入建议：

- `package_roots`
- `class_paths`
- `name_contains`
- `tags`
- `recursive`
- `limit`

实现：

1. 使用 `IAssetRegistry`
2. 构造 `FARFilter`
3. 返回 `FAssetData` 摘要，不加载资产本体

返回字段：

- `asset_path`
- `object_path`
- `asset_name`
- `asset_class`
- `package_path`
- `tags`

### 13.3 `inspect_asset`

作用：

- 查看单个资产元数据和桥接能力摘要

实现：

1. 解析 `asset_path`
2. 用 `IAssetRegistry` 获取 `FAssetData`
3. 不一定加载资产
4. 若为支持类型，可附带 `capabilities`

返回字段：

- `asset_path`
- `asset_class`
- `is_supported`
- `supported_export_modes`
- `supported_patch_roots`

### 13.4 `export_asset_json`

作用：

- 将支持的资产导出为桥接 JSON

实现：

1. 解析并加载资产
2. 选择适配器
3. 适配器调用 `ExportSnapshot`
4. 用稳定顺序序列化器输出 JSON

关键要求：

- 结果稳定
- 不导出瞬态字段
- 组件按稳定 ID 导出

### 13.5 `create_asset`

作用：

- 创建 Blueprint 或 AnimMontage

输入建议：

- `asset_type`
- `package_path`
- `asset_name`
- `parent_class` 或 `target_skeleton`
- `source_asset_path`
- `conflict_policy`

实现：

通用流程：

1. 校验 `package_path`
2. 校验 `asset_name`
3. 校验名称冲突策略
4. 根据 `asset_type` 进入具体创建逻辑
5. 标记包为 dirty
6. 刷新 Asset Registry
7. 可选导出创建后的桥接 JSON
8. 写审计记录

Blueprint 创建：

- 使用 `FKismetEditorUtilities::CanCreateBlueprintOfClass`
- 创建包
- 使用 `FKismetEditorUtilities::CreateBlueprint`

Montage 创建：

- 配置 `UAnimMontageFactory`
- 调用 `IAssetTools::CreateAsset`

冲突策略：

- MVP 默认仅支持 `fail`
- `append_suffix` 可作为可选扩展
- 不支持静默覆盖已有资产

### 13.6 `duplicate_asset`

作用：

- 复制已有 Blueprint 或 Montage

实现：

1. 校验源资产存在
2. 校验目标路径合法
3. 使用 `UEditorAssetSubsystem::DuplicateAsset` 或 `IAssetTools::DuplicateAsset`
4. 若目标为 Blueprint，则按需编译
5. 写审计记录

### 13.7 `apply_patch`

作用：

- 对支持资产应用结构化 Patch

实现总流程：

1. 解析资产
2. 加载资产
3. 导出 `before_snapshot`
4. 解析 Patch
5. 校验 Patch
6. 在快照模型上执行 dry-run
7. 生成 `preview_diff`
8. 若 `dry_run=true`，直接返回
9. 开启事务
10. 对真实资产执行 Patch
11. 编译
12. 按配置保存
13. 导出 `after_snapshot`
14. 落盘审计

事务名建议：

```text
UnrealAssistant:<request_id>:<asset_path>
```

### 13.8 `compile_asset`

作用：

- 显式编译单个资产

实现：

- Blueprint：`FKismetEditorUtilities::CompileBlueprint`
- 非需要编译的资产类型返回 `UNSUPPORTED_OPERATION`

返回字段：

- `compile_result`

### 13.9 `save_asset`

作用：

- 显式保存单个资产包

实现：

1. 加载资产
2. 获取 `UPackage*`
3. 调用 `UEditorLoadingAndSavingUtils::SavePackages`

返回字段：

- `save_result.success`
- `save_result.package_name`

### 13.10 `get_audit`

作用：

- 查询审计记录

输入建议：

- `audit_id`
- `asset_path`
- `limit`
- `include_snapshots`

实现：

1. 扫描或读取缓存的审计文件头
2. 按 `audit_id` 或 `asset_path` 过滤
3. 按时间倒序排序
4. 需要详情时再加载完整 JSON

### 13.11 `revert_audit`

作用：

- 基于审计记录恢复历史状态

输入建议：

- `audit_id`
- 或 `asset_path + latest=true`

实现：

1. 读取目标审计记录
2. 校验资产类型与路径
3. 加载当前资产
4. 导出当前快照
5. 开启事务
6. 使用 `before_snapshot` 执行 `RestoreSnapshot`
7. 编译
8. 按配置保存
9. 生成新的回滚审计

注意：

- 回滚本身必须再次被审计
- 若目标资产已变成不支持类型，则失败并返回 `ROLLBACK_FAILED`

## 14. Undo、审计与回滚设计

### 14.1 Editor Undo

在 Editor 常驻模式中，每个正式写请求对应一个 `FScopedTransaction`。

要求：

- 一次请求一个事务
- 事务包裹所有相关对象修改
- 用户可通过 `Ctrl+Z` 撤销最近一次请求

关键点：

- `Blueprint`
- 被修改的 `CDO`
- 被修改的组件模板对象
- Montage 本体

都必须调用 `Modify()`

### 14.2 审计落盘

审计由 `FUnrealAssistantAuditStore` 统一写入。

写入时机：

- `create_asset`
- `duplicate_asset`
- `apply_patch` 正式提交
- `revert_audit`

不写审计的情况：

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`
- `dry_run` 预览

### 14.3 回滚策略

MVP 回滚不是“把整个二进制资产替换为过去文件”，而是：

- 使用过去审计里的 `before_snapshot`
- 通过当前适配器恢复桥接层支持字段

这是本项目最重要的安全原则之一。

## 15. HTTP 传输层设计

### 15.1 路由

MVP 建议提供两个路由：

- `GET /api/v1/ping`
- `POST /api/v1/command`

实现基于：

- `FHttpServerModule`
- `IHttpRouter`

### 15.2 鉴权

默认：

- 仅绑定 `127.0.0.1`
- 可选 Header：`X-UnrealAssistant-Token`

规则：

- 若 `bRequireAuthToken=false`，只校验是否来自回环地址
- 若启用 token，则不匹配直接拒绝

### 15.3 HTTP 状态码映射

- `200`：业务成功
- `400`：请求格式错误、参数错误
- `401/403`：鉴权失败
- `404`：资产或审计不存在
- `409`：命名冲突、状态冲突
- `500`：内部异常

### 15.4 线程与阻塞

HTTP 回调中不能直接做复杂资产编辑，必须将业务切到 Game Thread。

实现建议：

1. HTTP 线程解析请求
2. 派发到 Game Thread
3. Game Thread 同步执行服务
4. 执行结果回填到 HTTP 回调

## 16. Commandlet 设计

类名建议：

- `UUnrealAssistantCommandlet`

输入参数建议：

- `-RequestFile=...`
- `-RequestJson=...`
- `-ResponseFile=...`

执行规则：

- 两种输入二选一，优先 `RequestFile`
- 成功时输出统一响应 JSON
- 失败时仍输出统一错误响应 JSON

退出码建议：

- `0`：成功
- `1`：业务失败
- `2`：输入错误
- `3`：系统错误

## 17. UI 设计

### 17.1 UI 形式

MVP 使用原生 Slate `Nomad Tab`，不依赖额外 Widget 资产。

原因：

- 插件自包含
- 不需要 Content 资源
- 易于注册菜单与标签页

类名建议：

- `SUnrealAssistantConsole`

### 17.2 UI 面板内容

包含四块：

1. 服务状态
   - HTTP 是否启动
   - 端口
   - 允许根目录
   - 自动编译/保存设置

2. 最近请求
   - 请求 ID
   - 命令
   - 资产
   - 状态
   - 耗时

3. 审计记录
   - 时间
   - 资产
   - 操作
   - 状态
   - 回滚按钮

4. Diff/详情区
   - 请求 JSON
   - 错误信息
   - preview diff
   - before/after 快照摘要

### 17.3 UI 非目标

- 不作为资产编辑主入口
- 不要求用户逐个打开资产
- 不替代机器接口

## 18. 性能设计

### 18.1 资产列表

列表查询不得加载资产本体。

实现：

- 完全基于 `IAssetRegistry`
- 通过 `FARFilter` 进行路径、类和标签过滤

### 18.2 导出与 Patch

优化策略：

- `inspect_asset` 只返回摘要
- `export_asset_json` 才加载资产
- Patch 只处理支持字段，不做全量 UObject 深拷贝
- Dry-run 在快照模型上运行，不触发真实编译与保存

### 18.3 审计查询

优化策略：

- 启动时扫描审计目录生成轻量头部缓存
- `get_audit` 默认不返回大快照
- 仅在 `include_snapshots=true` 时加载完整记录

## 19. 安全模型

### 19.1 强制规则

- 禁止直接读写 `.uasset` 二进制内容
- 默认只绑定本机回环地址
- 默认只允许 `/Game` 下资产进入写流程
- Patch 必须先过校验
- `dry_run` 必须无副作用
- 删除资产不进入 MVP

### 19.2 可写字段白名单

桥接层绝不接受“任意属性路径写入”。

实现：

- 每个资产类型维护独立字段白名单
- 白名单字段映射到具体 `FProperty` 路由
- 未列入白名单的字段一律拒绝

### 19.3 Source Control 处理

MVP 不实现复杂 Source Control 流程。

策略：

- Editor 模式下依赖 `UEditorLoadingAndSavingUtils::SavePackages`
- Commandlet/自动化场景建议配合 `-nop4`
- 若包不可写且保存失败，返回 `SAVE_FAILED`

## 20. 测试设计

### 20.1 单元测试

测试目标：

- 请求 JSON 解析
- Patch 路径解析
- 类型校验
- 稳定序列化顺序
- diff 生成

### 20.2 Editor 自动化测试

准备一组测试资产：

- `BP_UA_TestActor`
- `BP_UA_TestCharacter`
- `AM_UA_TestMontage`

覆盖场景：

- 列表查询
- Blueprint 导出稳定性
- Patch dry-run
- 正式 apply + 编译
- 审计生成
- 回滚恢复

### 20.3 Commandlet 烟测

测试命令：

1. `export_asset_json`
2. `apply_patch --dry_run`
3. `apply_patch`
4. `get_audit`
5. `revert_audit`

验证：

- 退出码
- 输出 JSON
- 资产最终状态

## 21. 风险与验证重点

MVP 重点风险：

1. 原生继承组件的属性修改是否稳定持久化到 Blueprint  
   对策：优先使用 `USubobjectDataSubsystem + FSubobjectData::GetObjectForBlueprint`，并用自动化测试验证 `CapsuleComponent` 等典型组件。

2. Blueprint 变量默认值的对象引用序列化  
   对策：MVP 仅支持已验证的基础资产引用类型，复杂引用延后。

3. 保存与编译的错误传播  
   对策：统一结构化 `compile_result`、`save_result`，禁止吞异常。

4. Montage 修改范围扩展过快  
   对策：MVP 仅开放白名单基础字段，轨道级改写延后。

## 22. 实现顺序建议

### Phase 0：插件骨架

- 创建 `UnrealAssistant.uplugin`
- 创建 `Editor` 主模块
- 创建设置类、协议类型、日志分类
- 创建 UI Tab 骨架

### Phase 1：读能力闭环

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`
- Blueprint 导出

验收：

- AI 能在不手动打开资产的前提下获取 Blueprint 结构化 JSON

### Phase 2：写能力闭环

- `apply_patch`
- Dry-run
- Transaction Undo
- 审计记录
- Blueprint 编译与保存
- `get_audit`
- `revert_audit`

验收：

- AI 能修改 Blueprint 默认值和碰撞组件属性，并能 Undo/回滚

### Phase 3：创建与批处理

- `create_asset`
- `duplicate_asset`
- `compile_asset`
- `save_asset`
- `Commandlet`

验收：

- AI 能创建新 Blueprint 并离线执行单请求

### Phase 4：Montage 与 UI 增强

- AnimMontage 导出
- Montage 基础 Patch
- 更好的 Diff 展示
- 审计筛选与详情查看

## 23. 对应规格的实现映射

| 规格能力 | 技术实现 |
| --- | --- |
| 资产发现 | `IAssetRegistry + FARFilter` |
| 资产元数据检查 | `FAssetData` 摘要导出 |
| Blueprint 导出为稳定 JSON | `FUnrealAssistantBlueprintAdapter + 手写稳定序列化器` |
| 基于结构化命令创建资产 | `FKismetEditorUtilities::CreateBlueprint` / `UAnimMontageFactory + IAssetTools::CreateAsset` |
| Patch 校验与预览 | `FUnrealAssistantPatchParser/Validator/Executor` |
| Blueprint 默认值修改 | `CDO + FProperty + PreEdit/PostEdit + MarkBlueprintAsModified` |
| Blueprint 组件属性修改 | `USubobjectDataSubsystem + GetObjectForBlueprint + 属性路由白名单` |
| 编译 | `FKismetEditorUtilities::CompileBlueprint` |
| 保存 | `UEditorLoadingAndSavingUtils::SavePackages` |
| Editor Undo | `FScopedTransaction` |
| 持久化审计 | `FUnrealAssistantAuditStore` 写 JSON 文件 |
| 审计回滚 | `RestoreSnapshot` |
| 本地 HTTP | `FHttpServerModule + IHttpRouter` |
| Commandlet | `UUnrealAssistantCommandlet` |
| 调试 UI | Slate `Nomad Tab` |

## 24. 最终实现基线

MVP 完成时，插件应满足以下最小闭环：

1. 外部 AI 可以通过本地 HTTP 或 Commandlet 向 Unreal 发请求。
2. 插件可以列出资产、检查资产、导出 Blueprint 为稳定 JSON。
3. 插件可以对 Blueprint 默认值、变量默认值、碰撞相关组件属性执行 dry-run 和正式 apply。
4. 正式 apply 必须包裹在单次事务中。
5. 每次正式写操作都必须产生审计记录。
6. 支持基于审计记录回滚到支持范围内历史状态。
7. UI 可以查看状态、请求和审计。

以上基线完成后，再进入 Graph、复杂 Montage Patch 和批量语义操作阶段。
