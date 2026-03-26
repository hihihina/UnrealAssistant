using UnrealBuildTool;

public class UnrealAssistant : ModuleRules
{
	public UnrealAssistant(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"AIModule",
				"AIGraph",
				"AnimationCore",
				"AnimGraph",
				"AssetRegistry",
				"BehaviorTreeEditor",
				"BlueprintGraph",
				"Core",
				"CoreUObject",
				"ControlRig",
				"ControlRigDeveloper",
				"DeveloperSettings",
				"EnhancedInput",
				"Engine",
				"GameplayTags",
				"HTTPServer",
				"InputCore",
				"Json",
				"JsonUtilities",
				"LevelSequence",
				"MovieScene",
				"MovieSceneTracks",
				"Niagara",
				"NiagaraEditor",
				"PhysicsCore",
				"PropertyBindingUtils",
				"PropertyBindingUtilsEditor",
				"Projects",
				"RenderCore",
				"RigVM",
				"RigVMDeveloper",
				"Slate",
				"SlateCore",
				"StateTreeEditorModule",
				"StateTreeModule",
				"SubobjectDataInterface",
				"ToolMenus",
				"UMG",
				"UMGEditor",
				"UnrealEd"
			});
	}
}
