#pragma once

#include "CoreMinimal.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

class FUnrealAssistantService : public TSharedFromThis<FUnrealAssistantService>
{
public:
	FUnrealAssistantService();

	void SetRecentRequestLimit(int32 InRecentRequestLimit);
	FUnrealAssistantCommandResponse ExecuteRequest(const FUnrealAssistantCommandRequest& Request);

	FString BuildRecentRequestsText() const;
	double GetUptimeSeconds() const;

private:
	FUnrealAssistantCommandResponse ExecutePing(const FUnrealAssistantCommandRequest& Request) const;
	FUnrealAssistantCommandResponse ExecuteListAssets(const FUnrealAssistantCommandRequest& Request) const;
	FUnrealAssistantCommandResponse ExecuteInspectAsset(const FUnrealAssistantCommandRequest& Request) const;
	FUnrealAssistantCommandResponse ExecuteExportAssetJson(const FUnrealAssistantCommandRequest& Request) const;
	FUnrealAssistantCommandResponse ExecuteApplyPatch(const FUnrealAssistantCommandRequest& Request) const;
	FUnrealAssistantCommandResponse ExecuteGetAudit(const FUnrealAssistantCommandRequest& Request) const;
	FUnrealAssistantCommandResponse ExecuteRevertAudit(const FUnrealAssistantCommandRequest& Request) const;
	bool TryResolveAssetData(const FString& AssetPath, struct FAssetData& OutAssetData, FUnrealAssistantCommandError& OutError) const;
	void RecordRequest(const FString& Command, const FUnrealAssistantCommandResponse& Response);

	double StartedAtSeconds = 0.0;
	int32 RecentRequestLimit = 20;
	TArray<FUnrealAssistantRecentRequest> RecentRequests;
};
