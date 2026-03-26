#include "Animation/UnrealAssistantBlendSpaceWriter.h"

#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* BlendSpacePatchHint = TEXT("Use export_asset_json first and patch supported BlendSpace defaults or axis_settings routes. Send exact /samples separately.");
	constexpr const TCHAR* BlendSpaceStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /samples block. Do not mix this exact Layer 2 structure route with BlendSpace Layer 1 routes, and keep sample coordinates within the current axis bounds.");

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

	enum class EBlendSpaceStructureKind : uint8
	{
		Samples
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

	struct FBlendSpaceStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ContainerField;
		EBlendSpaceStructureKind Kind;
	};

	struct FUnrealAssistantBlendSpacePatchStep
	{
		const FBlendSpaceRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FUnrealAssistantBlendSpaceSampleSpec
	{
		FString Animation;
		UAnimSequence* AnimationSequence = nullptr;
		FVector SampleValue = FVector::ZeroVector;
		double RateScale = 1.0;
	};

	struct FUnrealAssistantBlendSpaceStructureStep
	{
		const FBlendSpaceStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantBlendSpaceSampleSpec> Samples;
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

	const FBlendSpaceStructureRouteSpec BlendSpaceStructureRouteSpecs[] = {
		{ TEXT("/samples"), TEXT("samples"), EBlendSpaceStructureKind::Samples }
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

	const FBlendSpaceStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FBlendSpaceStructureRouteSpec& Spec : BlendSpaceStructureRouteSpecs)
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

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FBlendSpaceStructureRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Snapshot->Values.Find(Spec.ContainerField))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> MakeSampleJsonValue(const FUnrealAssistantBlendSpaceSampleSpec& Sample)
	{
		TSharedPtr<FJsonObject> SampleObject = MakeShared<FJsonObject>();
		SampleObject->SetStringField(TEXT("animation"), Sample.Animation);

		TSharedPtr<FJsonObject> SampleValueObject = MakeShared<FJsonObject>();
		SampleValueObject->SetNumberField(TEXT("x"), Sample.SampleValue.X);
		SampleValueObject->SetNumberField(TEXT("y"), Sample.SampleValue.Y);
		SampleValueObject->SetNumberField(TEXT("z"), Sample.SampleValue.Z);
		SampleObject->SetObjectField(TEXT("sample_value"), SampleValueObject);
		SampleObject->SetNumberField(TEXT("rate_scale"), Sample.RateScale);
		return MakeShared<FJsonValueObject>(SampleObject);
	}

	TSharedPtr<FJsonValue> MakeSamplesJsonValue(const TArray<FUnrealAssistantBlendSpaceSampleSpec>& Samples)
	{
		TArray<TSharedPtr<FJsonValue>> SampleValues;
		SampleValues.Reserve(Samples.Num());
		for (const FUnrealAssistantBlendSpaceSampleSpec& Sample : Samples)
		{
			SampleValues.Add(MakeSampleJsonValue(Sample));
		}

		return MakeShared<FJsonValueArray>(SampleValues);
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

	bool TryLoadAnimationSequenceReference(
		const FString& InputReference,
		UAnimSequence*& OutSequence,
		FString& OutStableReference,
		FString& OutReason)
	{
		OutSequence = nullptr;
		OutStableReference.Reset();

		FString Candidate = InputReference;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			OutReason = TEXT("BlendSpace exact /samples requires each entry to provide a non-empty animation reference.");
			return false;
		}

		auto TryNormalizeToObjectPath = [](const FString& InPath, FString& OutPath) -> bool
		{
			if (InPath.Contains(TEXT(".")))
			{
				OutPath = InPath;
				return true;
			}

			if (FPackageName::IsValidLongPackageName(InPath))
			{
				const FString AssetName = FPackageName::GetLongPackageAssetName(InPath);
				if (!AssetName.IsEmpty())
				{
					OutPath = FString::Printf(TEXT("%s.%s"), *InPath, *AssetName);
					return true;
				}
			}

			return false;
		};

		FString ObjectPath = Candidate;
		TryNormalizeToObjectPath(Candidate, ObjectPath);

		UObject* ResolvedObject = FindObject<UObject>(nullptr, *ObjectPath);
		if (ResolvedObject == nullptr)
		{
			FString LoadPath = ObjectPath;
			if (!TryNormalizeToObjectPath(Candidate, LoadPath))
			{
				LoadPath = Candidate;
			}

			const FSoftObjectPath SoftObjectPath(LoadPath);
			if (!SoftObjectPath.IsValid())
			{
				OutReason = FString::Printf(TEXT("BlendSpace animation reference '%s' is not a valid asset path."), *Candidate);
				return false;
			}

			ResolvedObject = SoftObjectPath.TryLoad();
		}

		if (ResolvedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("BlendSpace animation reference '%s' could not be loaded."), *Candidate);
			return false;
		}

		OutSequence = Cast<UAnimSequence>(ResolvedObject);
		if (OutSequence == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced asset '%s' is not an AnimSequence."), *ResolvedObject->GetPathName());
			return false;
		}

		OutStableReference = OutSequence->GetOutermost()->GetName();
		return true;
	}

	bool TryReadSampleVector(
		const TSharedPtr<FJsonObject>& VectorObject,
		FVector& OutVector,
		FString& OutReason,
		const FString& SampleLabel)
	{
		if (!VectorObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry '%s' must provide an object 'sample_value'."), *SampleLabel);
			return false;
		}

		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		if (!VectorObject->TryGetNumberField(TEXT("x"), X) ||
			!VectorObject->TryGetNumberField(TEXT("y"), Y) ||
			!VectorObject->TryGetNumberField(TEXT("z"), Z) ||
			!FMath::IsFinite(X) ||
			!FMath::IsFinite(Y) ||
			!FMath::IsFinite(Z))
		{
			OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry '%s' must provide finite numeric sample_value.x/y/z fields."), *SampleLabel);
			return false;
		}

		OutVector = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
		return true;
	}

	bool TryValidateSampleBounds(
		const UBlendSpace* BlendSpace,
		const FVector& SampleValue,
		const FString& AnimationReference,
		FString& OutReason)
	{
		if (BlendSpace == nullptr)
		{
			OutReason = TEXT("BlendSpace is null.");
			return false;
		}

		const FBlendParameter& AxisX = BlendSpace->GetBlendParameter(0);
		const FBlendParameter& AxisY = BlendSpace->GetBlendParameter(1);
		const double Tolerance = static_cast<double>(KINDA_SMALL_NUMBER);

		if (!FMath::IsNearlyZero(SampleValue.Z, KINDA_SMALL_NUMBER))
		{
			OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry '%s' must keep sample_value.z at 0 for BlendSpace assets."), *AnimationReference);
			return false;
		}

		if (static_cast<double>(SampleValue.X) < static_cast<double>(AxisX.Min) - Tolerance ||
			static_cast<double>(SampleValue.X) > static_cast<double>(AxisX.Max) + Tolerance)
		{
			OutReason = FString::Printf(
				TEXT("BlendSpace exact /samples entry '%s' has sample_value.x %.6f outside axis_x bounds [%.6f, %.6f]. Send axis changes under Layer 1 first."),
				*AnimationReference,
				static_cast<double>(SampleValue.X),
				static_cast<double>(AxisX.Min),
				static_cast<double>(AxisX.Max));
			return false;
		}

		if (static_cast<double>(SampleValue.Y) < static_cast<double>(AxisY.Min) - Tolerance ||
			static_cast<double>(SampleValue.Y) > static_cast<double>(AxisY.Max) + Tolerance)
		{
			OutReason = FString::Printf(
				TEXT("BlendSpace exact /samples entry '%s' has sample_value.y %.6f outside axis_y bounds [%.6f, %.6f]. Send axis changes under Layer 1 first."),
				*AnimationReference,
				static_cast<double>(SampleValue.Y),
				static_cast<double>(AxisY.Min),
				static_cast<double>(AxisY.Max));
			return false;
		}

		return true;
	}

	bool TryBuildSampleSpecsFromValue(
		UBlendSpace* BlendSpace,
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FUnrealAssistantBlendSpaceSampleSpec>& OutSamples,
		FString& OutReason)
	{
		OutSamples.Reset();
		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("BlendSpace exact /samples expects an array value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& SampleEntries = InputValue->AsArray();
		OutSamples.Reserve(SampleEntries.Num());

		for (int32 EntryIndex = 0; EntryIndex < SampleEntries.Num(); ++EntryIndex)
		{
			const TSharedPtr<FJsonValue>& EntryValue = SampleEntries[EntryIndex];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("BlendSpace exact /samples requires each array entry to be an object. Entry %d is invalid."), EntryIndex);
				return false;
			}

			const TSharedPtr<FJsonObject> SampleObject = EntryValue->AsObject();
			if (!SampleObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry %d is invalid."), EntryIndex);
				return false;
			}

			const TSharedPtr<FJsonValue>* AnimationValue = SampleObject->Values.Find(TEXT("animation"));
			FString AnimationReference;
			if (AnimationValue == nullptr || !TryReadString(*AnimationValue, AnimationReference))
			{
				OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry %d must provide a string 'animation'."), EntryIndex);
				return false;
			}

			FUnrealAssistantBlendSpaceSampleSpec& SampleSpec = OutSamples.AddDefaulted_GetRef();
			if (!TryLoadAnimationSequenceReference(AnimationReference, SampleSpec.AnimationSequence, SampleSpec.Animation, OutReason))
			{
				return false;
			}

#if WITH_EDITOR
			if (BlendSpace != nullptr && !BlendSpace->ValidateAnimationSequence(SampleSpec.AnimationSequence))
			{
				OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry '%s' is not compatible with the target BlendSpace."), *SampleSpec.Animation);
				return false;
			}
#endif

			const TSharedPtr<FJsonObject>* SampleValueObject = nullptr;
			if (!SampleObject->TryGetObjectField(TEXT("sample_value"), SampleValueObject) || SampleValueObject == nullptr)
			{
				OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry '%s' must provide an object 'sample_value'."), *SampleSpec.Animation);
				return false;
			}

			if (!TryReadSampleVector(*SampleValueObject, SampleSpec.SampleValue, OutReason, SampleSpec.Animation))
			{
				return false;
			}

			if (!TryValidateSampleBounds(BlendSpace, SampleSpec.SampleValue, SampleSpec.Animation, OutReason))
			{
				return false;
			}

			const TSharedPtr<FJsonValue>* RateScaleValue = SampleObject->Values.Find(TEXT("rate_scale"));
			if (RateScaleValue == nullptr || !TryReadNumber(*RateScaleValue, SampleSpec.RateScale))
			{
				OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry '%s' must provide a finite numeric 'rate_scale'."), *SampleSpec.Animation);
				return false;
			}

			if (SampleSpec.RateScale < 0.01 || SampleSpec.RateScale > 64.0)
			{
				OutReason = FString::Printf(TEXT("BlendSpace exact /samples entry '%s' must keep rate_scale within [0.01, 64.0]."), *SampleSpec.Animation);
				return false;
			}

			for (int32 ExistingIndex = 0; ExistingIndex + 1 < OutSamples.Num(); ++ExistingIndex)
			{
				if (OutSamples[ExistingIndex].SampleValue.Equals(SampleSpec.SampleValue, KINDA_SMALL_NUMBER))
				{
					OutReason = FString::Printf(
						TEXT("BlendSpace exact /samples cannot place '%s' and '%s' at the same sample_value. Duplicate sample coordinates are not canonical."),
						*OutSamples[ExistingIndex].Animation,
						*SampleSpec.Animation);
					return false;
				}
			}
		}

		return true;
	}

	bool TryReadSampleSpecsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FUnrealAssistantBlendSpaceSampleSpec>& OutSamples)
	{
		OutSamples.Reset();
		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& SampleEntries = InputValue->AsArray();
		OutSamples.Reserve(SampleEntries.Num());
		for (const TSharedPtr<FJsonValue>& EntryValue : SampleEntries)
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				return false;
			}

			const TSharedPtr<FJsonObject> SampleObject = EntryValue->AsObject();
			const TSharedPtr<FJsonValue>* AnimationValue = SampleObject.IsValid() ? SampleObject->Values.Find(TEXT("animation")) : nullptr;
			const TSharedPtr<FJsonObject>* SampleValueObject = nullptr;
			const TSharedPtr<FJsonValue>* RateScaleValue = SampleObject.IsValid() ? SampleObject->Values.Find(TEXT("rate_scale")) : nullptr;
			if (!SampleObject.IsValid() ||
				AnimationValue == nullptr ||
				RateScaleValue == nullptr ||
				!SampleObject->TryGetObjectField(TEXT("sample_value"), SampleValueObject) ||
				SampleValueObject == nullptr)
			{
				return false;
			}

			FUnrealAssistantBlendSpaceSampleSpec& Sample = OutSamples.AddDefaulted_GetRef();
			FString ParseReason;
			if (!TryReadString(*AnimationValue, Sample.Animation) ||
				!TryReadSampleVector(*SampleValueObject, Sample.SampleValue, ParseReason, Sample.Animation) ||
				!TryReadNumber(*RateScaleValue, Sample.RateScale))
			{
				return false;
			}
		}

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

	TArray<FBlendSample>* GetMutableSampleData(UBlendSpace* BlendSpace, FString& OutReason)
	{
		if (BlendSpace == nullptr)
		{
			OutReason = TEXT("BlendSpace is null.");
			return nullptr;
		}

		FArrayProperty* SampleDataProperty = FindFProperty<FArrayProperty>(UBlendSpace::StaticClass(), TEXT("SampleData"));
		if (SampleDataProperty == nullptr)
		{
			OutReason = TEXT("BlendSpace SampleData reflection data is unavailable.");
			return nullptr;
		}

		return SampleDataProperty->ContainerPtrToValuePtr<TArray<FBlendSample>>(BlendSpace);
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

	bool TryGenerateStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantBlendSpaceStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("BlendSpace preview snapshot is invalid.");
			return false;
		}

		for (const FUnrealAssistantBlendSpaceStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("BlendSpace preview snapshot is missing route metadata.");
				return false;
			}

			OutPreviewSnapshot->SetField(Step.RouteSpec->ContainerField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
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

	void AddStructureStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FBlendSpaceStructureRouteSpec& Spec,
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

	bool AreBlendSpaceSamplesEquivalent(
		const TArray<FUnrealAssistantBlendSpaceSampleSpec>& LeftSamples,
		const TArray<FUnrealAssistantBlendSpaceSampleSpec>& RightSamples)
	{
		if (LeftSamples.Num() != RightSamples.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftSamples.Num(); ++Index)
		{
			const FUnrealAssistantBlendSpaceSampleSpec& Left = LeftSamples[Index];
			const FUnrealAssistantBlendSpaceSampleSpec& Right = RightSamples[Index];
			if (!Left.Animation.Equals(Right.Animation, ESearchCase::CaseSensitive) ||
				!Left.SampleValue.Equals(Right.SampleValue, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(Left.RateScale, Right.RateScale, KINDA_SMALL_NUMBER))
			{
				return false;
			}
		}

		return true;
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

	bool DoStructureRouteValuesMatch(const TSharedPtr<FJsonObject>& LeftSnapshot, const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FBlendSpaceStructureRouteSpec& Spec : BlendSpaceStructureRouteSpecs)
		{
			if (Spec.Kind == EBlendSpaceStructureKind::Samples)
			{
				TArray<FUnrealAssistantBlendSpaceSampleSpec> LeftSamples;
				TArray<FUnrealAssistantBlendSpaceSampleSpec> RightSamples;
				if (!TryReadSampleSpecsFromSnapshotValue(GetCurrentStructureValue(LeftSnapshot, Spec), LeftSamples) ||
					!TryReadSampleSpecsFromSnapshotValue(GetCurrentStructureValue(RightSnapshot, Spec), RightSamples))
				{
					return false;
				}

				if (!AreBlendSpaceSamplesEquivalent(LeftSamples, RightSamples))
				{
					return false;
				}

				continue;
			}

			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentStructureValue(LeftSnapshot, Spec),
				GetCurrentStructureValue(RightSnapshot, Spec)))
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
					TEXT("Use one of the active BlendSpace /defaults or /axis_settings routes, or send exact /samples separately.")));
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

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		UBlendSpace* BlendSpace,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBlendSpaceStructureStep>& OutSteps,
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
					FString::Printf(TEXT("BlendSpace structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlendSpaceStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("BlendSpace exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlendSpaceStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FBlendSpaceStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("BlendSpace structure routes currently support only exact /samples."),
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlendSpaceStructurePatchHint));
				return false;
			}

			FUnrealAssistantBlendSpaceStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryBuildSampleSpecsFromValue(BlendSpace, Operation.Value, Step.Samples, ParseReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ParseReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlendSpaceStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeSamplesJsonValue(Step.Samples);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(TEXT("Patch '/samples' does not change the current BlendSpace sample block and was skipped."));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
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

	bool TryApplyStructureSteps(UBlendSpace* BlendSpace, const TArray<FUnrealAssistantBlendSpaceStructureStep>& Steps, FString& OutReason)
	{
		if (BlendSpace == nullptr)
		{
			OutReason = TEXT("BlendSpace is null.");
			return false;
		}

		BlendSpace->Modify();
		BlendSpace->PreEditChange(nullptr);

		TArray<FBlendSample>* MutableSamples = GetMutableSampleData(BlendSpace, OutReason);
		if (MutableSamples == nullptr)
		{
			return false;
		}

		for (const FUnrealAssistantBlendSpaceStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind != EBlendSpaceStructureKind::Samples)
			{
				OutReason = TEXT("Unsupported BlendSpace structure route kind.");
				return false;
			}

			while (BlendSpace->GetBlendSamples().Num() > 0)
			{
				const int32 LastIndex = BlendSpace->GetBlendSamples().Num() - 1;
				if (!BlendSpace->DeleteSample(LastIndex))
				{
					OutReason = FString::Printf(TEXT("BlendSpace exact /samples failed to remove existing sample %d."), LastIndex);
					return false;
				}
			}

			for (const FUnrealAssistantBlendSpaceSampleSpec& Sample : Step.Samples)
			{
				const int32 NewSampleIndex = BlendSpace->AddSample(Sample.AnimationSequence, Sample.SampleValue);
				if (NewSampleIndex == INDEX_NONE || !MutableSamples->IsValidIndex(NewSampleIndex))
				{
					OutReason = FString::Printf(
						TEXT("BlendSpace exact /samples could not add sample '%s' at [%.6f, %.6f, %.6f]. Check animation compatibility, axis bounds, and duplicate sample coordinates."),
						*Sample.Animation,
						static_cast<double>(Sample.SampleValue.X),
						static_cast<double>(Sample.SampleValue.Y),
						static_cast<double>(Sample.SampleValue.Z));
					return false;
				}

				(*MutableSamples)[NewSampleIndex].RateScale = static_cast<float>(Sample.RateScale);
			}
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

	bool ExecuteStructurePatchInternal(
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

		TArray<FUnrealAssistantBlendSpaceStructureStep> PatchSteps;
		if (!BuildStructurePatchPlan(AssetData, BlendSpace, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantBlendSpaceStructureStep& Step : PatchSteps)
		{
			AddStructureStepIfChanged(DiffChanges, *Step.RouteSpec, Step.OldValue, Step.NewValue);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();

		FString PreviewReason;
		if (!TryGenerateStructurePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview"), BlendSpaceStructurePatchHint));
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

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(BlendSpace, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), BlendSpaceStructurePatchHint));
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

		if (!DoStructureRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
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

	bool bHasStructureOperations = false;
	bool bHasNonStructureOperations = false;
	for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
	{
		if (FindStructureRouteSpec(Operation.Path) != nullptr)
		{
			bHasStructureOperations = true;
		}
		else
		{
			bHasNonStructureOperations = true;
		}
	}

	if (bHasStructureOperations && bHasNonStructureOperations)
	{
		OutResult = {};
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("BlendSpace Layer 2 exact /samples requests must currently be sent separately from BlendSpace Layer 1 routes under /defaults and /axis_settings."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			BlendSpaceStructurePatchHint
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, BlendSpace, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, BlendSpace, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
