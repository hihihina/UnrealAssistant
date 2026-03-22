# Unreal AI Asset Bridge 功能规格说明

状态：Draft v0.1  
项目代号：UnrealAssistant
文档目的：定义一个 Unreal Editor 插件的产品目标、功能边界与后续实现参考。该插件用于让 AI 通过机器接口直接读取、创建、修改 Unreal 资源，而不是依赖人工逐个在编辑器中操作。

## 1. 项目背景

当前 Unreal 与 AI 的协作方式效率偏低：

- 人工在 Unreal Editor 中手动创建 C++ 类、蓝图、动画蒙太奇和其他资源。
- AI 主要负责写代码、脚本或文字说明。
- 人工再回到 Unreal Editor 内完成真正的资源创建与修改。

本项目要改变这个模式。

目标工作流应变成：

1. 用户描述目标。
2. AI 通过插件读取 Unreal 资源。
3. AI 直接创建或修改 Unreal 资源。
4. Unreal 负责校验、编译、保存、审计和回滚支持。

因此，这不是一个普通的 JSON 编辑器。  
这是一个 AI 到 Unreal 的执行桥接层。

## 2. 产品定位

该插件是 Unreal 本地侧的执行层，供外部 AI 系统调用。

插件必须提供：

- 稳定的机器接口，用于资源发现与操作
- 支持资源导出为 JSON 的桥接表示
- 安全的 Patch / Apply 修改流程
- Undo、审计、回滚能力
- 尽量减少人工在编辑器中的中间步骤

插件不应被设计成：

- 直接二进制编辑 `.uasset`
- 要求人必须逐个手动选中蓝图或资产才能工作
- 以 UI 面板作为唯一或主要入口

## 3. 核心设计原则

所有资源修改都必须通过 Unreal Engine API 在 Unreal 内部执行。

系统绝不能把 `.uasset` 当作直接可编辑文本或字节文件。

正确模型：

- AI 发送命令
- 插件解析命令
- Unreal 加载并修改资源
- Unreal 编译、保存
- 插件记录审计与回滚信息

错误模型：

- AI 直接改 `.uasset` 文件本体

## 4. 产品目标

### 4.1 一级目标

- 让 AI 无需人工逐个打开资产即可检查 Unreal 资源
- 让 AI 将支持的资源导出为稳定 JSON
- 让 AI 通过结构化命令创建新资源
- 让 AI 通过结构化 patch 修改支持的资源
- 提供编辑器会话内 Undo 支持
- 提供持久化审计和回滚能力
- 同时支持交互式开发和自动化批处理

### 4.2 二级目标

- 提供轻量级 UI 作为调试和人工兜底入口
- 让导出的 JSON 具备稳定性、可读性和 diff 友好性
- 支持按资源类型逐步扩展能力

### 4.3 MVP 非目标

- 完整任意 Blueprint Graph 的双向往返编辑
- 完整任意 UObject 的通用序列化
- 多用户远程协同编辑
- 默认对互联网开放服务

## 5. 用户与使用模式

### 5.1 主要用户

- 使用外部 AI 助手进行 Unreal 开发的开发者

### 5.2 次要用户

- 需要查看审计历史、手动校验 diff、触发回滚的开发者

### 5.3 使用模式

- 交互模式：Unreal Editor 开启，插件提供本地机器接口
- 批处理模式：通过 `UnrealEditor-Cmd.exe` 或 Commandlet 执行一次性任务
- 调试模式：通过 Editor Utility Widget 或 Editor Tab 查看状态、请求历史和审计记录

## 6. 高层功能要求

插件必须覆盖以下四类能力。

### 6.1 读取

- 按路径、类、名称、标签等方式列出资源
- 解析资源元数据
- 将支持的资源导出为 JSON
- 导出部分结构化视图

### 6.2 创建

- 通过显式请求创建新资源
- 复制已有资源
- 基于模板创建资源

### 6.3 修改

- 对支持的资源应用结构化 patch
- 在正式提交前预览差异
- 校验 patch 目标与属性路径是否合法
- 在需要时编译和保存资源

### 6.4 控制与安全

- 使用 Unreal Transaction 包裹修改
- 写入持久化审计记录
- 支持按审计记录回滚
- 以机器可读形式返回错误信息

