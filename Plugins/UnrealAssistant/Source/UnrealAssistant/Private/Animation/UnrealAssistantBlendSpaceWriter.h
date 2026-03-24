#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UBlendSpace;

class FUnrealAssistantBlendSpaceWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UBlendSpace* BlendSpace,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
