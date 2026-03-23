# Unreal AI Asset Bridge 写能力问题汇总（阶段性）

## 1. 文档目的

本文档用于记录近期围绕插件“写能力闭环”讨论中已经明确暴露出的关键问题、设计修正方向与后续开发重点。  
当前目标不再只是让 AI 读取 Unreal 资产，而是逐步让 AI 具备对常见资产进行可审计、可回滚、可验证的自动化修改能力。

---

## 2. 对话问题汇总

### 2.1 对话一：不能继续沿用“逐字段白名单”模式

#### 问题

当前普通 Blueprint 写入 MVP 采用的是手工字段白名单模式。  
这种方式虽然安全，但扩展性很差：

- 每增加一个新字段，都可能要做一次单独适配。
- 不止 Blueprint，其他资产类型也会遇到同样问题。
- 当资产类型越来越多时，维护成本会快速上升。

#### 结论

后续写能力设计不应继续采用“按具体字段逐个放开”的策略，而应改为：

- 默认可写：已导出、可反射、可编辑、可序列化、类型安全的属性默认允许修改。
- 高危禁改：只对真正高风险区域建立统一禁改名单。
- 结构专门适配：图拓扑、树结构、节点连接等复杂修改不走普通属性写入，而走专门写入器。

#### 当前设计方向

- 通用属性写入层：负责普通反射属性修改。
- 结构型写入层：负责图、树、状态机、控件树等结构修改。
- 硬禁区：仅保留少量真正危险的底层数据区。

---

### 2.2 对话二：图拓扑类不能禁，必须支持 AI 自动编辑逻辑结构

#### 问题

如果把图拓扑类修改全部禁掉，那么 AI 虽然能读取很多数据，但无法真正自动编辑：

- Blueprint 图
- AnimBlueprint 状态机
- BehaviorTree
- WidgetBlueprint 控件树

这会导致插件只能做“参数修改”，不能完成真正的蓝图项目自动化开发。

#### 结论

图拓扑类不是“禁改”，而是“不能走通用属性写入”。  
它们必须开放，但需要专门的结构写入接口与编辑器级 API 支撑。

#### 应支持的结构型修改方向

- Blueprint
  - 新增节点
  - 删除节点
  - 连接与断开 pin
  - 设置 pin 默认值
  - 调整节点位置
- AnimBlueprint
  - 新增/删除 State
  - 新增/删除 Transition
  - 设置 Entry 指向
  - 修改状态机连接关系
- BehaviorTree
  - 新增/删除 Composite、Task、Decorator、Service
  - 调整子节点顺序
  - 修改 Decorator Logic
- WidgetBlueprint
  - 新增/删除控件
  - 调整控件树父子关系
  - 修改控件布局与 Slot 参数

#### 设计要求

- 结构修改必须有独立审计记录。
- 结构修改必须支持预览、正式应用、编译验证与回滚。
- 结构修改不能简单依赖反射层直接写内部对象字段。

---

### 2.3 对话三：骨骼与 ControlRig 应纳入 AI 可写范围

#### 问题

AI 的写能力如果只覆盖 Blueprint，而不覆盖骨骼和 Rig，动画制作链就不完整。  
尤其是下列能力对角色项目非常关键：

- 添加和调整 `Socket`
- 添加和调整动画 `Slot / SlotGroup`
- 管理 `VirtualBone`
- 管理 Skeleton 上的通知命名空间
- 在 `ControlRigBlueprint` 中创建新的控制器、层级、姿势与逻辑

#### 结论

骨骼和 Rig 相关资产不应被视为“只读”。  
其中大量上层编辑数据都应向 AI 开放，只是底层导入源数据仍需限制。

#### 应支持的资产与能力

- `Skeleton`
  - Socket 增删改
  - Slot / SlotGroup 增删改
  - VirtualBone 增删改
  - 通知定义数据修改
- `SkeletalMesh`
  - Mesh 级 Socket
  - 与挂点相关的可编辑属性
- `ControlRigBlueprint`
  - 新增 Control / Space / Null
  - 调整层级关系
  - 修改默认值、初始变换、限制、形状
  - 创建新姿势
  - 修改 Rig Graph 节点与连接

