#pragma once

#include "CoreMinimal.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

class FUnrealAssistantJsonSerializer
{
public:
	static bool ParseCommandRequest(const FString& RequestBody, FUnrealAssistantCommandRequest& OutRequest, FUnrealAssistantCommandError& OutError);
	static FString SerializeResponse(const FUnrealAssistantCommandResponse& Response);
};
