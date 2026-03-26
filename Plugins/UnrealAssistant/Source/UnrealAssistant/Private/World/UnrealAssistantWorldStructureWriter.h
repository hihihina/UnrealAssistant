#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UWorld;

namespace UnrealAssistant
{
namespace WorldStructure
{
	bool HasExactStructureRoute(const FString& PatchPath);
	const TCHAR* GetStructurePatchHint();

	bool ExecutePatch(
		const FAssetData& AssetData,
		UWorld* World,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
}
}
