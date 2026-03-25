# Unreal AI Asset Bridge 资产命令与运行时命令边界说明（CN）

状态：Draft
适用项目：UnrealAssistant / Unreal AI Asset Bridge
更新日期：2026-03-24

## 1. 文档目的

本文档用于明确一件很容易混淆的事情：

- 哪些命令属于“资产命令”
- 哪些命令属于“运行时命令”
- 哪些内容虽然名字像“值”，但其实仍然属于资产定义

这份边界说明的核心目标，是避免把“改 `.uasset` 里的持久化内容”和“改编辑器/PIE 里对象当前状态”混成同一类写入。

---

## 2. 一句话结论

- 资产命令：修改或读取的是资产文件及其可持久化编辑数据，归三层模型管理。
- 运行时命令：修改或读取的是编辑器当前世界、PIE、预览实例中的 live object 状态，不归三层模型管理。
- 当前插件已经正式实现的是资产命令链路。
- 按当前技术设计，插件仍是 `Editor Only`，尚未提供正式 Runtime 运行时命令能力。
- 运行时命令目前还没有正式接入实现，应作为后续独立体系规划。

---

## 3. 两类命令的本质区别

### 3.1 资产命令

资产命令处理的是：

- `Blueprint`
- `AnimBlueprint`
- `WidgetBlueprint`
- `BehaviorTree`
- `BlackboardData`
- `AnimMontage`
- `AnimSequence`
- `Material`
- `MaterialFunction`
- `StaticMesh`
- `Skeleton`
- `World`
- `InputAction`
- `InputMappingContext`
- 以及其他 `.uasset` 级编辑对象

它们的共同特征是：

- 有明确 `asset_path`
- 可以通过 `AssetRegistry` 找到
- 可以通过 `export_asset_json` 导出桥接结构
- 可以通过 `apply_patch` 修改支持范围内的数据
- 可以生成审计记录
- 可以基于审计快照回滚
- 写入逻辑应归入三层模型

### 3.2 运行时命令

运行时命令处理的是：

- `BlackboardComponent`
- `AIController`
- `Actor`
- `CharacterMovementComponent`
- `AnimInstance`
- `MaterialInstanceDynamic`
- `LevelSequencePlayer`
- `NiagaraComponent`
- 以及运行中的世界对象、组件对象、实例状态

它们的共同特征是：

- 通常没有独立 `.uasset` 可回写目标
- 数据存在于当前编辑器内存、预览世界或 PIE 世界
- 目标对象往往要靠对象路径、实例 ID、World 上下文、Actor 名称或组件路径定位
- 修改后不一定自动落盘
- 不适合直接套用三层模型
- 审计方式更适合“命令日志 + 运行时前后状态记录”，而不是资产快照回滚

---

## 4. 当前命令归属

### 4.1 当前已实现并属于资产域的命令

#### `ping`

作用：

- 服务可用性检查
- 能力发现

归属：

- 基础设施命令
- 不属于资产写入，也不属于运行时写入

#### `list_assets`

作用：

- 基于资源注册表列出资产

归属：

- 资产域

#### `inspect_asset`

作用：

- 查询某个资产的桥接能力、导出模式、patch roots、三层模型状态

归属：

- 资产域

#### `export_asset_json`

作用：

- 导出资产的桥接 JSON

归属：

- 资产域

#### `apply_patch`

作用：

- 对资产支持范围内的数据做结构化写入

归属：

- 资产域

说明：

- 当前它的设计语义是“资产 patch”
- 路径是资产桥接路径，不是运行时对象路径
- 预览、审计、回滚都围绕资产快照展开

#### `get_audit`

作用：

- 查询资产正式写入产生的审计记录

归属：

- 资产域

#### `revert_audit`

作用：

- 基于历史资产快照做回滚

归属：

- 资产域

### 4.2 当前尚未实现，但应单独归入运行时域的命令

以下命令名称是建议命名，不是当前已实现协议：

