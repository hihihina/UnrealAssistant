#include "Curve/UnrealAssistantCurveLinearColorWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Curves/CurveLinearColor.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* CurveLinearColorPatchHint = TEXT("Use export_asset_json first to inspect writable CurveLinearColor adjustment routes.");

	enum class ECurveLinearColorFieldKind : uint8
	{
		AdjustHue,
		AdjustSaturation,
		AdjustBrightness,
		AdjustBrightnessCurve,
		AdjustVibrance,
		AdjustMinAlpha,
		AdjustMaxAlpha
	};

	struct FCurveLinearColorRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* FieldName;
		ECurveLinearColorFieldKind FieldKind;
		double MinValue;
		double MaxValue;
	};

	struct FUnrealAssistantCurveLinearColorPatchStep
	{
		const FCurveLinearColorRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredCurveLinearColorState
	{
		float AdjustHue = 0.0f;
		float AdjustSaturation = 1.0f;
		float AdjustBrightness = 1.0f;
		float AdjustBrightnessCurve = 1.0f;
		float AdjustVibrance = 0.0f;
		float AdjustMinAlpha = 0.0f;
		float AdjustMaxAlpha = 1.0f;
	};

	const FCurveLinearColorRouteSpec CurveLinearColorRouteSpecs[] = {
		{ TEXT("/adjustments/adjust_hue"), TEXT("adjust_hue"), ECurveLinearColorFieldKind::AdjustHue, 0.0, 359.0 },
		{ TEXT("/adjustments/adjust_saturation"), TEXT("adjust_saturation"), ECurveLinearColorFieldKind::AdjustSaturation, 0.0, 1.0 },
		{ TEXT("/adjustments/adjust_brightness"), TEXT("adjust_brightness"), ECurveLinearColorFieldKind::AdjustBrightness, 0.0, 1.0 },
		{ TEXT("/adjustments/adjust_brightness_curve"), TEXT("adjust_brightness_curve"), ECurveLinearColorFieldKind::AdjustBrightnessCurve, 0.0, 1.0 },
		{ TEXT("/adjustments/adjust_vibrance"), TEXT("adjust_vibrance"), ECurveLinearColorFieldKind::AdjustVibrance, 0.0, 1.0 },
		{ TEXT("/adjustments/adjust_min_alpha"), TEXT("adjust_min_alpha"), ECurveLinearColorFieldKind::AdjustMinAlpha, 0.0, 1.0 },
		{ TEXT("/adjustments/adjust_max_alpha"), TEXT("adjust_max_alpha"), ECurveLinearColorFieldKind::AdjustMaxAlpha, 0.0, 1.0 }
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

	const FCurveLinearColorRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FCurveLinearColorRouteSpec& Spec : CurveLinearColorRouteSpecs)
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
		const FString& Hint = CurveLinearColorPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetAdjustmentsObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutAdjustments)
	{
		OutAdjustments.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* AdjustmentsValue = Snapshot->Values.Find(TEXT("adjustments"));
		if (AdjustmentsValue == nullptr || !AdjustmentsValue->IsValid() || (*AdjustmentsValue)->Type != EJson::Object)
		{
			return false;
		}

		OutAdjustments = (*AdjustmentsValue)->AsObject();
		return OutAdjustments.IsValid();
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FCurveLinearColorRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Adjustments;
		if (!TryGetAdjustmentsObject(Snapshot, Adjustments))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Adjustments->Values.Find(Spec.FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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

	bool TryCanonicalizeValue(
		const FCurveLinearColorRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		double NumericValue = 0.0;
		if (!TryReadNumber(InputValue, NumericValue))
		{
			OutReason = TEXT("Expected a finite numeric value.");
			return false;
		}

		if (NumericValue < Spec.MinValue || NumericValue > Spec.MaxValue)
		{
			OutReason = FString::Printf(
				TEXT("Value %.6f is outside the allowed range [%.6f, %.6f] for '%s'."),
				NumericValue,
				Spec.MinValue,
				Spec.MaxValue,
				Spec.FieldName);
			return false;
		}

		OutValue = MakeShared<FJsonValueNumber>(NumericValue);
		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantCurveLinearColorPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Adjustments;
		if (!TryGetAdjustmentsObject(Snapshot, Adjustments))
		{
			OutReason = TEXT("CurveLinearColor preview snapshot is missing the adjustments block.");
			return false;
		}

		Adjustments->SetField(Step.RouteSpec->FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	float& ResolveDesiredStateField(FDesiredCurveLinearColorState& State, const ECurveLinearColorFieldKind FieldKind)
	{
		switch (FieldKind)
		{
		case ECurveLinearColorFieldKind::AdjustHue:
			return State.AdjustHue;
		case ECurveLinearColorFieldKind::AdjustSaturation:
			return State.AdjustSaturation;
		case ECurveLinearColorFieldKind::AdjustBrightness:
			return State.AdjustBrightness;
		case ECurveLinearColorFieldKind::AdjustBrightnessCurve:
			return State.AdjustBrightnessCurve;
		case ECurveLinearColorFieldKind::AdjustVibrance:
			return State.AdjustVibrance;
		case ECurveLinearColorFieldKind::AdjustMinAlpha:
			return State.AdjustMinAlpha;
		case ECurveLinearColorFieldKind::AdjustMaxAlpha:
		default:
			return State.AdjustMaxAlpha;
		}
	}

	bool TryReadRouteFloat(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FCurveLinearColorRouteSpec& Spec,
		float& OutValue,
		FString& OutReason)
	{
		double NumericValue = 0.0;
		if (!TryReadNumber(GetCurrentValue(Snapshot, Spec), NumericValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid number at '%s'."), Spec.Path);
			return false;
		}

		OutValue = static_cast<float>(NumericValue);
		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredCurveLinearColorState& OutState,
		FString& OutReason)
	{
		for (const FCurveLinearColorRouteSpec& Spec : CurveLinearColorRouteSpecs)
		{
			float ExtractedValue = 0.0f;
			if (!TryReadRouteFloat(Snapshot, Spec, ExtractedValue, OutReason))
			{
				return false;
			}

			ResolveDesiredStateField(OutState, Spec.FieldKind) = ExtractedValue;
		}

		return true;
	}

	bool ApplyDesiredStateToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FDesiredCurveLinearColorState& DesiredState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Adjustments;
		if (!TryGetAdjustmentsObject(Snapshot, Adjustments))
		{
			OutReason = TEXT("CurveLinearColor preview snapshot is missing the adjustments block.");
			return false;
		}

		Adjustments->SetNumberField(TEXT("adjust_hue"), DesiredState.AdjustHue);
		Adjustments->SetNumberField(TEXT("adjust_saturation"), DesiredState.AdjustSaturation);
		Adjustments->SetNumberField(TEXT("adjust_brightness"), DesiredState.AdjustBrightness);
		Adjustments->SetNumberField(TEXT("adjust_brightness_curve"), DesiredState.AdjustBrightnessCurve);
		Adjustments->SetNumberField(TEXT("adjust_vibrance"), DesiredState.AdjustVibrance);
		Adjustments->SetNumberField(TEXT("adjust_min_alpha"), DesiredState.AdjustMinAlpha);
		Adjustments->SetNumberField(TEXT("adjust_max_alpha"), DesiredState.AdjustMaxAlpha);
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantCurveLinearColorPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FDesiredCurveLinearColorState& OutDesiredState,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantCurveLinearColorPatchStep& Step : Steps)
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
		const FCurveLinearColorRouteSpec& Spec,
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
		const TArray<FUnrealAssistantCurveLinearColorPatchStep>& PatchSteps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();

		TSet<const FCurveLinearColorRouteSpec*> UniqueSpecs;
		for (const FUnrealAssistantCurveLinearColorPatchStep& Step : PatchSteps)
		{
			if (Step.RouteSpec != nullptr)
			{
				UniqueSpecs.Add(Step.RouteSpec);
			}
		}

		for (const FCurveLinearColorRouteSpec* Spec : UniqueSpecs)
		{
			AddDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, *Spec, OutChanges);
		}
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantCurveLinearColorPatchStep>& OutSteps,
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
					FString::Printf(TEXT("CurveLinearColor route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FCurveLinearColorRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("CurveLinearColor route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active CurveLinearColor adjustment-layer routes under /adjustments.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current CurveLinearColor value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantCurveLinearColorPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = UnrealAssistant::Patching::CloneJsonValue(OldValue);
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UCurveLinearColor* CurveLinearColor, const FDesiredCurveLinearColorState& DesiredState, FString& OutReason)
	{
		if (CurveLinearColor == nullptr)
		{
			OutReason = TEXT("CurveLinearColor is null.");
			return false;
		}

		CurveLinearColor->Modify();
		CurveLinearColor->AdjustHue = DesiredState.AdjustHue;
		CurveLinearColor->AdjustSaturation = DesiredState.AdjustSaturation;
		CurveLinearColor->AdjustBrightness = DesiredState.AdjustBrightness;
		CurveLinearColor->AdjustBrightnessCurve = DesiredState.AdjustBrightnessCurve;
		CurveLinearColor->AdjustVibrance = DesiredState.AdjustVibrance;
		CurveLinearColor->AdjustMinAlpha = DesiredState.AdjustMinAlpha;
		CurveLinearColor->AdjustMaxAlpha = DesiredState.AdjustMaxAlpha;
		CurveLinearColor->OnCurveChanged(CurveLinearColor->GetCurves());
		CurveLinearColor->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UCurveLinearColor* CurveLinearColor,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, CurveLinearColor, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantCurveLinearColorPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FDesiredCurveLinearColorState DesiredState;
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("CurveLinearColor assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save CurveLinearColor assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective CurveLinearColor changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(CurveLinearColor, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(CurveLinearColor, TEXT("CurveLinearColor"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("CurveLinearColor auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, CurveLinearColor, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live CurveLinearColor result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantCurveLinearColorWriter::ExecutePatch(
	const FAssetData& AssetData,
	UCurveLinearColor* CurveLinearColor,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, CurveLinearColor, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
