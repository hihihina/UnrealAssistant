#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UTexture2D;

class FUnrealAssistantTexture2DWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UTexture2D* Texture,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
