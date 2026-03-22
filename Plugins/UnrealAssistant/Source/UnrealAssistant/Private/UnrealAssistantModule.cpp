#include "UnrealAssistantModule.h"

#include "Framework/Docking/TabManager.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"

#include "Application/UnrealAssistantService.h"
#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "Settings/UnrealAssistantSettings.h"
#include "Transport/UnrealAssistantHttpServer.h"
#include "UI/SUnrealAssistantConsole.h"
#include "UnrealAssistantLog.h"

#define LOCTEXT_NAMESPACE "FUnrealAssistantModule"

DEFINE_LOG_CATEGORY(LogUnrealAssistant);

IMPLEMENT_MODULE(FUnrealAssistantModule, UnrealAssistant)

FUnrealAssistantModule& FUnrealAssistantModule::Get()
{
	return FModuleManager::LoadModuleChecked<FUnrealAssistantModule>(TEXT("UnrealAssistant"));
}

bool FUnrealAssistantModule::IsAvailable()
{
	return FModuleManager::Get().IsModuleLoaded(TEXT("UnrealAssistant"));
}

void FUnrealAssistantModule::StartupModule()
{
	Service = MakeShared<FUnrealAssistantService>();
	HttpServer = MakeShared<FUnrealAssistantHttpServer>(Service.ToSharedRef());

	const UUnrealAssistantSettings* Settings = GetDefault<UUnrealAssistantSettings>();
	Service->SetRecentRequestLimit(Settings->RecentRequestLimit);

	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(
		UnrealAssistant::Protocol::ConsoleTabName,
		FOnSpawnTab::CreateRaw(this, &FUnrealAssistantModule::SpawnConsoleTab))
		.SetDisplayName(LOCTEXT("ConsoleTabTitle", "UnrealAssistant Console"))
		.SetMenuType(ETabSpawnerMenuType::Hidden);

	if (Settings->bEnableDebugTab)
	{
		ToolMenusStartupHandle = UToolMenus::RegisterStartupCallback(
			FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FUnrealAssistantModule::RegisterMenus));
	}

	if (Settings->bAutoStartHttpServer)
	{
		StartHttpServer();
	}
}

void FUnrealAssistantModule::ShutdownModule()
{
	if (ToolMenusStartupHandle.IsValid())
	{
		UToolMenus::UnRegisterStartupCallback(ToolMenusStartupHandle);
		UToolMenus::UnregisterOwner(this);
	}

	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(UnrealAssistant::Protocol::ConsoleTabName);

	StopHttpServer();
	HttpServer.Reset();
	Service.Reset();
}

bool FUnrealAssistantModule::StartHttpServer()
{
	if (!HttpServer.IsValid() || !Service.IsValid())
	{
		return false;
	}

	const UUnrealAssistantSettings* Settings = GetDefault<UUnrealAssistantSettings>();
	Service->SetRecentRequestLimit(Settings->RecentRequestLimit);
	return HttpServer->Start(*Settings);
}

void FUnrealAssistantModule::StopHttpServer()
{
	if (HttpServer.IsValid())
	{
		HttpServer->Stop();
	}
}

bool FUnrealAssistantModule::IsHttpServerRunning() const
{
	return HttpServer.IsValid() && HttpServer->IsRunning();
}

uint32 FUnrealAssistantModule::GetHttpServerPort() const
{
	if (HttpServer.IsValid() && HttpServer->GetPort() > 0)
	{
		return HttpServer->GetPort();
	}

	return static_cast<uint32>(GetDefault<UUnrealAssistantSettings>()->HttpPort);
}

FString FUnrealAssistantModule::GetHttpBindAddress() const
{
	if (HttpServer.IsValid() && !HttpServer->GetBindAddress().IsEmpty())
	{
		return HttpServer->GetBindAddress();
	}

	return GetDefault<UUnrealAssistantSettings>()->HttpBindAddress;
}

FString FUnrealAssistantModule::BuildStatusSummaryText() const
{
	const UUnrealAssistantSettings* Settings = GetDefault<UUnrealAssistantSettings>();
	return FString::Printf(
		TEXT("HTTP Server: %s\nBind Address: %s\nPort: %u\nAuth Token Required: %s\nRecent Request Limit: %d\nUptime: %.1f seconds"),
		IsHttpServerRunning() ? TEXT("Running") : TEXT("Stopped"),
		*GetHttpBindAddress(),
		GetHttpServerPort(),
		Settings->bRequireAuthToken ? TEXT("Yes") : TEXT("No"),
		Settings->RecentRequestLimit,
		Service.IsValid() ? Service->GetUptimeSeconds() : 0.0);
}

FString FUnrealAssistantModule::BuildRecentRequestsText() const
{
	return Service.IsValid() ? Service->BuildRecentRequestsText() : TEXT("Service unavailable.");
}

void FUnrealAssistantModule::RegisterMenus()
{
	FToolMenuOwnerScoped OwnerScoped(this);

	UToolMenu* Menu = UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Window"));
	FToolMenuSection& Section = Menu->FindOrAddSection(TEXT("WindowLayout"));
	Section.AddMenuEntry(
		TEXT("OpenUnrealAssistantConsole"),
		LOCTEXT("OpenConsoleLabel", "UnrealAssistant Console"),
		LOCTEXT("OpenConsoleToolTip", "Open the UnrealAssistant machine interface console."),
		FSlateIcon(),
		FUIAction(FExecuteAction::CreateRaw(this, &FUnrealAssistantModule::OpenConsoleTab)));
}

void FUnrealAssistantModule::OpenConsoleTab()
{
	FGlobalTabmanager::Get()->TryInvokeTab(UnrealAssistant::Protocol::ConsoleTabName);
}

TSharedRef<SDockTab> FUnrealAssistantModule::SpawnConsoleTab(const FSpawnTabArgs& Args)
{
	return SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		[
			SNew(SUnrealAssistantConsole)
		];
}

#undef LOCTEXT_NAMESPACE
