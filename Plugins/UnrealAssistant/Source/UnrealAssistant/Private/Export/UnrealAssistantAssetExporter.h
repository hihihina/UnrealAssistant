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

struct FUnrealAssistantWriteLayerDescriptor
{
	int32 LayerIndex = 0;
	FString LayerId;
	FString DisplayName;
	FString Status;
	FString RoutingMode;
	FString AuditMode;
	FString RollbackMode;
	TArray<FString> ScopeItems;
	TArray<FString> DeclaredRoutePatterns;
	TArray<FString> ActiveRoutePatterns;
	FString Notes;
};

struct FUnrealAssistantThreeLayerModel
{
	bool bIsInitialized = false;
	bool bHasIndependentStructureLayer = false;
	FString Status;
	FString Notes;
	TArray<FString> GlobalHardBlockedScopes;
	TArray<FUnrealAssistantWriteLayerDescriptor> Layers;
};

struct FUnrealAssistantAssetSupport
{
	bool bCanExport = false;
	bool bCanPatch = false;
	bool bSupportsThreeLayerModel = false;
	FString AssetType;
	FString ExportProfile;
	TArray<FString> SupportedExportModes;
	TArray<FString> SupportedPatchRoots;
	TArray<FString> DeclaredPatchRoots;
	FUnrealAssistantThreeLayerModel ThreeLayerModel;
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
