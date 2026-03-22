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
				"HTTPServer",
				"Json",
				"LevelSequence",
				"MovieScene",
				"MovieSceneTracks",
				"Niagara",
				"Projects",
				"RigVM",
				"RigVMDeveloper",
				"Slate",
				"SlateCore",
				"SubobjectDataInterface",
				"ToolMenus",
				"UMG",
				"UMGEditor"
			});
	}
}
