#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UMaterial;

class FUnrealAssistantMaterialWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UMaterial* Material,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
