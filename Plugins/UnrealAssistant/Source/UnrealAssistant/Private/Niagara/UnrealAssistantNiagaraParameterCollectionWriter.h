#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UNiagaraParameterCollection;

class FUnrealAssistantNiagaraParameterCollectionWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UNiagaraParameterCollection* ParameterCollection,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
