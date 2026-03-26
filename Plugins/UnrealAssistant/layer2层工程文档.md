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

## 当前尚未完全收口的 Layer2 资产类型与情况（`2026-03-27`）

为避免“某资产当前 formal Layer 2 contract 已闭环”和“某资产内部仍有未收口的 Layer 2 结构面”两种口径互相混淆，本节统一按下面规则记账：

- `已收口`：当前 formal Layer 2 contract 已完成结构 writer、按层审计、结构回滚与真实烟测。
- `待开发`：formal Layer 2 contract 仍有结构面尚未接通，或者仍停在 declaration-only。
- `待补测`：writer 与路由已接通，但由于当前项目缺少合法样本，尚未完成真实 live 烟测。
- `导出只读摘要`：当前已明确不再作为本轮 formal patch root，不纳入本轮返工顺序。

按当前代码、三层矩阵、HTTP 烟测记录与本文档补充记录对齐后，当前仍需要继续跟进的资产类型如下：

1. `AnimBlueprint`
   - 分类：`待补测`
   - 剩余内容：`/animation/asset_overrides/<entry>` 的真实 live 烟测闭环。
   - 当前情况：`/graphs/...` 与 `/animation/groups/<group>` 已完成真实闭环；`/animation/asset_overrides/<entry>` 已完成代码接入与 `dry_run` 路由验证，但当前项目缺少合法继承型 parent asset override 样本。
2. `StateTree`
   - 分类：`待补测`
   - 剩余内容：exact `/evaluators` 的真实 live 烟测闭环。
   - 当前情况：exact `/global_tasks`、exact `/bindings` 与 exact `/states` 已完成真实闭环；exact `/evaluators` 已完成代码接入与路由激活，但项目内没有合法非空 evaluator 样本。
3. `ControlRigBlueprint`
   - 分类：`待补测`
   - 剩余内容：exact `/modules/references` 的真实 live 烟测闭环。
   - 当前情况：exact `/hierarchy/elements` 已完成真实闭环；exact `/modules/references` 已完成代码接入与路由激活，但项目内没有合法 `ModularRig` 样本。

当前不再作为本轮主线返工对象、但文档里仍保留相关说明的遗留面如下：

- `Blueprint`：当前 formal Layer 2 contract `/variables/<variable>`、`/components/<component>`、`/components/<component>/attachment` 与 `/graphs/...` 已闭环；文档早期提到的接口声明等扩展结构当前并未纳入 formal patch root，因此本轮不回头重构。
- `BlackboardData`：当前 formal Layer 2 contract 只有 exact `/keys`，已闭环；`/parent/asset_path` 继续保持 declaration-only，不作为当前顺序的返工项。
- `NiagaraEmitter`：当前 formal Layer 2 contract 只有 exact `/dependencies`，已闭环；`scripts`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings` 与 `versioning` 已明确收口为导出只读摘要，不作为本轮返工项。

后续继续开发顺序以本节为准：

`AnimBlueprint -> StateTree -> ControlRigBlueprint`

执行约束补充：

- 若某项在推进时确认仍受“当前项目缺少合法样本，且不允许裸建最小资产硬凑烟测”约束，则只补代码接入说明或保留说明，不误记为已通过，然后顺延到下一项。
- 若某项已经被明确收口为“导出只读摘要”或“当前不纳入 formal patch root”，则不把它重新算回本轮主线返工范围。

## 当前 Layer2 资产范围

以下资产都存在独立 `Layer 2`，也就是存在真正需要结构 writer 的内容。

### 蓝图与图资产家族

- `WidgetBlueprint`
  `Layer 2` 内容：控件树增删改、父子关系重排、Binding 集合、Widget 动画时间线结构、蓝图图结构。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/widget_tree` 与 `/graphs/<graph_family>/<graph_name_or_guid>/...` 已完成结构 writer、按层审计、回滚与真实烟测闭环，`bindings` 与 `animations` 已明确收口为导出只读摘要，不再作为当前正式 patch root。
- `Blueprint`
  `Layer 2` 内容：变量声明集合、组件树与挂接关系、函数图/事件图/宏图/委托图的节点与连线。
  当前状态：图结构 writer、变量声明 add/remove/recreate writer、组件 add/remove/attachment writer 已部分可执行，整体仍属于 `Layer 2 partial`。
- `AnimBlueprint`
  `Layer 2` 内容：`animation.groups`、`animation.asset_overrides`、`AnimGraph`/状态机/State/Transition/Entry 的拓扑结构、节点增删改和连接改线。
  当前状态：`/graphs/...`、`/animation/groups/<group>`、`/animation/asset_overrides/<entry>` 已接入 `Layer 2` 结构 writer；`animation.groups` 已完成真实烟测闭环，`animation.asset_overrides` 已完成代码接入与 `dry_run` 路由验证，但受当前项目缺少合法继承样本限制，正式 live 烟测暂记保留。
