#pragma once

#include "CoreMinimal.h"
#include "HttpResultCallback.h"
#include "HttpRouteHandle.h"

#include "Protocol/UnrealAssistantProtocolModel.h"

class FUnrealAssistantService;
class IHttpRouter;
class UUnrealAssistantSettings;
struct FHttpServerRequest;

class FUnrealAssistantHttpServer : public TSharedFromThis<FUnrealAssistantHttpServer>
{
public:
	explicit FUnrealAssistantHttpServer(TSharedRef<FUnrealAssistantService> InService);
	~FUnrealAssistantHttpServer();

	bool Start(const UUnrealAssistantSettings& Settings);
	void Stop();

	bool IsRunning() const;
	uint32 GetPort() const;
	const FString& GetBindAddress() const;

private:
	void ApplyListenerOverride(uint32 InPort, const FString& InBindAddress) const;
	FString GetHeaderValue(const FHttpServerRequest& Request, const FString& HeaderName) const;
	bool IsAuthorized(const FHttpServerRequest& Request, FUnrealAssistantCommandError& OutError) const;
	FUnrealAssistantCommandResponse ExecuteOnGameThread(const FUnrealAssistantCommandRequest& Request) const;
	FUnrealAssistantCommandResponse MakeErrorResponse(const FString& RequestId, const FString& Summary, const FUnrealAssistantCommandError& Error) const;
	void WriteResponse(const FHttpResultCallback& OnComplete, const FUnrealAssistantCommandResponse& Response, int32 StatusCode = 200) const;

	bool HandlePing(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete);
	bool HandleCommand(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete);

	TSharedRef<FUnrealAssistantService> Service;
	TSharedPtr<IHttpRouter> HttpRouter;
	FHttpRouteHandle PingRouteHandle;
	FHttpRouteHandle CommandRouteHandle;

	bool bIsRunning = false;
	bool bRequireAuthToken = false;
	uint32 Port = 0;
	FString BindAddress;
	FString AuthToken;
};
