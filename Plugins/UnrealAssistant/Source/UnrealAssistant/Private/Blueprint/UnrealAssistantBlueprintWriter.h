#pragma once

#include "CoreMinimal.h"
#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UBlueprint;

class FUnrealAssistantBlueprintWriter
{
public:
	static bool ExportBridgeSnapshot(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		TSharedPtr<FJsonObject>& OutSnapshot,
		FUnrealAssistantCommandError& OutError);

	static bool ExecutePatch(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantBlueprintPatchResult& OutResult);

	static bool RestoreSnapshot(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& TargetSnapshot,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantBlueprintPatchResult& OutResult);
};
