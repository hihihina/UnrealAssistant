#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UPhysicsAsset;

namespace UnrealAssistant
{
namespace PhysicsAssetStructure
{
	bool HasExactStructureRoute(const FString& PatchPath);
	const TCHAR* GetStructurePatchHint();

	bool ExecutePatch(
		const FAssetData& AssetData,
		UPhysicsAsset* PhysicsAsset,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
}
}
