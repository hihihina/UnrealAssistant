#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class USkeletalMesh;

namespace UnrealAssistant
{
namespace SkeletalMeshStructure
{
	bool HasExactStructureRoute(const FString& PatchPath);
	const TCHAR* GetStructurePatchHint();

	bool ExecutePatch(
		const FAssetData& AssetData,
		USkeletalMesh* SkeletalMesh,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
}
}
