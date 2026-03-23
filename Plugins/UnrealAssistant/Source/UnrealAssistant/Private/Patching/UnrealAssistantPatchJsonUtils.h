#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

struct FAssetData;
class UObject;
class UPackage;

struct FUnrealAssistantJsonPatchChange
{
	FString Op;
	FString Path;
	TSharedPtr<FJsonValue> Before;
	TSharedPtr<FJsonValue> After;
};

namespace UnrealAssistant::Patching
{
	bool TryDeserializeJsonObject(const FString& JsonText, TSharedPtr<FJsonObject>& OutJsonObject);

	bool TryExportSnapshotJsonObject(
		const FAssetData& AssetData,
		UObject* Asset,
		TSharedPtr<FJsonObject>& OutSnapshot,
		FUnrealAssistantCommandError& OutError);

	TSharedPtr<FJsonValue> CloneJsonValue(const TSharedPtr<FJsonValue>& Value);
	TSharedPtr<FJsonObject> CloneJsonObject(const TSharedPtr<FJsonObject>& Source);
	bool AreJsonValuesEqual(const TSharedPtr<FJsonValue>& Left, const TSharedPtr<FJsonValue>& Right);

	TSharedPtr<FJsonObject> BuildDiffObject(const TArray<FUnrealAssistantJsonPatchChange>& Changes);
	TSharedPtr<FJsonObject> MakeSkippedResult(const FString& Reason);
	TSharedPtr<FJsonObject> MakeSaveResult(UPackage* Package, bool bAttempted, bool bSuccess, const FString& Reason = FString());

	bool TrySaveAssetPackage(
		UObject* Asset,
		const FString& AssetLabel,
		TSharedPtr<FJsonObject>& OutSaveResult,
		FUnrealAssistantCommandError& OutError);
}
