#include "Application/UnrealAssistantService.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/ARFilter.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Audit/UnrealAssistantAuditStore.h"
#include "Dom/JsonValue.h"
#include "Export/UnrealAssistantAssetExporter.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/DateTime.h"
#include "Misc/EngineVersion.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantAssetPatchDispatcher.h"
#include "Patching/UnrealAssistantAssetPatchTypes.h"
#include "Patching/UnrealAssistantPatchLayering.h"
#include "Settings/UnrealAssistantSettings.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/TopLevelAssetPath.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "UnrealAssistantModule.h"

namespace
{
	bool TryConvertJsonValueToString(const TSharedPtr<FJsonValue>& JsonValue, FString& OutValue)
	{
		if (!JsonValue.IsValid())
		{
			return false;
		}

		switch (JsonValue->Type)
		{
		case EJson::String:
			OutValue = JsonValue->AsString();
			return true;

		case EJson::Number:
			OutValue = LexToString(JsonValue->AsNumber());
			return true;

		case EJson::Boolean:
			OutValue = JsonValue->AsBool() ? TEXT("true") : TEXT("false");
			return true;

		default:
			return false;
		}
	}

	bool ReadStringArrayField(
		const TSharedPtr<FJsonObject>& Payload,
		const TCHAR* FieldName,
		TArray<FString>& OutValues,
		FUnrealAssistantCommandError& OutError)
	{
		const TArray<TSharedPtr<FJsonValue>>* JsonValues = nullptr;
		if (!Payload.IsValid() || !Payload->TryGetArrayField(FieldName, JsonValues))
		{
			return true;
		}

		for (const TSharedPtr<FJsonValue>& JsonValue : *JsonValues)
		{
			FString Value;
			if (!JsonValue.IsValid() || !JsonValue->TryGetString(Value))
			{
				OutError.Code = TEXT("INVALID_REQUEST");
				OutError.Message = FString::Printf(TEXT("Payload field '%s' must be an array of strings."), FieldName);
				OutError.Path = FieldName;
				OutError.Hint = TEXT("Check the JSON payload field types.");
				return false;
			}

			OutValues.Add(Value);
		}

		return true;
	}

