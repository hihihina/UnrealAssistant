#include "Curve/UnrealAssistantCurveLinearColorWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Curves/CurveLinearColor.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* CurveLinearColorPatchHint = TEXT("Use export_asset_json first to inspect writable CurveLinearColor adjustment routes, or send exact /curves/* separately.");
	constexpr const TCHAR* CurveLinearColorStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported key array for exact /curves/r, /curves/g, /curves/b, or /curves/a. Do not mix exact /curves/* with Layer 1 /adjustments routes in the same request.");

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

	struct FCurveLinearColorStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* FieldName;
		int32 ChannelIndex;
	};

	struct FUnrealAssistantCurveLinearColorKeySpec
	{
		float Time = 0.0f;
		float Value = 0.0f;
		ERichCurveInterpMode InterpMode = RCIM_Linear;
		ERichCurveTangentMode TangentMode = RCTM_Auto;
		ERichCurveTangentWeightMode TangentWeightMode = RCTWM_WeightedNone;
		float ArriveTangent = 0.0f;
		float ArriveTangentWeight = 0.0f;
		float LeaveTangent = 0.0f;
		float LeaveTangentWeight = 0.0f;
	};

	struct FUnrealAssistantCurveLinearColorStructureStep
	{
		const FCurveLinearColorStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantCurveLinearColorKeySpec> Keys;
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

	const FCurveLinearColorStructureRouteSpec CurveLinearColorStructureRouteSpecs[] = {
		{ TEXT("/curves/r"), TEXT("r"), 0 },
		{ TEXT("/curves/g"), TEXT("g"), 1 },
		{ TEXT("/curves/b"), TEXT("b"), 2 },
		{ TEXT("/curves/a"), TEXT("a"), 3 }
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

	const FCurveLinearColorStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FCurveLinearColorStructureRouteSpec& Spec : CurveLinearColorStructureRouteSpecs)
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

	template <typename EnumType>
	FString GetEnumValueName(EnumType Value)
	{
		if (const UEnum* Enum = StaticEnum<EnumType>())
		{
			return Enum->GetNameStringByValue(static_cast<int64>(Value));
		}

		return LexToString(static_cast<int64>(Value));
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

	bool TryGetCurvesObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutCurves)
	{
		OutCurves.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* CurvesValue = Snapshot->Values.Find(TEXT("curves"));
		if (CurvesValue == nullptr || !CurvesValue->IsValid() || (*CurvesValue)->Type != EJson::Object)
		{
			return false;
		}

		OutCurves = (*CurvesValue)->AsObject();
		return OutCurves.IsValid();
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

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FCurveLinearColorStructureRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Curves;
		if (!TryGetCurvesObject(Snapshot, Curves))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Curves->Values.Find(Spec.FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonObject> MakeRangeObject(bool bHasRange, float MinValue, float MaxValue)
	{
		TSharedPtr<FJsonObject> RangeObject = MakeShared<FJsonObject>();
		RangeObject->SetBoolField(TEXT("has_range"), bHasRange);
		if (bHasRange)
		{
			RangeObject->SetNumberField(TEXT("min"), MinValue);
			RangeObject->SetNumberField(TEXT("max"), MaxValue);
		}

		return RangeObject;
	}

	TSharedPtr<FJsonObject> MakeComparableSnapshot(const TSharedPtr<FJsonObject>& Snapshot)
	{
		TSharedPtr<FJsonObject> ComparableSnapshot = UnrealAssistant::Patching::CloneJsonObject(Snapshot);
		if (!ComparableSnapshot.IsValid())
		{
			return ComparableSnapshot;
		}

		const TSharedPtr<FJsonObject>* EditorStateObject = nullptr;
		if (ComparableSnapshot->TryGetObjectField(TEXT("editor_state"), EditorStateObject) &&
			EditorStateObject != nullptr &&
			EditorStateObject->IsValid())
		{
			(*EditorStateObject)->RemoveField(TEXT("is_dirty"));
		}

		return ComparableSnapshot;
	}

	bool DoComparableSnapshotsMatch(
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		const TSharedPtr<FJsonObject> ComparableLeft = MakeComparableSnapshot(LeftSnapshot);
		const TSharedPtr<FJsonObject> ComparableRight = MakeComparableSnapshot(RightSnapshot);
		if (!ComparableLeft.IsValid() || !ComparableRight.IsValid())
		{
			return false;
		}

		return UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(ComparableLeft),
			MakeShared<FJsonValueObject>(ComparableRight));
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

	void CanonicalizeKeySpecs(TArray<FUnrealAssistantCurveLinearColorKeySpec>& Keys)
	{
		Algo::Sort(Keys, [](const FUnrealAssistantCurveLinearColorKeySpec& Left, const FUnrealAssistantCurveLinearColorKeySpec& Right)
		{
			if (!FMath::IsNearlyEqual(Left.Time, Right.Time, KINDA_SMALL_NUMBER))
			{
				return Left.Time < Right.Time;
			}

			return Left.Value < Right.Value;
		});
	}

	bool AreKeySpecsEquivalent(
		const TArray<FUnrealAssistantCurveLinearColorKeySpec>& LeftKeys,
		const TArray<FUnrealAssistantCurveLinearColorKeySpec>& RightKeys)
	{
		if (LeftKeys.Num() != RightKeys.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftKeys.Num(); ++Index)
		{
			const FUnrealAssistantCurveLinearColorKeySpec& Left = LeftKeys[Index];
			const FUnrealAssistantCurveLinearColorKeySpec& Right = RightKeys[Index];
			if (!FMath::IsNearlyEqual(Left.Time, Right.Time, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(Left.Value, Right.Value, KINDA_SMALL_NUMBER) ||
				Left.InterpMode != Right.InterpMode ||
				Left.TangentMode != Right.TangentMode ||
				Left.TangentWeightMode != Right.TangentWeightMode ||
				!FMath::IsNearlyEqual(Left.ArriveTangent, Right.ArriveTangent, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(Left.ArriveTangentWeight, Right.ArriveTangentWeight, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(Left.LeaveTangent, Right.LeaveTangent, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(Left.LeaveTangentWeight, Right.LeaveTangentWeight, KINDA_SMALL_NUMBER))
			{
				return false;
			}
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeKeyJsonValue(const FUnrealAssistantCurveLinearColorKeySpec& Key, const int32 KeyIndex)
	{
		TSharedPtr<FJsonObject> KeyObject = MakeShared<FJsonObject>();
		KeyObject->SetNumberField(TEXT("index"), KeyIndex);
		KeyObject->SetNumberField(TEXT("time"), Key.Time);
		KeyObject->SetNumberField(TEXT("value"), Key.Value);
		KeyObject->SetStringField(TEXT("interp_mode"), GetEnumValueName(Key.InterpMode));
		KeyObject->SetStringField(TEXT("tangent_mode"), GetEnumValueName(Key.TangentMode));
		KeyObject->SetStringField(TEXT("tangent_weight_mode"), GetEnumValueName(Key.TangentWeightMode));
		KeyObject->SetNumberField(TEXT("arrive_tangent"), Key.ArriveTangent);
		KeyObject->SetNumberField(TEXT("arrive_tangent_weight"), Key.ArriveTangentWeight);
		KeyObject->SetNumberField(TEXT("leave_tangent"), Key.LeaveTangent);
		KeyObject->SetNumberField(TEXT("leave_tangent_weight"), Key.LeaveTangentWeight);
		return MakeShared<FJsonValueObject>(KeyObject);
	}

	TSharedPtr<FJsonValue> MakeKeysJsonValue(const TArray<FUnrealAssistantCurveLinearColorKeySpec>& Keys)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Keys.Num());
		for (int32 Index = 0; Index < Keys.Num(); ++Index)
		{
			Values.Add(MakeKeyJsonValue(Keys[Index], Index));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	void BuildRichCurveKeysFromSpecs(
		const TArray<FUnrealAssistantCurveLinearColorKeySpec>& Keys,
		TArray<FRichCurveKey>& OutRichKeys)
	{
		OutRichKeys.Reset();
		OutRichKeys.Reserve(Keys.Num());
		for (const FUnrealAssistantCurveLinearColorKeySpec& Key : Keys)
		{
			FRichCurveKey& RichKey = OutRichKeys.AddDefaulted_GetRef();
			RichKey.Time = Key.Time;
			RichKey.Value = Key.Value;
			RichKey.InterpMode = Key.InterpMode;
			RichKey.TangentMode = Key.TangentMode;
			RichKey.TangentWeightMode = Key.TangentWeightMode;
			RichKey.ArriveTangent = Key.ArriveTangent;
			RichKey.ArriveTangentWeight = Key.ArriveTangentWeight;
			RichKey.LeaveTangent = Key.LeaveTangent;
			RichKey.LeaveTangentWeight = Key.LeaveTangentWeight;
		}
	}

	TSharedPtr<FJsonValue> MakeCurveChannelJsonValue(const FRichCurve& Curve)
	{
		TSharedPtr<FJsonObject> ChannelObject = MakeShared<FJsonObject>();
		const bool bHasDefaultValue = Curve.GetDefaultValue() != MAX_flt;

		ChannelObject->SetNumberField(TEXT("key_count"), Curve.GetNumKeys());
		ChannelObject->SetBoolField(TEXT("has_any_data"), Curve.HasAnyData());
		ChannelObject->SetBoolField(TEXT("is_constant"), Curve.IsConstant());
		ChannelObject->SetBoolField(TEXT("has_default_value"), bHasDefaultValue);
		if (bHasDefaultValue)
		{
			ChannelObject->SetNumberField(TEXT("default_value"), Curve.GetDefaultValue());
		}
		else
		{
			ChannelObject->RemoveField(TEXT("default_value"));
		}

		ChannelObject->SetStringField(TEXT("pre_infinity_extrap"), GetEnumValueName(Curve.PreInfinityExtrap.GetValue()));
		ChannelObject->SetStringField(TEXT("post_infinity_extrap"), GetEnumValueName(Curve.PostInfinityExtrap.GetValue()));

		if (Curve.GetNumKeys() > 0)
		{
			float MinTime = 0.0f;
			float MaxTime = 0.0f;
			float MinValue = 0.0f;
			float MaxValue = 0.0f;
			Curve.GetTimeRange(MinTime, MaxTime);
			Curve.GetValueRange(MinValue, MaxValue);
			ChannelObject->SetObjectField(TEXT("time_range"), MakeRangeObject(true, MinTime, MaxTime));
			ChannelObject->SetObjectField(TEXT("value_range"), MakeRangeObject(true, MinValue, MaxValue));
		}
		else
		{
			ChannelObject->SetObjectField(TEXT("time_range"), MakeRangeObject(false, 0.0f, 0.0f));
			ChannelObject->SetObjectField(TEXT("value_range"), MakeRangeObject(false, 0.0f, 0.0f));
		}

		TArray<FUnrealAssistantCurveLinearColorKeySpec> KeySpecs;
		for (const FRichCurveKey& Key : Curve.GetConstRefOfKeys())
		{
			FUnrealAssistantCurveLinearColorKeySpec& KeySpec = KeySpecs.AddDefaulted_GetRef();
			KeySpec.Time = Key.Time;
			KeySpec.Value = Key.Value;
			KeySpec.InterpMode = Key.InterpMode.GetValue();
			KeySpec.TangentMode = Key.TangentMode.GetValue();
			KeySpec.TangentWeightMode = Key.TangentWeightMode.GetValue();
			KeySpec.ArriveTangent = Key.ArriveTangent;
			KeySpec.ArriveTangentWeight = Key.ArriveTangentWeight;
			KeySpec.LeaveTangent = Key.LeaveTangent;
			KeySpec.LeaveTangentWeight = Key.LeaveTangentWeight;
		}
		ChannelObject->SetField(TEXT("keys"), MakeKeysJsonValue(KeySpecs));

		return MakeShared<FJsonValueObject>(ChannelObject);
	}

	bool TryReadKeySpecsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantCurveLinearColorKeySpec>& OutKeys)
	{
		OutKeys.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutKeys.Reserve(ArrayValue.Num());
		for (const TSharedPtr<FJsonValue>& EntryValue : ArrayValue)
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				return false;
			}

			const TSharedPtr<FJsonObject> KeyObject = EntryValue->AsObject();
			const TSharedPtr<FJsonValue>* TimeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("time")) : nullptr;
			const TSharedPtr<FJsonValue>* KeyValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("value")) : nullptr;
			const TSharedPtr<FJsonValue>* InterpModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("interp_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* TangentModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("tangent_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* TangentWeightModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("tangent_weight_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* ArriveTangentValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("arrive_tangent")) : nullptr;
			const TSharedPtr<FJsonValue>* ArriveWeightValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("arrive_tangent_weight")) : nullptr;
			const TSharedPtr<FJsonValue>* LeaveTangentValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("leave_tangent")) : nullptr;
			const TSharedPtr<FJsonValue>* LeaveWeightValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("leave_tangent_weight")) : nullptr;
			if (!KeyObject.IsValid() ||
				TimeValue == nullptr ||
				KeyValue == nullptr ||
				InterpModeValue == nullptr ||
				TangentModeValue == nullptr ||
				TangentWeightModeValue == nullptr ||
				ArriveTangentValue == nullptr ||
				ArriveWeightValue == nullptr ||
				LeaveTangentValue == nullptr ||
				LeaveWeightValue == nullptr)
			{
				return false;
			}

			double Time = 0.0;
			double NumericValue = 0.0;
			double ArriveTangent = 0.0;
			double ArriveWeight = 0.0;
			double LeaveTangent = 0.0;
			double LeaveWeight = 0.0;
			FString InterpModeName;
			FString TangentModeName;
			FString TangentWeightModeName;
			if (!TryReadNumber(*TimeValue, Time) ||
				!TryReadNumber(*KeyValue, NumericValue) ||
				!TryReadNumber(*ArriveTangentValue, ArriveTangent) ||
				!TryReadNumber(*ArriveWeightValue, ArriveWeight) ||
				!TryReadNumber(*LeaveTangentValue, LeaveTangent) ||
				!TryReadNumber(*LeaveWeightValue, LeaveWeight) ||
				!TryReadString(*InterpModeValue, InterpModeName) ||
				!TryReadString(*TangentModeValue, TangentModeName) ||
				!TryReadString(*TangentWeightModeValue, TangentWeightModeName))
			{
				return false;
			}

			FUnrealAssistantCurveLinearColorKeySpec& Key = OutKeys.AddDefaulted_GetRef();
			Key.Time = static_cast<float>(Time);
			Key.Value = static_cast<float>(NumericValue);
			Key.ArriveTangent = static_cast<float>(ArriveTangent);
			Key.ArriveTangentWeight = static_cast<float>(ArriveWeight);
			Key.LeaveTangent = static_cast<float>(LeaveTangent);
			Key.LeaveTangentWeight = static_cast<float>(LeaveWeight);

			FString CanonicalName;
			if (!TryResolveEnumValueByName(InterpModeName, Key.InterpMode, CanonicalName) ||
				!TryResolveEnumValueByName(TangentModeName, Key.TangentMode, CanonicalName) ||
				!TryResolveEnumValueByName(TangentWeightModeName, Key.TangentWeightMode, CanonicalName))
			{
				return false;
			}
		}

		CanonicalizeKeySpecs(OutKeys);
		return true;
	}

	bool TryBuildKeySpecsFromValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantCurveLinearColorKeySpec>& OutKeys,
		FString& OutReason)
	{
		TSharedPtr<FJsonValue> KeyArrayValue = Value;
		if (Value.IsValid() && Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ChannelObject = Value->AsObject();
			const TSharedPtr<FJsonValue>* KeysValue = ChannelObject.IsValid() ? ChannelObject->Values.Find(TEXT("keys")) : nullptr;
			if (KeysValue == nullptr || !KeysValue->IsValid() || (*KeysValue)->Type != EJson::Array)
			{
				OutReason = TEXT("CurveLinearColor exact /curves/* object payload must include a keys array.");
				return false;
			}

			KeyArrayValue = *KeysValue;
		}

		if (!TryReadKeySpecsFromSnapshotValue(KeyArrayValue, OutKeys))
		{
			OutReason = TEXT("CurveLinearColor exact /curves/* expects either a key array or an exported channel object with keys.");
			return false;
		}

		for (int32 Index = 1; Index < OutKeys.Num(); ++Index)
		{
			if (FMath::IsNearlyEqual(OutKeys[Index - 1].Time, OutKeys[Index].Time, KINDA_SMALL_NUMBER))
			{
				OutReason = TEXT("CurveLinearColor exact /curves/* cannot contain duplicate time values within a channel.");
				return false;
			}
		}

		return true;
	}

	bool TryReadChannelKeySpecsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& ChannelValue,
		TArray<FUnrealAssistantCurveLinearColorKeySpec>& OutKeys)
	{
		OutKeys.Reset();
		if (!ChannelValue.IsValid() || ChannelValue->Type != EJson::Object)
		{
			return false;
		}

		const TSharedPtr<FJsonObject> ChannelObject = ChannelValue->AsObject();
		const TSharedPtr<FJsonValue>* KeysValue = ChannelObject.IsValid() ? ChannelObject->Values.Find(TEXT("keys")) : nullptr;
		if (KeysValue == nullptr || !KeysValue->IsValid())
		{
			return false;
		}

		return TryReadKeySpecsFromSnapshotValue(*KeysValue, OutKeys);
	}

	bool TryBuildUpdatedChannelValue(
		const TSharedPtr<FJsonValue>& CurrentChannelValue,
		const TArray<FUnrealAssistantCurveLinearColorKeySpec>& NewKeys,
		TSharedPtr<FJsonValue>& OutUpdatedValue,
		FString& OutReason)
	{
		if (!CurrentChannelValue.IsValid() || CurrentChannelValue->Type != EJson::Object)
		{
			OutReason = TEXT("CurveLinearColor preview snapshot is missing a valid /curves/<channel> block.");
			return false;
		}

		const TSharedPtr<FJsonObject> ChannelObject = CurrentChannelValue->AsObject();
		FString PreInfinityName;
		FString PostInfinityName;
		bool bHasDefaultValue = false;
		if (!ChannelObject.IsValid() ||
			!ChannelObject->TryGetStringField(TEXT("pre_infinity_extrap"), PreInfinityName) ||
			!ChannelObject->TryGetStringField(TEXT("post_infinity_extrap"), PostInfinityName) ||
			!ChannelObject->TryGetBoolField(TEXT("has_default_value"), bHasDefaultValue))
		{
			OutReason = TEXT("CurveLinearColor channel snapshot is missing required summary fields.");
			return false;
		}

		double DefaultValue = 0.0;
		if (bHasDefaultValue &&
			(!ChannelObject->TryGetNumberField(TEXT("default_value"), DefaultValue) || !FMath::IsFinite(DefaultValue)))
		{
			OutReason = TEXT("CurveLinearColor channel snapshot has an invalid default_value.");
			return false;
		}

		ERichCurveExtrapolation PreInfinity = RCCE_Constant;
		ERichCurveExtrapolation PostInfinity = RCCE_Constant;
		FString CanonicalName;
		if (!TryResolveEnumValueByName(PreInfinityName, PreInfinity, CanonicalName) ||
			!TryResolveEnumValueByName(PostInfinityName, PostInfinity, CanonicalName))
		{
			OutReason = TEXT("CurveLinearColor channel snapshot has unsupported infinity extrapolation values.");
			return false;
		}

		FRichCurve UpdatedCurve;
		UpdatedCurve.PreInfinityExtrap = PreInfinity;
		UpdatedCurve.PostInfinityExtrap = PostInfinity;
		if (bHasDefaultValue)
		{
			UpdatedCurve.SetDefaultValue(static_cast<float>(DefaultValue));
		}
		else
		{
			UpdatedCurve.ClearDefaultValue();
		}

		TArray<FRichCurveKey> RichKeys;
		BuildRichCurveKeysFromSpecs(NewKeys, RichKeys);
		UpdatedCurve.SetKeys(RichKeys);
		OutUpdatedValue = MakeCurveChannelJsonValue(UpdatedCurve);
		return true;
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

	void BuildStructureDiffFromSteps(
		const TArray<FUnrealAssistantCurveLinearColorStructureStep>& StructureSteps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		OutChanges.Reserve(StructureSteps.Num());
		for (const FUnrealAssistantCurveLinearColorStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr ||
				UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				continue;
			}

			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.RouteSpec->Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool DoStructureStepsMatchAfterSnapshot(
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const TArray<FUnrealAssistantCurveLinearColorStructureStep>& StructureSteps)
	{
		if (!AfterSnapshot.IsValid())
		{
			return false;
		}

		for (const FUnrealAssistantCurveLinearColorStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr || !Step.NewValue.IsValid())
			{
				return false;
			}

			const TSharedPtr<FJsonValue> LiveValue = GetCurrentStructureValue(AfterSnapshot, *Step.RouteSpec);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(LiveValue, Step.NewValue))
			{
				continue;
			}

			TArray<FUnrealAssistantCurveLinearColorKeySpec> LiveKeys;
			if (!TryReadChannelKeySpecsFromSnapshotValue(LiveValue, LiveKeys) ||
				!AreKeySpecsEquivalent(LiveKeys, Step.Keys))
			{
				return false;
			}
		}

		return true;
	}

	bool TryRefreshDefaultsFromCurvesSnapshot(const TSharedPtr<FJsonObject>& Snapshot, FString& OutReason)
	{
		TSharedPtr<FJsonObject> CurvesObject;
		if (!TryGetCurvesObject(Snapshot, CurvesObject))
		{
			OutReason = TEXT("CurveLinearColor preview snapshot is missing the curves block.");
			return false;
		}

		const TSharedPtr<FJsonValue>* DefaultsValue = Snapshot->Values.Find(TEXT("defaults"));
		if (DefaultsValue == nullptr || !DefaultsValue->IsValid() || (*DefaultsValue)->Type != EJson::Object)
		{
			OutReason = TEXT("CurveLinearColor preview snapshot is missing the defaults block.");
			return false;
		}

		TSharedPtr<FJsonObject> DefaultsObject = (*DefaultsValue)->AsObject();
		if (!DefaultsObject.IsValid())
		{
			OutReason = TEXT("CurveLinearColor preview snapshot has an invalid defaults block.");
			return false;
		}

		int32 TotalKeyCount = 0;
		bool bHasAnyData = false;
		int32 AlphaKeyCount = 0;
		bool bHasTimeRange = false;
		float MinTime = 0.0f;
		float MaxTime = 0.0f;
		TSharedPtr<FJsonObject> KeyCountsObject = MakeShared<FJsonObject>();

		for (const FCurveLinearColorStructureRouteSpec& Spec : CurveLinearColorStructureRouteSpecs)
		{
			const TSharedPtr<FJsonValue>* ChannelValue = CurvesObject->Values.Find(Spec.FieldName);
			if (ChannelValue == nullptr || !ChannelValue->IsValid() || (*ChannelValue)->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("CurveLinearColor preview snapshot is missing channel '%s' under /curves."), Spec.FieldName);
				return false;
			}

			const TSharedPtr<FJsonObject> ChannelObject = (*ChannelValue)->AsObject();
			const TSharedPtr<FJsonValue>* HasAnyDataValue = ChannelObject.IsValid() ? ChannelObject->Values.Find(TEXT("has_any_data")) : nullptr;
			bool bChannelHasAnyData = false;
			if (HasAnyDataValue == nullptr || !TryReadBool(*HasAnyDataValue, bChannelHasAnyData))
			{
				OutReason = FString::Printf(TEXT("CurveLinearColor preview snapshot channel '%s' is missing has_any_data."), Spec.FieldName);
				return false;
			}

			TArray<FUnrealAssistantCurveLinearColorKeySpec> ChannelKeys;
			if (!TryReadChannelKeySpecsFromSnapshotValue(*ChannelValue, ChannelKeys))
			{
				OutReason = FString::Printf(TEXT("CurveLinearColor preview snapshot channel '%s' is missing a valid keys array."), Spec.FieldName);
				return false;
			}

			TotalKeyCount += ChannelKeys.Num();
			bHasAnyData = bHasAnyData || bChannelHasAnyData;
			if (Spec.ChannelIndex == 3)
			{
				AlphaKeyCount = ChannelKeys.Num();
			}

			for (const FUnrealAssistantCurveLinearColorKeySpec& Key : ChannelKeys)
			{
				if (!bHasTimeRange)
				{
					bHasTimeRange = true;
					MinTime = Key.Time;
					MaxTime = Key.Time;
				}
				else
				{
					MinTime = FMath::Min(MinTime, Key.Time);
					MaxTime = FMath::Max(MaxTime, Key.Time);
				}
			}

			KeyCountsObject->SetNumberField(Spec.FieldName, ChannelKeys.Num());
		}

		DefaultsObject->SetNumberField(TEXT("channel_count"), UE_ARRAY_COUNT(CurveLinearColorStructureRouteSpecs));
		DefaultsObject->SetNumberField(TEXT("total_key_count"), TotalKeyCount);
		DefaultsObject->SetBoolField(TEXT("has_any_data"), bHasAnyData);
		DefaultsObject->SetBoolField(TEXT("has_alpha_keys"), AlphaKeyCount > 0);
		DefaultsObject->SetObjectField(TEXT("time_range"), MakeRangeObject(bHasTimeRange, MinTime, MaxTime));
		DefaultsObject->SetObjectField(TEXT("key_counts"), KeyCountsObject);
		return true;
	}

	bool TryGenerateStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantCurveLinearColorStructureStep>& StructureSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("CurveLinearColor preview snapshot is invalid.");
			return false;
		}

		TSharedPtr<FJsonObject> CurvesObject;
		if (!TryGetCurvesObject(OutPreviewSnapshot, CurvesObject))
		{
			OutReason = TEXT("CurveLinearColor preview snapshot is missing the curves block.");
			return false;
		}

		for (const FUnrealAssistantCurveLinearColorStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr || !Step.NewValue.IsValid())
			{
				OutReason = TEXT("CurveLinearColor structure preview step is invalid.");
				return false;
			}

			CurvesObject->SetField(Step.RouteSpec->FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return TryRefreshDefaultsFromCurvesSnapshot(OutPreviewSnapshot, OutReason);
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
					TEXT("Use one of the active CurveLinearColor adjustment-layer routes under /adjustments, or send exact /curves/* separately.")));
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

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantCurveLinearColorStructureStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TSet<FString> SeenPaths;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("CurveLinearColor structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveLinearColorStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("CurveLinearColor exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveLinearColorStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FCurveLinearColorStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("CurveLinearColor structure routes currently support only exact /curves/r, /curves/g, /curves/b, and /curves/a."),
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveLinearColorStructurePatchHint));
				return false;
			}

			FUnrealAssistantCurveLinearColorStructureStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryBuildKeySpecsFromValue(Operation.Value, Step.Keys, ParseReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ParseReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveLinearColorStructurePatchHint));
				return false;
			}

			TArray<FUnrealAssistantCurveLinearColorKeySpec> CurrentKeys;
			if (TryReadChannelKeySpecsFromSnapshotValue(Step.OldValue, CurrentKeys) &&
				AreKeySpecsEquivalent(CurrentKeys, Step.Keys))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current CurveLinearColor key block and was skipped."), RouteSpec->Path));
				OutSteps.Pop();
				continue;
			}

			FString BuildReason;
			if (!TryBuildUpdatedChannelValue(Step.OldValue, Step.Keys, Step.NewValue, BuildReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INTERNAL_ERROR"),
					BuildReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveLinearColorStructurePatchHint));
				return false;
			}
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

	bool TryApplyChannelKeys(
		UCurveLinearColor* CurveLinearColor,
		const FCurveLinearColorStructureRouteSpec& RouteSpec,
		const TArray<FUnrealAssistantCurveLinearColorKeySpec>& Keys,
		FString& OutReason)
	{
		if (CurveLinearColor == nullptr)
		{
			OutReason = TEXT("CurveLinearColor is null.");
			return false;
		}

		if (RouteSpec.ChannelIndex < 0 || RouteSpec.ChannelIndex >= UE_ARRAY_COUNT(CurveLinearColor->FloatCurves))
		{
			OutReason = FString::Printf(TEXT("CurveLinearColor channel index %d is out of range."), RouteSpec.ChannelIndex);
			return false;
		}

		TArray<FRichCurveKey> RichKeys;
		BuildRichCurveKeysFromSpecs(Keys, RichKeys);
		CurveLinearColor->FloatCurves[RouteSpec.ChannelIndex].SetKeys(RichKeys);
		return true;
	}

	bool TryApplyStructureSteps(
		UCurveLinearColor* CurveLinearColor,
		const TArray<FUnrealAssistantCurveLinearColorStructureStep>& StructureSteps,
		FString& OutReason)
	{
		if (CurveLinearColor == nullptr)
		{
			OutReason = TEXT("CurveLinearColor is null.");
			return false;
		}

		CurveLinearColor->Modify();
		for (const FUnrealAssistantCurveLinearColorStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("CurveLinearColor structure step is missing route metadata.");
				return false;
			}

			if (!TryApplyChannelKeys(CurveLinearColor, *Step.RouteSpec, Step.Keys, OutReason))
			{
				return false;
			}
		}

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

		if (!DoComparableSnapshotsMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live CurveLinearColor result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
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

		TArray<FUnrealAssistantCurveLinearColorStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGenerateStructurePreviewSnapshot(OutResult.BeforeSnapshot, StructureSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview"), CurveLinearColorStructurePatchHint));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSteps(StructureSteps, DiffChanges);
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
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective CurveLinearColor structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(CurveLinearColor, StructureSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), CurveLinearColorStructurePatchHint));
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

		if (!DoComparableSnapshotsMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot) &&
			!DoStructureStepsMatchAfterSnapshot(OutResult.AfterSnapshot, StructureSteps))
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
	bool bHasStructureOperations = false;
	bool bHasPropertyOperations = false;
	for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
	{
		if (FindStructureRouteSpec(Operation.Path) != nullptr)
		{
			bHasStructureOperations = true;
		}
		else
		{
			bHasPropertyOperations = true;
		}
	}

	if (bHasStructureOperations && bHasPropertyOperations)
	{
		OutResult = {};
		OutResult.Errors.Add(MakePatchError(
			TEXT("INVALID_REQUEST"),
			TEXT("CurveLinearColor Layer 2 exact /curves/* requests must currently be sent separately from CurveLinearColor Layer 1 routes under /adjustments."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			CurveLinearColorStructurePatchHint));
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, CurveLinearColor, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, CurveLinearColor, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
