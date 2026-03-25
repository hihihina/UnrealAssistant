# Layer2 层工程文档

## 文档定位

- 本文档负责当前逐资产 `Layer 2` 收口的执行顺序、资产范围和阶段安排。
- 这里的 `Layer 2` 指“结构型写入层”，也就是命名集合、拓扑、节点连线、树结构、时间线结构、样本布局、参数定义集合这类“增删改连”的 writer。
- 当前讨论的 “B 类统一结构收口”，本质上就是先把这些资产推进到 `Layer 2 structure writer` 可执行；但本阶段不只 `B 类`，很多 `A 类` 资产也已经完成 `Layer 1`，仍然有待补的 `Layer 2` 结构面。
- 后续 `Layer 2` 开发顺序以本文档的“当前唯一开发顺序”为准。
- 单个资产的三层归属、真实导出块、声明状态与激活状态，以 [Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md](./Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md) 为准。
- 底层协议、dispatcher、审计、回滚和 writer 机制设计，以 [Unreal_AI_Asset_Bridge_Technical_Design_CN.md](./Unreal_AI_Asset_Bridge_Technical_Design_CN.md) 为准。
- 智能体调用方式与接口使用习惯，以 [Unreal_AI_Asset_Bridge_Agent_Guide_CN.md](./Unreal_AI_Asset_Bridge_Agent_Guide_CN.md) 为准。
- 资产命令与运行时命令边界，以 `Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md` 为准。
- `Layer 2` 阶段每完成一种资产，仍然必须同步补齐 5 件事：结构 writer、本层显式拒绝规则、按层审计快照、结构级回滚、真实烟测。
- 若某资产类型在当前项目中没有可复用的合法样本，且“裸建最小资产”会触发引擎级报错、ensure 或崩溃，则该资产本轮 `Layer 2` 只允许记录为“代码接入/编译完成，真实烟测保留”，并必须在本文档中明确写出未烟测原因、阻塞条件和后续补测方式，不能误记为已完成结构闭环。

## 一句话结论

- `B 类统一结构收口`，就是先把“已经读得够深、Layer 1 已基本完成，但结构层仍停在 declaration-only”的资产做成真正可执行的 `Layer 2 writer`。
- 但 `Layer 2` 阶段的目标不只是 `B 类`；凡是存在独立结构层的资产，最终都要在这一阶段完成闭环。
- 当前真正没有独立 `Layer 2` 的资产，不进入本文档主开发顺序。

## 不进入当前 Layer2 排期的资产

以下资产当前没有独立 `Layer 2`，或者默认不把结构面单列成 `Layer 2`，因此不作为本轮主排期对象：

- `Texture2D`
- `TextureRenderTarget2D`
- `MaterialInstance`
- `DataAsset`
- `PrimaryDataAsset`

注：

- `DataAsset / PrimaryDataAsset` 并不是“永远没有结构层”，而是当前通用模型下默认不单列独立 `Layer 2`；只有某个具体子类内部本来就存在命名集合、拓扑结构或独立子对象关系时，才再单独扩成轻量结构层。

## 当前 Layer2 资产范围

以下资产都存在独立 `Layer 2`，也就是存在真正需要结构 writer 的内容。

### 蓝图与图资产家族

- `WidgetBlueprint`
  `Layer 2` 内容：控件树增删改、父子关系重排、Binding 集合、Widget 动画时间线结构、蓝图图结构。
  当前状态：`Layer 1 active`，`Layer 2 partial`；`/graphs/<graph_family>/<graph_name_or_guid>/...` 已可执行，`widget_tree`/`bindings`/`animations` 仍待接通。
- `Blueprint`
  `Layer 2` 内容：变量声明集合、组件树与挂接关系、函数图/事件图/宏图/委托图的节点与连线。
  当前状态：图结构 writer、变量声明 add/remove/recreate writer、组件 add/remove/attachment writer 已部分可执行，整体仍属于 `Layer 2 partial`。
