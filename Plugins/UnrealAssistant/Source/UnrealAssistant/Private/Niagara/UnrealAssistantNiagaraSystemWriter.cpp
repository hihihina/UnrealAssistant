#include "Niagara/UnrealAssistantNiagaraSystemWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "NiagaraSystem.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* NiagaraSystemPatchHint = TEXT("Use export_asset_json first and patch supported NiagaraSystem /defaults or /fixed_bounds routes.");

	enum class ENiagaraSystemFieldKind : uint8
	{
		Determinism,
		RandomSeed,
		WarmupTime,
		WarmupTickDelta,
		HasFixedTickDelta,
		FixedTickDeltaTime,
		FixedBoundsEnabled,
		FixedBoundsMinX,
		FixedBoundsMinY,
		FixedBoundsMinZ,
		FixedBoundsMaxX,
		FixedBoundsMaxY,
		FixedBoundsMaxZ
	};

	struct FNiagaraSystemRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectPath;
		const TCHAR* ValueField;
		ENiagaraSystemFieldKind FieldKind;
	};

	struct FUnrealAssistantNiagaraSystemPatchStep
	{
		const FNiagaraSystemRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredNiagaraSystemState
	{
		bool bDeterminism = false;
		int32 RandomSeed = 0;
		float WarmupTime = 0.0f;
		float WarmupTickDelta = 0.0f;
		bool bFixedTickDelta = false;
		float FixedTickDeltaTime = 0.01667f;
		bool bFixedBounds = false;
		FBox FixedBounds = FBox(FVector(-10.0f), FVector(10.0f));
	};

	const FNiagaraSystemRouteSpec NiagaraSystemRouteSpecs[] = {
		{ TEXT("/defaults/determinism"), TEXT("defaults"), TEXT("determinism"), ENiagaraSystemFieldKind::Determinism },
		{ TEXT("/defaults/random_seed"), TEXT("defaults"), TEXT("random_seed"), ENiagaraSystemFieldKind::RandomSeed },
		{ TEXT("/defaults/warmup_time"), TEXT("defaults"), TEXT("warmup_time"), ENiagaraSystemFieldKind::WarmupTime },
		{ TEXT("/defaults/warmup_tick_delta"), TEXT("defaults"), TEXT("warmup_tick_delta"), ENiagaraSystemFieldKind::WarmupTickDelta },
		{ TEXT("/defaults/has_fixed_tick_delta"), TEXT("defaults"), TEXT("has_fixed_tick_delta"), ENiagaraSystemFieldKind::HasFixedTickDelta },
		{ TEXT("/defaults/fixed_tick_delta_time"), TEXT("defaults"), TEXT("fixed_tick_delta_time"), ENiagaraSystemFieldKind::FixedTickDeltaTime },
		{ TEXT("/fixed_bounds/enabled"), TEXT("fixed_bounds"), TEXT("enabled"), ENiagaraSystemFieldKind::FixedBoundsEnabled },
		{ TEXT("/fixed_bounds/box/min/x"), TEXT("fixed_bounds/box/min"), TEXT("x"), ENiagaraSystemFieldKind::FixedBoundsMinX },
		{ TEXT("/fixed_bounds/box/min/y"), TEXT("fixed_bounds/box/min"), TEXT("y"), ENiagaraSystemFieldKind::FixedBoundsMinY },
		{ TEXT("/fixed_bounds/box/min/z"), TEXT("fixed_bounds/box/min"), TEXT("z"), ENiagaraSystemFieldKind::FixedBoundsMinZ },
		{ TEXT("/fixed_bounds/box/max/x"), TEXT("fixed_bounds/box/max"), TEXT("x"), ENiagaraSystemFieldKind::FixedBoundsMaxX },
		{ TEXT("/fixed_bounds/box/max/y"), TEXT("fixed_bounds/box/max"), TEXT("y"), ENiagaraSystemFieldKind::FixedBoundsMaxY },
		{ TEXT("/fixed_bounds/box/max/z"), TEXT("fixed_bounds/box/max"), TEXT("z"), ENiagaraSystemFieldKind::FixedBoundsMaxZ }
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

	const FNiagaraSystemRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FNiagaraSystemRouteSpec& Spec : NiagaraSystemRouteSpecs)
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
		const FString& Hint = NiagaraSystemPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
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
			const double Number = Value->AsNumber();
			if (FMath::IsNearlyEqual(Number, 0.0))
			{
				OutBool = false;
				return true;
			}

			if (FMath::IsNearlyEqual(Number, 1.0))
			{
				OutBool = true;
				return true;
			}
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
		const FNiagaraSystemRouteSpec& Spec,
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

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FNiagaraSystemRouteSpec& Spec)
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

	int32 CalculateWarmupTickCount(const float WarmupTime, const float WarmupTickDelta)
	{
		if (FMath::IsNearlyZero(WarmupTickDelta) || WarmupTickDelta < 0.0f)
		{
			return 0;
		}

		return FMath::FloorToInt(WarmupTime / WarmupTickDelta);
	}

	bool IsValidBox(const FBox& Box)
	{
		return Box.Min.X <= Box.Max.X &&
			Box.Min.Y <= Box.Max.Y &&
			Box.Min.Z <= Box.Max.Z;
	}

	bool TryCanonicalizeValue(
		const FNiagaraSystemRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		OutReason.Reset();

		switch (Spec.FieldKind)
		{
		case ENiagaraSystemFieldKind::Determinism:
		case ENiagaraSystemFieldKind::HasFixedTickDelta:
		case ENiagaraSystemFieldKind::FixedBoundsEnabled:
			{
				bool bBoolValue = false;
				if (!TryReadBool(InputValue, bBoolValue))
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects a boolean value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueBoolean>(bBoolValue);
				return true;
			}

		case ENiagaraSystemFieldKind::RandomSeed:
			{
				int32 IntegerValue = 0;
				if (!TryReadInteger(InputValue, IntegerValue))
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects an integer value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueNumber>(IntegerValue);
				return true;
			}

		default:
			{
				double NumberValue = 0.0;
				if (!TryReadNumber(InputValue, NumberValue))
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects a finite numeric value."), Spec.Path);
					return false;
				}

				if ((Spec.FieldKind == ENiagaraSystemFieldKind::WarmupTime ||
					Spec.FieldKind == ENiagaraSystemFieldKind::WarmupTickDelta ||
					Spec.FieldKind == ENiagaraSystemFieldKind::FixedTickDeltaTime) &&
					NumberValue < 0.0)
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects a non-negative numeric value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueNumber>(NumberValue);
				return true;
			}
		}
	}

	bool TryInitializeDesiredState(UNiagaraSystem* NiagaraSystem, FDesiredNiagaraSystemState& OutState, FString& OutReason)
	{
		if (NiagaraSystem == nullptr)
		{
			OutReason = TEXT("NiagaraSystem is null.");
			return false;
		}

		OutState.bDeterminism = NiagaraSystem->NeedsDeterminism();
		OutState.RandomSeed = NiagaraSystem->GetRandomSeed();
		OutState.WarmupTime = NiagaraSystem->GetWarmupTime();
		OutState.WarmupTickDelta = NiagaraSystem->GetWarmupTickDelta();
		OutState.bFixedTickDelta = NiagaraSystem->HasFixedTickDelta();
		OutState.FixedTickDeltaTime = NiagaraSystem->GetFixedTickDeltaTime();
		OutState.bFixedBounds = NiagaraSystem->bFixedBounds;
		OutState.FixedBounds = NiagaraSystem->GetFixedBounds();
		return true;
	}

	bool ValidateDesiredState(const FDesiredNiagaraSystemState& State, FString& OutReason)
	{
		if (State.WarmupTime < 0.0f)
		{
			OutReason = TEXT("NiagaraSystem warmup_time cannot be negative.");
			return false;
		}

		if (State.WarmupTickDelta < 0.0f)
		{
			OutReason = TEXT("NiagaraSystem warmup_tick_delta cannot be negative.");
			return false;
		}

		if (State.bFixedTickDelta && State.FixedTickDeltaTime <= 0.0f)
		{
			OutReason = TEXT("NiagaraSystem fixed_tick_delta_time must be positive when fixed tick delta is enabled.");
			return false;
		}

		if (!IsValidBox(State.FixedBounds))
		{
			OutReason = TEXT("NiagaraSystem fixed_bounds box must keep min <= max on all axes.");
			return false;
		}

		return true;
	}

	bool TryApplyStepToDesiredState(
		const FUnrealAssistantNiagaraSystemPatchStep& Step,
		FDesiredNiagaraSystemState& InOutState,
		FString& OutReason)
	{
		if (Step.RouteSpec == nullptr || !Step.NewValue.IsValid())
		{
			OutReason = TEXT("NiagaraSystem patch step is invalid.");
			return false;
		}

		switch (Step.RouteSpec->FieldKind)
		{
		case ENiagaraSystemFieldKind::Determinism:
			if (!TryReadBool(Step.NewValue, InOutState.bDeterminism))
			{
				OutReason = TEXT("NiagaraSystem determinism must be boolean.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::HasFixedTickDelta:
			if (!TryReadBool(Step.NewValue, InOutState.bFixedTickDelta))
			{
				OutReason = TEXT("NiagaraSystem has_fixed_tick_delta must be boolean.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::FixedBoundsEnabled:
			if (!TryReadBool(Step.NewValue, InOutState.bFixedBounds))
			{
				OutReason = TEXT("NiagaraSystem fixed_bounds.enabled must be boolean.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::RandomSeed:
			if (!TryReadInteger(Step.NewValue, InOutState.RandomSeed))
			{
				OutReason = TEXT("NiagaraSystem random_seed must be an integer.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::WarmupTime:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem warmup_time must be numeric.");
					return false;
				}

				InOutState.WarmupTime = static_cast<float>(Number);
				return true;
			}

		case ENiagaraSystemFieldKind::WarmupTickDelta:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem warmup_tick_delta must be numeric.");
					return false;
				}

				InOutState.WarmupTickDelta = static_cast<float>(Number);
				return true;
			}

		case ENiagaraSystemFieldKind::FixedTickDeltaTime:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem fixed_tick_delta_time must be numeric.");
					return false;
				}

				InOutState.FixedTickDeltaTime = static_cast<float>(Number);
				return true;
			}

		case ENiagaraSystemFieldKind::FixedBoundsMinX:
		case ENiagaraSystemFieldKind::FixedBoundsMinY:
		case ENiagaraSystemFieldKind::FixedBoundsMinZ:
		case ENiagaraSystemFieldKind::FixedBoundsMaxX:
		case ENiagaraSystemFieldKind::FixedBoundsMaxY:
		case ENiagaraSystemFieldKind::FixedBoundsMaxZ:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem fixed_bounds vector components must be numeric.");
					return false;
				}

				const float Value = static_cast<float>(Number);
				if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMinX)
				{
					InOutState.FixedBounds.Min.X = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMinY)
				{
					InOutState.FixedBounds.Min.Y = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMinZ)
				{
					InOutState.FixedBounds.Min.Z = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMaxX)
				{
					InOutState.FixedBounds.Max.X = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMaxY)
				{
					InOutState.FixedBounds.Max.Y = Value;
				}
				else
				{
					InOutState.FixedBounds.Max.Z = Value;
				}

				return true;
			}
		}

		OutReason = TEXT("The requested NiagaraSystem route is not supported.");
		return false;
	}

	bool TryBuildDesiredState(
		UNiagaraSystem* NiagaraSystem,
		const TArray<FUnrealAssistantNiagaraSystemPatchStep>& Steps,
		FDesiredNiagaraSystemState& OutState,
		FString& OutReason)
	{
		if (!TryInitializeDesiredState(NiagaraSystem, OutState, OutReason))
		{
			return false;
		}

		for (const FUnrealAssistantNiagaraSystemPatchStep& Step : Steps)
		{
			if (!TryApplyStepToDesiredState(Step, OutState, OutReason))
			{
				if (OutReason.IsEmpty())
				{
					OutReason = FString::Printf(TEXT("Failed to apply NiagaraSystem route '%s' to preview state."), Step.RouteSpec != nullptr ? Step.RouteSpec->Path : TEXT("<unknown>"));
				}
				return false;
			}
		}

		return ValidateDesiredState(OutState, OutReason);
	}

	bool ApplyDesiredStateToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FDesiredNiagaraSystemState& DesiredState,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("NiagaraSystem preview snapshot is invalid.");
			return false;
		}

		const int32 WarmupTickCount = CalculateWarmupTickCount(DesiredState.WarmupTime, DesiredState.WarmupTickDelta);

		TSharedPtr<FJsonObject> DefaultsObject;
		TSharedPtr<FJsonObject> FixedBoundsObject;
		if (!TryGetTargetObject(Snapshot, NiagaraSystemRouteSpecs[0], DefaultsObject) ||
			!TryGetTargetObject(Snapshot, NiagaraSystemRouteSpecs[6], FixedBoundsObject))
		{
			OutReason = TEXT("NiagaraSystem preview snapshot is missing defaults or fixed_bounds blocks.");
			return false;
		}

		DefaultsObject->SetBoolField(TEXT("determinism"), DesiredState.bDeterminism);
		DefaultsObject->SetNumberField(TEXT("random_seed"), DesiredState.RandomSeed);
		DefaultsObject->SetNumberField(TEXT("warmup_time"), DesiredState.WarmupTime);
		DefaultsObject->SetNumberField(TEXT("warmup_tick_count"), WarmupTickCount);
		DefaultsObject->SetNumberField(TEXT("warmup_tick_delta"), DesiredState.WarmupTickDelta);
		DefaultsObject->SetBoolField(TEXT("has_fixed_tick_delta"), DesiredState.bFixedTickDelta);
		DefaultsObject->SetNumberField(TEXT("fixed_tick_delta_time"), DesiredState.FixedTickDeltaTime);
		DefaultsObject->SetBoolField(TEXT("fixed_bounds_enabled"), DesiredState.bFixedBounds);

		FixedBoundsObject->SetBoolField(TEXT("enabled"), DesiredState.bFixedBounds);
		FixedBoundsObject->SetObjectField(TEXT("box"), MakeBoxJsonObject(DesiredState.FixedBounds));
		return true;
	}

	void AddDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FNiagaraSystemRouteSpec& Spec,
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
		for (const FNiagaraSystemRouteSpec& Spec : NiagaraSystemRouteSpecs)
		{
			AddDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, Spec, OutChanges);
		}
	}

	bool DoWritableRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot)
	{
		for (const FNiagaraSystemRouteSpec& Spec : NiagaraSystemRouteSpecs)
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
		TArray<FUnrealAssistantNiagaraSystemPatchStep>& OutSteps,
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
					FString::Printf(TEXT("NiagaraSystem route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FNiagaraSystemRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("NiagaraSystem route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active NiagaraSystem Layer 1 routes under /defaults or /fixed_bounds.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current NiagaraSystem value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantNiagaraSystemPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UNiagaraSystem* NiagaraSystem, const FDesiredNiagaraSystemState& DesiredState, FString& OutReason)
	{
		if (NiagaraSystem == nullptr)
		{
			OutReason = TEXT("NiagaraSystem is null.");
			return false;
		}

		auto SetBoolProperty = [&](const TCHAR* PropertyName, bool bValue) -> bool
		{
			const FBoolProperty* Property = FindFProperty<FBoolProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem property '%s' could not be resolved."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, bValue);
			return true;
		};

		auto SetIntProperty = [&](const TCHAR* PropertyName, int32 IntValue) -> bool
		{
			const FIntProperty* Property = FindFProperty<FIntProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem property '%s' could not be resolved."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, IntValue);
			return true;
		};

		auto SetFloatProperty = [&](const TCHAR* PropertyName, float FloatValue) -> bool
		{
			const FFloatProperty* Property = FindFProperty<FFloatProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem property '%s' could not be resolved."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, FloatValue);
			return true;
		};

		NiagaraSystem->Modify();
		NiagaraSystem->PreEditChange(nullptr);
		if (!SetBoolProperty(TEXT("bDeterminism"), DesiredState.bDeterminism) ||
			!SetIntProperty(TEXT("RandomSeed"), DesiredState.RandomSeed))
		{
			return false;
		}

		// Niagara recomputes WarmupTickCount on each setter call, so tick delta must be
		// applied first to preserve the requested warmup_time after quantization.
		NiagaraSystem->SetWarmupTickDelta(DesiredState.WarmupTickDelta);
		NiagaraSystem->SetWarmupTime(DesiredState.WarmupTime);
		if (!SetBoolProperty(TEXT("bFixedTickDelta"), DesiredState.bFixedTickDelta) ||
			!SetFloatProperty(TEXT("FixedTickDeltaTime"), DesiredState.FixedTickDeltaTime))
		{
			return false;
		}

		NiagaraSystem->bFixedBounds = DesiredState.bFixedBounds;
		NiagaraSystem->SetFixedBounds(DesiredState.FixedBounds);
		NiagaraSystem->PostEditChange();
		NiagaraSystem->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UNiagaraSystem* NiagaraSystem,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraSystem, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantNiagaraSystemPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FDesiredNiagaraSystemState DesiredState;
		FString PreviewReason;
		if (!TryBuildDesiredState(NiagaraSystem, PatchSteps, DesiredState, PreviewReason))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraSystem assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save NiagaraSystem assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective NiagaraSystem changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(NiagaraSystem, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(NiagaraSystem, TEXT("NiagaraSystem"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraSystem auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraSystem, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live NiagaraSystem result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantNiagaraSystemWriter::ExecutePatch(
	const FAssetData& AssetData,
	UNiagaraSystem* NiagaraSystem,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, NiagaraSystem, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
