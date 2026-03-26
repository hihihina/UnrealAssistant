# Unreal AI Asset Bridge 三层模型资产分层矩阵（CN）

## 1. 文档目的

本文档用于回答两个问题：

1. 当前插件范围内，哪些 Unreal 常见资产必须纳入“三层写闭环模型”。
2. 每类资产内部的内容，哪些应归入第 1 层、第 2 层、第 3 层。

本文档是后续“全资产三层模型初始化”的分层基线。  
后续实现时，不再临时按感觉决定某个字段应该怎么写，而是以本文档为准：

- 先判断该修改属于哪一层
- 再决定走通用属性写入器、结构型写入器，还是直接拒绝

## 1.1 文档定位与使用方式

- 本文档负责回答“某类资产到底有哪些真实导出块、这些内容分别属于哪一层、当前初始化到了什么程度”。
- 本文档是三层模型的资产真相表，不是当前逐资产开发排期表。
- 若要看“接下来先做哪个资产”，以 [Layer1层工程文档.md](./Layer1层工程文档.md) 为准。
- 若要看底层实现机制、Patch 协议、审计与回滚框架，以 [Unreal_AI_Asset_Bridge_Technical_Design_CN.md](./Unreal_AI_Asset_Bridge_Technical_Design_CN.md) 为准。
- 若文档声明与真实代码状态冲突，以 `inspect_asset`、`supported_patch_roots`、dispatcher 注册状态和源码实现为准。

---

## 2. 三层模型定义

### 2.1 第 1 层：通用属性写入层

适用于以下内容：

- 已导出、可反射、可序列化、可审计的普通编辑器属性
- 标量、枚举、字符串、名称、文本、资源引用
- 安全的结构体字段
- 安全的数组、映射、集合型配置数据
- 不改变图拓扑、树拓扑、时间线拓扑、命名元素集合拓扑的修改

这一层的典型特征是：

- 修改的是“已有对象的值”
- 不新建、不删除、不重排结构节点
- 可以走统一的 JSON Patch 风格接口

### 2.2 第 2 层：结构型写入层

适用于以下内容：

- 图结构
- 树结构
- 状态机结构
- 控件树结构
- 时间轴编排结构
- 命名元素集合的增删改
- 插槽、Socket、Section、Notify、Track、State、Transition、Key、模块栈等结构对象

这一层的典型特征是：

- 修改的是“对象之间的组织关系”
- 会新增、删除、重排、重连、改父子关系、改顺序、改拓扑
- 不能只靠通用反射写属性完成
- 需要资产专用 writer

### 2.3 第 3 层：硬禁区

适用于以下内容：

- 导入源数据
- BulkData
- 压缩缓存
- Cook 后派生数据
- 编译产物
- 运行时缓存
- GeneratedClass / 编译后字节码 / VM 字节码
- 原始几何、蒙皮、压缩动画轨道、ShaderMap、GPU 资源、平台派生资源
- 包路径、对象标识、类生成链等高风险底层区

这一层的典型特征是：

- 即使从技术上能写，也不应该让 AI 直接写
- 容易破坏资源一致性、编译结果、导入链或引擎内部缓存
- 应统一拒绝，而不是按资产临时判断

---

## 3. 分层原则

### 3.1 并不是每个资产都必须同时拥有三层

有些资产天然只有：

- 第 1 层 + 第 3 层

例如：

- `Texture2D`
- `TextureRenderTarget2D`
- `MaterialInstance`
- `DataAsset`

这些资产没有复杂拓扑，就不强行设计第 2 层。

### 3.2 “已有字段改值”优先归第 1 层

只要它满足以下条件，就优先归第 1 层：

- 可反射
- 可序列化
- 不改结构关系
- 不碰底层派生数据

### 3.3 “增删改连”优先归第 2 层

只要修改涉及：

- 新增节点
- 删除节点
- 调整节点顺序
- 改父子关系
- 改时间线编排
- 改连接关系
- 改命名元素集合

就应归第 2 层。

### 3.4 “导入源/缓存/编译产物”一律归第 3 层

不做例外白名单。

---

## 4. 资产分层矩阵

本节按“真实导出块、层归属、初始化状态、未初始化原因”来写。  
其中“真实导出块”优先来自 `export_asset_json(..., bridge_full)` 的运行时抽样，其余来自 `UnrealAssistantAssetExporter.cpp` 的真实输出结构。  
其中“初始化状态”以 `inspect_asset`、`FUnrealAssistantAssetPatchDispatcher`、实际 writer 接线情况为准，而不是只看文档声明。  
注：`2026-03-24` 已在源码里补上通用三层路由校验、显式拒绝、按层审计摘要和回滚层校验；要让当前已打开的编辑器 HTTP 服务实际返回这些新字段，需要当前编辑器会话重载或重启插件模块。

## 4.1 Blueprint 家族

### `Blueprint`

- 真实输出块：`metadata`、`defaults`、`variables`、`components`、`graphs`、`editor_state`。`graphs` 里已经包含图、子图、节点、Pin、links、subgraphs 等真实拓扑信息。
- 第 1 层真实内容：`/defaults/<field>`、`/variables/<variable>/default_value`、`/components/<component>/properties/<field>`、`/graphs/.../nodes/<node>/properties/<field>`；本质上是已有类默认值、已有蓝图变量默认值、已有组件模板属性值，以及已有图节点的安全 reflected property。
- 第 2 层真实内容：变量声明集合、组件树/挂接关系、函数图/事件图/宏图/委托图的节点与连线；当前真正活跃的结构 writer 路由是 `/variables/<variable>`、`/components/<component>`、`/components/<component>/attachment` 与 `/graphs/<graph_family>/<graph_name_or_guid>/...`。
- 第 3 层真实内容：`GeneratedClass`、编译后字节码、节点重建缓存、成员引用修复缓存、包和对象身份链。
- 截至 `2026-03-25` 的初始化状态：三层模型 `status=partial`；`can_patch=true`；当前活跃 patch roots 为 `/defaults`、`/variables`、`/components`、`/graphs`；其中第 1 层已真正覆盖 defaults、variables、components 与 existing graph-node reflected properties，第 2 层已经接通 `/variables/<variable>` 的变量声明 add/remove/recreate 路由、`/components/<component>` 与 `/components/<component>/attachment` 的组件 add/remove/attachment 路由，以及 `/graphs/...` 的图结构 writer。真实烟测已覆盖组件新增、改挂接、删除、审计读取与三段回滚链。
- 未初始化项与原因：Blueprint 当前未完成的部分已经不在 Layer 1，而在 Layer 2；变量声明层当前还只覆盖 add/remove/recreate，组件结构层当前也只覆盖 add/remove/attachment，仍未接入变量重命名、更丰富类型声明、接口声明集合以及组件重命名/原位替换这类更复杂结构操作，因此整体模型继续保持 `partial`。

### `AnimBlueprint`

- 真实输出块：`metadata`、`defaults`、`variables`、`animation`、`graphs`、`editor_state`。`animation` 里真实导出的是 `groups` 和 `asset_overrides`，`graphs` 里已经能看到状态机、状态、过渡节点、Pin 和连接顺序。
- 第 1 层真实内容：选定安全默认字段 `preview_mesh`、`preview_animation_blueprint`、`preview_animation_blueprint_application_method`、`preview_animation_blueprint_tag`、`use_multi_threaded_animation_update`、`warn_about_blueprint_usage`、`enable_linked_anim_layer_instance_sharing`；蓝图变量默认值；`/animation/groups/<group>/color` 与 `/animation/asset_overrides/<entry>/animation_asset` 这两类已有条目叶子字段；以及 `/graphs/.../nodes/<node>/properties/<field>` 下已有图节点的安全 reflected property。
- 第 2 层真实内容：`animation.groups`、`animation.asset_overrides`、`AnimGraph`/状态机/State/Transition/Entry 的拓扑结构、节点增删改和连接改线；当前结构 writer 统一覆盖 `/graphs/...`、`/animation/groups/<group>` 与 `/animation/asset_overrides/<entry>` 三类结构路由。
- 第 3 层真实内容：编译后的动画类布局、运行时动画节点缓存、生成类与编译产物。
- 截至 `2026-03-25` 的初始化状态：三层模型 `status=active`；`can_patch=true`；`declared_patch_roots` 与 `supported_patch_roots` 都已对齐到 `/defaults`、`/variables`、`/graphs`、`/animation/groups`、`/animation/asset_overrides`。当前已真实执行的是“安全默认字段 + 变量默认值 + `animation.groups/<group>/color` + `animation.asset_overrides/<entry>/animation_asset` + existing graph-node reflected properties + `/graphs/...` 结构 writer + `/animation/groups/<group>` 结构 writer + `/animation/asset_overrides/<entry>` 结构 writer”。
- 未初始化项与原因：`target_skeleton`、`is_template` 会牵动骨骼兼容性与模板模式切换，当前仍没有放进 Layer 1 安全名单。`animation.groups` 已完成真实烟测闭环：`dry_run -> add -> replace -> remove -> get_audit -> revert_audit` 全链路通过，并确认审计 `active_changed_layers = [layer_2]`。`animation.asset_overrides` 已完成代码接入与 `dry_run` 路由验证，但当前项目内 4 个现有 `AnimBlueprint` 都没有合法的继承型 parent asset override 样本，裸写一个真实 override 不能证明 live 语义正确，因此正式 live 烟测暂时保留，待后续补一个“子 AnimBlueprint 继承父蓝图中资产播放节点”的合法样本后再补测。另一个本轮已修正的错位点是：AnimGraph 节点属性真实 apply 现在会补走编辑器属性变更链，像 `Tag` 这类需要刷新 `AnimBlueprintExtension` 的字段已经完成真实烟测。

### `WidgetBlueprint`