- `ControlRigBlueprint`
  `Layer 2` 内容：Hierarchy 元素集合、Control/Space/Null 关系、模块引用与连接、`RigVM` 图结构。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/hierarchy/elements` 与 exact `/modules/references` 已接入 `Layer 2` 结构 writer，其中 `/hierarchy/elements` 已完成真实烟测闭环，`/modules/references` 因当前项目内缺少合法 `ModularRig` 样本暂记 live 补测保留；`graphs.model_graphs` 已回收为导出只读摘要，不再作为正式 patch root。

### 动画编排家族

- `AnimMontage`
  `Layer 2` 内容：Section 集合、Section 跳转关系、Slot Track、Segment、Notify、NotifyState、Sync Marker 编排。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/sections` 已完成结构 writer、按层审计、回滚与真实烟测闭环，`notifies` 收口为导出只读摘要，且 exact `/sections` 与 `Layer 1` `/defaults/*` 混发会被显式拒绝。
- `AnimSequence`
  `Layer 2` 内容：Notify、NotifyState、Sync Marker、Float Curve Key、Attribute Track 条目与编排。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/notifies` 已完成结构 writer、按层审计、回滚与真实烟测闭环（当前 contract 收口为 named point notify），且 exact `/notifies` 与 `Layer 1` `/defaults|/additive|/root_motion` 混发会被显式拒绝。
- `BlendSpace`
  `Layer 2` 内容：Sample 集合、Sample 坐标、动画引用、样本增删改、样本布局关系。
  当前状态：`Layer 1 active`，`Layer 2 active`，exact `/samples` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且 exact `/samples` 与 `Layer 1` `/defaults|/axis_settings` 混发会被显式拒绝。
- `Skeleton`
  `Layer 2` 内容：Socket 集合、Virtual Bone 集合、Notify 定义集合、Compatible Skeleton 集合。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/sockets`、`/virtual_bones`、`/animation_notifies`、`/compatible_skeletons` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且这些 exact Layer 2 根与 `Layer 1` `/sockets/<socket>/...` 混发会被显式拒绝。
