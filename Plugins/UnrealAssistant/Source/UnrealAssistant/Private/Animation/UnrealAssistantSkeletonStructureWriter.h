#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class USkeleton;

namespace UnrealAssistant
{
namespace SkeletonStructure
{
	bool HasExactStructureRoute(const FString& PatchPath);
	const TCHAR* GetStructurePatchHint();

	bool ExecutePatch(
		const FAssetData& AssetData,
		USkeleton* Skeleton,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
}
}
