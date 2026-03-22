#pragma once

#include "CoreMinimal.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

struct FAssetData;
class UObject;

struct FUnrealAssistantAssetExportResult
{
	FString AssetType;
	FString ExportMode;
	FString Json;
};

class FUnrealAssistantAssetExporter
{
public:
	static bool Export(
		const FAssetData& AssetData,
		UObject* Asset,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError);
};