## 7. 系统分层模型

建议将系统划分为三层。

### 7.1 传输层

负责接收 AI 请求。

推荐支持：

- 绑定到 `127.0.0.1` 的本地 HTTP
- 可选 JSON-RPC 风格封装
- 可选基于文件或命令行的一次性执行模式

原因：

- 方便 AI、脚本、命令行工具调用
- 容易调试
- 同时适合常驻服务和批处理

### 7.2 桥接层

负责：

- 解析请求
- 定位目标资源
- 导出 JSON 视图
- 校验 patch
- 管理审计和事务范围

### 7.3 Unreal 执行层

负责：

- 加载资产
- 修改对象及子对象
- 编译 Blueprint
- 保存 Package
- 刷新 Asset Registry
- 返回运行时错误

## 8. 接口模型

插件必须以机器接口为主，UI 只是辅助。

### 8.1 必需接口类型

- 本地服务模式
- Commandlet 模式
- 基于本地 JSON 请求文件的兜底模式

### 8.2 推荐命令分类

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`
- `create_asset`
- `duplicate_asset`
- `apply_patch`
- `compile_asset`
- `save_asset`
- `get_audit`
- `revert_audit`

### 8.3 请求封装建议

推荐统一结构：

```json
{
  "request_id": "uuid",
  "command": "apply_patch",
  "dry_run": false,
  "payload": {}
}
```

推荐统一响应：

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

## 9. 资源寻址规则

所有资源都必须能够被稳定定位。

必需标识：

- Unreal 资源路径
- Package 路径
- 资源类
- 可选的逻辑子对象 ID

示例：

- 资源路径：`/Game/ThirdPerson/Blueprints/BP_Hero`
- 对象路径：`/Game/ThirdPerson/Blueprints/BP_Hero.BP_Hero`

组件和嵌套对象应尽可能导出稳定名称，例如：

- `CapsuleComponent`
- `Mesh`
- `ArrowComponent`

如果没有稳定名称，则桥接 JSON 中必须生成稳定 ID。

## 10. JSON 表示规则

导出的 JSON 是桥接表示，不是 Unreal 原始底层转储。

### 10.1 导出 JSON 的必要特性

- 可读
- 字段顺序稳定
- 命名稳定
- 适合 diff
- 适合回写

### 10.2 导出模式

- 仅元数据
- 可编辑视图
- 当前支持范围内的完整视图

### 10.3 JSON 设计规则

- 仅暴露当前桥接层可安全回写的字段
- 分离 `metadata`、`defaults`、`components`、`editor_state`
- 除非明确需要，不暴露纯瞬态字段
- 对有歧义的值保留类型提示

### 10.4 Blueprint 导出示例

```json
{
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "asset_type": "Blueprint",
  "parent_class": "/Script/Engine.Character",
  "defaults": {
    "tags": [],
    "actor_hidden_in_game": false
  },
  "components": [
    {
      "id": "CapsuleComponent",
      "class": "/Script/Engine.CapsuleComponent",
      "properties": {
        "generate_overlap_events": true,
        "collision_enabled": "QueryAndPhysics",
        "collision_profile_name": "Pawn"
      }
    }
  ]
}
```

### 10.5 Patch 格式建议

建议使用基于操作的 patch，而不是整份 JSON 覆盖。

```json
{
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "patch": [
    {
      "op": "replace",
      "path": "/components/CapsuleComponent/properties/collision_profile_name",
      "value": "Pawn"
    },
    {
      "op": "replace",
      "path": "/components/CapsuleComponent/properties/generate_overlap_events",
      "value": true
    }
  ]
}
```

MVP 支持的 patch 操作：

- `replace`
- `add`
- `remove`

后续可扩展：

- `move`
- `copy`
- `rename`

## 11. 支持的资源类型

### 11.1 MVP 资源类型

- Blueprint
- AnimMontage
- 通用资源元数据操作

### 11.2 MVP Blueprint 支持范围

必须支持：

- Blueprint 默认值
- Blueprint 组件模板
- 变量默认值
- 常见碰撞配置
- Tags
- 基础对象引用

MVP 不要求：

- Event Graph 节点编辑
- 函数图连线编辑
- 宏图编辑
- Timeline 编辑
- Construction Script 图编辑

### 11.3 MVP AnimMontage 支持范围

必须支持：

- 基础属性
- Blend 设置
- Rate Scale
- Section 检查
- Notify 检查

如果资源允许，可选支持：

- 新增/删除 Notify
- Section Patch
- Slot Track Patch

## 12. 创建资源的功能要求

插件必须支持通过机器命令创建资产。

### 12.1 必需创建操作

- 从父类创建 Blueprint
- 复制 Blueprint
- 创建 AnimMontage
- 复制 Montage

### 12.2 创建约束

- 必须校验父类是否合法
- 必须校验 Package 路径是否合法
- 必须定义名称冲突策略
- 创建操作必须写入审计记录

### 12.3 创建请求示例

```json
{
  "command": "create_asset",
  "payload": {
    "asset_type": "Blueprint",
    "package_path": "/Game/AIGenerated",
    "asset_name": "BP_AutoEnemy",
    "parent_class": "/Script/Engine.Character"
  }
}
```

## 13. 修改资源的功能要求

### 13.1 Patch 工作流

每次修改都必须经过以下流程：

1. 定位目标资源
2. 导出当前支持范围内的快照
3. 校验 patch 是否合法
4. 计算 preview diff
5. 如为 dry-run，则只返回预览
6. 如为正式 apply：
7. 开启事务
8. 修改资产
9. 如需要则编译
10. 如需要则保存
11. 写入审计记录

### 13.2 校验要求

- 非法路径必须拒绝
- 不支持的资源类必须拒绝
- 不支持的属性路径必须拒绝
- 类型不匹配必须拒绝
- 只读桥接字段必须拒绝写入

### 13.3 编译与保存规则

- Blueprint 修改后必须触发编译
- 是否自动保存必须可配置
- 编译结果必须进入响应和审计

## 14. Undo、回滚与审计

系统必须同时支持编辑器内 Undo 和持久化回滚。

### 14.1 编辑器 Undo

在 Editor 模式下，每个 AI 请求默认对应一个 Unreal Transaction。

要求：

- 一条请求对应一个事务
- 用户可以通过 `Ctrl+Z` 撤销最近的修改
- 事务名中应包含请求 ID 和资产路径

### 14.2 持久化审计

每次正式 apply 必须写入一份审计记录。

推荐路径：

- `Saved/UnrealAIAudit/`

推荐格式：

- 每次请求一份 JSON 文件

审计字段至少包括：

- `audit_id`
- `request_id`
- `timestamp`
- `asset_path`
- `asset_class`
- `operation`
- `user`
- `machine`
- `before_snapshot`
- `after_snapshot`
- `diff`
- `dry_run`
- `compile_result`
- `save_result`
- `status`
- `errors`

### 14.3 持久化回滚

插件必须支持根据审计记录回滚。

建议支持：

- 回滚某个资源最近一次审计记录
- 回滚指定 `audit_id`

回滚本身也必须形成新的审计记录。

## 15. 安全要求

### 15.1 强制安全规则

- 禁止直接二进制编辑 `.uasset`
- 默认不开放互联网接口
- 本地服务默认只绑定回环地址
- Patch 必须支持 dry-run
- 正常模式下重要修改必须能看 diff
- 不支持的 patch 目标必须明确失败

### 15.2 破坏性操作

删除资源不应进入 MVP。

若后续加入，必须满足：

- 显式确认开关
- dry-run 支持
- 审计记录

## 16. UI 要求

UI 不是主要入口，但仍然需要轻量级可视化控制台。

### 16.1 UI 作用

- 显示服务状态
- 显示最近请求
- 显示审计历史
- 显示 diff 预览
- 提供手动回滚入口
- 提供调试和人工导出/导入兜底入口

### 16.2 UI 非目标

- 作为主编辑工作流
- 要求人手工逐个选择资源
- 替代机器接口

## 17. 错误处理要求

错误必须同时满足机器可读和人可读。

每个错误建议包含：

- 错误码
- 错误信息
- 目标资产
- 出错路径
- 可选恢复提示

建议错误分类：

- `ASSET_NOT_FOUND`
- `UNSUPPORTED_ASSET_TYPE`
- `INVALID_PATCH_PATH`
- `TYPE_MISMATCH`
- `COMPILE_FAILED`
- `SAVE_FAILED`
- `ROLLBACK_FAILED`

## 18. 性能要求

### 18.1 MVP 性能目标

- 常见项目范围内的资源列表请求应在可接受时间内返回
- 单个 Blueprint 导出应足够快，支持 AI 迭代调用
- Dry-run 的成本应低于正式 Apply

### 18.2 性能策略

- 支持部分导出
- 在安全前提下缓存元数据
- 避免每次请求都全项目重扫
- 使用路径和类进行结构化筛选

## 19. 安全与访问模型

该插件定位于本地可信开发环境。

默认访问模型：

- 默认仅本机使用
- 默认不开放远程访问
- 如采用本地 HTTP，可选本地 token 校验
- 所有请求必须记录日志

## 20. 推荐 MVP 范围

第一阶段最有价值的里程碑应包括：

- 本地请求执行
- 资产发现
- Blueprint 导出为支持范围内 JSON
- 对 Blueprint 默认值和组件模板属性应用 patch
- 支持碰撞相关组件属性编辑
- 审计日志
- Editor Transaction Undo
- Commandlet 模式

这一版足以覆盖核心用户故事：

“AI 读取 `BP_Hero`，修改 Blueprint 默认值或碰撞相关组件属性，并安全提交，不需要人工手动进入编辑器逐步操作。”

## 21. 延后范围

以下内容应视为后续阶段功能。

### Phase 2

- Blueprint 图结构检查
- 函数列表导出
- 更完整的 Montage Section / Notify Patch
- 更强的 Diff 可视化

### Phase 3

- Blueprint Graph Patch
- 跨多个资产的高级重构
- 批量语义操作
- 模板化资源生成工作流

## 22. 示例用户故事

### Story A：修改 Blueprint 碰撞配置

1. AI 请求导出 `/Game/ThirdPerson/Blueprints/BP_Hero`
2. 插件返回包含组件模板和碰撞配置的 JSON
3. AI 生成 CapsuleComponent 的碰撞 patch
4. 插件返回 dry-run diff
5. AI 确认 apply
6. 插件执行、编译、保存、审计
7. 用户可以 Undo 或按审计回滚

### Story B：创建新的 Blueprint

1. AI 请求基于 `Character` 创建 Blueprint
2. 插件创建包和 Blueprint
3. 插件返回资源路径和导出 JSON
4. AI 修改默认值和组件属性
5. 插件编译并保存

### Story C：批量调整 Montage

1. AI 列出指定目录中的 Montage
2. AI 导出选中的 Montage 或元数据
3. AI 应用一组 Blend 参数 patch
4. 插件记录所有修改的审计信息

## 23. 验收标准

当以下条件成立时，可认为 MVP 完成：

- AI 能够通过本地机器接口发起请求，而无需人工手动打开目标资产
- 插件能够发现并导出支持范围内的 Blueprint 为稳定 JSON
- 插件能够对 Blueprint 默认值和碰撞相关组件属性应用结构化 patch
- Blueprint 修改后能够正确编译并保存
- 每次 apply 都被包裹在一个编辑器事务中
- 每次 apply 都会生成审计记录
- 对支持范围内的 Blueprint 属性修改，系统能按审计记录恢复历史状态
- 轻量级 UI 能展示请求和审计信息，方便调试

## 24. 实现前仍需确认的开放问题

在正式编码前，需要明确以下设计问题：

1. 在线模式传输方式：
   - HTTP / JSON-RPC
   - Named Pipe
   - 文件队列

2. 审计存储格式：
   - 扁平 JSON 文件
   - SQLite

3. JSON Patch 模型：
   - RFC6902 风格
   - 自定义结构化 patch

4. MVP Blueprint 导出深度：
   - 仅默认值
   - 默认值 + 组件
   - 默认值 + 组件 + 选定元数据

5. 回滚粒度：
   - 整个资源快照
   - 仅支持的子树级回滚

## 25. 建议的下一步

在继续实现之前，应编写一份技术设计文档，明确：

- 传输协议
- 请求/响应结构
- Blueprint 导出结构
- Patch 应用算法
- 审计文件结构
- 事务与回滚策略

本功能文档应作为后续实现阶段的范围与优先级依据。
