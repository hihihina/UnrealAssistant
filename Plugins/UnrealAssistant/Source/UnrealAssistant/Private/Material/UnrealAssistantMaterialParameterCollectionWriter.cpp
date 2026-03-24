#include "Material/UnrealAssistantMaterialParameterCollectionWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Materials/MaterialParameterCollection.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* MaterialParameterCollectionPatchHint = TEXT("Use export_asset_json first to inspect writable MaterialParameterCollection parameter default routes.");

	enum class EMaterialParameterCollectionParameterKind : uint8
	{
		Scalar,
		Vector
	};

	struct FResolvedMaterialParameterCollectionPath
	{
		EMaterialParameterCollectionParameterKind Kind = EMaterialParameterCollectionParameterKind::Scalar;
		FString Path;
		FString Selector;
		int32 ArrayIndex = INDEX_NONE;
		FString ParameterName;
	};

	struct FUnrealAssistantMaterialParameterCollectionPatchStep
	{
		FResolvedMaterialParameterCollectionPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		float ScalarValue = 0.0f;
		FLinearColor VectorValue = FLinearColor::Black;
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
		const FString& Hint = MaterialParameterCollectionPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetParametersObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutParameters)
	{
		OutParameters.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* ParametersValue = Snapshot->Values.Find(TEXT("parameters"));
		if (ParametersValue == nullptr || !ParametersValue->IsValid() || (*ParametersValue)->Type != EJson::Object)
		{
			return false;
		}

		OutParameters = (*ParametersValue)->AsObject();
		return OutParameters.IsValid();
	}

	bool TryGetParameterArray(
		const TSharedPtr<FJsonObject>& Snapshot,
		const EMaterialParameterCollectionParameterKind Kind,
		const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;

		TSharedPtr<FJsonObject> Parameters;
		if (!TryGetParametersObject(Snapshot, Parameters))
		{
			return false;
		}

		const TCHAR* FieldName = Kind == EMaterialParameterCollectionParameterKind::Scalar ? TEXT("scalar") : TEXT("vector");
		return Parameters->TryGetArrayField(FieldName, OutArray) && OutArray != nullptr;
	}

	bool TryGetParameterObjectAt(
		const TArray<TSharedPtr<FJsonValue>>* Parameters,
		const int32 ArrayIndex,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (Parameters == nullptr || !Parameters->IsValidIndex(ArrayIndex))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>& ParameterValue = (*Parameters)[ArrayIndex];
		if (!ParameterValue.IsValid() || ParameterValue->Type != EJson::Object)
		{
			return false;
		}

		OutObject = ParameterValue->AsObject();
		return OutObject.IsValid();
	}

	bool TryGetParameterName(const TSharedPtr<FJsonObject>& ParameterObject, FString& OutName)
	{
		OutName.Reset();
		return ParameterObject.IsValid() && ParameterObject->TryGetStringField(TEXT("name"), OutName) && !OutName.IsEmpty();
	}

	bool TryResolveTargetFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Path,
		FResolvedMaterialParameterCollectionPath& OutTarget,
		FString& OutReason)
	{
		OutTarget = {};

		TArray<FString> Tokens;
		NormalizePatchPath(Path).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 4 || !Tokens[0].Equals(TEXT("parameters"), ESearchCase::CaseSensitive) || !Tokens[3].Equals(TEXT("default_value"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("MaterialParameterCollection routes must use /parameters/scalar|vector/<parameter>/default_value.");
			return false;
		}

		if (Tokens[1].Equals(TEXT("scalar"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EMaterialParameterCollectionParameterKind::Scalar;
		}
		else if (Tokens[1].Equals(TEXT("vector"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EMaterialParameterCollectionParameterKind::Vector;
		}
		else
		{
			OutReason = TEXT("Only /parameters/scalar and /parameters/vector routes are writable.");
			return false;
		}

		OutTarget.Path = NormalizePatchPath(Path);
		OutTarget.Selector = Tokens[2];

		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetParameterArray(Snapshot, OutTarget.Kind, Parameters))
		{
			OutReason = TEXT("Preview snapshot is missing the expected parameter array.");
			return false;
		}

		int32 ResolvedIndex = INDEX_NONE;
		if (LexTryParseString(ResolvedIndex, *OutTarget.Selector))
		{
			TSharedPtr<FJsonObject> ParameterObject;
			if (!TryGetParameterObjectAt(Parameters, ResolvedIndex, ParameterObject))
			{
				OutReason = FString::Printf(TEXT("Parameter index '%s' is out of range."), *OutTarget.Selector);
				return false;
			}

			FString ParameterName;
			if (!TryGetParameterName(ParameterObject, ParameterName))
			{
				OutReason = TEXT("Resolved parameter entry is missing a stable name.");
				return false;
			}

			OutTarget.ArrayIndex = ResolvedIndex;
			OutTarget.ParameterName = ParameterName;
			return true;
		}

		int32 MatchIndex = INDEX_NONE;
		FString MatchName;
		for (int32 Index = 0; Index < Parameters->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> ParameterObject;
			if (!TryGetParameterObjectAt(Parameters, Index, ParameterObject))
			{
				continue;
			}

			FString ParameterName;
			if (!TryGetParameterName(ParameterObject, ParameterName))
			{
				continue;
			}

			if (!ParameterName.Equals(OutTarget.Selector, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Parameter selector '%s' is ambiguous. Use an array index instead."), *OutTarget.Selector);
				return false;
			}

			MatchIndex = Index;
			MatchName = ParameterName;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Parameter '%s' was not found in the current parameter array."), *OutTarget.Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		OutTarget.ParameterName = MatchName;
		return true;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedMaterialParameterCollectionPath& Target)
	{
		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetParameterArray(Snapshot, Target.Kind, Parameters))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ParameterObject;
		if (!TryGetParameterObjectAt(Parameters, Target.ArrayIndex, ParameterObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = ParameterObject->Values.Find(TEXT("default_value")))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	bool TryReadFiniteNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return FMath::IsFinite(OutNumber);
	}

	bool TryReadLinearColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutColor, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a linear color object with r/g/b/a fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
		double R = 0.0;
		double G = 0.0;
		double B = 0.0;
		double A = 0.0;
		if (!ObjectValue.IsValid()
			|| !ObjectValue->TryGetNumberField(TEXT("r"), R)
			|| !ObjectValue->TryGetNumberField(TEXT("g"), G)
			|| !ObjectValue->TryGetNumberField(TEXT("b"), B)
			|| !ObjectValue->TryGetNumberField(TEXT("a"), A)
			|| !FMath::IsFinite(R)
			|| !FMath::IsFinite(G)
			|| !FMath::IsFinite(B)
			|| !FMath::IsFinite(A))
		{
			OutReason = TEXT("Linear color values must provide finite r/g/b/a numbers.");
			return false;
		}

		OutColor = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
		return true;
	}

	TSharedPtr<FJsonValue> MakeLinearColorJsonValue(const FLinearColor& Color)
	{
		TSharedPtr<FJsonObject> ColorObject = MakeShared<FJsonObject>();
		ColorObject->SetNumberField(TEXT("r"), Color.R);
		ColorObject->SetNumberField(TEXT("g"), Color.G);
		ColorObject->SetNumberField(TEXT("b"), Color.B);
		ColorObject->SetNumberField(TEXT("a"), Color.A);
		return MakeShared<FJsonValueObject>(ColorObject);
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantMaterialParameterCollectionPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("MaterialParameterCollection route '%s' only supports replace."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		FString ResolveReason;
		if (!TryResolveTargetFromSnapshot(BeforeSnapshot, Operation.Path, OutStep.Target, ResolveReason))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_PATH"),
				ResolveReason,
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		OutStep.OldValue = GetCurrentValue(BeforeSnapshot, OutStep.Target);
		if (OutStep.Target.Kind == EMaterialParameterCollectionParameterKind::Scalar)
		{
			double NumericValue = 0.0;
			if (!TryReadFiniteNumber(Operation.Value, NumericValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("Scalar parameter default_value expects a finite number."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.ScalarValue = static_cast<float>(NumericValue);
			OutStep.NewValue = MakeShared<FJsonValueNumber>(NumericValue);
		}
		else
		{
			FString ColorReason;
			if (!TryReadLinearColorValue(Operation.Value, OutStep.VectorValue, ColorReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ColorReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeLinearColorJsonValue(OutStep.VectorValue);
		}

		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantMaterialParameterCollectionPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetParameterArray(Snapshot, Step.Target.Kind, Parameters))
		{
			OutReason = TEXT("Preview snapshot is missing the expected parameter array.");
			return false;
		}

		TSharedPtr<FJsonObject> ParameterObject;
		if (!TryGetParameterObjectAt(Parameters, Step.Target.ArrayIndex, ParameterObject))
		{
			OutReason = TEXT("Preview snapshot parameter entry could not be resolved.");
			return false;
		}

		ParameterObject->SetField(TEXT("default_value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantMaterialParameterCollectionPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromPatchSteps(
		const TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantMaterialParameterCollectionPatchStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.Target.Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantMaterialParameterCollectionPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current MaterialParameterCollection value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyPatchSteps(
		UMaterialParameterCollection* Collection,
		const TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& Steps,
		FString& OutReason)
	{
		if (Collection == nullptr)
		{
			OutReason = TEXT("MaterialParameterCollection is null.");
			return false;
		}

		Collection->Modify();
		Collection->PreEditChange(nullptr);

		for (const FUnrealAssistantMaterialParameterCollectionPatchStep& Step : Steps)
		{
			if (Step.Target.Kind == EMaterialParameterCollectionParameterKind::Scalar)
			{
				if (!Collection->ScalarParameters.IsValidIndex(Step.Target.ArrayIndex))
				{
					OutReason = FString::Printf(TEXT("Scalar parameter '%s' no longer exists at index %d."), *Step.Target.ParameterName, Step.Target.ArrayIndex);
					return false;
				}

				Collection->ScalarParameters[Step.Target.ArrayIndex].DefaultValue = Step.ScalarValue;
			}
			else
			{
				if (!Collection->VectorParameters.IsValidIndex(Step.Target.ArrayIndex))
				{
					OutReason = FString::Printf(TEXT("Vector parameter '%s' no longer exists at index %d."), *Step.Target.ParameterName, Step.Target.ArrayIndex);
					return false;
				}

				Collection->VectorParameters[Step.Target.ArrayIndex].DefaultValue = Step.VectorValue;
			}
		}

		Collection->PostEditChange();
		Collection->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UMaterialParameterCollection* Collection,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Collection, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantMaterialParameterCollectionPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildDiffFromPatchSteps(PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialParameterCollection assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save MaterialParameterCollection assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective MaterialParameterCollection changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(Collection, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(Collection, TEXT("MaterialParameterCollection"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialParameterCollection auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Collection, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live MaterialParameterCollection result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantMaterialParameterCollectionWriter::ExecutePatch(
	const FAssetData& AssetData,
	UMaterialParameterCollection* Collection,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, Collection, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
