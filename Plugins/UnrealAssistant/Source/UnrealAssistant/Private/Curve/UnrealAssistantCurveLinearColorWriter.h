#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UCurveLinearColor;

class FUnrealAssistantCurveLinearColorWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UCurveLinearColor* CurveLinearColor,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