- `AnimBlueprint`
  `Layer 2` 内容：`animation.groups`、`animation.asset_overrides`、`AnimGraph`/状态机/State/Transition/Entry 的拓扑结构、节点增删改和连接改线。
  当前状态：`/graphs/...`、`/animation/groups/<group>`、`/animation/asset_overrides/<entry>` 已接入 `Layer 2` 结构 writer；`animation.groups` 已完成真实烟测闭环，`animation.asset_overrides` 已完成代码接入与 `dry_run` 路由验证，但受当前项目缺少合法继承样本限制，正式 live 烟测暂记保留。
- `ControlRigBlueprint`
  `Layer 2` 内容：Hierarchy 元素集合、Control/Space/Null 关系、模块引用与连接、`RigVM` 图结构。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。

### 动画编排家族

- `AnimMontage`
  `Layer 2` 内容：Section 集合、Section 跳转关系、Slot Track、Segment、Notify、NotifyState、Sync Marker 编排。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `AnimSequence`
  `Layer 2` 内容：Notify、NotifyState、Sync Marker、Float Curve Key、Attribute Track 条目与编排。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `BlendSpace`
  `Layer 2` 内容：Sample 集合、Sample 坐标、动画引用、样本增删改、样本布局关系。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `Skeleton`
  `Layer 2` 内容：Socket 集合、Virtual Bone 集合、Notify 定义集合、Compatible Skeleton 集合。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `CurveFloat`
  `Layer 2` 内容：Key 集合、时间/数值/切线/权重结构。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `CurveLinearColor`
  `Layer 2` 内容：RGBA 四条曲线的 Key 集合。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。

### 材质与渲染图家族

- `Material`
  `Layer 2` 内容：表达式节点集合、表达式连线、注释块、函数调用拓扑、参数节点集合。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `MaterialFunction`
  `Layer 2` 内容：参数定义集合、输入定义集合、输出定义集合、函数表达式图结构、函数调用拓扑。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `MaterialParameterCollection`
  `Layer 2` 内容：参数定义集合增删改、重命名、顺序调整、命名结构。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。

### Niagara 与演出家族

- `LevelSequence`
  `Layer 2` 内容：`bindings`、`tracks`、`folders`、`marked_frames`，以及事件轨结构。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `NiagaraSystem`
  `Layer 2` 内容：Emitter Handle 集合、系统级绑定结构、`user_parameters`、系统层脚本与结构关系。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `NiagaraEmitter`
  `Layer 2` 内容：脚本集合、依赖集合、Renderer 集合、Event Handler 集合、Simulation Stage 集合，以及它们之间的拓扑关系。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `NiagaraParameterCollection`
  `Layer 2` 内容：参数定义集合增删改、命名结构调整。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。

### AI、输入与命名集合家族

- `BehaviorTree`
  `Layer 2` 内容：树拓扑、Child 顺序、Composite 结构、Decorator / Service 挂接关系、Decorator Logic。
  当前状态：`Layer 2 active`，已完成结构 writer、按层审计、回滚与真实烟测。
- `BlackboardData`
  `Layer 2` 内容：Key 集合增删改、重命名、父表继承关系、同步 Key 结构。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `StateTree`
  `Layer 2` 内容：State 层级、Transition、Task/Evaluator/Condition 集合、Property Binding 集合、子树结构。
  当前状态：`Layer 1 active`，`Layer 2 partial`；exact `/global_tasks` 已完成结构 writer、按层审计、回滚与真实烟测，exact `/evaluators` 已完成代码接入，exact `/bindings` 已在源码侧补齐 root parameter bag GUID 导出与结构 writer，exact `/states` 也已在源码侧接入递归 structure writer 与结构后校验；但当前运行中的 Unreal Editor 会话仍加载旧 DLL，且标准 `Build.bat` 会在链接阶段被当前被占用的 `UnrealEditor-UnrealAssistant.dll` 阻塞，因此 `/bindings` 与 `/states` 真实烟测统一暂记阻塞；由于当前项目缺少合法 evaluator live 样本，`/evaluators` 烟测继续保留。
