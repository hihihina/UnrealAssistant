#include "Animation/UnrealAssistantBlendSpaceWriter.h"

#include "Animation/BlendSpace.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* BlendSpacePatchHint = TEXT("Use export_asset_json first and patch supported BlendSpace defaults or axis_settings routes.");

	enum class EBlendSpaceFieldKind : uint8
	{
		Loop,
		AllowMarkerBasedSync,
		TargetWeightInterpolationSpeedPerSec,
		AxisName,
		AxisMin,
		AxisMax,
		AxisGridNum,
		AxisWrapInput
	};

	struct FBlendSpaceRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectName;
		const TCHAR* NestedObjectName;
		const TCHAR* ValueField;
		EBlendSpaceFieldKind FieldKind;
		int32 AxisIndex = INDEX_NONE;
	};

	struct FUnrealAssistantBlendSpacePatchStep
	{
		const FBlendSpaceRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredBlendAxisState
	{
		FString Name;
		double Min = 0.0;
		double Max = 0.0;
		int32 GridNum = 1;
		bool bWrapInput = false;
	};

	struct FDesiredBlendSpaceState
	{
		bool bLoop = true;
		bool bAllowMarkerBasedSync = true;
		double TargetWeightInterpolationSpeedPerSec = 0.0;
		FDesiredBlendAxisState Axes[2];
	};

	const FBlendSpaceRouteSpec BlendSpaceRouteSpecs[] = {
		{ TEXT("/defaults/loop"), TEXT("defaults"), nullptr, TEXT("loop"), EBlendSpaceFieldKind::Loop, INDEX_NONE },
		{ TEXT("/defaults/allow_marker_based_sync"), TEXT("defaults"), nullptr, TEXT("allow_marker_based_sync"), EBlendSpaceFieldKind::AllowMarkerBasedSync, INDEX_NONE },
		{ TEXT("/defaults/target_weight_interpolation_speed_per_sec"), TEXT("defaults"), nullptr, TEXT("target_weight_interpolation_speed_per_sec"), EBlendSpaceFieldKind::TargetWeightInterpolationSpeedPerSec, INDEX_NONE },
		{ TEXT("/axis_settings/axis_x/name"), TEXT("axis_settings"), TEXT("axis_x"), TEXT("name"), EBlendSpaceFieldKind::AxisName, 0 },
		{ TEXT("/axis_settings/axis_x/min"), TEXT("axis_settings"), TEXT("axis_x"), TEXT("min"), EBlendSpaceFieldKind::AxisMin, 0 },
		{ TEXT("/axis_settings/axis_x/max"), TEXT("axis_settings"), TEXT("axis_x"), TEXT("max"), EBlendSpaceFieldKind::AxisMax, 0 },
		{ TEXT("/axis_settings/axis_x/grid_num"), TEXT("axis_settings"), TEXT("axis_x"), TEXT("grid_num"), EBlendSpaceFieldKind::AxisGridNum, 0 },
		{ TEXT("/axis_settings/axis_x/wrap_input"), TEXT("axis_settings"), TEXT("axis_x"), TEXT("wrap_input"), EBlendSpaceFieldKind::AxisWrapInput, 0 },
		{ TEXT("/axis_settings/axis_y/name"), TEXT("axis_settings"), TEXT("axis_y"), TEXT("name"), EBlendSpaceFieldKind::AxisName, 1 },
		{ TEXT("/axis_settings/axis_y/min"), TEXT("axis_settings"), TEXT("axis_y"), TEXT("min"), EBlendSpaceFieldKind::AxisMin, 1 },
		{ TEXT("/axis_settings/axis_y/max"), TEXT("axis_settings"), TEXT("axis_y"), TEXT("max"), EBlendSpaceFieldKind::AxisMax, 1 },
		{ TEXT("/axis_settings/axis_y/grid_num"), TEXT("axis_settings"), TEXT("axis_y"), TEXT("grid_num"), EBlendSpaceFieldKind::AxisGridNum, 1 },
		{ TEXT("/axis_settings/axis_y/wrap_input"), TEXT("axis_settings"), TEXT("axis_y"), TEXT("wrap_input"), EBlendSpaceFieldKind::AxisWrapInput, 1 }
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

	const FBlendSpaceRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FBlendSpaceRouteSpec& Spec : BlendSpaceRouteSpecs)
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
		const FString& Hint = BlendSpacePatchHint)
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
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* FieldName,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		const TSharedPtr<FJsonObject>* FieldObject = nullptr;
		if (!Object.IsValid() || !Object->TryGetObjectField(FieldName, FieldObject) || FieldObject == nullptr || !FieldObject->IsValid())
		{
			return false;
		}

		OutObject = *FieldObject;
		return true;
	}

	bool TryGetTargetObject(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FBlendSpaceRouteSpec& Spec,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		TSharedPtr<FJsonObject> RootObject;
		if (!TryGetObjectField(Snapshot, Spec.ObjectName, RootObject))
		{
			return false;
		}

		if (Spec.NestedObjectName == nullptr)
		{
			OutObject = RootObject;
			return true;
		}

		return TryGetObjectField(RootObject, Spec.NestedObjectName, OutObject);
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FBlendSpaceRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> TargetObject;
		if (!TryGetTargetObject(Snapshot, Spec, TargetObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = TargetObject->Values.Find(Spec.ValueField))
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

	bool TryReadNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return FMath::IsFinite(OutNumber);
	}

	bool TryReadInteger(const TSharedPtr<FJsonValue>& Value, int32& OutInteger)
	{
		double Number = 0.0;
		if (!TryReadNumber(Value, Number))
		{
			return false;
		}

		const double Rounded = FMath::RoundHalfFromZero(Number);
		if (!FMath::IsNearlyEqual(Number, Rounded, KINDA_SMALL_NUMBER))
		{
			return false;
		}

		OutInteger = static_cast<int32>(Rounded);
		return true;
	}

	bool TryCanonicalizeValue(
		const FBlendSpaceRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EBlendSpaceFieldKind::Loop:
		case EBlendSpaceFieldKind::AllowMarkerBasedSync:
		case EBlendSpaceFieldKind::AxisWrapInput:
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
		case EBlendSpaceFieldKind::TargetWeightInterpolationSpeedPerSec:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a finite numeric value.");
				return false;
			}

			if (NumberValue < 0.0)
			{
				OutReason = TEXT("Target weight interpolation speed must be greater than or equal to zero.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}
		case EBlendSpaceFieldKind::AxisMin:
		case EBlendSpaceFieldKind::AxisMax:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a finite numeric value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}
		case EBlendSpaceFieldKind::AxisGridNum:
		{
			int32 IntegerValue = 0;
			if (!TryReadInteger(InputValue, IntegerValue))
			{
				OutReason = TEXT("Expected an integer grid division count.");
				return false;
			}

			if (IntegerValue < 1)
			{
				OutReason = TEXT("Grid divisions must be at least 1.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(IntegerValue);
			return true;
		}
		case EBlendSpaceFieldKind::AxisName:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected a string value.");
				return false;
			}

			StringValue.TrimStartAndEndInline();
			if (StringValue.IsEmpty())
			{
				OutReason = TEXT("Axis names must not be empty.");
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(StringValue);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported BlendSpace patch field.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantBlendSpacePatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantBlendSpacePatchStep& Step : Steps)
		{
			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetTargetObject(OutPreviewSnapshot, *Step.RouteSpec, TargetObject))
			{
				OutReason = FString::Printf(TEXT("BlendSpace preview snapshot is missing route '%s'."), Step.RouteSpec->Path);
				return false;
			}

			TargetObject->SetField(Step.RouteSpec->ValueField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool TryExtractAxisState(
		const TSharedPtr<FJsonObject>& AxisObject,
		const TCHAR* AxisName,
		FDesiredBlendAxisState& OutState,
		FString& OutReason)
	{
		if (!AxisObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("BlendSpace preview snapshot is missing axis_settings.%s."), AxisName);
			return false;
		}

		if (!AxisObject->TryGetStringField(TEXT("name"), OutState.Name))
		{
			OutReason = FString::Printf(TEXT("BlendSpace preview snapshot is missing axis_settings.%s.name."), AxisName);
			return false;
		}

		if (!AxisObject->TryGetNumberField(TEXT("min"), OutState.Min) ||
			!AxisObject->TryGetNumberField(TEXT("max"), OutState.Max))
		{
			OutReason = FString::Printf(TEXT("BlendSpace preview snapshot is missing axis_settings.%s min/max."), AxisName);
			return false;
		}

		double GridNum = 0.0;
		if (!AxisObject->TryGetNumberField(TEXT("grid_num"), GridNum))
		{
			OutReason = FString::Printf(TEXT("BlendSpace preview snapshot is missing axis_settings.%s.grid_num."), AxisName);
			return false;
		}

		OutState.GridNum = static_cast<int32>(GridNum);
		if (OutState.GridNum < 1)
		{
			OutReason = FString::Printf(TEXT("BlendSpace preview snapshot has an invalid axis_settings.%s.grid_num."), AxisName);
			return false;
		}

		if (!AxisObject->TryGetBoolField(TEXT("wrap_input"), OutState.bWrapInput))
		{
			OutReason = FString::Printf(TEXT("BlendSpace preview snapshot is missing axis_settings.%s.wrap_input."), AxisName);
			return false;
		}

		OutState.Name.TrimStartAndEndInline();
		if (OutState.Name.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("BlendSpace preview snapshot has an empty axis_settings.%s.name."), AxisName);
			return false;
		}

		if (!(OutState.Min < OutState.Max))
		{
			OutReason = FString::Printf(TEXT("BlendSpace axis_settings.%s requires min < max."), AxisName);
			return false;
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredBlendSpaceState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetObjectField(Snapshot, TEXT("defaults"), Defaults))
		{
			OutReason = TEXT("BlendSpace preview snapshot is missing defaults.");
			return false;
		}

		if (!Defaults->TryGetBoolField(TEXT("loop"), OutState.bLoop) ||
			!Defaults->TryGetBoolField(TEXT("allow_marker_based_sync"), OutState.bAllowMarkerBasedSync) ||
			!Defaults->TryGetNumberField(TEXT("target_weight_interpolation_speed_per_sec"), OutState.TargetWeightInterpolationSpeedPerSec))
		{
			OutReason = TEXT("BlendSpace preview snapshot is missing one or more writable defaults fields.");
			return false;
		}

		if (OutState.TargetWeightInterpolationSpeedPerSec < 0.0)
		{
			OutReason = TEXT("BlendSpace target_weight_interpolation_speed_per_sec must be greater than or equal to zero.");
			return false;
		}

		TSharedPtr<FJsonObject> AxisSettings;
		if (!TryGetObjectField(Snapshot, TEXT("axis_settings"), AxisSettings))
		{
			OutReason = TEXT("BlendSpace preview snapshot is missing axis_settings.");
			return false;
		}

		TSharedPtr<FJsonObject> AxisX;
		TSharedPtr<FJsonObject> AxisY;
		if (!TryGetObjectField(AxisSettings, TEXT("axis_x"), AxisX) || !TryGetObjectField(AxisSettings, TEXT("axis_y"), AxisY))
		{
			OutReason = TEXT("BlendSpace preview snapshot is missing axis_settings.axis_x or axis_settings.axis_y.");
			return false;
		}

		if (!TryExtractAxisState(AxisX, TEXT("axis_x"), OutState.Axes[0], OutReason) ||
			!TryExtractAxisState(AxisY, TEXT("axis_y"), OutState.Axes[1], OutReason))
		{
			return false;
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FBlendSpaceRouteSpec& Spec,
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
		for (const FBlendSpaceRouteSpec& Spec : BlendSpaceRouteSpecs)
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
		TArray<FUnrealAssistantBlendSpacePatchStep>& OutSteps,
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
					FString::Printf(TEXT("BlendSpace route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FBlendSpaceRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("BlendSpace route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active BlendSpace /defaults or /axis_settings routes. sample layout edits remain declaration-only for now.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current BlendSpace value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantBlendSpacePatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UBlendSpace* BlendSpace, const FDesiredBlendSpaceState& DesiredState, FString& OutReason)
	{
		if (BlendSpace == nullptr)
		{
			OutReason = TEXT("BlendSpace is null.");
			return false;
		}

		BlendSpace->Modify();
		BlendSpace->PreEditChange(nullptr);

		BlendSpace->bLoop = DesiredState.bLoop;
		BlendSpace->bAllowMarkerBasedSync = DesiredState.bAllowMarkerBasedSync;
		BlendSpace->TargetWeightInterpolationSpeedPerSec = static_cast<float>(DesiredState.TargetWeightInterpolationSpeedPerSec);

		FStructProperty* BlendParametersProperty = FindFProperty<FStructProperty>(UBlendSpace::StaticClass(), TEXT("BlendParameters"));
		if (BlendParametersProperty == nullptr || BlendParametersProperty->Struct != FBlendParameter::StaticStruct() || BlendParametersProperty->ArrayDim < 2)
		{
			OutReason = TEXT("BlendSpace BlendParameters reflection data is unavailable.");
			return false;
		}

		for (int32 AxisIndex = 0; AxisIndex < 2; ++AxisIndex)
		{
			FBlendParameter* Axis = BlendParametersProperty->ContainerPtrToValuePtr<FBlendParameter>(BlendSpace, AxisIndex);
			if (Axis == nullptr)
			{
				OutReason = FString::Printf(TEXT("BlendSpace axis %d storage is unavailable."), AxisIndex);
				return false;
			}

			const FDesiredBlendAxisState& DesiredAxis = DesiredState.Axes[AxisIndex];
			Axis->DisplayName = DesiredAxis.Name;
			Axis->Min = static_cast<float>(DesiredAxis.Min);
			Axis->Max = static_cast<float>(DesiredAxis.Max);
			Axis->GridNum = DesiredAxis.GridNum;
			Axis->bWrapInput = DesiredAxis.bWrapInput;
		}

#if WITH_EDITOR
		BlendSpace->ValidateSampleData();
		BlendSpace->ResampleData();
#endif
		BlendSpace->PostEditChange();
		BlendSpace->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UBlendSpace* BlendSpace,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlendSpace, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBlendSpacePatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantBlendSpacePatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlendSpace assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save BlendSpace assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective BlendSpace changes were planned."));
			return true;
		}

		FDesiredBlendSpaceState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(BlendSpace, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(BlendSpace, TEXT("BlendSpace"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlendSpace auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlendSpace, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live BlendSpace result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantBlendSpaceWriter::ExecutePatch(
	const FAssetData& AssetData,
	UBlendSpace* BlendSpace,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, BlendSpace, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
