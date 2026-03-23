#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UInputMappingContext;

class FUnrealAssistantInputMappingContextWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UInputMappingContext* InputMappingContext,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
