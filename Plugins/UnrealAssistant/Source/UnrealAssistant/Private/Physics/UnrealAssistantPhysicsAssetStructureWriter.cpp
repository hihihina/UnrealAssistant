#include "Physics/UnrealAssistantPhysicsAssetStructureWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectHash.h"

namespace
{
	constexpr const TCHAR* PhysicsAssetStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /bodies or /constraints block. Do not mix these exact Layer 2 routes with PhysicsAsset Layer 1 /bodies/<body>/... or /constraints/<constraint>/... routes.");

	enum class EPhysicsAssetStructureKind : uint8
	{
		Bodies,
		Constraints
	};

	struct FPhysicsAssetStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		EPhysicsAssetStructureKind Kind;
	};

	struct FPhysicsAssetBodySpec
	{
		FString Name;
		bool bConsiderForBounds = false;
		bool bDoubleSidedGeometry = false;
		FString SimplePhysicalMaterialPath;
		int32 SphereCount = 0;
		int32 BoxCount = 0;
		int32 CapsuleCount = 0;
		int32 ConvexCount = 0;
		UPhysicalMaterial* PhysicalMaterial = nullptr;
	};

	struct FPhysicsAssetConstraintSpec
	{
		FString Name;
		FString ChildBone;
		FString ParentBone;
		bool bDisableCollision = false;
		ELinearConstraintMotion LinearXMotion = ELinearConstraintMotion::LCM_Locked;
		ELinearConstraintMotion LinearYMotion = ELinearConstraintMotion::LCM_Locked;
		ELinearConstraintMotion LinearZMotion = ELinearConstraintMotion::LCM_Locked;
		EAngularConstraintMotion AngularSwing1Motion = EAngularConstraintMotion::ACM_Locked;
		EAngularConstraintMotion AngularSwing2Motion = EAngularConstraintMotion::ACM_Locked;
		EAngularConstraintMotion AngularTwistMotion = EAngularConstraintMotion::ACM_Locked;
	};

	struct FUnrealAssistantPhysicsAssetStructureStep
	{
		const FPhysicsAssetStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FPhysicsAssetBodySpec> Bodies;
		TArray<FPhysicsAssetConstraintSpec> Constraints;
	};

	const FPhysicsAssetStructureRouteSpec PhysicsAssetStructureRouteSpecs[] = {
		{ TEXT("/bodies"), TEXT("bodies"), EPhysicsAssetStructureKind::Bodies },
		{ TEXT("/constraints"), TEXT("constraints"), EPhysicsAssetStructureKind::Constraints }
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

	FString NormalizeIdentityKey(const FString& Value)
	{
		FString Result = Value;
		Result.TrimStartAndEndInline();
		Result.ToLowerInline();
		return Result;
	}

	FString DecodeJsonPointerToken(const FString& Token)
	{
		FString Decoded = Token;
		Decoded.ReplaceInline(TEXT("~1"), TEXT("/"), ESearchCase::CaseSensitive);
		Decoded.ReplaceInline(TEXT("~0"), TEXT("~"), ESearchCase::CaseSensitive);
		return Decoded;
	}

	const FPhysicsAssetStructureRouteSpec* FindStructureRouteSpec(const FString& PatchPath)
	{
		const FString NormalizedPath = NormalizePatchPath(PatchPath);
		for (const FPhysicsAssetStructureRouteSpec& Spec : PhysicsAssetStructureRouteSpecs)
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
		const FString& Hint = PhysicsAssetStructurePatchHint)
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
		int32 Index,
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

	bool TryGetObjectField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		const TSharedPtr<FJsonObject>* FoundObject = nullptr;
		if (!Object.IsValid() || !Object->TryGetObjectField(FieldName, FoundObject) || FoundObject == nullptr || !FoundObject->IsValid())
		{
			return false;
		}

		OutObject = *FoundObject;
		return true;
	}

	bool TryReadStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		return Object.IsValid() && Object->TryGetStringField(FieldName, OutValue);
	}

	bool TryReadBoolField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, bool& OutValue)
	{
		return Object.IsValid() && Object->TryGetBoolField(FieldName, OutValue);
	}

	bool TryReadFiniteInteger(const TSharedPtr<FJsonValue>& Value, int32& OutValue)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		const double Number = Value->AsNumber();
		if (!FMath::IsFinite(Number))
		{
			return false;
		}

		const double Rounded = FMath::RoundToDouble(Number);
		if (!FMath::IsNearlyEqual(Number, Rounded))
		{
			return false;
		}

		if (Rounded < static_cast<double>(MIN_int32) || Rounded > static_cast<double>(MAX_int32))
		{
			return false;
		}

		OutValue = static_cast<int32>(Rounded);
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

	FString GetLinearConstraintMotionName(ELinearConstraintMotion Motion)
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

	FString GetAngularConstraintMotionName(EAngularConstraintMotion Motion)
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

	bool TryNormalizeToObjectPath(const FString& InPath, FString& OutPath)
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
		OutReason.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			return true;
		}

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

	void CollectAllBodySetups(UPhysicsAsset* PhysicsAsset, TArray<USkeletalBodySetup*>& OutBodySetups)
	{
		OutBodySetups.Reset();
		if (PhysicsAsset == nullptr)
		{
			return;
		}

		for (USkeletalBodySetup* BodySetup : PhysicsAsset->SkeletalBodySetups)
		{
			if (BodySetup != nullptr)
			{
				OutBodySetups.AddUnique(BodySetup);
			}
		}

		TArray<UObject*> InnerObjects;
		GetObjectsWithOuter(PhysicsAsset, InnerObjects, false);
		for (UObject* InnerObject : InnerObjects)
		{
			if (USkeletalBodySetup* BodySetup = Cast<USkeletalBodySetup>(InnerObject))
			{
				OutBodySetups.AddUnique(BodySetup);
			}
		}
	}

	void CollectAllConstraintTemplates(UPhysicsAsset* PhysicsAsset, TArray<UPhysicsConstraintTemplate*>& OutConstraints)
	{
		OutConstraints.Reset();
		if (PhysicsAsset == nullptr)
		{
			return;
		}

		for (UPhysicsConstraintTemplate* ConstraintTemplate : PhysicsAsset->ConstraintSetup)
		{
			if (ConstraintTemplate != nullptr)
			{
				OutConstraints.AddUnique(ConstraintTemplate);
			}
		}

		TArray<UObject*> InnerObjects;
		GetObjectsWithOuter(PhysicsAsset, InnerObjects, false);
		for (UObject* InnerObject : InnerObjects)
		{
			if (UPhysicsConstraintTemplate* ConstraintTemplate = Cast<UPhysicsConstraintTemplate>(InnerObject))
			{
				OutConstraints.AddUnique(ConstraintTemplate);
			}
		}
	}

	bool TryResolveBodySetupCandidate(
		UPhysicsAsset* PhysicsAsset,
		const FString& BodyName,
		USkeletalBodySetup*& OutBodySetup,
		FString& OutReason)
	{
		OutBodySetup = nullptr;
		if (PhysicsAsset == nullptr)
		{
			OutReason = TEXT("PhysicsAsset is null.");
			return false;
		}

		TArray<USkeletalBodySetup*> Candidates;
		CollectAllBodySetups(PhysicsAsset, Candidates);

		for (USkeletalBodySetup* Candidate : Candidates)
		{
			if (Candidate == nullptr || !Candidate->BoneName.ToString().Equals(BodyName, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (OutBodySetup != nullptr)
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset body '%s' became ambiguous in the asset object store."), *BodyName);
				return false;
			}

			OutBodySetup = Candidate;
		}

		if (OutBodySetup == nullptr)
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies currently cannot create a brand-new body '%s' because no existing body setup with that name is materialized in the asset."), *BodyName);
			return false;
		}

		return true;
	}

	bool TryResolveConstraintTemplateCandidate(
		UPhysicsAsset* PhysicsAsset,
		const FString& Name,
		const FString& ChildBone,
		const FString& ParentBone,
		UPhysicsConstraintTemplate*& OutConstraintTemplate,
		FString& OutReason)
	{
		OutConstraintTemplate = nullptr;
		if (PhysicsAsset == nullptr)
		{
			OutReason = TEXT("PhysicsAsset is null.");
			return false;
		}

		TArray<UPhysicsConstraintTemplate*> Candidates;
		CollectAllConstraintTemplates(PhysicsAsset, Candidates);

		for (UPhysicsConstraintTemplate* Candidate : Candidates)
		{
			if (Candidate == nullptr)
			{
				continue;
			}

			const FConstraintInstance& Constraint = Candidate->DefaultInstance;
			if (!Constraint.JointName.ToString().Equals(Name, ESearchCase::IgnoreCase)
				|| !Constraint.GetChildBoneName().ToString().Equals(ChildBone, ESearchCase::IgnoreCase)
				|| !Constraint.GetParentBoneName().ToString().Equals(ParentBone, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (OutConstraintTemplate != nullptr)
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset constraint '%s' (%s -> %s) became ambiguous in the asset object store."), *Name, *ChildBone, *ParentBone);
				return false;
			}

			OutConstraintTemplate = Candidate;
		}

		if (OutConstraintTemplate == nullptr)
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints currently cannot create a brand-new constraint '%s' (%s -> %s) because no existing constraint template with that identity is materialized in the asset."), *Name, *ChildBone, *ParentBone);
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FPhysicsAssetStructureRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Snapshot->Values.Find(Spec.RootField))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	FString MakeConstraintIdentityKey(const FString& Name, const FString& ChildBone, const FString& ParentBone)
	{
		return FString::Printf(TEXT("%s|%s|%s"), *NormalizeIdentityKey(Name), *NormalizeIdentityKey(ChildBone), *NormalizeIdentityKey(ParentBone));
	}

	FString MakeConstraintIdentityKey(const FPhysicsAssetConstraintSpec& Constraint)
	{
		return MakeConstraintIdentityKey(Constraint.Name, Constraint.ChildBone, Constraint.ParentBone);
	}

	void SortBodiesCanonical(TArray<FPhysicsAssetBodySpec>& Bodies)
	{
		Algo::Sort(Bodies, [](const FPhysicsAssetBodySpec& Left, const FPhysicsAssetBodySpec& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void SortConstraintsCanonical(TArray<FPhysicsAssetConstraintSpec>& Constraints)
	{
		Algo::Sort(Constraints, [](const FPhysicsAssetConstraintSpec& Left, const FPhysicsAssetConstraintSpec& Right)
		{
			if (Left.Name == Right.Name)
			{
				if (Left.ChildBone == Right.ChildBone)
				{
					return Left.ParentBone < Right.ParentBone;
				}

				return Left.ChildBone < Right.ChildBone;
			}

			return Left.Name < Right.Name;
		});
	}

	TSharedPtr<FJsonValue> MakeBodiesJsonValue(const TArray<FPhysicsAssetBodySpec>& Bodies)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Bodies.Num());
		for (const FPhysicsAssetBodySpec& Body : Bodies)
		{
			TSharedPtr<FJsonObject> BodyObject = MakeShared<FJsonObject>();
			BodyObject->SetStringField(TEXT("name"), Body.Name);
			BodyObject->SetBoolField(TEXT("consider_for_bounds"), Body.bConsiderForBounds);
			BodyObject->SetBoolField(TEXT("double_sided_geometry"), Body.bDoubleSidedGeometry);
			BodyObject->SetStringField(TEXT("simple_physical_material"), Body.SimplePhysicalMaterialPath);
			BodyObject->SetNumberField(TEXT("sphere_count"), Body.SphereCount);
			BodyObject->SetNumberField(TEXT("box_count"), Body.BoxCount);
			BodyObject->SetNumberField(TEXT("capsule_count"), Body.CapsuleCount);
			BodyObject->SetNumberField(TEXT("convex_count"), Body.ConvexCount);
			Values.Add(MakeShared<FJsonValueObject>(BodyObject));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	TSharedPtr<FJsonValue> MakeConstraintsJsonValue(const TArray<FPhysicsAssetConstraintSpec>& Constraints)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Constraints.Num());
		for (const FPhysicsAssetConstraintSpec& Constraint : Constraints)
		{
			TSharedPtr<FJsonObject> ConstraintObject = MakeShared<FJsonObject>();
			ConstraintObject->SetStringField(TEXT("name"), Constraint.Name);
			ConstraintObject->SetStringField(TEXT("child_bone"), Constraint.ChildBone);
			ConstraintObject->SetStringField(TEXT("parent_bone"), Constraint.ParentBone);
			ConstraintObject->SetBoolField(TEXT("disable_collision"), Constraint.bDisableCollision);
			ConstraintObject->SetStringField(TEXT("linear_x_motion"), GetLinearConstraintMotionName(Constraint.LinearXMotion));
			ConstraintObject->SetStringField(TEXT("linear_y_motion"), GetLinearConstraintMotionName(Constraint.LinearYMotion));
			ConstraintObject->SetStringField(TEXT("linear_z_motion"), GetLinearConstraintMotionName(Constraint.LinearZMotion));
			ConstraintObject->SetStringField(TEXT("angular_swing1_motion"), GetAngularConstraintMotionName(Constraint.AngularSwing1Motion));
			ConstraintObject->SetStringField(TEXT("angular_swing2_motion"), GetAngularConstraintMotionName(Constraint.AngularSwing2Motion));
			ConstraintObject->SetStringField(TEXT("angular_twist_motion"), GetAngularConstraintMotionName(Constraint.AngularTwistMotion));
			Values.Add(MakeShared<FJsonValueObject>(ConstraintObject));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	bool TryParseBodySpec(
		const TSharedPtr<FJsonObject>& BodyObject,
		int32 EntryIndex,
		FPhysicsAssetBodySpec& OutBody,
		FString& OutReason)
	{
		OutBody = {};

		if (!BodyObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies requires each array entry to be an object. Entry %d is invalid."), EntryIndex);
			return false;
		}

		if (!TryReadStringField(BodyObject, TEXT("name"), OutBody.Name) || OutBody.Name.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies entry %d must provide a non-empty string 'name'."), EntryIndex);
			return false;
		}

		if (!TryReadBoolField(BodyObject, TEXT("consider_for_bounds"), OutBody.bConsiderForBounds)
			|| !TryReadBoolField(BodyObject, TEXT("double_sided_geometry"), OutBody.bDoubleSidedGeometry))
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies entry '%s' must provide boolean 'consider_for_bounds' and 'double_sided_geometry' fields."), *OutBody.Name);
			return false;
		}

		if (!TryReadOptionalReferenceString(BodyObject->TryGetField(TEXT("simple_physical_material")) ? BodyObject->Values[TEXT("simple_physical_material")] : MakeShared<FJsonValueNull>(), OutBody.SimplePhysicalMaterialPath))
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies entry '%s' must provide a physical material asset path string or null."), *OutBody.Name);
			return false;
		}

		if (!TryReadFiniteInteger(BodyObject->TryGetField(TEXT("sphere_count")) ? BodyObject->Values[TEXT("sphere_count")] : nullptr, OutBody.SphereCount)
			|| !TryReadFiniteInteger(BodyObject->TryGetField(TEXT("box_count")) ? BodyObject->Values[TEXT("box_count")] : nullptr, OutBody.BoxCount)
			|| !TryReadFiniteInteger(BodyObject->TryGetField(TEXT("capsule_count")) ? BodyObject->Values[TEXT("capsule_count")] : nullptr, OutBody.CapsuleCount)
			|| !TryReadFiniteInteger(BodyObject->TryGetField(TEXT("convex_count")) ? BodyObject->Values[TEXT("convex_count")] : nullptr, OutBody.ConvexCount))
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies entry '%s' must provide non-negative integer sphere_count, box_count, capsule_count, and convex_count fields."), *OutBody.Name);
			return false;
		}

		if (OutBody.SphereCount < 0 || OutBody.BoxCount < 0 || OutBody.CapsuleCount < 0 || OutBody.ConvexCount < 0)
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies entry '%s' cannot use negative primitive counts."), *OutBody.Name);
			return false;
		}

		return true;
	}

	bool TryParseConstraintSpec(
		const TSharedPtr<FJsonObject>& ConstraintObject,
		int32 EntryIndex,
		FPhysicsAssetConstraintSpec& OutConstraint,
		FString& OutReason)
	{
		OutConstraint = {};

		if (!ConstraintObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints requires each array entry to be an object. Entry %d is invalid."), EntryIndex);
			return false;
		}

		if (!TryReadStringField(ConstraintObject, TEXT("name"), OutConstraint.Name) || OutConstraint.Name.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints entry %d must provide a non-empty string 'name'."), EntryIndex);
			return false;
		}

		if (!TryReadStringField(ConstraintObject, TEXT("child_bone"), OutConstraint.ChildBone)
			|| !TryReadStringField(ConstraintObject, TEXT("parent_bone"), OutConstraint.ParentBone))
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints entry '%s' must provide string 'child_bone' and 'parent_bone' fields."), *OutConstraint.Name);
			return false;
		}

		if (!TryReadBoolField(ConstraintObject, TEXT("disable_collision"), OutConstraint.bDisableCollision))
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints entry '%s' must provide a boolean 'disable_collision'."), *OutConstraint.Name);
			return false;
		}

		FString MotionName;
		if (!TryReadStringField(ConstraintObject, TEXT("linear_x_motion"), MotionName) || !TryParseLinearConstraintMotion(MotionName, OutConstraint.LinearXMotion)
			|| !TryReadStringField(ConstraintObject, TEXT("linear_y_motion"), MotionName) || !TryParseLinearConstraintMotion(MotionName, OutConstraint.LinearYMotion)
			|| !TryReadStringField(ConstraintObject, TEXT("linear_z_motion"), MotionName) || !TryParseLinearConstraintMotion(MotionName, OutConstraint.LinearZMotion)
			|| !TryReadStringField(ConstraintObject, TEXT("angular_swing1_motion"), MotionName) || !TryParseAngularConstraintMotion(MotionName, OutConstraint.AngularSwing1Motion)
			|| !TryReadStringField(ConstraintObject, TEXT("angular_swing2_motion"), MotionName) || !TryParseAngularConstraintMotion(MotionName, OutConstraint.AngularSwing2Motion)
			|| !TryReadStringField(ConstraintObject, TEXT("angular_twist_motion"), MotionName) || !TryParseAngularConstraintMotion(MotionName, OutConstraint.AngularTwistMotion))
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints entry '%s' must provide valid motion strings for all linear_* and angular_* fields."), *OutConstraint.Name);
			return false;
		}

		return true;
	}

	bool TryValidateBodySpecAgainstAsset(
		UPhysicsAsset* PhysicsAsset,
		FPhysicsAssetBodySpec& InOutBody,
		FString& OutReason)
	{
		USkeletalBodySetup* BodySetup = nullptr;
		if (!TryResolveBodySetupCandidate(PhysicsAsset, InOutBody.Name, BodySetup, OutReason))
		{
			return false;
		}

		const int32 ActualSphereCount = BodySetup->AggGeom.SphereElems.Num();
		const int32 ActualBoxCount = BodySetup->AggGeom.BoxElems.Num();
		const int32 ActualCapsuleCount = BodySetup->AggGeom.SphylElems.Num();
		const int32 ActualConvexCount = BodySetup->AggGeom.ConvexElems.Num();
		if (ActualSphereCount != InOutBody.SphereCount
			|| ActualBoxCount != InOutBody.BoxCount
			|| ActualCapsuleCount != InOutBody.CapsuleCount
			|| ActualConvexCount != InOutBody.ConvexCount)
		{
			OutReason = FString::Printf(
				TEXT("PhysicsAsset exact /bodies entry '%s' must preserve the exported primitive counts. Expected sphere=%d box=%d capsule=%d convex=%d."),
				*InOutBody.Name,
				ActualSphereCount,
				ActualBoxCount,
				ActualCapsuleCount,
				ActualConvexCount);
			return false;
		}

		FString StableReference;
		FString ResolveReason;
		if (!TryResolveTypedReference<UPhysicalMaterial>(InOutBody.SimplePhysicalMaterialPath, InOutBody.PhysicalMaterial, StableReference, ResolveReason))
		{
			OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies entry '%s' has an invalid simple_physical_material reference. %s"), *InOutBody.Name, *ResolveReason);
			return false;
		}

		InOutBody.SimplePhysicalMaterialPath = StableReference;
		return true;
	}

	bool TryValidateConstraintSpecAgainstAsset(
		UPhysicsAsset* PhysicsAsset,
		const FPhysicsAssetConstraintSpec& Constraint,
		FString& OutReason)
	{
		UPhysicsConstraintTemplate* ConstraintTemplate = nullptr;
		return TryResolveConstraintTemplateCandidate(
			PhysicsAsset,
			Constraint.Name,
			Constraint.ChildBone,
			Constraint.ParentBone,
			ConstraintTemplate,
			OutReason);
	}

	bool TryBuildBodiesFromValue(
		UPhysicsAsset* PhysicsAsset,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FPhysicsAssetBodySpec>& OutBodies,
		FString& OutReason)
	{
		OutBodies.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("PhysicsAsset exact /bodies expects an array value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& BodyValues = Value->AsArray();
		TSet<FString> SeenNames;
		for (int32 Index = 0; Index < BodyValues.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = BodyValues[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			FPhysicsAssetBodySpec Body;
			if (!TryParseBodySpec(EntryValue->AsObject(), Index, Body, OutReason))
			{
				return false;
			}

			const FString IdentityKey = NormalizeIdentityKey(Body.Name);
			if (SeenNames.Contains(IdentityKey))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset exact /bodies cannot contain duplicate body names. '%s' appears more than once."), *Body.Name);
				return false;
			}

			if (!TryValidateBodySpecAgainstAsset(PhysicsAsset, Body, OutReason))
			{
				return false;
			}

			SeenNames.Add(IdentityKey);
			OutBodies.Add(MoveTemp(Body));
		}

		SortBodiesCanonical(OutBodies);
		return true;
	}

	bool TryBuildConstraintsFromValue(
		UPhysicsAsset* PhysicsAsset,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FPhysicsAssetConstraintSpec>& OutConstraints,
		FString& OutReason)
	{
		OutConstraints.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("PhysicsAsset exact /constraints expects an array value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& ConstraintValues = Value->AsArray();
		TSet<FString> SeenIdentities;
		for (int32 Index = 0; Index < ConstraintValues.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = ConstraintValues[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			FPhysicsAssetConstraintSpec Constraint;
			if (!TryParseConstraintSpec(EntryValue->AsObject(), Index, Constraint, OutReason))
			{
				return false;
			}

			const FString IdentityKey = MakeConstraintIdentityKey(Constraint);
			if (SeenIdentities.Contains(IdentityKey))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset exact /constraints cannot contain duplicate constraint identities. '%s' (%s -> %s) appears more than once."), *Constraint.Name, *Constraint.ChildBone, *Constraint.ParentBone);
				return false;
			}

			if (!TryValidateConstraintSpecAgainstAsset(PhysicsAsset, Constraint, OutReason))
			{
				return false;
			}

			SeenIdentities.Add(IdentityKey);
			OutConstraints.Add(MoveTemp(Constraint));
		}

		SortConstraintsCanonical(OutConstraints);
		return true;
	}

	bool TryBuildCurrentBodiesFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		TArray<FPhysicsAssetBodySpec>& OutBodies,
		FString& OutReason)
	{
		OutBodies.Reset();
		const TArray<TSharedPtr<FJsonValue>>* BodyValues = nullptr;
		if (!TryGetBodiesArray(Snapshot, BodyValues))
		{
			OutReason = TEXT("PhysicsAsset preview snapshot is missing the bodies array.");
			return false;
		}

		TSet<FString> SeenNames;
		for (int32 Index = 0; Index < BodyValues->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> BodyObject;
			if (!TryGetArrayObjectAt(BodyValues, Index, BodyObject))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset preview snapshot body entry %d is invalid."), Index);
				return false;
			}

			FPhysicsAssetBodySpec Body;
			if (!TryParseBodySpec(BodyObject, Index, Body, OutReason))
			{
				return false;
			}

			const FString IdentityKey = NormalizeIdentityKey(Body.Name);
			if (SeenNames.Contains(IdentityKey))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset preview snapshot contains duplicate body '%s'."), *Body.Name);
				return false;
			}

			SeenNames.Add(IdentityKey);
			OutBodies.Add(MoveTemp(Body));
		}

		return true;
	}

	bool TryBuildCurrentConstraintsFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		TArray<FPhysicsAssetConstraintSpec>& OutConstraints,
		FString& OutReason)
	{
		OutConstraints.Reset();
		const TArray<TSharedPtr<FJsonValue>>* ConstraintValues = nullptr;
		if (!TryGetConstraintsArray(Snapshot, ConstraintValues))
		{
			OutReason = TEXT("PhysicsAsset preview snapshot is missing the constraints array.");
			return false;
		}

		TSet<FString> SeenIdentities;
		for (int32 Index = 0; Index < ConstraintValues->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> ConstraintObject;
			if (!TryGetArrayObjectAt(ConstraintValues, Index, ConstraintObject))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset preview snapshot constraint entry %d is invalid."), Index);
				return false;
			}

			FPhysicsAssetConstraintSpec Constraint;
			if (!TryParseConstraintSpec(ConstraintObject, Index, Constraint, OutReason))
			{
				return false;
			}

			const FString IdentityKey = MakeConstraintIdentityKey(Constraint);
			if (SeenIdentities.Contains(IdentityKey))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset preview snapshot contains duplicate constraint '%s' (%s -> %s)."), *Constraint.Name, *Constraint.ChildBone, *Constraint.ParentBone);
				return false;
			}

			SeenIdentities.Add(IdentityKey);
			OutConstraints.Add(MoveTemp(Constraint));
		}

		return true;
	}

	bool ValidateFinalCollections(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPhysicsAssetStructureStep>& Steps,
		FString& OutReason)
	{
		TArray<FPhysicsAssetBodySpec> FinalBodies;
		TArray<FPhysicsAssetConstraintSpec> FinalConstraints;
		bool bFoundBodies = false;
		bool bFoundConstraints = false;

		for (const FUnrealAssistantPhysicsAssetStructureStep& Step : Steps)
		{
			switch (Step.RouteSpec->Kind)
			{
			case EPhysicsAssetStructureKind::Bodies:
				FinalBodies = Step.Bodies;
				bFoundBodies = true;
				break;

			case EPhysicsAssetStructureKind::Constraints:
				FinalConstraints = Step.Constraints;
				bFoundConstraints = true;
				break;
			}
		}

		if (!bFoundBodies && !TryBuildCurrentBodiesFromSnapshot(BeforeSnapshot, FinalBodies, OutReason))
		{
			return false;
		}

		if (!bFoundConstraints && !TryBuildCurrentConstraintsFromSnapshot(BeforeSnapshot, FinalConstraints, OutReason))
		{
			return false;
		}

		TSet<FString> FinalBodyNames;
		for (const FPhysicsAssetBodySpec& Body : FinalBodies)
		{
			FinalBodyNames.Add(NormalizeIdentityKey(Body.Name));
		}

		for (const FPhysicsAssetConstraintSpec& Constraint : FinalConstraints)
		{
			if (!Constraint.ChildBone.IsEmpty() && !FinalBodyNames.Contains(NormalizeIdentityKey(Constraint.ChildBone)))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset exact collections would leave constraint '%s' referencing missing child body '%s'."), *Constraint.Name, *Constraint.ChildBone);
				return false;
			}

			if (!Constraint.ParentBone.IsEmpty() && !FinalBodyNames.Contains(NormalizeIdentityKey(Constraint.ParentBone)))
			{
				OutReason = FString::Printf(TEXT("PhysicsAsset exact collections would leave constraint '%s' referencing missing parent body '%s'."), *Constraint.Name, *Constraint.ParentBone);
				return false;
			}
		}

		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantPhysicsAssetStructureStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("PhysicsAsset preview snapshot is invalid.");
			return false;
		}

		Snapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));

		TSharedPtr<FJsonObject> DefaultsObject;
		if (!TryGetObjectField(Snapshot, TEXT("defaults"), DefaultsObject))
		{
			OutReason = TEXT("PhysicsAsset preview snapshot is missing the defaults object.");
			return false;
		}

		if (Step.RouteSpec->Kind == EPhysicsAssetStructureKind::Bodies)
		{
			DefaultsObject->SetNumberField(TEXT("body_count"), Step.Bodies.Num());
		}
		else
		{
			DefaultsObject->SetNumberField(TEXT("constraint_count"), Step.Constraints.Num());
		}

		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPhysicsAssetStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantPhysicsAssetStructureStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromStructureSteps(
		const TArray<FUnrealAssistantPhysicsAssetStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantPhysicsAssetStructureStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.RouteSpec->Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool TryApplyBodies(
		UPhysicsAsset* PhysicsAsset,
		const TArray<FPhysicsAssetBodySpec>& Bodies,
		TArray<USkeletalBodySetup*>& OutModifiedBodySetups,
		FString& OutReason)
	{
		TArray<TObjectPtr<USkeletalBodySetup>> NewBodySetups;
		NewBodySetups.Reserve(Bodies.Num());

		for (const FPhysicsAssetBodySpec& Body : Bodies)
		{
			USkeletalBodySetup* BodySetup = nullptr;
			if (!TryResolveBodySetupCandidate(PhysicsAsset, Body.Name, BodySetup, OutReason))
			{
				return false;
			}

			BodySetup->Modify();
			BodySetup->bConsiderForBounds = Body.bConsiderForBounds;
			BodySetup->bDoubleSidedGeometry = Body.bDoubleSidedGeometry;
			BodySetup->PhysMaterial = Body.PhysicalMaterial;

			NewBodySetups.Add(BodySetup);
			OutModifiedBodySetups.AddUnique(BodySetup);
		}

		PhysicsAsset->SkeletalBodySetups = MoveTemp(NewBodySetups);
		return true;
	}

	bool TryApplyConstraints(
		UPhysicsAsset* PhysicsAsset,
		const TArray<FPhysicsAssetConstraintSpec>& Constraints,
		TArray<UPhysicsConstraintTemplate*>& OutModifiedConstraints,
		FString& OutReason)
	{
		TArray<TObjectPtr<UPhysicsConstraintTemplate>> NewConstraintSetup;
		NewConstraintSetup.Reserve(Constraints.Num());

		for (const FPhysicsAssetConstraintSpec& Constraint : Constraints)
		{
			UPhysicsConstraintTemplate* ConstraintTemplate = nullptr;
			if (!TryResolveConstraintTemplateCandidate(
				PhysicsAsset,
				Constraint.Name,
				Constraint.ChildBone,
				Constraint.ParentBone,
				ConstraintTemplate,
				OutReason))
			{
				return false;
			}

			ConstraintTemplate->Modify();
			FConstraintInstance& ConstraintInstance = ConstraintTemplate->DefaultInstance;
			ConstraintInstance.SetDisableCollision(Constraint.bDisableCollision);
			ConstraintInstance.SetLinearXMotion(Constraint.LinearXMotion);
			ConstraintInstance.SetLinearYMotion(Constraint.LinearYMotion);
			ConstraintInstance.SetLinearZMotion(Constraint.LinearZMotion);
			ConstraintInstance.SetAngularSwing1Motion(Constraint.AngularSwing1Motion);
			ConstraintInstance.SetAngularSwing2Motion(Constraint.AngularSwing2Motion);
			ConstraintInstance.SetAngularTwistMotion(Constraint.AngularTwistMotion);

			NewConstraintSetup.Add(ConstraintTemplate);
			OutModifiedConstraints.AddUnique(ConstraintTemplate);
		}

		PhysicsAsset->ConstraintSetup = MoveTemp(NewConstraintSetup);
		return true;
	}

	bool TryApplyStructureSteps(
		UPhysicsAsset* PhysicsAsset,
		const TArray<FUnrealAssistantPhysicsAssetStructureStep>& Steps,
		FString& OutReason)
	{
		if (PhysicsAsset == nullptr)
		{
			OutReason = TEXT("PhysicsAsset is null.");
			return false;
		}

		TArray<USkeletalBodySetup*> ModifiedBodySetups;
		TArray<UPhysicsConstraintTemplate*> ModifiedConstraints;

		PhysicsAsset->Modify();
		PhysicsAsset->PreEditChange(nullptr);

		for (const FUnrealAssistantPhysicsAssetStructureStep& Step : Steps)
		{
			switch (Step.RouteSpec->Kind)
			{
			case EPhysicsAssetStructureKind::Bodies:
				if (!TryApplyBodies(PhysicsAsset, Step.Bodies, ModifiedBodySetups, OutReason))
				{
					return false;
				}
				break;

			case EPhysicsAssetStructureKind::Constraints:
				if (!TryApplyConstraints(PhysicsAsset, Step.Constraints, ModifiedConstraints, OutReason))
				{
					return false;
				}
				break;
			}
		}

		for (USkeletalBodySetup* BodySetup : ModifiedBodySetups)
		{
			if (BodySetup != nullptr)
			{
				BodySetup->InvalidatePhysicsData();
				BodySetup->CreatePhysicsMeshes();
			}
		}

#if WITH_EDITOR
		for (UPhysicsConstraintTemplate* ConstraintTemplate : ModifiedConstraints)
		{
			if (ConstraintTemplate != nullptr)
			{
				ConstraintTemplate->UpdateProfileInstance();
			}
		}
#endif

		PhysicsAsset->UpdateBodySetupIndexMap();
		PhysicsAsset->UpdateBoundsBodiesArray();
		PhysicsAsset->PostEditChange();
		PhysicsAsset->RefreshPhysicsAssetChange();
		PhysicsAsset->MarkPackageDirty();
		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		UPhysicsAsset* PhysicsAsset,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantPhysicsAssetStructureStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TSet<FString> SeenRoutes;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("PhysicsAsset exact structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenRoutes.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("PhysicsAsset exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FPhysicsAssetStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("PhysicsAsset exact structure routes currently support only /bodies and /constraints."),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FUnrealAssistantPhysicsAssetStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			switch (RouteSpec->Kind)
			{
			case EPhysicsAssetStructureKind::Bodies:
				if (!TryBuildBodiesFromValue(PhysicsAsset, Operation.Value, Step.Bodies, ParseReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
				Step.NewValue = MakeBodiesJsonValue(Step.Bodies);
				break;

			case EPhysicsAssetStructureKind::Constraints:
				if (!TryBuildConstraintsFromValue(PhysicsAsset, Operation.Value, Step.Constraints, ParseReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
				Step.NewValue = MakeConstraintsJsonValue(Step.Constraints);
				break;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current PhysicsAsset structure and was skipped."), *NormalizedPath));
				continue;
			}

			SeenRoutes.Add(NormalizedPath);
			OutSteps.Add(MoveTemp(Step));
		}

		FString ValidationReason;
		if (!ValidateFinalCollections(BeforeSnapshot, OutSteps, ValidationReason))
		{
			OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ValidationReason, AssetData.PackageName.ToString(), TEXT("patch")));
			return false;
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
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

		TArray<FUnrealAssistantPhysicsAssetStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, PhysicsAsset, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, StructureSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildDiffFromStructureSteps(StructureSteps, DiffChanges);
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
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective PhysicsAsset structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(PhysicsAsset, StructureSteps, ApplyReason))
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

bool UnrealAssistant::PhysicsAssetStructure::HasExactStructureRoute(const FString& PatchPath)
{
	return FindStructureRouteSpec(PatchPath) != nullptr;
}

const TCHAR* UnrealAssistant::PhysicsAssetStructure::GetStructurePatchHint()
{
	return PhysicsAssetStructurePatchHint;
}

bool UnrealAssistant::PhysicsAssetStructure::ExecutePatch(
	const FAssetData& AssetData,
	UPhysicsAsset* PhysicsAsset,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecuteStructurePatchInternal(
		AssetData,
		PhysicsAsset,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoSave,
		OutResult);
}
