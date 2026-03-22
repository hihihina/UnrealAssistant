#include "Application/UnrealAssistantService.h"

#include "Dom/JsonValue.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/DateTime.h"
#include "Misc/EngineVersion.h"
#include "Misc/Guid.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "UnrealAssistantModule.h"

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
	Response.Result->SetArrayField(TEXT("available_commands"), AvailableCommands);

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
