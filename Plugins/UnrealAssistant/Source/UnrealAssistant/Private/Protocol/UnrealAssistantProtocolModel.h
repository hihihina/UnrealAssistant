#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

struct FUnrealAssistantCommandRequest
{
	FString RequestId;
	FString Command;
	bool bDryRun = false;
	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
};

struct FUnrealAssistantCommandError
{
	FString Code;
	FString Message;
	FString AssetPath;
	FString Path;
	FString Hint;
};

struct FUnrealAssistantCommandResponse
{
	FString RequestId;
	bool bSuccess = false;
	FString Summary;
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	TArray<FUnrealAssistantCommandError> Errors;
	TArray<FString> Warnings;
};

struct FUnrealAssistantRecentRequest
{
	FDateTime TimestampUtc;
	FString RequestId;
	FString Command;
	bool bSuccess = false;
	FString Summary;
};
