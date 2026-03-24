#include "World/UnrealAssistantWorldWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "Engine/World.h"

namespace
{
	constexpr const TCHAR* WorldPatchHint = TEXT("Use export_asset_json first and patch supported World /world_settings routes.");

	enum class EWorldFieldKind : uint8
	{
		WorldToMeters,
		EnableWorldBoundsChecks,
		KillZ,
		GlobalGravitySet,
		DefaultGameMode
	};

	struct FWorldRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectName;
		const TCHAR* ValueField;
		EWorldFieldKind FieldKind;
	};

	struct FUnrealAssistantWorldPatchStep
	{
		const FWorldRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredWorldSettingsState
	{
		double WorldToMeters = 100.0;
		bool bEnableWorldBoundsChecks = true;
		double KillZ = -1048575.0;
		bool bGlobalGravitySet = false;
		FString DefaultGameModePath;
	};

	const FWorldRouteSpec WorldRouteSpecs[] = {
		{ TEXT("/world_settings/world_to_meters"), TEXT("world_settings"), TEXT("world_to_meters"), EWorldFieldKind::WorldToMeters },
		{ TEXT("/world_settings/enable_world_bounds_checks"), TEXT("world_settings"), TEXT("enable_world_bounds_checks"), EWorldFieldKind::EnableWorldBoundsChecks },
		{ TEXT("/world_settings/kill_z"), TEXT("world_settings"), TEXT("kill_z"), EWorldFieldKind::KillZ },
		{ TEXT("/world_settings/global_gravity_set"), TEXT("world_settings"), TEXT("global_gravity_set"), EWorldFieldKind::GlobalGravitySet },
		{ TEXT("/world_settings/default_game_mode"), TEXT("world_settings"), TEXT("default_game_mode"), EWorldFieldKind::DefaultGameMode }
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

	const FWorldRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FWorldRouteSpec& Spec : WorldRouteSpecs)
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
		const FString& Hint = WorldPatchHint)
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
		const FWorldRouteSpec& Spec,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		return TryGetObjectField(Snapshot, Spec.ObjectName, OutObject);
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FWorldRouteSpec& Spec)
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

	bool TryReadReferenceInput(const TSharedPtr<FJsonValue>& Value, FString& OutPath, FString& OutReason)
	{
		OutPath.Reset();
		if (!Value.IsValid() || Value->Type == EJson::Null)
		{
			return true;
		}

		if (Value->Type == EJson::String)
		{
			OutPath = Value->AsString();
			return true;
		}

		if (Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a string, object reference object, or null.");
			return false;
		}

		const TSharedPtr<FJsonObject> Object = Value->AsObject();
		if (!Object.IsValid())
		{
			OutReason = TEXT("The object reference value is invalid.");
			return false;
		}

		if (Object->TryGetStringField(TEXT("object_path"), OutPath) && !OutPath.IsEmpty())
		{
			return true;
		}

		if (Object->TryGetStringField(TEXT("reference"), OutPath) && !OutPath.IsEmpty())
		{
			return true;
		}

		OutReason = TEXT("Object reference values must include object_path or reference.");
		return false;
	}

	bool TryResolveGameModeClassReference(
		const FString& InputPath,
		TSubclassOf<AGameModeBase>& OutClass,
		FString& OutCanonicalPath,
		FString& OutReason)
	{
		OutClass = nullptr;
		OutCanonicalPath.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			return true;
		}

		auto NormalizeToClassPath = [](const FString& InPath, FString& OutPath) -> bool
		{
			if (InPath.IsEmpty())
			{
				return false;
			}

			if (InPath.Contains(TEXT(".")))
			{
				const int32 DotIndex = InPath.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
				if (DotIndex == INDEX_NONE)
				{
					return false;
				}

				const FString PackagePath = InPath.Left(DotIndex);
				FString ObjectName = InPath.Mid(DotIndex + 1);
				if (!ObjectName.EndsWith(TEXT("_C"), ESearchCase::CaseSensitive))
				{
					ObjectName += TEXT("_C");
				}

				OutPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *ObjectName);
				return true;
			}

			if (FPackageName::IsValidLongPackageName(InPath))
			{
				const FString AssetName = FPackageName::GetLongPackageAssetName(InPath);
				if (!AssetName.IsEmpty())
				{
					OutPath = FString::Printf(TEXT("%s.%s_C"), *InPath, *AssetName);
					return true;
				}
			}

			return false;
		};

		FString ClassPath = Candidate;
		if (!NormalizeToClassPath(Candidate, ClassPath))
		{
			OutReason = FString::Printf(TEXT("GameMode class reference '%s' is not a valid class path."), *Candidate);
			return false;
		}

		FSoftClassPath SoftClassPath(ClassPath);
		UClass* LoadedClass = SoftClassPath.TryLoadClass<AGameModeBase>();
		if (LoadedClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("GameMode class '%s' could not be loaded."), *ClassPath);
			return false;
		}

		if (!LoadedClass->IsChildOf(AGameModeBase::StaticClass()))
		{
			OutReason = FString::Printf(TEXT("Class '%s' is not a GameModeBase class."), *LoadedClass->GetPathName());
			return false;
		}

		OutClass = LoadedClass;
		OutCanonicalPath = LoadedClass->GetPathName();
		return true;
	}

	bool TryCanonicalizeValue(
		const FWorldRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EWorldFieldKind::EnableWorldBoundsChecks:
		case EWorldFieldKind::GlobalGravitySet:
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
		case EWorldFieldKind::WorldToMeters:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a finite numeric value.");
				return false;
			}

			if (NumberValue <= 0.0)
			{
				OutReason = TEXT("world_to_meters must be greater than zero.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}
		case EWorldFieldKind::KillZ:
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
		case EWorldFieldKind::DefaultGameMode:
		{
			FString ReferencePath;
			if (!TryReadReferenceInput(InputValue, ReferencePath, OutReason))
			{
				return false;
			}

			TSubclassOf<AGameModeBase> LoadedClass;
			FString CanonicalPath;
			if (!TryResolveGameModeClassReference(ReferencePath, LoadedClass, CanonicalPath, OutReason))
			{
				return false;
			}

			OutValue = ReferencePath.IsEmpty()
				? MakeShared<FJsonValueString>(FString())
				: MakeShared<FJsonValueString>(CanonicalPath);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported World patch field.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantWorldPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantWorldPatchStep& Step : Steps)
		{
			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetTargetObject(OutPreviewSnapshot, *Step.RouteSpec, TargetObject))
			{
				OutReason = FString::Printf(TEXT("World preview snapshot is missing route '%s'."), Step.RouteSpec->Path);
				return false;
			}

			TargetObject->SetField(Step.RouteSpec->ValueField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredWorldSettingsState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> WorldSettings;
		if (!TryGetObjectField(Snapshot, TEXT("world_settings"), WorldSettings))
		{
			OutReason = TEXT("World preview snapshot is missing world_settings.");
			return false;
		}

		if (!WorldSettings->TryGetNumberField(TEXT("world_to_meters"), OutState.WorldToMeters) ||
			!WorldSettings->TryGetBoolField(TEXT("enable_world_bounds_checks"), OutState.bEnableWorldBoundsChecks) ||
			!WorldSettings->TryGetNumberField(TEXT("kill_z"), OutState.KillZ) ||
			!WorldSettings->TryGetBoolField(TEXT("global_gravity_set"), OutState.bGlobalGravitySet) ||
			!WorldSettings->TryGetStringField(TEXT("default_game_mode"), OutState.DefaultGameModePath))
		{
			OutReason = TEXT("World preview snapshot is missing one or more writable world_settings fields.");
			return false;
		}

		if (OutState.WorldToMeters <= 0.0)
		{
			OutReason = TEXT("World preview snapshot has an invalid world_settings.world_to_meters.");
			return false;
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FWorldRouteSpec& Spec,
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
		for (const FWorldRouteSpec& Spec : WorldRouteSpecs)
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
		TArray<FUnrealAssistantWorldPatchStep>& OutSteps,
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
					FString::Printf(TEXT("World route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FWorldRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("World route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active World /world_settings routes. defaults summaries and streaming-level configuration remain declaration-only for now.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current World value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantWorldPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UWorld* World, const FDesiredWorldSettingsState& DesiredState, FString& OutReason)
	{
		if (World == nullptr)
		{
			OutReason = TEXT("World is null.");
			return false;
		}

		AWorldSettings* WorldSettings = World->GetWorldSettings(false, false);
		if (WorldSettings == nullptr)
		{
			OutReason = TEXT("WorldSettings could not be resolved.");
			return false;
		}

		TSubclassOf<AGameModeBase> DefaultGameModeClass;
		FString CanonicalGameModePath;
		if (!TryResolveGameModeClassReference(DesiredState.DefaultGameModePath, DefaultGameModeClass, CanonicalGameModePath, OutReason))
		{
			return false;
		}

		World->Modify();
		WorldSettings->Modify();
		WorldSettings->PreEditChange(nullptr);
		WorldSettings->WorldToMeters = static_cast<float>(DesiredState.WorldToMeters);
		WorldSettings->bEnableWorldBoundsChecks = DesiredState.bEnableWorldBoundsChecks;
		WorldSettings->KillZ = static_cast<float>(DesiredState.KillZ);
		WorldSettings->bGlobalGravitySet = DesiredState.bGlobalGravitySet;
		WorldSettings->DefaultGameMode = DefaultGameModeClass;
		WorldSettings->PostEditChange();
		WorldSettings->MarkPackageDirty();
		World->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UWorld* World,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, World, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantWorldPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantWorldPatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("World assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save World assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective World changes were planned."));
			return true;
		}

		FDesiredWorldSettingsState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(World, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(World, TEXT("World"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("World auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, World, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live World result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantWorldWriter::ExecutePatch(
	const FAssetData& AssetData,
	UWorld* World,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, World, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
