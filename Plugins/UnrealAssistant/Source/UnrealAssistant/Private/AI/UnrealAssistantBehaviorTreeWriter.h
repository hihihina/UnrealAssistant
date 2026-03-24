#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UBehaviorTree;

class FUnrealAssistantBehaviorTreeWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UBehaviorTree* BehaviorTree,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
