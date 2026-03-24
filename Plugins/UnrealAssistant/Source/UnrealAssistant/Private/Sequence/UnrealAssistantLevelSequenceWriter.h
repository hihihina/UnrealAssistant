#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class ULevelSequence;

class FUnrealAssistantLevelSequenceWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		ULevelSequence* LevelSequence,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
