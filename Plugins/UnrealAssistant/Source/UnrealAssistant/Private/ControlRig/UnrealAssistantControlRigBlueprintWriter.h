#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UControlRigBlueprint;

class FUnrealAssistantControlRigBlueprintWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UControlRigBlueprint* ControlRigBlueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
