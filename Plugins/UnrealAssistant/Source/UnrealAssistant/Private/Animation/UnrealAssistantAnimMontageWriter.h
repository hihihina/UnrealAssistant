#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UAnimMontage;

class FUnrealAssistantAnimMontageWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UAnimMontage* AnimMontage,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
