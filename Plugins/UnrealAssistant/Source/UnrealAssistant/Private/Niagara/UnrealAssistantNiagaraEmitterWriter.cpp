#include "Niagara/UnrealAssistantNiagaraEmitterWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "NiagaraCommon.h"
#include "NiagaraEmitter.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* NiagaraEmitterPatchHint = TEXT("Use export_asset_json first and patch supported NiagaraEmitter /defaults or /fixed_bounds routes.");

	enum class ENiagaraEmitterFieldKind : uint8
	{
		LocalSpace,
		Determinism,
		RandomSeed,
		CalculateBoundsMode,
		RequiresPersistentIds,
		AllocationMode,
		PreAllocationCount,
		FixedBoundsMinX,
		FixedBoundsMinY,
		FixedBoundsMinZ,
		FixedBoundsMaxX,
		FixedBoundsMaxY,
		FixedBoundsMaxZ
	};

	struct FNiagaraEmitterRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectPath;
		const TCHAR* ValueField;
		ENiagaraEmitterFieldKind FieldKind;
	};

	struct FUnrealAssistantNiagaraEmitterPatchStep
	{
		const FNiagaraEmitterRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredNiagaraEmitterState
	{
		bool bLocalSpace = false;
		bool bDeterminism = false;
		int32 RandomSeed = 0;
		ENiagaraEmitterCalculateBoundMode CalculateBoundsMode = ENiagaraEmitterCalculateBoundMode::Dynamic;
		bool bRequiresPersistentIds = false;
		EParticleAllocationMode AllocationMode = EParticleAllocationMode::AutomaticEstimate;
		int32 PreAllocationCount = 0;
		FBox FixedBounds = FBox(FVector(-100.0f), FVector(100.0f));
	};

	const FNiagaraEmitterRouteSpec NiagaraEmitterRouteSpecs[] = {
		{ TEXT("/defaults/local_space"), TEXT("defaults"), TEXT("local_space"), ENiagaraEmitterFieldKind::LocalSpace },
		{ TEXT("/defaults/determinism"), TEXT("defaults"), TEXT("determinism"), ENiagaraEmitterFieldKind::Determinism },
		{ TEXT("/defaults/random_seed"), TEXT("defaults"), TEXT("random_seed"), ENiagaraEmitterFieldKind::RandomSeed },
		{ TEXT("/defaults/calculate_bounds_mode"), TEXT("defaults"), TEXT("calculate_bounds_mode"), ENiagaraEmitterFieldKind::CalculateBoundsMode },
		{ TEXT("/defaults/requires_persistent_ids"), TEXT("defaults"), TEXT("requires_persistent_ids"), ENiagaraEmitterFieldKind::RequiresPersistentIds },
		{ TEXT("/defaults/allocation_mode"), TEXT("defaults"), TEXT("allocation_mode"), ENiagaraEmitterFieldKind::AllocationMode },
		{ TEXT("/defaults/pre_allocation_count"), TEXT("defaults"), TEXT("pre_allocation_count"), ENiagaraEmitterFieldKind::PreAllocationCount },
		{ TEXT("/fixed_bounds/box/min/x"), TEXT("fixed_bounds/box/min"), TEXT("x"), ENiagaraEmitterFieldKind::FixedBoundsMinX },
		{ TEXT("/fixed_bounds/box/min/y"), TEXT("fixed_bounds/box/min"), TEXT("y"), ENiagaraEmitterFieldKind::FixedBoundsMinY },
		{ TEXT("/fixed_bounds/box/min/z"), TEXT("fixed_bounds/box/min"), TEXT("z"), ENiagaraEmitterFieldKind::FixedBoundsMinZ },
		{ TEXT("/fixed_bounds/box/max/x"), TEXT("fixed_bounds/box/max"), TEXT("x"), ENiagaraEmitterFieldKind::FixedBoundsMaxX },
		{ TEXT("/fixed_bounds/box/max/y"), TEXT("fixed_bounds/box/max"), TEXT("y"), ENiagaraEmitterFieldKind::FixedBoundsMaxY },
		{ TEXT("/fixed_bounds/box/max/z"), TEXT("fixed_bounds/box/max"), TEXT("z"), ENiagaraEmitterFieldKind::FixedBoundsMaxZ }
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

	const FNiagaraEmitterRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FNiagaraEmitterRouteSpec& Spec : NiagaraEmitterRouteSpecs)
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
		const FString& Hint = NiagaraEmitterPatchHint)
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

	bool TryReadBool(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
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
			const double NumberValue = Value->AsNumber();
			if (!FMath::IsFinite(NumberValue))
			{
				return false;
			}

			const double RoundedValue = FMath::RoundToDouble(NumberValue);
			if (!FMath::IsNearlyEqual(NumberValue, RoundedValue))
			{
				return false;
			}

			OutBool = !FMath::IsNearlyZero(RoundedValue);
			return true;
		}

		return false;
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

	TSharedPtr<FJsonObject> MakeVectorJsonObject(const FVector& Vector)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("x"), Vector.X);
		Result->SetNumberField(TEXT("y"), Vector.Y);
		Result->SetNumberField(TEXT("z"), Vector.Z);
		return Result;
	}

	TSharedPtr<FJsonObject> MakeBoxJsonObject(const FBox& Box)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetObjectField(TEXT("min"), MakeVectorJsonObject(Box.Min));
		Result->SetObjectField(TEXT("max"), MakeVectorJsonObject(Box.Max));
		return Result;
	}

	bool TryGetTargetObject(
		const TSharedPtr<FJsonObject>& RootObject,
		const FNiagaraEmitterRouteSpec& Spec,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!RootObject.IsValid())
		{
			return false;
		}

		TArray<FString> Segments;
		FString(Spec.ObjectPath).ParseIntoArray(Segments, TEXT("/"), true);
		if (Segments.IsEmpty())
		{
			return false;
		}

		TSharedPtr<FJsonObject> CurrentObject = RootObject;
		for (const FString& Segment : Segments)
		{
			const TSharedPtr<FJsonValue>* Value = CurrentObject->Values.Find(Segment);
			if (Value == nullptr || !Value->IsValid() || (*Value)->Type != EJson::Object)
			{
				return false;
			}

			CurrentObject = (*Value)->AsObject();
			if (!CurrentObject.IsValid())
			{
				return false;
			}
		}

		OutObject = CurrentObject;
		return true;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FNiagaraEmitterRouteSpec& Spec)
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

	bool IsValidBox(const FBox& Box)
	{
		return Box.Min.X <= Box.Max.X &&
			Box.Min.Y <= Box.Max.Y &&
			Box.Min.Z <= Box.Max.Z;
	}

	bool TryCanonicalizeValue(
		const FNiagaraEmitterRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		OutReason.Reset();

		switch (Spec.FieldKind)
		{
		case ENiagaraEmitterFieldKind::LocalSpace:
		case ENiagaraEmitterFieldKind::Determinism:
		{
			bool bBoolValue = false;
			if (!TryReadBool(InputValue, bBoolValue))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects a boolean value."), Spec.Path);
				return false;
			}

			OutValue = MakeShared<FJsonValueBoolean>(bBoolValue);
			return true;
		}

		case ENiagaraEmitterFieldKind::RequiresPersistentIds:
		{
			bool bBoolValue = false;
			if (!TryReadBool(InputValue, bBoolValue))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects a boolean value."), Spec.Path);
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(bBoolValue ? 1 : 0);
			return true;
		}

		case ENiagaraEmitterFieldKind::RandomSeed:
		case ENiagaraEmitterFieldKind::PreAllocationCount:
		{
			int32 IntegerValue = 0;
			if (!TryReadInteger(InputValue, IntegerValue))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects an integer value."), Spec.Path);
				return false;
			}

			if (Spec.FieldKind == ENiagaraEmitterFieldKind::PreAllocationCount && IntegerValue < 0)
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects a non-negative integer value."), Spec.Path);
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(IntegerValue);
			return true;
		}

		case ENiagaraEmitterFieldKind::CalculateBoundsMode:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects a string enum value."), Spec.Path);
				return false;
			}

			ENiagaraEmitterCalculateBoundMode EnumValue = ENiagaraEmitterCalculateBoundMode::Dynamic;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects one of Dynamic, Fixed, or Programmable."), Spec.Path);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}

		case ENiagaraEmitterFieldKind::AllocationMode:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects a string enum value."), Spec.Path);
				return false;
			}

			EParticleAllocationMode EnumValue = EParticleAllocationMode::AutomaticEstimate;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects one of AutomaticEstimate, ManualEstimate, or FixedCount."), Spec.Path);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}

		default:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = FString::Printf(TEXT("NiagaraEmitter route '%s' expects a finite numeric value."), Spec.Path);
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}
		}
	}

	bool TryInitializeDesiredState(UNiagaraEmitter* NiagaraEmitter, FDesiredNiagaraEmitterState& OutState, FString& OutReason)
	{
		if (NiagaraEmitter == nullptr)
		{
			OutReason = TEXT("NiagaraEmitter is null.");
			return false;
		}

		const FVersionedNiagaraEmitterData* EmitterData = NiagaraEmitter->GetLatestEmitterData();
		if (EmitterData == nullptr)
		{
			OutReason = TEXT("NiagaraEmitter is missing latest emitter data.");
			return false;
		}

		OutState.bLocalSpace = EmitterData->bLocalSpace;
		OutState.bDeterminism = EmitterData->bDeterminism;
		OutState.RandomSeed = EmitterData->RandomSeed;
		OutState.CalculateBoundsMode = EmitterData->CalculateBoundsMode;
		OutState.bRequiresPersistentIds = EmitterData->bRequiresPersistentIDs != 0;
		OutState.AllocationMode = EmitterData->AllocationMode;
		OutState.PreAllocationCount = EmitterData->PreAllocationCount;
		OutState.FixedBounds = EmitterData->FixedBounds;
		return true;
	}

	bool ValidateDesiredState(const FDesiredNiagaraEmitterState& State, FString& OutReason)
	{
		if (State.PreAllocationCount < 0)
		{
			OutReason = TEXT("NiagaraEmitter pre_allocation_count cannot be negative.");
			return false;
		}

		if (!IsValidBox(State.FixedBounds))
		{
			OutReason = TEXT("NiagaraEmitter fixed_bounds box must keep min <= max on all axes.");
			return false;
		}

		return true;
	}

	bool TryApplyStepToDesiredState(
		const FUnrealAssistantNiagaraEmitterPatchStep& Step,
		FDesiredNiagaraEmitterState& InOutState,
		FString& OutReason)
	{
		if (Step.RouteSpec == nullptr || !Step.NewValue.IsValid())
		{
			OutReason = TEXT("NiagaraEmitter patch step is invalid.");
			return false;
		}

		switch (Step.RouteSpec->FieldKind)
		{
		case ENiagaraEmitterFieldKind::LocalSpace:
			if (!TryReadBool(Step.NewValue, InOutState.bLocalSpace))
			{
				OutReason = TEXT("NiagaraEmitter local_space must be boolean.");
				return false;
			}
			return true;

		case ENiagaraEmitterFieldKind::Determinism:
			if (!TryReadBool(Step.NewValue, InOutState.bDeterminism))
			{
				OutReason = TEXT("NiagaraEmitter determinism must be boolean.");
				return false;
			}
			return true;

		case ENiagaraEmitterFieldKind::RequiresPersistentIds:
			if (!TryReadBool(Step.NewValue, InOutState.bRequiresPersistentIds))
			{
				OutReason = TEXT("NiagaraEmitter requires_persistent_ids must be boolean.");
				return false;
			}
			return true;

		case ENiagaraEmitterFieldKind::RandomSeed:
			if (!TryReadInteger(Step.NewValue, InOutState.RandomSeed))
			{
				OutReason = TEXT("NiagaraEmitter random_seed must be an integer.");
				return false;
			}
			return true;

		case ENiagaraEmitterFieldKind::PreAllocationCount:
			if (!TryReadInteger(Step.NewValue, InOutState.PreAllocationCount))
			{
				OutReason = TEXT("NiagaraEmitter pre_allocation_count must be an integer.");
				return false;
			}
			return true;

		case ENiagaraEmitterFieldKind::CalculateBoundsMode:
		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadString(Step.NewValue, EnumName) ||
				!TryResolveEnumValueByName(EnumName, InOutState.CalculateBoundsMode, CanonicalName))
			{
				OutReason = TEXT("NiagaraEmitter calculate_bounds_mode must be Dynamic, Fixed, or Programmable.");
				return false;
			}
			return true;
		}

		case ENiagaraEmitterFieldKind::AllocationMode:
		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadString(Step.NewValue, EnumName) ||
				!TryResolveEnumValueByName(EnumName, InOutState.AllocationMode, CanonicalName))
			{
				OutReason = TEXT("NiagaraEmitter allocation_mode must be AutomaticEstimate, ManualEstimate, or FixedCount.");
				return false;
			}
			return true;
		}

		case ENiagaraEmitterFieldKind::FixedBoundsMinX:
		case ENiagaraEmitterFieldKind::FixedBoundsMinY:
		case ENiagaraEmitterFieldKind::FixedBoundsMinZ:
		case ENiagaraEmitterFieldKind::FixedBoundsMaxX:
		case ENiagaraEmitterFieldKind::FixedBoundsMaxY:
		case ENiagaraEmitterFieldKind::FixedBoundsMaxZ:
		{
			double Number = 0.0;
			if (!TryReadNumber(Step.NewValue, Number))
			{
				OutReason = TEXT("NiagaraEmitter fixed_bounds vector components must be numeric.");
				return false;
			}

			const float Value = static_cast<float>(Number);
			switch (Step.RouteSpec->FieldKind)
			{
			case ENiagaraEmitterFieldKind::FixedBoundsMinX: InOutState.FixedBounds.Min.X = Value; break;
			case ENiagaraEmitterFieldKind::FixedBoundsMinY: InOutState.FixedBounds.Min.Y = Value; break;
			case ENiagaraEmitterFieldKind::FixedBoundsMinZ: InOutState.FixedBounds.Min.Z = Value; break;
			case ENiagaraEmitterFieldKind::FixedBoundsMaxX: InOutState.FixedBounds.Max.X = Value; break;
			case ENiagaraEmitterFieldKind::FixedBoundsMaxY: InOutState.FixedBounds.Max.Y = Value; break;
			default: InOutState.FixedBounds.Max.Z = Value; break;
			}
			return true;
		}
		}

		OutReason = TEXT("The requested NiagaraEmitter route is not supported.");
		return false;
	}

	bool TryBuildDesiredState(
		UNiagaraEmitter* NiagaraEmitter,
		const TArray<FUnrealAssistantNiagaraEmitterPatchStep>& Steps,
		FDesiredNiagaraEmitterState& OutState,
		FString& OutReason)
	{
		if (!TryInitializeDesiredState(NiagaraEmitter, OutState, OutReason))
		{
			return false;
		}

		for (const FUnrealAssistantNiagaraEmitterPatchStep& Step : Steps)
		{
			if (!TryApplyStepToDesiredState(Step, OutState, OutReason))
			{
				if (OutReason.IsEmpty())
				{
					OutReason = FString::Printf(TEXT("Failed to apply NiagaraEmitter route '%s' to preview state."), Step.RouteSpec != nullptr ? Step.RouteSpec->Path : TEXT("<unknown>"));
				}
				return false;
			}
		}

		return ValidateDesiredState(OutState, OutReason);
	}

	bool ApplyDesiredStateToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FDesiredNiagaraEmitterState& DesiredState,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("NiagaraEmitter preview snapshot is invalid.");
			return false;
		}

		TSharedPtr<FJsonObject> DefaultsObject;
		TSharedPtr<FJsonObject> FixedBoundsObject;
		const TSharedPtr<FJsonObject>* FixedBoundsObjectPtr = nullptr;
		if (!TryGetTargetObject(Snapshot, NiagaraEmitterRouteSpecs[0], DefaultsObject) ||
			!Snapshot->TryGetObjectField(TEXT("fixed_bounds"), FixedBoundsObjectPtr) ||
			FixedBoundsObjectPtr == nullptr ||
			!FixedBoundsObjectPtr->IsValid())
		{
			OutReason = TEXT("NiagaraEmitter preview snapshot is missing defaults or fixed_bounds blocks.");
			return false;
		}
		FixedBoundsObject = *FixedBoundsObjectPtr;

		DefaultsObject->SetBoolField(TEXT("local_space"), DesiredState.bLocalSpace);
		DefaultsObject->SetBoolField(TEXT("determinism"), DesiredState.bDeterminism);
		DefaultsObject->SetNumberField(TEXT("random_seed"), DesiredState.RandomSeed);
		DefaultsObject->SetStringField(TEXT("calculate_bounds_mode"), GetEnumValueName(DesiredState.CalculateBoundsMode));
		DefaultsObject->SetNumberField(TEXT("requires_persistent_ids"), DesiredState.bRequiresPersistentIds ? 1 : 0);
		DefaultsObject->SetStringField(TEXT("allocation_mode"), GetEnumValueName(DesiredState.AllocationMode));
		DefaultsObject->SetNumberField(TEXT("pre_allocation_count"), DesiredState.PreAllocationCount);
		FixedBoundsObject->SetObjectField(TEXT("box"), MakeBoxJsonObject(DesiredState.FixedBounds));
		return true;
	}

	void AddDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FNiagaraEmitterRouteSpec& Spec,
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
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FNiagaraEmitterRouteSpec& Spec : NiagaraEmitterRouteSpecs)
		{
			AddDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, Spec, OutChanges);
		}
	}

	bool DoWritableRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot)
	{
		for (const FNiagaraEmitterRouteSpec& Spec : NiagaraEmitterRouteSpecs)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentValue(ExpectedSnapshot, Spec),
				GetCurrentValue(ActualSnapshot, Spec)))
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
		TArray<FUnrealAssistantNiagaraEmitterPatchStep>& OutSteps,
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
					FString::Printf(TEXT("NiagaraEmitter route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FNiagaraEmitterRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("NiagaraEmitter route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active NiagaraEmitter Layer 1 routes under /defaults or /fixed_bounds.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current NiagaraEmitter value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantNiagaraEmitterPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UNiagaraEmitter* NiagaraEmitter, const FDesiredNiagaraEmitterState& DesiredState, FString& OutReason)
	{
		if (NiagaraEmitter == nullptr)
		{
			OutReason = TEXT("NiagaraEmitter is null.");
			return false;
		}

		FVersionedNiagaraEmitterData* EmitterData = NiagaraEmitter->GetLatestEmitterData();
		if (EmitterData == nullptr)
		{
			OutReason = TEXT("NiagaraEmitter is missing latest emitter data.");
			return false;
		}

		NiagaraEmitter->Modify();
		NiagaraEmitter->PreEditChange(nullptr);
		EmitterData->bLocalSpace = DesiredState.bLocalSpace;
		EmitterData->bDeterminism = DesiredState.bDeterminism;
		EmitterData->RandomSeed = DesiredState.RandomSeed;
		EmitterData->CalculateBoundsMode = DesiredState.CalculateBoundsMode;
		EmitterData->bRequiresPersistentIDs = DesiredState.bRequiresPersistentIds ? 1u : 0u;
		EmitterData->AllocationMode = DesiredState.AllocationMode;
		EmitterData->PreAllocationCount = DesiredState.PreAllocationCount;
		EmitterData->FixedBounds = DesiredState.FixedBounds;
		NiagaraEmitter->PostEditChange();
		NiagaraEmitter->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UNiagaraEmitter* NiagaraEmitter,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraEmitter, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantNiagaraEmitterPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FDesiredNiagaraEmitterState DesiredState;
		FString PreviewReason;
		if (!TryBuildDesiredState(NiagaraEmitter, PatchSteps, DesiredState, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.AfterPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
		if (!ApplyDesiredStateToPreviewSnapshot(OutResult.AfterPreviewSnapshot, DesiredState, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildDiffFromSnapshots(OutResult.BeforeSnapshot, OutResult.AfterPreviewSnapshot, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraEmitter assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save NiagaraEmitter assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective NiagaraEmitter changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(NiagaraEmitter, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(NiagaraEmitter, TEXT("NiagaraEmitter"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraEmitter auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraEmitter, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live NiagaraEmitter result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantNiagaraEmitterWriter::ExecutePatch(
	const FAssetData& AssetData,
	UNiagaraEmitter* NiagaraEmitter,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, NiagaraEmitter, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
