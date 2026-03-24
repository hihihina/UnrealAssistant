#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UNiagaraEmitter;

class FUnrealAssistantNiagaraEmitterWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UNiagaraEmitter* NiagaraEmitter,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
