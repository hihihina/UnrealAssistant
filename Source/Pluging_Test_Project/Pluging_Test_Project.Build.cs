// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class Pluging_Test_Project : ModuleRules
{
	public Pluging_Test_Project(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"UMG",
			"Slate"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { });

		PublicIncludePaths.AddRange(new string[] {
			"Pluging_Test_Project",
			"Pluging_Test_Project/Variant_Platforming",
			"Pluging_Test_Project/Variant_Platforming/Animation",
			"Pluging_Test_Project/Variant_Combat",
			"Pluging_Test_Project/Variant_Combat/AI",
			"Pluging_Test_Project/Variant_Combat/Animation",
			"Pluging_Test_Project/Variant_Combat/Gameplay",
			"Pluging_Test_Project/Variant_Combat/Interfaces",
			"Pluging_Test_Project/Variant_Combat/UI",
			"Pluging_Test_Project/Variant_SideScrolling",
			"Pluging_Test_Project/Variant_SideScrolling/AI",
			"Pluging_Test_Project/Variant_SideScrolling/Gameplay",
			"Pluging_Test_Project/Variant_SideScrolling/Interfaces",
			"Pluging_Test_Project/Variant_SideScrolling/UI"
		});

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });

		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
