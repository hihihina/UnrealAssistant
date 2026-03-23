#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

struct FAssetData;
class UBlueprint;

struct FUnrealAssistantPatchOperation
{
	FString Op;
	FString Path;
	TSharedPtr<FJsonValue> Value;
};

struct FUnrealAssistantBlueprintPatchResult
{
	TSharedPtr<FJsonObject> BeforeSnapshot;
	TSharedPtr<FJsonObject> AfterPreviewSnapshot;
	TSharedPtr<FJsonObject> AfterSnapshot;
	TSharedPtr<FJsonObject> PreviewDiff;
	TSharedPtr<FJsonObject> CompileResult;
	TSharedPtr<FJsonObject> SaveResult;
	TArray<FUnrealAssistantCommandError> Errors;
	TArray<FString> Warnings;
	int32 RequestedOperationCount = 0;
	int32 PlannedChangeCount = 0;
};

class FUnrealAssistantBlueprintWriter
{
public:
	static bool ExportBridgeSnapshot(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		TSharedPtr<FJsonObject>& OutSnapshot,
		FUnrealAssistantCommandError& OutError);

	static bool ExecutePatch(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantBlueprintPatchResult& OutResult);

	static bool RestoreSnapshot(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& TargetSnapshot,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantBlueprintPatchResult& OutResult);
};
