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
				"AnimGraph",
				"AssetRegistry",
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
				"LevelSequence",
				"MovieScene",
				"MovieSceneTracks",
				"Niagara",
				"PropertyBindingUtils",
				"PropertyBindingUtilsEditor",
				"Projects",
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