#### `list_runtime_objects`

建议作用：

- 列出当前 Editor World / PIE World 中可操作的对象

归属：

- 运行时域

#### `inspect_runtime_object`

建议作用：

- 查询某个运行时对象的类、路径、所属世界、组件树、可读属性

归属：

- 运行时域

#### `read_runtime_state`

建议作用：

- 读取某个运行时对象当前状态

典型目标：

- `BlackboardComponent`
- `Actor`
- `CharacterMovementComponent`
- `AnimInstance`
- `MaterialInstanceDynamic`

归属：

- 运行时域

#### `apply_runtime_patch`

建议作用：

- 对运行时对象当前状态做安全写入

归属：

- 运行时域

说明：

- 这不应复用当前资产 `apply_patch` 的语义
- 最多只应共用 JSON 协议外壳，不应共用资产三层模型路由

#### `invoke_runtime_action`

建议作用：

- 执行运行时操作，而不是改资产数据

典型例子：

- 触发 AI 切换目标
- 触发 Montage 播放
- 让 Actor 执行某个编辑器安全动作

归属：

- 运行时域

#### `get_runtime_audit`

建议作用：

- 查询运行时命令日志和前后状态记录

归属：

- 运行时域

#### `revert_runtime_change`

建议作用：

- 尝试恢复某次运行时写入前的状态

归属：

- 运行时域

说明：

- 这更像“恢复 live state”，不是资产级回滚
- 并非所有运行时动作都能可靠回滚

---

## 5. 判断一条命令属于哪一域的规则

如果一个命令满足以下特征，它通常属于资产域：

- 输入主键是 `asset_path`
- 目标可以通过 `AssetRegistry` 稳定定位
- 修改对象本质是某个资产的编辑数据
- 结果需要保存为项目内容
- 需要审计快照和可重复回滚
- 路由可以纳入三层模型的 Layer 1 / Layer 2 / Layer 3

如果一个命令满足以下特征，它通常属于运行时域：

- 输入主键是 `world`、`object_path`、`actor_name`、`component_path`、`instance_id`
- 修改目标是当前世界里正在存在的实例对象
- 数据不会自然成为 `.uasset` 内容
- 操作目标会随场景重开、PIE 重启、Actor 销毁而消失
- 更像“控制”和“当前状态调整”，而不是“资产编辑”

---

## 6. 最容易混淆的几个例子

### 6.1 `BlackboardData` 和 `BlackboardComponent`

#### 属于资产域的部分

- `BlackboardData.keys`
- key 名称
- key 类型
- `key_type.properties.BaseClass`
- `key_type.properties.DefaultValue`
- 父黑板结构

这些内容属于：

- `BlackboardData` 资产
- 三层模型中的 Layer 1 或 Layer 2

#### 属于运行时域的部分

- 某个 AI 当前 `TargetActor` 是谁
- 某个 AI 当前 `MoveGoal` 是什么向量
- 某个 AI 当前 `CanAttack` 是否为 `true`

这些内容属于：

- `BlackboardComponent` 当前值
- 运行时 live state

结论：

- 黑板“键定义”是资产
- 黑板“当前值”是运行时

### 6.2 `Blueprint` 和场景中的 Actor 实例

#### 属于资产域的部分

- `Blueprint` 默认值
- 组件模板属性
- 图结构
- 变量默认值

#### 属于运行时域的部分

- 当前关卡里某个 Actor 实例的位置
- 当前实例组件是否激活
- 当前移动速度、当前 HP、当前状态机值

结论：

- `BP_ThirdPersonCharacter.uasset` 是资产
- `BP_ThirdPersonCharacter_C_0` 这种场景实例是运行时对象

### 6.3 `MaterialInstance` 和 `MaterialInstanceDynamic`

#### 属于资产域的部分

- `MaterialInstanceConstant` 参数覆盖
- Parent 引用
- Base Property Override

#### 属于运行时域的部分

