#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UDataAsset;

class FUnrealAssistantDataAssetWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UDataAsset* DataAsset,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