- 真实输出块：`metadata`、`defaults`、`variables`、`widget_tree`、`bindings`、`animations`、`graphs`、`editor_state`。`widget_tree` 已真实包含控件层级、父子关系、每个控件的属性与 slot 布局属性。
- 第 1 层真实内容：`/defaults/palette_category`、`/defaults/can_call_initialized_without_player_context`、`/variables/<variable>/default_value`、`/widget_tree/widgets/<widget>/properties/...`、`/widget_tree/widgets/<widget>/slot/properties/...`；这部分已经能覆盖已选定的安全默认字段、已有控件属性链和已有 slot 布局属性链。
- 第 2 层真实内容：exact `/widget_tree` 控件树增删改、父子关系重排，以及 `/graphs/<graph_family>/<graph_name_or_guid>/...` 蓝图图结构；`bindings` 与 `animations` 继续保留为深度导出只读摘要，不再属于当前正式 patch contract。
- 第 3 层真实内容：生成类模板树内部缓存、绑定编译缓存、底层 Slate 运行态数据。
- 截至 `2026-03-27` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots = /defaults, /variables, /widget_tree, /graphs`，`declared_patch_roots = /defaults, /variables, /widget_tree, /graphs`，`can_patch=true`；Layer 1 writer、exact `/widget_tree` Layer 2 writer、`/graphs/...` Layer 2 graph writer、按层审计摘要、结构回滚与真实烟测已接通。
- 当前 Layer 1 已执行路由：`/defaults/palette_category`、`/defaults/can_call_initialized_without_player_context`、`/variables/<variable>/default_value`、`/widget_tree/widgets/<widget>/properties/...`、`/widget_tree/widgets/<widget>/slot/properties/...`；其中结构体属性按叶子字段写入，例如 `Padding/Left`、`RenderTransformPivot/x` 这类路径已经可以通过反射子字段进入 Layer 1。
- 当前 Layer 2 已执行路由：exact `/widget_tree`、`/graphs/<graph_family>/<graph_name_or_guid>/...`；当前真实烟测已覆盖 `/Game/UnrealAssistantSmoke/WBP_UnrealAssistantSmoke` 上向根 `Overlay` 新增 `Layer2SmokeSpacer` 的 exact `/widget_tree` 完整 `dry_run -> apply_patch -> get_audit -> revert_audit -> export_asset_json` 闭环，以及 `EventGraph` comment 节点新增/回滚闭环。`/widget_tree` 结构 writer 现已兼容导出的 `is_variable` 布尔形态、忽略瞬态 `properties.Slot` 引用，并修正了 preview/live 仅因新建控件默认字段补齐造成的假阳性告警。
- 未初始化项与原因：`bindings` 与 `animations` 当前继续保留为深度导出只读摘要，不进入正式 Layer 2 patch contract，因为它们在当前导出粒度下仍缺少足够 canonical 的 `source_path` / MovieScene 时间线重建与结构级回滚规则。`defaults` 里的 `has_latent_actions`、`has_animations`、`class_requires_native_tick`、`root_widget_name` 属于派生/摘要信息，不进入 Layer 1 writer；exact `/widget_tree` 与 WidgetBlueprint Layer 1 属性路由、`/graphs/...` 路由混发时会被显式拒绝。

### `ControlRigBlueprint`

- 真实输出块：`metadata`、`defaults`、`variables`、`hierarchy`、`modules`、`graphs`、`editor_state`。细分真实内容包括 `runtime_settings`、`compile_settings`、`graph_display_settings`、`hierarchy.elements`、`modules.references / instances / connections`、`graphs.model_graphs`。
- 第 1 层真实内容：`preview_mesh`、`item_type_display_name`、`custom_thumbnail`、`runtime_settings.*`、`compile_settings.*`、`graph_display_settings.*`、已有成员变量 `default_value`、已有 hierarchy element 的 `local_transform`、`global_transform`、`initial_local_transform`、`initial_global_transform`、已有 control 的 `shape_name|shape_visible|shape_color|current_value|initial_value|is_transient_control|group_with_parent_control|restrict_space_switching`，以及已有 curve 的 `curve_value`。
- 第 2 层真实内容：Hierarchy 元素集合、Control/Space/Null 关系、模块引用和连接、RigVM 图结构。
- 第 3 层真实内容：RigVM 编译字节码、执行缓存、运行时 VM 内存布局、ControlRig 生成类产物。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，其中 `Layer 2 status = active`，`supported_patch_roots = /defaults, /variables, /hierarchy/elements, /modules/references`，`declared_patch_roots = /defaults, /variables, /hierarchy/elements, /modules/references`，`can_patch=true`；Layer 1 writer、exact `/hierarchy/elements` writer、exact `/modules/references` writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。
- 当前 Layer 1 已执行路由：`/defaults/preview_mesh`、`/defaults/item_type_display_name`、`/defaults/custom_thumbnail`、`/defaults/runtime_settings/<field>`、`/defaults/compile_settings/<field>`、`/defaults/graph_display_settings/<field>`、`/variables/<variable>/default_value`、`/hierarchy/elements/<element>/local_transform`、`/hierarchy/elements/<element>/global_transform`、`/hierarchy/elements/<element>/initial_local_transform`、`/hierarchy/elements/<element>/initial_global_transform`、`/hierarchy/elements/<element>/control/<field>`、`/hierarchy/elements/<element>/curve_value`。
- 当前 Layer 2 已执行路由：exact `/hierarchy/elements`、exact `/modules/references`。其中 exact `/hierarchy/elements` 已对 `/Game/UnrealAssistantSmoke/CR_UnrealAssistantSmoke` 完成真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环，并验证 hierarchy element 数量 `293 -> 294 -> 293`；exact `/modules/references` 已完成代码接入、preview/build/route activation，但当前项目内 4 个 `/Game` `ControlRigBlueprint` 样本都属于 `IndependentRig`，对该路由执行 live `dry_run` 会被正确拒绝为 `ControlRigBlueprint does not expose a modular rig controller.`，因此继续保留 live 补测。
- 未初始化项与原因：`graphs.model_graphs` 当前仍只作为导出只读摘要保留，不进入正式 Layer 2 patch contract，因为现有导出粒度还不足以支撑安全、可回滚的 RigVM 图拓扑写回；第 3 层中的编译字节码、执行缓存、GeneratedClass 链与运行时 VM 内存布局继续严格硬阻断。当前真实烟测已覆盖 `item_type_display_name`、变量默认值、curve 值、骨骼局部 transform、control `shape_name`、control `current_value` 以及 exact `/hierarchy/elements` 结构替换。

---

## 4.2 动画资产家族

### `AnimMontage`

- 真实输出块：运行时抽样顶层是 `metadata`、`defaults`、`sections`、`notifies`；导出器内部还会写 `blend_in`、`blend_out`。当前没有独立顶层的 `slot_tracks`、`segments`、`sync_markers` 输出块。
- 第 1 层真实内容：`defaults.rate_scale`、`defaults.enable_auto_blend_out`、`defaults.blend_in.blend_time`、`defaults.blend_out.blend_time`。
- 第 2 层真实内容：Section 集合、Section 跳转关系、Section 顺序编排，以及 Notify / NotifyState 等导出只读结构摘要。
- 第 3 层真实内容：压缩动画数据、底层轨道 BulkData、导入源动画数据。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，其中 `Layer 2 status = partial`，`supported_patch_roots` 与 `declared_patch_roots` 都为 `/defaults`、`/sections`，`can_patch=true`；Layer 1 writer、exact `/sections` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/AM_UnrealAssistantSmoke` 的 exact `/sections`：基线 `section_count = 2`，dry-run 稳定规划出 1 条 `layer_2` diff，正式写回后 section 集合变为 `UA_SmokeStartLive / UA_SmokeMiddleLive / UA_SmokeEndLive` 三项，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 未初始化项与原因：exact `/sections` 已进入正式 Layer 2 contract，但 `notifies` 仍保留为导出只读摘要，因为 notify / notify-state 的对象身份与结构级回滚重建还不够 canonical；当前也继续不对外声明 `slot_tracks`、`segments`、`sync_markers` 为正式 patch root，避免和真实导出块再次错位。

### `AnimSequence`

- 真实输出块：`metadata`、`defaults`、`additive`、`root_motion`、`bone_tracks`、`float_curves`、`attributes`、`sync_markers`、`notifies`。
- 第 1 层真实内容：`defaults.rate_scale`、`defaults.interpolation`、`defaults.retarget_source`；`additive.type`、`additive.ref_pose_type`、`additive.ref_frame_index`、`additive.ref_pose_sequence`；`root_motion.enable_root_motion`、`root_motion.root_motion_root_lock`、`root_motion.force_root_lock`、`root_motion.use_normalized_root_motion_scale`。
- 第 2 层真实内容：Notify、NotifyState、Sync Marker、Float Curve Key、Attribute Track 条目、属性条目编排。
- 第 3 层真实内容：原始骨骼轨道、压缩轨道、导入源数据、平台派生动画缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，其中 `Layer 2 status = partial`，`supported_patch_roots = [/defaults, /additive, /root_motion, /notifies]`，`declared_patch_roots = [/defaults, /additive, /root_motion, /notifies, /sync_markers, /curves, /attribute_tracks]`，`can_patch=true`；Layer 1 writer、exact `/notifies` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/AS_UnrealAssistantSmoke` 的 exact `/notifies`：基线 `notify_count = 2`，dry-run 稳定规划出 1 条 `layer_2` diff，正式写回后 notify 集合变为 `UA_SmokeNotifyLiveA / UA_SmokeNotifyLiveB / UA_SmokeNotifyLiveC` 三项，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 未初始化项与原因：exact `/notifies` 已进入正式 Layer 2 contract，但当前只接受带 `track_index` 与 `track_name` 的 named point notify；notify object / notify state payload、`duration`、`sync_markers`、`float_curves`、`attributes` 仍保留为导出只读摘要或 declaration-only，以避免在当前阶段对对象身份、状态持续时长和结构级回滚重建做出不稳定承诺；原始骨骼轨道、压缩轨道、导入源和平台缓存继续归第 3 层硬阻断。

### `BlendSpace`

- 真实输出块：`metadata`、`defaults`、`axis_settings`、`samples`；`axis_settings` 里真实分成 `axis_x` 和 `axis_y`，`samples` 里真实包含 sample value、动画引用和坐标。
- 第 1 层真实内容：`defaults.loop`、`defaults.allow_marker_based_sync`、`defaults.target_weight_interpolation_speed_per_sec`；`axis_settings.axis_x.name|min|max|grid_num|wrap_input`；`axis_settings.axis_y.name|min|max|grid_num|wrap_input`。
- 第 2 层真实内容：Sample 集合、Sample 坐标、动画引用、样本增删改、样本布局关系。
- 第 3 层真实内容：底层三角剖分缓存、派生分析缓存、导入源数据。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，其中 `Layer 2 status = active`，`supported_patch_roots` 与 `declared_patch_roots` 都为 `/defaults`、`/axis_settings`、`/samples`，`can_patch=true`；Layer 1 writer、exact `/samples` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/BS_UnrealAssistantSmoke` 的 exact `/samples`：基线 `sample_count = 3`，dry-run 稳定规划出 1 条 `layer_2` diff，正式写回后 sample 集合变为 4 项，新增 `MF_Unarmed_Walk_Left @ (-180,600)`，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 未初始化项与原因：exact `/samples` 已进入正式 Layer 2 contract，并按完整数组替换执行；当前 contract 只接受稳定的 `animation`、`sample_value` 与 `rate_scale` 三元组，要求 `sample_value` 留在当前 `axis_settings` 边界内且 `sample_value.z = 0`，避免样本结构写回隐式改动 Layer 1 轴范围；导入源数据和底层分析缓存继续归第 3 层硬阻断。

### `Skeleton`

