#pragma once

#include "CoreMinimal.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"

struct FAssetData;
class UTextureRenderTarget2D;

class FUnrealAssistantTextureRenderTarget2DWriter
{
public:
	static bool ExecutePatch(
		const FAssetData& AssetData,
		UTextureRenderTarget2D* RenderTarget,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult);
};
