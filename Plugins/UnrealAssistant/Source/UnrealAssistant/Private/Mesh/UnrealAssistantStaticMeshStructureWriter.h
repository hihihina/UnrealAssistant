#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UStaticMesh;

namespace UnrealAssistant
{
namespace StaticMeshStructure
{
	bool HasExactStructureRoute(const FString& PatchPath);
	const TCHAR* GetStructurePatchHint();

	bool ExecutePatch(
		const FAssetData& AssetData,
		UStaticMesh* StaticMesh,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
}
}
