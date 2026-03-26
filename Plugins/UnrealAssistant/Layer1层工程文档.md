# Layer1 层工程文档

## 文档定位

- 本文档负责当前逐资产 Layer 1 收口的执行顺序、推进记录和批次安排。
- 后续开发顺序以本文档的“当前唯一开发顺序”为准。
- 单个资产的三层归属、真实导出块、声明状态与激活状态，以 [Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md](./Unreal_AI_Asset_Bridge_Three_Layer_Model_Asset_Matrix_CN.md) 为准。
- 底层协议、dispatcher、审计、回滚和 writer 机制设计，以 [Unreal_AI_Asset_Bridge_Technical_Design_CN.md](./Unreal_AI_Asset_Bridge_Technical_Design_CN.md) 为准。
- 智能体调用方式与接口使用习惯，以 [Unreal_AI_Asset_Bridge_Agent_Guide_CN.md](./Unreal_AI_Asset_Bridge_Agent_Guide_CN.md) 为准。
- 资产命令与运行时命令边界，以 `Unreal_AI_Asset_Bridge_Asset_Runtime_Command_Boundary_CN.md` 为准。
- 若某资产类型在当前项目中没有可复用的合法样本，且“裸建最小资产”会触发引擎级报错、ensure 或崩溃，则该资产本轮 Layer 1 只允许记录为“代码接入/编译完成，真实烟测保留”，并必须在本文档中明确写出未烟测原因、阻塞条件和后续补测方式，不能误记为已完成闭环。

## 当前推进记录

- 2026-03-24 `StaticMesh` 已完成 Layer 1 收口，`/defaults`、`/material_slots`、`/sockets`、`/collision` 下的既有属性路由已接入 writer，socket 集合、碰撞体集合与 section/material 映射结构继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/defaults/light_map_resolution`
  `/defaults/light_map_coordinate_index`
  `/material_slots/<slot>/material`
  `/sockets/<socket>/tag`
  `/sockets/<socket>/relative_transform/location`
  `/sockets/<socket>/relative_transform/rotation`
  `/sockets/<socket>/relative_transform/scale`
  `/collision/simple_physical_material`
  `/collision/double_sided_geometry`
- 已完成编译、inspect 复查、真实 smoke 资产创建、正确协议形状下的 dry-run、真实 apply、审计查询、revert 回滚与导出复查烟测。
- 已验证 `/Game/UnrealAssistantSmoke/SM_UnrealAssistantSmoke` 上 light map resolution、material slot material、socket tag、socket location、BodySetup physical material 与 double-sided geometry 的 live 写入与回滚。
- 本轮同时修正了两处兼容问题：一是把 `StaticMesh` 三层声明中的 `/simple_collision` 正式对齐为真实导出顶层 `/collision`；二是让 `double_sided_geometry` 同时兼容正向 `bool` 输入和审计回滚时的 `0/1` 导出值，从而保证 Layer 1 inverse patch 可回滚。
- 2026-03-24 `SkeletalMesh` 已完成 Layer 1 收口，`/bounds`、`/lods`、`/material_slots`、`/sockets` 下的既有属性路由已接入 writer；socket 集合与 material slot 集合的结构编辑继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/bounds/positive_extension`
  `/bounds/negative_extension`
  `/bounds/physics_asset`
  `/lods/<lod>/screen_size`
  `/material_slots/<slot>/material`
  `/sockets/<socket>/bone_name`
  `/sockets/<socket>/force_always_animated`
  `/sockets/<socket>/relative_transform/location`
  `/sockets/<socket>/relative_transform/rotation`
  `/sockets/<socket>/relative_transform/scale`
- 已完成编译、inspect 复查、真实 smoke 资产创建、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/SKM_UnrealAssistantSmoke` 上 bounds 正负扩展、physics asset 引用、LOD0 screen size、material slot material 与 mesh-owned `SmokeSocket` 的骨骼名、布尔开关、transform 的 live 写入与回滚。
- 本轮同时把 `SkeletalMesh` 的三层声明与真实导出块对齐为 `/bounds`、`/lods`、`/material_slots`、`/sockets` 四组根路径，并明确限定 socket 写入只作用于 mesh-owned socket；继承自 `Skeleton` 的 socket 虽然会继续出现在导出 JSON 中，但 writer 会显式拒绝并提示改到 `Skeleton` 资产上处理。
- 2026-03-24 `PhysicsAsset` 已完成 Layer 1 收口，`/bodies` 与 `/constraints` 下的既有属性路由已接入 writer；body 集合与 constraint 集合结构编辑继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/bodies/<body>/consider_for_bounds`
  `/bodies/<body>/double_sided_geometry`
  `/bodies/<body>/simple_physical_material`
  `/constraints/<constraint>/disable_collision`
  `/constraints/<constraint>/linear_x_motion`
  `/constraints/<constraint>/linear_y_motion`
  `/constraints/<constraint>/linear_z_motion`
  `/constraints/<constraint>/angular_swing1_motion`
  `/constraints/<constraint>/angular_swing2_motion`
  `/constraints/<constraint>/angular_twist_motion`
- 已完成编译、inspect 复查、真实 smoke 资产创建、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/PA_UnrealAssistantSmoke` 上 `calf_l` body 的 bounds flag、double-sided geometry、physical material 引用，以及同名 constraint 的 collision 开关、三轴 linear motion、三轴 angular motion 的 live 写入与回滚。
- 本轮同时把 `PhysicsAsset` 的三层声明与真实导出块对齐为 `/bodies`、`/constraints` 两组根路径，彻底移除了未真实导出的 `/profiles` 路由；Layer 1 只开放真实 JSON 中稳定存在的 body/constraint 字段，profile 体系后续要等独立导出块和结构 writer 一起做。
- 2026-03-25 `Skeleton` 已完成 Layer 1 收口，`/sockets` 下的既有属性路由已接入 writer；socket 集合、virtual bone 集合、notify 定义集合与 compatible skeleton 集合结构编辑继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/sockets/<socket>/bone_name`
  `/sockets/<socket>/force_always_animated`
  `/sockets/<socket>/relative_transform/location`
  `/sockets/<socket>/relative_transform/rotation`
  `/sockets/<socket>/relative_transform/scale`