#### 暂不开放的底层区域

- 骨架原始骨骼拓扑的任意重构
- 网格蒙皮原始数据
- 原始动画轨道 BulkData
- 导入缓存和派生缓存

---

### 2.4 对话四：动画资产不能只改属性，必须支持编排和事件写入

#### 问题

针对动画资产，如果只支持读取和修改基础属性，AI 仍然无法完成真实制作流程。  
用户已经明确提出需要支持：

- 在 `AnimMontage` 中新增动画序列片段
- 新增、删除、移动 `AnimNotify`
- 配置 `Section`
- 调整 `Slot`
- 处理动画事件和同步标记

#### 结论

动画资产要纳入“结构型写能力”，不能只停留在普通属性层。

#### 应支持的能力

- `AnimMontage`
  - 新增/删除 Slot Track
  - 插入、删除、调整 AnimSequence Segment
  - 新增/删除/改名 Section
  - 设置 Section 跳转关系
  - 新增/删除/移动 Notify
  - 新增/删除/移动 SyncMarker
- `AnimSequence`
  - 新增/删除/修改 Notify
  - 新增/删除/修改 NotifyState
  - 新增/删除/修改 SyncMarker
  - 修改 Root Motion、Additive 等基础配置
- `AnimBlueprint`
  - 修改状态机与动画图逻辑
  - 调整动画资产引用与混合参数
- `Skeleton`
  - 提供 Montage Slot、Notify 命名支撑

#### 暂不开放的底层区域

- 原始关键帧轨道自由重写
- 动画导入源数据直接覆盖
- 压缩缓存与派生缓存直接写入

---

### 2.5 对话五：除上述三类外，还应继续开放哪些高价值写能力

#### 问题

即使补齐了图拓扑、骨骼/Rig、动画编排三条主线，AI 仍然无法完整覆盖 Unreal 项目的常见生产链路。  
如果希望 AI 真正参与纯蓝图项目或低代码项目开发，还需要继续开放一批“高价值但不一定属于角色动画链”的写能力。

#### 结论

除前述三类重点能力外，以下几组资产也应纳入正式写能力规划。  
它们的重要性不如 Blueprint 图、动画状态机、ControlRig 这些第一优先级结构资产高，但对完整项目自动化非常关键。

#### 建议继续开放的写能力

- 视觉与材质链路
  - `Material`
    - 材质节点参数修改
    - Root Input 配置修改
    - 材质图节点与连线修改
  - `MaterialFunction`
    - 函数输入输出修改
    - 表达式图结构修改
  - `MaterialInstance`
    - Parent 切换
    - 参数覆盖修改
    - Base Property Override 修改
  - `MaterialParameterCollection`
    - 标量、向量参数增删改
  - `TextureRenderTarget2D`
    - 渲染目标尺寸、格式、采样配置修改

- 特效链路
  - `NiagaraSystem`
    - Emitter 编排
    - User Parameter 修改
    - Fixed Bounds、依赖关系调整
  - `NiagaraEmitter`
    - Module Stack、Renderer、Event Handler、Simulation Stage 修改
  - `NiagaraParameterCollection`
    - 参数与默认实例数据修改

- 演出与时间轴链路
  - `LevelSequence`
    - Binding 修改
    - Track / Section 增删改
    - Channel 与 Key 数据修改
    - Camera Cut、SubSequence、触发事件修改

- 数据驱动与输入配置链路
  - `DataAsset / PrimaryDataAsset`
    - 结构化属性批量修改
    - 数值、引用、配置表项调整
  - `InputAction / InputMappingContext`
    - Trigger、Modifier、Mapping 规则修改
    - 玩家输入方案自动重配置
  - `CurveFloat / CurveLinearColor`
    - Key 数据与曲线调整参数修改
  - `BlackboardData / StateTree`
    - Key、参数、绑定、状态配置修改

- 世界与物理配置链路
  - `World`
    - World Settings
    - Streaming Level 配置
    - 地图级默认规则调整
  - `PhysicsAsset`
    - Body、Constraint 参数修改
  - `StaticMesh / SkeletalMesh`
    - 材质槽引用
    - Socket
    - 非原始几何类可编辑配置