- `CurveFloat`
  `Layer 2` 内容：Key 集合、时间/数值/切线/权重结构。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/keys` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且 exact `/keys` 与 `Layer 1` `/defaults/*` 混发会被显式拒绝。
- `CurveLinearColor`
  `Layer 2` 内容：RGBA 四条曲线的 Key 集合。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/curves/r`、`/curves/g`、`/curves/b`、`/curves/a` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且 exact `/curves/*` 与 `Layer 1` `/adjustments/*` 混发会被显式拒绝。

### 材质与渲染图家族

- `Material`
  `Layer 2` 内容：表达式节点集合、表达式连线、注释块、函数调用拓扑、参数节点集合。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/graph/comments` 已完成结构 writer、按层审计、回滚与真实烟测闭环，表达式拓扑、图连线、函数调用拓扑与参数节点集合已收口为导出只读摘要，不再作为正式 patch contract。
- `MaterialFunction`
  `Layer 2` 内容：参数定义集合、输入定义集合、输出定义集合、函数表达式图结构、函数调用拓扑。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/graph/comments` 已完成结构 writer、按层审计、回滚与真实烟测闭环，参数定义集合、输入输出定义集合、函数表达式图拓扑与函数调用拓扑已收口为导出只读摘要，不再作为正式 patch contract。
- `MaterialParameterCollection`
  `Layer 2` 内容：参数定义集合增删改、重命名、顺序调整、命名结构。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/parameters` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且 exact `/parameters` 与 Layer 1 `/parameters/scalar|vector/<parameter>/default_value` 混发会被显式拒绝。

### Niagara 与演出家族

- `LevelSequence`
  `Layer 2` 内容：`bindings`、`tracks`、`folders`、`marked_frames`，以及事件轨结构。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/folders` 与 exact `/marked_frames` 已接入 `Layer 2` 结构 writer，并完成真实烟测闭环；`bindings` 与 `tracks` 已回收为导出只读摘要，不再作为正式 patch root。
- `NiagaraSystem`
  `Layer 2` 内容：Emitter Handle 集合、系统级绑定结构、`user_parameters`、系统层脚本与结构关系。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/emitters` 与 exact `/user_parameters` 均已完成结构 writer、按层审计、回滚与真实烟测闭环，其中 exact `/emitters` 按完整数组替换执行，新增条目可复用导出的 `instance_object|source_emitter + version` 作为创建源。
- `NiagaraEmitter`
  `Layer 2` 内容：脚本集合、依赖集合、Renderer 集合、Event Handler 集合、Simulation Stage 集合，以及它们之间的拓扑关系。
  当前状态：`Layer 1 active`，`Layer 2 partial`；exact `/dependencies` 已完成结构 writer、按层审计、回滚与真实烟测闭环，其余复杂结构块统一收口为导出只读摘要。
- `NiagaraParameterCollection`
  `Layer 2` 内容：参数定义集合增删改、命名结构调整。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/parameters` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且当前 contract 收口为 primitive Niagara 参数定义的完整数组替换。

### AI、输入与命名集合家族

- `BehaviorTree`
  `Layer 2` 内容：树拓扑、Child 顺序、Composite 结构、Decorator / Service 挂接关系、Decorator Logic。
  当前状态：`Layer 2 active`，已完成结构 writer、按层审计、回滚与真实烟测。
- `BlackboardData`
  `Layer 2` 内容：Key 集合增删改、重命名、父表继承关系、同步 Key 结构。
  当前状态：`Layer 1 active`，`Layer 2 partial`；exact `/keys` 已完成结构 writer、按层审计、回滚与真实烟测闭环，`/parent/asset_path` 继续保持 declaration-only，且 exact `/keys` 与 Layer 1 `/keys/<key>/...` 混发会被显式拒绝。
- `StateTree`
  `Layer 2` 内容：State 层级、Transition、Task/Evaluator/Condition 集合、Property Binding 集合、子树结构。
  当前状态：`Layer 1 active`，`Layer 2 partial`；exact `/global_tasks`、exact `/bindings` 与 exact `/states` 已完成结构 writer、按层审计、回滚与真实烟测，exact `/evaluators` 已完成代码接入并在三层模型中激活；由于当前项目缺少合法非空 evaluator live 样本，`/evaluators` 真实烟测继续保留。另一个本轮已修正的错位点是：`UnrealAssistantPatchLayering.cpp` 中的 `...` 通配符不再把 exact `/states` 误判到 `Layer 1`。
- `InputAction`
  `Layer 2` 内容：Trigger 集合、Modifier 集合、顺序调整。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/triggers` 与 exact `/modifiers` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且与 Layer 1 路由混发会被显式拒绝。
- `InputMappingContext`
  `Layer 2` 内容：Mapping 集合增删改、按键映射关系、顺序结构。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/mappings` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且 exact `/mappings` 与 Layer 1 `/defaults|/input_mode_filter/options|/mappings/<mapping>/...` 混发会被显式拒绝。

### 网格、世界与物理家族

- `StaticMesh`
  `Layer 2` 内容：Socket 集合、Section 材质映射集合、简单碰撞体集合。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/sockets`、exact `/material_slots`、exact `/collision` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且这些 exact Layer 2 根与 `Layer 1` `/defaults|/material_slots/<slot>/material|/sockets/<socket>/...|/collision/...` 混发会被显式拒绝。
- `SkeletalMesh`
  `Layer 2` 内容：Mesh Socket 集合、Material Slot 集合及其结构重排。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/sockets` 与 exact `/material_slots` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且这些 exact Layer 2 根与 `Layer 1` `/bounds|/lods/<lod>/screen_size|/material_slots/<slot>/material|/sockets/<socket>/...` 混发会被显式拒绝。
- `PhysicsAsset`
  `Layer 2` 内容：Body 集合、Constraint 集合及其结构调整。
  当前状态：`Layer 1 active`，`Layer 2 active`；exact `/bodies` 与 exact `/constraints` 已完成结构 writer、按层审计、回滚与真实烟测闭环，且这些 exact Layer 2 根与 `Layer 1` `/bodies/<body>/...|/constraints/<constraint>/...` 混发会被显式拒绝。
- `World`
  `Layer 2` 内容：Streaming Level 集合、顺序、加载关系；后续如果扩展 Actor 放置与重排，也归这一层。
  当前状态：`Layer 1 active`，`Layer 2 active`；`/world_settings/...` 与 `/streaming_levels/<level>/properties/...` 已保持为既有 Layer 1 writer，exact `/streaming_levels` 已完成结构 writer、按层审计、回滚与真实烟测闭环，并额外验证 exact `/streaming_levels` 与 `Layer 1` `/world_settings/...|/streaming_levels/<level>/properties/...` 混发会被显式拒绝。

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
`WidgetBlueprint` 已完成 `Layer 2` 图结构 writer、按层审计、回滚与真实烟测；`Blueprint` 已完成变量声明与组件结构 writer 的真实烟测闭环；`AnimBlueprint` 已完成 `animation.groups` 真实烟测闭环，并完成 `animation.asset_overrides` 的代码接入与 `dry_run` 路由验证；`BehaviorTree` 已完成 `/root_decorators`、`/root_decorator_logic`、`/tree` 三条 Layer 2 路由的真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环；`StateTree` 已完成 exact `/global_tasks`、exact `/bindings` 与 exact `/states` 三条 Layer 2 结构根的真实烟测闭环，并在 exact `/states` 烟测过程中修正了共享 `patch-layer matcher` 对 `/states` 的 `Layer 1` 误判；exact `/evaluators` 已在三层模型中激活，但因缺少合法样本继续保留 live 补测。随后 `ControlRigBlueprint` 已完成 exact `/hierarchy/elements` 的真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环，exact `/modules/references` 已完成代码接入、路由激活与预检，但因当前项目只有 `IndependentRig` 样本、没有合法 `ModularRig` 样本而保留 live 补测；`graphs/model_graphs` 已回收为导出只读摘要，不再作为正式 patch root。接着 `LevelSequence` 已完成 exact `/folders` 与 exact `/marked_frames` 的真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环，并将 `bindings`、`tracks` 从正式 patch contract 回收为导出只读摘要。随后 `NiagaraSystem` 已完成 exact `/emitters` 与 exact `/user_parameters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并把 formal Layer 2 contract 正式收口到这两条结构根；接着 `NiagaraEmitter` 已完成 exact `/dependencies` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并将 `scripts`、`renderers`、`event_handlers`、`simulation_stages` 等复杂结构块统一收口为导出只读摘要；因此当前执行位置从 `NiagaraEmitter` 推进到 `NiagaraParameterCollection`。
补充更新（`2026-03-27`）：`WidgetBlueprint` 现已完成 exact `/widget_tree` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并同步修正了 exact `/widget_tree` 在 export/import 合同中的三个稳定性问题：`is_variable` 现兼容导出布尔形态、结构快照不再携带瞬态 `Slot` 引用、preview/live 对比不再因新建控件默认字段补齐产生假阳性告警。当前 smoke 资产 `/Game/UnrealAssistantSmoke/WBP_UnrealAssistantSmoke` 已确认新增 `Layer2SmokeSpacer` 后可稳定写入并回滚，`apply_patch.warnings` 与 `revert_audit.warnings` 均为空数组；因此 `WidgetBlueprint` 已从“尚未完全收口”列表移除。
补充更新（`2026-03-27`）：`NiagaraSystem` 现已完成 exact `/emitters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/emitters` 与 `Layer 1` `/defaults|/fixed_bounds` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮 smoke 资产 `/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke` 以单发射器 `Fountain` 为基线，确认 exact `/emitters` 可稳定写成“保留原 handle 并改名为 `Layer2SmokeEmitterPrimary`、切换 `enabled = false`，同时基于导出的 `instance_object + version` 复制新增 `Layer2SmokeEmitterCopy`”后再回滚；`apply_patch.warnings` 与 `revert_audit.warnings` 均为空数组。因此 `NiagaraSystem` 已从“尚未完全收口”列表移除，当前待继续跟进顺序回到 `AnimBlueprint -> StateTree -> ControlRigBlueprint`。
补充更新（`2026-03-26`）：`NiagaraParameterCollection` 现已完成 exact `/parameters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/parameters` 与 `Layer 1` `/parameters/<parameter>/default_value` 混发会被显式拒绝为 `INVALID_REQUEST`。由于此前第四、第五批仍有遗漏，`NiagaraParameterCollection` 收口后，当前补漏执行位置回切到第四批 `Material`，随后继续补完 `MaterialFunction` 与第五批动画编排结构资产。
补充更新（`2026-03-26`）：`Material` 现已完成 exact `/graph/comments` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/graph/comments` 与 `Layer 1` `/defaults/<field>` 混发会被显式拒绝为 `INVALID_REQUEST`。`Material` 收口后，当前执行位置从第四批 `Material` 顺延到第四批 `MaterialFunction`，随后继续补完第五批动画编排结构资产。
补充更新（`2026-03-26`）：`MaterialFunction` 现已完成 exact `/graph/comments` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/graph/comments` 与 `Layer 1` `/defaults/<field>` 混发会被显式拒绝为 `INVALID_REQUEST`。`MaterialFunction` 收口后，当前执行位置从第四批 `MaterialFunction` 顺延到第五批 `AnimMontage`，随后继续补完其余动画编排结构资产。
补充更新（`2026-03-26`）：`AnimMontage` 现已完成 exact `/sections` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/sections` 与 `Layer 1` `/defaults/rate_scale` 混发会被显式拒绝为 `INVALID_REQUEST`。`AnimMontage` 收口后，当前执行位置从第五批 `AnimMontage` 顺延到第五批 `AnimSequence`，随后继续补完其余动画编排结构资产。
补充更新（`2026-03-26`）：`AnimSequence` 现已完成 exact `/notifies` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/notifies` 与 `Layer 1` `/defaults/rate_scale` 混发会被显式拒绝为 `INVALID_REQUEST`。`AnimSequence` 收口后，当前执行位置从第五批 `AnimSequence` 顺延到第五批 `BlendSpace`，随后继续补完其余动画编排结构资产。
补充更新（`2026-03-26`）：`BlendSpace` 现已完成 exact `/samples` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/samples` 与 `Layer 1` `/defaults/loop` 混发会被显式拒绝为 `INVALID_REQUEST`。`BlendSpace` 收口后，当前执行位置从第五批 `BlendSpace` 顺延到第五批 `Skeleton`，随后继续补完其余动画编排结构资产。
补充更新（`2026-03-26`）：`Skeleton` 现已完成 exact `/sockets`、exact `/virtual_bones`、exact `/animation_notifies` 与 exact `/compatible_skeletons` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证这些 exact Layer 2 结构根与 `Layer 1` `/sockets/<socket>/...` 混发会被显式拒绝为 `INVALID_REQUEST`。`Skeleton` 收口后，当前执行位置从第五批 `Skeleton` 顺延到第五批 `CurveFloat`，随后继续补完其余动画编排结构资产。
补充更新（`2026-03-26`）：`CurveFloat` 现已完成 exact `/keys` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/keys` 与 `Layer 1` `/defaults/default_value` 混发会被显式拒绝为 `INVALID_REQUEST`。同时本轮修正了 preview/live 仅因浮点精度扩展造成的误告警，`apply_patch.warnings` 已恢复为空数组。`CurveFloat` 收口后，当前执行位置从第五批 `CurveFloat` 顺延到第五批 `CurveLinearColor`。
补充更新（`2026-03-26`）：`CurveLinearColor` 现已完成 exact `/curves/r`、`/curves/g`、`/curves/b`、`/curves/a` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/curves/*` 与 `Layer 1` `/adjustments/*` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮同时修复了 `revert_audit` 回放时对“完整 channel 对象”输入的兼容与 preview/live 假阳性告警，`apply_patch.warnings` 已恢复为空数组。`CurveLinearColor` 收口后，当前执行位置从第五批 `CurveLinearColor` 顺延到第六批 `MaterialParameterCollection`。
补充更新（`2026-03-26`）：`MaterialParameterCollection` 现已完成 exact `/parameters` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/parameters` 与 `Layer 1` `/parameters/scalar|vector/<parameter>/default_value` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮同时修复了 preview/live 仅因浮点表示与派生索引字段差异导致的假阳性告警，`apply_patch.warnings` 已恢复为空数组。`MaterialParameterCollection` 收口后，当前执行位置从第六批 `MaterialParameterCollection` 顺延到第七批 `BlackboardData`。
补充更新（`2026-03-26`）：`BlackboardData` 现已完成 exact `/keys` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/keys` 与 `Layer 1` `/keys/<key>/description|category|instance_synced|key_type/properties/<field>` 混发会被显式拒绝为 `INVALID_REQUEST`。`BlackboardData` 收口后，当前执行位置从第七批 `BlackboardData` 顺延到第七批 `InputAction`。
补充更新（`2026-03-26`）：`InputAction` 现已完成 exact `/triggers` 与 exact `/modifiers` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/triggers|/modifiers` 与 `Layer 1` `/defaults|/player_mappable_settings|/triggers/<trigger>/properties/<field>|/modifiers/<modifier>/properties/<field>` 混发会被显式拒绝为 `INVALID_REQUEST`。`InputAction` 收口后，当前执行位置从第七批 `InputAction` 顺延到第七批 `InputMappingContext`。
补充更新（`2026-03-26`）：`InputMappingContext` 现已完成 exact `/mappings` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/mappings` 与 `Layer 1` `/defaults|/input_mode_filter/options|/mappings/<mapping>/...` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮使用项目内真实资产 `/Game/Variant_Combat/Input/IMC_Combat` 做顺序结构烟测，确认前两条 mapping 键位可在 `W/S -> S/W -> W/S` 闭环中稳定写入并回滚。`InputMappingContext` 收口后，当前执行位置从第七批 `InputMappingContext` 顺延到第八批 `StaticMesh`。
补充更新（`2026-03-26`）：`StaticMesh` 现已完成 exact `/sockets`、exact `/material_slots` 与 exact `/collision` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证这些 exact Layer 2 结构根与 `Layer 1` `/defaults|/material_slots/<slot>/material|/sockets/<socket>/...|/collision/...` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮使用 smoke 资产 `/Game/UnrealAssistantSmoke/SM_UnrealAssistantSmoke` 做整组结构替换烟测，确认 2 个 material slots、2 个 sockets 与 `1 sphere + 1 box + 1 capsule + 1 convex` 的 simple collision 基线可稳定写成 `SmokeSocketAlt + SmokeSocketBase + SmokeSocketLive`、`SmokeSlotB -> SmokeSlotA` 顺序及完整 `/collision` 替换后再回滚。`StaticMesh` 收口后，当前执行位置从第八批 `StaticMesh` 顺延到第八批 `SkeletalMesh`。
补充更新（`2026-03-26`）：`SkeletalMesh` 现已完成 exact `/sockets` 与 exact `/material_slots` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证这些 exact Layer 2 结构根与 `Layer 1` `/bounds|/lods/<lod>/screen_size|/material_slots/<slot>/material|/sockets/<socket>/...` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮使用 smoke 资产 `/Game/UnrealAssistantSmoke/SKM_UnrealAssistantSmoke` 做整组结构替换烟测，确认 2 个 material slots、2 个 mesh-owned sockets 与 `3 x LOD * 2 section` 基线可稳定写成 `SmokeSlotB -> SmokeSlotA` 顺序、全部 section 归属 `SmokeSlotB`，以及 `SmokeSocketAlt + SmokeSocketBase + SmokeSocketLive` 的 mesh socket 集合后再回滚；同时修正了 `dry_run` 预览快照未同步刷新 `defaults.socket_count` / `defaults.material_slot_count` 导致的 preview/live 假阳性告警，`apply_patch.warnings` 与 `revert_audit.warnings` 已恢复为空数组。`SkeletalMesh` 收口后，当前执行位置从第八批 `SkeletalMesh` 顺延到第八批 `PhysicsAsset`。
补充更新（`2026-03-27`）：`PhysicsAsset` 现已完成 exact `/bodies` 与 exact `/constraints` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证这些 exact Layer 2 结构根与 `Layer 1` `/bodies/<body>/...|/constraints/<constraint>/...` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮使用 smoke 资产 `/Game/UnrealAssistantSmoke/PA_UnrealAssistantSmoke` 做整组结构替换烟测，确认 `22 bodies / 23 constraints` 基线可稳定写成移除 `hand_l` body 与对应 constraint、同时改写保留条目 `foot_l.consider_for_bounds = false` 与 `spine_02.disable_collision = false` 的组合后再回滚；`apply_patch.warnings` 与 `revert_audit.warnings` 均保持为空数组。`PhysicsAsset` 收口后，当前执行位置从第八批 `PhysicsAsset` 顺延到第八批 `World`。
补充更新（`2026-03-27`）：`World` 现已完成 exact `/streaming_levels` 的真实 `inspect_asset -> export_asset_json -> dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，并额外验证 exact `/streaming_levels` 与 `Layer 1` `/world_settings/...|/streaming_levels/<level>/properties/...` 混发会被显式拒绝为 `INVALID_REQUEST`。本轮使用 smoke 资产 `/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke` 做整组结构替换烟测，确认 `2` 个 streaming levels 的基线可稳定写成“仅保留 `W_UnrealAssistantSmoke_SubB`、同时改写其 load/visibility/editor-visibility 与 transform”后再回滚；`apply_patch.warnings` 与 `revert_audit.warnings` 均保持为空数组。`World` 收口后，原主线 formal Layer 2 contract 已基本补齐；但按“资产类型内部仍有未收口 Layer 2 结构面或 live 补测缺口”的严格口径，后续仍需继续跟进 `AnimBlueprint`、`StateTree` 与 `ControlRigBlueprint`，具体见上文“当前尚未完全收口的 Layer2 资产类型与情况”。

补充保留说明：项目当前两个 `StateTree` 样本的 `evaluators` 都为空，按本轮约束不通过“裸建最小 evaluator”去硬凑烟测，因此 exact `/evaluators` 继续记为“代码接入 + 路由激活 + live 补测保留”。后续需要拿到一个真实、非空 evaluator 样本后，再回到 `StateTree /evaluators` 完成正式 smoke。

补充保留说明：项目当前 `/Game` 下已抽样的 4 个 `ControlRigBlueprint` 样本都属于 `IndependentRig`，没有任何一个能暴露 `ModularRigController`；因此 exact `/modules/references` 继续记为“代码接入 + 路由激活 + live 补测保留”，不误记为已通过。

补充保留说明：`LevelSequence` 导出里的 `bindings` 与 `tracks` 虽然已经足够深读，但当前仍缺少稳定的对象身份与通用重建规则；为避免后续返工，本轮只把 exact `/folders` 与 exact `/marked_frames` 纳入正式 Layer 2 contract，`bindings` / `tracks` 统一改记为导出只读摘要。

补充收口说明：`NiagaraSystem` 当前已把 exact `/emitters` 与 exact `/user_parameters` 一并纳入正式 Layer 2 contract。其中 exact `/emitters` 按完整数组替换执行，现阶段要求每个新增条目都复用导出的 `instance_object` 或 `source_emitter` 之一，并携带稳定 `version`；匹配到现有 handle 的条目会尽量保留原 handle id，而 add/remove 混合替换仍可能产生新的 handle id 与 unique instance name。与此同时，exact `/emitters|/user_parameters` 不能与 `Layer 1` 的 `/defaults`、`/fixed_bounds` 在同一次 `apply_patch` 里混发。

补充保留说明：`NiagaraEmitter` 当前只把 exact `/dependencies` 纳入正式 Layer 2 contract，且按完整数组替换执行；`Self` 依赖在导出里会稳定呈现为 `binding_mode = Self`、`emitter_name = None`。为避免后续返工，`scripts`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings` 与 `versioning` 本轮统一保留为导出只读摘要，且 exact `/dependencies` 不能与 `Layer 1` 的 `/defaults`、`/fixed_bounds` 在同一次 `apply_patch` 里混发。
补充保留说明：`NiagaraParameterCollection` 当前已把 exact `/parameters` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 contract 只接收稳定的 primitive Niagara 参数定义类型：`Bool`、`Float`、`Integer`、`Vector 2D`、`Vector`、`Vector 4`、`Color`、`Quat`。为避免后续返工，Data Interface / UObject 类型参数定义本轮仍不纳入 exact `/parameters`；当资产链接了 `source_material_collection` 时，exact `/parameters` 会被显式阻断，要求改走源 `MaterialParameterCollection`；同时 exact `/parameters` 不能与 `Layer 1` 的 `/parameters/<parameter>/default_value` 在同一次 `apply_patch` 里混发。
补充保留说明：`Material` 当前已把 exact `/graph/comments` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateMaterialSmoke` 固定重置到单一 comment。为避免后续返工，表达式集合、图连线、函数调用拓扑与参数节点集合本轮统一保留为导出只读摘要，不再作为正式 patch root；同时 exact `/graph/comments` 不能与 `Layer 1` 的 `/defaults`、`/usage`、`/graph/root_inputs/<input>/constant`、`/graph/expressions/<expression>/properties/<field>` 在同一次 `apply_patch` 里混发。
补充保留说明：`MaterialFunction` 当前已把 exact `/graph/comments` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateMaterialFunctionSmoke` 固定重置到单一 comment。为避免后续返工，参数定义集合、输入输出定义集合、函数表达式图拓扑与函数调用拓扑本轮统一保留为导出只读摘要，不再作为正式 patch root；同时 exact `/graph/comments` 不能与 `Layer 1` 的 `/defaults`、`/interface/inputs|outputs/<entry>/properties/<field>`、`/graph/expressions/<expression>/properties/<field>` 在同一次 `apply_patch` 里混发。
补充保留说明：`AnimMontage` 当前已把 exact `/sections` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateAnimMontageSmoke` 固定重置到两段 section：`UA_SmokeStart -> UA_SmokeLoop`。为避免后续返工，`notifies` 继续保留为导出只读摘要，不再作为正式 patch root；同时 exact `/sections` 不能与 `Layer 1` 的 `/defaults/rate_scale`、`/defaults/enable_auto_blend_out`、`/defaults/blend_in/blend_time`、`/defaults/blend_out/blend_time` 在同一次 `apply_patch` 里混发。
补充保留说明：`AnimSequence` 当前已把 exact `/notifies` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateAnimSequenceSmoke` 固定重置到单轨两项 named notify：`UA_SmokeNotifyStart / UA_SmokeNotifyEnd`。为避免后续返工，exact `/notifies` 目前只接受带 `track_index` 与 `track_name` 的 named point notify；notify object、notify state、`duration`、`sync_markers`、`float_curves` 与 `attributes` 本轮统一保留为导出只读摘要或 declaration-only，不纳入正式 patch root；同时 exact `/notifies` 不能与 `Layer 1` 的 `/defaults`、`/additive`、`/root_motion` 在同一次 `apply_patch` 里混发。
补充保留说明：`BlendSpace` 当前已把 exact `/samples` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateBlendSpaceSmoke` 固定重置到三角基线样本：`MM_Idle @ (-180,0)`、`MF_Unarmed_Walk_Fwd @ (180,0)`、`MF_Unarmed_Walk_Bwd @ (0,600)`。为避免后续返工，exact `/samples` 当前只接受稳定的 `animation`、`sample_value` 与 `rate_scale` 三元组；`sample_value` 必须留在当前 `axis_settings` 边界内，`sample_value.z` 必须保持 `0`，且 exact `/samples` 不能与 `Layer 1` 的 `/defaults`、`/axis_settings` 在同一次 `apply_patch` 里混发。
补充保留说明：`Skeleton` 当前已把 exact `/sockets`、exact `/virtual_bones`、exact `/animation_notifies` 与 exact `/compatible_skeletons` 纳入正式 Layer 2 contract，且均按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateSkeletonSmoke` 固定重置到单一 socket `SmokeSocketRoot`、单一 virtual bone `VB SmokeRootPelvis`、单一 notify `UA_SkeletonSmokeNotifyBaseline` 与单一 compatible skeleton。为避免后续返工，exact `/sockets` 当前只接受 `name`、`bone_name`、`force_always_animated` 与 `relative_transform.location|rotation|scale` 的稳定结构，exact `/virtual_bones` 只接受 `name`、`source_bone`、`target_bone` 三元组，exact `/compatible_skeletons` 使用导出同形的 Skeleton 对象路径字符串并显式拒绝自引用；同时这些 exact Layer 2 根不能与 `Layer 1` `/sockets/<socket>/...` 在同一次 `apply_patch` 里混发。
补充保留说明：`CurveFloat` 当前已把 exact `/keys` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateCurveFloatSmoke` 固定重置到 3 个 key、`default_value = 0.15`、`pre_infinity_extrap = RCCE_Constant`、`post_infinity_extrap = RCCE_Linear`。为避免后续返工，exact `/keys` 当前只接受 `time`、`value`、`interp_mode`、`tangent_mode`、`tangent_weight_mode`、`arrive_tangent`、`arrive_tangent_weight`、`leave_tangent`、`leave_tangent_weight` 的完整结构，duplicate time 会被显式拒绝，且不能与 `Layer 1` 的 `/defaults/*` 在同一次 `apply_patch` 里混发。
补充保留说明：`CurveLinearColor` 当前已把 exact `/curves/r`、`/curves/g`、`/curves/b`、`/curves/a` 纳入正式 Layer 2 contract，且按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateCurveLinearColorSmoke` 固定重置到 4 通道基线 key 集合。为避免后续返工，exact `/curves/*` 当前接受“完整 key 数组”或“含 keys 的完整 channel 对象”两种同义输入形状（以兼容审计回放），duplicate time 会被显式拒绝，且不能与 `Layer 1` 的 `/adjustments/*` 在同一次 `apply_patch` 里混发。
补充保留说明：`MaterialParameterCollection` 当前已把 exact `/parameters` 纳入正式 Layer 2 contract，并按完整 `scalar + vector` 参数定义数组替换执行；当前 contract 要求每个条目提供稳定 `name` 与 `default_value`，`id` 可沿用导出值或由 writer 自动补全，且会显式拒绝重复 `name` 或重复 `id`。为避免后续返工，exact `/parameters` 不能与 `Layer 1` `/parameters/scalar|vector/<parameter>/default_value` 在同一次 `apply_patch` 里混发。
补充保留说明：`BlackboardData` 当前已把 exact `/keys` 纳入正式 Layer 2 contract，并按完整 key 数组替换执行；当前 contract 要求每个 key 条目提供稳定 `name`、`key_type.class` 与 `key_type.properties`，并显式拒绝重复 key 名。为避免后续返工，`/parent/asset_path` 继续保持 declaration-only，且 exact `/keys` 不能与 `Layer 1` `/keys/<key>/...` 在同一次 `apply_patch` 里混发。
补充保留说明：`InputAction` 当前已把 exact `/triggers` 与 exact `/modifiers` 纳入正式 Layer 2 contract，并按完整数组替换执行；每个条目必须提供稳定 `object_class`，`properties` 可使用导出同形的属性数组（`name/value`）或对象映射。为避免后续返工，exact `/triggers|/modifiers` 不能与 Layer 1 `/defaults/*`、`/player_mappable_settings/<field>`、`/triggers/<trigger>/properties/<field>`、`/modifiers/<modifier>/properties/<field>` 在同一次 `apply_patch` 里混发。
补充保留说明：`StaticMesh` 当前已把 exact `/sockets`、exact `/material_slots` 与 exact `/collision` 纳入正式 Layer 2 contract，并分别按完整数组或完整对象替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateStaticMeshSmoke` 固定重置到 `SmokeSlotA + SmokeSlotB` 两个材质槽、`SmokeSocketAlt + SmokeSocketBase` 两个 socket，以及 `1 sphere + 1 box + 1 capsule + 1 convex` 的 simple collision 组合。为避免后续返工，exact `/sockets` 当前只接受稳定的 `name`、`tag` 与 `relative_transform.location|rotation|scale` 结构，exact `/material_slots` 要求保持唯一 `slot_name`、显式 `sections` 覆盖并保留 slot 顺序，exact `/collision` 当前只覆盖稳定 simple collision 集合与共享 `BodySetup` 标志，不把复杂碰撞派生数据纳入写面；同时这些 exact Layer 2 根不能与 `Layer 1` `/defaults`、`/material_slots/<slot>/material`、`/sockets/<socket>/...`、`/collision/...` 在同一次 `apply_patch` 里混发。
补充保留说明：`SkeletalMesh` 当前已把 exact `/sockets` 与 exact `/material_slots` 纳入正式 Layer 2 contract，并均按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreateSkeletalMeshSmoke` 固定重置到 `SmokeSlotA + SmokeSlotB` 两个材质槽、`SmokeSocketAlt + SmokeSocketBase` 两个 mesh-owned socket，以及 `3` 个 LOD 各 `2` 个 render section 全部归属 `SmokeSlotA` 的 section 映射。为避免后续返工，exact `/sockets` 当前只接受 mesh-owned socket 的稳定结构：`name`、`bone_name`、`force_always_animated` 与 `relative_transform.location|rotation|scale`，并按 socket 名字 canonicalize；exact `/material_slots` 要求保持唯一 `slot_name`、保留 slot 顺序，并显式覆盖每一个当前 render section 且只能覆盖一次，不把继承自 `Skeleton` 的 socket 或原始导入几何纳入写面；同时这些 exact Layer 2 根不能与 `Layer 1` `/bounds`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/...` 在同一次 `apply_patch` 里混发。
补充保留说明：`PhysicsAsset` 当前已把 exact `/bodies` 与 exact `/constraints` 纳入正式 Layer 2 contract，并均按完整数组替换执行；当前 smoke 基线会由 `UnrealAssistant.CreatePhysicsAssetSmoke` 固定重置到 `22` 个 bodies 与 `23` 个 constraints。为避免后续返工，exact `/bodies` 当前只接受已物化 body setup 的稳定结构：`name`、`consider_for_bounds`、`double_sided_geometry`、`simple_physical_material` 与 primitive count 摘要，且会按 body 名字 canonicalize 并强制保持导出的 primitive 计数不变；exact `/constraints` 当前只接受已物化 constraint template 的稳定结构：`name`、`child_bone`、`parent_bone`、`disable_collision` 与 6 个 motion 字段，并按 `name + child_bone + parent_bone` canonicalize。两条 exact Layer 2 根不能与 `Layer 1` `/bodies/<body>/...`、`/constraints/<constraint>/...` 在同一次 `apply_patch` 里混发，且最终 constraint 集合必须仍然只引用最终 `/bodies` 集合中存在的 body。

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