- 真实输出块：`metadata`、`defaults`、`bones`、`virtual_bones`、`sockets`、`animation_notifies`、`compatible_skeletons`。当前顶层没有独立 `slots` 块。
- 第 1 层真实内容：已有 skeleton socket 的 `bone_name`、`force_always_animated`、`relative_transform.location|rotation|scale`。`defaults` 里的 `bone_count`、`socket_count`、`virtual_bone_count`、`animation_notify_count`、`compatible_skeleton_count` 以及 `bones` 数组都只是只读导出摘要，不进入 Layer 1 writer。
- 第 2 层真实内容：Socket 集合、Virtual Bone 集合、Notify 定义集合、Compatible Skeleton 集合。由于真实导出顶层没有 `slots`，本轮彻底移除了伪结构根 `/slots`。
- 第 3 层真实内容：参考骨架原始拓扑、底层骨骼导入源、不可逆骨架重建区。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都已对齐为 `/sockets`、`/virtual_bones`、`/animation_notifies`、`/compatible_skeletons`，`can_patch=true`；Layer 1 writer、exact Layer 2 collection writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/SKEL_UnrealAssistantSmoke` 的 exact `/sockets`、exact `/virtual_bones`、exact `/animation_notifies` 与 exact `/compatible_skeletons`：基线 `socket_count = 1 / virtual_bone_count = 1 / animation_notify_count = 1 / compatible_skeleton_count = 1`，dry-run 稳定规划出 4 条 `layer_2` diff，正式写回后集合分别变为 `SmokeSocketPelvis + SmokeSocketSpine`、`VB SmokeRootPelvis + VB SmokePelvisSpine01`、`UA_SkeletonSmokeNotifyLiveA + UA_SkeletonSmokeNotifyLiveB` 与两条 compatible skeleton 引用，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 当前 Layer 1 已执行路由：`/sockets/<socket>/bone_name`、`/sockets/<socket>/force_always_animated`、`/sockets/<socket>/relative_transform/location`、`/sockets/<socket>/relative_transform/rotation`、`/sockets/<socket>/relative_transform/scale`。
- 当前 contract 约束与保留说明：exact `/sockets`、exact `/virtual_bones`、exact `/animation_notifies` 与 exact `/compatible_skeletons` 当前都按完整数组替换执行，并且必须与 `Layer 1` `/sockets/<socket>/...` 分开发送，混发会被显式拒绝；exact `/compatible_skeletons` 使用导出同形的 Skeleton 对象路径字符串并显式拒绝自引用。由于真实导出顶层没有 `slots`，伪结构根 `/slots` 继续保持移除状态，不再进入本轮 Layer 2 contract。

---

## 4.3 材质与渲染资产家族

### `Material`

- 真实输出块：`metadata`、`defaults`、`usage`、`dependencies`、`parameters`、`graph`、`editor_state`。`graph` 里真实包含 `root_inputs`、`expressions`、`comments`；`parameters` 里包含参数分组和排序信息。
- 第 1 层真实内容：`defaults` 下选定的安全材质属性，例如 `blend_mode`、`material_domain`、`material_decal_response`、`translucency_pass`、`translucency_lighting_mode`、`two_sided`、`is_thin_surface`、`uses_material_attributes`、`cast_dynamic_shadow_as_masked`、`dithered_lod_transition`、`dither_opacity_mask`、`allow_negative_emissive_color`、`has_pixel_animation`、`enable_tessellation`、`enable_displacement_fade`、`num_customized_uvs`、`tangent_space_normal`、`responsive_aa`、`screen_space_reflections`、`contact_shadows`、`disable_depth_test`、`write_only_alpha`、`generate_spherical_particle_normals`、`opacity_mask_clip_value`；`usage` 下的已有 Usage Flags；已有根输入上的常量值；以及已有表达式上的 reflected editable property。
- 第 2 层真实内容：注释块。表达式节点集合、表达式连线、函数调用拓扑与参数节点集合已在本轮回收为导出只读摘要，不再作为正式 Layer 2 patch contract。
- 第 3 层真实内容：ShaderMap、编译后 HLSL/字节码、UniformExpression 缓存、平台派生资源。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`declared_patch_roots` 与 `supported_patch_roots` 都为 `/defaults`、`/usage`、`/graph`，`can_patch=true`；Layer 1 writer、exact `/graph/comments` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke` 的 exact `/graph/comments`：基线 `comment_count = 1`，dry-run 稳定规划出 1 条 `layer_2` diff，正式写回后 comment 集合变为 `UA Material Comment Live A / UA Material Comment Live B` 两项，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 当前 Layer 1 已执行路由：`/defaults/<field>`、`/usage/<flag>`、`/graph/root_inputs/<input>/constant`、`/graph/expressions/<expression>/properties/<field>`。
- 当前 Layer 2 已执行路由：exact `/graph/comments`。当前真实烟测已覆盖 comment 基线重置、dry-run 结构预览、正式写回、按层审计、回滚复原，以及 exact `/graph/comments` 与 `Layer 1` `/defaults/two_sided` 混发时的 `INVALID_REQUEST` 显式拒绝。
- 未初始化项与原因：注释块之外的表达式集合、图连线、函数调用拓扑与参数节点集合仍然涉及对象身份、子类初始化与链接重建安全，因此本轮统一回收为导出只读摘要，不再继续以 declaration-only 路由误导调用侧；exact `/graph/comments` 也必须与 Layer 1 路由分开发送。

### `MaterialFunction`

- 真实输出块：`metadata`、`defaults`、`dependencies`、`parameters`、`interface`、`graph`、`editor_state`。`interface` 里真实分 `inputs` 和 `outputs`，`graph` 里有 `expressions` 和 `comments`。
- 第 1 层真实内容：`defaults` 下的选定安全函数属性，当前已正式接入的真实字段包括 `description`、`user_exposed_caption`、`expose_to_library`、`enable_new_hlsl_generator`、`preview_blend_mode`、`preview_material_domain`、`library_categories`；`interface.inputs[*].properties` 与 `interface.outputs[*].properties` 下已有输入输出节点的 reflected editable property；`graph.expressions[*].properties` 下已有表达式节点的 reflected editable property。这里的“可写”范围是“已有对象改值”，不是增删输入输出或改拓扑。
- 第 2 层真实内容：注释块。参数定义集合、输入定义集合、输出定义集合、函数表达式图结构与函数调用拓扑已在本轮回收为导出只读摘要，不再作为正式 Layer 2 patch contract。
- 第 3 层真实内容：编译缓存、Shader 派生缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`declared_patch_roots` 与 `supported_patch_roots` 都为 `/defaults`、`/interface`、`/graph`，`can_patch=true`；Layer 1 writer、exact `/graph/comments` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke` 的 exact `/graph/comments`：基线 `comment_count = 1`，dry-run 稳定规划出 1 条 `layer_2` diff，正式写回后 comment 集合变为 `UA MaterialFunction Comment Live A / UA MaterialFunction Comment Live B` 两项，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 当前 Layer 1 已执行路由：`/defaults/<field>`、`/interface/inputs/<input>/properties/<field>`、`/interface/outputs/<output>/properties/<field>`、`/graph/expressions/<expression>/properties/<field>`。
- 当前 Layer 2 已执行路由：exact `/graph/comments`。当前真实烟测已覆盖 comment 基线重置、dry-run 结构预览、正式写回、按层审计、回滚复原，以及 exact `/graph/comments` 与 `Layer 1` `/defaults/description` 混发时的 `INVALID_REQUEST` 显式拒绝。
- 未初始化项与原因：注释块之外的参数定义集合、输入输出定义集合、函数表达式图拓扑与函数调用拓扑仍然涉及对象身份、子类初始化与链接重建安全，因此本轮统一回收为导出只读摘要，不再继续以 declaration-only 路由误导调用侧；exact `/graph/comments` 也必须与 Layer 1 路由分开发送。

### `MaterialInstance`

- 真实输出块：`metadata`、`parent`、`defaults`、`base_property_overrides`、`parameter_overrides`、`referenced_textures`。
- 第 1 层真实内容：父材质引用、Base Property Override、Scalar/Vector/Texture 参数覆盖、静态参数覆盖。
- 第 2 层真实内容：默认没有独立结构层；参数覆盖集合被设计为 Layer 1 的安全集合操作，而不是单独一套 Layer 2 writer。
- 第 3 层真实内容：编译后的 shader 变体、静态排列缓存、平台派生渲染资源。
- 截至 `2026-03-24` 的初始化状态：三层模型已明确标注“无独立 Layer 2”，整体仍是 `declared_only`，`can_patch=false`。
- 未初始化项与原因：这个资产的难点不在结构 writer，而在做一个安全、可审计、可回滚的参数覆盖 writer；目前模型已定义清楚，但实现还没接上。

### `MaterialParameterCollection`

- 真实输出块：`metadata`、`defaults`、`parameters`、`editor_state`。
- 第 1 层真实内容：已有 scalar 参数默认值与已有 vector 参数默认值，具体可执行路由是 `/parameters/scalar/<parameter>/default_value` 与 `/parameters/vector/<parameter>/default_value`。`defaults` 里的 `state_id`、`total_parameter_count`、`total_vector_storage`、`has_valid_uniform_buffer_struct` 都是导出摘要，不进入 Layer 1 writer。
- 第 2 层真实内容：参数定义集合增删改、重命名、顺序调整、命名结构。
- 第 3 层真实内容：运行时实例缓冲、编译后参数布局缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都是 `/parameters`，`can_patch=true`；Layer 1 writer、exact `/parameters` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/MPC_UnrealAssistantSmoke` 的 exact `/parameters`：`dry_run` 稳定规划 1 条 `layer_2` diff，正式写回与 `get_audit(include_snapshots=true)`、`revert_audit` 均闭环，且 exact `/parameters` 与 Layer 1 `/parameters/scalar|vector/<parameter>/default_value` 混发会被显式拒绝。
- 未初始化项与原因：exact `/parameters` 已进入正式 Layer 2 contract，并按完整 `scalar + vector` 参数定义数组替换执行；当前 contract 要求条目具备稳定 `name` 与 `default_value`，`id` 可沿用导出值或由 writer 自动补全，并显式拒绝重复 `name` / `id`。preview/live 对比已改为结构语义比对，避免仅因浮点表示与派生索引字段差异造成误告警。

### `Texture2D`

- 真实输出块：`metadata`、`defaults`、`compression`、`sampling`。
- 第 1 层真实内容：`sRGB`、压缩设置、LOD Group、Filter、Address、调节参数等纯编辑器配置。
- 第 2 层真实内容：无独立结构层。
- 第 3 层真实内容：Source Art、像素 BulkData、Mip 数据、平台派生纹理资源。
- 截至 `2026-03-24` 的初始化状态：三层模型已明确标记为“Layer 1 only + Layer 3”；状态仍是 `declared_only`，`can_patch=false`。
- 未初始化项与原因：写入本身并不复杂，但必须严格把 Source Art / PlatformData 完全挡在 Layer 3 之外，所以当前还没有开放。

### `TextureRenderTarget2D`

- 真实输出块：`metadata`、`defaults`、`sampling`、`editor_state`；`defaults` 里真实包含 `clear_color` 等运行前配置。
- 第 1 层真实内容：`/defaults/size_x`、`/defaults/size_y`、`/defaults/clear_color`、`/defaults/render_target_format`、`/defaults/target_gamma`、`/defaults/supports_uav`、`/defaults/gpu_shared`、`/defaults/auto_generate_mips`；`/sampling/address_x`、`/sampling/address_y`、`/sampling/mips_sampler_filter`、`/sampling/mips_address_u`、`/sampling/mips_address_v`。
- 第 2 层真实内容：无独立结构层。
- 第 3 层真实内容：Render Target 实时内容、GPU 资源、瞬态渲染结果。
- 截至 `2026-03-24` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 为 `/defaults`、`/sampling`，`can_patch=true`；Layer 1 writer、按层审计摘要、回滚 inverse patch 已接通，真实烟测已覆盖 size、clear color、target gamma、auto mip generation 与 sampling 路由。
- 未初始化项与原因：`TextureRenderTarget2D` 天然没有独立 Layer 2；`pixel_format`、`num_mips`、`display_gamma`、`sample_count`、`force_linear_gamma`、`needs_two_copies` 继续作为只读导出摘要保留在 Layer 1 快照中；实时渲染内容、GPU 资源和瞬态结果继续严格归第 3 层硬阻断。

---

## 4.4 网格、世界与物理资产家族

### `StaticMesh`

