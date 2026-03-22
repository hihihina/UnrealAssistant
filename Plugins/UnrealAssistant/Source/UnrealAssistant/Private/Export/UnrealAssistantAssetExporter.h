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

struct FUnrealAssistantAssetSupport
{
	bool bCanExport = false;
	bool bCanPatch = false;
	FString AssetType;
	FString ExportProfile;
	TArray<FString> SupportedExportModes;
	TArray<FString> SupportedPatchRoots;
};

class FUnrealAssistantAssetExporter
{
public:
	static FUnrealAssistantAssetSupport DescribeSupport(const FAssetData& AssetData);

	static bool Export(
		const FAssetData& AssetData,
		UObject* Asset,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError);
};
