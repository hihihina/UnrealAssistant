#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UStaticMesh;

class FUnrealAssistantStaticMeshWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UStaticMesh* StaticMesh,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
