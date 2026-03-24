#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UPhysicsAsset;

class FUnrealAssistantPhysicsAssetWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UPhysicsAsset* PhysicsAsset,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
