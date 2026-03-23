#include "Input/UnrealAssistantInputMappingContextWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonValue.h"
#include "InputMappingContext.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* InputMappingContextPatchHint = TEXT("Use export_asset_json first to inspect writable InputMappingContext routes.");

	enum class EInputMappingContextFieldKind : uint8
	{
		ContextDescription,
		RegistrationTrackingMode,
		InputModeFilterOptions
	};

	struct FInputMappingContextRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectName;
		const TCHAR* FieldName;
		EInputMappingContextFieldKind FieldKind;
	};

	struct FUnrealAssistantInputMappingContextPatchStep
	{
		const FInputMappingContextRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredInputMappingContextState
	{
		FString ContextDescription;
		EMappingContextRegistrationTrackingMode RegistrationTrackingMode = EMappingContextRegistrationTrackingMode::Untracked;
		EMappingContextInputModeFilterOptions InputModeFilterOptions = EMappingContextInputModeFilterOptions::UseProjectDefaultQuery;
	};

	const FInputMappingContextRouteSpec InputMappingContextRouteSpecs[] = {
		{ TEXT("/defaults/context_description"), TEXT("defaults"), TEXT("context_description"), EInputMappingContextFieldKind::ContextDescription },
		{ TEXT("/defaults/registration_tracking_mode"), TEXT("defaults"), TEXT("registration_tracking_mode"), EInputMappingContextFieldKind::RegistrationTrackingMode },
		{ TEXT("/input_mode_filter/options"), TEXT("input_mode_filter"), TEXT("options"), EInputMappingContextFieldKind::InputModeFilterOptions }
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

	const FInputMappingContextRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FInputMappingContextRouteSpec& Spec : InputMappingContextRouteSpecs)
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
		const FString& Hint = InputMappingContextPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetObjectField(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TCHAR* ObjectName,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* ObjectValue = Snapshot->Values.Find(ObjectName);
		if (ObjectValue == nullptr || !ObjectValue->IsValid() || (*ObjectValue)->Type != EJson::Object)
		{
			return false;
		}

		OutObject = (*ObjectValue)->AsObject();
		return OutObject.IsValid();
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FInputMappingContextRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Object;
		if (!TryGetObjectField(Snapshot, Spec.ObjectName, Object))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Object->Values.Find(Spec.FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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
		const FInputMappingContextRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EInputMappingContextFieldKind::ContextDescription:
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
		case EInputMappingContextFieldKind::RegistrationTrackingMode:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a registration tracking mode string.");
				return false;
			}

			EMappingContextRegistrationTrackingMode EnumValue = EMappingContextRegistrationTrackingMode::Untracked;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Registration tracking mode '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EInputMappingContextFieldKind::InputModeFilterOptions:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an input mode filter option string.");
				return false;
			}

			EMappingContextInputModeFilterOptions EnumValue = EMappingContextInputModeFilterOptions::UseProjectDefaultQuery;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Input mode filter option '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported InputMappingContext patch field.");
			return false;
		}
	}

	TSharedPtr<FJsonObject> MakeEmptyQueryObject()
	{
		TSharedPtr<FJsonObject> EmptyQuery = MakeShared<FJsonObject>();
		EmptyQuery->SetBoolField(TEXT("is_empty"), true);
		EmptyQuery->SetStringField(TEXT("description"), FString());
		EmptyQuery->SetArrayField(TEXT("tags"), {});
		return EmptyQuery;
	}

	bool TryApplyDerivedPreviewState(const TSharedPtr<FJsonObject>& PreviewSnapshot, FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		TSharedPtr<FJsonObject> InputModeFilter;
		if (!TryGetObjectField(PreviewSnapshot, TEXT("defaults"), Defaults) ||
			!TryGetObjectField(PreviewSnapshot, TEXT("input_mode_filter"), InputModeFilter))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing defaults or input_mode_filter.");
			return false;
		}

		FString OptionsName;
		if (!InputModeFilter->TryGetStringField(TEXT("options"), OptionsName))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing input_mode_filter.options.");
			return false;
		}

		EMappingContextInputModeFilterOptions FilterOptions = EMappingContextInputModeFilterOptions::UseProjectDefaultQuery;
		FString CanonicalName;
		if (!TryResolveEnumValueByName(OptionsName, FilterOptions, CanonicalName))
		{
			OutReason = TEXT("InputMappingContext preview snapshot has an invalid input_mode_filter.options value.");
			return false;
		}

		const bool bShouldFilter = FilterOptions != EMappingContextInputModeFilterOptions::DoNotFilter;
		Defaults->SetBoolField(TEXT("should_filter_by_input_mode"), bShouldFilter);
		InputModeFilter->SetBoolField(TEXT("should_filter_by_input_mode"), bShouldFilter);

		if (FilterOptions == EMappingContextInputModeFilterOptions::DoNotFilter)
		{
			InputModeFilter->SetObjectField(TEXT("resolved_query"), MakeEmptyQueryObject());
		}
		else if (FilterOptions == EMappingContextInputModeFilterOptions::UseCustomQuery)
		{
			const TSharedPtr<FJsonValue>* QueryOverrideValue = InputModeFilter->Values.Find(TEXT("query_override"));
			if (QueryOverrideValue != nullptr && QueryOverrideValue->IsValid())
			{
				InputModeFilter->SetField(TEXT("resolved_query"), UnrealAssistant::Patching::CloneJsonValue(*QueryOverrideValue));
			}
		}

		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantInputMappingContextPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantInputMappingContextPatchStep& Step : Steps)
		{
			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetObjectField(OutPreviewSnapshot, Step.RouteSpec->ObjectName, TargetObject))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext preview snapshot is missing '%s'."), Step.RouteSpec->ObjectName);
				return false;
			}

			TargetObject->SetField(Step.RouteSpec->FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return TryApplyDerivedPreviewState(OutPreviewSnapshot, OutReason);
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredInputMappingContextState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		TSharedPtr<FJsonObject> InputModeFilter;
		if (!TryGetObjectField(Snapshot, TEXT("defaults"), Defaults) ||
			!TryGetObjectField(Snapshot, TEXT("input_mode_filter"), InputModeFilter))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing defaults or input_mode_filter.");
			return false;
		}

		if (!Defaults->TryGetStringField(TEXT("context_description"), OutState.ContextDescription))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing defaults.context_description.");
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!Defaults->TryGetStringField(TEXT("registration_tracking_mode"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.RegistrationTrackingMode, CanonicalName))
			{
				OutReason = TEXT("InputMappingContext preview snapshot has an invalid defaults.registration_tracking_mode value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!InputModeFilter->TryGetStringField(TEXT("options"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.InputModeFilterOptions, CanonicalName))
			{
				OutReason = TEXT("InputMappingContext preview snapshot has an invalid input_mode_filter.options value.");
				return false;
			}
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FInputMappingContextRouteSpec& Spec,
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
		for (const FInputMappingContextRouteSpec& Spec : InputMappingContextRouteSpecs)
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
		TArray<FUnrealAssistantInputMappingContextPatchStep>& OutSteps,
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
					FString::Printf(TEXT("InputMappingContext route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FInputMappingContextRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("InputMappingContext route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active InputMappingContext /defaults or /input_mode_filter routes. Mapping topology and query_override edits remain declaration-only for now.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current InputMappingContext value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantInputMappingContextPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool SetEnumPropertyByName(UInputMappingContext* InputMappingContext, const TCHAR* PropertyName, int64 Value, FString& OutReason)
	{
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		FEnumProperty* EnumProperty = FindFProperty<FEnumProperty>(UInputMappingContext::StaticClass(), PropertyName);
		if (EnumProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("InputMappingContext property '%s' could not be found."), PropertyName);
			return false;
		}

		FNumericProperty* UnderlyingProperty = EnumProperty->GetUnderlyingProperty();
		if (UnderlyingProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("InputMappingContext enum property '%s' has no underlying numeric property."), PropertyName);
			return false;
		}

		void* ValuePtr = EnumProperty->ContainerPtrToValuePtr<void>(InputMappingContext);
		if (ValuePtr == nullptr)
		{
			OutReason = FString::Printf(TEXT("InputMappingContext enum property '%s' has no writable storage."), PropertyName);
			return false;
		}

		UnderlyingProperty->SetIntPropertyValue(ValuePtr, Value);
		return true;
	}

	bool TryApplyDesiredState(UInputMappingContext* InputMappingContext, const FDesiredInputMappingContextState& DesiredState, FString& OutReason)
	{
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		InputMappingContext->Modify();
		InputMappingContext->PreEditChange(nullptr);
		InputMappingContext->ContextDescription = FText::FromString(DesiredState.ContextDescription);

		if (!SetEnumPropertyByName(InputMappingContext, TEXT("RegistrationTrackingMode"), static_cast<int64>(DesiredState.RegistrationTrackingMode), OutReason))
		{
			return false;
		}

		if (!SetEnumPropertyByName(InputMappingContext, TEXT("InputModeFilterOptions"), static_cast<int64>(DesiredState.InputModeFilterOptions), OutReason))
		{
			return false;
		}

		InputMappingContext->PostEditChange();
		InputMappingContext->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UInputMappingContext* InputMappingContext,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputMappingContext, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantInputMappingContextPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantInputMappingContextPatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputMappingContext assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save InputMappingContext assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective InputMappingContext changes were planned."));
			return true;
		}

		FDesiredInputMappingContextState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(InputMappingContext, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(InputMappingContext, TEXT("InputMappingContext"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputMappingContext auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputMappingContext, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live InputMappingContext result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantInputMappingContextWriter::ExecutePatch(
	const FAssetData& AssetData,
	UInputMappingContext* InputMappingContext,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, InputMappingContext, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
