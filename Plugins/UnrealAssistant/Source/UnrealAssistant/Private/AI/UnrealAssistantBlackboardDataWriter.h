#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UBlackboardData;

class FUnrealAssistantBlackboardDataWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UBlackboardData* BlackboardData,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
