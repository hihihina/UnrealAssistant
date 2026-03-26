#include "Physics/UnrealAssistantPhysicsAssetWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Physics/UnrealAssistantPhysicsAssetStructureWriter.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* PhysicsAssetPatchHint = TEXT("Use export_asset_json first to inspect writable PhysicsAsset routes under /bodies and /constraints.");

	enum class EPhysicsAssetRouteTargetKind : uint8
	{
		Body,
		Constraint
	};

	enum class EPhysicsAssetFieldKind : uint8
	{
		BodyConsiderForBounds,
		BodyDoubleSidedGeometry,
		BodySimplePhysicalMaterial,
		ConstraintDisableCollision,
		ConstraintLinearXMotion,
		ConstraintLinearYMotion,
		ConstraintLinearZMotion,
		ConstraintAngularSwing1Motion,
		ConstraintAngularSwing2Motion,
		ConstraintAngularTwistMotion
	};

	struct FResolvedPhysicsAssetPath
	{
		FString Path;
		EPhysicsAssetRouteTargetKind TargetKind = EPhysicsAssetRouteTargetKind::Body;
		EPhysicsAssetFieldKind FieldKind = EPhysicsAssetFieldKind::BodyConsiderForBounds;
		FString Selector;
		int32 ArrayIndex = INDEX_NONE;
		FString Name;
		FString SecondaryName;
		FString TertiaryName;
	};

	struct FUnrealAssistantPhysicsAssetPatchStep
	{
		FResolvedPhysicsAssetPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		bool BoolValue = false;
		UPhysicalMaterial* PhysicalMaterialValue = nullptr;
		ELinearConstraintMotion LinearMotionValue = ELinearConstraintMotion::LCM_Locked;
		EAngularConstraintMotion AngularMotionValue = EAngularConstraintMotion::ACM_Locked;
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

	FString DecodeJsonPointerToken(const FString& Token)
	{
		FString Decoded = Token;
		Decoded.ReplaceInline(TEXT("~1"), TEXT("/"), ESearchCase::CaseSensitive);
		Decoded.ReplaceInline(TEXT("~0"), TEXT("~"), ESearchCase::CaseSensitive);
		return Decoded;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = PhysicsAssetPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetArrayObjectAt(
		const TArray<TSharedPtr<FJsonValue>>* Array,
		const int32 Index,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (Array == nullptr || !Array->IsValidIndex(Index))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>& Entry = (*Array)[Index];
		if (!Entry.IsValid() || Entry->Type != EJson::Object)
		{
			return false;
		}

		OutObject = Entry->AsObject();
		return OutObject.IsValid();
	}

	bool TryGetBodiesArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Snapshot.IsValid() && Snapshot->TryGetArrayField(TEXT("bodies"), OutArray) && OutArray != nullptr;
	}

	bool TryGetConstraintsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Snapshot.IsValid() && Snapshot->TryGetArrayField(TEXT("constraints"), OutArray) && OutArray != nullptr;
	}

	bool TryGetStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		return Object.IsValid() && Object->TryGetStringField(FieldName, OutValue);
	}

	bool TryResolveBodyTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Selector,
		FResolvedPhysicsAssetPath& OutTarget,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Bodies = nullptr;
		if (!TryGetBodiesArray(Snapshot, Bodies))
		{
			OutReason = TEXT("Preview snapshot is missing the bodies array.");
			return false;
		}

		int32 ResolvedIndex = INDEX_NONE;
		if (LexTryParseString(ResolvedIndex, *Selector))
		{
			TSharedPtr<FJsonObject> BodyObject;
			if (!TryGetArrayObjectAt(Bodies, ResolvedIndex, BodyObject))
			{
				OutReason = FString::Printf(TEXT("Body index '%s' is out of range."), *Selector);
				return false;
			}

			if (!TryGetStringField(BodyObject, TEXT("name"), OutTarget.Name) || OutTarget.Name.IsEmpty())
			{
				OutReason = FString::Printf(TEXT("Body entry at index %d is missing a stable name."), ResolvedIndex);
				return false;
			}

			OutTarget.ArrayIndex = ResolvedIndex;
			return true;
		}

		int32 MatchIndex = INDEX_NONE;
		for (int32 Index = 0; Index < Bodies->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> BodyObject;
			if (!TryGetArrayObjectAt(Bodies, Index, BodyObject))
			{
				continue;
			}

			FString BodyName;
			if (!TryGetStringField(BodyObject, TEXT("name"), BodyName) || !BodyName.Equals(Selector, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Body selector '%s' is ambiguous. Use an array index instead."), *Selector);
				return false;
			}

			MatchIndex = Index;
			OutTarget.Name = BodyName;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Body '%s' was not found in the preview snapshot."), *Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		return true;
	}

	bool TryGetConstraintIdentity(
		const TSharedPtr<FJsonObject>& ConstraintObject,
		FString& OutName,
		FString& OutChildBone,
		FString& OutParentBone)
	{
		OutName.Reset();
		OutChildBone.Reset();
		OutParentBone.Reset();

		if (!ConstraintObject.IsValid())
		{
			return false;
		}

		ConstraintObject->TryGetStringField(TEXT("name"), OutName);
		ConstraintObject->TryGetStringField(TEXT("child_bone"), OutChildBone);
		ConstraintObject->TryGetStringField(TEXT("parent_bone"), OutParentBone);
		return !OutName.IsEmpty();
	}

	bool TryResolveConstraintTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Selector,
		FResolvedPhysicsAssetPath& OutTarget,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Constraints = nullptr;
		if (!TryGetConstraintsArray(Snapshot, Constraints))
		{
			OutReason = TEXT("Preview snapshot is missing the constraints array.");
			return false;
		}

		int32 ResolvedIndex = INDEX_NONE;
		if (LexTryParseString(ResolvedIndex, *Selector))
		{
			TSharedPtr<FJsonObject> ConstraintObject;
			if (!TryGetArrayObjectAt(Constraints, ResolvedIndex, ConstraintObject))
			{
				OutReason = FString::Printf(TEXT("Constraint index '%s' is out of range."), *Selector);
				return false;
			}

			if (!TryGetConstraintIdentity(ConstraintObject, OutTarget.Name, OutTarget.SecondaryName, OutTarget.TertiaryName))
			{
				OutReason = FString::Printf(TEXT("Constraint entry at index %d is missing a stable identity."), ResolvedIndex);
				return false;
			}

			OutTarget.ArrayIndex = ResolvedIndex;
			return true;
		}

		int32 MatchIndex = INDEX_NONE;
		for (int32 Index = 0; Index < Constraints->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> ConstraintObject;
			if (!TryGetArrayObjectAt(Constraints, Index, ConstraintObject))
			{
				continue;
			}

			FString ConstraintName;
			FString ChildBone;
			FString ParentBone;
			if (!TryGetConstraintIdentity(ConstraintObject, ConstraintName, ChildBone, ParentBone)
				|| !ConstraintName.Equals(Selector, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Constraint selector '%s' is ambiguous. Use an array index instead."), *Selector);
				return false;
			}

			MatchIndex = Index;
			OutTarget.Name = ConstraintName;
			OutTarget.SecondaryName = ChildBone;
			OutTarget.TertiaryName = ParentBone;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Constraint '%s' was not found in the preview snapshot."), *Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		return true;
	}

	bool TryResolveTargetFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& PatchPath,
		FResolvedPhysicsAssetPath& OutTarget,
		FString& OutReason)
	{
		OutTarget = {};
		OutTarget.Path = NormalizePatchPath(PatchPath);

		TArray<FString> RawTokens;
		OutTarget.Path.ParseIntoArray(RawTokens, TEXT("/"), true);

		TArray<FString> Tokens;
		Tokens.Reserve(RawTokens.Num());
		for (const FString& RawToken : RawTokens)
		{
			Tokens.Add(DecodeJsonPointerToken(RawToken));
		}

		if (Tokens.Num() != 3)
		{
			OutReason = TEXT("PhysicsAsset patch paths must be /bodies/<body>/<field> or /constraints/<constraint>/<field>.");
			return false;
		}

		OutTarget.Selector = Tokens[1];
		if (Tokens[0].Equals(TEXT("bodies"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = EPhysicsAssetRouteTargetKind::Body;
			if (!TryResolveBodyTarget(Snapshot, OutTarget.Selector, OutTarget, OutReason))
			{
				return false;
			}

			if (Tokens[2].Equals(TEXT("consider_for_bounds"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::BodyConsiderForBounds;
				return true;
			}

			if (Tokens[2].Equals(TEXT("double_sided_geometry"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::BodyDoubleSidedGeometry;
				return true;
			}

			if (Tokens[2].Equals(TEXT("simple_physical_material"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::BodySimplePhysicalMaterial;
				return true;
			}

			OutReason = FString::Printf(TEXT("Field '%s' is not writable for PhysicsAsset bodies. Supported fields are consider_for_bounds, double_sided_geometry, and simple_physical_material."), *Tokens[2]);
			return false;
		}

		if (Tokens[0].Equals(TEXT("constraints"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = EPhysicsAssetRouteTargetKind::Constraint;
			if (!TryResolveConstraintTarget(Snapshot, OutTarget.Selector, OutTarget, OutReason))
			{
				return false;
			}

			if (Tokens[2].Equals(TEXT("disable_collision"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::ConstraintDisableCollision;
				return true;
			}

			if (Tokens[2].Equals(TEXT("linear_x_motion"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::ConstraintLinearXMotion;
				return true;
			}

			if (Tokens[2].Equals(TEXT("linear_y_motion"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::ConstraintLinearYMotion;
				return true;
			}

			if (Tokens[2].Equals(TEXT("linear_z_motion"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::ConstraintLinearZMotion;
				return true;
			}

			if (Tokens[2].Equals(TEXT("angular_swing1_motion"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::ConstraintAngularSwing1Motion;
				return true;
			}

			if (Tokens[2].Equals(TEXT("angular_swing2_motion"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::ConstraintAngularSwing2Motion;
				return true;
			}

			if (Tokens[2].Equals(TEXT("angular_twist_motion"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EPhysicsAssetFieldKind::ConstraintAngularTwistMotion;
				return true;
			}

			OutReason = FString::Printf(TEXT("Field '%s' is not writable for PhysicsAsset constraints. Supported fields are disable_collision, linear_x_motion, linear_y_motion, linear_z_motion, angular_swing1_motion, angular_swing2_motion, and angular_twist_motion."), *Tokens[2]);
			return false;
		}

		OutReason = TEXT("PhysicsAsset patch roots must start with /bodies or /constraints.");
		return false;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedPhysicsAssetPath& Target)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Target.TargetKind == EPhysicsAssetRouteTargetKind::Body)
		{
			const TArray<TSharedPtr<FJsonValue>>* Bodies = nullptr;
			if (!TryGetBodiesArray(Snapshot, Bodies))
			{
				return MakeShared<FJsonValueNull>();
			}

			TSharedPtr<FJsonObject> BodyObject;
			if (!TryGetArrayObjectAt(Bodies, Target.ArrayIndex, BodyObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			const TCHAR* FieldName = nullptr;
			switch (Target.FieldKind)
			{
			case EPhysicsAssetFieldKind::BodyConsiderForBounds:
				FieldName = TEXT("consider_for_bounds");
				break;
			case EPhysicsAssetFieldKind::BodyDoubleSidedGeometry:
				FieldName = TEXT("double_sided_geometry");
				break;
			case EPhysicsAssetFieldKind::BodySimplePhysicalMaterial:
				FieldName = TEXT("simple_physical_material");
				break;
			default:
				break;
			}

			if (FieldName != nullptr)
			{
				if (const TSharedPtr<FJsonValue>* Value = BodyObject->Values.Find(FieldName))
				{
					return UnrealAssistant::Patching::CloneJsonValue(*Value);
				}
			}

			return MakeShared<FJsonValueNull>();
		}

		const TArray<TSharedPtr<FJsonValue>>* Constraints = nullptr;
		if (!TryGetConstraintsArray(Snapshot, Constraints))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ConstraintObject;
		if (!TryGetArrayObjectAt(Constraints, Target.ArrayIndex, ConstraintObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TCHAR* FieldName = nullptr;
		switch (Target.FieldKind)
		{
		case EPhysicsAssetFieldKind::ConstraintDisableCollision:
			FieldName = TEXT("disable_collision");
			break;
		case EPhysicsAssetFieldKind::ConstraintLinearXMotion:
			FieldName = TEXT("linear_x_motion");
			break;
		case EPhysicsAssetFieldKind::ConstraintLinearYMotion:
			FieldName = TEXT("linear_y_motion");
			break;
		case EPhysicsAssetFieldKind::ConstraintLinearZMotion:
			FieldName = TEXT("linear_z_motion");
			break;
		case EPhysicsAssetFieldKind::ConstraintAngularSwing1Motion:
			FieldName = TEXT("angular_swing1_motion");
			break;
		case EPhysicsAssetFieldKind::ConstraintAngularSwing2Motion:
			FieldName = TEXT("angular_swing2_motion");
			break;
		case EPhysicsAssetFieldKind::ConstraintAngularTwistMotion:
			FieldName = TEXT("angular_twist_motion");
			break;
		default:
			break;
		}

		if (FieldName != nullptr)
		{
			if (const TSharedPtr<FJsonValue>* Value = ConstraintObject->Values.Find(FieldName))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}
		}

		return MakeShared<FJsonValueNull>();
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
			const double NumericValue = Value->AsNumber();
			if (!FMath::IsFinite(NumericValue))
			{
				return false;
			}

			if (FMath::IsNearlyEqual(NumericValue, 0.0))
			{
				OutBool = false;
				return true;
			}

			if (FMath::IsNearlyEqual(NumericValue, 1.0))
			{
				OutBool = true;
				return true;
			}
		}

		return false;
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

	bool TryReadOptionalReferenceString(const TSharedPtr<FJsonValue>& Value, FString& OutReference)
	{
		OutReference.Reset();
		if (!Value.IsValid() || Value->Type == EJson::Null)
		{
			return true;
		}

		if (Value->Type != EJson::String)
		{
			return false;
		}

		OutReference = Value->AsString();
		OutReference.TrimStartAndEndInline();
		return true;
	}

	FString GetLinearConstraintMotionName(const ELinearConstraintMotion Motion)
	{
		switch (Motion)
		{
		case ELinearConstraintMotion::LCM_Free:
			return TEXT("Free");
		case ELinearConstraintMotion::LCM_Limited:
			return TEXT("Limited");
		case ELinearConstraintMotion::LCM_Locked:
		default:
			return TEXT("Locked");
		}
	}

	FString GetAngularConstraintMotionName(const EAngularConstraintMotion Motion)
	{
		switch (Motion)
		{
		case EAngularConstraintMotion::ACM_Free:
			return TEXT("Free");
		case EAngularConstraintMotion::ACM_Limited:
			return TEXT("Limited");
		case EAngularConstraintMotion::ACM_Locked:
		default:
			return TEXT("Locked");
		}
	}

	bool TryParseLinearConstraintMotion(const FString& Value, ELinearConstraintMotion& OutMotion)
	{
		if (Value.Equals(TEXT("Locked"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("LCM_Locked"), ESearchCase::IgnoreCase))
		{
			OutMotion = ELinearConstraintMotion::LCM_Locked;
			return true;
		}

		if (Value.Equals(TEXT("Limited"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("LCM_Limited"), ESearchCase::IgnoreCase))
		{
			OutMotion = ELinearConstraintMotion::LCM_Limited;
			return true;
		}

		if (Value.Equals(TEXT("Free"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("LCM_Free"), ESearchCase::IgnoreCase))
		{
			OutMotion = ELinearConstraintMotion::LCM_Free;
			return true;
		}

		return false;
	}

	bool TryParseAngularConstraintMotion(const FString& Value, EAngularConstraintMotion& OutMotion)
	{
		if (Value.Equals(TEXT("Locked"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("ACM_Locked"), ESearchCase::IgnoreCase))
		{
			OutMotion = EAngularConstraintMotion::ACM_Locked;
			return true;
		}

		if (Value.Equals(TEXT("Limited"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("ACM_Limited"), ESearchCase::IgnoreCase))
		{
			OutMotion = EAngularConstraintMotion::ACM_Limited;
			return true;
		}

		if (Value.Equals(TEXT("Free"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("ACM_Free"), ESearchCase::IgnoreCase))
		{
			OutMotion = EAngularConstraintMotion::ACM_Free;
			return true;
		}

		return false;
	}

	bool TryResolveObjectReference(
		const FString& InputPath,
		const UClass* ExpectedClass,
		UObject*& OutObject,
		FString& OutStableReference,
		FString& OutReason)
	{
		OutObject = nullptr;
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

		const bool bPreferNormalizedObjectPath =
			!Candidate.Contains(TEXT(".")) &&
			FPackageName::IsValidLongPackageName(Candidate);

		FString ObjectPath = Candidate;
		if (bPreferNormalizedObjectPath)
		{
			TryNormalizeToObjectPath(Candidate, ObjectPath);
		}

		UObject* ResolvedObject = nullptr;
		if (!bPreferNormalizedObjectPath)
		{
			ResolvedObject = FindObject<UObject>(nullptr, *Candidate);
		}

		if (ResolvedObject == nullptr)
		{
			ResolvedObject = FindObject<UObject>(nullptr, *ObjectPath);
		}

		if (ResolvedObject == nullptr)
		{
			FString LoadPath = ObjectPath;
			if (!bPreferNormalizedObjectPath)
			{
				TryNormalizeToObjectPath(Candidate, LoadPath);
			}

			const FSoftObjectPath SoftObjectPath(LoadPath);
			if (!SoftObjectPath.IsValid())
			{
				OutReason = FString::Printf(TEXT("Object reference '%s' is not a valid Unreal object path."), *InputPath);
				return false;
			}

			ResolvedObject = SoftObjectPath.TryLoad();
		}

		if (ResolvedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced asset '%s' could not be loaded."), *InputPath);
			return false;
		}

		if (ExpectedClass != nullptr && !ResolvedObject->IsA(ExpectedClass))
		{
			OutReason = FString::Printf(TEXT("Referenced asset '%s' is not compatible with expected class '%s'."), *InputPath, *ExpectedClass->GetPathName());
			return false;
		}

		OutObject = ResolvedObject;
		OutStableReference = ResolvedObject->IsAsset() ? ResolvedObject->GetOutermost()->GetName() : ResolvedObject->GetPathName();
		return true;
	}

	template <typename TObjectType>
	bool TryResolveTypedReference(
		const FString& InputPath,
		TObjectType*& OutObject,
		FString& OutStableReference,
		FString& OutReason)
	{
		OutObject = nullptr;
		OutStableReference.Reset();

		UObject* ResolvedObject = nullptr;
		if (!TryResolveObjectReference(InputPath, TObjectType::StaticClass(), ResolvedObject, OutStableReference, OutReason))
		{
			return false;
		}

		OutObject = Cast<TObjectType>(ResolvedObject);
		return true;
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantPhysicsAssetPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("PhysicsAsset route '%s' only supports replace."), *Operation.Path),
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
		switch (OutStep.Target.FieldKind)
		{
		case EPhysicsAssetFieldKind::BodyConsiderForBounds:
		case EPhysicsAssetFieldKind::BodyDoubleSidedGeometry:
		case EPhysicsAssetFieldKind::ConstraintDisableCollision:
		{
			if (!TryReadBool(Operation.Value, OutStep.BoolValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Route '%s' expects a bool value."), *OutStep.Target.Path),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueBoolean>(OutStep.BoolValue);
			return true;
		}

		case EPhysicsAssetFieldKind::BodySimplePhysicalMaterial:
		{
			FString ReferencePath;
			if (!TryReadOptionalReferenceString(Operation.Value, ReferencePath))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Route '%s' expects a physical material asset path string or null."), *OutStep.Target.Path),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			FString StableReference;
			FString ResolveObjectReason;
			if (!TryResolveTypedReference<UPhysicalMaterial>(ReferencePath, OutStep.PhysicalMaterialValue, StableReference, ResolveObjectReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ResolveObjectReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(StableReference);
			return true;
		}

		case EPhysicsAssetFieldKind::ConstraintLinearXMotion:
		case EPhysicsAssetFieldKind::ConstraintLinearYMotion:
		case EPhysicsAssetFieldKind::ConstraintLinearZMotion:
		{
			FString MotionName;
			if (!TryReadString(Operation.Value, MotionName) || !TryParseLinearConstraintMotion(MotionName, OutStep.LinearMotionValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Route '%s' expects one of Locked, Limited, or Free."), *OutStep.Target.Path),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(GetLinearConstraintMotionName(OutStep.LinearMotionValue));
			return true;
		}

		case EPhysicsAssetFieldKind::ConstraintAngularSwing1Motion:
		case EPhysicsAssetFieldKind::ConstraintAngularSwing2Motion:
		case EPhysicsAssetFieldKind::ConstraintAngularTwistMotion:
		{
			FString MotionName;
			if (!TryReadString(Operation.Value, MotionName) || !TryParseAngularConstraintMotion(MotionName, OutStep.AngularMotionValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Route '%s' expects one of Locked, Limited, or Free."), *OutStep.Target.Path),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(GetAngularConstraintMotionName(OutStep.AngularMotionValue));
			return true;
		}
		}

		OutError = MakePatchError(
			TEXT("INTERNAL_ERROR"),
			FString::Printf(TEXT("Unhandled PhysicsAsset patch field for route '%s'."), *OutStep.Target.Path),
			AssetData.PackageName.ToString(),
			Operation.Path);
		return false;
	}

	void BuildDiffFromPatchSteps(
		const TArray<FUnrealAssistantPhysicsAssetPatchStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		OutChanges.Reserve(Steps.Num());
		for (const FUnrealAssistantPhysicsAssetPatchStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.Target.Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPhysicsAssetPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("Failed to clone the preview snapshot.");
			return false;
		}

		for (const FUnrealAssistantPhysicsAssetPatchStep& Step : Steps)
		{
			const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
			if (Step.Target.TargetKind == EPhysicsAssetRouteTargetKind::Body)
			{
				if (!TryGetBodiesArray(OutPreviewSnapshot, Entries))
				{
					OutReason = TEXT("Preview snapshot is missing the bodies array.");
					return false;
				}
			}
			else
			{
				if (!TryGetConstraintsArray(OutPreviewSnapshot, Entries))
				{
					OutReason = TEXT("Preview snapshot is missing the constraints array.");
					return false;
				}
			}

			TSharedPtr<FJsonObject> EntryObject;
			if (!TryGetArrayObjectAt(Entries, Step.Target.ArrayIndex, EntryObject))
			{
				OutReason = FString::Printf(TEXT("Preview target '%s' no longer exists at array index %d."), *Step.Target.Path, Step.Target.ArrayIndex);
				return false;
			}

			const TCHAR* FieldName = nullptr;
			switch (Step.Target.FieldKind)
			{
			case EPhysicsAssetFieldKind::BodyConsiderForBounds:
				FieldName = TEXT("consider_for_bounds");
				break;
			case EPhysicsAssetFieldKind::BodyDoubleSidedGeometry:
				FieldName = TEXT("double_sided_geometry");
				break;
			case EPhysicsAssetFieldKind::BodySimplePhysicalMaterial:
				FieldName = TEXT("simple_physical_material");
				break;
			case EPhysicsAssetFieldKind::ConstraintDisableCollision:
				FieldName = TEXT("disable_collision");
				break;
			case EPhysicsAssetFieldKind::ConstraintLinearXMotion:
				FieldName = TEXT("linear_x_motion");
				break;
			case EPhysicsAssetFieldKind::ConstraintLinearYMotion:
				FieldName = TEXT("linear_y_motion");
				break;
			case EPhysicsAssetFieldKind::ConstraintLinearZMotion:
				FieldName = TEXT("linear_z_motion");
				break;
			case EPhysicsAssetFieldKind::ConstraintAngularSwing1Motion:
				FieldName = TEXT("angular_swing1_motion");
				break;
			case EPhysicsAssetFieldKind::ConstraintAngularSwing2Motion:
				FieldName = TEXT("angular_swing2_motion");
				break;
			case EPhysicsAssetFieldKind::ConstraintAngularTwistMotion:
				FieldName = TEXT("angular_twist_motion");
				break;
			}

			if (FieldName == nullptr)
			{
				OutReason = FString::Printf(TEXT("Preview target '%s' could not be mapped to an exported field."), *Step.Target.Path);
				return false;
			}

			EntryObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantPhysicsAssetPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantPhysicsAssetPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current PhysicsAsset value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryResolveLiveBodySetup(
		UPhysicsAsset* PhysicsAsset,
		const FResolvedPhysicsAssetPath& Target,
		USkeletalBodySetup*& OutBodySetup,
		FString& OutReason)
	{
		OutBodySetup = nullptr;
		if (PhysicsAsset == nullptr)
		{
			OutReason = TEXT("PhysicsAsset is null.");
			return false;
		}

		PhysicsAsset->UpdateBodySetupIndexMap();

		int32 ResolvedIndex = INDEX_NONE;
		for (const TPair<FName, int32>& Pair : PhysicsAsset->BodySetupIndexMap)
		{
			if (!Pair.Key.ToString().Equals(Target.Name, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (ResolvedIndex != INDEX_NONE && ResolvedIndex != Pair.Value)
			{
				OutReason = FString::Printf(TEXT("Body '%s' became ambiguous in the live PhysicsAsset."), *Target.Name);
				return false;
			}

			ResolvedIndex = Pair.Value;
		}

		if (ResolvedIndex == INDEX_NONE || !PhysicsAsset->SkeletalBodySetups.IsValidIndex(ResolvedIndex))
		{
			OutReason = FString::Printf(TEXT("Body '%s' no longer exists in the live PhysicsAsset."), *Target.Name);
			return false;
		}

		USkeletalBodySetup* BodySetup = PhysicsAsset->SkeletalBodySetups[ResolvedIndex];
		if (BodySetup == nullptr)
		{
			OutReason = FString::Printf(TEXT("Body '%s' no longer has a live SkeletalBodySetup."), *Target.Name);
			return false;
		}

		OutBodySetup = BodySetup;
		return true;
	}

	bool TryResolveLiveConstraintTemplate(
		UPhysicsAsset* PhysicsAsset,
		const FResolvedPhysicsAssetPath& Target,
		UPhysicsConstraintTemplate*& OutConstraintTemplate,
		FString& OutReason)
	{
		OutConstraintTemplate = nullptr;
		if (PhysicsAsset == nullptr)
		{
			OutReason = TEXT("PhysicsAsset is null.");
			return false;
		}

		for (UPhysicsConstraintTemplate* Candidate : PhysicsAsset->ConstraintSetup)
		{
			if (Candidate == nullptr)
			{
				continue;
			}

			const FConstraintInstance& Constraint = Candidate->DefaultInstance;
			if (!Constraint.JointName.ToString().Equals(Target.Name, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (!Constraint.GetChildBoneName().ToString().Equals(Target.SecondaryName, ESearchCase::IgnoreCase)
				|| !Constraint.GetParentBoneName().ToString().Equals(Target.TertiaryName, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (OutConstraintTemplate != nullptr)
			{
				OutReason = FString::Printf(TEXT("Constraint '%s' became ambiguous in the live PhysicsAsset."), *Target.Name);
				return false;
			}

			OutConstraintTemplate = Candidate;
		}

		if (OutConstraintTemplate == nullptr)
		{
			OutReason = FString::Printf(TEXT("Constraint '%s' no longer exists in the live PhysicsAsset."), *Target.Name);
			return false;
		}

		return true;
	}

	bool TryApplyPatchSteps(
		UPhysicsAsset* PhysicsAsset,
		const TArray<FUnrealAssistantPhysicsAssetPatchStep>& Steps,
		FString& OutReason)
	{
		if (PhysicsAsset == nullptr)
		{
			OutReason = TEXT("PhysicsAsset is null.");
			return false;
		}

		TArray<USkeletalBodySetup*> ModifiedBodySetups;
		TArray<UPhysicsConstraintTemplate*> ModifiedConstraintTemplates;

		PhysicsAsset->Modify();
		PhysicsAsset->PreEditChange(nullptr);

		for (const FUnrealAssistantPhysicsAssetPatchStep& Step : Steps)
		{
			if (Step.Target.TargetKind == EPhysicsAssetRouteTargetKind::Body)
			{
				USkeletalBodySetup* BodySetup = nullptr;
				if (!TryResolveLiveBodySetup(PhysicsAsset, Step.Target, BodySetup, OutReason))
				{
					return false;
				}

				BodySetup->Modify();
				switch (Step.Target.FieldKind)
				{
				case EPhysicsAssetFieldKind::BodyConsiderForBounds:
					BodySetup->bConsiderForBounds = Step.BoolValue;
					break;
				case EPhysicsAssetFieldKind::BodyDoubleSidedGeometry:
					BodySetup->bDoubleSidedGeometry = Step.BoolValue;
					break;
				case EPhysicsAssetFieldKind::BodySimplePhysicalMaterial:
					BodySetup->PhysMaterial = Step.PhysicalMaterialValue;
					break;
				default:
					OutReason = FString::Printf(TEXT("Unhandled body field while applying route '%s'."), *Step.Target.Path);
					return false;
				}

				ModifiedBodySetups.AddUnique(BodySetup);
				continue;
			}

			UPhysicsConstraintTemplate* ConstraintTemplate = nullptr;
			if (!TryResolveLiveConstraintTemplate(PhysicsAsset, Step.Target, ConstraintTemplate, OutReason))
			{
				return false;
			}

			ConstraintTemplate->Modify();
			FConstraintInstance& ConstraintInstance = ConstraintTemplate->DefaultInstance;
			switch (Step.Target.FieldKind)
			{
			case EPhysicsAssetFieldKind::ConstraintDisableCollision:
				ConstraintInstance.SetDisableCollision(Step.BoolValue);
				break;
			case EPhysicsAssetFieldKind::ConstraintLinearXMotion:
				ConstraintInstance.SetLinearXMotion(Step.LinearMotionValue);
				break;
			case EPhysicsAssetFieldKind::ConstraintLinearYMotion:
				ConstraintInstance.SetLinearYMotion(Step.LinearMotionValue);
				break;
			case EPhysicsAssetFieldKind::ConstraintLinearZMotion:
				ConstraintInstance.SetLinearZMotion(Step.LinearMotionValue);
				break;
			case EPhysicsAssetFieldKind::ConstraintAngularSwing1Motion:
				ConstraintInstance.SetAngularSwing1Motion(Step.AngularMotionValue);
				break;
			case EPhysicsAssetFieldKind::ConstraintAngularSwing2Motion:
				ConstraintInstance.SetAngularSwing2Motion(Step.AngularMotionValue);
				break;
			case EPhysicsAssetFieldKind::ConstraintAngularTwistMotion:
				ConstraintInstance.SetAngularTwistMotion(Step.AngularMotionValue);
				break;
			default:
				OutReason = FString::Printf(TEXT("Unhandled constraint field while applying route '%s'."), *Step.Target.Path);
				return false;
			}

			ModifiedConstraintTemplates.AddUnique(ConstraintTemplate);
		}

		for (USkeletalBodySetup* BodySetup : ModifiedBodySetups)
		{
			if (BodySetup == nullptr)
			{
				continue;
			}

			BodySetup->InvalidatePhysicsData();
			BodySetup->CreatePhysicsMeshes();
		}

#if WITH_EDITOR
		for (UPhysicsConstraintTemplate* ConstraintTemplate : ModifiedConstraintTemplates)
		{
			if (ConstraintTemplate != nullptr)
			{
				ConstraintTemplate->UpdateProfileInstance();
			}
		}
#endif

		if (!ModifiedBodySetups.IsEmpty())
		{
			PhysicsAsset->UpdateBodySetupIndexMap();
			PhysicsAsset->UpdateBoundsBodiesArray();
		}

		PhysicsAsset->PostEditChange();
		PhysicsAsset->RefreshPhysicsAssetChange();
		PhysicsAsset->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UPhysicsAsset* PhysicsAsset,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, PhysicsAsset, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantPhysicsAssetPatchStep> PatchSteps;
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("PhysicsAsset assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save PhysicsAsset assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective PhysicsAsset changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(PhysicsAsset, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(PhysicsAsset, TEXT("PhysicsAsset"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("PhysicsAsset auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, PhysicsAsset, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live PhysicsAsset result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantPhysicsAssetWriter::ExecutePatch(
	const FAssetData& AssetData,
	UPhysicsAsset* PhysicsAsset,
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
		if (UnrealAssistant::PhysicsAssetStructure::HasExactStructureRoute(Operation.Path))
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
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("PhysicsAsset Layer 2 exact collection requests under /bodies and /constraints must currently be sent separately from PhysicsAsset Layer 1 /bodies/<body>/... and /constraints/<constraint>/... routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			UnrealAssistant::PhysicsAssetStructure::GetStructurePatchHint()
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return UnrealAssistant::PhysicsAssetStructure::ExecutePatch(
			AssetData,
			PhysicsAsset,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoSave,
			OutResult);
	}

	return ExecutePatchInternal(
		AssetData,
		PhysicsAsset,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoSave,
		OutResult);
}
