#include "Mesh/UnrealAssistantStaticMeshStructureWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/BoxElem.h"
#include "PhysicsEngine/ConvexElem.h"
#include "PhysicsEngine/SphereElem.h"
#include "PhysicsEngine/SphylElem.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* StaticMeshStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /sockets, /material_slots, or /collision block. Do not mix these exact Layer 2 routes with StaticMesh Layer 1 /defaults, /material_slots/<slot>/material, /sockets/<socket>/..., or /collision/... routes.");

	enum class EStaticMeshStructureKind : uint8
	{
		Sockets,
		MaterialSlots,
		Collision
	};

	struct FStaticMeshStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		EStaticMeshStructureKind Kind;
	};

	struct FStaticMeshSocketSpec
	{
		FString Name;
		FString Tag;
		FVector RelativeLocation = FVector::ZeroVector;
		FRotator RelativeRotation = FRotator::ZeroRotator;
		FVector RelativeScale = FVector::OneVector;
	};

	struct FStaticMeshSectionAssignmentSpec
	{
		int32 LodIndex = 0;
		int32 SectionIndex = 0;
	};

	struct FStaticMeshMaterialSlotSpec
	{
		FString SlotName;
		FString ImportedSlotName;
		UMaterialInterface* MaterialInterface = nullptr;
		FString MaterialReference;
		TArray<FStaticMeshSectionAssignmentSpec> Sections;
	};

	struct FStaticMeshCollisionSphereSpec
	{
		FVector Center = FVector::ZeroVector;
		double Radius = 0.0;
	};

	struct FStaticMeshCollisionBoxSpec
	{
		FVector Center = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
	};

	struct FStaticMeshCollisionCapsuleSpec
	{
		FVector Center = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		double Radius = 0.0;
		double Length = 0.0;
	};

	struct FStaticMeshCollisionConvexSpec
	{
		FTransform Transform = FTransform::Identity;
		TArray<FVector> VertexData;
		TArray<int32> IndexData;
	};

	struct FStaticMeshCollisionSpec
	{
		UPhysicalMaterial* PhysicalMaterial = nullptr;
		FString PhysicalMaterialReference;
		bool bDoubleSidedGeometry = false;
		TArray<FStaticMeshCollisionSphereSpec> Spheres;
		TArray<FStaticMeshCollisionBoxSpec> Boxes;
		TArray<FStaticMeshCollisionCapsuleSpec> Capsules;
		TArray<FStaticMeshCollisionConvexSpec> Convexes;
	};

	struct FUnrealAssistantStaticMeshStructureStep
	{
		const FStaticMeshStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FStaticMeshSocketSpec> Sockets;
		TArray<FStaticMeshMaterialSlotSpec> MaterialSlots;
		FStaticMeshCollisionSpec Collision;
	};

	const FStaticMeshStructureRouteSpec StaticMeshStructureRouteSpecs[] = {
		{ TEXT("/sockets"), TEXT("sockets"), EStaticMeshStructureKind::Sockets },
		{ TEXT("/material_slots"), TEXT("material_slots"), EStaticMeshStructureKind::MaterialSlots },
		{ TEXT("/collision"), TEXT("collision"), EStaticMeshStructureKind::Collision }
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

	const FStaticMeshStructureRouteSpec* FindStructureRouteSpec(const FString& PatchPath)
	{
		const FString NormalizedPath = NormalizePatchPath(PatchPath);
		for (const FStaticMeshStructureRouteSpec& Spec : StaticMeshStructureRouteSpecs)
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
		const FString& Hint = StaticMeshStructurePatchHint)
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

	TSharedPtr<FJsonValue> GetObjectFieldValue(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName)
	{
		if (!Object.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName))
		{
			return *Value;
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

	bool TryReadFiniteInteger(const TSharedPtr<FJsonValue>& Value, int32& OutInteger)
	{
		OutInteger = 0;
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

		OutInteger = static_cast<int32>(Rounded);
		return true;
	}

	bool TryReadFiniteNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		OutNumber = 0.0;
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return FMath::IsFinite(OutNumber);
	}

	bool TryReadVectorValue(const TSharedPtr<FJsonValue>& Value, FVector& OutVector, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a vector object with finite x/y/z fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		if (!ObjectValue.IsValid()
			|| !ObjectValue->TryGetNumberField(TEXT("x"), X)
			|| !ObjectValue->TryGetNumberField(TEXT("y"), Y)
			|| !ObjectValue->TryGetNumberField(TEXT("z"), Z)
			|| !FMath::IsFinite(X)
			|| !FMath::IsFinite(Y)
			|| !FMath::IsFinite(Z))
		{
			OutReason = TEXT("Vector values must provide finite x/y/z numbers.");
			return false;
		}

		OutVector = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
		return true;
	}

	bool TryReadRotatorValue(const TSharedPtr<FJsonValue>& Value, FRotator& OutRotator, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a rotator object with finite pitch/yaw/roll fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
		double Pitch = 0.0;
		double Yaw = 0.0;
		double Roll = 0.0;
		if (!ObjectValue.IsValid()
			|| !ObjectValue->TryGetNumberField(TEXT("pitch"), Pitch)
			|| !ObjectValue->TryGetNumberField(TEXT("yaw"), Yaw)
			|| !ObjectValue->TryGetNumberField(TEXT("roll"), Roll)
			|| !FMath::IsFinite(Pitch)
			|| !FMath::IsFinite(Yaw)
			|| !FMath::IsFinite(Roll))
		{
			OutReason = TEXT("Rotator values must provide finite pitch/yaw/roll numbers.");
			return false;
		}

		OutRotator = FRotator(static_cast<float>(Pitch), static_cast<float>(Yaw), static_cast<float>(Roll));
		return true;
	}

	bool TryReadTransformValue(const TSharedPtr<FJsonValue>& Value, FTransform& OutTransform, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a transform object with location, rotation, and scale fields.");
			return false;
		}

		TSharedPtr<FJsonObject> TransformObject = Value->AsObject();
		if (!TransformObject.IsValid())
		{
			OutReason = TEXT("Expected a valid transform object.");
			return false;
		}

		FVector Location = FVector::ZeroVector;
		FVector Scale = FVector::OneVector;
		FRotator Rotation = FRotator::ZeroRotator;
		if (!TryReadVectorValue(GetObjectFieldValue(TransformObject, TEXT("location")), Location, OutReason)
			|| !TryReadRotatorValue(GetObjectFieldValue(TransformObject, TEXT("rotation")), Rotation, OutReason)
			|| !TryReadVectorValue(GetObjectFieldValue(TransformObject, TEXT("scale")), Scale, OutReason))
		{
			return false;
		}

		OutTransform = FTransform(Rotation, Location, Scale);
		return OutTransform.IsValid();
	}

	TSharedPtr<FJsonValue> MakeVectorJsonValue(const FVector& Vector)
	{
		TSharedPtr<FJsonObject> VectorObject = MakeShared<FJsonObject>();
		VectorObject->SetNumberField(TEXT("x"), Vector.X);
		VectorObject->SetNumberField(TEXT("y"), Vector.Y);
		VectorObject->SetNumberField(TEXT("z"), Vector.Z);
		return MakeShared<FJsonValueObject>(VectorObject);
	}

	TSharedPtr<FJsonValue> MakeRotatorJsonValue(const FRotator& Rotator)
	{
		TSharedPtr<FJsonObject> RotatorObject = MakeShared<FJsonObject>();
		RotatorObject->SetNumberField(TEXT("pitch"), Rotator.Pitch);
		RotatorObject->SetNumberField(TEXT("yaw"), Rotator.Yaw);
		RotatorObject->SetNumberField(TEXT("roll"), Rotator.Roll);
		return MakeShared<FJsonValueObject>(RotatorObject);
	}

	TSharedPtr<FJsonValue> MakeTransformJsonValue(const FTransform& Transform)
	{
		TSharedPtr<FJsonObject> TransformObject = MakeShared<FJsonObject>();
		TransformObject->SetField(TEXT("location"), MakeVectorJsonValue(Transform.GetLocation()));
		TransformObject->SetField(TEXT("rotation"), MakeRotatorJsonValue(Transform.Rotator()));
		TransformObject->SetField(TEXT("scale"), MakeVectorJsonValue(Transform.GetScale3D()));
		return MakeShared<FJsonValueObject>(TransformObject);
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

	TSharedPtr<FJsonValue> GetCurrentStructureValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FStaticMeshStructureRouteSpec& Spec)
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

	bool IsCanonicalNameValid(const FString& Name)
	{
		const FString TrimmedName = Name.TrimStartAndEnd();
		if (TrimmedName.IsEmpty())
		{
			return false;
		}

		return FName(*TrimmedName) != NAME_None;
	}

	void CanonicalizeSocketSpecs(TArray<FStaticMeshSocketSpec>& Sockets)
	{
		Algo::Sort(Sockets, [](const FStaticMeshSocketSpec& Left, const FStaticMeshSocketSpec& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CanonicalizeSectionAssignments(TArray<FStaticMeshSectionAssignmentSpec>& Sections)
	{
		Algo::Sort(Sections, [](const FStaticMeshSectionAssignmentSpec& Left, const FStaticMeshSectionAssignmentSpec& Right)
		{
			return Left.LodIndex == Right.LodIndex ? Left.SectionIndex < Right.SectionIndex : Left.LodIndex < Right.LodIndex;
		});
	}

	bool TryReadLodSectionCountsFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		TArray<int32>& OutSectionCounts,
		FString& OutReason)
	{
		OutSectionCounts.Reset();

		const TArray<TSharedPtr<FJsonValue>>* LodValues = nullptr;
		if (!Snapshot.IsValid() || !Snapshot->TryGetArrayField(TEXT("lods"), LodValues) || LodValues == nullptr)
		{
			OutReason = TEXT("StaticMesh preview snapshot is missing the lods array.");
			return false;
		}

		int32 MaxLodIndex = INDEX_NONE;
		TArray<TPair<int32, int32>> CountsByLod;
		CountsByLod.Reserve(LodValues->Num());
		for (int32 EntryIndex = 0; EntryIndex < LodValues->Num(); ++EntryIndex)
		{
			const TSharedPtr<FJsonValue>& EntryValue = (*LodValues)[EntryIndex];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("StaticMesh preview snapshot LOD entry %d is invalid."), EntryIndex);
				return false;
			}

			const TSharedPtr<FJsonObject> LodObject = EntryValue->AsObject();
			int32 LodIndex = 0;
			int32 SectionCount = 0;
			if (!TryReadFiniteInteger(GetObjectFieldValue(LodObject, TEXT("index")), LodIndex)
				|| !TryReadFiniteInteger(GetObjectFieldValue(LodObject, TEXT("section_count")), SectionCount)
				|| LodIndex < 0
				|| SectionCount < 0)
			{
				OutReason = FString::Printf(TEXT("StaticMesh preview snapshot LOD entry %d must provide non-negative integer index and section_count."), EntryIndex);
				return false;
			}

			for (const TPair<int32, int32>& Existing : CountsByLod)
			{
				if (Existing.Key == LodIndex)
				{
					OutReason = FString::Printf(TEXT("StaticMesh preview snapshot contains duplicate LOD index %d."), LodIndex);
					return false;
				}
			}

			MaxLodIndex = FMath::Max(MaxLodIndex, LodIndex);
			CountsByLod.Add({ LodIndex, SectionCount });
		}

		if (MaxLodIndex >= 0)
		{
			OutSectionCounts.Init(0, MaxLodIndex + 1);
		}

		for (const TPair<int32, int32>& Pair : CountsByLod)
		{
			OutSectionCounts[Pair.Key] = Pair.Value;
		}

		return true;
	}

	bool TryCollisionRouteAvailable(const TSharedPtr<FJsonObject>& Snapshot, FString& OutReason)
	{
		TSharedPtr<FJsonObject> CollisionObject;
		if (!TryGetObjectField(Snapshot, TEXT("collision"), CollisionObject))
		{
			OutReason = TEXT("StaticMesh preview snapshot is missing the collision object.");
			return false;
		}

		bool bHasBodySetup = false;
		if (!CollisionObject->TryGetBoolField(TEXT("has_body_setup"), bHasBodySetup) || !bHasBodySetup)
		{
			OutReason = TEXT("This StaticMesh does not currently expose a BodySetup, so exact /collision is unavailable.");
			return false;
		}

		return true;
	}

	bool ValidateMaterialSlotSectionCoverage(const TArray<int32>& LodSectionCounts, const TArray<FStaticMeshMaterialSlotSpec>& Slots, FString& OutReason)
	{
		int32 TotalSectionCount = 0;
		for (const int32 SectionCount : LodSectionCounts)
		{
			TotalSectionCount += SectionCount;
		}

		if (TotalSectionCount > 0 && Slots.IsEmpty())
		{
			OutReason = TEXT("StaticMesh exact /material_slots must provide at least one slot while the mesh still has render sections.");
			return false;
		}

		TSet<uint64> AssignedSections;
		for (const FStaticMeshMaterialSlotSpec& Slot : Slots)
		{
			for (const FStaticMeshSectionAssignmentSpec& Section : Slot.Sections)
			{
				if (!LodSectionCounts.IsValidIndex(Section.LodIndex))
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots references missing LOD %d."), Section.LodIndex);
					return false;
				}

				if (Section.SectionIndex < 0 || Section.SectionIndex >= LodSectionCounts[Section.LodIndex])
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots references missing section [%d,%d]."), Section.LodIndex, Section.SectionIndex);
					return false;
				}

				const uint64 Key = (static_cast<uint64>(static_cast<uint32>(Section.LodIndex)) << 32) | static_cast<uint32>(Section.SectionIndex);
				if (AssignedSections.Contains(Key))
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots assigns section [%d,%d] more than once."), Section.LodIndex, Section.SectionIndex);
					return false;
				}

				AssignedSections.Add(Key);
			}
		}

		if (AssignedSections.Num() != TotalSectionCount)
		{
			for (int32 LodIndex = 0; LodIndex < LodSectionCounts.Num(); ++LodIndex)
			{
				for (int32 SectionIndex = 0; SectionIndex < LodSectionCounts[LodIndex]; ++SectionIndex)
				{
					const uint64 Key = (static_cast<uint64>(static_cast<uint32>(LodIndex)) << 32) | static_cast<uint32>(SectionIndex);
					if (!AssignedSections.Contains(Key))
					{
						OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots must assign every current render section exactly once. Missing section [%d,%d]."), LodIndex, SectionIndex);
						return false;
					}
				}
			}
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeSocketJsonValue(const FStaticMeshSocketSpec& Socket)
	{
		TSharedPtr<FJsonObject> SocketObject = MakeShared<FJsonObject>();
		SocketObject->SetStringField(TEXT("name"), Socket.Name);
		SocketObject->SetStringField(TEXT("tag"), Socket.Tag);

		TSharedPtr<FJsonObject> RelativeTransformObject = MakeShared<FJsonObject>();
		RelativeTransformObject->SetField(TEXT("location"), MakeVectorJsonValue(Socket.RelativeLocation));
		RelativeTransformObject->SetField(TEXT("rotation"), MakeRotatorJsonValue(Socket.RelativeRotation));
		RelativeTransformObject->SetField(TEXT("scale"), MakeVectorJsonValue(Socket.RelativeScale));
		SocketObject->SetObjectField(TEXT("relative_transform"), RelativeTransformObject);
		return MakeShared<FJsonValueObject>(SocketObject);
	}

	TSharedPtr<FJsonValue> MakeSocketsJsonValue(const TArray<FStaticMeshSocketSpec>& Sockets)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Sockets.Num());
		for (const FStaticMeshSocketSpec& Socket : Sockets)
		{
			Values.Add(MakeSocketJsonValue(Socket));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	TSharedPtr<FJsonValue> MakeSectionAssignmentJsonValue(const FStaticMeshSectionAssignmentSpec& Section)
	{
		TSharedPtr<FJsonObject> SectionObject = MakeShared<FJsonObject>();
		SectionObject->SetNumberField(TEXT("lod_index"), Section.LodIndex);
		SectionObject->SetNumberField(TEXT("section_index"), Section.SectionIndex);
		return MakeShared<FJsonValueObject>(SectionObject);
	}

	TSharedPtr<FJsonValue> MakeMaterialSlotJsonValue(const FStaticMeshMaterialSlotSpec& Slot)
	{
		TSharedPtr<FJsonObject> SlotObject = MakeShared<FJsonObject>();
		SlotObject->SetStringField(TEXT("slot_name"), Slot.SlotName);
		SlotObject->SetStringField(TEXT("imported_slot_name"), Slot.ImportedSlotName);
		SlotObject->SetStringField(TEXT("material"), Slot.MaterialReference);

		TArray<TSharedPtr<FJsonValue>> SectionValues;
		SectionValues.Reserve(Slot.Sections.Num());
		for (const FStaticMeshSectionAssignmentSpec& Section : Slot.Sections)
		{
			SectionValues.Add(MakeSectionAssignmentJsonValue(Section));
		}
		SlotObject->SetArrayField(TEXT("sections"), SectionValues);
		return MakeShared<FJsonValueObject>(SlotObject);
	}

	TSharedPtr<FJsonValue> MakeMaterialSlotsJsonValue(const TArray<FStaticMeshMaterialSlotSpec>& Slots)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Slots.Num());
		for (const FStaticMeshMaterialSlotSpec& Slot : Slots)
		{
			Values.Add(MakeMaterialSlotJsonValue(Slot));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	TSharedPtr<FJsonValue> MakeCollisionSphereJsonValue(const FStaticMeshCollisionSphereSpec& Sphere)
	{
		TSharedPtr<FJsonObject> SphereObject = MakeShared<FJsonObject>();
		SphereObject->SetField(TEXT("center"), MakeVectorJsonValue(Sphere.Center));
		SphereObject->SetNumberField(TEXT("radius"), Sphere.Radius);
		return MakeShared<FJsonValueObject>(SphereObject);
	}

	TSharedPtr<FJsonValue> MakeCollisionBoxJsonValue(const FStaticMeshCollisionBoxSpec& Box)
	{
		TSharedPtr<FJsonObject> BoxObject = MakeShared<FJsonObject>();
		BoxObject->SetField(TEXT("center"), MakeVectorJsonValue(Box.Center));
		BoxObject->SetField(TEXT("rotation"), MakeRotatorJsonValue(Box.Rotation));
		BoxObject->SetNumberField(TEXT("x"), Box.X);
		BoxObject->SetNumberField(TEXT("y"), Box.Y);
		BoxObject->SetNumberField(TEXT("z"), Box.Z);
		return MakeShared<FJsonValueObject>(BoxObject);
	}

	TSharedPtr<FJsonValue> MakeCollisionCapsuleJsonValue(const FStaticMeshCollisionCapsuleSpec& Capsule)
	{
		TSharedPtr<FJsonObject> CapsuleObject = MakeShared<FJsonObject>();
		CapsuleObject->SetField(TEXT("center"), MakeVectorJsonValue(Capsule.Center));
		CapsuleObject->SetField(TEXT("rotation"), MakeRotatorJsonValue(Capsule.Rotation));
		CapsuleObject->SetNumberField(TEXT("radius"), Capsule.Radius);
		CapsuleObject->SetNumberField(TEXT("length"), Capsule.Length);
		return MakeShared<FJsonValueObject>(CapsuleObject);
	}

	TSharedPtr<FJsonValue> MakeCollisionConvexJsonValue(const FStaticMeshCollisionConvexSpec& Convex)
	{
		TSharedPtr<FJsonObject> ConvexObject = MakeShared<FJsonObject>();
		ConvexObject->SetField(TEXT("transform"), MakeTransformJsonValue(Convex.Transform));

		TArray<TSharedPtr<FJsonValue>> VertexValues;
		VertexValues.Reserve(Convex.VertexData.Num());
		for (const FVector& Vertex : Convex.VertexData)
		{
			VertexValues.Add(MakeVectorJsonValue(Vertex));
		}
		ConvexObject->SetArrayField(TEXT("vertex_data"), VertexValues);

		TArray<TSharedPtr<FJsonValue>> IndexValues;
		IndexValues.Reserve(Convex.IndexData.Num());
		for (const int32 Index : Convex.IndexData)
		{
			IndexValues.Add(MakeShared<FJsonValueNumber>(Index));
		}
		ConvexObject->SetArrayField(TEXT("index_data"), IndexValues);
		return MakeShared<FJsonValueObject>(ConvexObject);
	}

	TSharedPtr<FJsonValue> MakeCollisionJsonValue(const FStaticMeshCollisionSpec& Collision)
	{
		TSharedPtr<FJsonObject> CollisionObject = MakeShared<FJsonObject>();
		CollisionObject->SetBoolField(TEXT("has_body_setup"), true);
		CollisionObject->SetStringField(TEXT("simple_physical_material"), Collision.PhysicalMaterialReference);
		CollisionObject->SetBoolField(TEXT("double_sided_geometry"), Collision.bDoubleSidedGeometry);
		CollisionObject->SetNumberField(TEXT("sphere_count"), Collision.Spheres.Num());
		CollisionObject->SetNumberField(TEXT("box_count"), Collision.Boxes.Num());
		CollisionObject->SetNumberField(TEXT("capsule_count"), Collision.Capsules.Num());
		CollisionObject->SetNumberField(TEXT("convex_count"), Collision.Convexes.Num());

		TArray<TSharedPtr<FJsonValue>> SphereValues;
		SphereValues.Reserve(Collision.Spheres.Num());
		for (const FStaticMeshCollisionSphereSpec& Sphere : Collision.Spheres)
		{
			SphereValues.Add(MakeCollisionSphereJsonValue(Sphere));
		}
		CollisionObject->SetArrayField(TEXT("spheres"), SphereValues);

		TArray<TSharedPtr<FJsonValue>> BoxValues;
		BoxValues.Reserve(Collision.Boxes.Num());
		for (const FStaticMeshCollisionBoxSpec& Box : Collision.Boxes)
		{
			BoxValues.Add(MakeCollisionBoxJsonValue(Box));
		}
		CollisionObject->SetArrayField(TEXT("boxes"), BoxValues);

		TArray<TSharedPtr<FJsonValue>> CapsuleValues;
		CapsuleValues.Reserve(Collision.Capsules.Num());
		for (const FStaticMeshCollisionCapsuleSpec& Capsule : Collision.Capsules)
		{
			CapsuleValues.Add(MakeCollisionCapsuleJsonValue(Capsule));
		}
		CollisionObject->SetArrayField(TEXT("capsules"), CapsuleValues);

		TArray<TSharedPtr<FJsonValue>> ConvexValues;
		ConvexValues.Reserve(Collision.Convexes.Num());
		for (const FStaticMeshCollisionConvexSpec& Convex : Collision.Convexes)
		{
			ConvexValues.Add(MakeCollisionConvexJsonValue(Convex));
		}
		CollisionObject->SetArrayField(TEXT("convexes"), ConvexValues);
		return MakeShared<FJsonValueObject>(CollisionObject);
	}

	bool TryBuildSocketsFromValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FStaticMeshSocketSpec>& OutSockets,
		FString& OutReason)
	{
		OutSockets.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("StaticMesh exact /sockets expects an array value.");
			return false;
		}

		TSet<FString> SeenNames;
		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutSockets.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = ArrayValue[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /sockets requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> SocketObject = EntryValue->AsObject();
			FStaticMeshSocketSpec& Socket = OutSockets.AddDefaulted_GetRef();

			if (!TryReadString(GetObjectFieldValue(SocketObject, TEXT("name")), Socket.Name) || !IsCanonicalNameValid(Socket.Name))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /sockets entry %d must provide a non-empty string 'name'."), Index);
				return false;
			}

			if (!TryReadString(GetObjectFieldValue(SocketObject, TEXT("tag")), Socket.Tag))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /sockets entry '%s' must provide a string 'tag'."), *Socket.Name);
				return false;
			}

			TSharedPtr<FJsonObject> RelativeTransformObject;
			if (!TryGetObjectField(SocketObject, TEXT("relative_transform"), RelativeTransformObject))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /sockets entry '%s' must provide a relative_transform object."), *Socket.Name);
				return false;
			}

			if (!TryReadVectorValue(GetObjectFieldValue(RelativeTransformObject, TEXT("location")), Socket.RelativeLocation, OutReason)
				|| !TryReadRotatorValue(GetObjectFieldValue(RelativeTransformObject, TEXT("rotation")), Socket.RelativeRotation, OutReason)
				|| !TryReadVectorValue(GetObjectFieldValue(RelativeTransformObject, TEXT("scale")), Socket.RelativeScale, OutReason))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /sockets entry '%s' has an invalid relative_transform. %s"), *Socket.Name, *OutReason);
				return false;
			}

			const FString NameKey = Socket.Name.ToLower();
			if (SeenNames.Contains(NameKey))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /sockets cannot contain duplicate socket names. '%s' appears more than once."), *Socket.Name);
				return false;
			}

			SeenNames.Add(NameKey);
		}

		CanonicalizeSocketSpecs(OutSockets);
		return true;
	}

	bool TryBuildMaterialSlotsFromValue(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FStaticMeshMaterialSlotSpec>& OutSlots,
		FString& OutReason)
	{
		OutSlots.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("StaticMesh exact /material_slots expects an array value.");
			return false;
		}

		TArray<int32> LodSectionCounts;
		if (!TryReadLodSectionCountsFromSnapshot(BeforeSnapshot, LodSectionCounts, OutReason))
		{
			return false;
		}

		TSet<FString> SeenSlotNames;
		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutSlots.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = ArrayValue[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> SlotObject = EntryValue->AsObject();
			FStaticMeshMaterialSlotSpec& Slot = OutSlots.AddDefaulted_GetRef();
			if (!TryReadString(GetObjectFieldValue(SlotObject, TEXT("slot_name")), Slot.SlotName) || !IsCanonicalNameValid(Slot.SlotName))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots entry %d must provide a non-empty string 'slot_name'."), Index);
				return false;
			}

			const FString SlotNameKey = Slot.SlotName.ToLower();
			if (SeenSlotNames.Contains(SlotNameKey))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots cannot contain duplicate slot_name entries. '%s' appears more than once."), *Slot.SlotName);
				return false;
			}
			SeenSlotNames.Add(SlotNameKey);

			if (const TSharedPtr<FJsonValue>* ImportedSlotNameValue = SlotObject->Values.Find(TEXT("imported_slot_name")))
			{
				if (!TryReadString(*ImportedSlotNameValue, Slot.ImportedSlotName))
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots entry '%s' must provide a string 'imported_slot_name'."), *Slot.SlotName);
					return false;
				}
			}

			FString MaterialReferenceInput;
			if (!TryReadOptionalReferenceString(GetObjectFieldValue(SlotObject, TEXT("material")), MaterialReferenceInput))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots entry '%s' must provide a material reference string or null."), *Slot.SlotName);
				return false;
			}

			if (!TryResolveTypedReference<UMaterialInterface>(MaterialReferenceInput, Slot.MaterialInterface, Slot.MaterialReference, OutReason))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots entry '%s' has an invalid material reference. %s"), *Slot.SlotName, *OutReason);
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>* SectionValues = nullptr;
			if (!SlotObject->TryGetArrayField(TEXT("sections"), SectionValues) || SectionValues == nullptr)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots entry '%s' must provide a sections array."), *Slot.SlotName);
				return false;
			}

			Slot.Sections.Reserve(SectionValues->Num());
			for (int32 SectionEntryIndex = 0; SectionEntryIndex < SectionValues->Num(); ++SectionEntryIndex)
			{
				const TSharedPtr<FJsonValue>& SectionEntryValue = (*SectionValues)[SectionEntryIndex];
				if (!SectionEntryValue.IsValid() || SectionEntryValue->Type != EJson::Object)
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots entry '%s' requires each sections entry to be an object."), *Slot.SlotName);
					return false;
				}

				const TSharedPtr<FJsonObject> SectionObject = SectionEntryValue->AsObject();
				FStaticMeshSectionAssignmentSpec& Section = Slot.Sections.AddDefaulted_GetRef();
				if (!TryReadFiniteInteger(GetObjectFieldValue(SectionObject, TEXT("lod_index")), Section.LodIndex)
					|| !TryReadFiniteInteger(GetObjectFieldValue(SectionObject, TEXT("section_index")), Section.SectionIndex)
					|| Section.LodIndex < 0
					|| Section.SectionIndex < 0)
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /material_slots entry '%s' requires non-negative integer lod_index and section_index values."), *Slot.SlotName);
					return false;
				}
			}

			CanonicalizeSectionAssignments(Slot.Sections);
		}

		return ValidateMaterialSlotSectionCoverage(LodSectionCounts, OutSlots, OutReason);
	}

	bool TryBuildCollisionFromValue(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonValue>& Value,
		FStaticMeshCollisionSpec& OutCollision,
		FString& OutReason)
	{
		OutCollision = {};
		if (!TryCollisionRouteAvailable(BeforeSnapshot, OutReason))
		{
			return false;
		}

		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("StaticMesh exact /collision expects an object value.");
			return false;
		}

		const TSharedPtr<FJsonObject> CollisionObject = Value->AsObject();

		FString PhysicalMaterialReferenceInput;
		if (!TryReadOptionalReferenceString(GetObjectFieldValue(CollisionObject, TEXT("simple_physical_material")), PhysicalMaterialReferenceInput))
		{
			OutReason = TEXT("StaticMesh exact /collision must provide simple_physical_material as a physical material reference string or null.");
			return false;
		}

		if (!TryResolveTypedReference<UPhysicalMaterial>(PhysicalMaterialReferenceInput, OutCollision.PhysicalMaterial, OutCollision.PhysicalMaterialReference, OutReason))
		{
			return false;
		}

		if (!TryReadBool(GetObjectFieldValue(CollisionObject, TEXT("double_sided_geometry")), OutCollision.bDoubleSidedGeometry))
		{
			OutReason = TEXT("StaticMesh exact /collision must provide a boolean double_sided_geometry field.");
			return false;
		}

		auto TryReadCollisionArray = [](const TSharedPtr<FJsonObject>& SourceObject, const TCHAR* FieldName, const TArray<TSharedPtr<FJsonValue>>*& OutArray, FString& OutLocalReason) -> bool
		{
			OutArray = nullptr;
			if (!SourceObject.IsValid() || !SourceObject->TryGetArrayField(FieldName, OutArray) || OutArray == nullptr)
			{
				OutLocalReason = FString::Printf(TEXT("StaticMesh exact /collision must provide a '%s' array."), FieldName);
				return false;
			}

			return true;
		};

		const TArray<TSharedPtr<FJsonValue>>* SphereValues = nullptr;
		if (!TryReadCollisionArray(CollisionObject, TEXT("spheres"), SphereValues, OutReason))
		{
			return false;
		}

		OutCollision.Spheres.Reserve(SphereValues->Num());
		for (int32 Index = 0; Index < SphereValues->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = (*SphereValues)[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision spheres entry %d must be an object."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> SphereObject = EntryValue->AsObject();
			FStaticMeshCollisionSphereSpec& Sphere = OutCollision.Spheres.AddDefaulted_GetRef();
			if (!TryReadVectorValue(GetObjectFieldValue(SphereObject, TEXT("center")), Sphere.Center, OutReason)
				|| !TryReadFiniteNumber(GetObjectFieldValue(SphereObject, TEXT("radius")), Sphere.Radius)
				|| Sphere.Radius <= 0.0)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision spheres entry %d must provide a valid center and a positive radius."), Index);
				return false;
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* BoxValues = nullptr;
		if (!TryReadCollisionArray(CollisionObject, TEXT("boxes"), BoxValues, OutReason))
		{
			return false;
		}

		OutCollision.Boxes.Reserve(BoxValues->Num());
		for (int32 Index = 0; Index < BoxValues->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = (*BoxValues)[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision boxes entry %d must be an object."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> BoxObject = EntryValue->AsObject();
			FStaticMeshCollisionBoxSpec& Box = OutCollision.Boxes.AddDefaulted_GetRef();
			if (!TryReadVectorValue(GetObjectFieldValue(BoxObject, TEXT("center")), Box.Center, OutReason)
				|| !TryReadRotatorValue(GetObjectFieldValue(BoxObject, TEXT("rotation")), Box.Rotation, OutReason)
				|| !TryReadFiniteNumber(GetObjectFieldValue(BoxObject, TEXT("x")), Box.X)
				|| !TryReadFiniteNumber(GetObjectFieldValue(BoxObject, TEXT("y")), Box.Y)
				|| !TryReadFiniteNumber(GetObjectFieldValue(BoxObject, TEXT("z")), Box.Z)
				|| Box.X <= 0.0
				|| Box.Y <= 0.0
				|| Box.Z <= 0.0)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision boxes entry %d must provide valid center, rotation, and positive x/y/z extents."), Index);
				return false;
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* CapsuleValues = nullptr;
		if (!TryReadCollisionArray(CollisionObject, TEXT("capsules"), CapsuleValues, OutReason))
		{
			return false;
		}

		OutCollision.Capsules.Reserve(CapsuleValues->Num());
		for (int32 Index = 0; Index < CapsuleValues->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = (*CapsuleValues)[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision capsules entry %d must be an object."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> CapsuleObject = EntryValue->AsObject();
			FStaticMeshCollisionCapsuleSpec& Capsule = OutCollision.Capsules.AddDefaulted_GetRef();
			if (!TryReadVectorValue(GetObjectFieldValue(CapsuleObject, TEXT("center")), Capsule.Center, OutReason)
				|| !TryReadRotatorValue(GetObjectFieldValue(CapsuleObject, TEXT("rotation")), Capsule.Rotation, OutReason)
				|| !TryReadFiniteNumber(GetObjectFieldValue(CapsuleObject, TEXT("radius")), Capsule.Radius)
				|| !TryReadFiniteNumber(GetObjectFieldValue(CapsuleObject, TEXT("length")), Capsule.Length)
				|| Capsule.Radius <= 0.0
				|| Capsule.Length <= 0.0)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision capsules entry %d must provide valid center, rotation, and positive radius/length."), Index);
				return false;
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* ConvexValues = nullptr;
		if (!TryReadCollisionArray(CollisionObject, TEXT("convexes"), ConvexValues, OutReason))
		{
			return false;
		}

		OutCollision.Convexes.Reserve(ConvexValues->Num());
		for (int32 Index = 0; Index < ConvexValues->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = (*ConvexValues)[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision convexes entry %d must be an object."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> ConvexObject = EntryValue->AsObject();
			FStaticMeshCollisionConvexSpec& Convex = OutCollision.Convexes.AddDefaulted_GetRef();
			if (!TryReadTransformValue(GetObjectFieldValue(ConvexObject, TEXT("transform")), Convex.Transform, OutReason))
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision convexes entry %d must provide a valid transform object."), Index);
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>* VertexValues = nullptr;
			if (!ConvexObject->TryGetArrayField(TEXT("vertex_data"), VertexValues) || VertexValues == nullptr)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision convexes entry %d must provide a vertex_data array."), Index);
				return false;
			}

			Convex.VertexData.Reserve(VertexValues->Num());
			for (const TSharedPtr<FJsonValue>& VertexValue : *VertexValues)
			{
				FVector Vertex = FVector::ZeroVector;
				if (!TryReadVectorValue(VertexValue, Vertex, OutReason))
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /collision convexes entry %d contains an invalid vertex. %s"), Index, *OutReason);
					return false;
				}

				Convex.VertexData.Add(Vertex);
			}

			if (Convex.VertexData.Num() < 4)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision convexes entry %d must provide at least 4 vertices."), Index);
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>* IndexValues = nullptr;
			if (!ConvexObject->TryGetArrayField(TEXT("index_data"), IndexValues) || IndexValues == nullptr)
			{
				OutReason = FString::Printf(TEXT("StaticMesh exact /collision convexes entry %d must provide an index_data array."), Index);
				return false;
			}

			Convex.IndexData.Reserve(IndexValues->Num());
			for (const TSharedPtr<FJsonValue>& IndexValue : *IndexValues)
			{
				int32 ConvexIndex = 0;
				if (!TryReadFiniteInteger(IndexValue, ConvexIndex) || ConvexIndex < 0 || ConvexIndex >= Convex.VertexData.Num())
				{
					OutReason = FString::Printf(TEXT("StaticMesh exact /collision convexes entry %d contains an invalid index_data value."), Index);
					return false;
				}

				Convex.IndexData.Add(ConvexIndex);
			}
		}

		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantStaticMeshStructureStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("StaticMesh preview snapshot is invalid.");
			return false;
		}

		Snapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));

		if (Step.RouteSpec->Kind == EStaticMeshStructureKind::Sockets || Step.RouteSpec->Kind == EStaticMeshStructureKind::MaterialSlots)
		{
			TSharedPtr<FJsonObject> DefaultsObject;
			if (!TryGetObjectField(Snapshot, TEXT("defaults"), DefaultsObject))
			{
				OutReason = TEXT("StaticMesh preview snapshot is missing the defaults object.");
				return false;
			}

			if (Step.RouteSpec->Kind == EStaticMeshStructureKind::Sockets)
			{
				DefaultsObject->SetNumberField(TEXT("socket_count"), Step.Sockets.Num());
			}
			else
			{
				DefaultsObject->SetNumberField(TEXT("material_slot_count"), Step.MaterialSlots.Num());
			}
		}

		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantStaticMeshStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantStaticMeshStructureStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromStructureSteps(
		const TArray<FUnrealAssistantStaticMeshStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantStaticMeshStructureStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.RouteSpec->Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool TryGetLiveLodSectionCounts(UStaticMesh* StaticMesh, TArray<int32>& OutSectionCounts, FString& OutReason)
	{
		OutSectionCounts.Reset();
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		const int32 LodCount = StaticMesh->GetNumLODs();
		OutSectionCounts.Reserve(LodCount);
		for (int32 LodIndex = 0; LodIndex < LodCount; ++LodIndex)
		{
			OutSectionCounts.Add(StaticMesh->GetNumSections(LodIndex));
		}

		return true;
	}

	bool TryApplySockets(UStaticMesh* StaticMesh, const TArray<FStaticMeshSocketSpec>& Sockets, FString& OutReason)
	{
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		StaticMesh->Sockets.Reset();
		StaticMesh->Sockets.Reserve(Sockets.Num());
		for (const FStaticMeshSocketSpec& SocketSpec : Sockets)
		{
			UStaticMeshSocket* Socket = NewObject<UStaticMeshSocket>(StaticMesh, NAME_None, RF_Transactional);
			if (Socket == nullptr)
			{
				OutReason = FString::Printf(TEXT("Failed to allocate socket '%s'."), *SocketSpec.Name);
				return false;
			}

			Socket->SocketName = FName(*SocketSpec.Name);
			Socket->Tag = SocketSpec.Tag;
			Socket->RelativeLocation = SocketSpec.RelativeLocation;
			Socket->RelativeRotation = SocketSpec.RelativeRotation;
			Socket->RelativeScale = SocketSpec.RelativeScale;
			StaticMesh->Sockets.Add(Socket);
		}

		return true;
	}

	bool TryApplyMaterialSlots(UStaticMesh* StaticMesh, const TArray<FStaticMeshMaterialSlotSpec>& MaterialSlots, FString& OutReason)
	{
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		TArray<int32> LiveSectionCounts;
		if (!TryGetLiveLodSectionCounts(StaticMesh, LiveSectionCounts, OutReason))
		{
			return false;
		}

		if (!ValidateMaterialSlotSectionCoverage(LiveSectionCounts, MaterialSlots, OutReason))
		{
			return false;
		}

		TMap<uint64, int32> SectionToMaterialIndex;
		for (int32 MaterialIndex = 0; MaterialIndex < MaterialSlots.Num(); ++MaterialIndex)
		{
			for (const FStaticMeshSectionAssignmentSpec& Section : MaterialSlots[MaterialIndex].Sections)
			{
				const uint64 Key = (static_cast<uint64>(static_cast<uint32>(Section.LodIndex)) << 32) | static_cast<uint32>(Section.SectionIndex);
				SectionToMaterialIndex.Add(Key, MaterialIndex);
			}
		}

		TArray<FStaticMaterial> NewMaterials;
		NewMaterials.Reserve(MaterialSlots.Num());
		for (const FStaticMeshMaterialSlotSpec& Slot : MaterialSlots)
		{
			FStaticMaterial& Material = NewMaterials.AddDefaulted_GetRef();
			Material.MaterialInterface = Slot.MaterialInterface;
			Material.MaterialSlotName = FName(*Slot.SlotName);
#if WITH_EDITORONLY_DATA
			Material.ImportedMaterialSlotName = FName(*Slot.ImportedSlotName);
#endif
		}

		StaticMesh->SetStaticMaterials(NewMaterials);

		FMeshSectionInfoMap NewSectionInfoMap;
		FMeshSectionInfoMap NewOriginalSectionInfoMap;
		for (int32 LodIndex = 0; LodIndex < LiveSectionCounts.Num(); ++LodIndex)
		{
			for (int32 SectionIndex = 0; SectionIndex < LiveSectionCounts[LodIndex]; ++SectionIndex)
			{
				const uint64 Key = (static_cast<uint64>(static_cast<uint32>(LodIndex)) << 32) | static_cast<uint32>(SectionIndex);
				const int32* MaterialIndex = SectionToMaterialIndex.Find(Key);
				if (MaterialIndex == nullptr)
				{
					OutReason = FString::Printf(TEXT("Missing live section assignment for [%d,%d]."), LodIndex, SectionIndex);
					return false;
				}

				FMeshSectionInfo SectionInfo = StaticMesh->GetSectionInfoMap().Get(LodIndex, SectionIndex);
				SectionInfo.MaterialIndex = *MaterialIndex;
				NewSectionInfoMap.Set(LodIndex, SectionIndex, SectionInfo);

				FMeshSectionInfo OriginalSectionInfo = StaticMesh->GetOriginalSectionInfoMap().Get(LodIndex, SectionIndex);
				OriginalSectionInfo.MaterialIndex = *MaterialIndex;
				NewOriginalSectionInfoMap.Set(LodIndex, SectionIndex, OriginalSectionInfo);
			}
		}

		FMeshSectionInfoMap& SectionInfoMap = StaticMesh->GetSectionInfoMap();
		SectionInfoMap.Clear();
		SectionInfoMap.CopyFrom(NewSectionInfoMap);

		FMeshSectionInfoMap& OriginalSectionInfoMap = StaticMesh->GetOriginalSectionInfoMap();
		OriginalSectionInfoMap.Clear();
		OriginalSectionInfoMap.CopyFrom(NewOriginalSectionInfoMap);
		return true;
	}

	bool TryApplyCollision(UStaticMesh* StaticMesh, const FStaticMeshCollisionSpec& Collision, FString& OutReason)
	{
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		UBodySetup* BodySetup = StaticMesh->GetBodySetup();
		if (BodySetup == nullptr)
		{
			OutReason = TEXT("The live StaticMesh no longer has a BodySetup for exact /collision.");
			return false;
		}

		BodySetup->Modify();
		BodySetup->PhysMaterial = Collision.PhysicalMaterial;
		BodySetup->bDoubleSidedGeometry = Collision.bDoubleSidedGeometry;

		BodySetup->AggGeom.SphereElems.Reset();
		for (const FStaticMeshCollisionSphereSpec& Sphere : Collision.Spheres)
		{
			FKSphereElem& SphereElem = BodySetup->AggGeom.SphereElems.AddDefaulted_GetRef();
			SphereElem.Center = Sphere.Center;
			SphereElem.Radius = static_cast<float>(Sphere.Radius);
		}

		BodySetup->AggGeom.BoxElems.Reset();
		for (const FStaticMeshCollisionBoxSpec& Box : Collision.Boxes)
		{
			FKBoxElem& BoxElem = BodySetup->AggGeom.BoxElems.AddDefaulted_GetRef();
			BoxElem.Center = Box.Center;
			BoxElem.Rotation = Box.Rotation;
			BoxElem.X = static_cast<float>(Box.X);
			BoxElem.Y = static_cast<float>(Box.Y);
			BoxElem.Z = static_cast<float>(Box.Z);
		}

		BodySetup->AggGeom.SphylElems.Reset();
		for (const FStaticMeshCollisionCapsuleSpec& Capsule : Collision.Capsules)
		{
			FKSphylElem& CapsuleElem = BodySetup->AggGeom.SphylElems.AddDefaulted_GetRef();
			CapsuleElem.Center = Capsule.Center;
			CapsuleElem.Rotation = Capsule.Rotation;
			CapsuleElem.Radius = static_cast<float>(Capsule.Radius);
			CapsuleElem.Length = static_cast<float>(Capsule.Length);
		}

		BodySetup->AggGeom.ConvexElems.Reset();
		for (const FStaticMeshCollisionConvexSpec& Convex : Collision.Convexes)
		{
			FKConvexElem& ConvexElem = BodySetup->AggGeom.ConvexElems.AddDefaulted_GetRef();
			ConvexElem.VertexData = Convex.VertexData;
			ConvexElem.IndexData = Convex.IndexData;
			ConvexElem.SetTransform(Convex.Transform);
			ConvexElem.UpdateElemBox();
		}

		return true;
	}

	bool TryApplyStructureSteps(
		UStaticMesh* StaticMesh,
		const TArray<FUnrealAssistantStaticMeshStructureStep>& Steps,
		FString& OutReason)
	{
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		bool bCollisionModified = false;

		StaticMesh->Modify();
		StaticMesh->PreEditChange(nullptr);

		for (const FUnrealAssistantStaticMeshStructureStep& Step : Steps)
		{
			switch (Step.RouteSpec->Kind)
			{
			case EStaticMeshStructureKind::Sockets:
				if (!TryApplySockets(StaticMesh, Step.Sockets, OutReason))
				{
					return false;
				}
				break;

			case EStaticMeshStructureKind::MaterialSlots:
				if (!TryApplyMaterialSlots(StaticMesh, Step.MaterialSlots, OutReason))
				{
					return false;
				}
				break;

			case EStaticMeshStructureKind::Collision:
				if (!TryApplyCollision(StaticMesh, Step.Collision, OutReason))
				{
					return false;
				}
				bCollisionModified = true;
				break;
			}
		}

		if (bCollisionModified)
		{
			UBodySetup* BodySetup = StaticMesh->GetBodySetup();
			if (BodySetup == nullptr)
			{
				OutReason = TEXT("The live StaticMesh no longer has a BodySetup after exact /collision apply.");
				return false;
			}

			BodySetup->InvalidatePhysicsData();
			BodySetup->CreatePhysicsMeshes();
			for (FKConvexElem& ConvexElem : BodySetup->AggGeom.ConvexElems)
			{
				ConvexElem.UpdateElemBox();
				ConvexElem.ComputeChaosConvexIndices(true);
			}
		}

		StaticMesh->PostEditChange();
		StaticMesh->MarkPackageDirty();
		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantStaticMeshStructureStep>& OutSteps,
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
					FString::Printf(TEXT("StaticMesh exact structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenRoutes.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("StaticMesh exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FStaticMeshStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("StaticMesh exact structure routes currently support only /sockets, /material_slots, and /collision."),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FUnrealAssistantStaticMeshStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			switch (RouteSpec->Kind)
			{
			case EStaticMeshStructureKind::Sockets:
				if (!TryBuildSocketsFromValue(Operation.Value, Step.Sockets, ParseReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
				Step.NewValue = MakeSocketsJsonValue(Step.Sockets);
				break;

			case EStaticMeshStructureKind::MaterialSlots:
				if (!TryBuildMaterialSlotsFromValue(AssetData, BeforeSnapshot, Operation.Value, Step.MaterialSlots, ParseReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
				Step.NewValue = MakeMaterialSlotsJsonValue(Step.MaterialSlots);
				break;

			case EStaticMeshStructureKind::Collision:
				if (!TryBuildCollisionFromValue(AssetData, BeforeSnapshot, Operation.Value, Step.Collision, ParseReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
				Step.NewValue = MakeCollisionJsonValue(Step.Collision);
				break;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current StaticMesh structure and was skipped."), RouteSpec->Path));
			}
			else
			{
				OutSteps.Add(MoveTemp(Step));
			}

			SeenRoutes.Add(NormalizedPath);
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UStaticMesh* StaticMesh,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, StaticMesh, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantStaticMeshStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("StaticMesh assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save StaticMesh assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective StaticMesh changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(StaticMesh, StructureSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(StaticMesh, TEXT("StaticMesh"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("StaticMesh auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, StaticMesh, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live StaticMesh result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool UnrealAssistant::StaticMeshStructure::HasExactStructureRoute(const FString& PatchPath)
{
	return FindStructureRouteSpec(PatchPath) != nullptr;
}

const TCHAR* UnrealAssistant::StaticMeshStructure::GetStructurePatchHint()
{
	return StaticMeshStructurePatchHint;
}

bool UnrealAssistant::StaticMeshStructure::ExecutePatch(
	const FAssetData& AssetData,
	UStaticMesh* StaticMesh,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecutePatchInternal(
		AssetData,
		StaticMesh,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoSave,
		OutResult);
}
