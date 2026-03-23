#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UWidgetBlueprint;

class FUnrealAssistantWidgetBlueprintWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UWidgetBlueprint* WidgetBlueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
