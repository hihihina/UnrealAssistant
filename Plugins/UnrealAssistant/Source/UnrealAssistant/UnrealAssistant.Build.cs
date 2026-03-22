using UnrealBuildTool;

public class UnrealAssistant : ModuleRules
{
	public UnrealAssistant(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"AIModule",
				"AssetRegistry",
				"Core",
				"CoreUObject",
				"ControlRig",
				"ControlRigDeveloper",
				"DeveloperSettings",
				"Engine",
				"GameplayTags",
				"HTTPServer",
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
				"UMGEditor"
			});
	}
}