	bool ReadStringMapField(
		const TSharedPtr<FJsonObject>& Payload,
		const TCHAR* FieldName,
		TArray<TPair<FName, FString>>& OutValues,
		FUnrealAssistantCommandError& OutError)
	{
		const TSharedPtr<FJsonObject>* JsonObject = nullptr;
		if (!Payload.IsValid() || !Payload->TryGetObjectField(FieldName, JsonObject) || JsonObject == nullptr || !JsonObject->IsValid())
		{
			return true;
		}

		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*JsonObject)->Values)
		{
			FString Value;
			if (!TryConvertJsonValueToString(Pair.Value, Value))
			{
				OutError.Code = TEXT("INVALID_REQUEST");
				OutError.Message = FString::Printf(TEXT("Payload field '%s.%s' must be a string, number or boolean."), FieldName, *Pair.Key);
				OutError.Path = FString::Printf(TEXT("%s.%s"), FieldName, *Pair.Key);
				OutError.Hint = TEXT("Use a flat JSON object of tag names to scalar values.");
				return false;
			}

			OutValues.Emplace(*Pair.Key, MoveTemp(Value));
		}

		return true;
	}

	bool TryReadRequiredStringField(
		const TSharedPtr<FJsonObject>& Payload,
		const TCHAR* FieldName,
		FString& OutValue,
		FUnrealAssistantCommandError& OutError)
	{
		if (!Payload.IsValid() || !Payload->TryGetStringField(FieldName, OutValue) || OutValue.IsEmpty())
		{
			OutError.Code = TEXT("INVALID_REQUEST");
			OutError.Message = FString::Printf(TEXT("Payload field '%s' is required and must be a non-empty string."), FieldName);
			OutError.Path = FieldName;
			OutError.Hint = TEXT("Provide the asset path returned by list_assets.");
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonObject> MakeTagSummary(const FAssetData& AssetData)
	{
		TArray<TPair<FString, FString>> SortedTags;
		AssetData.EnumerateTags([&SortedTags](const TPair<FName, FAssetTagValueRef>& TagPair)
		{
			SortedTags.Emplace(TagPair.Key.ToString(), TagPair.Value.AsString());
		});

		Algo::Sort(SortedTags, [](const TPair<FString, FString>& Left, const TPair<FString, FString>& Right)
		{
			return Left.Key < Right.Key;
		});

		TSharedPtr<FJsonObject> TagsObject = MakeShared<FJsonObject>();
		for (const TPair<FString, FString>& TagPair : SortedTags)
		{
			TagsObject->SetStringField(TagPair.Key, TagPair.Value);
		}

		return TagsObject;
	}

	void AddStringArrayField(const TSharedPtr<FJsonObject>& JsonObject, const TCHAR* FieldName, const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> JsonValues;
		JsonValues.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			JsonValues.Add(MakeShared<FJsonValueString>(Value));
		}

		JsonObject->SetArrayField(FieldName, JsonValues);
	}

	TSharedPtr<FJsonObject> MakeWriteLayerDescriptorObject(const FUnrealAssistantWriteLayerDescriptor& LayerDescriptor)
	{
		const TSharedPtr<FJsonObject> LayerObject = MakeShared<FJsonObject>();
		LayerObject->SetNumberField(TEXT("layer_index"), LayerDescriptor.LayerIndex);
		if (!LayerDescriptor.LayerId.IsEmpty())
		{
			LayerObject->SetStringField(TEXT("layer_id"), LayerDescriptor.LayerId);
		}
		if (!LayerDescriptor.DisplayName.IsEmpty())
		{
			LayerObject->SetStringField(TEXT("display_name"), LayerDescriptor.DisplayName);
		}
		if (!LayerDescriptor.Status.IsEmpty())
		{
			LayerObject->SetStringField(TEXT("status"), LayerDescriptor.Status);
		}
		if (!LayerDescriptor.RoutingMode.IsEmpty())
		{
			LayerObject->SetStringField(TEXT("routing_mode"), LayerDescriptor.RoutingMode);
		}
		if (!LayerDescriptor.AuditMode.IsEmpty())
		{
			LayerObject->SetStringField(TEXT("audit_mode"), LayerDescriptor.AuditMode);
		}
		if (!LayerDescriptor.RollbackMode.IsEmpty())
		{
			LayerObject->SetStringField(TEXT("rollback_mode"), LayerDescriptor.RollbackMode);
		}

		AddStringArrayField(LayerObject, TEXT("scope_items"), LayerDescriptor.ScopeItems);
		AddStringArrayField(LayerObject, TEXT("declared_route_patterns"), LayerDescriptor.DeclaredRoutePatterns);
		AddStringArrayField(LayerObject, TEXT("active_route_patterns"), LayerDescriptor.ActiveRoutePatterns);

		if (!LayerDescriptor.Notes.IsEmpty())
		{
			LayerObject->SetStringField(TEXT("notes"), LayerDescriptor.Notes);
		}

		return LayerObject;
	}

	TSharedPtr<FJsonObject> MakeThreeLayerModelObject(const FUnrealAssistantThreeLayerModel& ThreeLayerModel)
	{
		const TSharedPtr<FJsonObject> ModelObject = MakeShared<FJsonObject>();
		ModelObject->SetBoolField(TEXT("is_initialized"), ThreeLayerModel.bIsInitialized);
		ModelObject->SetBoolField(TEXT("has_independent_structure_layer"), ThreeLayerModel.bHasIndependentStructureLayer);
		if (!ThreeLayerModel.Status.IsEmpty())
		{
			ModelObject->SetStringField(TEXT("status"), ThreeLayerModel.Status);
		}
		if (!ThreeLayerModel.Notes.IsEmpty())
		{
			ModelObject->SetStringField(TEXT("notes"), ThreeLayerModel.Notes);
		}

		AddStringArrayField(ModelObject, TEXT("global_layer_3_hard_blocked_scopes"), ThreeLayerModel.GlobalHardBlockedScopes);

		TArray<TSharedPtr<FJsonValue>> LayerValues;
		LayerValues.Reserve(ThreeLayerModel.Layers.Num());
		for (const FUnrealAssistantWriteLayerDescriptor& LayerDescriptor : ThreeLayerModel.Layers)
		{
			LayerValues.Add(MakeShared<FJsonValueObject>(MakeWriteLayerDescriptorObject(LayerDescriptor)));
		}
		ModelObject->SetArrayField(TEXT("layers"), LayerValues);

		return ModelObject;
	}

	void AddAssetSummaryFields(const TSharedPtr<FJsonObject>& JsonObject, const FAssetData& AssetData)
	{
		JsonObject->SetStringField(TEXT("asset_path"), AssetData.PackageName.ToString());
		JsonObject->SetStringField(TEXT("object_path"), AssetData.GetObjectPathString());
		JsonObject->SetStringField(TEXT("asset_name"), AssetData.AssetName.ToString());
		JsonObject->SetStringField(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		JsonObject->SetStringField(TEXT("package_path"), AssetData.PackagePath.ToString());
		JsonObject->SetObjectField(TEXT("tags"), MakeTagSummary(AssetData));
	}

	TSharedPtr<FJsonObject> MakeCommandErrorObject(const FUnrealAssistantCommandError& Error)
	{
		TSharedPtr<FJsonObject> ErrorObject = MakeShared<FJsonObject>();
		ErrorObject->SetStringField(TEXT("code"), Error.Code);
		ErrorObject->SetStringField(TEXT("message"), Error.Message);
		ErrorObject->SetStringField(TEXT("asset_path"), Error.AssetPath);
		ErrorObject->SetStringField(TEXT("path"), Error.Path);
		ErrorObject->SetStringField(TEXT("hint"), Error.Hint);
		return ErrorObject;
	}

	TArray<TSharedPtr<FJsonValue>> MakeCommandErrorArray(const TArray<FUnrealAssistantCommandError>& Errors)
	{
		TArray<TSharedPtr<FJsonValue>> JsonErrors;
		JsonErrors.Reserve(Errors.Num());
		for (const FUnrealAssistantCommandError& Error : Errors)
		{
			JsonErrors.Add(MakeShared<FJsonValueObject>(MakeCommandErrorObject(Error)));
		}
		return JsonErrors;
	}

	TArray<TSharedPtr<FJsonValue>> MakeWarningArray(const TArray<FString>& Warnings)
	{
		TArray<TSharedPtr<FJsonValue>> JsonWarnings;
		JsonWarnings.Reserve(Warnings.Num());
		for (const FString& Warning : Warnings)
		{
			JsonWarnings.Add(MakeShared<FJsonValueString>(Warning));
		}
		return JsonWarnings;
	}

	TSharedPtr<FJsonValue> CloneJsonValue(const TSharedPtr<FJsonValue>& Value)
	{
		if (!Value.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		switch (Value->Type)
		{
		case EJson::Null:
		case EJson::None:
			return MakeShared<FJsonValueNull>();
		case EJson::String:
			return MakeShared<FJsonValueString>(Value->AsString());
		case EJson::Number:
			return MakeShared<FJsonValueNumber>(Value->AsNumber());
		case EJson::Boolean:
			return MakeShared<FJsonValueBoolean>(Value->AsBool());
		case EJson::Array:
		{
			TArray<TSharedPtr<FJsonValue>> ClonedArray;
			ClonedArray.Reserve(Value->AsArray().Num());
			for (const TSharedPtr<FJsonValue>& Entry : Value->AsArray())
			{
				ClonedArray.Add(CloneJsonValue(Entry));
			}
			return MakeShared<FJsonValueArray>(ClonedArray);
		}
		case EJson::Object:
		{
			TSharedPtr<FJsonObject> ClonedObject = MakeShared<FJsonObject>();
			const TSharedPtr<FJsonObject> SourceObject = Value->AsObject();
			if (SourceObject.IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : SourceObject->Values)
				{
					ClonedObject->SetField(Pair.Key, CloneJsonValue(Pair.Value));
				}
			}
			return MakeShared<FJsonValueObject>(ClonedObject);
		}
		default:
			return MakeShared<FJsonValueNull>();
		}
	}

	bool TryReadPatchOperations(
		const TSharedPtr<FJsonObject>& Payload,
		TArray<FUnrealAssistantPatchOperation>& OutPatchOperations,
		FUnrealAssistantCommandError& OutError)
	{
		OutPatchOperations.Reset();

		const TArray<TSharedPtr<FJsonValue>>* PatchArray = nullptr;
		if (!Payload.IsValid() || !Payload->TryGetArrayField(TEXT("patch"), PatchArray) || PatchArray == nullptr || PatchArray->IsEmpty())
		{
			OutError = {
				TEXT("INVALID_REQUEST"),
				TEXT("Payload field 'patch' is required and must be a non-empty array."),
				FString(),
				TEXT("patch"),
				TEXT("Use the patch array shape described in the technical design document.")
			};
			return false;
		}

		for (int32 Index = 0; Index < PatchArray->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& PatchValue = (*PatchArray)[Index];
			if (!PatchValue.IsValid() || PatchValue->Type != EJson::Object)
			{
				OutError = {
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("Patch entry %d must be a JSON object."), Index),
					FString(),
					FString::Printf(TEXT("patch[%d]"), Index),
					TEXT("Each patch entry requires op/path/value fields.")
				};
				return false;
			}

			const TSharedPtr<FJsonObject> PatchObject = PatchValue->AsObject();
			FUnrealAssistantPatchOperation Operation;
			if (!PatchObject->TryGetStringField(TEXT("op"), Operation.Op) || Operation.Op.IsEmpty())
			{
				OutError = {
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("Patch entry %d is missing a non-empty op field."), Index),
					FString(),
					FString::Printf(TEXT("patch[%d].op"), Index),
					TEXT("Use replace, add or remove.")
				};
				return false;
			}

			if (!PatchObject->TryGetStringField(TEXT("path"), Operation.Path) || Operation.Path.IsEmpty())
			{
				OutError = {
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("Patch entry %d is missing a non-empty path field."), Index),
					FString(),
					FString::Printf(TEXT("patch[%d].path"), Index),
					TEXT("Use export_asset_json first, then patch one of the declared writable paths.")
				};
				return false;
			}

			if (const TSharedPtr<FJsonValue>* ValueField = PatchObject->Values.Find(TEXT("value")))
			{
				Operation.Value = *ValueField;
			}

			OutPatchOperations.Add(MoveTemp(Operation));
		}

		return true;
	}

	bool IsAssetPathUnderAllowedRoots(const FString& AssetPath, const TArray<FString>& AllowedRoots)
	{
		if (AllowedRoots.IsEmpty())
		{
			return false;
		}

		for (const FString& AllowedRoot : AllowedRoots)
		{
			if (AllowedRoot.IsEmpty())
			{
				continue;
			}

			const FString RootPrefix = AllowedRoot.EndsWith(TEXT("/")) ? AllowedRoot : AllowedRoot + TEXT("/");
			if (AssetPath.Equals(AllowedRoot, ESearchCase::CaseSensitive) ||
				AssetPath.StartsWith(RootPrefix, ESearchCase::CaseSensitive))
			{
				return true;
			}
		}

		return false;
	}

	void AddPatchResultFields(
		const TSharedPtr<FJsonObject>& ResultObject,
		const FAssetData& AssetData,
		const FString& AssetType,
		const FUnrealAssistantAssetPatchResult& PatchResult,
		const FString& CommandName,
		bool bDryRun)
	{
		ResultObject->SetStringField(TEXT("command"), CommandName);
		AddAssetSummaryFields(ResultObject, AssetData);
		ResultObject->SetStringField(TEXT("asset_type"), AssetType);
		ResultObject->SetBoolField(TEXT("dry_run"), bDryRun);
		ResultObject->SetNumberField(TEXT("requested_operation_count"), PatchResult.RequestedOperationCount);
		ResultObject->SetNumberField(TEXT("planned_change_count"), PatchResult.PlannedChangeCount);

		if (PatchResult.BeforeSnapshot.IsValid())
		{
			ResultObject->SetObjectField(TEXT("before_snapshot"), PatchResult.BeforeSnapshot);
		}
		if (PatchResult.AfterPreviewSnapshot.IsValid())
		{
			ResultObject->SetObjectField(TEXT("after_preview_snapshot"), PatchResult.AfterPreviewSnapshot);
		}
		if (PatchResult.AfterSnapshot.IsValid())
		{
			ResultObject->SetObjectField(TEXT("after_snapshot"), PatchResult.AfterSnapshot);
		}
		if (PatchResult.PreviewDiff.IsValid())
		{
			ResultObject->SetObjectField(TEXT("preview_diff"), PatchResult.PreviewDiff);
		}
		if (PatchResult.LayerSummary.IsValid())
		{
			ResultObject->SetObjectField(TEXT("layer_summary"), PatchResult.LayerSummary);
		}
		if (PatchResult.CompileResult.IsValid())
		{
			ResultObject->SetObjectField(TEXT("compile_result"), PatchResult.CompileResult);
		}
		if (PatchResult.SaveResult.IsValid())
		{
			ResultObject->SetObjectField(TEXT("save_result"), PatchResult.SaveResult);
		}
	}

	TSharedRef<FJsonObject> BuildAuditRecord(
		const FString& CommandName,
		const FString& OperationName,
		const FAssetData& AssetData,
		const FString& AssetType,
		const FString& RequestId,
		const FString& SourceAuditId,
		bool bDryRun,
		const FUnrealAssistantAssetPatchResult& PatchResult,
		bool bSuccess)
	{
		const FUnrealAssistantModule& Module = FUnrealAssistantModule::Get();
		const FString TimestampUtc = FDateTime::UtcNow().ToIso8601();
		const FString AuditId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);

		TSharedRef<FJsonObject> AuditRecord = MakeShared<FJsonObject>();
		AuditRecord->SetStringField(TEXT("audit_id"), AuditId);
		AuditRecord->SetStringField(TEXT("request_id"), RequestId);
		AuditRecord->SetStringField(TEXT("timestamp_utc"), TimestampUtc);
		AuditRecord->SetStringField(TEXT("command"), CommandName);
		AuditRecord->SetStringField(TEXT("operation"), OperationName);
		AuditRecord->SetStringField(TEXT("asset_path"), AssetData.PackageName.ToString());
		AuditRecord->SetStringField(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		AuditRecord->SetStringField(TEXT("asset_type"), AssetType);
		AuditRecord->SetStringField(TEXT("mode"), Module.IsHttpServerRunning() ? TEXT("editor_http") : TEXT("editor"));
		AuditRecord->SetStringField(TEXT("user"), FPlatformProcess::UserName(false));
		AuditRecord->SetStringField(TEXT("machine"), FPlatformProcess::ComputerName());
		AuditRecord->SetBoolField(TEXT("dry_run"), bDryRun);
		AuditRecord->SetStringField(TEXT("status"), bSuccess ? TEXT("success") : TEXT("failed"));
		if (!SourceAuditId.IsEmpty())
		{
			AuditRecord->SetStringField(TEXT("source_audit_id"), SourceAuditId);
		}

		if (PatchResult.BeforeSnapshot.IsValid())
		{
			AuditRecord->SetObjectField(TEXT("before_snapshot"), PatchResult.BeforeSnapshot);
		}
		if (PatchResult.AfterSnapshot.IsValid())
		{
			AuditRecord->SetObjectField(TEXT("after_snapshot"), PatchResult.AfterSnapshot);
		}
		else if (PatchResult.AfterPreviewSnapshot.IsValid())
		{
			AuditRecord->SetObjectField(TEXT("after_snapshot"), PatchResult.AfterPreviewSnapshot);
		}
		if (PatchResult.PreviewDiff.IsValid())
		{
			AuditRecord->SetObjectField(TEXT("diff"), PatchResult.PreviewDiff);
		}
		if (PatchResult.LayerSummary.IsValid())
		{
			AuditRecord->SetObjectField(TEXT("layer_summary"), PatchResult.LayerSummary);
		}
		if (PatchResult.CompileResult.IsValid())
		{
			AuditRecord->SetObjectField(TEXT("compile_result"), PatchResult.CompileResult);
		}
		if (PatchResult.SaveResult.IsValid())
		{
			AuditRecord->SetObjectField(TEXT("save_result"), PatchResult.SaveResult);
		}
		AuditRecord->SetArrayField(TEXT("errors"), MakeCommandErrorArray(PatchResult.Errors));
		AuditRecord->SetArrayField(TEXT("warnings"), MakeWarningArray(PatchResult.Warnings));

		return AuditRecord;
	}

	void AddPatchFailureContextFields(
		const TSharedPtr<FJsonObject>& ResultObject,
		const FAssetData& AssetData,
		const FUnrealAssistantAssetSupport& AssetSupport,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		const FString& CommandName,
		const bool bDryRun)
	{
		ResultObject->SetStringField(TEXT("command"), CommandName);
		AddAssetSummaryFields(ResultObject, AssetData);
		ResultObject->SetStringField(TEXT("asset_type"), AssetSupport.AssetType);
		ResultObject->SetBoolField(TEXT("dry_run"), bDryRun);
		ResultObject->SetNumberField(TEXT("requested_operation_count"), PatchOperations.Num());
		ResultObject->SetNumberField(TEXT("planned_change_count"), 0);

		if (const TSharedPtr<FJsonObject> LayerSummary = UnrealAssistant::Patching::BuildLayerAuditSummary(AssetSupport, PatchOperations, nullptr))
		{
			ResultObject->SetObjectField(TEXT("layer_summary"), LayerSummary);
		}
	}

	bool TryBuildInversePatchOperationsFromAudit(
		const TSharedPtr<FJsonObject>& AuditRecord,
		TArray<FUnrealAssistantPatchOperation>& OutPatchOperations,
		FUnrealAssistantCommandError& OutError)
	{
		OutPatchOperations.Reset();

		const TSharedPtr<FJsonObject>* DiffObject = nullptr;
		if (!AuditRecord.IsValid() || !AuditRecord->TryGetObjectField(TEXT("diff"), DiffObject) || DiffObject == nullptr || !DiffObject->IsValid())
		{
			OutError = {
				TEXT("ROLLBACK_FAILED"),
				TEXT("The audit record does not contain a valid diff object."),
				FString(),
				TEXT("diff"),
				TEXT("Use audits generated by apply_patch or include snapshots for legacy rollback paths.")
			};
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* ChangeArray = nullptr;
		if (!(*DiffObject)->TryGetArrayField(TEXT("changes"), ChangeArray) || ChangeArray == nullptr)
		{
			OutError = {
				TEXT("ROLLBACK_FAILED"),
				TEXT("The audit diff does not contain a valid changes array."),
				FString(),
				TEXT("diff.changes"),
				TEXT("Use get_audit with include_snapshots=true and verify the stored audit payload.")
			};
			return false;
		}

		for (int32 Index = 0; Index < ChangeArray->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& ChangeValue = (*ChangeArray)[Index];
			if (!ChangeValue.IsValid() || ChangeValue->Type != EJson::Object)
			{
				OutError = {
					TEXT("ROLLBACK_FAILED"),
					FString::Printf(TEXT("Audit diff entry %d is not a JSON object."), Index),
					FString(),
					FString::Printf(TEXT("diff.changes[%d]"), Index),
					TEXT("Inspect the stored audit file for malformed diff entries.")
				};
				return false;
			}

			const TSharedPtr<FJsonObject> ChangeObject = ChangeValue->AsObject();
			FString Path;
			if (!ChangeObject->TryGetStringField(TEXT("path"), Path) || Path.IsEmpty())
			{
				OutError = {
					TEXT("ROLLBACK_FAILED"),
					FString::Printf(TEXT("Audit diff entry %d is missing a path."), Index),
					FString(),
					FString::Printf(TEXT("diff.changes[%d].path"), Index),
					TEXT("Inspect the stored audit file for malformed diff entries.")
				};
				return false;
			}

			const TSharedPtr<FJsonValue>* BeforeValue = ChangeObject->Values.Find(TEXT("before"));
			if (BeforeValue == nullptr)
			{
				OutError = {
					TEXT("ROLLBACK_FAILED"),
					FString::Printf(TEXT("Audit diff entry %d is missing a before value."), Index),
					FString(),
					FString::Printf(TEXT("diff.changes[%d].before"), Index),
					TEXT("Inspect the stored audit file for malformed diff entries.")
				};
				return false;
			}

			FUnrealAssistantPatchOperation Operation;
			Operation.Path = Path;
			if ((*BeforeValue).IsValid() && ((*BeforeValue)->Type == EJson::Null || (*BeforeValue)->Type == EJson::None))
			{
				Operation.Op = TEXT("remove");
			}
			else
			{
				Operation.Op = TEXT("replace");
				Operation.Value = CloneJsonValue(*BeforeValue);
			}
			OutPatchOperations.Add(MoveTemp(Operation));
		}

		return true;
	}
}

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

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::ListAssetsCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteListAssets(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::InspectAssetCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteInspectAsset(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::ExportAssetJsonCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteExportAssetJson(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::ApplyPatchCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteApplyPatch(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::GetAuditCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteGetAudit(EffectiveRequest);
		RecordRequest(EffectiveRequest.Command, Response);
		return Response;
	}

	if (EffectiveRequest.Command.Equals(UnrealAssistant::Protocol::RevertAuditCommand, ESearchCase::IgnoreCase))
	{
		Response = ExecuteRevertAudit(EffectiveRequest);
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
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::ListAssetsCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::InspectAssetCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::ExportAssetJsonCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::ApplyPatchCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::GetAuditCommand));
	AvailableCommands.Add(MakeShared<FJsonValueString>(UnrealAssistant::Protocol::RevertAuditCommand));
	Response.Result->SetArrayField(TEXT("available_commands"), AvailableCommands);

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteListAssets(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	FUnrealAssistantCommandError ValidationError;
	TArray<FString> PackageRoots;
	TArray<FString> ClassPaths;
	TArray<TPair<FName, FString>> TagFilters;
	if (!ReadStringArrayField(Request.Payload, TEXT("package_roots"), PackageRoots, ValidationError) ||
		!ReadStringArrayField(Request.Payload, TEXT("class_paths"), ClassPaths, ValidationError) ||
		!ReadStringMapField(Request.Payload, TEXT("tags"), TagFilters, ValidationError))
	{
		Response.Summary = TEXT("list_assets payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	FString NameContains;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetStringField(TEXT("name_contains"), NameContains);
	}

	bool bRecursive = true;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetBoolField(TEXT("recursive"), bRecursive);
	}

	double LimitValue = 100.0;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetNumberField(TEXT("limit"), LimitValue);
	}

	const int32 Limit = FMath::Clamp(FMath::RoundToInt(LimitValue), 1, 2000);

	FARFilter Filter;
	Filter.bRecursivePaths = bRecursive;
	for (const FString& PackageRoot : PackageRoots)
	{
		Filter.PackagePaths.Add(*PackageRoot);
	}

	for (const FString& ClassPath : ClassPaths)
	{
		const FTopLevelAssetPath AssetClassPath(ClassPath);
		if (!AssetClassPath.IsValid())
		{
			Response.Summary = TEXT("list_assets payload validation failed.");
			Response.Errors.Add({
				TEXT("INVALID_REQUEST"),
				FString::Printf(TEXT("Class path '%s' is not a valid top level asset path."), *ClassPath),
				FString(),
				TEXT("class_paths"),
				TEXT("Use values such as /Script/Engine.Blueprint or /Script/Engine.AnimMontage.")
			});
			return Response;
		}

		Filter.ClassPaths.Add(AssetClassPath);
	}

	for (const TPair<FName, FString>& TagFilter : TagFilters)
	{
		Filter.TagsAndValues.Add(TagFilter.Key, TagFilter.Value);
	}

	TArray<FAssetData> Assets;
	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	AssetRegistryModule.Get().GetAssets(Filter, Assets);

	if (!NameContains.IsEmpty())
	{
		Assets = Assets.FilterByPredicate([&NameContains](const FAssetData& AssetData)
		{
			return AssetData.AssetName.ToString().Contains(NameContains, ESearchCase::IgnoreCase);
		});
	}

	Algo::Sort(Assets, [](const FAssetData& Left, const FAssetData& Right)
	{
		if (Left.PackageName == Right.PackageName)
		{
			return Left.AssetName.LexicalLess(Right.AssetName);
		}

		return Left.PackageName.LexicalLess(Right.PackageName);
	});

	const bool bWasTruncated = Assets.Num() > Limit;
	if (bWasTruncated)
	{
		Assets.SetNum(Limit);
	}

	TArray<TSharedPtr<FJsonValue>> Items;
	Items.Reserve(Assets.Num());
	for (const FAssetData& AssetData : Assets)
	{
		TSharedPtr<FJsonObject> AssetObject = MakeShared<FJsonObject>();
		AddAssetSummaryFields(AssetObject, AssetData);
		Items.Add(MakeShared<FJsonValueObject>(AssetObject));
	}

	Response.bSuccess = true;
	Response.Summary = FString::Printf(TEXT("Listed %d assets."), Assets.Num());
	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::ListAssetsCommand);
	Response.Result->SetBoolField(TEXT("recursive"), bRecursive);
	Response.Result->SetNumberField(TEXT("limit"), Limit);
	Response.Result->SetBoolField(TEXT("truncated"), bWasTruncated);
	Response.Result->SetNumberField(TEXT("count"), Assets.Num());
	Response.Result->SetArrayField(TEXT("items"), Items);

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteInspectAsset(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	FString AssetPath;
	FUnrealAssistantCommandError ValidationError;
	if (!TryReadRequiredStringField(Request.Payload, TEXT("asset_path"), AssetPath, ValidationError))
	{
		Response.Summary = TEXT("inspect_asset payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	FAssetData AssetData;
	FUnrealAssistantCommandError ResolveError;
	if (!TryResolveAssetData(AssetPath, AssetData, ResolveError))
	{
		Response.Summary = TEXT("inspect_asset failed to resolve the requested asset.");
		Response.Errors.Add(ResolveError);
		return Response;
	}

	const FUnrealAssistantAssetSupport AssetSupport = FUnrealAssistantAssetExporter::DescribeSupport(AssetData);

	Response.bSuccess = true;
	Response.Summary = FString::Printf(TEXT("Inspected asset %s."), *AssetData.AssetName.ToString());
	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::InspectAssetCommand);
	AddAssetSummaryFields(Response.Result, AssetData);
	Response.Result->SetBoolField(TEXT("is_supported"), AssetSupport.bCanExport);
	if (!AssetSupport.AssetType.IsEmpty())
	{
		Response.Result->SetStringField(TEXT("asset_type"), AssetSupport.AssetType);
	}
	if (!AssetSupport.ExportProfile.IsEmpty())
	{
		Response.Result->SetStringField(TEXT("export_profile"), AssetSupport.ExportProfile);
	}

	AddStringArrayField(Response.Result, TEXT("supported_export_modes"), AssetSupport.SupportedExportModes);
	AddStringArrayField(Response.Result, TEXT("supported_patch_roots"), AssetSupport.SupportedPatchRoots);
	AddStringArrayField(Response.Result, TEXT("declared_patch_roots"), AssetSupport.DeclaredPatchRoots);
	Response.Result->SetBoolField(TEXT("supports_three_layer_model"), AssetSupport.bSupportsThreeLayerModel);
	if (AssetSupport.bSupportsThreeLayerModel)
	{
		Response.Result->SetObjectField(TEXT("three_layer_model"), MakeThreeLayerModelObject(AssetSupport.ThreeLayerModel));
	}

	if (AssetSupport.bCanExport)
	{
		TSharedPtr<FJsonObject> CapabilitiesObject = MakeShared<FJsonObject>();
		CapabilitiesObject->SetBoolField(TEXT("can_export"), true);
		CapabilitiesObject->SetBoolField(TEXT("can_patch"), AssetSupport.bCanPatch);
		CapabilitiesObject->SetBoolField(TEXT("supports_three_layer_model"), AssetSupport.bSupportsThreeLayerModel);
		if (!AssetSupport.ExportProfile.IsEmpty())
		{
			CapabilitiesObject->SetStringField(TEXT("export_profile"), AssetSupport.ExportProfile);
		}
		AddStringArrayField(CapabilitiesObject, TEXT("supported_export_modes"), AssetSupport.SupportedExportModes);
		AddStringArrayField(CapabilitiesObject, TEXT("supported_patch_roots"), AssetSupport.SupportedPatchRoots);
		AddStringArrayField(CapabilitiesObject, TEXT("declared_patch_roots"), AssetSupport.DeclaredPatchRoots);
		if (AssetSupport.bSupportsThreeLayerModel)
		{
			CapabilitiesObject->SetObjectField(TEXT("three_layer_model"), MakeThreeLayerModelObject(AssetSupport.ThreeLayerModel));
		}
		Response.Result->SetObjectField(TEXT("capabilities"), CapabilitiesObject);
	}

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteExportAssetJson(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	FString AssetPath;
	FUnrealAssistantCommandError ValidationError;
	if (!TryReadRequiredStringField(Request.Payload, TEXT("asset_path"), AssetPath, ValidationError))
	{
		Response.Summary = TEXT("export_asset_json payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	FString ExportMode = UnrealAssistant::Protocol::BridgeFullExportMode;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetStringField(TEXT("export_mode"), ExportMode);
	}
	ExportMode = ExportMode.TrimStartAndEnd().ToLower();
	if (ExportMode.IsEmpty())
	{
		ExportMode = UnrealAssistant::Protocol::BridgeFullExportMode;
	}

	FAssetData AssetData;
	FUnrealAssistantCommandError ResolveError;
	if (!TryResolveAssetData(AssetPath, AssetData, ResolveError))
	{
		Response.Summary = TEXT("export_asset_json failed to resolve the requested asset.");
		Response.Errors.Add(ResolveError);
		return Response;
	}

	UObject* Asset = AssetData.GetAsset();
	if (Asset == nullptr)
	{
		Response.Summary = TEXT("export_asset_json could not load the requested asset.");
		Response.Errors.Add({
			TEXT("ASSET_LOAD_FAILED"),
			FString::Printf(TEXT("Asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
			AssetData.PackageName.ToString(),
			TEXT("asset_path"),
			TEXT("Open the asset in the editor once or make sure it compiles cleanly, then retry.")
		});
		return Response;
	}

	FUnrealAssistantAssetExportResult ExportResult;
	FUnrealAssistantCommandError ExportError;
	if (!FUnrealAssistantAssetExporter::Export(AssetData, Asset, ExportMode, ExportResult, ExportError))
	{
		Response.Summary = TEXT("export_asset_json failed.");
		Response.Errors.Add(ExportError);
		return Response;
	}

	Response.bSuccess = true;
	Response.Summary = FString::Printf(TEXT("Exported %s as %s."), *AssetData.AssetName.ToString(), *ExportResult.ExportMode);
	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::ExportAssetJsonCommand);
	AddAssetSummaryFields(Response.Result, AssetData);
	Response.Result->SetStringField(TEXT("asset_type"), ExportResult.AssetType);
	Response.Result->SetStringField(TEXT("export_mode"), ExportResult.ExportMode);
	Response.Result->SetStringField(TEXT("export_json"), ExportResult.Json);

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteApplyPatch(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	const UUnrealAssistantSettings* Settings = GetDefault<UUnrealAssistantSettings>();

	FString AssetPath;
	FUnrealAssistantCommandError ValidationError;
	if (!TryReadRequiredStringField(Request.Payload, TEXT("asset_path"), AssetPath, ValidationError))
	{
		Response.Summary = TEXT("apply_patch payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	if (!IsAssetPathUnderAllowedRoots(AssetPath, Settings->AllowedWritePackageRoots))
	{
		Response.Summary = TEXT("apply_patch target is outside the allowed write roots.");
		Response.Errors.Add({
			TEXT("INVALID_PACKAGE_PATH"),
			FString::Printf(TEXT("Asset '%s' is outside the allowed write roots."), *AssetPath),
			AssetPath,
			TEXT("asset_path"),
			TEXT("Adjust AllowedWritePackageRoots in plugin settings if this asset should be writable.")
		});
		return Response;
	}

	TArray<FUnrealAssistantPatchOperation> PatchOperations;
	if (!TryReadPatchOperations(Request.Payload, PatchOperations, ValidationError))
	{
		Response.Summary = TEXT("apply_patch payload validation failed.");
		Response.Errors.Add(ValidationError);
		return Response;
	}

	FAssetData AssetData;
	FUnrealAssistantCommandError ResolveError;
	if (!TryResolveAssetData(AssetPath, AssetData, ResolveError))
	{
		Response.Summary = TEXT("apply_patch failed to resolve the requested asset.");
		Response.Errors.Add(ResolveError);
		return Response;
	}

	const FUnrealAssistantAssetSupport AssetSupport = FUnrealAssistantAssetExporter::DescribeSupport(AssetData);
	TArray<FUnrealAssistantCommandError> LayerValidationErrors;
	if (!UnrealAssistant::Patching::TryValidatePatchOperationsAgainstThreeLayerModel(AssetSupport, PatchOperations, LayerValidationErrors))
	{
		Response.Summary = TEXT("apply_patch rejected one or more non-executable three-layer routes.");
		Response.Errors = MoveTemp(LayerValidationErrors);
		AddPatchFailureContextFields(Response.Result, AssetData, AssetSupport, PatchOperations, UnrealAssistant::Protocol::ApplyPatchCommand, Request.bDryRun);
		return Response;
	}

	if (!FUnrealAssistantAssetPatchDispatcher::CanPatchAsset(AssetData))
	{
		Response.Summary = TEXT("apply_patch currently does not support the requested asset type.");
		Response.Errors.Add({
			TEXT("UNSUPPORTED_ASSET_TYPE"),
			FString::Printf(TEXT("Asset '%s' (%s) is not supported by the current patch dispatcher."), *AssetData.PackageName.ToString(), *AssetSupport.AssetType),
			AssetData.PackageName.ToString(),
			TEXT("asset_path"),
			UnrealAssistant::Patching::BuildPatchSupportHint(AssetSupport)
		});
		AddPatchFailureContextFields(Response.Result, AssetData, AssetSupport, PatchOperations, UnrealAssistant::Protocol::ApplyPatchCommand, Request.bDryRun);
		return Response;
	}

	const FString AssetType = FUnrealAssistantAssetPatchDispatcher::GetAssetType(AssetData);
	FUnrealAssistantAssetPatchResult PatchResult;
	FUnrealAssistantCommandError PatchError;
	const bool bSuccess = FUnrealAssistantAssetPatchDispatcher::ExecutePatch(
		AssetData,
		PatchOperations,
		Request.bDryRun,
		Request.RequestId,
		Settings->bAutoCompileBlueprints,
		Settings->bAutoSaveOnApply,
		PatchResult,
		PatchError);

	if (!bSuccess && PatchResult.Errors.IsEmpty() && !PatchError.Code.IsEmpty())
	{
		PatchResult.Errors.Add(PatchError);
	}

	UnrealAssistant::Patching::DecorateDiffWithLayerMetadata(AssetSupport, PatchResult.PreviewDiff);
	PatchResult.LayerSummary = UnrealAssistant::Patching::BuildLayerAuditSummary(AssetSupport, PatchOperations, PatchResult.PreviewDiff);

	Response.Errors = PatchResult.Errors;
	Response.Warnings = PatchResult.Warnings;
	AddPatchResultFields(Response.Result, AssetData, AssetType, PatchResult, UnrealAssistant::Protocol::ApplyPatchCommand, Request.bDryRun);

	if (!Request.bDryRun)
	{
		FUnrealAssistantAuditStore AuditStore(*Settings);
		FString AuditFilePath;
		FUnrealAssistantCommandError AuditError;
		const TSharedRef<FJsonObject> AuditRecord = BuildAuditRecord(
			UnrealAssistant::Protocol::ApplyPatchCommand,
			TEXT("update_asset"),
			AssetData,
			AssetType,
			Request.RequestId,
			FString(),
			false,
			PatchResult,
			bSuccess && PatchResult.Errors.IsEmpty());

		if (AuditStore.WriteRecord(AuditRecord, AuditFilePath, AuditError))
		{
			Response.Result->SetStringField(TEXT("audit_id"), AuditRecord->GetStringField(TEXT("audit_id")));
			Response.Result->SetStringField(TEXT("audit_file_path"), AuditFilePath);
		}
		else
		{
			Response.Errors.Add(AuditError);
		}
	}

	Response.bSuccess = bSuccess && Response.Errors.IsEmpty();
	Response.Summary = Request.bDryRun
		? FString::Printf(TEXT("%s patch dry-run planned %d change(s)."), *AssetType, PatchResult.PlannedChangeCount)
		: (Response.bSuccess
			? FString::Printf(TEXT("Applied %s patch with %d change(s)."), *AssetType, PatchResult.PlannedChangeCount)
			: TEXT("apply_patch failed."));

	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteGetAudit(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	const UUnrealAssistantSettings* Settings = GetDefault<UUnrealAssistantSettings>();
	FUnrealAssistantAuditStore AuditStore(*Settings);

	FString AuditId;
	FString AssetPath;
	bool bIncludeSnapshots = false;
	double RequestedLimit = static_cast<double>(Settings->AuditQueryLimit);

	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetStringField(TEXT("audit_id"), AuditId);
		Request.Payload->TryGetStringField(TEXT("asset_path"), AssetPath);
		Request.Payload->TryGetBoolField(TEXT("include_snapshots"), bIncludeSnapshots);
		Request.Payload->TryGetNumberField(TEXT("limit"), RequestedLimit);
	}

	const int32 Limit = FMath::Clamp(FMath::RoundToInt(RequestedLimit), 1, FMath::Clamp(Settings->AuditQueryLimit, 1, 200));
	TArray<TSharedPtr<FJsonObject>> Records;
	FUnrealAssistantCommandError AuditError;
	if (!AuditStore.QueryRecords(AuditId, AssetPath, Limit, bIncludeSnapshots, Records, AuditError))
	{
		Response.Summary = TEXT("get_audit failed.");
		Response.Errors.Add(AuditError);
		return Response;
	}

	TArray<TSharedPtr<FJsonValue>> Items;
	Items.Reserve(Records.Num());
	for (const TSharedPtr<FJsonObject>& Record : Records)
	{
		Items.Add(MakeShared<FJsonValueObject>(Record));
	}

	Response.bSuccess = true;
	Response.Summary = FString::Printf(TEXT("Retrieved %d audit record(s)."), Records.Num());
	Response.Result->SetStringField(TEXT("command"), UnrealAssistant::Protocol::GetAuditCommand);
	Response.Result->SetStringField(TEXT("audit_id"), AuditId);
	Response.Result->SetStringField(TEXT("asset_path"), AssetPath);
	Response.Result->SetBoolField(TEXT("include_snapshots"), bIncludeSnapshots);
	Response.Result->SetNumberField(TEXT("limit"), Limit);
	Response.Result->SetNumberField(TEXT("count"), Records.Num());
	Response.Result->SetArrayField(TEXT("items"), Items);
	return Response;
}

FUnrealAssistantCommandResponse FUnrealAssistantService::ExecuteRevertAudit(const FUnrealAssistantCommandRequest& Request) const
{
	FUnrealAssistantCommandResponse Response;
	Response.RequestId = Request.RequestId;

	const UUnrealAssistantSettings* Settings = GetDefault<UUnrealAssistantSettings>();
	FUnrealAssistantAuditStore AuditStore(*Settings);

	FString RequestedAuditId;
	FString RequestedAssetPath;
	if (Request.Payload.IsValid())
	{
		Request.Payload->TryGetStringField(TEXT("audit_id"), RequestedAuditId);
		Request.Payload->TryGetStringField(TEXT("asset_path"), RequestedAssetPath);
	}

	TSharedPtr<FJsonObject> SourceAuditRecord;
	FUnrealAssistantCommandError AuditError;
	if (!RequestedAuditId.IsEmpty())
	{
		if (!AuditStore.LoadRecordById(RequestedAuditId, SourceAuditRecord, AuditError))
		{
			Response.Summary = TEXT("revert_audit could not find the requested audit record.");
			Response.Errors.Add(AuditError);
			return Response;
		}
	}
	else
	{
		if (RequestedAssetPath.IsEmpty())
		{
			Response.Summary = TEXT("revert_audit payload validation failed.");
			Response.Errors.Add({
				TEXT("INVALID_REQUEST"),
				TEXT("revert_audit requires either audit_id or asset_path."),
				FString(),
				TEXT("payload"),
				TEXT("Provide audit_id for an exact rollback target or asset_path for the most recent audit.")
			});
			return Response;
		}

		TArray<TSharedPtr<FJsonObject>> Records;
		if (!AuditStore.QueryRecords(FString(), RequestedAssetPath, 1, true, Records, AuditError))
		{
			Response.Summary = TEXT("revert_audit could not query audit history.");
			Response.Errors.Add(AuditError);
			return Response;
		}

		if (Records.IsEmpty())
		{
			Response.Summary = TEXT("revert_audit could not find an audit record for the requested asset.");
			Response.Errors.Add({
				TEXT("AUDIT_NOT_FOUND"),
				FString::Printf(TEXT("No audit record was found for asset '%s'."), *RequestedAssetPath),
				RequestedAssetPath,
				TEXT("asset_path"),
				TEXT("Use get_audit first to inspect available rollback points.")
			});
			return Response;
		}

		SourceAuditRecord = Records[0];
	}

	if (!SourceAuditRecord.IsValid())
	{
		Response.Summary = TEXT("revert_audit could not resolve the source audit record.");
		Response.Errors.Add({
			TEXT("AUDIT_NOT_FOUND"),
			TEXT("The requested audit record is invalid or unreadable."),
			RequestedAssetPath,
			TEXT("audit_id"),
			TEXT("Use get_audit to inspect the stored rollback points.")
		});
		return Response;
	}

	FString AuditAssetPath;
	SourceAuditRecord->TryGetStringField(TEXT("asset_path"), AuditAssetPath);
	if (!IsAssetPathUnderAllowedRoots(AuditAssetPath, Settings->AllowedWritePackageRoots))
	{
		Response.Summary = TEXT("revert_audit target is outside the allowed write roots.");
		Response.Errors.Add({
			TEXT("INVALID_PACKAGE_PATH"),
			FString::Printf(TEXT("Asset '%s' is outside the allowed write roots."), *AuditAssetPath),
			AuditAssetPath,
			TEXT("asset_path"),
			TEXT("Adjust AllowedWritePackageRoots in plugin settings if this asset should be writable.")
		});
		return Response;
	}

	FAssetData AssetData;
	FUnrealAssistantCommandError ResolveError;
	if (!TryResolveAssetData(AuditAssetPath, AssetData, ResolveError))
	{
		Response.Summary = TEXT("revert_audit failed to resolve the target asset.");
		Response.Errors.Add(ResolveError);
		return Response;
	}

	const FUnrealAssistantAssetSupport AssetSupport = FUnrealAssistantAssetExporter::DescribeSupport(AssetData);
	if (!FUnrealAssistantAssetPatchDispatcher::CanPatchAsset(AssetData))
	{
		Response.Summary = TEXT("revert_audit currently does not support the requested asset type.");
		Response.Errors.Add({
			TEXT("ROLLBACK_FAILED"),
			FString::Printf(TEXT("Asset '%s' (%s) is not supported by the current patch dispatcher."), *AuditAssetPath, *AssetSupport.AssetType),
			AuditAssetPath,
			TEXT("asset_path"),
			UnrealAssistant::Patching::BuildPatchSupportHint(AssetSupport)
		});
		return Response;
	}

	TArray<FUnrealAssistantPatchOperation> InversePatchOperations;
	FUnrealAssistantCommandError InverseError;
	if (!TryBuildInversePatchOperationsFromAudit(SourceAuditRecord, InversePatchOperations, InverseError))
	{
		Response.Summary = TEXT("revert_audit could not build inverse operations from the audit record.");
		Response.Errors.Add(InverseError);
		return Response;
	}

	TArray<FUnrealAssistantCommandError> LayerValidationErrors;
	if (!UnrealAssistant::Patching::TryValidatePatchOperationsAgainstThreeLayerModel(AssetSupport, InversePatchOperations, LayerValidationErrors))
	{
		Response.Summary = TEXT("revert_audit rejected one or more non-executable three-layer routes.");
		Response.Errors = MoveTemp(LayerValidationErrors);
		AddPatchFailureContextFields(Response.Result, AssetData, AssetSupport, InversePatchOperations, UnrealAssistant::Protocol::RevertAuditCommand, Request.bDryRun);
		return Response;
	}

	FString SourceAuditId;
	SourceAuditRecord->TryGetStringField(TEXT("audit_id"), SourceAuditId);
	const FString AssetType = FUnrealAssistantAssetPatchDispatcher::GetAssetType(AssetData);

	FUnrealAssistantAssetPatchResult PatchResult;
	FUnrealAssistantCommandError PatchError;
	const bool bSuccess = FUnrealAssistantAssetPatchDispatcher::ExecutePatch(
		AssetData,
		InversePatchOperations,
		Request.bDryRun,
		Request.RequestId,
		Settings->bAutoCompileBlueprints,
		Settings->bAutoSaveOnApply,
		PatchResult,
		PatchError);

	if (!bSuccess && PatchResult.Errors.IsEmpty() && !PatchError.Code.IsEmpty())
	{
		PatchResult.Errors.Add(PatchError);
	}

	UnrealAssistant::Patching::DecorateDiffWithLayerMetadata(AssetSupport, PatchResult.PreviewDiff);
	PatchResult.LayerSummary = UnrealAssistant::Patching::BuildLayerAuditSummary(AssetSupport, InversePatchOperations, PatchResult.PreviewDiff);

	Response.Errors = PatchResult.Errors;
	Response.Warnings = PatchResult.Warnings;
	AddPatchResultFields(Response.Result, AssetData, AssetType, PatchResult, UnrealAssistant::Protocol::RevertAuditCommand, Request.bDryRun);
	Response.Result->SetStringField(TEXT("source_audit_id"), SourceAuditId);

	if (!Request.bDryRun)
	{
		FString AuditFilePath;
		FUnrealAssistantCommandError NewAuditError;
		const TSharedRef<FJsonObject> AuditRecord = BuildAuditRecord(
			UnrealAssistant::Protocol::RevertAuditCommand,
			TEXT("revert_asset"),
			AssetData,
			AssetType,
			Request.RequestId,
			SourceAuditId,
			false,
			PatchResult,
			bSuccess && PatchResult.Errors.IsEmpty());

		if (AuditStore.WriteRecord(AuditRecord, AuditFilePath, NewAuditError))
		{
			Response.Result->SetStringField(TEXT("audit_id"), AuditRecord->GetStringField(TEXT("audit_id")));
			Response.Result->SetStringField(TEXT("audit_file_path"), AuditFilePath);
		}
		else
		{
			Response.Errors.Add(NewAuditError);
		}
	}

	Response.bSuccess = bSuccess && Response.Errors.IsEmpty();
	Response.Summary = Request.bDryRun
		? FString::Printf(TEXT("Rollback dry-run planned %d change(s)."), PatchResult.PlannedChangeCount)
		: (Response.bSuccess
			? FString::Printf(TEXT("Reverted %s using audit '%s'."), *AssetType, *SourceAuditId)
			: TEXT("revert_audit failed."));

	return Response;
}

bool FUnrealAssistantService::TryResolveAssetData(const FString& AssetPath, FAssetData& OutAssetData, FUnrealAssistantCommandError& OutError) const
{
	if (AssetPath.IsEmpty())
	{
		OutError.Code = TEXT("INVALID_REQUEST");
		OutError.Message = TEXT("Asset path is required.");
		OutError.Path = TEXT("asset_path");
		OutError.Hint = TEXT("Use the asset_path returned by list_assets.");
		return false;
	}

	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

	auto TryResolveObjectPath = [&AssetRegistry, &OutAssetData](const FString& ObjectPath) -> bool
	{
		const FSoftObjectPath SoftObjectPath(ObjectPath);
		if (!SoftObjectPath.IsValid())
		{
			return false;
		}

		OutAssetData = AssetRegistry.GetAssetByObjectPath(SoftObjectPath);
		return OutAssetData.IsValid();
	};

	if (AssetPath.Contains(TEXT(".")) && TryResolveObjectPath(AssetPath))
	{
		return true;
	}

	if (FPackageName::IsValidLongPackageName(AssetPath))
	{
		TArray<FAssetData> PackageAssets;
		if (AssetRegistry.GetAssetsByPackageName(*AssetPath, PackageAssets) && !PackageAssets.IsEmpty())
		{
			Algo::Sort(PackageAssets, [](const FAssetData& Left, const FAssetData& Right)
			{
				return Left.GetObjectPathString() < Right.GetObjectPathString();
			});
			OutAssetData = PackageAssets[0];
			return true;
		}

		const FString AssetName = FPackageName::GetLongPackageAssetName(AssetPath);
		if (!AssetName.IsEmpty())
		{
			const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *AssetPath, *AssetName);
			if (TryResolveObjectPath(ObjectPath))
			{
				return true;
			}
		}
	}

	OutError.Code = TEXT("ASSET_NOT_FOUND");
	OutError.Message = FString::Printf(TEXT("Unable to resolve asset '%s' from the Asset Registry."), *AssetPath);
	OutError.AssetPath = AssetPath;
	OutError.Path = TEXT("asset_path");
	OutError.Hint = TEXT("Use a long package path like /Game/MyFolder/MyAsset or an object path like /Game/MyFolder/MyAsset.MyAsset.");
	return false;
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
