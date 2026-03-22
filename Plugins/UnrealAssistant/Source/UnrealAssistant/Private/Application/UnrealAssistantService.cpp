#include "Application/UnrealAssistantService.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/ARFilter.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonValue.h"
#include "Export/UnrealAssistantAssetExporter.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/DateTime.h"
#include "Misc/EngineVersion.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/TopLevelAssetPath.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "UnrealAssistantModule.h"

namespace
{
	const FString BlueprintAssetClass = TEXT("/Script/Engine.Blueprint");
	const FString AnimMontageAssetClass = TEXT("/Script/Engine.AnimMontage");

	bool TryConvertJsonValueToString(const TSharedPtr<FJsonValue>& JsonValue, FString& OutValue)
	{
		if (!JsonValue.IsValid())
		{
			return false;
		}

		switch (JsonValue->Type)
		{
		case EJson::String:
			OutValue = JsonValue->AsString();
			return true;

		case EJson::Number:
			OutValue = LexToString(JsonValue->AsNumber());
			return true;

		case EJson::Boolean:
			OutValue = JsonValue->AsBool() ? TEXT("true") : TEXT("false");
			return true;

		default:
			return false;
		}
	}

	bool ReadStringArrayField(
		const TSharedPtr<FJsonObject>& Payload,
		const TCHAR* FieldName,
		TArray<FString>& OutValues,
		FUnrealAssistantCommandError& OutError)
	{
		const TArray<TSharedPtr<FJsonValue>>* JsonValues = nullptr;
		if (!Payload.IsValid() || !Payload->TryGetArrayField(FieldName, JsonValues))
		{
			return true;
		}

		for (const TSharedPtr<FJsonValue>& JsonValue : *JsonValues)
		{
			FString Value;
			if (!JsonValue.IsValid() || !JsonValue->TryGetString(Value))
			{
				OutError.Code = TEXT("INVALID_REQUEST");
				OutError.Message = FString::Printf(TEXT("Payload field '%s' must be an array of strings."), FieldName);
				OutError.Path = FieldName;
				OutError.Hint = TEXT("Check the JSON payload field types.");
				return false;
			}

			OutValues.Add(Value);
		}

		return true;
	}

