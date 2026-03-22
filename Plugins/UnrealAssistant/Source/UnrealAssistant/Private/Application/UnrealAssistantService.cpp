#include "Application/UnrealAssistantService.h"

#include "Algo/Sort.h"
#include "AssetRegistry/ARFilter.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonValue.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/DateTime.h"
#include "Misc/EngineVersion.h"
#include "Misc/Guid.h"
#include "UObject/TopLevelAssetPath.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "UnrealAssistantModule.h"

namespace
{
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
	if (!ReadStringArrayField(Request.Payload, TEXT("package_roots"), PackageRoots, ValidationError) ||
		!ReadStringArrayField(Request.Payload, TEXT("class_paths"), ClassPaths, ValidationError))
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
		AssetObject->SetStringField(TEXT("asset_path"), AssetData.GetSoftObjectPath().ToString());
		AssetObject->SetStringField(TEXT("object_path"), AssetData.GetObjectPathString());
		AssetObject->SetStringField(TEXT("asset_name"), AssetData.AssetName.ToString());
		AssetObject->SetStringField(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		AssetObject->SetStringField(TEXT("package_path"), AssetData.PackagePath.ToString());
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
