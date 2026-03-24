#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class USkeleton;

class FUnrealAssistantSkeletonWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		USkeleton* Skeleton,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
