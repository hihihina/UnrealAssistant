#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UMaterialInstanceConstant;

class FUnrealAssistantMaterialInstanceWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UMaterialInstanceConstant* MaterialInstance,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