- `InputAction`
  `Layer 2` 内容：Trigger 集合、Modifier 集合、顺序调整。
  当前状态：读取与分层声明已清楚，当前仍缺正式结构 writer。
- `InputMappingContext`
  `Layer 2` 内容：Mapping 集合增删改、按键映射关系、顺序结构。
  当前状态：读取与分层声明已清楚，当前仍缺正式结构 writer。

### 网格、世界与物理家族

- `StaticMesh`
  `Layer 2` 内容：Socket 集合、Section 材质映射集合、简单碰撞体集合。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `SkeletalMesh`
  `Layer 2` 内容：Mesh Socket 集合、Material Slot 集合及其结构重排。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `PhysicsAsset`
  `Layer 2` 内容：Body 集合、Constraint 集合及其结构调整。
  当前状态：`Layer 1 active`，`Layer 2 declaration-only`。
- `World`
  `Layer 2` 内容：Streaming Level 集合、顺序、加载关系；后续如果扩展 Actor 放置与重排，也归这一层。
  当前状态：结构范围已定义，但正式 writer 尚未接通。

## 当前 Layer2 工程判断

结合当前代码、矩阵文档和 `Layer1层工程文档.md`，可以把 `Layer 2` 阶段理解成三类工作：

- 第一类：把已经“读得完整、Layer 1 已稳定、用户价值最高”的资产先推进到 `Layer 2` 可执行。
- 第二类：把已经有部分结构 writer 基础的资产，从“局部可执行”推进到“全结构收口”。
- 第三类：把还只有声明、但结构面边界已经很清晰的资产，按统一 writer 框架逐个接通。

这意味着当前阶段不是“随机挑一个最简单的结构集合来做”，而是：

- 先做 `B 类统一结构收口`
- 再做已有部分结构能力的图/树资产
- 最后再做纯 declaration-only 的集合型、资源型结构 writer

## 当前唯一开发顺序

以下顺序是当前继续开发 `Layer 2` 时唯一采用的排期顺序。  
三层矩阵文档里的“初始化优先级参考”只保留为建模参考，不直接作为当前施工排期。

### 推荐路线

先收口 `B 类`
再收口已有局部结构能力的图资产
再做纯 declaration-only 的结构集合资产
最后处理资源集合、物理集合和世界结构

这样最快，因为：

- `WidgetBlueprint` 是当前唯一明确留在 `B 类` 的资产，读取闭环和 `Layer 1` 都已经够完整，最适合作为 `Layer 2` 第一站。
- `Blueprint / AnimBlueprint` 已经不是“从零开始”，它们的 `/graphs/...` 路由已经有部分结构 writer 基础，继续推进复用收益最高。
- `BehaviorTree / StateTree / ControlRigBlueprint / Material / MaterialFunction / LevelSequence` 都属于高价值结构资产，但各自需要独立的图、树、时间线或模块关系 writer，适合在图资产收口后继续推进。
- `Niagara`、输入、黑板、网格、物理、世界这几组虽然结构边界清楚，但更依赖统一的命名集合 writer、对象身份保持、顺序维护和结构级回滚，因此放在后续更稳。

### 具体执行顺序

第一批，`B 类统一结构收口组`：
`WidgetBlueprint`

第二批，`蓝图图结构收口组`：
`Blueprint -> AnimBlueprint`

第三批，`AI / 状态 / Rig 图结构组`：
`BehaviorTree -> StateTree -> ControlRigBlueprint`

第四批，`材质与函数图结构组`：
`Material -> MaterialFunction`

第五批，`动画编排结构组`：
`AnimMontage -> AnimSequence -> BlendSpace -> Skeleton -> CurveFloat -> CurveLinearColor`