- 音频链路
  - 建议后续补充新的资产类型支持：
    - `SoundCue`
    - `MetaSound`
    - `SoundClass`
    - `SoundMix`
    - `SoundAttenuation`
    - `SoundConcurrency`
  - 这部分当前尚未纳入现有深度导出体系，但从“完整项目自动化”角度看，价值很高。

#### 设计建议

- 视觉、特效、演出类资产中，凡是涉及图节点、模块栈、绑定拓扑的部分，都应归入“结构型写入层”。
- 数据资产、输入映射、曲线这类以属性和集合为主的资产，可以优先归入“通用属性写入层”。
- 世界、物理、网格类资产应只开放上层编辑配置，不开放原始导入数据和重建型底层缓存。
- 音频链路建议作为后续扩展资产族单独规划，不必与当前 Blueprint/动画主线抢首批开发资源。

---

## 3. 统一设计修正

基于以上四轮讨论，写能力闭环的总体策略应调整为：

### 3.1 三层写入模型

#### A. 通用属性写入

适用于：

- 标量属性
- 枚举
- 字符串、名称、文本
- 资源引用
- 安全结构体
- 安全数组、映射、集合

特点：

- 默认可写
- 走统一 `apply_patch` 风格接口
- 自动做类型验证、路径验证、审计、回滚

#### B. 结构型写入

适用于：

- Blueprint 图拓扑
- AnimBlueprint 状态机/动画图
- BehaviorTree 拓扑
- WidgetBlueprint 控件树
- Skeleton Socket/Slot/VirtualBone
- ControlRig 层级与图
- AnimMontage 编排
- AnimSequence 事件层
- Material / MaterialFunction 图结构
- NiagaraSystem / NiagaraEmitter 结构
- LevelSequence 时间轴结构
- BlackboardData / StateTree 结构配置

特点：

- 不走通用反射写入
- 走专门命令或专门写入器
- 必须使用对应编辑器 API 保证资产一致性

#### C. 硬禁区

仍应禁止直接自由写入的区域：

- 资产身份字段
- 编译缓存、派生缓存、瞬态字段
- 原始导入源数据
- 大块二进制资源数据
- 未实现一致性维护的底层内部结构

---

## 4. 后续开发优先级建议

### 第一优先级：纯蓝图项目可写能力成型

- Blueprint 图拓扑写入
- AnimBlueprint 状态机与动画图写入
- BehaviorTree 拓扑写入
- WidgetBlueprint 控件树写入

### 第二优先级：角色与动画链路成型

- AnimMontage 结构写入
- AnimSequence Notify/Marker 写入
- Skeleton 的 Socket / Slot / VirtualBone 写入
- ControlRigBlueprint 的层级、姿势、图逻辑写入

### 第三优先级：继续扩展复杂结构资产

- Material / MaterialFunction 图结构写入
- NiagaraSystem / NiagaraEmitter 结构写入
- LevelSequence 结构写入
- StateTree 结构写入

### 第四优先级：补齐数据、输入、世界与物理配置链路

- DataAsset / PrimaryDataAsset 写入
- InputAction / InputMappingContext 写入
- CurveFloat / CurveLinearColor 写入
- World 写入
- PhysicsAsset 写入
- StaticMesh / SkeletalMesh 的非几何配置写入

### 第五优先级：后续扩展音频资产写入

- SoundCue / MetaSound
- SoundClass / SoundMix
- SoundAttenuation / SoundConcurrency

---

## 5. 当前阶段结论

当前已经确认的核心方向如下：

- 不再走“逐字段白名单”路线。
- 图拓扑类不能作为永久禁区，必须纳入正式写能力闭环。
- 骨骼、动画、Rig 相关编辑能力必须开放，否则角色开发链路不完整。
- 动画资产必须支持“编排层”和“事件层”写入，而不只是基础属性修改。
- 材质、特效、演出、数据配置、世界配置、物理配置也应逐步纳入写能力规划。
- 音频链路值得在后续阶段新增资产支持，补齐完整项目自动化能力。
- 后续应形成“通用属性写入 + 结构型写入 + 少量硬禁区”的正式体系。

本文档作为后续继续更新技术设计文档与拆分开发任务的依据。
