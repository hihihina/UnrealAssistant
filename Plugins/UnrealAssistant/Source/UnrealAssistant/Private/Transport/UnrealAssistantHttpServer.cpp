#include "Transport/UnrealAssistantHttpServer.h"

#include "Async/Async.h"
#include "Containers/StringConv.h"
#include "HAL/PlatformProcess.h"
#include "HttpPath.h"
#include "HttpRequestHandler.h"
#include "HttpServerConstants.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Guid.h"
#include "Misc/Parse.h"

#include "Application/UnrealAssistantService.h"
#include "Protocol/UnrealAssistantJsonSerializer.h"
#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "Settings/UnrealAssistantSettings.h"
#include "UnrealAssistantLog.h"

FUnrealAssistantHttpServer::FUnrealAssistantHttpServer(TSharedRef<FUnrealAssistantService> InService)
	: Service(InService)
{
}

FUnrealAssistantHttpServer::~FUnrealAssistantHttpServer()
{
	Stop();
}

bool FUnrealAssistantHttpServer::Start(const UUnrealAssistantSettings& Settings)
{
	if (bIsRunning)
	{
		return true;
	}

	if (!FHttpServerModule::IsAvailable())
	{
		FModuleManager::LoadModuleChecked<FHttpServerModule>(TEXT("HTTPServer"));
	}

	Port = static_cast<uint32>(Settings.HttpPort);
	BindAddress = Settings.HttpBindAddress;
	AuthToken = Settings.AuthToken;
	bRequireAuthToken = Settings.bRequireAuthToken;

	ApplyListenerOverride(Port, BindAddress);

	HttpRouter = FHttpServerModule::Get().GetHttpRouter(Port, true);
	if (!HttpRouter.IsValid())
	{
		UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create HTTP router on port %u."), Port);
		return false;
	}

	PingRouteHandle = HttpRouter->BindRoute(
		FHttpPath(UnrealAssistant::Protocol::PingRoute),
		EHttpServerRequestVerbs::VERB_GET,
		FHttpRequestHandler::CreateSP(SharedThis(this), &FUnrealAssistantHttpServer::HandlePing));

	CommandRouteHandle = HttpRouter->BindRoute(
		FHttpPath(UnrealAssistant::Protocol::CommandRoute),
		EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateSP(SharedThis(this), &FUnrealAssistantHttpServer::HandleCommand));

	if (!PingRouteHandle.IsValid() || !CommandRouteHandle.IsValid())
	{
		UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to bind UnrealAssistant HTTP routes on port %u."), Port);
		Stop();
		return false;
	}

	FHttpServerModule::Get().StartAllListeners();
	bIsRunning = true;

	UE_LOG(LogUnrealAssistant, Log, TEXT("UnrealAssistant HTTP server started on %s:%u."), *BindAddress, Port);
	return true;
}

void FUnrealAssistantHttpServer::Stop()
{
	if (HttpRouter.IsValid())
	{
		if (PingRouteHandle.IsValid())
		{
			HttpRouter->UnbindRoute(PingRouteHandle);
		}

		if (CommandRouteHandle.IsValid())
		{
			HttpRouter->UnbindRoute(CommandRouteHandle);
		}
	}

	PingRouteHandle = FHttpRouteHandle();
	CommandRouteHandle = FHttpRouteHandle();
	HttpRouter.Reset();

	if (bIsRunning && FHttpServerModule::IsAvailable())
	{
		FHttpServerModule::Get().StopAllListeners();
	}

	bIsRunning = false;
}

bool FUnrealAssistantHttpServer::IsRunning() const
{
	return bIsRunning;
}

uint32 FUnrealAssistantHttpServer::GetPort() const
{
	return Port;
}

const FString& FUnrealAssistantHttpServer::GetBindAddress() const
{
	return BindAddress;
}

void FUnrealAssistantHttpServer::ApplyListenerOverride(uint32 InPort, const FString& InBindAddress) const
{
	static const FString IniSectionName(TEXT("HTTPServer.Listeners"));

	TArray<FString> ListenerOverrides;
	GConfig->GetArray(*IniSectionName, TEXT("ListenerOverrides"), ListenerOverrides, GEngineIni);

	ListenerOverrides.RemoveAll([InPort](const FString& Entry)
	{
		FString SanitizedEntry = Entry;
		SanitizedEntry.ReplaceInline(TEXT("("), TEXT(""));
		SanitizedEntry.ReplaceInline(TEXT(")"), TEXT(""));

		uint32 ConfiguredPort = 0;
		return FParse::Value(*SanitizedEntry, TEXT("Port="), ConfiguredPort) && ConfiguredPort == InPort;
	});

	ListenerOverrides.Add(FString::Printf(TEXT("(Port=%u,BindAddress=%s)"), InPort, *InBindAddress));
	GConfig->SetArray(*IniSectionName, TEXT("ListenerOverrides"), ListenerOverrides, GEngineIni);
}

