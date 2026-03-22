#include "Protocol/UnrealAssistantJsonSerializer.h"

#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
	TSharedPtr<FJsonObject> SerializeError(const FUnrealAssistantCommandError& Error)
	{
		TSharedPtr<FJsonObject> JsonObject = MakeShared<FJsonObject>();
		JsonObject->SetStringField(TEXT("code"), Error.Code);
		JsonObject->SetStringField(TEXT("message"), Error.Message);

		if (!Error.AssetPath.IsEmpty())
		{
			JsonObject->SetStringField(TEXT("asset_path"), Error.AssetPath);
		}

		if (!Error.Path.IsEmpty())
		{
			JsonObject->SetStringField(TEXT("path"), Error.Path);
		}

		if (!Error.Hint.IsEmpty())
		{
			JsonObject->SetStringField(TEXT("hint"), Error.Hint);
		}

		return JsonObject;
	}
}

bool FUnrealAssistantJsonSerializer::ParseCommandRequest(const FString& RequestBody, FUnrealAssistantCommandRequest& OutRequest, FUnrealAssistantCommandError& OutError)
{
	TSharedPtr<FJsonObject> RootObject;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RequestBody);
	if (!FJsonSerializer::Deserialize(Reader, RootObject) || !RootObject.IsValid())
	{
		OutError.Code = TEXT("INVALID_REQUEST");
		OutError.Message = TEXT("Request body is not valid JSON.");
		OutError.Hint = TEXT("Send a JSON object with request_id, command, dry_run and payload fields.");
		return false;
	}

	RootObject->TryGetStringField(TEXT("request_id"), OutRequest.RequestId);
	if (!RootObject->TryGetStringField(TEXT("command"), OutRequest.Command) || OutRequest.Command.IsEmpty())
	{
		OutError.Code = TEXT("INVALID_REQUEST");
		OutError.Message = TEXT("Request body is missing a non-empty command field.");
		OutError.Hint = TEXT("Use the ping command to verify the plugin is running.");
		return false;
	}

	RootObject->TryGetBoolField(TEXT("dry_run"), OutRequest.bDryRun);
	const TSharedPtr<FJsonObject>* PayloadObject = nullptr;
	if (RootObject->TryGetObjectField(TEXT("payload"), PayloadObject) && PayloadObject != nullptr && PayloadObject->IsValid())
	{
		OutRequest.Payload = *PayloadObject;
	}
	else
	{
		OutRequest.Payload = MakeShared<FJsonObject>();
	}

	return true;
}

FString FUnrealAssistantJsonSerializer::SerializeResponse(const FUnrealAssistantCommandResponse& Response)
{
	TSharedPtr<FJsonObject> RootObject = MakeShared<FJsonObject>();
	RootObject->SetStringField(TEXT("request_id"), Response.RequestId);
	RootObject->SetBoolField(TEXT("success"), Response.bSuccess);
	RootObject->SetStringField(TEXT("summary"), Response.Summary);
	RootObject->SetObjectField(TEXT("result"), Response.Result.IsValid() ? Response.Result : MakeShared<FJsonObject>());

	TArray<TSharedPtr<FJsonValue>> ErrorValues;
	ErrorValues.Reserve(Response.Errors.Num());
	for (const FUnrealAssistantCommandError& Error : Response.Errors)
	{
		ErrorValues.Add(MakeShared<FJsonValueObject>(SerializeError(Error)));
	}
	RootObject->SetArrayField(TEXT("errors"), ErrorValues);

	TArray<TSharedPtr<FJsonValue>> WarningValues;
	WarningValues.Reserve(Response.Warnings.Num());
	for (const FString& Warning : Response.Warnings)
	{
		WarningValues.Add(MakeShared<FJsonValueString>(Warning));
	}
	RootObject->SetArrayField(TEXT("warnings"), WarningValues);

	FString Output;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
	FJsonSerializer::Serialize(RootObject.ToSharedRef(), Writer);
	return Output;
}
