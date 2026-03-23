#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

class UUnrealAssistantSettings;

class FUnrealAssistantAuditStore
{
public:
	explicit FUnrealAssistantAuditStore(const UUnrealAssistantSettings& InSettings);

	bool WriteRecord(const TSharedRef<FJsonObject>& Record, FString& OutFilePath, FUnrealAssistantCommandError& OutError) const;
	bool LoadRecordById(const FString& AuditId, TSharedPtr<FJsonObject>& OutRecord, FUnrealAssistantCommandError& OutError) const;
	bool QueryRecords(
		const FString& AuditId,
		const FString& AssetPath,
		int32 Limit,
		bool bIncludeSnapshots,
		TArray<TSharedPtr<FJsonObject>>& OutRecords,
		FUnrealAssistantCommandError& OutError) const;

private:
	FString AuditRootDirectory;
};