- 真实输出块：`metadata`、`defaults`、`bounds`、`lods`、`material_slots`、`sockets`、`collision`。
- 第 1 层真实内容：既有 lightmap 默认值、既有材质槽材质引用、既有 socket 的 tag/transform 属性、既有 BodySetup 上的碰撞配置。
- 第 2 层真实内容：Socket 集合、Section 材质映射集合、简单碰撞体集合。
- 第 3 层真实内容：原始几何、LOD 顶点数据、RenderData、Nanite 数据、复杂碰撞派生数据、导入源数据。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都已对齐为 `/defaults`、`/material_slots`、`/sockets`、`/collision`，`can_patch=true`；Layer 1 writer、exact Layer 2 structure writer、按层审计摘要、结构回滚与真实烟测都已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/SM_UnrealAssistantSmoke` 的 exact `/sockets`、exact `/material_slots` 与 exact `/collision`：基线 `material_slot_count = 2 / socket_count = 2 / sphere_count = 1 / box_count = 1 / capsule_count = 1 / convex_count = 1`，正式写回后集合稳定变为 `SmokeSocketAlt + SmokeSocketBase + SmokeSocketLive`、`SmokeSlotB -> SmokeSlotA` 且 `LOD0 Section0` 归属 `SmokeSlotB`，并把 `double_sided_geometry` 与四类 simple collision 参数同步改写；`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 当前 Layer 1 已执行路由：`/defaults/light_map_resolution`、`/defaults/light_map_coordinate_index`、`/material_slots/<slot>/material`、`/sockets/<socket>/tag`、`/sockets/<socket>/relative_transform/location`、`/sockets/<socket>/relative_transform/rotation`、`/sockets/<socket>/relative_transform/scale`、`/collision/simple_physical_material`、`/collision/double_sided_geometry`。
- 当前 Layer 2 已执行路由：exact `/sockets`、exact `/material_slots`、exact `/collision`；三条结构根都按完整导出块替换执行，其中 exact `/sockets` 会按名字 canonicalize，exact `/material_slots` 保留 slot 顺序并要求 render section 覆盖唯一完整，exact `/collision` 只覆盖稳定 simple collision 集合与共享 BodySetup flags，且这些 exact Layer 2 根必须与 Layer 1 `/defaults`、`/material_slots/<slot>/material`、`/sockets/<socket>/...`、`/collision/...` 分开发送。

### `SkeletalMesh`

