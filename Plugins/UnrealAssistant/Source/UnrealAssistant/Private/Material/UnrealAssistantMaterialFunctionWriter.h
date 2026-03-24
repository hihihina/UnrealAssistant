#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UMaterialFunction;

class FUnrealAssistantMaterialFunctionWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UMaterialFunction* MaterialFunction,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
