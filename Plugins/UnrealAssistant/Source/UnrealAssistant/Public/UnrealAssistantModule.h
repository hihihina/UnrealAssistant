#pragma once

#include "Modules/ModuleManager.h"

class FSpawnTabArgs;
class FUnrealAssistantHttpServer;
class FUnrealAssistantService;
class SDockTab;

class FUnrealAssistantModule : public IModuleInterface
{
public:
	static FUnrealAssistantModule& Get();
	static bool IsAvailable();

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	bool StartHttpServer();
	void StopHttpServer();

	bool IsHttpServerRunning() const;
	uint32 GetHttpServerPort() const;
	FString GetHttpBindAddress() const;

	FString BuildStatusSummaryText() const;
	FString BuildRecentRequestsText() const;

private:
	void RegisterMenus();
	void OpenConsoleTab();
	TSharedRef<SDockTab> SpawnConsoleTab(const FSpawnTabArgs& Args);

	FDelegateHandle ToolMenusStartupHandle;
	TSharedPtr<FUnrealAssistantService> Service;
	TSharedPtr<FUnrealAssistantHttpServer> HttpServer;
};
