# UnrealAssistant

`UnrealAssistant` 是一个面向 Unreal Editor 的本地桥接插件，用来把 Unreal 项目中的资产发现、结构化导出、受控写回、审计与回滚能力暴露给 AI 智能体。

当前定位不是“通用运行时控制系统”，而是“资产编辑域的本地 AI Bridge”：

- 通过本地 HTTP 接口提供资源发现与桥接能力
- 以三层模型管理资产写入边界
- 对已接通的资产类型提供 `apply_patch -> get_audit -> revert_audit` 闭环
- 支持在正式写回前先做 `dry_run` 预览

## 当前状态

- 插件版本：`0.1.0`
- 类型：`Editor` 插件
- 状态：`Beta`
- 内容：`CanContainContent = false`

也就是说：

- 它运行在 Unreal Editor 中
- 适合本地开发、资产理解、结构化修改、审计与回滚
- 目前不是打包后游戏运行时插件
- 目前没有正式 Runtime 运行时命令体系

更多边界说明见：

- [Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md](./Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md)

## 已实现命令

当前已可用命令：

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`
- `apply_patch`
- `get_audit`
- `revert_audit`

当前仍未正式实现：

- `create_asset`
- `duplicate_asset`
- `compile_asset`
- `save_asset`
- 通用 Runtime 命令体系
- 任意 Blueprint Graph 双向编辑

完整调用建议见：

- [Unreal_AI_Asset_Bridge_Agent_Guide_CN.md](./Unreal_AI_Asset_Bridge_Agent_Guide_CN.md)

## 本地接口

默认本地地址：

- `http://127.0.0.1:31337`

路由：

- `GET /api/v1/ping`
- `POST /api/v1/command`

最小请求格式：

```json
{
  "request_id": "optional-client-id",
  "command": "list_assets",
  "dry_run": false,
  "payload": {}
}
```

推荐调用顺序：

1. `ping`
2. `list_assets`
3. `inspect_asset`
4. `export_asset_json`
5. `apply_patch(dry_run=true)`
6. `apply_patch`
7. `get_audit`
8. `revert_audit`

## 三层模型

插件当前把资产编辑能力分成三层：

- `Layer 1`：安全属性写入
- `Layer 2`：结构写入
- `Layer 3`：派生数据、运行时缓存、编译产物、危险底层区

关键原则：

- 资产命令只处理 `.uasset` 及其可持久化编辑数据
- Runtime live object 状态不属于当前三层模型写入范围
- `Layer 3` 不应作为正常写入面暴露给智能体

矩阵与施工状态见：

- [Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md](./Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md)
- [Layer1层工程文档.md](./Layer1层工程文档.md)
- [layer2层工程文档.md](./layer2层工程文档.md)

## 当前能力概览

这套插件已经不只是“读资源”，而是具备了：

- 资源发现
- 桥接能力探测
- 稳定 JSON 导出
- 受控 patch 写回
- 审计记录
- 结构化回滚

当前主线已进入“部分可执行”阶段的资产包括：

- `Blueprint`
- `AnimBlueprint`
- `WidgetBlueprint`
- `BehaviorTree`
- `BlackboardData`
- `StateTree`
- `ControlRigBlueprint`
- `LevelSequence`
- `NiagaraSystem`
- `NiagaraEmitter`
- `NiagaraParameterCollection`
- `Material`
- `MaterialFunction`
- `AnimMontage`
- `AnimSequence`
- `BlendSpace`
- `Skeleton`
- `CurveFloat`
- `CurveLinearColor`
- `MaterialParameterCollection`
- `InputAction`
- `InputMappingContext`
- `StaticMesh`
- `SkeletalMesh`
- `PhysicsAsset`
- `World`

说明：

