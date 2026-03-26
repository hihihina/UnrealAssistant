#include "Curve/UnrealAssistantCurveFloatWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Curves/CurveFloat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* CurveFloatPatchHint = TEXT("Use export_asset_json first to inspect writable CurveFloat defaults routes, or send exact /keys separately.");
	constexpr const TCHAR* CurveFloatStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /keys block. Do not mix exact /keys with CurveFloat Layer 1 /defaults routes in the same request.");

	enum class ECurveFloatFieldKind : uint8
	{
		IsEventCurve,
		DefaultValue,
		PreInfinityExtrap,
		PostInfinityExtrap
	};

	enum class ECurveFloatStructureKind : uint8
	{
		Keys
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

	struct FCurveFloatStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* FieldName;
		ECurveFloatStructureKind Kind;
	};

	struct FUnrealAssistantCurveFloatKeySpec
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

	struct FUnrealAssistantCurveFloatStructureStep
	{
		const FCurveFloatStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantCurveFloatKeySpec> Keys;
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

	const FCurveFloatStructureRouteSpec CurveFloatStructureRouteSpecs[] = {
		{ TEXT("/keys"), TEXT("keys"), ECurveFloatStructureKind::Keys }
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

	const FCurveFloatStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FCurveFloatStructureRouteSpec& Spec : CurveFloatStructureRouteSpecs)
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

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FCurveFloatStructureRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Snapshot->Values.Find(Spec.FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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

	bool HasCurveDefaultValue(const FRichCurve& Curve)
	{
		return Curve.GetDefaultValue() != MAX_flt;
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

	void CanonicalizeKeySpecs(TArray<FUnrealAssistantCurveFloatKeySpec>& Keys)
	{
		Algo::Sort(Keys, [](const FUnrealAssistantCurveFloatKeySpec& Left, const FUnrealAssistantCurveFloatKeySpec& Right)
		{
			if (!FMath::IsNearlyEqual(Left.Time, Right.Time, KINDA_SMALL_NUMBER))
			{
				return Left.Time < Right.Time;
			}

			return Left.Value < Right.Value;
		});
	}

	bool AreKeySpecsEquivalent(
		const TArray<FUnrealAssistantCurveFloatKeySpec>& LeftKeys,
		const TArray<FUnrealAssistantCurveFloatKeySpec>& RightKeys)
	{
		if (LeftKeys.Num() != RightKeys.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftKeys.Num(); ++Index)
		{
			const FUnrealAssistantCurveFloatKeySpec& Left = LeftKeys[Index];
			const FUnrealAssistantCurveFloatKeySpec& Right = RightKeys[Index];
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

	TSharedPtr<FJsonValue> MakeKeyJsonValue(const FUnrealAssistantCurveFloatKeySpec& Key, const int32 KeyIndex)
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

	TSharedPtr<FJsonValue> MakeKeysJsonValue(const TArray<FUnrealAssistantCurveFloatKeySpec>& Keys)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Keys.Num());
		for (int32 Index = 0; Index < Keys.Num(); ++Index)
		{
			Values.Add(MakeKeyJsonValue(Keys[Index], Index));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	bool TryReadKeySpecsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantCurveFloatKeySpec>& OutKeys)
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
			const TSharedPtr<FJsonValue>* ValueValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("value")) : nullptr;
			const TSharedPtr<FJsonValue>* InterpModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("interp_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* TangentModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("tangent_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* TangentWeightModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("tangent_weight_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* ArriveTangentValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("arrive_tangent")) : nullptr;
			const TSharedPtr<FJsonValue>* ArriveWeightValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("arrive_tangent_weight")) : nullptr;
			const TSharedPtr<FJsonValue>* LeaveTangentValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("leave_tangent")) : nullptr;
			const TSharedPtr<FJsonValue>* LeaveWeightValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("leave_tangent_weight")) : nullptr;
			if (!KeyObject.IsValid() ||
				TimeValue == nullptr ||
				ValueValue == nullptr ||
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
				!TryReadNumber(*ValueValue, NumericValue) ||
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

			FUnrealAssistantCurveFloatKeySpec& Key = OutKeys.AddDefaulted_GetRef();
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
		TArray<FUnrealAssistantCurveFloatKeySpec>& OutKeys,
		FString& OutReason)
	{
		OutKeys.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("CurveFloat exact /keys expects an array value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutKeys.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = ArrayValue[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("CurveFloat exact /keys requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> KeyObject = EntryValue->AsObject();
			const TSharedPtr<FJsonValue>* TimeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("time")) : nullptr;
			const TSharedPtr<FJsonValue>* ValueValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("value")) : nullptr;
			const TSharedPtr<FJsonValue>* InterpModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("interp_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* TangentModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("tangent_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* TangentWeightModeValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("tangent_weight_mode")) : nullptr;
			const TSharedPtr<FJsonValue>* ArriveTangentValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("arrive_tangent")) : nullptr;
			const TSharedPtr<FJsonValue>* ArriveWeightValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("arrive_tangent_weight")) : nullptr;
			const TSharedPtr<FJsonValue>* LeaveTangentValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("leave_tangent")) : nullptr;
			const TSharedPtr<FJsonValue>* LeaveWeightValue = KeyObject.IsValid() ? KeyObject->Values.Find(TEXT("leave_tangent_weight")) : nullptr;
			if (!KeyObject.IsValid() ||
				TimeValue == nullptr ||
				ValueValue == nullptr ||
				InterpModeValue == nullptr ||
				TangentModeValue == nullptr ||
				TangentWeightModeValue == nullptr ||
				ArriveTangentValue == nullptr ||
				ArriveWeightValue == nullptr ||
				LeaveTangentValue == nullptr ||
				LeaveWeightValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("CurveFloat exact /keys entry %d must provide time, value, interp_mode, tangent_mode, tangent_weight_mode, arrive_tangent, arrive_tangent_weight, leave_tangent, and leave_tangent_weight."), Index);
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
				!TryReadNumber(*ValueValue, NumericValue) ||
				!TryReadNumber(*ArriveTangentValue, ArriveTangent) ||
				!TryReadNumber(*ArriveWeightValue, ArriveWeight) ||
				!TryReadNumber(*LeaveTangentValue, LeaveTangent) ||
				!TryReadNumber(*LeaveWeightValue, LeaveWeight) ||
				!TryReadString(*InterpModeValue, InterpModeName) ||
				!TryReadString(*TangentModeValue, TangentModeName) ||
				!TryReadString(*TangentWeightModeValue, TangentWeightModeName))
			{
				OutReason = FString::Printf(TEXT("CurveFloat exact /keys entry %d must provide finite numeric fields and string enum fields."), Index);
				return false;
			}

			FUnrealAssistantCurveFloatKeySpec& Key = OutKeys.AddDefaulted_GetRef();
			Key.Time = static_cast<float>(Time);
			Key.Value = static_cast<float>(NumericValue);
			Key.ArriveTangent = static_cast<float>(ArriveTangent);
			Key.ArriveTangentWeight = static_cast<float>(ArriveWeight);
			Key.LeaveTangent = static_cast<float>(LeaveTangent);
			Key.LeaveTangentWeight = static_cast<float>(LeaveWeight);

			FString CanonicalInterpMode;
			if (!TryResolveEnumValueByName(InterpModeName, Key.InterpMode, CanonicalInterpMode))
			{
				OutReason = FString::Printf(TEXT("CurveFloat exact /keys entry %d has unsupported interp_mode '%s'."), Index, *InterpModeName);
				return false;
			}

			FString CanonicalTangentMode;
			if (!TryResolveEnumValueByName(TangentModeName, Key.TangentMode, CanonicalTangentMode))
			{
				OutReason = FString::Printf(TEXT("CurveFloat exact /keys entry %d has unsupported tangent_mode '%s'."), Index, *TangentModeName);
				return false;
			}

			FString CanonicalTangentWeightMode;
			if (!TryResolveEnumValueByName(TangentWeightModeName, Key.TangentWeightMode, CanonicalTangentWeightMode))
			{
				OutReason = FString::Printf(TEXT("CurveFloat exact /keys entry %d has unsupported tangent_weight_mode '%s'."), Index, *TangentWeightModeName);
				return false;
			}
		}

		CanonicalizeKeySpecs(OutKeys);
		for (int32 Index = 1; Index < OutKeys.Num(); ++Index)
		{
			if (FMath::IsNearlyEqual(OutKeys[Index - 1].Time, OutKeys[Index].Time, KINDA_SMALL_NUMBER))
			{
				OutReason = TEXT("CurveFloat exact /keys cannot contain duplicate time values.");
				return false;
			}
		}

		return true;
	}

	FRichCurve BuildCurveFromState(
		const TArray<FUnrealAssistantCurveFloatKeySpec>& Keys,
		const FDesiredCurveFloatState& DesiredState)
	{
		FRichCurve Curve;
		Curve.PreInfinityExtrap = DesiredState.PreInfinityExtrap;
		Curve.PostInfinityExtrap = DesiredState.PostInfinityExtrap;
		if (DesiredState.bHasDefaultValue)
		{
			Curve.SetDefaultValue(DesiredState.DefaultValue);
		}
		else
		{
			Curve.ClearDefaultValue();
		}

		TArray<FRichCurveKey> RichKeys;
		RichKeys.Reserve(Keys.Num());
		for (const FUnrealAssistantCurveFloatKeySpec& Key : Keys)
		{
			FRichCurveKey& RichKey = RichKeys.AddDefaulted_GetRef();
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
		Curve.SetKeys(RichKeys);
		return Curve;
	}

	bool ApplyCurveSummaryToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FRichCurve& Curve,
		const FDesiredCurveFloatState& DesiredState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			OutReason = TEXT("CurveFloat preview snapshot is missing the defaults block.");
			return false;
		}

		Defaults->SetBoolField(TEXT("is_event_curve"), DesiredState.bIsEventCurve);
		Defaults->SetNumberField(TEXT("key_count"), Curve.GetNumKeys());
		Defaults->SetBoolField(TEXT("has_any_data"), Curve.HasAnyData());
		Defaults->SetBoolField(TEXT("is_constant"), Curve.IsConstant());
		Defaults->SetBoolField(TEXT("has_default_value"), DesiredState.bHasDefaultValue);
		if (DesiredState.bHasDefaultValue)
		{
			Defaults->SetNumberField(TEXT("default_value"), DesiredState.DefaultValue);
		}
		else
		{
			Defaults->RemoveField(TEXT("default_value"));
		}

		Defaults->SetStringField(TEXT("pre_infinity_extrap"), GetEnumValueName(DesiredState.PreInfinityExtrap));
		Defaults->SetStringField(TEXT("post_infinity_extrap"), GetEnumValueName(DesiredState.PostInfinityExtrap));

		if (Curve.GetNumKeys() > 0)
		{
			float MinTime = 0.0f;
			float MaxTime = 0.0f;
			float MinValue = 0.0f;
			float MaxValue = 0.0f;
			Curve.GetTimeRange(MinTime, MaxTime);
			Curve.GetValueRange(MinValue, MaxValue);
			Defaults->SetObjectField(TEXT("time_range"), MakeRangeObject(true, MinTime, MaxTime));
			Defaults->SetObjectField(TEXT("value_range"), MakeRangeObject(true, MinValue, MaxValue));
		}
		else
		{
			Defaults->SetObjectField(TEXT("time_range"), MakeRangeObject(false, 0.0f, 0.0f));
			Defaults->SetObjectField(TEXT("value_range"), MakeRangeObject(false, 0.0f, 0.0f));
		}

		return true;
	}

	bool TryReadRangeObject(
		const TSharedPtr<FJsonObject>& Defaults,
		const TCHAR* FieldName,
		bool& OutHasRange,
		double& OutMin,
		double& OutMax)
	{
		OutHasRange = false;
		OutMin = 0.0;
		OutMax = 0.0;

		const TSharedPtr<FJsonObject>* RangeObject = nullptr;
		if (!Defaults.IsValid() ||
			!Defaults->TryGetObjectField(FieldName, RangeObject) ||
			RangeObject == nullptr ||
			!RangeObject->IsValid())
		{
			return false;
		}

		if (!(*RangeObject)->TryGetBoolField(TEXT("has_range"), OutHasRange))
		{
			return false;
		}

		if (!OutHasRange)
		{
			return true;
		}

		return (*RangeObject)->TryGetNumberField(TEXT("min"), OutMin) &&
			(*RangeObject)->TryGetNumberField(TEXT("max"), OutMax) &&
			FMath::IsFinite(OutMin) &&
			FMath::IsFinite(OutMax);
	}

	bool DoRangeFieldsMatch(
		const TSharedPtr<FJsonObject>& LeftDefaults,
		const TSharedPtr<FJsonObject>& RightDefaults,
		const TCHAR* FieldName)
	{
		bool bLeftHasRange = false;
		bool bRightHasRange = false;
		double LeftMin = 0.0;
		double LeftMax = 0.0;
		double RightMin = 0.0;
		double RightMax = 0.0;
		if (!TryReadRangeObject(LeftDefaults, FieldName, bLeftHasRange, LeftMin, LeftMax) ||
			!TryReadRangeObject(RightDefaults, FieldName, bRightHasRange, RightMin, RightMax))
		{
			return false;
		}

		if (bLeftHasRange != bRightHasRange)
		{
			return false;
		}

		if (!bLeftHasRange)
		{
			return true;
		}

		return FMath::IsNearlyEqual(LeftMin, RightMin, KINDA_SMALL_NUMBER) &&
			FMath::IsNearlyEqual(LeftMax, RightMax, KINDA_SMALL_NUMBER);
	}

	bool DoSummaryFieldsMatch(
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		TSharedPtr<FJsonObject> LeftDefaults;
		TSharedPtr<FJsonObject> RightDefaults;
		if (!TryGetDefaultsObject(LeftSnapshot, LeftDefaults) || !TryGetDefaultsObject(RightSnapshot, RightDefaults))
		{
			return false;
		}

		bool bLeftIsEventCurve = false;
		bool bRightIsEventCurve = false;
		bool bLeftHasAnyData = false;
		bool bRightHasAnyData = false;
		bool bLeftIsConstant = false;
		bool bRightIsConstant = false;
		bool bLeftHasDefaultValue = false;
		bool bRightHasDefaultValue = false;
		double LeftKeyCount = 0.0;
		double RightKeyCount = 0.0;
		if (!LeftDefaults->TryGetBoolField(TEXT("is_event_curve"), bLeftIsEventCurve) ||
			!RightDefaults->TryGetBoolField(TEXT("is_event_curve"), bRightIsEventCurve) ||
			!LeftDefaults->TryGetBoolField(TEXT("has_any_data"), bLeftHasAnyData) ||
			!RightDefaults->TryGetBoolField(TEXT("has_any_data"), bRightHasAnyData) ||
			!LeftDefaults->TryGetBoolField(TEXT("is_constant"), bLeftIsConstant) ||
			!RightDefaults->TryGetBoolField(TEXT("is_constant"), bRightIsConstant) ||
			!LeftDefaults->TryGetBoolField(TEXT("has_default_value"), bLeftHasDefaultValue) ||
			!RightDefaults->TryGetBoolField(TEXT("has_default_value"), bRightHasDefaultValue) ||
			!LeftDefaults->TryGetNumberField(TEXT("key_count"), LeftKeyCount) ||
			!RightDefaults->TryGetNumberField(TEXT("key_count"), RightKeyCount))
		{
			return false;
		}

		if (bLeftIsEventCurve != bRightIsEventCurve ||
			bLeftHasAnyData != bRightHasAnyData ||
			bLeftIsConstant != bRightIsConstant ||
			bLeftHasDefaultValue != bRightHasDefaultValue ||
			FMath::RoundToInt32(LeftKeyCount) != FMath::RoundToInt32(RightKeyCount))
		{
			return false;
		}

		if (bLeftHasDefaultValue)
		{
			double LeftDefaultValue = 0.0;
			double RightDefaultValue = 0.0;
			if (!LeftDefaults->TryGetNumberField(TEXT("default_value"), LeftDefaultValue) ||
				!RightDefaults->TryGetNumberField(TEXT("default_value"), RightDefaultValue) ||
				!FMath::IsNearlyEqual(LeftDefaultValue, RightDefaultValue, KINDA_SMALL_NUMBER))
			{
				return false;
			}
		}

		FString LeftPreInfinityExtrap;
		FString RightPreInfinityExtrap;
		FString LeftPostInfinityExtrap;
		FString RightPostInfinityExtrap;
		if (!LeftDefaults->TryGetStringField(TEXT("pre_infinity_extrap"), LeftPreInfinityExtrap) ||
			!RightDefaults->TryGetStringField(TEXT("pre_infinity_extrap"), RightPreInfinityExtrap) ||
			!LeftDefaults->TryGetStringField(TEXT("post_infinity_extrap"), LeftPostInfinityExtrap) ||
			!RightDefaults->TryGetStringField(TEXT("post_infinity_extrap"), RightPostInfinityExtrap))
		{
			return false;
		}

		if (!LeftPreInfinityExtrap.Equals(RightPreInfinityExtrap, ESearchCase::CaseSensitive) ||
			!LeftPostInfinityExtrap.Equals(RightPostInfinityExtrap, ESearchCase::CaseSensitive))
		{
			return false;
		}

		return DoRangeFieldsMatch(LeftDefaults, RightDefaults, TEXT("time_range")) &&
			DoRangeFieldsMatch(LeftDefaults, RightDefaults, TEXT("value_range"));
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		const FCurveFloatStructureRouteSpec* KeysRouteSpec = FindStructureRouteSpec(TEXT("/keys"));
		if (KeysRouteSpec == nullptr)
		{
			return false;
		}

		TArray<FUnrealAssistantCurveFloatKeySpec> LeftKeys;
		TArray<FUnrealAssistantCurveFloatKeySpec> RightKeys;
		if (!TryReadKeySpecsFromSnapshotValue(GetCurrentStructureValue(LeftSnapshot, *KeysRouteSpec), LeftKeys) ||
			!TryReadKeySpecsFromSnapshotValue(GetCurrentStructureValue(RightSnapshot, *KeysRouteSpec), RightKeys))
		{
			return false;
		}

		return AreKeySpecsEquivalent(LeftKeys, RightKeys);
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

		static const TCHAR* TopLevelFields[] = {
			TEXT("asset_path"),
			TEXT("asset_type"),
			TEXT("package_path"),
			TEXT("asset_name")
		};
		for (const TCHAR* FieldName : TopLevelFields)
		{
			FString LeftValue;
			FString RightValue;
			if (!ComparableLeft->TryGetStringField(FieldName, LeftValue) ||
				!ComparableRight->TryGetStringField(FieldName, RightValue) ||
				!LeftValue.Equals(RightValue, ESearchCase::CaseSensitive))
			{
				return false;
			}
		}

		const TSharedPtr<FJsonObject>* LeftMetadata = nullptr;
		const TSharedPtr<FJsonObject>* RightMetadata = nullptr;
		if (!ComparableLeft->TryGetObjectField(TEXT("metadata"), LeftMetadata) ||
			!ComparableRight->TryGetObjectField(TEXT("metadata"), RightMetadata) ||
			LeftMetadata == nullptr ||
			RightMetadata == nullptr ||
			!UnrealAssistant::Patching::AreJsonValuesEqual(
				MakeShared<FJsonValueObject>(*LeftMetadata),
				MakeShared<FJsonValueObject>(*RightMetadata)))
		{
			return false;
		}

		return DoSummaryFieldsMatch(ComparableLeft, ComparableRight) &&
			DoStructureRouteValuesMatch(ComparableLeft, ComparableRight);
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

	void BuildStructureDiffFromSteps(
		const TArray<FUnrealAssistantCurveFloatStructureStep>& StructureSteps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		OutChanges.Reserve(StructureSteps.Num());
		for (const FUnrealAssistantCurveFloatStructureStep& Step : StructureSteps)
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

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantCurveFloatStructureStep>& OutSteps,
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
					FString::Printf(TEXT("CurveFloat structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveFloatStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("CurveFloat exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveFloatStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FCurveFloatStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("CurveFloat structure routes currently support only exact /keys."),
					AssetData.PackageName.ToString(),
					Operation.Path,
					CurveFloatStructurePatchHint));
				return false;
			}

			FUnrealAssistantCurveFloatStructureStep& Step = OutSteps.AddDefaulted_GetRef();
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
					CurveFloatStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeKeysJsonValue(Step.Keys);

			TArray<FUnrealAssistantCurveFloatKeySpec> CurrentKeys;
			if (TryReadKeySpecsFromSnapshotValue(Step.OldValue, CurrentKeys) &&
				AreKeySpecsEquivalent(CurrentKeys, Step.Keys))
			{
				OutWarnings.Add(TEXT("Patch '/keys' does not change the current CurveFloat key block and was skipped."));
				OutSteps.Pop();
				continue;
			}
		}

		return true;
	}

	bool TryGenerateStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantCurveFloatStructureStep>& StructureSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("CurveFloat preview snapshot is invalid.");
			return false;
		}

		FDesiredCurveFloatState DesiredState;
		if (!TryExtractDesiredState(OutPreviewSnapshot, DesiredState, OutReason))
		{
			return false;
		}

		const FCurveFloatStructureRouteSpec* KeysRouteSpec = FindStructureRouteSpec(TEXT("/keys"));
		if (KeysRouteSpec == nullptr)
		{
			OutReason = TEXT("CurveFloat structure route metadata is incomplete.");
			return false;
		}

		TArray<FUnrealAssistantCurveFloatKeySpec> FinalKeys;
		if (!TryReadKeySpecsFromSnapshotValue(GetCurrentStructureValue(BeforeSnapshot, *KeysRouteSpec), FinalKeys))
		{
			OutReason = TEXT("CurveFloat preview snapshot is missing a valid keys array.");
			return false;
		}

		for (const FUnrealAssistantCurveFloatStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("CurveFloat structure step is missing route metadata.");
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case ECurveFloatStructureKind::Keys:
				FinalKeys = Step.Keys;
				break;
			default:
				OutReason = TEXT("Unsupported CurveFloat structure route kind.");
				return false;
			}
		}

		OutPreviewSnapshot->SetField(TEXT("keys"), MakeKeysJsonValue(FinalKeys));

		const FRichCurve PreviewCurve = BuildCurveFromState(FinalKeys, DesiredState);
		return ApplyCurveSummaryToPreviewSnapshot(OutPreviewSnapshot, PreviewCurve, DesiredState, OutReason);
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
					TEXT("Use one of the active CurveFloat defaults-layer routes, or send exact /keys separately.")));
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

	bool TryApplyKeySpecs(UCurveFloat* CurveFloat, const TArray<FUnrealAssistantCurveFloatKeySpec>& Keys, FString& OutReason)
	{
		if (CurveFloat == nullptr)
		{
			OutReason = TEXT("CurveFloat is null.");
			return false;
		}

		CurveFloat->Modify();

		TArray<FRichCurveKey> RichKeys;
		RichKeys.Reserve(Keys.Num());
		for (const FUnrealAssistantCurveFloatKeySpec& Key : Keys)
		{
			FRichCurveKey& RichKey = RichKeys.AddDefaulted_GetRef();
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

		CurveFloat->FloatCurve.SetKeys(RichKeys);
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

		if (!DoComparableSnapshotsMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live CurveFloat result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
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

		TArray<FUnrealAssistantCurveFloatStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGenerateStructurePreviewSnapshot(OutResult.BeforeSnapshot, StructureSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview"), CurveFloatStructurePatchHint));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSteps(StructureSteps, DiffChanges);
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
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective CurveFloat structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		for (const FUnrealAssistantCurveFloatStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), TEXT("CurveFloat structure step is missing route metadata."), AssetData.PackageName.ToString(), TEXT("apply"), CurveFloatStructurePatchHint));
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case ECurveFloatStructureKind::Keys:
			{
				FString ApplyReason;
				if (!TryApplyKeySpecs(CurveFloat, Step.Keys, ApplyReason))
				{
					Transaction.Cancel();
					OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("/keys"), CurveFloatStructurePatchHint));
					return false;
				}
				break;
			}

			default:
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), TEXT("Unsupported CurveFloat structure route kind."), AssetData.PackageName.ToString(), TEXT("apply"), CurveFloatStructurePatchHint));
				return false;
			}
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

		if (!DoComparableSnapshotsMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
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
			TEXT("CurveFloat Layer 2 exact /keys requests must currently be sent separately from CurveFloat Layer 1 routes under /defaults."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			CurveFloatStructurePatchHint));
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, CurveFloat, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, CurveFloat, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