- 已完成编译、inspect 复查、真实 smoke 资产创建、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/SKEL_UnrealAssistantSmoke` 上 `SmokeSocket` 的骨骼名、布尔开关与 transform 五条 socket 路由的 live 写入与回滚。
- 本轮同时把 `Skeleton` 的三层声明与真实导出块对齐为 socket property Layer 1 与 `sockets/virtual_bones/animation_notifies/compatible_skeletons` 结构 Layer 2，彻底移除了未真实导出的 `/slots` 根；inspect 中 `supported_patch_roots` 现在只保留 `/sockets`，而 `declared_patch_roots` 会继续暴露剩余结构层根路径。
- 2026-03-25 `Material` 已完成 Layer 1 收口，`/defaults`、`/usage`、`/graph/root_inputs/<input>/constant` 与 `/graph/expressions/<expression>/properties/<field>` 下的既有安全属性路由已接入 writer；`/parameters` 与材质图拓扑编辑继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/defaults/<field>`
  `/usage/<flag>`
  `/graph/root_inputs/<input>/constant`
  `/graph/expressions/<expression>/properties/<field>`
- 已完成编译、inspect 复查、真实 smoke 资产创建、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke` 上 `/defaults/two_sided`、`/usage/used_with_nanite`、`/graph/root_inputs/metallic/constant` 与 `/graph/expressions/0/properties/DefaultValue` 的 live 写入与回滚。
- 本轮同时补齐了三个关键收口点：一是 `Material` 正式从 `declared_only` 升级为 `active`，`supported_patch_roots` 与真实 writer 对齐为 `/defaults`、`/usage`、`/graph`；二是表达式导出块补上 `properties`，保证 Layer 1 声明、导出 JSON、writer、审计快照和回滚链路一致；三是后台烟测 helper 固化为“优先复制 `/Game/LevelPrototyping/Materials/M_PrototypeGrid`，否则回退到 `/Engine/BasicShapes/BasicShapeMaterial`”，避免非法裸建材质带来的不稳定。
- 2026-03-25 `MaterialFunction` 已完成 Layer 1 收口，`/defaults`、`/interface/inputs|outputs/<entry>/properties/<field>` 与 `/graph/expressions/<expression>/properties/<field>` 下的既有安全属性路由已接入 writer；`/parameters`、输入输出定义集合、函数表达式图拓扑与函数调用拓扑继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/defaults/<field>`
  `/interface/inputs/<input>/properties/<field>`
  `/interface/outputs/<output>/properties/<field>`
  `/graph/expressions/<expression>/properties/<field>`
- 已完成编译、inspect 复查、真实 smoke 资产创建、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke` 上 `defaults.description`、输入节点 `X.SortPriority`、输出节点 `Result.Description` 与 `AppendVector.Desc` 的 live 写入与回滚。
- 本轮同时补了两个关键收口点：一是按根路径分流 `/defaults`、`/interface`、`/graph`，不再把接口路由误报成 graph 路由错误；二是快照选择器只有“纯数字”时才按数组下标解释，因此 `expression_id`/`guid` 型路由不会再被错当成索引前缀。最终 `preview_diff`、按层审计摘要、真实 live 结果与回滚链已经完全对齐。
- 2026-03-24 `NiagaraParameterCollection` 已完成 Layer 1 收口，`/parameters/<parameter>/default_value` 已接入 writer，参数定义增删改与命名结构调整继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/parameters/<parameter>/default_value`
- 已完成编译、inspect 复查、真实 smoke 资产创建、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke` 上 `SmokeFloat.default_value` 与 `SmokeColor.default_value` 的 live 写入与回滚。
- 本轮同时把“typed JSON 输入”和“Niagara 导出字符串预览/审计字符串回滚”对齐了：writer 现在既支持正向用数字/对象写入，也支持逆向审计补丁按导出字符串值回滚；`defaults` 里的 `namespace`、`full_namespace`、`parameter_count`、`source_material_collection`、`has_default_instance` 继续保留为只读导出摘要，真正的 Layer 1 只开放支持类型的已有参数默认值；当前 preview/live 唯一保留的差异仍是真实 apply 后 `editor_state.is_dirty` 会变成 `true`，且项目当前 auto-save 关闭，所以 save_result 会明确返回 skipped。
- 2026-03-24 `MaterialParameterCollection` 已完成 Layer 1 收口；`2026-03-26` 起 exact `/parameters` 也已完成 Layer 2 收口并进入 active。
- 已激活路由：
  `/parameters/scalar/<parameter>/default_value`
  `/parameters/vector/<parameter>/default_value`
- 已完成编译、inspect 复查、真实 smoke 资产创建、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/MPC_UnrealAssistantSmoke` 上 `SmokeScalar.default_value` 与 `SmokeColor.default_value` 的 live 写入与回滚。
- 本轮同时修正了三层声明与真实导出块的错位：`defaults` 中的 `state_id`、`total_parameter_count`、`total_vector_storage`、`has_valid_uniform_buffer_struct` 继续保留为只读导出摘要，真正的 Layer 1 只开放已有参数默认值；随后 exact `/parameters` 已在 Layer 2 正式收口，并通过结构语义比对消除了 preview/live 的假阳性告警。
- 2026-03-24 `CurveLinearColor` 已完成 Layer 1 收口；`2026-03-26` 起 exact `/curves/r|g|b|a` 也已完成 Layer 2 收口并进入 active，不再保留为 declaration-only。
- 已激活路由：
  `/adjustments/adjust_hue`
  `/adjustments/adjust_saturation`
  `/adjustments/adjust_brightness`
  `/adjustments/adjust_brightness_curve`
  `/adjustments/adjust_vibrance`
  `/adjustments/adjust_min_alpha`
  `/adjustments/adjust_max_alpha`
