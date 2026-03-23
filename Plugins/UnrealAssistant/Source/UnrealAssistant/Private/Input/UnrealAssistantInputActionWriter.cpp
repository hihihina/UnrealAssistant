#include "Input/UnrealAssistantInputActionWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonValue.h"
#include "InputAction.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* InputActionPatchHint = TEXT("Use export_asset_json first to inspect writable InputAction routes.");

	enum class EInputActionFieldKind : uint8
	{
		ActionDescription,
		ValueType,
		AccumulationBehavior,
		TriggerWhenPaused,
		ConsumeInput,
		ConsumesActionAndAxisMappings,
		ReserveAllMappings
	};

	struct FInputActionRouteSpec
	{
		const TCHAR* Path;
		EInputActionFieldKind FieldKind;
	};

	struct FUnrealAssistantInputActionPatchStep
	{
		const FInputActionRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredInputActionState
	{
		FString ActionDescription;
		EInputActionValueType ValueType = EInputActionValueType::Boolean;
		EInputActionAccumulationBehavior AccumulationBehavior = EInputActionAccumulationBehavior::TakeHighestAbsoluteValue;
		bool bTriggerWhenPaused = false;
		bool bConsumeInput = true;
		bool bConsumesActionAndAxisMappings = false;
		bool bReserveAllMappings = false;
	};

	const FInputActionRouteSpec InputActionRouteSpecs[] = {
		{ TEXT("/defaults/action_description"), EInputActionFieldKind::ActionDescription },
		{ TEXT("/defaults/value_type"), EInputActionFieldKind::ValueType },
		{ TEXT("/defaults/accumulation_behavior"), EInputActionFieldKind::AccumulationBehavior },
		{ TEXT("/defaults/trigger_when_paused"), EInputActionFieldKind::TriggerWhenPaused },
		{ TEXT("/defaults/consume_input"), EInputActionFieldKind::ConsumeInput },
		{ TEXT("/defaults/consumes_action_and_axis_mappings"), EInputActionFieldKind::ConsumesActionAndAxisMappings },
		{ TEXT("/defaults/reserve_all_mappings"), EInputActionFieldKind::ReserveAllMappings }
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

	const FInputActionRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FInputActionRouteSpec& Spec : InputActionRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = InputActionPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetDefaultsObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutDefaults)
	{
		OutDefaults.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* DefaultsValue = Snapshot->Values.Find(TEXT("defaults"));
		if (DefaultsValue == nullptr || !DefaultsValue->IsValid() || (*DefaultsValue)->Type != EJson::Object)
		{
			return false;
		}

		OutDefaults = (*DefaultsValue)->AsObject();
		return OutDefaults.IsValid();
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FInputActionRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			return MakeShared<FJsonValueNull>();
		}

		FString FieldName = NormalizePatchPath(Spec.Path);
		FieldName.RightChopInline(FString(TEXT("/defaults/")).Len(), EAllowShrinking::No);
		if (const TSharedPtr<FJsonValue>* Value = Defaults->Values.Find(FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	bool TryReadBool(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
	{
		if (!Value.IsValid() || Value->Type != EJson::Boolean)
		{
			return false;
		}

		OutBool = Value->AsBool();
		return true;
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

	template <typename EnumType>
	bool TryResolveEnumValueByName(const FString& InputName, EnumType& OutValue, FString& OutCanonicalName)
	{
		OutCanonicalName.Reset();

		const UEnum* Enum = StaticEnum<EnumType>();
		if (Enum == nullptr)
		{
			return false;
		}

		const FString TrimmedInput = InputName.TrimStartAndEnd();
		if (TrimmedInput.IsEmpty())
		{
			return false;
		}

		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const int64 CandidateValue = Enum->GetValueByIndex(Index);
			if (CandidateValue == INDEX_NONE)
			{
				continue;
			}

			const FString CanonicalName = Enum->GetNameStringByIndex(Index);
			const FString FullyQualifiedName = Enum->GetNameByIndex(Index).ToString();
			const FString DisplayName = Enum->GetDisplayNameTextByIndex(Index).ToString();
			if (CanonicalName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				FullyQualifiedName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				DisplayName.Equals(TrimmedInput, ESearchCase::IgnoreCase))
			{
				OutValue = static_cast<EnumType>(CandidateValue);
				OutCanonicalName = CanonicalName;
				return true;
			}
		}

		return false;
	}

	bool TryCanonicalizeValue(
		const FInputActionRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EInputActionFieldKind::ActionDescription:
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
		case EInputActionFieldKind::ValueType:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an input action value type string.");
				return false;
			}

			EInputActionValueType EnumValue = EInputActionValueType::Boolean;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Input action value type '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EInputActionFieldKind::AccumulationBehavior:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an accumulation behavior string.");
				return false;
			}

			EInputActionAccumulationBehavior EnumValue = EInputActionAccumulationBehavior::TakeHighestAbsoluteValue;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Input action accumulation behavior '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EInputActionFieldKind::TriggerWhenPaused:
		case EInputActionFieldKind::ConsumeInput:
		case EInputActionFieldKind::ConsumesActionAndAxisMappings:
		case EInputActionFieldKind::ReserveAllMappings:
		{
			bool bValue = false;
			if (!TryReadBool(InputValue, bValue))
			{
				OutReason = TEXT("Expected a boolean value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueBoolean>(bValue);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported InputAction patch field.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantInputActionPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(OutPreviewSnapshot, Defaults))
		{
			OutReason = TEXT("InputAction preview snapshot is missing defaults.");
			return false;
		}

		for (const FUnrealAssistantInputActionPatchStep& Step : Steps)
		{
			FString FieldName = NormalizePatchPath(Step.RouteSpec->Path);
			FieldName.RightChopInline(FString(TEXT("/defaults/")).Len(), EAllowShrinking::No);
			Defaults->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredInputActionState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			OutReason = TEXT("InputAction preview snapshot is missing defaults.");
			return false;
		}

		if (!Defaults->TryGetStringField(TEXT("action_description"), OutState.ActionDescription))
		{
			OutReason = TEXT("InputAction preview snapshot is missing defaults.action_description.");
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!Defaults->TryGetStringField(TEXT("value_type"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.ValueType, CanonicalName))
			{
				OutReason = TEXT("InputAction preview snapshot is missing or has an invalid defaults.value_type.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!Defaults->TryGetStringField(TEXT("accumulation_behavior"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.AccumulationBehavior, CanonicalName))
			{
				OutReason = TEXT("InputAction preview snapshot is missing or has an invalid defaults.accumulation_behavior.");
				return false;
			}
		}

		if (!Defaults->TryGetBoolField(TEXT("trigger_when_paused"), OutState.bTriggerWhenPaused) ||
			!Defaults->TryGetBoolField(TEXT("consume_input"), OutState.bConsumeInput) ||
			!Defaults->TryGetBoolField(TEXT("consumes_action_and_axis_mappings"), OutState.bConsumesActionAndAxisMappings) ||
			!Defaults->TryGetBoolField(TEXT("reserve_all_mappings"), OutState.bReserveAllMappings))
		{
			OutReason = TEXT("InputAction preview snapshot is missing one or more boolean defaults fields.");
			return false;
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FInputActionRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& OldValue,
		const TSharedPtr<FJsonValue>& NewValue)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Spec.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(NewValue);
	}

	bool DoWritableRouteValuesMatch(const TSharedPtr<FJsonObject>& LeftSnapshot, const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FInputActionRouteSpec& Spec : InputActionRouteSpecs)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentValue(LeftSnapshot, Spec),
				GetCurrentValue(RightSnapshot, Spec)))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantInputActionPatchStep>& OutSteps,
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
					FString::Printf(TEXT("InputAction route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FInputActionRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("InputAction route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active InputAction /defaults routes. Structural trigger and modifier routes remain declaration-only for now.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeValue(*RouteSpec, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalReason,
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentValue(BeforeSnapshot, *RouteSpec);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current InputAction value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantInputActionPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UInputAction* InputAction, const FDesiredInputActionState& DesiredState, FString& OutReason)
	{
		if (InputAction == nullptr)
		{
			OutReason = TEXT("InputAction is null.");
			return false;
		}

		InputAction->Modify();
		InputAction->PreEditChange(nullptr);
		InputAction->ActionDescription = FText::FromString(DesiredState.ActionDescription);
		InputAction->ValueType = DesiredState.ValueType;
		InputAction->AccumulationBehavior = DesiredState.AccumulationBehavior;
		InputAction->bTriggerWhenPaused = DesiredState.bTriggerWhenPaused;
		InputAction->bConsumeInput = DesiredState.bConsumeInput;
		InputAction->bConsumesActionAndAxisMappings = DesiredState.bConsumesActionAndAxisMappings;
		InputAction->bReserveAllMappings = DesiredState.bReserveAllMappings;
		InputAction->PostEditChange();
		InputAction->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UInputAction* InputAction,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputAction, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantInputActionPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantInputActionPatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, *Step.RouteSpec, Step.OldValue, Step.NewValue);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputAction assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save InputAction assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective InputAction changes were planned."));
			return true;
		}

		FDesiredInputActionState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(InputAction, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(InputAction, TEXT("InputAction"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputAction auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputAction, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live InputAction result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantInputActionWriter::ExecutePatch(
	const FAssetData& AssetData,
	UInputAction* InputAction,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, InputAction, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
