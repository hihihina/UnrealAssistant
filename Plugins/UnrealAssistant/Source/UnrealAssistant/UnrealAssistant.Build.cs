using UnrealBuildTool;

public class UnrealAssistant : ModuleRules
{
	public UnrealAssistant(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"AssetRegistry",
				"Core",
				"CoreUObject",
				"ControlRig",
				"ControlRigDeveloper",
				"DeveloperSettings",
				"Engine",
				"HTTPServer",
				"Json",
				"MovieScene",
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
