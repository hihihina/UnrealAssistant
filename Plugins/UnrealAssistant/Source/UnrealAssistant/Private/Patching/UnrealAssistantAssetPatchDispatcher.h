#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;

class FUnrealAssistantAssetPatchDispatcher
{
public:
	static bool CanPatchAsset(const FAssetData& AssetData);
	static FString GetAssetType(const FAssetData& AssetData);

	static bool ExecutePatch(
		const FAssetData& AssetData,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult,
		FUnrealAssistantCommandError& OutError);
};