FString FUnrealAssistantHttpServer::GetHeaderValue(const FHttpServerRequest& Request, const FString& HeaderName) const
{
	for (const TPair<FString, TArray<FString>>& HeaderPair : Request.Headers)
	{
		if (HeaderPair.Key.Equals(HeaderName, ESearchCase::IgnoreCase) && HeaderPair.Value.Num() > 0)
		{
			return HeaderPair.Value[0];
		}
	}

	return FString();
}

bool FUnrealAssistantHttpServer::IsAuthorized(const FHttpServerRequest& Request, FUnrealAssistantCommandError& OutError) const
{
	if (!bRequireAuthToken)
	{
		return true;
	}

	const FString HeaderToken = GetHeaderValue(Request, TEXT("X-UnrealAssistant-Token"));
	if (HeaderToken == AuthToken)
	{
		return true;
	}

	OutError.Code = TEXT("AUTH_FAILED");
	OutError.Message = TEXT("Missing or invalid X-UnrealAssistant-Token header.");
	OutError.Hint = TEXT("Set the configured local auth token before calling the machine interface.");
	return false;
}

FUnrealAssistantCommandResponse FUnrealAssistantHttpServer::ExecuteOnGameThread(const FUnrealAssistantCommandRequest& Request) const
{
	if (IsInGameThread())
	{
		return Service->ExecuteRequest(Request);
	}

	FEvent* CompletionEvent = FPlatformProcess::GetSynchEventFromPool(false);
	TOptional<FUnrealAssistantCommandResponse> Response;

	AsyncTask(ENamedThreads::GameThread, [this, Request, CompletionEvent, &Response]()
	{
		Response = Service->ExecuteRequest(Request);
		CompletionEvent->Trigger();
	});

	CompletionEvent->Wait();
	FPlatformProcess::ReturnSynchEventToPool(CompletionEvent);

	return Response.IsSet() ? Response.GetValue() : FUnrealAssistantCommandResponse();
}

FUnrealAssistantCommandResponse FUnrealAssistantHttpServer::MakeErrorResponse(const FString& RequestId, const FString& Summary, const FUnrealAssistantCommandError& Error) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = RequestId.IsEmpty() ? FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower) : RequestId;
	Response.Summary = Summary;
	Response.Errors.Add(Error);
	return Response;
}

void FUnrealAssistantHttpServer::WriteResponse(const FHttpResultCallback& OnComplete, const FUnrealAssistantCommandResponse& Response, int32 StatusCode) const
{
	TUniquePtr<FHttpServerResponse> HttpResponse = FHttpServerResponse::Create(
		FUnrealAssistantJsonSerializer::SerializeResponse(Response),
		UnrealAssistant::Protocol::JsonContentType);

	HttpResponse->Code = static_cast<EHttpServerResponseCodes>(StatusCode);
	OnComplete(MoveTemp(HttpResponse));
}

bool FUnrealAssistantHttpServer::HandlePing(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
{
	FUnrealAssistantCommandError AuthError;
	if (!IsAuthorized(Request, AuthError))
	{
		WriteResponse(OnComplete, MakeErrorResponse(FString(), TEXT("Authentication failed."), AuthError), 403);
		return true;
	}

	FUnrealAssistantCommandRequest CommandRequest;
	CommandRequest.Command = UnrealAssistant::Protocol::PingCommand;

	WriteResponse(OnComplete, ExecuteOnGameThread(CommandRequest));
	return true;
}

bool FUnrealAssistantHttpServer::HandleCommand(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
{
	FUnrealAssistantCommandError AuthError;
	if (!IsAuthorized(Request, AuthError))
	{
		WriteResponse(OnComplete, MakeErrorResponse(FString(), TEXT("Authentication failed."), AuthError), 403);
		return true;
	}

	FString Body;
	if (Request.Body.Num() > 0)
	{
		const FUTF8ToTCHAR Converter(reinterpret_cast<const UTF8CHAR*>(Request.Body.GetData()), Request.Body.Num());
		Body = FString(Converter.Length(), Converter.Get());
	}

	FUnrealAssistantCommandRequest CommandRequest;
	FUnrealAssistantCommandError ParseError;
	if (!FUnrealAssistantJsonSerializer::ParseCommandRequest(Body, CommandRequest, ParseError))
	{
		WriteResponse(OnComplete, MakeErrorResponse(FString(), TEXT("Request parsing failed."), ParseError), 400);
		return true;
	}

	WriteResponse(OnComplete, ExecuteOnGameThread(CommandRequest));
	return true;
}
