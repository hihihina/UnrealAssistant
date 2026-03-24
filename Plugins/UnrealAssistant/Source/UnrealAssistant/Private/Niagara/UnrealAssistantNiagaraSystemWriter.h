#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UNiagaraSystem;

class FUnrealAssistantNiagaraSystemWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UNiagaraSystem* NiagaraSystem,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
