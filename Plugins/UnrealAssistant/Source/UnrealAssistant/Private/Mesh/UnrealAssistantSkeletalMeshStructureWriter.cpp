#include "Mesh/UnrealAssistantSkeletalMeshStructureWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "Rendering/SkeletalMeshModel.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* SkeletalMeshStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /sockets or /material_slots block. Do not mix these exact Layer 2 routes with SkeletalMesh Layer 1 /bounds, /lods/<lod>/screen_size, /material_slots/<slot>/material, or /sockets/<socket>/... routes.");

	enum class ESkeletalMeshStructureKind : uint8
	{
		Sockets,
		MaterialSlots
	};

	struct FSkeletalMeshStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		ESkeletalMeshStructureKind Kind;
	};

	struct FSkeletalMeshSocketSpec
	{
		FString Name;
		FString BoneName;
		bool bForceAlwaysAnimated = false;
		FVector RelativeLocation = FVector::ZeroVector;
		FRotator RelativeRotation = FRotator::ZeroRotator;
		FVector RelativeScale = FVector::OneVector;
	};

	struct FSkeletalMeshSectionAssignmentSpec
	{
		int32 LodIndex = 0;
		int32 SectionIndex = 0;
	};

	struct FSkeletalMeshMaterialSlotSpec
	{
		FString SlotName;
		FString ImportedSlotName;
		UMaterialInterface* MaterialInterface = nullptr;
		FString MaterialReference;
		TArray<FSkeletalMeshSectionAssignmentSpec> Sections;
	};

	struct FUnrealAssistantSkeletalMeshStructureStep
	{
		const FSkeletalMeshStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FSkeletalMeshSocketSpec> Sockets;
		TArray<FSkeletalMeshMaterialSlotSpec> MaterialSlots;
	};

	const FSkeletalMeshStructureRouteSpec SkeletalMeshStructureRouteSpecs[] = {
		{ TEXT("/sockets"), TEXT("sockets"), ESkeletalMeshStructureKind::Sockets },
		{ TEXT("/material_slots"), TEXT("material_slots"), ESkeletalMeshStructureKind::MaterialSlots }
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

	const FSkeletalMeshStructureRouteSpec* FindStructureRouteSpec(const FString& PatchPath)
	{
		const FString NormalizedPath = NormalizePatchPath(PatchPath);
		for (const FSkeletalMeshStructureRouteSpec& Spec : SkeletalMeshStructureRouteSpecs)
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
		const FString& Hint = SkeletalMeshStructurePatchHint)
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
		const FSkeletalMeshStructureRouteSpec& Spec)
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

	void CanonicalizeSockets(TArray<FSkeletalMeshSocketSpec>& Sockets)
	{
		Algo::Sort(Sockets, [](const FSkeletalMeshSocketSpec& Left, const FSkeletalMeshSocketSpec& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CanonicalizeSectionAssignments(TArray<FSkeletalMeshSectionAssignmentSpec>& Sections)
	{
		Algo::Sort(Sections, [](const FSkeletalMeshSectionAssignmentSpec& Left, const FSkeletalMeshSectionAssignmentSpec& Right)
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
			OutReason = TEXT("SkeletalMesh preview snapshot is missing the lods array.");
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
				OutReason = FString::Printf(TEXT("SkeletalMesh preview snapshot LOD entry %d is invalid."), EntryIndex);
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
				OutReason = FString::Printf(TEXT("SkeletalMesh preview snapshot LOD entry %d must provide non-negative integer index and section_count."), EntryIndex);
				return false;
			}

			for (const TPair<int32, int32>& Existing : CountsByLod)
			{
				if (Existing.Key == LodIndex)
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh preview snapshot contains duplicate LOD index %d."), LodIndex);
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

	bool ValidateMaterialSlotSectionCoverage(
		const TArray<int32>& LodSectionCounts,
		const TArray<FSkeletalMeshMaterialSlotSpec>& Slots,
		FString& OutReason)
	{
		int32 TotalSectionCount = 0;
		for (const int32 SectionCount : LodSectionCounts)
		{
			if (SectionCount < 0)
			{
				OutReason = TEXT("SkeletalMesh exact /material_slots received an invalid negative section count.");
				return false;
			}

			TotalSectionCount += SectionCount;
		}

		if (TotalSectionCount > 0 && Slots.IsEmpty())
		{
			OutReason = TEXT("SkeletalMesh exact /material_slots must provide at least one slot while the mesh still has render sections.");
			return false;
		}

		TSet<uint64> SeenSections;
		for (const FSkeletalMeshMaterialSlotSpec& Slot : Slots)
		{
			for (const FSkeletalMeshSectionAssignmentSpec& Section : Slot.Sections)
			{
				if (!LodSectionCounts.IsValidIndex(Section.LodIndex))
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots references missing LOD %d."), Section.LodIndex);
					return false;
				}

				if (Section.SectionIndex < 0 || Section.SectionIndex >= LodSectionCounts[Section.LodIndex])
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots references missing section [%d,%d]."), Section.LodIndex, Section.SectionIndex);
					return false;
				}

				const uint64 Key = (static_cast<uint64>(static_cast<uint32>(Section.LodIndex)) << 32) | static_cast<uint32>(Section.SectionIndex);
				if (SeenSections.Contains(Key))
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots assigns section [%d,%d] more than once."), Section.LodIndex, Section.SectionIndex);
					return false;
				}

				SeenSections.Add(Key);
			}
		}

		for (int32 LodIndex = 0; LodIndex < LodSectionCounts.Num(); ++LodIndex)
		{
			for (int32 SectionIndex = 0; SectionIndex < LodSectionCounts[LodIndex]; ++SectionIndex)
			{
				const uint64 Key = (static_cast<uint64>(static_cast<uint32>(LodIndex)) << 32) | static_cast<uint32>(SectionIndex);
				if (!SeenSections.Contains(Key))
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots must assign every current render section exactly once. Missing section [%d,%d]."), LodIndex, SectionIndex);
					return false;
				}
			}
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeSocketJsonValue(const FSkeletalMeshSocketSpec& Socket)
	{
		TSharedPtr<FJsonObject> SocketObject = MakeShared<FJsonObject>();
		SocketObject->SetStringField(TEXT("name"), Socket.Name);
		SocketObject->SetStringField(TEXT("bone_name"), Socket.BoneName);
		SocketObject->SetBoolField(TEXT("force_always_animated"), Socket.bForceAlwaysAnimated);

		TSharedPtr<FJsonObject> RelativeTransformObject = MakeShared<FJsonObject>();
		RelativeTransformObject->SetField(TEXT("location"), MakeVectorJsonValue(Socket.RelativeLocation));
		RelativeTransformObject->SetField(TEXT("rotation"), MakeRotatorJsonValue(Socket.RelativeRotation));
		RelativeTransformObject->SetField(TEXT("scale"), MakeVectorJsonValue(Socket.RelativeScale));
		SocketObject->SetObjectField(TEXT("relative_transform"), RelativeTransformObject);
		return MakeShared<FJsonValueObject>(SocketObject);
	}

	TSharedPtr<FJsonValue> MakeSocketsJsonValue(const TArray<FSkeletalMeshSocketSpec>& Sockets)
	{
		TArray<TSharedPtr<FJsonValue>> SocketValues;
		SocketValues.Reserve(Sockets.Num());
		for (const FSkeletalMeshSocketSpec& Socket : Sockets)
		{
			SocketValues.Add(MakeSocketJsonValue(Socket));
		}

		return MakeShared<FJsonValueArray>(SocketValues);
	}

	TSharedPtr<FJsonValue> MakeMaterialSlotsJsonValue(const TArray<FSkeletalMeshMaterialSlotSpec>& Slots)
	{
		TArray<TSharedPtr<FJsonValue>> SlotValues;
		SlotValues.Reserve(Slots.Num());
		for (const FSkeletalMeshMaterialSlotSpec& Slot : Slots)
		{
			TSharedPtr<FJsonObject> SlotObject = MakeShared<FJsonObject>();
			SlotObject->SetStringField(TEXT("slot_name"), Slot.SlotName);
			SlotObject->SetStringField(TEXT("imported_slot_name"), Slot.ImportedSlotName);
			SlotObject->SetStringField(TEXT("material"), Slot.MaterialReference);

			TArray<TSharedPtr<FJsonValue>> SectionValues;
			SectionValues.Reserve(Slot.Sections.Num());
			for (const FSkeletalMeshSectionAssignmentSpec& Section : Slot.Sections)
			{
				TSharedPtr<FJsonObject> SectionObject = MakeShared<FJsonObject>();
				SectionObject->SetNumberField(TEXT("lod_index"), Section.LodIndex);
				SectionObject->SetNumberField(TEXT("section_index"), Section.SectionIndex);
				SectionValues.Add(MakeShared<FJsonValueObject>(SectionObject));
			}

			SlotObject->SetArrayField(TEXT("sections"), SectionValues);
			SlotValues.Add(MakeShared<FJsonValueObject>(SlotObject));
		}

		return MakeShared<FJsonValueArray>(SlotValues);
	}

	bool TryBuildSocketsFromValue(
		USkeletalMesh* SkeletalMesh,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FSkeletalMeshSocketSpec>& OutSockets,
		FString& OutReason)
	{
		OutSockets.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("SkeletalMesh exact /sockets expects an array value.");
			return false;
		}

		TSet<FString> SeenSocketNames;
		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutSockets.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = ArrayValue[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> SocketObject = EntryValue->AsObject();
			const TSharedPtr<FJsonObject>* RelativeTransformObject = nullptr;
			const TSharedPtr<FJsonValue>* NameValue = SocketObject.IsValid() ? SocketObject->Values.Find(TEXT("name")) : nullptr;
			const TSharedPtr<FJsonValue>* BoneNameValue = SocketObject.IsValid() ? SocketObject->Values.Find(TEXT("bone_name")) : nullptr;
			const TSharedPtr<FJsonValue>* ForceAlwaysAnimatedValue = SocketObject.IsValid() ? SocketObject->Values.Find(TEXT("force_always_animated")) : nullptr;
			if (!SocketObject.IsValid()
				|| NameValue == nullptr
				|| BoneNameValue == nullptr
				|| ForceAlwaysAnimatedValue == nullptr
				|| !SocketObject->TryGetObjectField(TEXT("relative_transform"), RelativeTransformObject)
				|| RelativeTransformObject == nullptr)
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets entry %d must provide name, bone_name, force_always_animated, and relative_transform."), Index);
				return false;
			}

			FSkeletalMeshSocketSpec& Socket = OutSockets.AddDefaulted_GetRef();
			if (!TryReadString(*NameValue, Socket.Name) || !IsCanonicalNameValid(Socket.Name))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets entry %d must provide a non-empty string 'name'."), Index);
				return false;
			}

			if (!TryReadString(*BoneNameValue, Socket.BoneName) || !IsCanonicalNameValid(Socket.BoneName))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets entry '%s' must provide a non-empty string 'bone_name'."), *Socket.Name);
				return false;
			}

			if (!TryReadBool(*ForceAlwaysAnimatedValue, Socket.bForceAlwaysAnimated))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets entry '%s' must provide a boolean 'force_always_animated'."), *Socket.Name);
				return false;
			}

			FString ParseReason;
			if (!TryReadVectorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("location")), Socket.RelativeLocation, ParseReason)
				|| !TryReadRotatorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("rotation")), Socket.RelativeRotation, ParseReason)
				|| !TryReadVectorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("scale")), Socket.RelativeScale, ParseReason))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets entry '%s' has an invalid relative_transform. %s"), *Socket.Name, *ParseReason);
				return false;
			}

			if (SkeletalMesh == nullptr || SkeletalMesh->GetRefSkeleton().FindBoneIndex(FName(*Socket.BoneName)) == INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets entry '%s' references missing bone_name '%s'."), *Socket.Name, *Socket.BoneName);
				return false;
			}

			const FString SocketNameKey = Socket.Name.ToLower();
			if (SeenSocketNames.Contains(SocketNameKey))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /sockets cannot contain duplicate socket names. '%s' appears more than once."), *Socket.Name);
				return false;
			}

			SeenSocketNames.Add(SocketNameKey);
		}

		CanonicalizeSockets(OutSockets);
		return true;
	}

	bool TryBuildMaterialSlotsFromValue(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FSkeletalMeshMaterialSlotSpec>& OutSlots,
		FString& OutReason)
	{
		(void)AssetData;
		OutSlots.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("SkeletalMesh exact /material_slots expects an array value.");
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
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> SlotObject = EntryValue->AsObject();
			FSkeletalMeshMaterialSlotSpec& Slot = OutSlots.AddDefaulted_GetRef();
			if (!TryReadString(GetObjectFieldValue(SlotObject, TEXT("slot_name")), Slot.SlotName) || !IsCanonicalNameValid(Slot.SlotName))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots entry %d must provide a non-empty string 'slot_name'."), Index);
				return false;
			}

			const FString SlotNameKey = Slot.SlotName.ToLower();
			if (SeenSlotNames.Contains(SlotNameKey))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots cannot contain duplicate slot_name entries. '%s' appears more than once."), *Slot.SlotName);
				return false;
			}
			SeenSlotNames.Add(SlotNameKey);

			if (const TSharedPtr<FJsonValue>* ImportedSlotNameValue = SlotObject->Values.Find(TEXT("imported_slot_name")))
			{
				if (!TryReadString(*ImportedSlotNameValue, Slot.ImportedSlotName))
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots entry '%s' must provide a string 'imported_slot_name'."), *Slot.SlotName);
					return false;
				}
			}

			FString MaterialReferenceInput;
			if (!TryReadOptionalReferenceString(GetObjectFieldValue(SlotObject, TEXT("material")), MaterialReferenceInput))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots entry '%s' must provide a material reference string or null."), *Slot.SlotName);
				return false;
			}

			if (!TryResolveTypedReference<UMaterialInterface>(MaterialReferenceInput, Slot.MaterialInterface, Slot.MaterialReference, OutReason))
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots entry '%s' has an invalid material reference. %s"), *Slot.SlotName, *OutReason);
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>* SectionValues = nullptr;
			if (!SlotObject->TryGetArrayField(TEXT("sections"), SectionValues) || SectionValues == nullptr)
			{
				OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots entry '%s' must provide a sections array."), *Slot.SlotName);
				return false;
			}

			Slot.Sections.Reserve(SectionValues->Num());
			for (int32 SectionEntryIndex = 0; SectionEntryIndex < SectionValues->Num(); ++SectionEntryIndex)
			{
				const TSharedPtr<FJsonValue>& SectionEntryValue = (*SectionValues)[SectionEntryIndex];
				if (!SectionEntryValue.IsValid() || SectionEntryValue->Type != EJson::Object)
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots entry '%s' requires each sections entry to be an object."), *Slot.SlotName);
					return false;
				}

				const TSharedPtr<FJsonObject> SectionObject = SectionEntryValue->AsObject();
				FSkeletalMeshSectionAssignmentSpec& Section = Slot.Sections.AddDefaulted_GetRef();
				if (!TryReadFiniteInteger(GetObjectFieldValue(SectionObject, TEXT("lod_index")), Section.LodIndex)
					|| !TryReadFiniteInteger(GetObjectFieldValue(SectionObject, TEXT("section_index")), Section.SectionIndex)
					|| Section.LodIndex < 0
					|| Section.SectionIndex < 0)
				{
					OutReason = FString::Printf(TEXT("SkeletalMesh exact /material_slots entry '%s' requires non-negative integer lod_index and section_index values."), *Slot.SlotName);
					return false;
				}
			}

			CanonicalizeSectionAssignments(Slot.Sections);
		}

		return ValidateMaterialSlotSectionCoverage(LodSectionCounts, OutSlots, OutReason);
	}

	bool TryGetLiveLodSectionCounts(
		USkeletalMesh* SkeletalMesh,
		TArray<int32>& OutSectionCounts,
		FString& OutReason)
	{
		OutSectionCounts.Reset();
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		const FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
		if (ImportedModel == nullptr)
		{
			OutReason = TEXT("The live SkeletalMesh does not expose an imported model, so exact /material_slots is unavailable.");
			return false;
		}

		const int32 LODCount = SkeletalMesh->GetLODNum();
		OutSectionCounts.Reserve(LODCount);
		for (int32 LodIndex = 0; LodIndex < LODCount; ++LodIndex)
		{
			if (!ImportedModel->LODModels.IsValidIndex(LodIndex))
			{
				OutReason = FString::Printf(TEXT("The live SkeletalMesh imported model is missing LOD %d."), LodIndex);
				return false;
			}

			OutSectionCounts.Add(ImportedModel->LODModels[LodIndex].Sections.Num());
		}

		return true;
	}

	bool TryApplySockets(USkeletalMesh* SkeletalMesh, const TArray<FSkeletalMeshSocketSpec>& Sockets, FString& OutReason)
	{
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		TArray<TObjectPtr<USkeletalMeshSocket>>& MeshSockets = SkeletalMesh->GetMeshOnlySocketList();
		MeshSockets.Reset();
		for (const FSkeletalMeshSocketSpec& SocketSpec : Sockets)
		{
			if (SkeletalMesh->GetRefSkeleton().FindBoneIndex(FName(*SocketSpec.BoneName)) == INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Bone '%s' no longer exists on the live SkeletalMesh."), *SocketSpec.BoneName);
				return false;
			}

			USkeletalMeshSocket* NewSocket = NewObject<USkeletalMeshSocket>(SkeletalMesh, FName(*SocketSpec.Name), RF_Transactional);
			if (NewSocket == nullptr)
			{
				OutReason = FString::Printf(TEXT("Failed to allocate SkeletalMesh socket '%s'."), *SocketSpec.Name);
				return false;
			}

			NewSocket->SocketName = FName(*SocketSpec.Name);
			NewSocket->BoneName = FName(*SocketSpec.BoneName);
			NewSocket->bForceAlwaysAnimated = SocketSpec.bForceAlwaysAnimated;
			NewSocket->RelativeLocation = SocketSpec.RelativeLocation;
			NewSocket->RelativeRotation = SocketSpec.RelativeRotation;
			NewSocket->RelativeScale = SocketSpec.RelativeScale;
			MeshSockets.Add(NewSocket);
		}

		return true;
	}

	const FSkeletalMaterial* FindPreservedMaterial(
		const TArray<FSkeletalMaterial>& ExistingMaterials,
		const FSkeletalMeshMaterialSlotSpec& Slot,
		int32 FallbackIndex)
	{
		auto TryFindUniqueMatch = [&ExistingMaterials](TFunctionRef<bool(const FSkeletalMaterial&)> Predicate) -> const FSkeletalMaterial*
		{
			const FSkeletalMaterial* Match = nullptr;
			for (const FSkeletalMaterial& Material : ExistingMaterials)
			{
				if (!Predicate(Material))
				{
					continue;
				}

				if (Match != nullptr)
				{
					return nullptr;
				}

				Match = &Material;
			}

			return Match;
		};

		if (const FSkeletalMaterial* Match = TryFindUniqueMatch([&Slot](const FSkeletalMaterial& Material)
		{
			return Material.MaterialSlotName.ToString().Equals(Slot.SlotName, ESearchCase::IgnoreCase);
		}))
		{
			return Match;
		}

#if WITH_EDITORONLY_DATA
		if (!Slot.ImportedSlotName.IsEmpty())
		{
			if (const FSkeletalMaterial* Match = TryFindUniqueMatch([&Slot](const FSkeletalMaterial& Material)
			{
				return Material.ImportedMaterialSlotName.ToString().Equals(Slot.ImportedSlotName, ESearchCase::IgnoreCase);
			}))
			{
				return Match;
			}
		}
#endif

		return ExistingMaterials.IsValidIndex(FallbackIndex) ? &ExistingMaterials[FallbackIndex] : nullptr;
	}

	bool TryApplyMaterialSlots(USkeletalMesh* SkeletalMesh, const TArray<FSkeletalMeshMaterialSlotSpec>& MaterialSlots, FString& OutReason)
	{
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		TArray<int32> LiveSectionCounts;
		if (!TryGetLiveLodSectionCounts(SkeletalMesh, LiveSectionCounts, OutReason))
		{
			return false;
		}

		if (!ValidateMaterialSlotSectionCoverage(LiveSectionCounts, MaterialSlots, OutReason))
		{
			return false;
		}

		const FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
		if (ImportedModel == nullptr)
		{
			OutReason = TEXT("The live SkeletalMesh no longer exposes an imported model.");
			return false;
		}

		TMap<uint64, int32> SectionToMaterialIndex;
		for (int32 MaterialIndex = 0; MaterialIndex < MaterialSlots.Num(); ++MaterialIndex)
		{
			for (const FSkeletalMeshSectionAssignmentSpec& Section : MaterialSlots[MaterialIndex].Sections)
			{
				const uint64 Key = (static_cast<uint64>(static_cast<uint32>(Section.LodIndex)) << 32) | static_cast<uint32>(Section.SectionIndex);
				SectionToMaterialIndex.Add(Key, MaterialIndex);
			}
		}

		const TArray<FSkeletalMaterial> ExistingMaterials = SkeletalMesh->GetMaterials();
		TArray<FSkeletalMaterial> NewMaterials;
		NewMaterials.Reserve(MaterialSlots.Num());
		for (int32 MaterialIndex = 0; MaterialIndex < MaterialSlots.Num(); ++MaterialIndex)
		{
			const FSkeletalMeshMaterialSlotSpec& Slot = MaterialSlots[MaterialIndex];
			FSkeletalMaterial& Material = NewMaterials.AddDefaulted_GetRef();
			if (const FSkeletalMaterial* PreservedMaterial = FindPreservedMaterial(ExistingMaterials, Slot, MaterialIndex))
			{
				Material = *PreservedMaterial;
			}

			Material.MaterialInterface = Slot.MaterialInterface;
			Material.MaterialSlotName = FName(*Slot.SlotName);
#if WITH_EDITORONLY_DATA
			Material.ImportedMaterialSlotName = FName(*Slot.ImportedSlotName);
#endif
		}

		SkeletalMesh->SetMaterials(NewMaterials);

		for (int32 LodIndex = 0; LodIndex < LiveSectionCounts.Num(); ++LodIndex)
		{
			if (!ImportedModel->LODModels.IsValidIndex(LodIndex))
			{
				OutReason = FString::Printf(TEXT("The live SkeletalMesh imported model is missing LOD %d."), LodIndex);
				return false;
			}

			FSkeletalMeshLODInfo* LODInfo = SkeletalMesh->GetLODInfo(LodIndex);
			if (LODInfo == nullptr)
			{
				OutReason = FString::Printf(TEXT("The live SkeletalMesh is missing editable LOD info for LOD %d."), LodIndex);
				return false;
			}

			LODInfo->LODMaterialMap.Init(INDEX_NONE, LiveSectionCounts[LodIndex]);
			for (int32 SectionIndex = 0; SectionIndex < LiveSectionCounts[LodIndex]; ++SectionIndex)
			{
				const uint64 Key = (static_cast<uint64>(static_cast<uint32>(LodIndex)) << 32) | static_cast<uint32>(SectionIndex);
				const int32* MaterialIndex = SectionToMaterialIndex.Find(Key);
				if (MaterialIndex == nullptr || !NewMaterials.IsValidIndex(*MaterialIndex))
				{
					OutReason = FString::Printf(TEXT("Missing live section assignment for [%d,%d]."), LodIndex, SectionIndex);
					return false;
				}

				const int32 ImportedMaterialIndex = ImportedModel->LODModels[LodIndex].Sections[SectionIndex].MaterialIndex;
				if (ImportedMaterialIndex != *MaterialIndex)
				{
					LODInfo->LODMaterialMap[SectionIndex] = *MaterialIndex;
				}
			}
		}

		SkeletalMesh->ValidateAllLodMaterialIndexes();
		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantSkeletalMeshStructureStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("Preview snapshot is invalid.");
			return false;
		}

		Snapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));

		if (Step.RouteSpec->Kind == ESkeletalMeshStructureKind::Sockets || Step.RouteSpec->Kind == ESkeletalMeshStructureKind::MaterialSlots)
		{
			TSharedPtr<FJsonObject> DefaultsObject;
			if (!TryGetObjectField(Snapshot, TEXT("defaults"), DefaultsObject))
			{
				OutReason = TEXT("SkeletalMesh preview snapshot is missing the defaults object.");
				return false;
			}

			if (Step.RouteSpec->Kind == ESkeletalMeshStructureKind::Sockets)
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
		const TArray<FUnrealAssistantSkeletalMeshStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantSkeletalMeshStructureStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromStructureSteps(
		const TArray<FUnrealAssistantSkeletalMeshStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantSkeletalMeshStructureStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.RouteSpec->Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool TryApplyStructureSteps(
		USkeletalMesh* SkeletalMesh,
		const TArray<FUnrealAssistantSkeletalMeshStructureStep>& Steps,
		FString& OutReason)
	{
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		SkeletalMesh->Modify();
		SkeletalMesh->PreEditChange(nullptr);

		for (const FUnrealAssistantSkeletalMeshStructureStep& Step : Steps)
		{
			switch (Step.RouteSpec->Kind)
			{
			case ESkeletalMeshStructureKind::Sockets:
				if (!TryApplySockets(SkeletalMesh, Step.Sockets, OutReason))
				{
					return false;
				}
				break;

			case ESkeletalMeshStructureKind::MaterialSlots:
				if (!TryApplyMaterialSlots(SkeletalMesh, Step.MaterialSlots, OutReason))
				{
					return false;
				}
				break;
			}
		}

		SkeletalMesh->PostEditChange();
		SkeletalMesh->MarkPackageDirty();
		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		USkeletalMesh* SkeletalMesh,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantSkeletalMeshStructureStep>& OutSteps,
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
					FString::Printf(TEXT("SkeletalMesh exact structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenRoutes.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("SkeletalMesh exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FSkeletalMeshStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("SkeletalMesh exact structure routes currently support only /sockets and /material_slots."),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FUnrealAssistantSkeletalMeshStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			switch (RouteSpec->Kind)
			{
			case ESkeletalMeshStructureKind::Sockets:
				if (!TryBuildSocketsFromValue(SkeletalMesh, Operation.Value, Step.Sockets, ParseReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
				Step.NewValue = MakeSocketsJsonValue(Step.Sockets);
				break;

			case ESkeletalMeshStructureKind::MaterialSlots:
				if (!TryBuildMaterialSlotsFromValue(AssetData, BeforeSnapshot, Operation.Value, Step.MaterialSlots, ParseReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
				Step.NewValue = MakeMaterialSlotsJsonValue(Step.MaterialSlots);
				break;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current SkeletalMesh structure and was skipped."), *NormalizedPath));
				continue;
			}

			SeenRoutes.Add(NormalizedPath);
			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		USkeletalMesh* SkeletalMesh,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, SkeletalMesh, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantSkeletalMeshStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, SkeletalMesh, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("SkeletalMesh assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save SkeletalMesh assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective SkeletalMesh changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(SkeletalMesh, StructureSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(SkeletalMesh, TEXT("SkeletalMesh"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("SkeletalMesh auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, SkeletalMesh, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live SkeletalMesh result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool UnrealAssistant::SkeletalMeshStructure::HasExactStructureRoute(const FString& PatchPath)
{
	return FindStructureRouteSpec(PatchPath) != nullptr;
}

const TCHAR* UnrealAssistant::SkeletalMeshStructure::GetStructurePatchHint()
{
	return SkeletalMeshStructurePatchHint;
}

bool UnrealAssistant::SkeletalMeshStructure::ExecutePatch(
	const FAssetData& AssetData,
	USkeletalMesh* SkeletalMesh,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecuteStructurePatchInternal(AssetData, SkeletalMesh, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
