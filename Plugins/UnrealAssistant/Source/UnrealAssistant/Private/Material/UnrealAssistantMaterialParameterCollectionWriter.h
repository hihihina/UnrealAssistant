#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UMaterialParameterCollection;

class FUnrealAssistantMaterialParameterCollectionWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UMaterialParameterCollection* Collection,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
