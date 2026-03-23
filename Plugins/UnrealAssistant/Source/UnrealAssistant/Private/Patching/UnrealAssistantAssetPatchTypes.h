#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

struct FUnrealAssistantPatchOperation
{
	FString Op;
	FString Path;
	TSharedPtr<FJsonValue> Value;
};

struct FUnrealAssistantAssetPatchResult
{
	TSharedPtr<FJsonObject> BeforeSnapshot;
	TSharedPtr<FJsonObject> AfterPreviewSnapshot;
	TSharedPtr<FJsonObject> AfterSnapshot;
	TSharedPtr<FJsonObject> PreviewDiff;
	TSharedPtr<FJsonObject> LayerSummary;
	TSharedPtr<FJsonObject> CompileResult;
	TSharedPtr<FJsonObject> SaveResult;
	TArray<FUnrealAssistantCommandError> Errors;
	TArray<FString> Warnings;
	int32 RequestedOperationCount = 0;
	int32 PlannedChangeCount = 0;
};

using FUnrealAssistantBlueprintPatchResult = FUnrealAssistantAssetPatchResult;
