#include "AI/UnrealAssistantBlackboardDataWriter.h"

#include "AssetRegistry/AssetData.h"
#include "BehaviorTree/BlackboardData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* BlackboardDataPatchHint = TEXT("Use export_asset_json first and patch existing local keys via /keys/<KeyNameOrIndex>/description, /category, or /instance_synced.");

	enum class EBlackboardKeyFieldKind : uint8
	{
		Description,
		Category,
		InstanceSynced
	};

	struct FResolvedBlackboardKeyBinding
	{
		int32 KeyIndex = INDEX_NONE;
		FString KeyName;
		EBlackboardKeyFieldKind FieldKind = EBlackboardKeyFieldKind::Description;
		FString RoutePath;
	};

	struct FUnrealAssistantBlackboardPatchStep
	{
		FResolvedBlackboardKeyBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	FString NormalizePatchPath(const FString& Path)
	{
		FString Normalized = Path;
		Normalized.TrimStartAndEndInline();
		if (!Normalized.StartsWith(TEXT("/"), ESearchCase::CaseSensitive))
		{
			Normalized = TEXT("/") + Normalized;
		}
		return Normalized;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = BlackboardDataPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryReadString(const TSharedPtr<FJsonValue>& Value, FString& OutString)
	{
		if (!Value.IsValid() || Value->Type != EJson::String)
		{
			return false;
		}

		OutString = Value->AsString();
		return true;
	}

	bool TryReadBoolish(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
	{
		if (!Value.IsValid())
		{
			return false;
		}

		if (Value->Type == EJson::Boolean)
		{
			OutBool = Value->AsBool();
			return true;
		}

		if (Value->Type == EJson::Number)
		{
			OutBool = !FMath::IsNearlyZero(Value->AsNumber());
			return true;
		}

		return false;
	}

	bool TryResolveKeyIndex(UBlackboardData* BlackboardData, const FString& Selector, int32& OutKeyIndex, FString& OutReason)
	{
		OutKeyIndex = INDEX_NONE;
		if (BlackboardData == nullptr)
		{
			OutReason = TEXT("BlackboardData is null.");
			return false;
		}

		if (Selector.IsNumeric())
		{
			const int32 ParsedIndex = FCString::Atoi(*Selector);
			if (!BlackboardData->Keys.IsValidIndex(ParsedIndex))
			{
				OutReason = FString::Printf(TEXT("Blackboard key index '%s' is out of range."), *Selector);
				return false;
			}

			OutKeyIndex = ParsedIndex;
			return true;
		}

		for (int32 Index = 0; Index < BlackboardData->Keys.Num(); ++Index)
		{
			if (BlackboardData->Keys[Index].EntryName.ToString().Equals(Selector, ESearchCase::CaseSensitive))
			{
				OutKeyIndex = Index;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Blackboard key '%s' was not found among local keys."), *Selector);
		return false;
	}

	bool TryParseKeyRoute(
		UBlackboardData* BlackboardData,
		const FString& Path,
		FResolvedBlackboardKeyBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 3 || !Tokens[0].Equals(TEXT("keys"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("BlackboardData writable routes must be shaped like /keys/<KeyNameOrIndex>/<field>.");
			return false;
		}

		if (!TryResolveKeyIndex(BlackboardData, Tokens[1], OutBinding.KeyIndex, OutReason))
		{
			return false;
		}

		OutBinding.KeyName = BlackboardData->Keys[OutBinding.KeyIndex].EntryName.ToString();
		OutBinding.RoutePath = FString::Printf(TEXT("/keys/%s/%s"), *Tokens[1], *Tokens[2]);

		if (Tokens[2].Equals(TEXT("description"), ESearchCase::CaseSensitive))
		{
			OutBinding.FieldKind = EBlackboardKeyFieldKind::Description;
			return true;
		}

		if (Tokens[2].Equals(TEXT("category"), ESearchCase::CaseSensitive))
		{
			OutBinding.FieldKind = EBlackboardKeyFieldKind::Category;
			return true;
		}

		if (Tokens[2].Equals(TEXT("instance_synced"), ESearchCase::CaseSensitive))
		{
			OutBinding.FieldKind = EBlackboardKeyFieldKind::InstanceSynced;
			return true;
		}

		OutReason = TEXT("Only /description, /category, and /instance_synced are currently writable on existing blackboard keys.");
		return false;
	}

	TSharedPtr<FJsonObject> GetKeyEntryObject(const TSharedPtr<FJsonObject>& Snapshot, int32 KeyIndex)
	{
		if (!Snapshot.IsValid())
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* KeysArray = nullptr;
		if (!Snapshot->TryGetArrayField(TEXT("keys"), KeysArray) || KeysArray == nullptr || !KeysArray->IsValidIndex(KeyIndex))
		{
			return nullptr;
		}

		const TSharedPtr<FJsonValue>& EntryValue = (*KeysArray)[KeyIndex];
		return EntryValue.IsValid() && EntryValue->Type == EJson::Object ? EntryValue->AsObject() : nullptr;
	}

	TSharedPtr<FJsonValue> GetCurrentKeyFieldValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedBlackboardKeyBinding& Binding)
	{
		const TSharedPtr<FJsonObject> EntryObject = GetKeyEntryObject(Snapshot, Binding.KeyIndex);
		if (!EntryObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TCHAR* FieldName = TEXT("description");
		switch (Binding.FieldKind)
		{
		case EBlackboardKeyFieldKind::Description:
			FieldName = TEXT("description");
			break;
		case EBlackboardKeyFieldKind::Category:
			FieldName = TEXT("category");
			break;
		case EBlackboardKeyFieldKind::InstanceSynced:
			FieldName = TEXT("instance_synced");
			break;
		}

		const TSharedPtr<FJsonValue>* FieldValue = EntryObject->Values.Find(FieldName);
		return FieldValue != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*FieldValue) : MakeShared<FJsonValueNull>();
	}

	bool TryCanonicalizeValue(
		const FResolvedBlackboardKeyBinding& Binding,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Binding.FieldKind)
		{
		case EBlackboardKeyFieldKind::Description:
		case EBlackboardKeyFieldKind::Category:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected a string value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(StringValue);
			return true;
		}
		case EBlackboardKeyFieldKind::InstanceSynced:
		{
			bool bValue = false;
			if (!TryReadBoolish(InputValue, bValue))
			{
				OutReason = TEXT("Expected a boolean or 0/1 number for instance_synced.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(bValue ? 1.0 : 0.0);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported blackboard key field.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantBlackboardPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantBlackboardPatchStep& Step : Steps)
		{
			const TSharedPtr<FJsonObject> EntryObject = GetKeyEntryObject(OutPreviewSnapshot, Step.Binding.KeyIndex);
			if (!EntryObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("Preview snapshot is missing blackboard key '%s'."), *Step.Binding.KeyName);
				return false;
			}

			switch (Step.Binding.FieldKind)
			{
			case EBlackboardKeyFieldKind::Description:
				EntryObject->SetField(TEXT("description"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				break;
			case EBlackboardKeyFieldKind::Category:
				EntryObject->SetField(TEXT("category"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				break;
			case EBlackboardKeyFieldKind::InstanceSynced:
				EntryObject->SetField(TEXT("instance_synced"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				break;
			}
		}

		return true;
	}

	void AddStepIfChanged(TArray<FUnrealAssistantJsonPatchChange>& OutChanges, const FUnrealAssistantBlackboardPatchStep& Step)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Step.Binding.RoutePath;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
	}

	bool DoWritableRouteValuesMatch(
		const TArray<FUnrealAssistantBlackboardPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantBlackboardPatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentKeyFieldValue(LeftSnapshot, Step.Binding),
				GetCurrentKeyFieldValue(RightSnapshot, Step.Binding)))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UBlackboardData* BlackboardData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBlackboardPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("BlackboardData route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FResolvedBlackboardKeyBinding Binding;
			FString ResolveReason;
			if (!TryParseKeyRoute(BlackboardData, Operation.Path, Binding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeValue(Binding, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentKeyFieldValue(BeforeSnapshot, Binding);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current BlackboardData value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantBlackboardPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Binding = Binding;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyPatchSteps(UBlackboardData* BlackboardData, const TArray<FUnrealAssistantBlackboardPatchStep>& Steps, FString& OutReason)
	{
		if (BlackboardData == nullptr)
		{
			OutReason = TEXT("BlackboardData is null.");
			return false;
		}

		BlackboardData->Modify();
		BlackboardData->PreEditChange(nullptr);
		for (const FUnrealAssistantBlackboardPatchStep& Step : Steps)
		{
			if (!BlackboardData->Keys.IsValidIndex(Step.Binding.KeyIndex))
			{
				OutReason = FString::Printf(TEXT("Blackboard key index %d is no longer valid."), Step.Binding.KeyIndex);
				return false;
			}

			FBlackboardEntry& Entry = BlackboardData->Keys[Step.Binding.KeyIndex];
			switch (Step.Binding.FieldKind)
			{
			case EBlackboardKeyFieldKind::Description:
#if WITH_EDITORONLY_DATA
				Entry.EntryDescription = Step.NewValue->AsString();
#else
				OutReason = TEXT("Blackboard key descriptions are editor-only and not writable in this build.");
				return false;
#endif
				break;
			case EBlackboardKeyFieldKind::Category:
#if WITH_EDITORONLY_DATA
				Entry.EntryCategory = FName(*Step.NewValue->AsString());
#else
				OutReason = TEXT("Blackboard key categories are editor-only and not writable in this build.");
				return false;
#endif
				break;
			case EBlackboardKeyFieldKind::InstanceSynced:
				Entry.bInstanceSynced = Step.NewValue->AsNumber() > 0.5 ? 1 : 0;
				break;
			}
		}

		BlackboardData->UpdateIfHasSynchronizedKeys();
		BlackboardData->UpdateParentKeys();
		BlackboardData->UpdateKeyIDs();
		BlackboardData->PostEditChange();
		BlackboardData->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UBlackboardData* BlackboardData,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlackboardData, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBlackboardPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, BlackboardData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantBlackboardPatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, Step);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlackboardData assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save BlackboardData assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective BlackboardData changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(BlackboardData, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(BlackboardData, TEXT("BlackboardData"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlackboardData auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlackboardData, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live BlackboardData result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantBlackboardDataWriter::ExecutePatch(
	const FAssetData& AssetData,
	UBlackboardData* BlackboardData,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, BlackboardData, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
