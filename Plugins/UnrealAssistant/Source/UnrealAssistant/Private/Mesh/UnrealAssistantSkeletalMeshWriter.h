#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class USkeletalMesh;

class FUnrealAssistantSkeletalMeshWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		USkeletalMesh* SkeletalMesh,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
