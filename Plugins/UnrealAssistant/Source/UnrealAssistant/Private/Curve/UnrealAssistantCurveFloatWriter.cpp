#include "Curve/UnrealAssistantCurveFloatWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Curves/CurveFloat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* CurveFloatPatchHint = TEXT("Use export_asset_json first to inspect writable CurveFloat defaults routes.");

	enum class ECurveFloatFieldKind : uint8
	{
		IsEventCurve,
		DefaultValue,
		PreInfinityExtrap,
		PostInfinityExtrap
	};

	struct FCurveFloatRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* FieldName;
		ECurveFloatFieldKind FieldKind;
	};

	struct FUnrealAssistantCurveFloatPatchStep
	{
		const FCurveFloatRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredCurveFloatState
	{
		bool bIsEventCurve = false;
		bool bHasDefaultValue = false;
		float DefaultValue = 0.0f;
		ERichCurveExtrapolation PreInfinityExtrap = RCCE_Constant;
		ERichCurveExtrapolation PostInfinityExtrap = RCCE_Constant;
	};

	const FCurveFloatRouteSpec CurveFloatRouteSpecs[] = {
		{ TEXT("/defaults/is_event_curve"), TEXT("is_event_curve"), ECurveFloatFieldKind::IsEventCurve },
		{ TEXT("/defaults/default_value"), TEXT("default_value"), ECurveFloatFieldKind::DefaultValue },
		{ TEXT("/defaults/pre_infinity_extrap"), TEXT("pre_infinity_extrap"), ECurveFloatFieldKind::PreInfinityExtrap },
		{ TEXT("/defaults/post_infinity_extrap"), TEXT("post_infinity_extrap"), ECurveFloatFieldKind::PostInfinityExtrap }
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

	const FCurveFloatRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FCurveFloatRouteSpec& Spec : CurveFloatRouteSpecs)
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
		const FString& Hint = CurveFloatPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	template <typename EnumType>
	FString GetEnumValueName(EnumType Value)
	{
		if (const UEnum* Enum = StaticEnum<EnumType>())
		{
			return Enum->GetNameStringByValue(static_cast<int64>(Value));
		}

		return LexToString(static_cast<int64>(Value));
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

	int32 GetSnapshotKeyCount(const TSharedPtr<FJsonObject>& Snapshot)
	{
		if (!Snapshot.IsValid())
		{
			return 0;
		}

		const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
		if (Snapshot->TryGetArrayField(TEXT("keys"), Keys) && Keys != nullptr)
		{
			return Keys->Num();
		}

		return 0;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FCurveFloatRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Defaults->Values.Find(Spec.FieldName))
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

	bool TryReadNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return FMath::IsFinite(OutNumber);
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
	bool TryResolveEnumValueByName(
		const FString& InputName,
		EnumType& OutValue,
		FString& OutCanonicalName)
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
		const FCurveFloatRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case ECurveFloatFieldKind::IsEventCurve:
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

		case ECurveFloatFieldKind::DefaultValue:
		{
			if (!InputValue.IsValid() || InputValue->Type == EJson::Null)
			{
				OutValue = MakeShared<FJsonValueNull>();
				return true;
			}

			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a finite number or null for default_value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}

		case ECurveFloatFieldKind::PreInfinityExtrap:
		case ECurveFloatFieldKind::PostInfinityExtrap:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an extrapolation enum name.");
				return false;
			}

			ERichCurveExtrapolation EnumValue = RCCE_Constant;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Unknown ERichCurveExtrapolation value '%s'."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}

		default:
			OutReason = TEXT("Unsupported CurveFloat patch field.");
			return false;
		}
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantCurveFloatPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			OutReason = TEXT("CurveFloat preview snapshot is missing the defaults block.");
			return false;
		}

		if (!Step.NewValue.IsValid() || Step.NewValue->Type == EJson::Null)
		{
			Defaults->RemoveField(Step.RouteSpec->FieldName);
		}
		else
		{
			Defaults->SetField(Step.RouteSpec->FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool TryReadRouteBool(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FCurveFloatRouteSpec& Spec,
		bool& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		if (!TryReadBool(Value, OutValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid boolean at '%s'."), Spec.Path);
			return false;
		}

		return true;
	}

	bool TryReadRouteOptionalFloat(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FCurveFloatRouteSpec& Spec,
		bool& bOutHasValue,
		float& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		if (!Value.IsValid() || Value->Type == EJson::Null)
		{
			bOutHasValue = false;
			OutValue = 0.0f;
			return true;
		}

		double NumberValue = 0.0;
		if (!TryReadNumber(Value, NumberValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid number at '%s'."), Spec.Path);
			return false;
		}

		bOutHasValue = true;
		OutValue = static_cast<float>(NumberValue);
		return true;
	}

	bool TryReadRouteExtrapolation(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FCurveFloatRouteSpec& Spec,
		ERichCurveExtrapolation& OutValue,
		FString& OutReason)
	{
		FString EnumName;
		if (!TryReadString(GetCurrentValue(Snapshot, Spec), EnumName))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid string at '%s'."), Spec.Path);
			return false;
		}

		FString CanonicalName;
		if (!TryResolveEnumValueByName(EnumName, OutValue, CanonicalName))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot has an invalid extrapolation enum at '%s'."), Spec.Path);
			return false;
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredCurveFloatState& OutState,
		FString& OutReason)
	{
		if (!TryReadRouteBool(Snapshot, CurveFloatRouteSpecs[0], OutState.bIsEventCurve, OutReason))
		{
			return false;
		}

		if (!TryReadRouteOptionalFloat(Snapshot, CurveFloatRouteSpecs[1], OutState.bHasDefaultValue, OutState.DefaultValue, OutReason))
		{
			return false;
		}

		if (!TryReadRouteExtrapolation(Snapshot, CurveFloatRouteSpecs[2], OutState.PreInfinityExtrap, OutReason))
		{
			return false;
		}

		if (!TryReadRouteExtrapolation(Snapshot, CurveFloatRouteSpecs[3], OutState.PostInfinityExtrap, OutReason))
		{
			return false;
		}

		return true;
	}

	bool ApplyDesiredStateToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FDesiredCurveFloatState& DesiredState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			OutReason = TEXT("CurveFloat preview snapshot is missing the defaults block.");
			return false;
		}

		const int32 KeyCount = GetSnapshotKeyCount(Snapshot);
		Defaults->SetBoolField(TEXT("is_event_curve"), DesiredState.bIsEventCurve);
		Defaults->SetBoolField(TEXT("has_default_value"), DesiredState.bHasDefaultValue);
		if (DesiredState.bHasDefaultValue)
		{
			Defaults->SetNumberField(TEXT("default_value"), DesiredState.DefaultValue);
		}
		else
		{
			Defaults->RemoveField(TEXT("default_value"));
		}

		Defaults->SetBoolField(TEXT("has_any_data"), DesiredState.bHasDefaultValue || KeyCount > 0);
		Defaults->SetStringField(TEXT("pre_infinity_extrap"), GetEnumValueName(DesiredState.PreInfinityExtrap));
		Defaults->SetStringField(TEXT("post_infinity_extrap"), GetEnumValueName(DesiredState.PostInfinityExtrap));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantCurveFloatPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FDesiredCurveFloatState& OutDesiredState,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantCurveFloatPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		if (!TryExtractDesiredState(OutPreviewSnapshot, OutDesiredState, OutReason))
		{
			return false;
		}

		return ApplyDesiredStateToPreviewSnapshot(OutPreviewSnapshot, OutDesiredState, OutReason);
	}

	void AddDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FCurveFloatRouteSpec& Spec,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		const TSharedPtr<FJsonValue> BeforeValue = GetCurrentValue(BeforeSnapshot, Spec);
		const TSharedPtr<FJsonValue> AfterValue = GetCurrentValue(AfterSnapshot, Spec);
		if (UnrealAssistant::Patching::AreJsonValuesEqual(BeforeValue, AfterValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Spec.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(BeforeValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(AfterValue);
	}

	void BuildDiffFromSnapshots(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterPreviewSnapshot,
		const TArray<FUnrealAssistantCurveFloatPatchStep>& PatchSteps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();

		TSet<const FCurveFloatRouteSpec*> UniqueSpecs;
		for (const FUnrealAssistantCurveFloatPatchStep& Step : PatchSteps)
		{
			if (Step.RouteSpec != nullptr)
			{
				UniqueSpecs.Add(Step.RouteSpec);
			}
		}

		for (const FCurveFloatRouteSpec* Spec : UniqueSpecs)
		{
			AddDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, *Spec, OutChanges);
		}
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantCurveFloatPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			const bool bIsReplace = Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase);
			const bool bIsRemove = Operation.Op.Equals(TEXT("remove"), ESearchCase::IgnoreCase);
			if (!bIsReplace && !bIsRemove)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("CurveFloat route '%s' only supports replace, and remove when clearing default_value."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FCurveFloatRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("CurveFloat route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active CurveFloat defaults-layer routes.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (bIsRemove)
			{
				if (RouteSpec->FieldKind != ECurveFloatFieldKind::DefaultValue)
				{
					OutErrors.Add(MakePatchError(
						TEXT("INVALID_PATCH_OPERATION"),
						FString::Printf(TEXT("CurveFloat route '%s' only supports replace."), *Operation.Path),
						AssetData.PackageName.ToString(),
						Operation.Path));
					return false;
				}

				CanonicalValue = MakeShared<FJsonValueNull>();
			}
			else if (!TryCanonicalizeValue(*RouteSpec, Operation.Value, CanonicalValue, CanonicalReason))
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current CurveFloat value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantCurveFloatPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = UnrealAssistant::Patching::CloneJsonValue(OldValue);
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UCurveFloat* CurveFloat, const FDesiredCurveFloatState& DesiredState, FString& OutReason)
	{
		if (CurveFloat == nullptr)
		{
			OutReason = TEXT("CurveFloat is null.");
			return false;
		}

		CurveFloat->Modify();
		CurveFloat->bIsEventCurve = DesiredState.bIsEventCurve;

		FRichCurve& Curve = CurveFloat->FloatCurve;
		if (DesiredState.bHasDefaultValue)
		{
			Curve.SetDefaultValue(DesiredState.DefaultValue);
		}
		else
		{
			Curve.ClearDefaultValue();
		}

		Curve.PreInfinityExtrap = DesiredState.PreInfinityExtrap;
		Curve.PostInfinityExtrap = DesiredState.PostInfinityExtrap;
		CurveFloat->OnCurveChanged(CurveFloat->GetCurves());
		CurveFloat->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UCurveFloat* CurveFloat,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, CurveFloat, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantCurveFloatPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FDesiredCurveFloatState DesiredState;
		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, DesiredState, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildDiffFromSnapshots(OutResult.BeforeSnapshot, OutResult.AfterPreviewSnapshot, PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("CurveFloat assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save CurveFloat assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective CurveFloat changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(CurveFloat, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(CurveFloat, TEXT("CurveFloat"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("CurveFloat auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, CurveFloat, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live CurveFloat result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantCurveFloatWriter::ExecutePatch(
	const FAssetData& AssetData,
	UCurveFloat* CurveFloat,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, CurveFloat, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