- 真实输出块：`metadata`、`defaults`、`bounds`、`lods`、`material_slots`、`sockets`、`morph_targets`。
- 第 1 层真实内容：已有 Bounds 扩展与物理资源引用，已有 LOD 的 `screen_size`，已有 material slot 的材质引用，已有 mesh-owned socket 的 `bone_name`、`force_always_animated` 与 `relative_transform.location|rotation|scale`。`defaults` 里的 `lod_count`、`material_slot_count`、`socket_count`、`bone_count`、`morph_target_count`、`nanite_enabled` 都是只读导出摘要，不进入 Layer 1 writer。
- 第 2 层真实内容：Mesh Socket 集合、material slot 集合与其结构重排；当前 formal contract 已收口为 exact `/sockets` 与 exact `/material_slots` 两条结构根。
- 第 3 层真实内容：网格几何、蒙皮权重、渲染数据、服装 BulkData、导入源模型。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都已对齐为 `/bounds`、`/lods`、`/material_slots`、`/sockets`，`can_patch=true`；Layer 1 writer、exact Layer 2 structure writer、按层审计摘要、结构回滚与真实烟测都已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/SKM_UnrealAssistantSmoke` 的 exact `/sockets` 与 exact `/material_slots`：基线 `material_slot_count = 2 / socket_count = 2 / 3 x LOD * 2 section`，正式写回后集合稳定变为 `SmokeSocketAlt + SmokeSocketBase + SmokeSocketLive`、`SmokeSlotB -> SmokeSlotA` 且全部 section 归属 `SmokeSlotB`，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环；同时已修正 preview snapshot 未同步刷新 `defaults.socket_count|material_slot_count` 导致的 preview/live 假阳性告警。
- 当前 Layer 1 已执行路由：`/bounds/positive_extension`、`/bounds/negative_extension`、`/bounds/physics_asset`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/bone_name`、`/sockets/<socket>/force_always_animated`、`/sockets/<socket>/relative_transform/location|rotation|scale`。
- 当前 Layer 2 已执行路由：exact `/sockets`、exact `/material_slots`；两条结构根都按完整导出块替换执行，其中 exact `/sockets` 只允许 mesh-owned socket 并按名字 canonicalize，exact `/material_slots` 保留 slot 顺序并要求 render section 覆盖唯一完整，且两条 exact Layer 2 路由都必须与 Layer 1 `/bounds`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/...` 分开发送。
- 当前仍保留的限制：导出仍会展示 `Skeleton` 继承而来的 active sockets，但 exact `/sockets` 只允许修改 mesh-owned sockets；继承 socket 会被显式拒绝并要求转到 `Skeleton` 资产处理。

### `World`

- 真实输出块：`metadata`、`defaults`、`world_settings`、`streaming_levels`；`streaming_levels` 当前真实包含 level reference 和 transform。
- 第 1 层真实内容：`WorldSettings`、GameMode 引用、重力、`WorldToMeters`、已有 Streaming Level 的普通配置字段。
- 第 2 层真实内容：Streaming Level 集合、顺序、加载关系；如果后续扩展 Actor 放置/重排，也应归第 2 层。
- 第 3 层真实内容：地图包底层序列化数据、BSP/Model 数据、World Partition 派生数据、构建缓存。
- 截至 `2026-03-27` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 已对齐为 `/world_settings`、`/streaming_levels`，`can_patch=true`；Layer 1 writer、exact `/streaming_levels` 的 Layer 2 structure writer、按层审计摘要与结构级回滚都已接通，真实烟测已覆盖 exact `/streaming_levels` 的完整数组替换与 Layer 1 混发拒绝。
- 当前 Layer 1 已执行路由：`/world_settings/world_to_meters`、`/world_settings/enable_world_bounds_checks`、`/world_settings/kill_z`、`/world_settings/global_gravity_set`、`/world_settings/world_gravity_z`、`/world_settings/default_game_mode`、`/streaming_levels/<level>/properties/should_be_loaded`、`/streaming_levels/<level>/properties/should_be_visible`、`/streaming_levels/<level>/properties/should_be_visible_in_editor`、`/streaming_levels/<level>/properties/level_transform`。
- 当前 Layer 2 已执行路由：exact `/streaming_levels`。该路由按完整 `streaming_levels` 数组替换执行，会按 `package_name` canonicalize，并在引用现有 World 资产时物化新增 `ULevelStreamingDynamic`；exact `/streaming_levels` 必须与 Layer 1 `/world_settings/...`、`/streaming_levels/<level>/properties/...` 分开发送。
- 未初始化项与原因：Actor 放置/重排、World Partition 深层结构、地图包底层序列化数据、BSP/Model 数据与构建缓存继续严格留在 Layer 2 之外或 Layer 3 硬阻断区；`defaults` 中的 `level_count`、`streaming_level_count`、`current_level` 继续作为导出摘要自动更新，不开放独立写入。

### `PhysicsAsset`

- 真实输出块：`metadata`、`defaults`、`bodies`、`constraints`。当前没有独立 `profiles` 顶层块。
- 第 1 层真实内容：已有 body 的 `consider_for_bounds`、`double_sided_geometry`、`simple_physical_material`，以及已有 constraint 的 `disable_collision`、`linear_x_motion`、`linear_y_motion`、`linear_z_motion`、`angular_swing1_motion`、`angular_swing2_motion`、`angular_twist_motion`。`defaults` 里的 `body_count`、`constraint_count` 和 body 上的 primitive 计数字段都只是只读导出摘要，不进入 Layer 1 writer。
- 第 2 层真实内容：Body 集合、Constraint 集合及其结构调整；由于当前没有独立 `profiles` 导出块，本轮不再保留伪结构根 `/profiles`，后续等 profile 真实导出后再纳入结构层。
- 第 3 层真实内容：底层物理派生缓存、导入源碰撞重建区、运行时求解缓存。
- 截至 `2026-03-27` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都已对齐为 `/bodies`、`/constraints`，`can_patch=true`；Layer 1 writer、Layer 2 structure writer、按层审计摘要与结构级回滚都已接通，真实烟测已覆盖 exact `/bodies`、exact `/constraints` 的完整数组替换，以及与 Layer 1 路由的混发拒绝。
- 当前 Layer 1 已执行路由：`/bodies/<body>/consider_for_bounds`、`/bodies/<body>/double_sided_geometry`、`/bodies/<body>/simple_physical_material`、`/constraints/<constraint>/disable_collision`、`/constraints/<constraint>/linear_x_motion`、`/constraints/<constraint>/linear_y_motion`、`/constraints/<constraint>/linear_z_motion`、`/constraints/<constraint>/angular_swing1_motion`、`/constraints/<constraint>/angular_swing2_motion`、`/constraints/<constraint>/angular_twist_motion`。
- 当前 Layer 2 已执行路由：exact `/bodies`、exact `/constraints`。exact `/bodies` 会按 body 名 canonicalize，要求复用已物化 body setup 并保持导出的 primitive 计数不变；exact `/constraints` 会按 `name + child_bone + parent_bone` canonicalize，要求复用已物化 constraint template，且最终 constraint 集合只能引用最终 `/bodies` 集合中仍保留的 body。
- 当前未纳入项与原因：由于当前没有独立 `profiles` 导出块，本轮仍不保留伪结构根 `/profiles`；后续只有在 profile 真实导出建立后，才再进入 Layer 2 与对应审计/回滚链。

---

## 4.5 AI、输入与数据资产家族

### `BehaviorTree`

- 真实输出块：`metadata`、`defaults`、`blackboard`、`root_decorators`、`root_decorator_logic`、`tree`、`editor_state`。`tree` 里已经有 root node 和子树结构，能看出节点连接关系。
- 第 1 层真实内容：已有 Task / Decorator / Service 的参数值、黑板引用、普通节点属性。
- 第 2 层真实内容：树拓扑、Child 顺序、Composite 结构、Decorator / Service 挂接关系、Decorator Logic。
- 第 3 层真实内容：实例内存布局、运行时缓存、编辑器瞬态图状态。
- 截至 `2026-03-25` 的初始化状态：三层模型已进入 `active`，`can_patch=true`；Layer 1 已保持 `/blackboard/asset_path`、`/tree/root_node/.../properties/<field>`、`/root_decorators/<decorator>/properties/<field>` 可执行；Layer 2 已接通 `/root_decorators`、`/root_decorator_logic`、`/tree` 三条结构根路由，并补齐按层审计摘要、结构快照和 `revert_audit` 回滚闭环。
- 本轮真实烟测结果：对 `/Game/UnrealAssistantSmoke/BT_UnrealAssistantSmokeNode` 完成了 `dry_run -> apply_patch -> export_asset_json -> get_audit(include_snapshots=true) -> revert_audit -> export_asset_json` 全链路验证。真实写入时把 root decorator 从 1 个扩到 2 个、root decorator logic 从 0 扩到 3 条、root sequence child 从 1 个扩到 2 个，并确认 `preview_diff` 与审计 diff 的三条路径都稳定标记为 `layer_2`；回滚后再次导出恢复到基线 `1 decorator / 0 logic / 1 child`。
- 仍保留的限制：`BehaviorTree` 资产如果带有编辑器 `BTGraph`，本轮 writer 会在写回后同步按资产结构重建 graph 节点；当前项目烟测样本是 `has_graph=false` 的后端 smoke 资产，因此图重建这一路径已接入但还缺一个“带真实 BTGraph 的项目内资产”补充 live 样本。

### `BlackboardData`

- 真实输出块：`metadata`、`parent`、`defaults`、`keys`、`parent_keys`、`editor_state`。
- 第 1 层真实内容：已有 Key 的默认值、类型参数、同步标记、普通元数据。
- 第 2 层真实内容：Key 集合增删改、重命名、父表继承关系、同步 Key 结构。
- 第 3 层真实内容：运行时 Key 索引缓存、解析后的黑板布局。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，其中 Layer 1 为 `active`、Layer 2 为 `partial`、Layer 3 为 `blocked`，`can_patch=true`；`supported_patch_roots = [/keys]`，`declared_patch_roots = [/parent, /keys]`。Layer 1 writer、exact `/keys` Layer 2 writer、按层审计摘要、结构快照回滚与真实烟测已接通。
- 本轮真实烟测结果：对 `/Game/UnrealAssistantSmoke/BB_UnrealAssistantSmoke` 完成了 exact `/keys` 的 `inspect_asset -> export_asset_json -> apply_patch(dry_run=true) -> apply_patch -> get_audit(include_snapshots=true) -> revert_audit -> export_asset_json` 闭环。正式写回后 key 名从 `TargetActor_L2Live` 变为 `TargetActor_L2Live_Smoke`，`get_audit` 显示 `active_changed_layers = [layer_2]`、`changed_paths = [/keys]`；回滚后再次导出恢复基线。
- 未初始化项与原因：`/parent/asset_path` 当前仍保持 declaration-only，因为父表继承切换需要额外的循环引用与冲突校验策略；exact `/keys` 已进入正式 Layer 2 contract，但必须与 Layer 1 `/keys/<key>/...` 路由分开发送，混发会被显式拒绝。

### `StateTree`

- 真实输出块：`metadata`、`defaults`、`schema`、`parameters`、`context_data`、`external_data`、`evaluators`、`global_tasks`、`bindings`、`states`、`runtime_summary`、`editor_state`。
- 第 1 层真实内容：根参数包 `parameters.properties[*].value`；已有 `evaluators[*].node/<field>`、`evaluators[*].instance/<field>`、`global_tasks[*].node/<field>`、`global_tasks[*].instance/<field>`；已有状态直接设置如 `description`、`selection_behavior`、`tasks_completion`、`enabled`、`weight`、`has_custom_tick_rate`、`custom_tick_rate`、`check_prerequisites_when_activating_child_directly`、`has_required_event_to_enter`；已有状态参数包 `states/.../parameters/bag/properties/<parameter>/value`；已有 `enter_conditions`、`tasks`、`considerations`、`single_task` 的 `node/<field>` 与 `instance/<field>`；已有 transition 直接设置如 `trigger`、`priority`、`transition_enabled`、`delay_enabled`、`delay_duration`、`delay_random_variance`；已有 transition conditions 的 `node/<field>` 与 `instance/<field>`。
- 第 2 层真实内容：State 层级、Transition、Task/Evaluator/Condition 集合、Property Binding 集合、子树结构。
- 第 3 层真实内容：编译后状态表、节点表、哈希缓存、运行时布局。
- 截至 `2026-03-26` 的初始化状态：三层模型整体 `status=active`，其中 Layer 1 为 `active`、Layer 2 为 `partial`、Layer 3 为 `blocked`，`can_patch=true`；`supported_patch_roots` 已稳定对齐到 `/parameters`、`/evaluators`、`/global_tasks`、`/bindings`、`/states`，StateTree 根 `parameters.id` 导出已补齐，Layer 1 writer、审计快照、回滚 inverse patch 和 compile-after-apply 已全部接通；Layer 2 已正式接通 exact `/evaluators`、exact `/global_tasks`、exact `/bindings`、exact `/states`，其中 `/global_tasks`、`/bindings` 与 `/states` 都已完成项目内真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环，`/states` 的正式 live 写回还额外通过了真实编译校验。
- 未初始化项与原因：`context_data`、`external_data` 以及更深层的 state hierarchy / transition / task-evaluator-condition 集合增删改仍有部分 Layer 2 declaration-only 区域，因为这些都涉及结构安全与链接一致性。项目当前两个 StateTree 样本的 `evaluators` 都为空，因此 exact `/evaluators` 目前只记录“代码接入 + 路由激活”，真实 live 烟测保留到拿到合法 evaluator 样本后补测。为了完成 exact `/states` 的真实 live 烟测，本轮还修正了共享的 `UnrealAssistantPatchLayering.cpp` 里 `...` 通配符匹配逻辑，避免 exact `/states` 被 `/states/...` 的 Layer 1 模式误判；修复后，`/states` 的 `dry_run`、审计 diff 与回滚摘要都稳定归属 `layer_2`。`runtime_summary`、compiled tables、hash caches 继续完全归第 3 层硬阻断。

### `InputAction`

- 真实输出块：`metadata`、`defaults`、`player_mappable_settings`、`triggers`、`modifiers`、`runtime_summary`、`editor_state`。
- 第 1 层真实内容：描述、值类型、玩家映射设置、已有 trigger/modifier 的普通参数值。
- 第 2 层真实内容：Trigger 集合、Modifier 集合、顺序调整。
- 第 3 层真实内容：运行时输入解析缓存、临时映射状态。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，其中 Layer 1 为 `active`、Layer 2 为 `active`、Layer 3 为 `blocked`，`can_patch=true`；`supported_patch_roots` 与 `declared_patch_roots` 都为 `/defaults`、`/player_mappable_settings`、`/triggers`、`/modifiers`。Layer 1 writer、exact `/triggers` 与 exact `/modifiers` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。
- 本轮真实烟测结果：对 `/Game/Variant_Combat/Input/Actions/IA_ChargedAttack` 完成了 exact `/triggers` 的 `inspect_asset -> export_asset_json -> apply_patch(dry_run=true) -> apply_patch -> get_audit(include_snapshots=true) -> revert_audit -> export_asset_json` 闭环；对 `/Game/Variant_SideScrolling/Input/Actions/IA_Drop` 完成了 exact `/modifiers` 的同链路闭环。正式写回后，`IA_ChargedAttack` 的 trigger 顺序从 `Pressed -> Released` 变为 `Released -> Pressed`，阈值变为 `0.6 / 0.35`；`IA_Drop` 的 dead zone 阈值变为 `Lower=0.15 / Upper=0.95`。`get_audit` 的 `active_changed_layers` 都稳定为 `[layer_2]`，`changed_paths` 分别为 `[/triggers]` 与 `[/modifiers]`，回滚后再次导出恢复基线。
- 未初始化项与原因：exact `/triggers` 与 exact `/modifiers` 已进入正式 Layer 2 contract，当前按完整数组替换执行；每个条目必须提供稳定 `object_class`，`properties` 接受导出同形的 `name/value` 数组或对象映射。为避免后续返工，这两条 exact 结构根不能与 Layer 1 `/defaults/*`、`/player_mappable_settings/<field>`、`/triggers/<trigger>/properties/<field>`、`/modifiers/<modifier>/properties/<field>` 在同一次 `apply_patch` 中混发。

### `InputMappingContext`

- 真实输出块：`metadata`、`defaults`、`input_mode_filter`、`mappings`、`runtime_summary`、`editor_state`。`input_mode_filter` 里真实包含 options、query override、resolved query。
- 第 1 层真实内容：描述、过滤配置、已有 Mapping 的普通属性。
- 第 2 层真实内容：Mapping 集合增删改、按键映射关系、顺序结构。
- 第 3 层真实内容：运行时解析后的映射缓存、平台输入派生数据。
- 截至 `2026-03-26` 的初始化状态：三层模型 `active`，`supported_patch_roots` 与 `declared_patch_roots` 均为 `/defaults`、`/input_mode_filter`、`/mappings`，`can_patch=true`。
- 未初始化项与原因：`Layer 1` 已覆盖 `context_description`、`registration_tracking_mode`、`input_mode_filter/options` 与 existing mapping property routes；`Layer 2` 已将 exact `/mappings` 正式收口为完整数组替换写入，并完成真实烟测闭环。为避免后续返工，exact `/mappings` 当前必须与 Layer 1 `/defaults`、`/input_mode_filter/options`、`/mappings/<mapping>/...` 分开发送；`query_override` 继续保持 declaration-only；`runtime_summary` 必须严格禁写。

### `PrimaryDataAsset`

- 真实输出块：`metadata`、`defaults`、`class_hierarchy`、`primary_asset`、`properties`、`editor_state`。
- 第 1 层真实内容：默认值、`primary_asset.id`、所有可编辑反射属性、普通结构体、资源引用、安全集合。
- 第 2 层真实内容：默认无独立结构层；只有具体子类内部显式存在命名集合时，才有机会扩成轻量 Layer 2。
- 第 3 层真实内容：Instanced Subobject 图、未知自定义 BulkData、包/类身份底层区。
- 截至 `2026-03-24` 的初始化状态：三层模型已明确它默认没有独立 Layer 2，但仍然是 `declared_only`，`can_patch=false`。
- 未初始化项与原因：通用 DataAsset 的问题不是“无法读”，而是“很难一次性给所有子类设计通用安全写规则”；目前模型已定，但 writer 还没泛化。

### `DataAsset`

- 真实输出块：`metadata`、`defaults`、`class_hierarchy`、`properties`、`editor_state`。
- 第 1 层真实内容：所有可编辑反射属性、普通结构体、资源引用、安全数组/映射/集合。
- 第 2 层真实内容：默认无独立结构层，除非具体资产类内部显式定义命名集合。
- 第 3 层真实内容：Instanced Subobject 图、未知自定义 BulkData、包/类身份底层区。
- 截至 `2026-03-24` 的初始化状态：同样是“模型已初始化、writer 未初始化”；`can_patch=false`。
- 未初始化项与原因：需要一个足够安全的通用属性 writer，同时又不能误写 Instanced Subobject 深层结构。

### `CurveFloat`

- 真实输出块：`metadata`、`defaults`、`keys`、`editor_state`。
- 第 1 层真实内容：`/defaults/is_event_curve`、`/defaults/default_value`、`/defaults/pre_infinity_extrap`、`/defaults/post_infinity_extrap`。
- 第 2 层真实内容：Key 集合、时间/数值/切线/权重结构。
- 第 3 层真实内容：Cook 后查表缓存、派生曲线缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都为 `/defaults`、`/keys`，`can_patch=true`；Layer 1 writer、exact `/keys` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/CF_UnrealAssistantSmoke` 的 exact `/keys`：基线 `key_count = 3`，dry-run 稳定规划出 1 条 `layer_2` diff，正式写回后 key 集合变为 4 项，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 未初始化项与原因：exact `/keys` 已进入正式 Layer 2 contract，但当前只接受完整 key 数组替换：每项都必须提供 `time`、`value`、`interp_mode`、`tangent_mode`、`tangent_weight_mode`、`arrive_tangent`、`arrive_tangent_weight`、`leave_tangent`、`leave_tangent_weight`；duplicate time 会被显式拒绝，且 exact `/keys` 不能与 Layer 1 `/defaults/*` 在同一次 `apply_patch` 中混发。`key_count`、`has_any_data`、`is_constant`、`has_default_value`、`time_range`、`value_range` 继续作为导出摘要保留，由 preview/live 自动更新，而不是作为独立可写路由暴露。

### `CurveLinearColor`

- 真实输出块：`metadata`、`defaults`、`adjustments`、`curves`、`editor_state`。`curves` 里真实按 `r/g/b/a` 四条曲线展开。
- 第 1 层真实内容：`adjust_hue`、`adjust_saturation`、`adjust_brightness`、`adjust_brightness_curve`、`adjust_vibrance`、`adjust_min_alpha`、`adjust_max_alpha`。`defaults` 里的 `channel_count`、`total_key_count`、`has_any_data`、`has_alpha_keys`、`time_range`、`key_counts` 都是导出摘要，不进入 Layer 1 writer。
- 第 2 层真实内容：RGBA 四条曲线的 Key 集合。
- 第 3 层真实内容：Cook 后查表缓存、派生曲线缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都是 `/adjustments`、`/curves/r`、`/curves/g`、`/curves/b`、`/curves/a`，`can_patch=true`；Layer 1 writer、exact `/curves/*` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/CLC_UnrealAssistantSmoke` 的 exact `/curves/r` 与 exact `/curves/a`：dry-run 稳定规划出 2 条 `layer_2` diff，正式写回后 `get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 未初始化项与原因：exact `/curves/r|g|b|a` 已进入正式 Layer 2 contract，但当前按“完整 key 数组替换”执行，并要求每个 key 提供 `time`、`value`、`interp_mode`、`tangent_mode`、`tangent_weight_mode`、`arrive_tangent`、`arrive_tangent_weight`、`leave_tangent`、`leave_tangent_weight`；为兼容审计回放，也接受“含 keys 的完整 channel 对象”作为同义输入。duplicate time 会被显式拒绝，且 exact `/curves/*` 不能与 Layer 1 `/adjustments/*` 在同一次 `apply_patch` 中混发。`defaults` 继续作为导出摘要由 preview/live 自动更新，而不是独立可写路由。

---

## 4.6 演出与特效资产家族

### `LevelSequence`

- 真实输出块：`metadata`、`defaults`、`bindings`、`tracks`、`folders`、`marked_frames`、`editor_state`。导出器里 `bindings` 真实细分为 `spawnables`、`possessables`、`object_bindings`，`tracks` 真实细分 `master_tracks`。
- 第 1 层真实内容：`/defaults/playback/playback_range/lower/value`、`/defaults/playback/playback_range/upper/value`、`/defaults/playback/view_range/lower/value`、`/defaults/playback/view_range/upper/value`、`/defaults/playback/working_range/lower/value`、`/defaults/playback/working_range/upper/value`、`/defaults/playback/tick_resolution/numerator`、`/defaults/playback/tick_resolution/denominator`、`/defaults/playback/display_rate/numerator`、`/defaults/playback/display_rate/denominator`、`/defaults/playback/evaluation_type`、`/defaults/playback/clock_source`、`/defaults/playback/playback_range_locked`。这些都属于已存在 Playback 默认块里的稳定属性，不涉及 Binding/Track/Section 拓扑。
- 第 2 层真实内容：`bindings`（`spawnables`、`possessables`、`object_bindings`）、`tracks`（含 master track、section、channel、key）、`folders`、`marked_frames`，以及事件轨结构。
- 第 3 层真实内容：编译后 Evaluation Field、运行时 Spawn/Binding 缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型 `active`；`supported_patch_roots = [/defaults, /folders, /marked_frames]`，`declared_patch_roots = [/defaults, /folders, /marked_frames]`，`can_patch=true`；Layer 1 writer、exact `/folders` writer、exact `/marked_frames` writer、layer_summary、审计快照与回滚链路已接通。
- 当前 Layer 1 已执行路由：`/defaults/playback/playback_range/lower/value`、`/defaults/playback/playback_range/upper/value`、`/defaults/playback/view_range/lower/value`、`/defaults/playback/view_range/upper/value`、`/defaults/playback/working_range/lower/value`、`/defaults/playback/working_range/upper/value`、`/defaults/playback/tick_resolution/numerator`、`/defaults/playback/tick_resolution/denominator`、`/defaults/playback/display_rate/numerator`、`/defaults/playback/display_rate/denominator`、`/defaults/playback/evaluation_type`、`/defaults/playback/clock_source`、`/defaults/playback/playback_range_locked`。
- 当前 Layer 2 已执行路由：exact `/folders`、exact `/marked_frames`。其中 `/Game/UnrealAssistantSmoke/LS_UnrealAssistantSmoke` 已完成真实 `dry_run -> apply_patch -> get_audit -> revert_audit` 闭环：`dry_run` 稳定规划出两条 `layer_2` diff，正式写回后 `folder_count 0 -> 1 -> 0`、`marked_frame_count 0 -> 1 -> 0`，审计 diff 的两条路径都稳定为 `/folders` 与 `/marked_frames`。
- 未初始化项与原因：`bindings` 与 `tracks` 当前已回收为导出只读摘要，不进入正式 Layer 2 patch contract，因为它们虽然已经可以深度导出，但对象身份、Track/Section 通用重建与回滚规则还不够 canonical；导演蓝图引用、Track/Section 普通属性等旧声明项本轮也未继续保留在 Layer 1。

### `NiagaraSystem`

- 真实输出块：`metadata`、`defaults`、`fixed_bounds`、`emitters`、`user_parameters`。
- 第 1 层真实内容：系统级参数、Warmup、Fixed Bounds、随机种子、已有发射器实例参数、已有用户参数默认值。
- 第 2 层真实内容：Emitter Handle 集合、系统级绑定结构、系统层脚本与结构关系，以及 exact `/user_parameters` 这类 exposed-parameter 结构块。
- 第 3 层真实内容：编译后 VM 字节码、Shader 缓存、运行时快速迭代缓存。
- 截至 `2026-03-27` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots = /defaults, /fixed_bounds, /emitters, /user_parameters`，`declared_patch_roots = /defaults, /fixed_bounds, /emitters, /user_parameters`，`can_patch=true`；Layer 1 writer、exact `/emitters` 与 exact `/user_parameters` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测均已接通。
- 当前收口说明：exact `/emitters` 与 exact `/user_parameters` 都已进入正式 Layer 2 contract。其中 `/emitters` 按完整数组替换执行，新增条目当前要求复用导出的 `instance_object` 或 `source_emitter` 之一并提供稳定 `version`；匹配到现有 handle 的条目会尽量保留原 handle id，但 add/remove 混合替换仍可能生成新的 handle id 与 unique instance name。`/user_parameters` 仍只接受稳定的 pin-default-capable 已导出类型，unsupported 类型只能保持导出值逐字节不变或被移除，rename-like 调整统一视为 remove+add，且暂不承诺保留既有引用。此前声明中的 `/system_bindings` 已移除，避免继续与真实导出块错位。

### `NiagaraEmitter`

- 真实输出块：`metadata`、`defaults`、`fixed_bounds`、`versioning`、`scripts`、`dependencies`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings`、`editor_state`。
- 第 1 层真实内容：发射器稳定默认参数与 fixed bounds 数值块，当前可执行路由是 `/defaults/local_space`、`/defaults/determinism`、`/defaults/random_seed`、`/defaults/calculate_bounds_mode`、`/defaults/requires_persistent_ids`、`/defaults/allocation_mode`、`/defaults/pre_allocation_count`、`/fixed_bounds/box/min/*`、`/fixed_bounds/box/max/*`；`metadata`、`versioning` 与 `editor_state` 继续作为只读摘要导出，不进入本轮 Layer 1 writer。
- 第 2 层真实内容：依赖顺序提示、脚本集合、Renderer 集合、Event Handler 集合、Simulation Stage 集合，以及它们之间的拓扑关系与版本结构。
- 第 3 层真实内容：编译后 VM 字节码、脚本缓存、Shader 派生缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots = /defaults, /fixed_bounds, /dependencies`，`declared_patch_roots = /defaults, /fixed_bounds, /dependencies`，`can_patch=true`；Layer 1 writer、exact `/dependencies` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。
- 未初始化项与原因：exact `/dependencies` 已进入正式 Layer 2 contract，并完成 live 闭环；`scripts`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings` 与 `versioning` 本轮统一收口为导出只读摘要，因为这些修改都仍然依赖脚本对象身份、Renderer/Stage 子类工厂、类专属默认值和结构级回滚重建，继续保留为 formal patch root 会带来后续返工风险。

### `NiagaraParameterCollection`

- 真实输出块：`metadata`、`defaults`、`parameters`、`default_instance`、`editor_state`。导出器内部还能看到 `overridden_parameters`。
- 第 1 层真实内容：已有默认实例参数值里的支持类型默认值，当前可执行路由是 `/parameters/<parameter>/default_value`。writer 当前支持 `bool`、`float`、`int`、`Vector 2D`、`Vector`、`Vector 4`、`Color`、`Quat` 这几类稳定 Niagara 原生值；`defaults` 里的 `namespace`、`full_namespace`、`parameter_count`、`source_material_collection`、`has_default_instance` 以及 `default_instance.overridden_parameters` 继续作为导出摘要或结构摘要保留，不进入 Layer 1 writer。
- 第 2 层真实内容：参数定义集合增删改、命名结构调整。
- 第 3 层真实内容：默认实例运行时缓冲、参数布局缓存。
- 截至 `2026-03-26` 的初始化状态：三层模型已进入 `active`，`supported_patch_roots` 与 `declared_patch_roots` 都是 `/parameters`，`can_patch=true`；Layer 1 writer、exact `/parameters` Layer 2 writer、按层审计摘要、回滚 inverse patch 与真实烟测已接通。真实烟测已覆盖 `/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke` 的 exact `/parameters`：基线 `parameter_count = 2`，dry-run 稳定规划出 1 条 `layer_2` diff，正式写回后参数集合变为 `SmokeIntLive / SmokeFloatLive / SmokeColorLive` 三项，`get_audit(include_snapshots=true)` 与 `revert_audit` 都稳定闭环。
- 未初始化项与原因：exact `/parameters` 已进入正式 Layer 2 contract，但当前只接收稳定 primitive Niagara 参数定义类型：`Bool`、`Float`、`Integer`、`Vector 2D`、`Vector`、`Vector 4`、`Color`、`Quat`；Data Interface / UObject 类 Niagara 参数定义本轮仍不纳入结构写面。若资产链接了 `source_material_collection`，exact `/parameters` 会被显式阻断并要求改走源 `MaterialParameterCollection`；同时 exact `/parameters` 不能与 `Layer 1` 的 `/parameters/<parameter>/default_value` 在同一次 `apply_patch` 中混发。

---

## 4.7 初始化核查结果

截至 `2026-03-27`，真实状态可以分成三档：

- 已进入“部分可执行”档：`Blueprint`、`AnimBlueprint`、`WidgetBlueprint`、`BehaviorTree`、`BlackboardData`、`StateTree`、`ControlRigBlueprint`、`LevelSequence`、`NiagaraSystem`、`NiagaraEmitter`、`NiagaraParameterCollection`、`Material`、`MaterialFunction`、`AnimMontage`、`AnimSequence`、`BlendSpace`、`Skeleton`、`CurveFloat`、`CurveLinearColor`、`MaterialParameterCollection`、`InputAction`、`InputMappingContext`、`StaticMesh`、`SkeletalMesh`、`PhysicsAsset`、`World`。
- 已进入“Layer 1 可执行”档：`TextureRenderTarget2D`。
- 全局第 3 层：所有资产都已经在模型中被统一定义为硬禁区，不允许直接写导入源、BulkData、编译产物、运行时缓存和对象身份链。

当前真正已经初始化到代码执行层的内容：

- `Blueprint` Layer 1：`/defaults`、`/variables/<var>/default_value`、`/components/<component>/properties/<field>`、`/graphs/.../nodes/<node>/properties/<field>`。
- `Blueprint` Layer 2：`/variables/<variable>`、`/graphs/<graph_family>/<graph_name_or_guid>/...`。
- `AnimBlueprint` Layer 1：`/defaults/preview_mesh`、`/defaults/preview_animation_blueprint`、`/defaults/preview_animation_blueprint_application_method`、`/defaults/preview_animation_blueprint_tag`、`/defaults/use_multi_threaded_animation_update`、`/defaults/warn_about_blueprint_usage`、`/defaults/enable_linked_anim_layer_instance_sharing`、`/variables/<var>/default_value`、`/animation/groups/<group>/color`、`/animation/asset_overrides/<entry>/animation_asset`、`/graphs/.../nodes/<node>/properties/<field>`。
- `AnimBlueprint` Layer 2：`/graphs/<graph_family>/<graph_name_or_guid>/...`、`/animation/groups/<group>`、`/animation/asset_overrides/<entry>`。
- `BehaviorTree` Layer 1：`/blackboard/asset_path`、`/tree/root_node/.../properties/<field>`、`/root_decorators/<decorator>/properties/<field>`。
- `BehaviorTree` Layer 2：`/root_decorators`、`/root_decorator_logic`、`/tree`。
- `WidgetBlueprint` Layer 1：`/defaults/palette_category`、`/defaults/can_call_initialized_without_player_context`、`/variables/<var>/default_value`、`/widget_tree/widgets/<widget>/properties/...`、`/widget_tree/widgets/<widget>/slot/properties/...`。
- `WidgetBlueprint` Layer 2：exact `/widget_tree`、`/graphs/<graph_family>/<graph_name_or_guid>/...`。
- `AnimMontage` Layer 1：`/defaults/rate_scale`、`/defaults/enable_auto_blend_out`、`/defaults/blend_in/blend_time`、`/defaults/blend_out/blend_time`。
- `AnimMontage` Layer 2：exact `/sections` 已接通并完成真实烟测闭环；`notifies` 保留为导出只读摘要，且 exact `/sections` 必须与 Layer 1 `/defaults/*` 分开发送。
- `AnimSequence` Layer 1：`/defaults/rate_scale`、`/defaults/interpolation`、`/defaults/retarget_source`、`/additive/type`、`/additive/ref_pose_type`、`/additive/ref_frame_index`、`/additive/ref_pose_sequence`、`/root_motion/enable_root_motion`、`/root_motion/root_motion_root_lock`、`/root_motion/force_root_lock`、`/root_motion/use_normalized_root_motion_scale`。
- `AnimSequence` Layer 2：exact `/notifies` 已接通并完成真实烟测闭环；当前 contract 只接受带 `track_index` 与 `track_name` 的 named point notify，且必须与 Layer 1 `/defaults`、`/additive`、`/root_motion` 分开发送。
- `BlendSpace` Layer 1：`/defaults/loop`、`/defaults/allow_marker_based_sync`、`/defaults/target_weight_interpolation_speed_per_sec`、`/axis_settings/axis_x/*`、`/axis_settings/axis_y/*`。
- `CurveFloat` Layer 1：`/defaults/is_event_curve`、`/defaults/default_value`、`/defaults/pre_infinity_extrap`、`/defaults/post_infinity_extrap`。
- `CurveFloat` Layer 2：exact `/keys` 已接通并完成真实烟测闭环；当前 contract 只接受完整 key 数组替换，且必须与 Layer 1 `/defaults/*` 分开发送。
- `CurveLinearColor` Layer 1：`/adjustments/adjust_hue`、`/adjustments/adjust_saturation`、`/adjustments/adjust_brightness`、`/adjustments/adjust_brightness_curve`、`/adjustments/adjust_vibrance`、`/adjustments/adjust_min_alpha`、`/adjustments/adjust_max_alpha`。
- `CurveLinearColor` Layer 2：exact `/curves/r`、`/curves/g`、`/curves/b`、`/curves/a` 已接通并完成真实烟测闭环；当前 contract 以完整 key 数组替换为主，并兼容审计回放使用的完整 channel 对象；且必须与 Layer 1 `/adjustments/*` 分开发送。
- `MaterialParameterCollection` Layer 1：`/parameters/scalar/<parameter>/default_value`、`/parameters/vector/<parameter>/default_value`。
- `MaterialParameterCollection` Layer 2：exact `/parameters` 已接通并完成真实烟测闭环；当前 contract 按完整 `scalar + vector` 参数定义数组替换执行，且必须与 Layer 1 `/parameters/scalar|vector/<parameter>/default_value` 分开发送。
- `NiagaraParameterCollection` Layer 1：`/parameters/<parameter>/default_value`。
- `NiagaraParameterCollection` Layer 2：exact `/parameters` 已接通并完成真实烟测闭环；当前 contract 只接受稳定 primitive 参数定义类型，且必须与 `Layer 1` `/parameters/<parameter>/default_value` 分开发送。
- `NiagaraSystem` Layer 1：`/defaults/determinism`、`/defaults/random_seed`、`/defaults/warmup_time`、`/defaults/warmup_tick_delta`、`/defaults/has_fixed_tick_delta`、`/defaults/fixed_tick_delta_time`、`/fixed_bounds/enabled`、`/fixed_bounds/box/min/*`、`/fixed_bounds/box/max/*`。
- `NiagaraSystem` Layer 2：exact `/emitters` 与 exact `/user_parameters` 已接通并完成真实烟测闭环；`/emitters` 使用完整 emitter-handle 数组替换，`/user_parameters` 保持稳定 pin-default-capable 类型约束。
- `NiagaraEmitter` Layer 1：`/defaults/local_space`、`/defaults/determinism`、`/defaults/random_seed`、`/defaults/calculate_bounds_mode`、`/defaults/requires_persistent_ids`、`/defaults/allocation_mode`、`/defaults/pre_allocation_count`、`/fixed_bounds/box/min/*`、`/fixed_bounds/box/max/*`。
- `NiagaraEmitter` Layer 2：exact `/dependencies` 已接通并完成真实烟测闭环；`scripts`、`renderers`、`event_handlers`、`simulation_stages`、`renderer_bindings` 与 `versioning` 已统一收口为导出只读摘要，不再作为正式 patch root。
- `Material` Layer 1：`/defaults/<field>`、`/usage/<flag>`、`/graph/root_inputs/<input>/constant`、`/graph/expressions/<expression>/properties/<field>`。
- `Material` Layer 2：exact `/graph/comments` 已接通并完成真实烟测闭环；表达式集合、图连线、函数调用拓扑与参数节点集合已统一收口为导出只读摘要，且 exact `/graph/comments` 必须与 Layer 1 路由分开发送。
- `MaterialFunction` Layer 1：`/defaults/<field>`、`/interface/inputs/<input>/properties/<field>`、`/interface/outputs/<output>/properties/<field>`、`/graph/expressions/<expression>/properties/<field>`。
- `MaterialFunction` Layer 2：exact `/graph/comments` 已接通并完成真实烟测闭环；参数定义集合、输入输出定义集合、函数表达式图拓扑与函数调用拓扑已统一收口为导出只读摘要，且 exact `/graph/comments` 必须与 Layer 1 路由分开发送。
- `InputAction` Layer 1：`/defaults/*`、`/player_mappable_settings/<field>`、`/triggers/<trigger>/properties/<field>`、`/modifiers/<modifier>/properties/<field>`。
- `InputAction` Layer 2：exact `/triggers`、exact `/modifiers` 已接通并完成真实烟测闭环；当前 contract 按完整数组替换执行，且必须与 Layer 1 路由分开发送。
- `InputMappingContext` Layer 1：`/defaults/context_description`、`/defaults/registration_tracking_mode`、`/input_mode_filter/options`、`/mappings/<mapping>/display_name|display_category|setting_behavior`、`/mappings/<mapping>/player_mappable_settings/<field>`、`/mappings/<mapping>/triggers|modifiers/<entry>/properties/<field>`。
- `InputMappingContext` Layer 2：exact `/mappings` 已接通并完成真实烟测闭环；当前 contract 按完整 mapping 数组替换执行，且必须与 Layer 1 `/defaults`、`/input_mode_filter/options`、`/mappings/<mapping>/...` 分开发送。
- `StaticMesh` Layer 1：`/defaults/light_map_resolution`、`/defaults/light_map_coordinate_index`、`/material_slots/<slot>/material`、`/sockets/<socket>/tag`、`/sockets/<socket>/relative_transform/location|rotation|scale`、`/collision/simple_physical_material`、`/collision/double_sided_geometry`。
- `StaticMesh` Layer 2：exact `/sockets`、exact `/material_slots`、exact `/collision` 已接通并完成真实烟测闭环；三条结构根分别按完整 socket 数组、完整 material slot 数组与完整 simple collision 对象替换执行，且必须与 Layer 1 `/defaults`、`/material_slots/<slot>/material`、`/sockets/<socket>/...`、`/collision/...` 分开发送。
- `SkeletalMesh` Layer 1：`/bounds/positive_extension`、`/bounds/negative_extension`、`/bounds/physics_asset`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/bone_name`、`/sockets/<socket>/force_always_animated`、`/sockets/<socket>/relative_transform/location|rotation|scale`。
- `SkeletalMesh` Layer 2：exact `/sockets`、exact `/material_slots` 已接通并完成真实烟测闭环；两条结构根分别按完整 mesh-owned socket 数组与完整 material slot 数组替换执行，exact `/sockets` 会按名字 canonicalize，exact `/material_slots` 保留 slot 顺序并要求 render section 覆盖唯一完整，且必须与 Layer 1 `/bounds`、`/lods/<lod>/screen_size`、`/material_slots/<slot>/material`、`/sockets/<socket>/...` 分开发送。
- `World` Layer 1：`/world_settings/world_to_meters`、`/world_settings/enable_world_bounds_checks`、`/world_settings/kill_z`、`/world_settings/global_gravity_set`、`/world_settings/world_gravity_z`、`/world_settings/default_game_mode`、`/streaming_levels/<level>/properties/should_be_loaded`、`/streaming_levels/<level>/properties/should_be_visible`、`/streaming_levels/<level>/properties/should_be_visible_in_editor`、`/streaming_levels/<level>/properties/level_transform`。
- `World` Layer 2：exact `/streaming_levels` 已接通并完成真实烟测闭环；该结构根按完整 streaming level 数组替换执行，会按 `package_name` canonicalize、在引用现有 World 资产时物化新增 `ULevelStreamingDynamic`，并且必须与 Layer 1 `/world_settings/...`、`/streaming_levels/<level>/properties/...` 分开发送。
- `PhysicsAsset` Layer 1：`/bodies/<body>/consider_for_bounds`、`/bodies/<body>/double_sided_geometry`、`/bodies/<body>/simple_physical_material`、`/constraints/<constraint>/disable_collision`、`/constraints/<constraint>/linear_x_motion`、`/constraints/<constraint>/linear_y_motion`、`/constraints/<constraint>/linear_z_motion`、`/constraints/<constraint>/angular_swing1_motion`、`/constraints/<constraint>/angular_swing2_motion`、`/constraints/<constraint>/angular_twist_motion`。
- `PhysicsAsset` Layer 2：exact `/bodies`、exact `/constraints` 已接通并完成真实烟测闭环；两条结构根分别按完整 body 数组与完整 constraint 数组替换执行，exact `/bodies` 会按 body 名 canonicalize 并强制保持 primitive count 摘要一致，exact `/constraints` 会按 `name + child_bone + parent_bone` canonicalize 并要求最终约束只引用最终 `/bodies` 内仍存在的 body，且必须与 Layer 1 `/bodies/<body>/...`、`/constraints/<constraint>/...` 分开发送。
- `Skeleton` Layer 1：`/sockets/<socket>/bone_name`、`/sockets/<socket>/force_always_animated`、`/sockets/<socket>/relative_transform/location|rotation|scale`。
- `Skeleton` Layer 2：exact `/sockets`、exact `/virtual_bones`、exact `/animation_notifies`、exact `/compatible_skeletons` 已接通并完成真实烟测闭环；四条结构根都按完整数组替换执行，且必须与 Layer 1 `/sockets/<socket>/...` 分开发送。
- `TextureRenderTarget2D` Layer 1：`/defaults/size_x`、`/defaults/size_y`、`/defaults/clear_color`、`/defaults/render_target_format`、`/defaults/target_gamma`、`/defaults/supports_uav`、`/defaults/gpu_shared`、`/defaults/auto_generate_mips`、`/sampling/address_x`、`/sampling/address_y`、`/sampling/mips_sampler_filter`、`/sampling/mips_address_u`、`/sampling/mips_address_v`。
- `LevelSequence` Layer 1：`/defaults/playback/playback_range/lower/value`、`/defaults/playback/playback_range/upper/value`、`/defaults/playback/view_range/lower/value`、`/defaults/playback/view_range/upper/value`、`/defaults/playback/working_range/lower/value`、`/defaults/playback/working_range/upper/value`、`/defaults/playback/tick_resolution/numerator`、`/defaults/playback/tick_resolution/denominator`、`/defaults/playback/display_rate/numerator`、`/defaults/playback/display_rate/denominator`、`/defaults/playback/evaluation_type`、`/defaults/playback/clock_source`、`/defaults/playback/playback_range_locked`。
- `LevelSequence` Layer 2：exact `/folders`、exact `/marked_frames` 已接通并完成真实烟测闭环；`bindings` 与 `tracks` 已回收为导出只读摘要，不再作为正式 patch root。
- `StateTree` Layer 1：`/parameters/properties/<parameter>/value`、`/evaluators/<entry>/node|instance/<field>`、`/global_tasks/<entry>/node|instance/<field>`、`/states/...` 下的 direct state fields、state parameter bag、existing enter_conditions/tasks/considerations/single_task node-instance fields、direct transition fields、transition condition node-instance fields。
- `StateTree` Layer 2：exact `/evaluators`、exact `/global_tasks`、exact `/bindings`、exact `/states` 均已接通；其中 exact `/global_tasks`、exact `/bindings` 与 exact `/states` 已完成真实烟测闭环，exact `/states` 还顺带验证并修正了共享归层器不会再把 `/states` 错记到 Layer 1；exact `/evaluators` 继续保留 live 补测，原因是项目内仍缺少合法非空 evaluator 样本。
- `ControlRigBlueprint` Layer 1：`/defaults/preview_mesh`、`/defaults/item_type_display_name`、`/defaults/custom_thumbnail`、`/defaults/runtime_settings/<field>`、`/defaults/compile_settings/<field>`、`/defaults/graph_display_settings/<field>`、`/variables/<variable>/default_value`、`/hierarchy/elements/<element>/local_transform`、`/hierarchy/elements/<element>/global_transform`、`/hierarchy/elements/<element>/initial_local_transform`、`/hierarchy/elements/<element>/initial_global_transform`、`/hierarchy/elements/<element>/control/<field>`、`/hierarchy/elements/<element>/curve_value`。
- `ControlRigBlueprint` Layer 2：exact `/hierarchy/elements`、exact `/modules/references` 已接通；其中 exact `/hierarchy/elements` 已完成真实烟测闭环，exact `/modules/references` 因项目内没有合法 `ModularRig` 样本而保留 live 补测；`graphs/model_graphs` 已回收为导出只读摘要，不再作为正式 patch root。

当前已经声明但还没初始化的内容，可以按原因分成 5 类：

- `dispatcher` 未注册：绝大多数资产都还没有接入 `FUnrealAssistantAssetPatchDispatcher`。
- Layer 1 无正式 writer：当前常见桥接资产里的这一类问题已经基本消除，后续重点转向 Layer 2 structure writer 与文档状态清理。
- Layer 2 无正式 writer或仍未收口：当前主线仅剩 `StateTree` 的 exact `/evaluators` 与 `ControlRigBlueprint` 的 exact `/modules/references` 两项因项目样本不足而保留 live 补测。
- 导出块与声明路由未完全对齐：当前常见桥接资产里的主要错位已经基本清理；`World` 与 `NiagaraSystem` 都已补齐主线 Layer 2 正式收口，剩余工作主要集中在缺少合法样本的 live 补测项。
- 审计与回滚以前是“全资产快照 + diff”，但不是“按层理解”的；这部分源码已在本轮补上通用层摘要和回滚层校验，运行时需重载当前编辑器会话后生效。

## 4.8 从“声明”推进到“可执行”的当前进展

本轮已经在源码层补上的共性能力：

- 第 1 层 / 第 2 层 路由识别：新增了通用 patch path 分层匹配，能把请求路径映射到具体层。
- 第 3 层统一拒绝：新增了通用 Layer 3 / 非声明路径拒绝逻辑，不再只依赖各 writer 自己报“路径不存在”。
- “声明但未执行”的明确错误：当路径命中声明层但该层还没接 writer 时，会走统一的“declared only / not executable yet”错误路径。
- 审计按层补全：源码里已把 `diff` 变更按层打标，并新增 `layer_summary` 到 patch 返回与 audit record。
- 回滚按层补全：源码里已给 `revert_audit` 加入三层模型路径校验，并生成按层摘要。

但这 5 件事并没有让“所有资产立刻可写”，原因是三层模型分两部分：

- 一部分是“模型与治理层”，即路径分层、显式拒绝、审计摘要、回滚校验；这一层本轮已经推进。
- 另一部分是“资产 writer 实现层”，即每种资产自己的 Layer 1 属性写入器和 Layer 2 结构 writer；这一层目前已经扩展到 `Blueprint / AnimBlueprint / WidgetBlueprint / AnimMontage / AnimSequence / BlendSpace / TextureRenderTarget2D / CurveFloat` 等资产进入可执行阶段，但大多数声明型资产仍未接入正式 writer。

因此，从现在开始真正的后续开发顺序应该是：

1. 先消除“声明路由”和“真实导出块”的命名/结构错位。
2. 先补每种资产的 Layer 1 writer。
3. 再补每种资产的 Layer 2 structure writer。
4. 每补一种 writer，就把该资产的 `layer_summary`、审计快照和回滚烟测一起补上。

---

## 5. 全局第 3 层硬禁区基线

以下内容不区分资产类型，原则上统一归第 3 层：

- 导入源文件及其重建链
- BulkData
- Cook/平台派生缓存
- 编译产物
- GeneratedClass
- ShaderMap / VM ByteCode / 压缩动画数据
- GPU 资源、RenderData、平台纹理数据
- 原始几何、蒙皮权重、源骨骼重建区
- 运行时缓存、实例内存、瞬态编辑器缓存
- 包路径、对象身份、类生成链底层区

---

## 6. 三层模型初始化要求

后续每接入一种资产，必须同时完成以下初始化，而不是只写一个零散 writer：

1. 建立该资产的层级声明
   - 明确该资产是否拥有第 2 层
   - 明确哪些字段族归第 1 层
   - 明确哪些结构对象归第 2 层
   - 明确哪些底层区归第 3 层

2. 建立路由规则
   - 第 1 层走通用属性路由
   - 第 2 层走结构型 writer 路由
   - 第 3 层统一拒绝

3. 建立审计快照规则
   - 第 1 层快照应覆盖全部可写字段
   - 第 2 层快照应覆盖结构对象、连接关系、顺序关系
   - 第 3 层不进入写快照

4. 建立回滚规则
   - 第 1 层按字段值回滚
   - 第 2 层按结构快照回滚
   - 第 3 层无回滚入口，因为不允许写入

5. 建立资产级测试集
   - 至少一条第 1 层烟测
   - 至少一条第 2 层烟测
   - 至少一条第 3 层拒绝测试

---

## 7. 初始化优先级参考（不作为当前排期顺序）

### 第一批：优先完成当前最影响 AI 自动开发闭环的资产

- `Blueprint`
- `AnimBlueprint`
- `WidgetBlueprint`
- `BehaviorTree`
- `StateTree`
- `Material`
- `MaterialFunction`

### 第二批：角色、演出、特效主链

- `Skeleton`
- `AnimMontage`
- `AnimSequence`
- `ControlRigBlueprint`
- `LevelSequence`
- `NiagaraEmitter`
- `NiagaraSystem`
- `NiagaraParameterCollection`

### 第三批：配置、输入、数据、曲线

- `BlackboardData`
- `InputAction`
- `InputMappingContext`
- `DataAsset / PrimaryDataAsset`
- `CurveFloat`
- `CurveLinearColor`
- `MaterialParameterCollection`
- `MaterialInstance`

### 第四批：网格、世界、物理与纹理配置

- `StaticMesh`
- `SkeletalMesh`
- `PhysicsAsset`
- `World`
- `Texture2D`
- `TextureRenderTarget2D`

---

## 8. 当前结论

当前插件的真实状态不是“三层模型还没开始”，而是“四件事已经分开推进”：

- 全部目标资产都已经进入三层模型声明范围。
- `Blueprint / AnimBlueprint / WidgetBlueprint / BehaviorTree / BlackboardData / StateTree / ControlRigBlueprint / LevelSequence / NiagaraSystem / NiagaraEmitter / NiagaraParameterCollection / Material / MaterialFunction / AnimMontage / AnimSequence / BlendSpace / Skeleton / CurveFloat / CurveLinearColor / MaterialParameterCollection / InputAction / InputMappingContext / StaticMesh / SkeletalMesh / PhysicsAsset / World` 等资产都已进入“部分可执行”阶段。
- 本轮源码已经补上三层路径识别、声明未执行显式拒绝、Layer 3 统一拒绝、按层审计摘要、按层回滚校验。
- 目前主线集合型结构资产的 Layer 2 writer 已全部完成正式收口；剩余仅有 `StateTree /evaluators`、`ControlRigBlueprint /modules/references` 两项因缺少合法样本而保留的 live 补测。

因此，接下来的工作不应该再是“继续零散适配某几个字段”，而应该是：

1. 先把每类资产的导出块和声明路由彻底对齐。
2. 再按资产逐个补齐 Layer 1 writer、Layer 2 writer、按层审计、按层回滚和烟测。

注：本轮新增的通用三层执行逻辑已经通过源码编译；如果要在当前正在运行的 Unreal Editor HTTP 服务里看到新错误码和 `layer_summary`，需要重载或重启当前编辑器会话。