- 这不等于“所有字段、所有结构、所有资产都已经全量可写”
- 智能体必须以 `inspect_asset` 返回的 `supported_patch_roots`、`can_patch`、`layer_summary` 为准
- 当前仍有少量 Layer 2 live 补测缺口，例如 `AnimBlueprint /animation/asset_overrides`、`StateTree /evaluators`、`ControlRigBlueprint /modules/references`

## 安装与迁移

最常见用法是把本插件放到项目目录：

```text
<YourProject>/Plugins/UnrealAssistant
```

迁移到新项目时，通常需要：

1. 复制整个 `Plugins/UnrealAssistant` 文件夹
2. 确认目标工程使用兼容的 Unreal Engine 版本
3. 确认目标工程可启用以下依赖插件：
   - `Niagara`
   - `ControlRig`
   - `RigVM`
   - `PropertyBindingUtils`
   - `StateTree`
   - `EnhancedInput`
4. 重新生成工程文件并编译 Editor

注意：

- 该插件依赖多个编辑器模块，因此目标工程必须能编译 Editor 模块
- 插件源码本身没有绑死当前项目名，但仓库中的 smoke 测试代码引用了当前项目的 `/Game/UnrealAssistantSmoke/...` 资产；迁移后这些测试样本通常需要重新准备

## 推荐阅读顺序

如果你是第一次接触这个项目，建议按下面顺序读：

1. [README.md](./README.md)
2. [Unreal_AI_Asset_Bridge_Agent_Guide_CN.md](./Unreal_AI_Asset_Bridge_Agent_Guide_CN.md)
3. [Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md](./Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md)
4. [Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md](./Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md)
5. [Layer1层工程文档.md](./Layer1层工程文档.md)
6. [layer2层工程文档.md](./layer2层工程文档.md)
7. [Unreal_AI_Asset_Bridge_HTTP_Test_CN.md](./Unreal_AI_Asset_Bridge_HTTP_Test_CN.md)
8. [Unreal_AI_Asset_Bridge_Technical_Design_CN.md](./Unreal_AI_Asset_Bridge_Technical_Design_CN.md)

## 面向智能体的需求拆解规范

项目内已经补充了一套“先做真实事实发现，再拆原子任务，再等待审阅”的技能文档，适合给其他智能体或协作代理使用：

- [Unreal_AI_Task_Atomizer_Skill_CN.md](./Unreal_AI_Task_Atomizer_Skill_CN.md)
- [Unreal_AI_Task_Atomizer_Plan_Template_CN.md](./Unreal_AI_Task_Atomizer_Plan_Template_CN.md)

对应仓库内 skill 源文件位于：

- [SKILL.md](./.codex/skills/unreal-task-atomizer/SKILL.md)
- [plan-template.md](./.codex/skills/unreal-task-atomizer/references/plan-template.md)
- [openai.yaml](./.codex/skills/unreal-task-atomizer/agents/openai.yaml)

## 相关文档

- [Unreal_AI_Asset_Bridge_Agent_Guide_CN.md](./Unreal_AI_Asset_Bridge_Agent_Guide_CN.md)
- [Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md](./Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md)
- [Unreal_AI_Asset_Bridge_Function_Spec.md](./Unreal_AI_Asset_Bridge_Function_Spec.md)
- [Unreal_AI_Asset_Bridge_Function_Spec_CN.md](./Unreal_AI_Asset_Bridge_Function_Spec_CN.md)
- [Unreal_AI_Asset_Bridge_Technical_Design_CN.md](./Unreal_AI_Asset_Bridge_Technical_Design_CN.md)
- [Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md](./Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md)
- [Unreal_AI_Asset_Bridge_HTTP_Test_CN.md](./Unreal_AI_Asset_Bridge_HTTP_Test_CN.md)
- [Unreal_AI_Asset_Bridge_Write_Ability_Issue_Summary_CN.md](./Unreal_AI_Asset_Bridge_Write_Ability_Issue_Summary_CN.md)
- [Layer1层工程文档.md](./Layer1层工程文档.md)
- [layer2层工程文档.md](./layer2层工程文档.md)