第六批，`演出与 Niagara 结构组`：
`LevelSequence -> NiagaraSystem -> NiagaraEmitter -> NiagaraParameterCollection -> MaterialParameterCollection`

第七批，`命名集合与输入结构组`：
`BlackboardData -> InputAction -> InputMappingContext`

第八批，`资源集合与空间结构组`：
`StaticMesh -> SkeletalMesh -> PhysicsAsset -> World`

当前执行位置：
`WidgetBlueprint` 已完成 `Layer 2` 图结构 writer、按层审计、回滚与真实烟测；`Blueprint` 已完成变量声明与组件结构 writer 的真实烟测闭环；`AnimBlueprint` 已完成 `animation.groups` 真实烟测闭环，并完成 `animation.asset_overrides` 的代码接入与 `dry_run` 路由验证；`BehaviorTree` 已完成 `/root_decorators`、`/root_decorator_logic`、`/tree` 三条 Layer 2 路由的真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环；`StateTree` 已进入 Layer 2 第二阶段收口，exact `/global_tasks` 已完成真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环，exact `/evaluators` 已在三层模型中激活但因缺少合法样本暂记 live 烟测保留，exact `/bindings` 与 exact `/states` 已完成源码接线；其中 `/states` 已补齐递归 canonicalize/apply、`ValidateStateTree` 收尾与绑定清理。当前 `Build.bat` 能把 `UnrealAssistantStateTreeWriter.cpp` 成功编到目标对象文件，但链接阶段会被运行中的 `UnrealEditor-UnrealAssistant.dll` 文件锁阻塞，live `inspect_asset/export_asset_json` 因此仍停留在旧模块视图，所以 `/bindings` 与 `/states` 统一暂缓 smoke。当前仍在 `StateTree` 资产内继续收口，先等待安全的 runtime reload / 会话切换，再决定是否进入 `ControlRigBlueprint`。

补充阻塞说明：当前仓库里存在未提交的项目内容资产改动，本轮为了避免误伤这些脏资产，没有强制关闭或重启编辑器；当前运行中的编辑器又锁住了 `UnrealEditor-UnrealAssistant.dll`，导致标准构建无法安全链接新的插件模块。待拿到安全的重载窗口后，再回到 `StateTree /bindings` 与 `StateTree /states` 完成 live 烟测。

## 这条路线的关键原则

`Layer 2` 阶段不要再回头扩散式补 `Layer 1`，而是专注把“结构 writer + 按层审计 + 结构级回滚 + 烟测”做闭环。

每做完一个资产，要同时补 5 件事：

- 把真实导出块和声明路由彻底对齐
- 接通该资产的 `Layer 2 structure writer`
- 第 3 层统一拒绝并返回明确错误
- 审计快照补齐结构层前后状态
- 完成至少一条真实 `Layer 2` 烟测和一条 `Layer 3` 拒绝测试

如果某资产当前无法做真实 `Layer 2` 烟测，只能保留为“烟测保留”，则必须同步补一条保留说明，写清楚：

- 为什么当前项目里没有合法样本可用
- 为什么裸建最小资产不合法或不稳定
- 后续需要什么样的真实样本来补测

继续保持“一种资产一次提交”，不要把多个资产混在一个提交里。

只有在多个资产明显共用同一套结构 helper 时，才允许先插一个小的基础设施提交；否则就跟着第一个资产一起落地。

## 当前阶段目标

当前阶段的目标不是“让所有资产都先有一点点结构写能力”，而是：

- 先把 `WidgetBlueprint`、`Blueprint`、`AnimBlueprint` 这条最影响 AI 自动开发闭环的主链做成真正可执行的 `Layer 2`
- 再把图/树/时间线/模块关系这些高价值结构 writer 逐类收口
- 最后再补命名集合型和资源集合型结构 writer

当这份文档中的第一到第三批开始陆续完成后，插件才算真正从“属性可写”推进到“结构可写”阶段。
