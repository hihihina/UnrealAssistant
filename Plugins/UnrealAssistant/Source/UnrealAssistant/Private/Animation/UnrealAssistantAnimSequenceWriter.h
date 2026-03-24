#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UAnimSequence;

class FUnrealAssistantAnimSequenceWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UAnimSequence* AnimSequence,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