	bool ReadStringMapField(
		const TSharedPtr<FJsonObject>& Payload,
		const TCHAR* FieldName,
		TArray<TPair<FName, FString>>& OutValues,
		FUnrealAssistantCommandError& OutError)
	{
		const TSharedPtr<FJsonObject>* JsonObject = nullptr;
		if (!Payload.IsValid() || !Payload->TryGetObjectField(FieldName, JsonObject) || JsonObject == nullptr || !JsonObject->IsValid())
		{
			return true;
		}

		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*JsonObject)->Values)
		{
			FString Value;
			if (!TryConvertJsonValueToString(Pair.Value, Value))
			{
				OutError.Code = TEXT("INVALID_REQUEST");
				OutError.Message = FString::Printf(TEXT("Payload field '%s.%s' must be a string, number or boolean."), FieldName, *Pair.Key);
				OutError.Path = FString::Printf(TEXT("%s.%s"), FieldName, *Pair.Key);
				OutError.Hint = TEXT("Use a flat JSON object of tag names to scalar values.");
				return false;
			}

			OutValues.Emplace(*Pair.Key, MoveTemp(Value));
		}

		return true;
	}

	bool TryReadRequiredStringField(
		const TSharedPtr<FJsonObject>& Payload,
		const TCHAR* FieldName,
		FString& OutValue,
		FUnrealAssistantCommandError& OutError)
	{
		if (!Payload.IsValid() || !Payload->TryGetStringField(FieldName, OutValue) || OutValue.IsEmpty())
		{
			OutError.Code = TEXT("INVALID_REQUEST");
			OutError.Message = FString::Printf(TEXT("Payload field '%s' is required and must be a non-empty string."), FieldName);
			OutError.Path = FieldName;
			OutError.Hint = TEXT("Provide the asset path returned by list_assets.");
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonObject> MakeTagSummary(const FAssetData& AssetData)
	{
		TArray<TPair<FString, FString>> SortedTags;
		AssetData.EnumerateTags([&SortedTags](const TPair<FName, FAssetTagValueRef>& TagPair)
		{
			SortedTags.Emplace(TagPair.Key.ToString(), TagPair.Value.AsString());
		});

		Algo::Sort(SortedTags, [](const TPair<FString, FString>& Left, const TPair<FString, FString>& Right)
		{
			return Left.Key < Right.Key;
		});

		TSharedPtr<FJsonObject> TagsObject = MakeShared<FJsonObject>();
		for (const TPair<FString, FString>& TagPair : SortedTags)
		{
			TagsObject->SetStringField(TagPair.Key, TagPair.Value);
		}

		return TagsObject;
	}

	void AddStringArrayField(const TSharedPtr<FJsonObject>& JsonObject, const TCHAR* FieldName, const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> JsonValues;
		JsonValues.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			JsonValues.Add(MakeShared<FJsonValueString>(Value));
		}

		JsonObject->SetArrayField(FieldName, JsonValues);
	}

	void AddAssetSummaryFields(const TSharedPtr<FJsonObject>& JsonObject, const FAssetData& AssetData)
	{
		JsonObject->SetStringField(TEXT("asset_path"), AssetData.PackageName.ToString());
		JsonObject->SetStringField(TEXT("object_path"), AssetData.GetObjectPathString());
		JsonObject->SetStringField(TEXT("asset_name"), AssetData.AssetName.ToString());
		JsonObject->SetStringField(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		JsonObject->SetStringField(TEXT("package_path"), AssetData.PackagePath.ToString());
		JsonObject->SetObjectField(TEXT("tags"), MakeTagSummary(AssetData));
	}

	void GetAssetCapabilities(
		const FAssetData& AssetData,
		bool& bOutIsSupported,
		FString& OutAssetType,
		TArray<FString>& OutSupportedExportModes,
		TArray<FString>& OutSupportedPatchRoots)
	{
		const FString AssetClass = AssetData.AssetClassPath.ToString();
		if (AssetClass == BlueprintAssetClass)
		{
			bOutIsSupported = true;
			OutAssetType = TEXT("Blueprint");
			OutSupportedExportModes = {
				UnrealAssistant::Protocol::MetadataOnlyExportMode,
				UnrealAssistant::Protocol::EditableViewExportMode,
				UnrealAssistant::Protocol::BridgeFullExportMode
			};
			OutSupportedPatchRoots = {
				TEXT("/defaults"),
				TEXT("/variables"),
				TEXT("/components")
			};
			return;
		}

		if (AssetClass == AnimMontageAssetClass)
		{
			bOutIsSupported = true;
			OutAssetType = TEXT("AnimMontage");
			OutSupportedExportModes = {
				UnrealAssistant::Protocol::MetadataOnlyExportMode,
				UnrealAssistant::Protocol::EditableViewExportMode,
				UnrealAssistant::Protocol::BridgeFullExportMode
			};
			OutSupportedPatchRoots = {
				TEXT("/defaults")
			};
			return;
		}

		bOutIsSupported = false;
		OutAssetType.Reset();
		OutSupportedExportModes.Reset();
		OutSupportedPatchRoots.Reset();
	}
}

FUnrealAssistantService::FUnrealAssistantService()
{
	StartedAtSeconds = FPlatformTime::Seconds();
}

void FUnrealAssistantService::SetRecentRequestLimit(int32 InRecentRequestLimit)
{
	RecentRequestLimit = FMath::Clamp(InRecentRequestLimit, 5, 100);
	while (RecentRequests.Num() > RecentRequestLimit)
	{
		RecentRequests.RemoveAt(0);
	}
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteRequest(const FUnrealAssistantCommandRequest& Request)
{
	FUnrealAssistantCommandRequest EffectiveRequest = Request;
	if (EffectiveRequest.RequestId.IsEmpty())
	{
		EffectiveRequest.RequestId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	}

	FUnrealAssistantCommandResponse Response;
	Response.RequestId = EffectiveRequest.RequestId;

	if (EffectiveRequest.Command.IsEmpty())
	{
		Response.Summary = TEXT("Request missing command.");
		Response.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("Request body is missing a command field."),
			FString(),
			FString(),
			TEXT("Use the ping command to verify the plugin is running.")
		});
		RecordRequest(TEXT("<missing>"), Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::PingCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecutePing(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::ListAssetsCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteListAssets(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::InspectAssetCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteInspectAsset(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::ExportAssetJsonCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteExportAssetJson(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	Response.Summary = FString::Printf(TEXT("Unsupported command: %s"), *EffectiveRequest.Command);
	Response.Errors.Add({
		TEXT("INVALID_REQUEST"),
		Response.Summary,
		FString(),
		FString(),
		TEXT("Call ping to see the currently supported commands.")
	});
	RecordRequest(EffectiveRequest.Command, Response);
	return Response;
}

FString FUnrealAssistantService::BuildRecentRequestsText() const
{
	if (RecentRequests.IsEmpty())
	{
		return TEXT("No requests have been processed yet.");
	}

	FString Output;
	for (int32 Index = RecentRequests.Num() - 1; Index >= 0; --Index)
	{
		const FUnrealAssistantRecentRequest& Entry = RecentRequests[Index];
		Output += FString::Printf(
			TEXT("[%s] %s | %s | %s\n"),
			*Entry.TimestampUtc.ToString(TEXT("%H:%M:%S")),
			*Entry.Command,
			Entry.bSuccess ? TEXT("success") : TEXT("failed"),
			*Entry.Summary);
	}

	Output.RemoveFromEnd(TEXT("\n"));
	return Output;
}

double FUnrealAssistantService::GetUptimeSeconds() const
{
	return FMath::Max(0.0, FPlatformTime::Seconds() - StartedAtSeconds);
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecutePing(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;
	Response.bSuccess = true;
	Response.Summary = TEXT("UnrealAssistant is running.");

	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UnrealAssistant"));
	const FString PluginVersion = Plugin.IsValid() ? Plugin->GetDescriptor().VersionName : TEXT("unknown");
	const FUnrealAssistantModule& Module = FUnrealAssistantModule::Get();

	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::PingCommand);
	Response.Result->SetStringField(TEXT("engine_version"), FEngineVersion::Current().ToString());
	Response.Result->SetStringField(TEXT("project_name"), FApp::GetProjectName());
	Response.Result->SetStringField(TEXT("plugin_version"), PluginVersion);
	Response.Result->SetStringField(TEXT("service_mode"), Module.IsHttpServerRunning() ? TEXT("editor_http") : TEXT("editor"));
	Response.Result->SetBoolField(TEXT("server_running"), Module.IsHttpServerRunning());
	Response.Result->SetNumberField(TEXT("http_port"), static_cast<double>(Module.GetHttpServerPort()));
	Response.Result->SetStringField(TEXT("bind_address"), Module.GetHttpBindAddress());
	Response.Result->SetNumberField(TEXT("uptime_seconds"), GetUptimeSeconds());

	TArray<TSharedPtr<FJsonValue>> AvailableCommands;
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::PingCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::ListAssetsCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::InspectAssetCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::ExportAssetJsonCommand));
	Response.Result->SetArrayField(TEXT("available_commands"), AvailableCommands);

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteListAssets(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	FUnrealAssistantCommandError ValidationError;
	TArray<FString> PackageRoots;
	TArray<FString> ClassPaths;
	TArray<TPair<FName, FString>> TagFilters;
	if (!ReadStringArrayField(Request.Payload, TEXT("package_roots"), PackageRoots, ValidationError) ||
		!ReadStringArrayField(Request.Payload, TEXT("class_paths"), ClassPaths, ValidationError) ||
		!ReadStringMapField(Request.Payload, TEXT("tags"), TagFilters, ValidationError))
	{
		Response.Summary = TEXT("list_assets payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	FString NameContains;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetStringField(TEXT("name_contains"), NameContains);
	}

	bool bRecursive = true;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetBoolField(TEXT("recursive"), bRecursive);
	}

	double LimitValue = 100.0;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetNumberField(TEXT("limit"), LimitValue);
	}

	const int32 Limit = FMath::Clamp(FMath::RoundToInt(LimitValue), 1, 2000);

	FARFilter Filter;
	Filter.bRecursivePaths = bRecursive;
	for (const FString& PackageRoot : PackageRoots)
	{
		Filter.PackagePaths.Add(*PackageRoot);
	}

	for (const FString& ClassPath : ClassPaths)
	{
		const FTopLevelAssetPath AssetClassPath(ClassPath);
		if (!AssetClassPath.IsValid())
		{
			Response.Summary = TEXT("list_assets payload validation failed.");
			Response.Errors.Add({
				TEXT("INVALID_REQUEST"),
				FString::Printf(TEXT("Class path '%s' is not a valid top level asset path."), *ClassPath),
				FString(),
				TEXT("class_paths"),
				TEXT("Use values such as /Script/Engine.Blueprint or /Script/Engine.AnimMontage.")
			});
			return Response;
		}

		Filter.ClassPaths.Add(AssetClassPath);
	}

	for (const TPair<FName, FString>& TagFilter : TagFilters)
	{
		Filter.TagsAndValues.Add(TagFilter.Key, TagFilter.Value);
	}

	TArray<FAssetData> Assets;
	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	AssetRegistryModule.Get().GetAssets(Filter, Assets);

	if (!NameContains.IsEmpty())
	{
		Assets = Assets.FilterByPredicate([&NameContains](const FAssetData& AssetData)
		{
			return AssetData.AssetName.ToString().Contains(NameContains, ESearchCase::IgnoreCase);
		});
	}

	Algo::Sort(Assets, [](const FAssetData& Left, const FAssetData& Right)
	{
		if (Left.PackageName == Right.PackageName)
		{
			return Left.AssetName.LexicalLess(Right.AssetName);
		}

		return Left.PackageName.LexicalLess(Right.PackageName);
	});

	const bool bWasTruncated = Assets.Num() > Limit;
	if (bWasTruncated)
	{
		Assets.SetNum(Limit);
	}

	TArray<TSharedPtr<FJsonValue>> Items;
	Items.Reserve(Assets.Num());
	for (const FAssetData& AssetData : Assets)
	{
		TSharedPtr<FJsonObject> AssetObject = MakeShared<FJsonObject>();
		AddAssetSummaryFields(AssetObject, AssetData);
		Items.Add(MakeShared<FJsonValueObject>(AssetObject));
	}

	Response.bSuccess = true;
	Response.Summary = FString::Printf(TEXT("Listed %d assets."), Assets.Num());
	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::ListAssetsCommand);
	Response.Result->SetBoolField(TEXT("recursive"), bRecursive);
	Response.Result->SetNumberField(TEXT("limit"), Limit);
	Response.Result->SetBoolField(TEXT("truncated"), bWasTruncated);
	Response.Result->SetNumberField(TEXT("count"), Assets.Num());
	Response.Result->SetArrayField(TEXT("items"), Items);

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteInspectAsset(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	FString AssetPath;
	FUnrealAssistantCommandError ValidationError;
	if (!TryReadRequiredStringField(Request.Payload, TEXT("asset_path"), AssetPath, ValidationError))
	{
		Response.Summary = TEXT("inspect_asset payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	FAssetData AssetData;
	FUnrealAssistantCommandError ResolveError;
	if (!TryResolveAssetData(AssetPath, AssetData, ResolveError))
	{
		Response.Summary = TEXT("inspect_asset failed to resolve the requested asset.");
		Response.Errors.Add(ResolveError);
		return Response;
	}

	bool bIsSupported = false;
	FString AssetType;
	TArray<FString> SupportedExportModes;
	TArray<FString> SupportedPatchRoots;
	GetAssetCapabilities(AssetData, bIsSupported, AssetType, SupportedExportModes, SupportedPatchRoots);

	Response.bSuccess = true;
	Response.Summary = FString::Printf(TEXT("Inspected asset %s."), *AssetData.AssetName.ToString());
	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::InspectAssetCommand);
	AddAssetSummaryFields(Response.Result, AssetData);
	Response.Result->SetBoolField(TEXT("is_supported"), bIsSupported);
	if (!AssetType.IsEmpty())
	{
		Response.Result->SetStringField(TEXT("asset_type"), AssetType);
	}

	AddStringArrayField(Response.Result, TEXT("supported_export_modes"), SupportedExportModes);
	AddStringArrayField(Response.Result, TEXT("supported_patch_roots"), SupportedPatchRoots);

	if (bIsSupported)
	{
		TSharedPtr<FJsonObject> CapabilitiesObject = MakeShared<FJsonObject>();
		CapabilitiesObject->SetBoolField(TEXT("can_export"), true);
		CapabilitiesObject->SetBoolField(TEXT("can_patch"), true);
		AddStringArrayField(CapabilitiesObject, TEXT("supported_export_modes"), SupportedExportModes);
		AddStringArrayField(CapabilitiesObject, TEXT("supported_patch_roots"), SupportedPatchRoots);
		Response.Result->SetObjectField(TEXT("capabilities"), CapabilitiesObject);
	}

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteExportAssetJson(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	FString AssetPath;
	FUnrealAssistantCommandError ValidationError;
	if (!TryReadRequiredStringField(Request.Payload, TEXT("asset_path"), AssetPath, ValidationError))
	{
		Response.Summary = TEXT("export_asset_json payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	FString ExportMode = UnrealAssistant::Protocol::BridgeFullExportMode;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetStringField(TEXT("export_mode"), ExportMode);
	}
	ExportMode = ExportMode.TrimStartAndEnd().ToLower();
	if (ExportMode.IsEmpty())
	{
		ExportMode = UnrealAssistant::Protocol::BridgeFullExportMode;
	}

	FAssetData AssetData;
	FUnrealAssistantCommandError ResolveError;
	if (!TryResolveAssetData(AssetPath, AssetData, ResolveError))
	{
		Response.Summary = TEXT("export_asset_json failed to resolve the requested asset.");
		Response.Errors.Add(ResolveError);
		return Response;
	}

	UObject* Asset = AssetData.GetAsset();
	if (Asset == nullptr)
	{
		Response.Summary = TEXT("export_asset_json could not load the requested asset.");
		Response.Errors.Add({
			TEXT("ASSET_LOAD_FAILED"),
			FString::Printf(TEXT("Asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
			AssetData.PackageName.ToString(),
			TEXT("asset_path"),
			TEXT("Open the asset in the editor once or make sure it compiles cleanly, then retry.")
		});
		return Response;
	}

	FUnrealAssistantAssetExportResult ExportResult;
	FUnrealAssistantCommandError ExportError;
	if (!FUnrealAssistantAssetExporter::Export(AssetData, Asset, ExportMode, ExportResult, ExportError))
	{
		Response.Summary = TEXT("export_asset_json failed.");
		Response.Errors.Add(ExportError);
		return Response;
	}

	Response.bSuccess = true;
	Response.Summary = FString::Printf(TEXT("Exported %s as %s."), *AssetData.AssetName.ToString(), *ExportResult.ExportMode);
	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::ExportAssetJsonCommand);
	AddAssetSummaryFields(Response.Result, AssetData);
	Response.Result->SetStringField(TEXT("asset_type"), ExportResult.AssetType);
	Response.Result->SetStringField(TEXT("export_mode"), ExportResult.ExportMode);
	Response.Result->SetStringField(TEXT("export_json"), ExportResult.Json);

	return Response;
}

bool FUnrealAssistantService::TryResolveAssetData(const FString& AssetPath, FAssetData& OutAssetData, FUnrealAssistantCommandError& OutError) const
{
	if (AssetPath.IsEmpty())
	{
		OutError.Code = TEXT("INVALID_REQUEST");
		OutError.Message = TEXT("Asset path is required.");
		OutError.Path = TEXT("asset_path");
		OutError.Hint = TEXT("Use the asset_path returned by list_assets.");
		return false;
	}

	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

	auto TryResolveObjectPath = [&AssetRegistry, &OutAssetData](const FString& ObjectPath) -> bool
	{
		const FSoftObjectPath SoftObjectPath(ObjectPath);
		if (!SoftObjectPath.IsValid())
		{
			return false;
		}

		OutAssetData = AssetRegistry.GetAssetByObjectPath(SoftObjectPath);
		return OutAssetData.IsValid();
	};

	if (AssetPath.Contains(TEXT(".")) && TryResolveObjectPath(AssetPath))
	{
		return true;
	}

	if (FPackageName::IsValidLongPackageName(AssetPath))
	{
		TArray<FAssetData> PackageAssets;
		if (AssetRegistry.GetAssetsByPackageName(*AssetPath, PackageAssets) && !PackageAssets.IsEmpty())
		{
			Algo::Sort(PackageAssets, [](const FAssetData& Left, const FAssetData& Right)
			{
				return Left.GetObjectPathString() < Right.GetObjectPathString();
			});
			OutAssetData = PackageAssets[0];
			return true;
		}

		const FString AssetName = FPackageName::GetLongPackageAssetName(AssetPath);
		if (!AssetName.IsEmpty())
		{
			const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *AssetPath, *AssetName);
			if (TryResolveObjectPath(ObjectPath))
			{
				return true;
			}
		}
	}

	OutError.Code = TEXT("ASSET_NOT_FOUND");
	OutError.Message = FString::Printf(TEXT("Unable to resolve asset '%s' from the Asset Registry."), *AssetPath);
	OutError.AssetPath = AssetPath;
	OutError.Path = TEXT("asset_path");
	OutError.Hint = TEXT("Use a long package path like /Game/MyFolder/MyAsset or an object path like /Game/MyFolder/MyAsset.MyAsset.");
	return false;
}

void FUnrealAssistantService::RecordRequest(const FString& Command, const FUnrealAssistantCommandResponse& Response)
{
	RecentRequests.Add({
		FDateTime::UtcNow(),
		Response.RequestId,
		Command,
		Response.bSuccess,
		Response.Summary
	});

	while (RecentRequests.Num() > RecentRequestLimit)
	{
		RecentRequests.RemoveAt(0);
	}
}
