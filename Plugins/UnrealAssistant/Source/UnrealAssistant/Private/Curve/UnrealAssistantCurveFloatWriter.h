#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UCurveFloat;

class FUnrealAssistantCurveFloatWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UCurveFloat* CurveFloat,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