- `MID` 当前的标量/向量参数
- 运行中临时改色、改透明度、改纹理

结论：

- `MIC` 是资产
- `MID` 是运行时对象

### 6.4 `BehaviorTree` 和 AI 当前执行状态

#### 属于资产域的部分

- 行为树结构
- 节点属性
- 根 Decorator 配置
- 黑板资产引用

#### 属于运行时域的部分

- 当前执行到了哪个节点
- 当前 Decorator 判定结果
- 当前 Service 缓存
- 当前实例内存状态

结论：

- 树的定义是资产
- 树的执行过程是运行时

### 6.5 `AnimMontage / AnimSequence` 和 `AnimInstance`

#### 属于资产域的部分

- Montage 的 Section、Notify、Slot Track
- Sequence 的 Notify、Marker、Additive、Root Motion 配置

#### 属于运行时域的部分

- 当前播放到第几帧
- 当前激活了哪个 Montage
- 当前混合权重
- 当前状态机激活状态

结论：

- 动画资源定义是资产
- 当前动画播放状态是运行时

---

## 7. 三层模型只管理什么

三层模型当前只管理资产编辑域。

也就是说：

- Layer 1：安全属性写入
- Layer 2：结构写入
- Layer 3：派生数据、运行时缓存、编译产物、危险底层区

这里的“运行时缓存”是指资产内部不应直接写的派生/瞬态区。
它不等于“运行时命令体系”。

不要把这两件事混淆：

- 三层模型中的 Layer 3
- 面向 live object 的运行时 writer

前者是在资产系统内部说“哪些资产内部区块不能直接写”。
后者是在系统边界上说“有没有独立的运行时对象控制体系”。

---

## 8. 推荐的协议拆分方式

为了避免后续命令语义混乱，建议把协议拆成三类：

### 8.1 基础设施命令

- `ping`

### 8.2 资产命令

- `list_assets`
- `inspect_asset`
- `export_asset_json`
- `apply_patch`
- `get_audit`
- `revert_audit`

必要时后续继续扩展：

- `create_asset`
- `duplicate_asset`
- `delete_asset`（若未来开放）

### 8.3 运行时命令

建议未来独立前缀或独立命令族，例如：

- `list_runtime_objects`
- `inspect_runtime_object`
- `read_runtime_state`
- `apply_runtime_patch`
- `invoke_runtime_action`
- `get_runtime_audit`
- `revert_runtime_change`

也可以采用统一前缀：

- `runtime.list_objects`
- `runtime.inspect`
- `runtime.read_state`
- `runtime.patch`
- `runtime.invoke`

关键点不是命名本身，而是：

- 不要把运行时命令伪装成资产 `apply_patch`
- 不要让资产审计和运行时日志混在同一个语义层

---

## 9. 对当前项目的直接结论

截至当前阶段，可以明确认为：

- 当前插件的正式命令体系仍然是“资产桥接体系”
- 现有 `apply_patch` 是资产 writer，不是运行时 writer
- `BlackboardData` 的 key 定义属于资产
- `BlackboardComponent` 的当前 key value 属于运行时
- 如果后续要支持 AI 直接改“当前黑板值、当前 Actor 状态、当前动画播放状态”，必须新增一整套运行时命令体系

---

## 10. 后续建议

建议后续按以下顺序推进：

1. 继续把常见资产的三层模型资产 writer 补完整。
2. 在文档和协议层明确“资产命令”和“运行时命令”是两套体系。
3. 若要进入运行时控制，再单独做第一批运行时对象支持：
   - `BlackboardComponent`
   - `Actor / SceneComponent`
   - `CharacterMovementComponent`
   - `AnimInstance`
   - `MaterialInstanceDynamic`
4. 为运行时命令单独设计：
   - 对象定位方式
   - World/PIE 上下文
   - 安全限制
   - 命令日志
   - 可恢复策略

这样可以保证：

- 资产写闭环继续稳定推进
- 运行时能力未来接入时不会和三层模型互相打架