- 已完成编译、inspect 复查、真实 smoke 资产创建、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/CLC_UnrealAssistantSmoke` 上 `adjust_hue`、`adjust_vibrance`、`adjust_min_alpha` 的 live 写入与回滚。
- 本轮同时修正了三层声明与真实导出块的错位：`defaults` 中的 `channel_count`、`total_key_count`、`has_any_data`、`has_alpha_keys`、`time_range`、`key_counts` 继续保留为只读导出摘要，真正的 Layer 1 只开放 `/adjustments`；exact `/curves/*` 作为 Layer 2 结构根已正式可执行，且必须与 `/adjustments/*` 分开发送。
- 2026-03-24 `CurveFloat` 已完成 Layer 1 收口；`2026-03-26` 起 exact `/keys` 也已完成 Layer 2 收口，不再保留为 declaration-only。
- 已激活路由：
  `/defaults/is_event_curve`
  `/defaults/default_value`
  `/defaults/pre_infinity_extrap`
  `/defaults/post_infinity_extrap`
- 已完成编译、inspect 复查、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/CF_UnrealAssistantSmoke` 上事件曲线标记、默认值、前 Infinity Extrap、后 Infinity Extrap 的 live 写入与回滚。
- 本轮同时补上了 `default_value` 的 `remove` 回滚入口，使审计逆补丁可以把“恢复为无默认值”稳定还原；当前 preview/live 唯一保留的差异仍是真实 apply 后 `editor_state.is_dirty` 会变成 `true`。
- 2026-03-24 `TextureRenderTarget2D` 已完成 Layer 1 收口，且没有独立 Layer 2。
- 已激活路由：
  `/defaults/size_x`
  `/defaults/size_y`
  `/defaults/clear_color`
  `/defaults/render_target_format`
  `/defaults/target_gamma`
  `/defaults/supports_uav`
  `/defaults/gpu_shared`
  `/defaults/auto_generate_mips`
  `/sampling/address_x`
  `/sampling/address_y`
  `/sampling/mips_sampler_filter`
  `/sampling/mips_address_u`
  `/sampling/mips_address_v`
- 已完成编译、inspect 复查、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/UnrealAssistantSmoke/RT_UnrealAssistantSmoke` 上尺寸、ClearColor、TargetGamma、AutoGenerateMips、AddressX、MipsSamplerFilter 的 live 写入与回滚。
- 本轮同时修正了 `TextureRenderTarget2D` 导出/预览中的布尔值类型错位、`supported_patch_roots` 漏报，以及预览快照里 `pixel_format`/`num_mips` 与真实导出的对齐问题；当前 preview/live 唯一保留的差异是真实 apply 后 `editor_state.is_dirty` 会变成 `true`。
- 2026-03-24 `AnimBlueprint` 已完成 Layer 1 收口，`animation/groups`、`animation/asset_overrides` 与状态机/AnimGraph 拓扑编辑继续保留在 Layer 2。
- 已激活路由：
  `/defaults/preview_mesh`
  `/defaults/preview_animation_blueprint`
  `/defaults/preview_animation_blueprint_application_method`
  `/defaults/preview_animation_blueprint_tag`
  `/defaults/use_multi_threaded_animation_update`
  `/defaults/warn_about_blueprint_usage`
  `/defaults/enable_linked_anim_layer_instance_sharing`
  `/variables/<variable>/default_value`
  `/graphs/.../nodes/<node>/properties/<field>`
- 已完成编译、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed` 上 `/defaults/warn_about_blueprint_usage` 与 `/graphs/function_graphs/d51f62ac-480e-9259-cf52-ee913cdba90d/nodes/22592943-4d10-4421-14b9-619bce666a10/properties/Tag` 的 live 写入与回滚。
- 本轮同时把共享图节点属性 writer 改成在 live apply 时补走 `PreEditChange/PostEditChangeProperty`，因此 `AnimGraphNode_Slot.Tag` 这类需要刷新 `AnimBlueprintExtension` 的属性不再出现“导出能看到、真实 apply 编译崩溃”的错位。
- 2026-03-24 `InputAction` 已完成 Layer 1 收口；`2026-03-26` 起 exact `/triggers` 与 exact `/modifiers` 也已完成 Layer 2 收口并进入 active。
- 已激活路由：
  `/defaults/action_description`
  `/defaults/value_type`
  `/defaults/accumulation_behavior`
  `/defaults/trigger_when_paused`
  `/defaults/consume_input`
  `/defaults/consumes_action_and_axis_mappings`
  `/defaults/reserve_all_mappings`
  `/player_mappable_settings/<field>`
  `/triggers/<trigger>/properties/<field>`
  `/modifiers/<modifier>/properties/<field>`
- 已完成编译、正确协议格式下的 dry-run、真实 apply、审计查询、revert 回滚烟测。
- `2026-03-26` 已完成 InputAction Layer 2 真实烟测闭环：`/Game/Variant_Combat/Input/Actions/IA_ChargedAttack` 覆盖 exact `/triggers`，`/Game/Variant_SideScrolling/Input/Actions/IA_Drop` 覆盖 exact `/modifiers`，并额外验证 exact 结构根与 Layer 1 路由混发会显式返回 `INVALID_REQUEST`。
- 2026-03-24 `World` 已完成 Layer 1 收口。
- 已激活路由：
  `/world_settings/world_to_meters`
  `/world_settings/enable_world_bounds_checks`
  `/world_settings/kill_z`
  `/world_settings/global_gravity_set`
  `/world_settings/world_gravity_z`
  `/world_settings/default_game_mode`
  `/streaming_levels/<level>/properties/should_be_loaded`
  `/streaming_levels/<level>/properties/should_be_visible`
  `/streaming_levels/<level>/properties/should_be_visible_in_editor`
  `/streaming_levels/<level>/properties/level_transform`
- 已完成编译、dry-run、真实 apply、审计查询、revert 回滚烟测。
- 当前项目内 4 张 World 资产的 `streaming_level_count` 都为 `0`，因此 streaming level 属性路由已完成代码接入与三层模型对齐，但暂时没有项目内正向 live 样本可做实际写入烟测。
- 2026-03-24 `InputMappingContext` 已完成 Layer 1 收口，`query_override` 保持 declaration-only。
- 已激活路由：
  `/defaults/context_description`
  `/defaults/registration_tracking_mode`
  `/input_mode_filter/options`
  `/mappings/<mapping>/display_name`
  `/mappings/<mapping>/display_category`
  `/mappings/<mapping>/setting_behavior`
  `/mappings/<mapping>/player_mappable_settings/<field>`
  `/mappings/<mapping>/triggers/<trigger>/properties/<field>`
  `/mappings/<mapping>/modifiers/<modifier>/properties/<field>`
- 已完成编译、dry-run、真实 apply、审计查询、revert 回滚烟测。
- 已验证 `IMC_Default` 上 `/defaults/context_description`、`/mappings/2/setting_behavior`、`/mappings/10/modifiers/0/properties/LowerThreshold` 的 live 写入与回滚；当前项目里没有带 local `player_mappable_settings` override 的 mapping 样本，因此 direct display alias 和 `/player_mappable_settings/<field>` 目前通过导出对齐与明确错误烟测覆盖。
- 当前项目设置里 `InputMappingContext` auto-save 关闭，因此真实 apply/revert 是基于编辑器内 live 资产与审计记录完成，未把烟测改动落盘到资产文件。
- 2026-03-24 `BlackboardData` 已完成 Layer 1 收口；`2026-03-26` 起 exact `/keys` 也已完成 Layer 2 收口并进入 `partial`，`/parent` 仍保持 declaration-only。
- 已激活路由：
  `/keys/<key>/description`
  `/keys/<key>/category`
  `/keys/<key>/instance_synced`
  `/keys/<key>/key_type/properties/<field>`
- 已完成编译、dry-run、真实 apply、审计查询、revert 回滚烟测。
- 已验证 `BB_UnrealAssistantSmoke` 上 `/keys/TargetActor/description`、`/keys/TargetActor/instance_synced`、`/keys/TargetActor/key_type/properties/BaseClass` 的 live 写入与回滚。
- 当前 `key_type.properties` 导出真实形状是对象而不是属性数组，writer 已按该形状对齐；`BaseClass` 这类类引用字段按稳定字符串路径写回，Layer 1 与 Layer 2 `/keys` 预览/实写语义已对齐。
- 2026-03-24 `BehaviorTree` 已完成 Layer 1 收口，树拓扑、根装饰器逻辑仍保留在 Layer 2 declaration-only。
- 已激活路由：
  `/blackboard/asset_path`
  `/tree/.../properties/<field>`
  `/root_decorators/<decorator>/properties/<field>`
- 已完成编译、dry-run、真实 apply、审计查询、revert 回滚烟测。
- 已验证 `BT_UnrealAssistantSmokeNode` 上 `/tree/root_node/properties/bApplyDecoratorScope`、`/tree/root_node/children/0/node/properties/WaitTime`、`/root_decorators/0/properties/CoolDownTime` 的 live 写入与回滚。
- 本次烟测使用新增的最小非空行为树样本资产，覆盖了复合节点布尔属性、任务节点 `FValueOrBBKey_Float` 结构属性和根装饰器 `FValueOrBBKey_Float` 结构属性三类 Layer 1 写入。
- 当前项目设置里 `BehaviorTree` auto-save 关闭，因此真实 apply/revert 是基于编辑器内 live 资产与审计记录完成，未把烟测改动自动落盘到资产文件；但 after_snapshot、导出复查和 revert 均已验证正确。
- 2026-03-24 `StateTree` 已完成 Layer 1 收口，`context_data`、`external_data`、`bindings` 和状态结构编辑继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/parameters/properties/<parameter>/value`
  `/evaluators/<entry>/node/<field>`
  `/evaluators/<entry>/instance/<field>`
  `/global_tasks/<entry>/node/<field>`
  `/global_tasks/<entry>/instance/<field>`
  `/states/.../description`
  `/states/.../selection_behavior`
  `/states/.../tasks_completion`
  `/states/.../enabled`
  `/states/.../weight`
  `/states/.../has_custom_tick_rate`
  `/states/.../custom_tick_rate`
  `/states/.../check_prerequisites_when_activating_child_directly`
  `/states/.../has_required_event_to_enter`
  `/states/.../parameters/bag/properties/<parameter>/value`
  `/states/.../enter_conditions/<entry>/node/<field>`
  `/states/.../enter_conditions/<entry>/instance/<field>`
  `/states/.../tasks/<entry>/node/<field>`
  `/states/.../tasks/<entry>/instance/<field>`
  `/states/.../considerations/<entry>/node/<field>`
  `/states/.../considerations/<entry>/instance/<field>`
  `/states/.../single_task/node/<field>`
  `/states/.../single_task/instance/<field>`
  `/states/.../transitions/<transition>/trigger`
  `/states/.../transitions/<transition>/priority`
  `/states/.../transitions/<transition>/transition_enabled`
  `/states/.../transitions/<transition>/delay_enabled`
  `/states/.../transitions/<transition>/delay_duration`
  `/states/.../transitions/<transition>/delay_random_variance`
  `/states/.../transitions/<transition>/conditions/<entry>/node/<field>`
  `/states/.../transitions/<transition>/conditions/<entry>/instance/<field>`
- 已完成编译、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/Variant_SideScrolling/Blueprints/AI/ST_SideScrollingNPC` 上 `/parameters/properties/RangeMax/value`、`/global_tasks/0/instance/RangeMax`、`/states/0/children/0/weight`、`/states/0/children/0/enter_conditions/0/node/bInvert`、`/states/0/children/0/transitions/0/delay_enabled`、`/states/0/children/0/transitions/0/delay_duration`、`/states/0/children/0/transitions/0/conditions/0/instance/bRight`、`/states/0/children/0/children/0/tasks/0/instance/AcceptableRadius` 的 live 写入与回滚。
- 本次修正同时把 `node`/`instance` 路由从错误的 `/properties/<field>` 形状收口为与真实导出一致的扁平字段形状，并把 `supported_patch_roots` 同步扩展为 `/parameters`、`/evaluators`、`/global_tasks`、`/states`。
- 当前项目样本里没有带实际 state parameter bag 的非空状态，因此 `/states/.../parameters/bag/properties/<parameter>/value` 已完成 writer 接入与模型对齐，但本轮仍以导出对齐和实现检查覆盖，待后续有样本时再补正向 live 烟测。
- 2026-03-24 `AnimSequence` 已完成 Layer 1 收口，`notifies`、`sync_markers`、`float_curves`、`attributes` 继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/defaults/rate_scale`
  `/defaults/interpolation`
  `/defaults/retarget_source`
  `/additive/type`
  `/additive/ref_pose_type`
  `/additive/ref_frame_index`
  `/additive/ref_pose_sequence`
  `/root_motion/enable_root_motion`
  `/root_motion/root_motion_root_lock`
  `/root_motion/force_root_lock`
  `/root_motion/use_normalized_root_motion_scale`
- 已完成编译、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/Characters/Mannequins/Anims/Death/MM_Death_Front_01` 上 `/defaults/rate_scale`、`/defaults/interpolation`、`/additive/type`、`/additive/ref_pose_type`、`/root_motion/enable_root_motion`、`/root_motion/root_motion_root_lock`、`/root_motion/force_root_lock`、`/root_motion/use_normalized_root_motion_scale` 的 live 写入与回滚。
- 本轮确认 `AnimSequence` 当前真实可执行范围就是 defaults/additive/root_motion 这 11 条安全路由；`notifies`、`sync_markers`、`float_curves`、`attributes` 在导出层只提供轻量摘要，不具备“已有条目属性级”稳定寻址能力，因此继续保留在 Layer 2 declaration-only，而不是伪装成未完成的 Layer 1。
- 2026-03-24 `AnimMontage` 已完成 Layer 1 收口，`sections`、`slot_tracks`、`segments`、`notifies`、`sync_markers` 继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/defaults/rate_scale`
  `/defaults/enable_auto_blend_out`
  `/defaults/blend_in/blend_time`
  `/defaults/blend_out/blend_time`
- 已完成编译、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/Characters/Mannequins/Anims/Pistol/MM_Pistol_Fire_Montage` 上 `/defaults/rate_scale`、`/defaults/enable_auto_blend_out`、`/defaults/blend_in/blend_time`、`/defaults/blend_out/blend_time` 的 live 写入与回滚。
- 本轮确认 `AnimMontage` 当前真实可执行范围就是 defaults 下的播放速率和 Blend In/Out 默认值；`sections`、`slot_tracks`、`segments`、`notifies`、`sync_markers` 仍然属于结构/编排问题，继续保留在 Layer 2 declaration-only，而不是继续算作“未完成的 Layer 1”。
- 2026-03-24 `BlendSpace` 已完成 Layer 1 收口，`samples` 继续保留在 Layer 2 declaration-only。
- 已激活路由：
  `/defaults/loop`
  `/defaults/allow_marker_based_sync`
  `/defaults/target_weight_interpolation_speed_per_sec`
  `/axis_settings/axis_x/name`
  `/axis_settings/axis_x/min`
  `/axis_settings/axis_x/max`
  `/axis_settings/axis_x/grid_num`
  `/axis_settings/axis_x/wrap_input`
  `/axis_settings/axis_y/name`
  `/axis_settings/axis_y/min`
  `/axis_settings/axis_y/max`
  `/axis_settings/axis_y/grid_num`
  `/axis_settings/axis_y/wrap_input`
- 已完成编译、dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/Characters/Mannequins/Anims/Unarmed/BS_Idle_Walk_Run` 上 `/defaults/loop`、`/defaults/allow_marker_based_sync`、`/defaults/target_weight_interpolation_speed_per_sec`、`/axis_settings/axis_x/min`、`/axis_settings/axis_x/wrap_input`、`/axis_settings/axis_y/max`、`/axis_settings/axis_y/grid_num` 的 live 写入与回滚。
- 本轮确认 `BlendSpace` 当前真实可执行范围就是 defaults 和 axis_settings 下的安全属性路由；`samples` 涉及样本布局与拓扑重建，继续保留在 Layer 2 declaration-only，而不是继续算作“未完成的 Layer 1”。
- 2026-03-24 `Blueprint` 已完成图节点属性路由接入，当前 Layer 1 收口到 defaults、variables、components、existing graph-node reflected properties。
- 已激活路由：
  `/defaults/<field>`
  `/variables/<variable>/default_value`
  `/components/<component>/properties/<field>`
  `/graphs/.../nodes/<node>/properties/<field>`
- 已完成编译、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、导出复查、审计查询、revert 回滚烟测。
- 已验证 `/Game/LevelPrototyping/Interactable/JumpPad/BP_JumpPad` 上 `/graphs/ubergraph_pages/c6bab703-476f-9df6-cb09-fc96a5b1217b/nodes/42ca4975-475e-b3b4-022e-5b896e16320d/properties/FontSize` 的 live 写入与回滚。
- 本轮同时把 Blueprint 图节点真实导出补齐为 `properties` 块，保证 Layer 1 声明、实际导出结构、writer、审计快照和回滚链路一致；变量声明结构、组件结构与图拓扑编辑仍继续保留在 Layer 2。

**A 类：Layer 1 基本成型，后续不用从头重做**

-  InputAction：Layer 1 已完成收口，defaults、existing trigger/modifier property、existing player_mappable_settings field 路由均已接入 writer；随后 exact `/triggers` 与 exact `/modifiers` 也已在 Layer 2 正式收口并完成真实烟测闭环，因此不需要回头重做现有 Layer 1。
-  MaterialInstance bde9b2d：Layer 1 已可写，且没有独立 Layer 2，后续主要是补边角和增强审计。
-  Texture2D 2ffaa34：Layer 1 已可写，且没有独立 Layer 2，属于比较完整的属性型闭环。
-  TextureRenderTarget2D：Layer 1 已完成收口，`/defaults` 与 `/sampling` 下的安全路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询与 revert 烟测；当前不需要再回头重做现有 Layer 1。
-  CurveFloat：Layer 1 已完成收口，`/defaults` 下的事件曲线标记、默认值和前后 Infinity Extrap 路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询与 revert 烟测；随后 exact `/keys` 也已在 Layer 2 正式收口并完成真实烟测闭环，因此不需要回头重做现有 Layer 1。
-  CurveLinearColor：Layer 1 已完成收口，`/adjustments` 下的色彩调整参数路由已接入 writer，并已完成真实 apply/revert 烟测；随后 exact `/curves/r|g|b|a` 也已在 Layer 2 正式收口并完成真实烟测闭环，因此不需要回头重做现有 Layer 1。
-  MaterialParameterCollection：Layer 1 已完成收口，已有 scalar/vector 参数默认值路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询与 revert 烟测；随后 exact `/parameters` 也已在 Layer 2 正式收口并完成真实烟测闭环，因此不需要回头重做现有 Layer 1。
-  NiagaraParameterCollection：Layer 1 已完成收口，支持类型的已有参数默认值路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询与 revert 烟测；参数定义集合的增删改与命名结构调整继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  StaticMesh：Layer 1 已完成收口，既有 lightmap defaults、material slot material、socket tag/transform 与 BodySetup collision 配置路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询、revert 与导出复查烟测；socket 集合、碰撞体集合与 section/material 映射结构继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  SkeletalMesh：Layer 1 已完成收口，既有 bounds、LOD screen size、material slot material 与 mesh-owned socket 骨骼/布尔/transform 路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询、revert 与导出复查烟测；socket 集合与 material slot 集合结构仍继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  PhysicsAsset：Layer 1 已完成收口，既有 body flag/material 与 constraint collision/motion 路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询、revert 与导出复查烟测；body/constraint 集合结构仍继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  Skeleton：Layer 1 已完成收口，既有 skeleton socket 的骨骼名、布尔开关与 transform 路由已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询、revert 与导出复查烟测；随后 exact `/sockets`、`/virtual_bones`、`/animation_notifies` 与 `/compatible_skeletons` 也已在 Layer 2 正式收口并完成真实烟测闭环，因此不需要回头重做现有 Layer 1。
-  NiagaraEmitter：`/defaults/local_space`、`/defaults/determinism`、`/defaults/random_seed`、`/defaults/calculate_bounds_mode`、`/defaults/requires_persistent_ids`、`/defaults/allocation_mode`、`/defaults/pre_allocation_count` 与 `/fixed_bounds/box/min/*`、`/fixed_bounds/box/max/*` 这 13 条安全路由均已接入 writer，并已完成 inspect、dry-run、真实 apply、审计查询、revert 与导出复查烟测；脚本栈、渲染器、事件处理器和 simulation stage 结构仍继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  DataAsset 1374d49：走反射式 top-level 属性写入，当前已经是可执行 Layer 1。
-  PrimaryDataAsset 40153d9：和 DataAsset 类似，Layer 1 已成型，后续不是重写而是扩展支持范围。
-  World：Layer 1 已完成收口，`world_settings` 持久化字段和现有 `streaming_levels` 属性路由均已接入 writer；后续主要进入下一个资产类型。
-  InputMappingContext：defaults、existing mapping `setting_behavior`、existing local `player_mappable_settings` field/direct display alias、existing trigger/modifier property 路由均已接入 writer；`query_override` 继续保持 declaration-only，避免伪装成可执行写入。
-  BlackboardData：existing key metadata 与 existing `key_type` reflected property 路由均已接入 writer；exact `/keys` 已在 Layer 2 正式收口并完成真实烟测，`/parent` 继续留在 declaration-only，不需要回头重做 Layer 1。
-  BehaviorTree：`/blackboard/asset_path`、existing `/tree/.../properties/<field>`、existing `/root_decorators/<decorator>/properties/<field>` 路由均已接入 writer；树拓扑和 decorator logic 继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  StateTree：root parameters、global evaluator/task node-instance 字段、state direct fields、transition direct fields、state task/condition node-instance 字段都已接入 writer；`/bindings`、`/context_data`、`/external_data` 与状态结构编辑继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  Blueprint：defaults、variables、components、existing graph-node reflected property 路由均已接入 writer，并已完成真实 apply/revert 烟测；变量声明结构、组件结构与图拓扑编辑继续留在 Layer 2，不需要回头重做现有 Layer 1。
-  AnimSequence：当前导出里 defaults/additive/root_motion 这 11 条安全路由均已接入 writer，并已完成真实 apply/revert 烟测；`notifies`、`sync_markers`、`float_curves`、`attributes` 继续作为 Layer 2 结构块保留，不需要回头重做现有 Layer 1。
-  AnimMontage：当前导出里 defaults 下的播放速率与 Blend In/Out 这 4 条安全路由均已接入 writer，并已完成真实 apply/revert 烟测；`sections`、`slot_tracks`、`segments`、`notifies`、`sync_markers` 继续作为 Layer 2 结构块保留，不需要回头重做现有 Layer 1。
-  BlendSpace：当前导出里 defaults 与 axis_settings 下的安全路由均已接入 writer，并已完成真实 apply/revert 烟测；`samples` 继续作为 Layer 2 结构块保留，不需要回头重做现有 Layer 1。
-  AnimBlueprint：当前导出里 selected safe defaults、variables 与 existing graph-node reflected properties 路由均已接入 writer，并已完成真实 apply/revert 烟测；`animation/groups`、`animation/asset_overrides` 与状态机/AnimGraph 拓扑编辑继续作为 Layer 2 结构块保留，不需要回头重做现有 Layer 1。
-  LevelSequence：当前导出里 `/defaults/playback` 下的 playback_range、view/working_range、tick/display rate、evaluation_type、clock_source、playback_range_locked 这 13 条安全路由均已接入 writer，并已完成编译、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、审计查询、revert 与导出复查烟测；`bindings`、`tracks`、`folders`、`marked_frames` 继续作为 Layer 2 结构块保留，不需要回头重做现有 Layer 1。
-  NiagaraSystem：`/defaults` 与 `/fixed_bounds` 下的 13 条 Layer 1 安全路由现已全部接入 writer，dispatcher / exporter / three-layer model 也已对齐；本轮已把 smoke helper 从非法裸建 `UNiagaraSystem` 改为复制合法模板系统，并完成编译、`inspect_asset`、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、`get_audit(include_snapshots=true)`、`revert_audit` 与导出复查烟测。期间还补了两个回滚收口点：一是 `fixed_bounds.enabled` 现在兼容审计快照里的 `0/1` 布尔值回放，二是 warmup 写回顺序改为“先 `warmup_tick_delta` 后 `warmup_time`”，避免 Niagara 内部重算 `WarmupTickCount` 时把 `2.5s @ 0.1` 错量化成 `2.4s`。`emitters` 与 `user_parameters` 继续留在 Layer 2 结构块，不需要回头重做现有 Layer 1。
-  NiagaraEmitter：`/defaults` 与 `/fixed_bounds` 下的 13 条 Layer 1 安全路由现已全部接入 writer，dispatcher / exporter / three-layer model 也已对齐；本轮新增了专用 writer，并把 smoke helper 固化为复制合法模板发射器 `/Niagara/DefaultAssets/Templates/Emitters/SimpleSpriteBurst.SimpleSpriteBurst`，随后完成编译、`inspect_asset`、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、`get_audit(include_snapshots=true)`、`revert_audit` 与导出复查烟测。期间还补了一个预览链路收口点：`fixed_bounds` 的 preview snapshot 现在会写回真实顶层块，而不是误写到 `box/min` 子对象里，因此 `preview_diff`、按层审计摘要和真实 live 结果已经完全对齐；`scripts`、`dependencies`、`renderers`、`event_handlers`、`simulation_stages` 继续留在 Layer 2 结构块，不需要回头重做现有 Layer 1。
-  Material：`/defaults`、`/usage`、`/graph/root_inputs/*/constant` 与 `existing /graph/expressions/*/properties/*` 这 4 组 Layer 1 安全路由现已全部接入 writer，dispatcher / exporter / three-layer model 也已对齐；本轮新增了专用 writer，并把 smoke helper 固化为复制合法模板材质 `M_PrototypeGrid`，在缺失项目模板时回退到 `/Engine/BasicShapes/BasicShapeMaterial`，随后完成编译、`inspect_asset`、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、`get_audit(include_snapshots=true)`、`revert_audit` 与导出复查烟测。期间还补了一个导出链路收口点：材质表达式现在会稳定导出 `properties` 对象，因此 `preview_diff`、按层审计摘要和真实 live 结果已经完全对齐；`parameters`、表达式集合、连线、注释块与函数调用拓扑继续留在 Layer 2 结构块，不需要回头重做现有 Layer 1。
-  MaterialFunction：`/defaults`、`/interface/inputs|outputs/*/properties/*` 与 `existing /graph/expressions/*/properties/*` 这 4 组 Layer 1 安全路由现已全部接入 writer，dispatcher / exporter / three-layer model 也已对齐；本轮新增了专用 writer，并把 smoke helper 固化为复制合法模板函数 `/Engine/Functions/Engine_MaterialFunctions02/Utility/MakeFloat2.MakeFloat2`，缺失时回退到 `/Engine/Functions/Engine_MaterialFunctions01/Vectors/MF_RotateVector_90.MF_RotateVector_90`，随后完成编译、`inspect_asset`、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、`get_audit(include_snapshots=true)`、`revert_audit` 与导出复查烟测。期间还补了两个收口点：接口节点路由现在按 `/interface` 根稳定分发，且快照选择器不再把 GUID 错当数组索引，因此输入输出节点与普通表达式的 `properties` 导出块、writer、审计快照和回滚链已经完全对齐；`parameters`、输入输出定义集合、表达式图拓扑与函数调用拓扑继续留在 Layer 2 结构块，不需要回头重做现有 Layer 1。
-  ControlRigBlueprint：`/defaults/preview_mesh|item_type_display_name|custom_thumbnail`、`/defaults/runtime_settings/*`、`/defaults/compile_settings/*`、`/defaults/graph_display_settings/*`、`/variables/<variable>/default_value`、`/hierarchy/elements/*/(local|global|initial_*)_transform`、`/hierarchy/elements/*/curve_value` 与 `existing /hierarchy/elements/*/control/*` 路由现已全部接入专用 writer，dispatcher / exporter / three-layer model 也已对齐；本轮新增了专用 writer，并把 smoke helper 固化为复制合法模板 Rig、自动补建 `Control(SmokeControl)` 控制器样本，随后完成编译、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、`get_audit(include_snapshots=true)`、`revert_audit` 与导出复查烟测。真实烟测已覆盖 `item_type_display_name`、`ShouldDoIKTrace.default_value`、`Curve(applyHipfireOverridePose).curve_value`、`Bone(ankle_bck_l).local_transform`、`Control(SmokeControl).control.shape_name` 与 `Control(SmokeControl).control.current_value` 六条 Layer 1 路由；`modules` 与 RigVM 图结构继续留在 Layer 2 结构块，不需要回头重做现有 Layer 1。

**B 类：历史上已经有较强写能力，但三层模型下还没完全统一收口**

-  WidgetBlueprint：`2026-03-25` 已完成 Layer 1 收口，`/defaults/palette_category`、`/defaults/can_call_initialized_without_player_context`、`/variables/<variable>/default_value`、`/widget_tree/widgets/<widget>/properties/...`、`/widget_tree/widgets/<widget>/slot/properties/...` 已全部接入 writer，并完成 `inspect_asset`、根级 `dry_run=true` 协议格式下的 dry-run、真实 apply、`get_audit(include_snapshots=true)`、`revert_audit` 与导出复查烟测；真实烟测覆盖了 `palette_category`、`TrackInput.default_value`、`Container.WidthOverride`、`Container.slot.HorizontalAlignment` 与 `Container.slot.Padding.Left` 五条 Layer 1 路由。`defaults` 里的 `has_latent_actions`、`has_animations`、`class_requires_native_tick`、`root_widget_name` 仍是只读导出项；结构层如 widget_tree 增删改排布、绑定、动画结构和图结构仍未接通，因此继续留在 B 类等待 Layer 2 统一结构收口。

**C 类：此前的“部分完成资产”已全部补完，当前为空**


**D 类：当前已清空**

-  `ControlRigBlueprint` 已于 `2026-03-25` 完成 Layer 1 收口并转入 A 类“已可稳定执行”状态。

基于 Layer1层工程文档.md 和当前代码状态，最快路线不是“按文档顺序全铺开”，而是“先把已经半接通的资产收口，再做最便宜的新资产，最后再碰图资产”。

## 当前唯一开发顺序

以下顺序是当前继续开发时唯一采用的排期顺序。  
三层矩阵文档里的“推荐初始化顺序”只保留为建模优先级参考，不再作为当前排期来源。

推荐路线

冻结 A 类
当前 C 类已清空
再收口 B 类
最后开 D 类
这样最快，因为：

A 类已经基本成型，再动收益很低。
C 类当前已经补完，不再作为独立排期桶。
B 类虽然复杂，但已经有历史写能力，属于“统一收口”而不是从零开始。
D 类里很多资产还只有声明，直接做会分散精力。
具体执行顺序

第一批，最快见效组：World -> InputAction -> InputMappingContext -> BlackboardData -> BehaviorTree -> StateTree
第二批，同模块复用组：AnimSequence -> AnimMontage -> BlendSpace
第三批，高价值但需要统一的蓝图组：Blueprint -> AnimBlueprint -> WidgetBlueprint
第四批，简单新开组：CurveLinearColor -> MaterialParameterCollection -> NiagaraParameterCollection
第五批，中等复杂资源组：StaticMesh -> SkeletalMesh -> PhysicsAsset -> Skeleton
第六批，重型图/系统资产组：LevelSequence -> NiagaraSystem -> NiagaraEmitter -> Material -> MaterialFunction -> ControlRigBlueprint
当前执行位置：`WidgetBlueprint` 已完成提交前复查，Layer 1 writer 收口阶段已经全部完成；下一阶段不再新增 Layer 1 writer，而是切换到 B 类统一结构收口与 Layer 2 结构 writer。
这条路线的关键原则

现在不要碰 Layer 2，先把所有资产的 Layer 1 做完整。
每做完一个资产，就同时补 4 件事：active routes、layer_summary、审计快照、回滚烟测。
若该资产当前只能做到“烟测保留”，就必须同步补一条保留说明，写清楚为什么不能做真实烟测，以及后续怎样补测。
继续保持“一种资产一次提交”，不要把多个资产搅在一个提交里。
只有在多个资产明显共用同一套 helper 时，才允许先插一个小的基础设施提交，否则就跟着第一个资产一起落地。
如果按这条路线走，第一阶段的最优目标

当前已经完成 C 类清零，系统里大多数常见可编辑资产已经进入“可稳定写、可审计、可回滚”的状态。
下一阶段不再继续新增 Layer 1 writer，而是回到 B 类统一结构收口与 Layer 2 结构 writer 阶段。
