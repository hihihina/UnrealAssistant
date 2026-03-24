#include "Animation/UnrealAssistantAnimSequenceWriter.h"

#include "Animation/AnimSequence.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* AnimSequencePatchHint = TEXT("Use export_asset_json first and patch supported AnimSequence defaults, additive, or root_motion routes.");

	enum class EAnimSequenceFieldKind : uint8
	{
		RateScale,
		Interpolation,
		RetargetSource,
		AdditiveType,
		AdditiveRefPoseType,
		AdditiveRefFrameIndex,
		AdditiveRefPoseSequence,
		EnableRootMotion,
		RootMotionRootLock,
		ForceRootLock,
		UseNormalizedRootMotionScale
	};

	struct FAnimSequenceRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectName;
		const TCHAR* ValueField;
		EAnimSequenceFieldKind FieldKind;
	};

	struct FUnrealAssistantAnimSequencePatchStep
	{
		const FAnimSequenceRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredAnimSequenceState
	{
		double RateScale = 1.0;
		EAnimInterpolationType Interpolation = EAnimInterpolationType::Linear;
		FString RetargetSource;
		EAdditiveAnimationType AdditiveAnimType = AAT_None;
		EAdditiveBasePoseType RefPoseType = ABPT_None;
		int32 RefFrameIndex = 0;
		FString RefPoseSequenceReference;
		bool bEnableRootMotion = false;
		ERootMotionRootLock::Type RootMotionRootLock = ERootMotionRootLock::RefPose;
		bool bForceRootLock = false;
		bool bUseNormalizedRootMotionScale = true;
	};

	const FAnimSequenceRouteSpec AnimSequenceRouteSpecs[] = {
		{ TEXT("/defaults/rate_scale"), TEXT("defaults"), TEXT("rate_scale"), EAnimSequenceFieldKind::RateScale },
		{ TEXT("/defaults/interpolation"), TEXT("defaults"), TEXT("interpolation"), EAnimSequenceFieldKind::Interpolation },
		{ TEXT("/defaults/retarget_source"), TEXT("defaults"), TEXT("retarget_source"), EAnimSequenceFieldKind::RetargetSource },
		{ TEXT("/additive/type"), TEXT("additive"), TEXT("type"), EAnimSequenceFieldKind::AdditiveType },
		{ TEXT("/additive/ref_pose_type"), TEXT("additive"), TEXT("ref_pose_type"), EAnimSequenceFieldKind::AdditiveRefPoseType },
		{ TEXT("/additive/ref_frame_index"), TEXT("additive"), TEXT("ref_frame_index"), EAnimSequenceFieldKind::AdditiveRefFrameIndex },
		{ TEXT("/additive/ref_pose_sequence"), TEXT("additive"), TEXT("ref_pose_sequence"), EAnimSequenceFieldKind::AdditiveRefPoseSequence },
		{ TEXT("/root_motion/enable_root_motion"), TEXT("root_motion"), TEXT("enable_root_motion"), EAnimSequenceFieldKind::EnableRootMotion },
		{ TEXT("/root_motion/root_motion_root_lock"), TEXT("root_motion"), TEXT("root_motion_root_lock"), EAnimSequenceFieldKind::RootMotionRootLock },
		{ TEXT("/root_motion/force_root_lock"), TEXT("root_motion"), TEXT("force_root_lock"), EAnimSequenceFieldKind::ForceRootLock },
		{ TEXT("/root_motion/use_normalized_root_motion_scale"), TEXT("root_motion"), TEXT("use_normalized_root_motion_scale"), EAnimSequenceFieldKind::UseNormalizedRootMotionScale }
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

	const FAnimSequenceRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FAnimSequenceRouteSpec& Spec : AnimSequenceRouteSpecs)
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
		const FString& Hint = AnimSequencePatchHint)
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
		const FAnimSequenceRouteSpec& Spec,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		return TryGetObjectField(Snapshot, Spec.ObjectName, OutObject);
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FAnimSequenceRouteSpec& Spec)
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

	bool TryParseInterpolationType(const FString& InputName, EAnimInterpolationType& OutValue, FString& OutCanonicalName)
	{
		const FString TrimmedInput = InputName.TrimStartAndEnd();
		OutCanonicalName.Reset();

		if (TrimmedInput.Equals(TEXT("Linear"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("EAnimInterpolationType::Linear"), ESearchCase::IgnoreCase))
		{
			OutValue = EAnimInterpolationType::Linear;
			OutCanonicalName = TEXT("Linear");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("Step"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("EAnimInterpolationType::Step"), ESearchCase::IgnoreCase))
		{
			OutValue = EAnimInterpolationType::Step;
			OutCanonicalName = TEXT("Step");
			return true;
		}

		return false;
	}

	bool TryParseAdditiveAnimationType(const FString& InputName, EAdditiveAnimationType& OutValue, FString& OutCanonicalName)
	{
		const FString TrimmedInput = InputName.TrimStartAndEnd();
		OutCanonicalName.Reset();

		if (TrimmedInput.Equals(TEXT("AAT_None"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("No additive"), ESearchCase::IgnoreCase))
		{
			OutValue = AAT_None;
			OutCanonicalName = TEXT("AAT_None");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("AAT_LocalSpaceBase"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("Local Space"), ESearchCase::IgnoreCase))
		{
			OutValue = AAT_LocalSpaceBase;
			OutCanonicalName = TEXT("AAT_LocalSpaceBase");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("AAT_RotationOffsetMeshSpace"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("Mesh Space"), ESearchCase::IgnoreCase))
		{
			OutValue = AAT_RotationOffsetMeshSpace;
			OutCanonicalName = TEXT("AAT_RotationOffsetMeshSpace");
			return true;
		}

		return false;
	}

	bool TryParseAdditiveBasePoseType(const FString& InputName, EAdditiveBasePoseType& OutValue, FString& OutCanonicalName)
	{
		const FString TrimmedInput = InputName.TrimStartAndEnd();
		OutCanonicalName.Reset();

		if (TrimmedInput.Equals(TEXT("ABPT_None"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			OutValue = ABPT_None;
			OutCanonicalName = TEXT("ABPT_None");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("ABPT_RefPose"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("Skeleton Reference Pose"), ESearchCase::IgnoreCase))
		{
			OutValue = ABPT_RefPose;
			OutCanonicalName = TEXT("ABPT_RefPose");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("ABPT_AnimScaled"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("Selected animation scaled"), ESearchCase::IgnoreCase))
		{
			OutValue = ABPT_AnimScaled;
			OutCanonicalName = TEXT("ABPT_AnimScaled");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("ABPT_AnimFrame"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("Selected animation frame"), ESearchCase::IgnoreCase))
		{
			OutValue = ABPT_AnimFrame;
			OutCanonicalName = TEXT("ABPT_AnimFrame");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("ABPT_LocalAnimFrame"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("Frame from this animation"), ESearchCase::IgnoreCase))
		{
			OutValue = ABPT_LocalAnimFrame;
			OutCanonicalName = TEXT("ABPT_LocalAnimFrame");
			return true;
		}

		return false;
	}

	bool TryParseRootMotionRootLock(const FString& InputName, ERootMotionRootLock::Type& OutValue, FString& OutCanonicalName)
	{
		const FString TrimmedInput = InputName.TrimStartAndEnd();
		OutCanonicalName.Reset();

		if (TrimmedInput.Equals(TEXT("RefPose"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("ERootMotionRootLock::RefPose"), ESearchCase::IgnoreCase))
		{
			OutValue = ERootMotionRootLock::RefPose;
			OutCanonicalName = TEXT("RefPose");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("AnimFirstFrame"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("ERootMotionRootLock::AnimFirstFrame"), ESearchCase::IgnoreCase))
		{
			OutValue = ERootMotionRootLock::AnimFirstFrame;
			OutCanonicalName = TEXT("AnimFirstFrame");
			return true;
		}

		if (TrimmedInput.Equals(TEXT("Zero"), ESearchCase::IgnoreCase) ||
			TrimmedInput.Equals(TEXT("ERootMotionRootLock::Zero"), ESearchCase::IgnoreCase))
		{
			OutValue = ERootMotionRootLock::Zero;
			OutCanonicalName = TEXT("Zero");
			return true;
		}

		return false;
	}

	bool TryResolveAnimSequenceReference(
		const FString& InputPath,
		UAnimSequence*& OutSequence,
		FString& OutStableReference,
		FString& OutReason)
	{
		OutSequence = nullptr;
		OutStableReference.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			return true;
		}

		auto TryNormalizeToObjectPath = [](const FString& InPath, FString& OutPath) -> bool
		{
			if (InPath.IsEmpty())
			{
				return false;
			}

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
				OutReason = FString::Printf(TEXT("AnimSequence reference '%s' is not a valid asset path."), *Candidate);
				return false;
			}

			ResolvedObject = SoftObjectPath.TryLoad();
		}

		if (ResolvedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("AnimSequence reference '%s' could not be loaded."), *Candidate);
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

	bool TryCanonicalizeValue(
		const FAnimSequenceRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EAnimSequenceFieldKind::RateScale:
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
		case EAnimSequenceFieldKind::Interpolation:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected an interpolation enum name string.");
				return false;
			}

			EAnimInterpolationType EnumValue = EAnimInterpolationType::Linear;
			FString CanonicalName;
			if (!TryParseInterpolationType(StringValue, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Unsupported interpolation value '%s'."), *StringValue);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EAnimSequenceFieldKind::RetargetSource:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected a string retarget source name.");
				return false;
			}

			StringValue.TrimStartAndEndInline();
			OutValue = MakeShared<FJsonValueString>(StringValue);
			return true;
		}
		case EAnimSequenceFieldKind::AdditiveType:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected an additive type enum name string.");
				return false;
			}

			EAdditiveAnimationType EnumValue = AAT_None;
			FString CanonicalName;
			if (!TryParseAdditiveAnimationType(StringValue, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Unsupported additive type '%s'."), *StringValue);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EAnimSequenceFieldKind::AdditiveRefPoseType:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected a base pose type enum name string.");
				return false;
			}

			EAdditiveBasePoseType EnumValue = ABPT_None;
			FString CanonicalName;
			if (!TryParseAdditiveBasePoseType(StringValue, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Unsupported additive base pose type '%s'."), *StringValue);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EAnimSequenceFieldKind::AdditiveRefFrameIndex:
		{
			int32 IntegerValue = 0;
			if (!TryReadInteger(InputValue, IntegerValue))
			{
				OutReason = TEXT("Expected a non-negative integer frame index.");
				return false;
			}

			if (IntegerValue < 0)
			{
				OutReason = TEXT("ref_frame_index must be greater than or equal to zero.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(IntegerValue);
			return true;
		}
		case EAnimSequenceFieldKind::AdditiveRefPoseSequence:
		{
			FString ReferencePath;
			if (!TryReadReferenceInput(InputValue, ReferencePath, OutReason))
			{
				return false;
			}

			UAnimSequence* ReferencedSequence = nullptr;
			FString StableReference;
			if (!TryResolveAnimSequenceReference(ReferencePath, ReferencedSequence, StableReference, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(StableReference);
			return true;
		}
		case EAnimSequenceFieldKind::EnableRootMotion:
		case EAnimSequenceFieldKind::ForceRootLock:
		case EAnimSequenceFieldKind::UseNormalizedRootMotionScale:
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
		case EAnimSequenceFieldKind::RootMotionRootLock:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected a root motion root lock enum name string.");
				return false;
			}

			ERootMotionRootLock::Type EnumValue = ERootMotionRootLock::RefPose;
			FString CanonicalName;
			if (!TryParseRootMotionRootLock(StringValue, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Unsupported root motion root lock value '%s'."), *StringValue);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported AnimSequence patch field.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantAnimSequencePatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantAnimSequencePatchStep& Step : Steps)
		{
			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetTargetObject(OutPreviewSnapshot, *Step.RouteSpec, TargetObject))
			{
				OutReason = FString::Printf(TEXT("AnimSequence preview snapshot is missing route '%s'."), Step.RouteSpec->Path);
				return false;
			}

			TargetObject->SetField(Step.RouteSpec->ValueField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredAnimSequenceState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetObjectField(Snapshot, TEXT("defaults"), Defaults))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing defaults.");
			return false;
		}

		if (!Defaults->TryGetNumberField(TEXT("rate_scale"), OutState.RateScale))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing defaults.rate_scale.");
			return false;
		}

		FString InterpolationName;
		if (!Defaults->TryGetStringField(TEXT("interpolation"), InterpolationName) ||
			!TryParseInterpolationType(InterpolationName, OutState.Interpolation, InterpolationName))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing or has an invalid defaults.interpolation.");
			return false;
		}

		if (!Defaults->TryGetStringField(TEXT("retarget_source"), OutState.RetargetSource))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing defaults.retarget_source.");
			return false;
		}

		TSharedPtr<FJsonObject> Additive;
		if (!TryGetObjectField(Snapshot, TEXT("additive"), Additive))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing additive.");
			return false;
		}

		FString AdditiveTypeName;
		if (!Additive->TryGetStringField(TEXT("type"), AdditiveTypeName) ||
			!TryParseAdditiveAnimationType(AdditiveTypeName, OutState.AdditiveAnimType, AdditiveTypeName))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing or has an invalid additive.type.");
			return false;
		}

		FString RefPoseTypeName;
		if (!Additive->TryGetStringField(TEXT("ref_pose_type"), RefPoseTypeName) ||
			!TryParseAdditiveBasePoseType(RefPoseTypeName, OutState.RefPoseType, RefPoseTypeName))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing or has an invalid additive.ref_pose_type.");
			return false;
		}

		double RefFrameIndex = 0.0;
		if (!Additive->TryGetNumberField(TEXT("ref_frame_index"), RefFrameIndex))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing additive.ref_frame_index.");
			return false;
		}

		OutState.RefFrameIndex = static_cast<int32>(RefFrameIndex);
		if (OutState.RefFrameIndex < 0)
		{
			OutReason = TEXT("AnimSequence preview snapshot has an invalid additive.ref_frame_index.");
			return false;
		}

		if (!Additive->TryGetStringField(TEXT("ref_pose_sequence"), OutState.RefPoseSequenceReference))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing additive.ref_pose_sequence.");
			return false;
		}

		TSharedPtr<FJsonObject> RootMotion;
		if (!TryGetObjectField(Snapshot, TEXT("root_motion"), RootMotion))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing root_motion.");
			return false;
		}

		if (!RootMotion->TryGetBoolField(TEXT("enable_root_motion"), OutState.bEnableRootMotion) ||
			!RootMotion->TryGetBoolField(TEXT("force_root_lock"), OutState.bForceRootLock) ||
			!RootMotion->TryGetBoolField(TEXT("use_normalized_root_motion_scale"), OutState.bUseNormalizedRootMotionScale))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing one or more root_motion boolean fields.");
			return false;
		}

		FString RootLockName;
		if (!RootMotion->TryGetStringField(TEXT("root_motion_root_lock"), RootLockName) ||
			!TryParseRootMotionRootLock(RootLockName, OutState.RootMotionRootLock, RootLockName))
		{
			OutReason = TEXT("AnimSequence preview snapshot is missing or has an invalid root_motion.root_motion_root_lock.");
			return false;
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FAnimSequenceRouteSpec& Spec,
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
		for (const FAnimSequenceRouteSpec& Spec : AnimSequenceRouteSpecs)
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
		TArray<FUnrealAssistantAnimSequencePatchStep>& OutSteps,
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
					FString::Printf(TEXT("AnimSequence route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FAnimSequenceRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("AnimSequence route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active AnimSequence /defaults, /additive, or /root_motion routes. notifies, sync_markers, curves, and attribute_tracks remain declaration-only for now.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current AnimSequence value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantAnimSequencePatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UAnimSequence* AnimSequence, const FDesiredAnimSequenceState& DesiredState, FString& OutReason)
	{
		if (AnimSequence == nullptr)
		{
			OutReason = TEXT("AnimSequence is null.");
			return false;
		}

		if (DesiredState.RefFrameIndex < 0)
		{
			OutReason = TEXT("ref_frame_index must be greater than or equal to zero.");
			return false;
		}

		UAnimSequence* RefPoseSequence = nullptr;
		FString RefPoseStableReference;
		if (!TryResolveAnimSequenceReference(DesiredState.RefPoseSequenceReference, RefPoseSequence, RefPoseStableReference, OutReason))
		{
			return false;
		}

		if (DesiredState.AdditiveAnimType != AAT_None &&
			(DesiredState.RefPoseType == ABPT_AnimScaled || DesiredState.RefPoseType == ABPT_AnimFrame) &&
			RefPoseSequence == nullptr)
		{
			OutReason = TEXT("additive.ref_pose_sequence must reference an AnimSequence when ref_pose_type requires an external base pose.");
			return false;
		}

		AnimSequence->Modify();
		AnimSequence->PreEditChange(nullptr);
		AnimSequence->RateScale = static_cast<float>(DesiredState.RateScale);
		AnimSequence->Interpolation = DesiredState.Interpolation;
		AnimSequence->RetargetSource = FName(*DesiredState.RetargetSource);
		AnimSequence->AdditiveAnimType = DesiredState.AdditiveAnimType;
		AnimSequence->RefPoseType = DesiredState.RefPoseType;
		AnimSequence->RefFrameIndex = DesiredState.RefFrameIndex;
		AnimSequence->RefPoseSeq = RefPoseSequence;
		AnimSequence->bEnableRootMotion = DesiredState.bEnableRootMotion;
		AnimSequence->RootMotionRootLock = DesiredState.RootMotionRootLock;
		AnimSequence->bForceRootLock = DesiredState.bForceRootLock;
		AnimSequence->bUseNormalizedRootMotionScale = DesiredState.bUseNormalizedRootMotionScale;
		AnimSequence->PostEditChange();
		AnimSequence->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UAnimSequence* AnimSequence,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, AnimSequence, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantAnimSequencePatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantAnimSequencePatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("AnimSequence assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save AnimSequence assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective AnimSequence changes were planned."));
			return true;
		}

		FDesiredAnimSequenceState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(AnimSequence, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(AnimSequence, TEXT("AnimSequence"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("AnimSequence auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, AnimSequence, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live AnimSequence result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantAnimSequenceWriter::ExecutePatch(
	const FAssetData& AssetData,
	UAnimSequence* AnimSequence,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, AnimSequence, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
