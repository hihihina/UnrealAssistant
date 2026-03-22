# Unreal AI Asset Bridge 智能体使用指南

## 1. 文档目的

本文档面向通过本地 HTTP 接口调用 UnrealAssistant 插件的智能体。

目标：

- 让智能体知道当前插件已经实现了哪些命令
- 让智能体知道应该按什么顺序调用这些命令
- 让智能体知道当前读能力的边界，避免提出插件还不支持的写操作

本文档会随着插件功能更新持续维护。

## 2. 当前阶段定位

当前插件处于“读能力闭环”阶段。

已经可用：

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`

当前重点：

- 发现资源
- 判断资源桥接能力
- 导出结构化 JSON 供智能体理解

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
  "payload": {
  }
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

### 6.1 资源发现工作流

推荐顺序：

1. 调用 `ping`
2. 调用 `list_assets` 找候选资源
3. 调用 `inspect_asset` 判断资源是否支持桥接导出
4. 调用 `export_asset_json` 获取结构化内容

### 6.2 不推荐行为

当前阶段不要：

- 直接假设某个资源一定能导出
- 跳过 `inspect_asset` 就开始构造修改意图
- 要求插件直接修改 `.uasset`
- 假设插件已经支持任意 Blueprint Graph 编辑

## 7. 命令说明

### 7.1 `ping`

作用：

- 判断插件是否在线
- 获取服务模式、端口、可用命令列表

典型用途：

- 会话开始前探活
- 出现错误后重新确认服务状态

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
- `tags` 目前会返回完整资源注册表 tags，部分 Blueprint 资源会比较大

### 7.3 `inspect_asset`

作用：

- 获取单个资源的元数据摘要
- 判断资源是否在当前桥接能力范围内

必填输入：

- `asset_path`

返回重点：

- `asset_class`
- `is_supported`
- `asset_type`
- `supported_export_modes`
- `supported_patch_roots`
- `capabilities`

使用建议：

- 在调用 `export_asset_json` 之前先调用它
- 如果 `is_supported=false`，智能体应停止构造深度导出或修改计划

### 7.4 `export_asset_json`

作用：

- 将支持的资源导出为结构化 JSON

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

## 8. 当前已支持的结构化读取类型

截至本文档当前版本，深度结构化读取支持以下类型：

- `Blueprint`
- `AnimMontage`

### 8.1 Blueprint

当前可以读取：

- 基础元数据
- 默认值 `defaults`
- Blueprint 新定义变量的默认值 `variables`
- 组件信息 `components`
- 常见组件属性中的一部分白名单字段
- 编辑器状态 `editor_state`

当前不应假设支持：

- Event Graph 节点级双向编辑
- 函数图结构编辑
- 宏图编辑
- Timeline 编辑

### 8.2 AnimMontage

当前可以读取：

- 基础元数据
- 默认值 `defaults`
- `sections`
- `notifies`

当前不应假设支持：

- Notify 新增删除
- Section Patch
- 复杂轨道级修改

## 9. 智能体调用策略建议

### 9.1 当目标是“理解资源”

建议流程：

1. `list_assets`
2. `inspect_asset`
3. `export_asset_json`

### 9.2 当目标是“准备未来修改”

建议流程：

1. `inspect_asset`
2. 读取 `supported_patch_roots`
3. 再读取 `export_asset_json`
4. 只围绕导出 JSON 中已有稳定字段形成修改计划

### 9.3 当目标资源未知

建议先按类型筛选：

- Blueprint：`/Script/Engine.Blueprint`
- AnimMontage：`/Script/Engine.AnimMontage`

## 10. 错误处理建议

如果请求失败：

- 先看 `errors[*].code`
- 再看 `errors[*].hint`
- 不要只依赖 `summary`

常见处理方式：

- `INVALID_REQUEST`
  说明请求字段格式不对，应修正 JSON 结构
- `ASSET_NOT_FOUND`
  说明路径不正确，应重新从 `list_assets` 获取合法 `asset_path`
- `ASSET_LOAD_FAILED`
  说明资源能在注册表中找到，但当前无法正常加载
- `UNSUPPORTED_ASSET`
  说明该资源类型当前还不在导出支持范围内

## 11. 当前最佳实践

- 先用 `list_assets` 获取真实路径，不要手写猜测路径
- 总是把 `export_json` 当成 JSON 字符串再次解析
- 当前阶段默认只做读取，不做写入假设
- 对大型 Blueprint，优先做局部理解，不要一次性把超长标签字段全部送进推理上下文

## 12. 后续维护规则

当插件新增以下任一能力时，本文档必须同步更新：

- 新命令
- 新的支持资源类型
- 新的 `export_mode`
- 新的结构化字段
- 新的写能力边界

更新时应至少同步修改：

- 第 2 节“当前阶段定位”
- 第 7 节“命令说明”
- 第 8 节“当前已支持的结构化读取类型”
- 第 12 节“后续维护规则”
