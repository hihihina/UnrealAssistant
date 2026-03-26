#include "Animation/UnrealAssistantSkeletonStructureWriter.h"

#include "Algo/Sort.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* SkeletonStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /sockets, /virtual_bones, /animation_notifies, or /compatible_skeletons block. Do not mix these exact Layer 2 routes with Skeleton Layer 1 /sockets/<socket>/... routes.");

	enum class ESkeletonStructureKind : uint8
	{
		Sockets,
		VirtualBones,
		AnimationNotifies,
		CompatibleSkeletons
	};

	struct FSkeletonStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ContainerField;
		ESkeletonStructureKind Kind;
	};

	struct FUnrealAssistantSkeletonSocketSpec
	{
		FString Name;
		FString BoneName;
		bool bForceAlwaysAnimated = false;
		FVector RelativeLocation = FVector::ZeroVector;
		FRotator RelativeRotation = FRotator::ZeroRotator;
		FVector RelativeScale = FVector(1.0f, 1.0f, 1.0f);
	};

	struct FUnrealAssistantSkeletonVirtualBoneSpec
	{
		FString Name;
		FString SourceBone;
		FString TargetBone;
	};

	struct FUnrealAssistantSkeletonCompatibleSkeletonSpec
	{
		FString AssetPath;
		TSoftObjectPtr<USkeleton> SoftReference;
	};

	struct FUnrealAssistantSkeletonBonePreviewSpec
	{
		FString Name;
		FString Parent;
	};

	struct FUnrealAssistantSkeletonStructureStep
	{
		const FSkeletonStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantSkeletonSocketSpec> Sockets;
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec> VirtualBones;
		TArray<FString> AnimationNotifies;
		TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec> CompatibleSkeletons;
	};

	const FSkeletonStructureRouteSpec SkeletonStructureRouteSpecs[] = {
		{ TEXT("/sockets"), TEXT("sockets"), ESkeletonStructureKind::Sockets },
		{ TEXT("/virtual_bones"), TEXT("virtual_bones"), ESkeletonStructureKind::VirtualBones },
		{ TEXT("/animation_notifies"), TEXT("animation_notifies"), ESkeletonStructureKind::AnimationNotifies },
		{ TEXT("/compatible_skeletons"), TEXT("compatible_skeletons"), ESkeletonStructureKind::CompatibleSkeletons }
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

	const FSkeletonStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FSkeletonStructureRouteSpec& Spec : SkeletonStructureRouteSpecs)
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
		const FString& Hint = SkeletonStructurePatchHint)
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

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FSkeletonStructureRouteSpec& Spec)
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

	bool IsCanonicalNameValid(const FString& Name)
	{
		const FString TrimmedName = Name.TrimStartAndEnd();
		if (TrimmedName.IsEmpty())
		{
			return false;
		}

		return FName(*TrimmedName) != NAME_None;
	}

	void CanonicalizeSockets(TArray<FUnrealAssistantSkeletonSocketSpec>& Sockets)
	{
		Algo::Sort(Sockets, [](const FUnrealAssistantSkeletonSocketSpec& Left, const FUnrealAssistantSkeletonSocketSpec& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CanonicalizeVirtualBones(TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& VirtualBones)
	{
		Algo::Sort(VirtualBones, [](const FUnrealAssistantSkeletonVirtualBoneSpec& Left, const FUnrealAssistantSkeletonVirtualBoneSpec& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CanonicalizeAnimationNotifies(TArray<FString>& AnimationNotifies)
	{
		Algo::Sort(AnimationNotifies, [](const FString& Left, const FString& Right)
		{
			return Left < Right;
		});
	}

	void CanonicalizeCompatibleSkeletons(TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& CompatibleSkeletons)
	{
		Algo::Sort(CompatibleSkeletons, [](const FUnrealAssistantSkeletonCompatibleSkeletonSpec& Left, const FUnrealAssistantSkeletonCompatibleSkeletonSpec& Right)
		{
			return Left.AssetPath < Right.AssetPath;
		});
	}

	bool AreSocketSpecsEquivalent(
		const TArray<FUnrealAssistantSkeletonSocketSpec>& LeftSockets,
		const TArray<FUnrealAssistantSkeletonSocketSpec>& RightSockets)
	{
		if (LeftSockets.Num() != RightSockets.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftSockets.Num(); ++Index)
		{
			const FUnrealAssistantSkeletonSocketSpec& Left = LeftSockets[Index];
			const FUnrealAssistantSkeletonSocketSpec& Right = RightSockets[Index];
			if (!Left.Name.Equals(Right.Name, ESearchCase::CaseSensitive)
				|| !Left.BoneName.Equals(Right.BoneName, ESearchCase::CaseSensitive)
				|| Left.bForceAlwaysAnimated != Right.bForceAlwaysAnimated
				|| !Left.RelativeLocation.Equals(Right.RelativeLocation, KINDA_SMALL_NUMBER)
				|| !Left.RelativeRotation.Equals(Right.RelativeRotation, KINDA_SMALL_NUMBER)
				|| !Left.RelativeScale.Equals(Right.RelativeScale, KINDA_SMALL_NUMBER))
			{
				return false;
			}
		}

		return true;
	}

	bool AreVirtualBoneSpecsEquivalent(
		const TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& LeftVirtualBones,
		const TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& RightVirtualBones)
	{
		if (LeftVirtualBones.Num() != RightVirtualBones.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftVirtualBones.Num(); ++Index)
		{
			const FUnrealAssistantSkeletonVirtualBoneSpec& Left = LeftVirtualBones[Index];
			const FUnrealAssistantSkeletonVirtualBoneSpec& Right = RightVirtualBones[Index];
			if (!Left.Name.Equals(Right.Name, ESearchCase::CaseSensitive)
				|| !Left.SourceBone.Equals(Right.SourceBone, ESearchCase::CaseSensitive)
				|| !Left.TargetBone.Equals(Right.TargetBone, ESearchCase::CaseSensitive))
			{
				return false;
			}
		}

		return true;
	}

	bool AreStringArraysEquivalent(const TArray<FString>& LeftStrings, const TArray<FString>& RightStrings)
	{
		if (LeftStrings.Num() != RightStrings.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftStrings.Num(); ++Index)
		{
			if (!LeftStrings[Index].Equals(RightStrings[Index], ESearchCase::CaseSensitive))
			{
				return false;
			}
		}

		return true;
	}

	bool AreCompatibleSkeletonSpecsEquivalent(
		const TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& LeftCompatibleSkeletons,
		const TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& RightCompatibleSkeletons)
	{
		if (LeftCompatibleSkeletons.Num() != RightCompatibleSkeletons.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftCompatibleSkeletons.Num(); ++Index)
		{
			if (!LeftCompatibleSkeletons[Index].AssetPath.Equals(RightCompatibleSkeletons[Index].AssetPath, ESearchCase::CaseSensitive))
			{
				return false;
			}
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeSocketJsonValue(const FUnrealAssistantSkeletonSocketSpec& Socket)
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

	TSharedPtr<FJsonValue> MakeSocketsJsonValue(const TArray<FUnrealAssistantSkeletonSocketSpec>& Sockets)
	{
		TArray<TSharedPtr<FJsonValue>> SocketValues;
		SocketValues.Reserve(Sockets.Num());
		for (const FUnrealAssistantSkeletonSocketSpec& Socket : Sockets)
		{
			SocketValues.Add(MakeSocketJsonValue(Socket));
		}

		return MakeShared<FJsonValueArray>(SocketValues);
	}

	TSharedPtr<FJsonValue> MakeVirtualBoneJsonValue(const FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone)
	{
		TSharedPtr<FJsonObject> VirtualBoneObject = MakeShared<FJsonObject>();
		VirtualBoneObject->SetStringField(TEXT("name"), VirtualBone.Name);
		VirtualBoneObject->SetStringField(TEXT("source_bone"), VirtualBone.SourceBone);
		VirtualBoneObject->SetStringField(TEXT("target_bone"), VirtualBone.TargetBone);
		return MakeShared<FJsonValueObject>(VirtualBoneObject);
	}

	TSharedPtr<FJsonValue> MakeVirtualBonesJsonValue(const TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& VirtualBones)
	{
		TArray<TSharedPtr<FJsonValue>> VirtualBoneValues;
		VirtualBoneValues.Reserve(VirtualBones.Num());
		for (const FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone : VirtualBones)
		{
			VirtualBoneValues.Add(MakeVirtualBoneJsonValue(VirtualBone));
		}

		return MakeShared<FJsonValueArray>(VirtualBoneValues);
	}

	TSharedPtr<FJsonValue> MakeStringArrayJsonValue(const TArray<FString>& Strings)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Strings.Num());
		for (const FString& Value : Strings)
		{
			Values.Add(MakeShared<FJsonValueString>(Value));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	TSharedPtr<FJsonValue> MakeCompatibleSkeletonsJsonValue(const TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& CompatibleSkeletons)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(CompatibleSkeletons.Num());
		for (const FUnrealAssistantSkeletonCompatibleSkeletonSpec& CompatibleSkeleton : CompatibleSkeletons)
		{
			Values.Add(MakeShared<FJsonValueString>(CompatibleSkeleton.AssetPath));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	TSharedPtr<FJsonValue> MakeBoneJsonValue(const FUnrealAssistantSkeletonBonePreviewSpec& Bone)
	{
		TSharedPtr<FJsonObject> BoneObject = MakeShared<FJsonObject>();
		BoneObject->SetStringField(TEXT("name"), Bone.Name);
		BoneObject->SetStringField(TEXT("parent"), Bone.Parent);
		return MakeShared<FJsonValueObject>(BoneObject);
	}

	TSharedPtr<FJsonValue> MakeBonesJsonValue(const TArray<FUnrealAssistantSkeletonBonePreviewSpec>& Bones)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Bones.Num());
		for (const FUnrealAssistantSkeletonBonePreviewSpec& Bone : Bones)
		{
			Values.Add(MakeBoneJsonValue(Bone));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	bool TryReadSocketSpecsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantSkeletonSocketSpec>& OutSockets)
	{
		OutSockets.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutSockets.Reserve(ArrayValue.Num());
		for (const TSharedPtr<FJsonValue>& EntryValue : ArrayValue)
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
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
				return false;
			}

			FUnrealAssistantSkeletonSocketSpec& Socket = OutSockets.AddDefaulted_GetRef();
			FString ParseReason;
			if (!TryReadString(*NameValue, Socket.Name)
				|| !TryReadString(*BoneNameValue, Socket.BoneName)
				|| !TryReadBool(*ForceAlwaysAnimatedValue, Socket.bForceAlwaysAnimated)
				|| !TryReadVectorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("location")), Socket.RelativeLocation, ParseReason)
				|| !TryReadRotatorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("rotation")), Socket.RelativeRotation, ParseReason)
				|| !TryReadVectorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("scale")), Socket.RelativeScale, ParseReason))
			{
				return false;
			}
		}

		CanonicalizeSockets(OutSockets);
		return true;
	}

	bool TryReadVirtualBoneSpecsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& OutVirtualBones)
	{
		OutVirtualBones.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutVirtualBones.Reserve(ArrayValue.Num());
		for (const TSharedPtr<FJsonValue>& EntryValue : ArrayValue)
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				return false;
			}

			const TSharedPtr<FJsonObject> VirtualBoneObject = EntryValue->AsObject();
			const TSharedPtr<FJsonValue>* NameValue = VirtualBoneObject.IsValid() ? VirtualBoneObject->Values.Find(TEXT("name")) : nullptr;
			const TSharedPtr<FJsonValue>* SourceBoneValue = VirtualBoneObject.IsValid() ? VirtualBoneObject->Values.Find(TEXT("source_bone")) : nullptr;
			const TSharedPtr<FJsonValue>* TargetBoneValue = VirtualBoneObject.IsValid() ? VirtualBoneObject->Values.Find(TEXT("target_bone")) : nullptr;
			if (!VirtualBoneObject.IsValid()
				|| NameValue == nullptr
				|| SourceBoneValue == nullptr
				|| TargetBoneValue == nullptr)
			{
				return false;
			}

			FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone = OutVirtualBones.AddDefaulted_GetRef();
			if (!TryReadString(*NameValue, VirtualBone.Name)
				|| !TryReadString(*SourceBoneValue, VirtualBone.SourceBone)
				|| !TryReadString(*TargetBoneValue, VirtualBone.TargetBone))
			{
				return false;
			}
		}

		CanonicalizeVirtualBones(OutVirtualBones);
		return true;
	}

	bool TryReadStringArrayFromSnapshotValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FString>& OutStrings)
	{
		OutStrings.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutStrings.Reserve(ArrayValue.Num());
		for (const TSharedPtr<FJsonValue>& EntryValue : ArrayValue)
		{
			FString StringValue;
			if (!TryReadString(EntryValue, StringValue))
			{
				return false;
			}

			OutStrings.Add(StringValue);
		}

		CanonicalizeAnimationNotifies(OutStrings);
		return true;
	}

	bool TryReadCompatibleSkeletonSpecsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& OutCompatibleSkeletons)
	{
		OutCompatibleSkeletons.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutCompatibleSkeletons.Reserve(ArrayValue.Num());
		for (const TSharedPtr<FJsonValue>& EntryValue : ArrayValue)
		{
			FString AssetPath;
			if (!TryReadString(EntryValue, AssetPath))
			{
				return false;
			}

			OutCompatibleSkeletons.Add({ AssetPath, nullptr });
		}

		CanonicalizeCompatibleSkeletons(OutCompatibleSkeletons);
		return true;
	}

	bool TryReadBonesFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		TArray<FUnrealAssistantSkeletonBonePreviewSpec>& OutBones,
		FString& OutReason)
	{
		OutBones.Reset();

		const TArray<TSharedPtr<FJsonValue>>* BoneValues = nullptr;
		if (!Snapshot.IsValid() || !Snapshot->TryGetArrayField(TEXT("bones"), BoneValues) || BoneValues == nullptr)
		{
			OutReason = TEXT("Skeleton preview snapshot is missing a valid bones array.");
			return false;
		}

		OutBones.Reserve(BoneValues->Num());
		for (int32 Index = 0; Index < BoneValues->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = (*BoneValues)[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Skeleton preview snapshot bones entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> BoneObject = EntryValue->AsObject();
			const TSharedPtr<FJsonValue>* NameValue = BoneObject.IsValid() ? BoneObject->Values.Find(TEXT("name")) : nullptr;
			const TSharedPtr<FJsonValue>* ParentValue = BoneObject.IsValid() ? BoneObject->Values.Find(TEXT("parent")) : nullptr;
			if (!BoneObject.IsValid() || NameValue == nullptr || ParentValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Skeleton preview snapshot bones entry %d must provide name and parent."), Index);
				return false;
			}

			FUnrealAssistantSkeletonBonePreviewSpec& Bone = OutBones.AddDefaulted_GetRef();
			if (!TryReadString(*NameValue, Bone.Name) || !TryReadString(*ParentValue, Bone.Parent))
			{
				OutReason = FString::Printf(TEXT("Skeleton preview snapshot bones entry %d must provide string name and parent values."), Index);
				return false;
			}
		}

		return true;
	}

	bool TryLoadSkeletonReference(
		const FAssetData& AssetData,
		const FString& InputReference,
		FUnrealAssistantSkeletonCompatibleSkeletonSpec& OutSpec,
		FString& OutReason)
	{
		OutSpec = {};

		FString Candidate = InputReference;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			OutReason = TEXT("Skeleton exact /compatible_skeletons requires non-empty skeleton references.");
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

		USkeleton* ResolvedSkeleton = FindObject<USkeleton>(nullptr, *ObjectPath);
		if (ResolvedSkeleton == nullptr)
		{
			FString LoadPath = ObjectPath;
			if (!TryNormalizeToObjectPath(Candidate, LoadPath))
			{
				LoadPath = Candidate;
			}

			ResolvedSkeleton = LoadObject<USkeleton>(nullptr, *LoadPath);
		}

		if (ResolvedSkeleton == nullptr)
		{
			OutReason = FString::Printf(TEXT("Compatible Skeleton reference '%s' could not be loaded as a Skeleton asset."), *Candidate);
			return false;
		}

		const FString StablePackageName = ResolvedSkeleton->GetOutermost()->GetName();
		if (StablePackageName.Equals(AssetData.PackageName.ToString(), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Skeleton exact /compatible_skeletons cannot reference the target Skeleton itself.");
			return false;
		}

		OutSpec.AssetPath = ResolvedSkeleton->GetPathName();
		OutSpec.SoftReference = ResolvedSkeleton;
		return true;
	}

	bool TryBuildSocketsFromValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantSkeletonSocketSpec>& OutSockets,
		FString& OutReason)
	{
		OutSockets.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("Skeleton exact /sockets expects an array value.");
			return false;
		}

		TSet<FName> SeenSocketNames;
		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutSockets.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = ArrayValue[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets requires each array entry to be an object. Entry %d is invalid."), Index);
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
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets entry %d must provide name, bone_name, force_always_animated, and relative_transform."), Index);
				return false;
			}

			FUnrealAssistantSkeletonSocketSpec& Socket = OutSockets.AddDefaulted_GetRef();
			if (!TryReadString(*NameValue, Socket.Name) || !IsCanonicalNameValid(Socket.Name))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets entry %d must provide a non-empty string 'name'."), Index);
				return false;
			}

			if (!TryReadString(*BoneNameValue, Socket.BoneName) || !IsCanonicalNameValid(Socket.BoneName))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets entry '%s' must provide a non-empty string 'bone_name'."), *Socket.Name);
				return false;
			}

			if (!TryReadBool(*ForceAlwaysAnimatedValue, Socket.bForceAlwaysAnimated))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets entry '%s' must provide a boolean 'force_always_animated'."), *Socket.Name);
				return false;
			}

			FString ParseReason;
			if (!TryReadVectorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("location")), Socket.RelativeLocation, ParseReason)
				|| !TryReadRotatorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("rotation")), Socket.RelativeRotation, ParseReason)
				|| !TryReadVectorValue(GetObjectFieldValue(*RelativeTransformObject, TEXT("scale")), Socket.RelativeScale, ParseReason))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets entry '%s' has an invalid relative_transform. %s"), *Socket.Name, *ParseReason);
				return false;
			}

			const FName SocketName(*Socket.Name);
			if (SeenSocketNames.Contains(SocketName))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets cannot contain duplicate socket names. '%s' appears more than once."), *Socket.Name);
				return false;
			}

			SeenSocketNames.Add(SocketName);
		}

		CanonicalizeSockets(OutSockets);
		return true;
	}

	bool TryBuildVirtualBonesFromValue(
		USkeleton* Skeleton,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& OutVirtualBones,
		FString& OutReason)
	{
		OutVirtualBones.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("Skeleton exact /virtual_bones expects an array value.");
			return false;
		}

		TSet<FName> SeenVirtualBoneNames;
		TSet<FName> CurrentVirtualBoneNames;
		if (Skeleton != nullptr)
		{
			for (const FVirtualBone& VirtualBone : Skeleton->GetVirtualBones())
			{
				CurrentVirtualBoneNames.Add(VirtualBone.VirtualBoneName);
			}
		}

		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutVirtualBones.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = ArrayValue[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> VirtualBoneObject = EntryValue->AsObject();
			const TSharedPtr<FJsonValue>* NameValue = VirtualBoneObject.IsValid() ? VirtualBoneObject->Values.Find(TEXT("name")) : nullptr;
			const TSharedPtr<FJsonValue>* SourceBoneValue = VirtualBoneObject.IsValid() ? VirtualBoneObject->Values.Find(TEXT("source_bone")) : nullptr;
			const TSharedPtr<FJsonValue>* TargetBoneValue = VirtualBoneObject.IsValid() ? VirtualBoneObject->Values.Find(TEXT("target_bone")) : nullptr;
			if (!VirtualBoneObject.IsValid() || NameValue == nullptr || SourceBoneValue == nullptr || TargetBoneValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry %d must provide name, source_bone, and target_bone."), Index);
				return false;
			}

			FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone = OutVirtualBones.AddDefaulted_GetRef();
			if (!TryReadString(*NameValue, VirtualBone.Name) || !IsCanonicalNameValid(VirtualBone.Name))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry %d must provide a non-empty string 'name'."), Index);
				return false;
			}

			if (!VirtualBoneNameHelpers::CheckVirtualBonePrefix(VirtualBone.Name))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry '%s' must preserve the exported 'VB ' name prefix."), *VirtualBone.Name);
				return false;
			}

			if (!TryReadString(*SourceBoneValue, VirtualBone.SourceBone)
				|| !IsCanonicalNameValid(VirtualBone.SourceBone)
				|| !TryReadString(*TargetBoneValue, VirtualBone.TargetBone)
				|| !IsCanonicalNameValid(VirtualBone.TargetBone))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry '%s' must provide non-empty source_bone and target_bone strings."), *VirtualBone.Name);
				return false;
			}

			if (VirtualBone.SourceBone.Equals(VirtualBone.TargetBone, ESearchCase::IgnoreCase))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry '%s' must use different source_bone and target_bone values."), *VirtualBone.Name);
				return false;
			}

			if (Skeleton == nullptr
				|| Skeleton->GetReferenceSkeleton().FindBoneIndex(FName(*VirtualBone.SourceBone)) == INDEX_NONE
				|| Skeleton->GetReferenceSkeleton().FindBoneIndex(FName(*VirtualBone.TargetBone)) == INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry '%s' must reference existing non-virtual bones on the live Skeleton."), *VirtualBone.Name);
				return false;
			}

			const FName VirtualBoneName(*VirtualBone.Name);
			if (SeenVirtualBoneNames.Contains(VirtualBoneName))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones cannot contain duplicate virtual bone names. '%s' appears more than once."), *VirtualBone.Name);
				return false;
			}

			if (Skeleton != nullptr
				&& Skeleton->GetReferenceSkeleton().FindBoneIndex(VirtualBoneName) != INDEX_NONE
				&& !CurrentVirtualBoneNames.Contains(VirtualBoneName))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry '%s' conflicts with an existing non-virtual bone name."), *VirtualBone.Name);
				return false;
			}

			SeenVirtualBoneNames.Add(VirtualBoneName);
		}

		CanonicalizeVirtualBones(OutVirtualBones);
		return true;
	}

	bool TryBuildAnimationNotifiesFromValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FString>& OutAnimationNotifies,
		FString& OutReason)
	{
		OutAnimationNotifies.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("Skeleton exact /animation_notifies expects an array value.");
			return false;
		}

		TSet<FName> SeenNotifyNames;
		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutAnimationNotifies.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			FString NotifyName;
			if (!TryReadString(ArrayValue[Index], NotifyName) || !IsCanonicalNameValid(NotifyName))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /animation_notifies entry %d must be a non-empty string."), Index);
				return false;
			}

			const FName NotifyFName(*NotifyName);
			if (SeenNotifyNames.Contains(NotifyFName))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /animation_notifies cannot contain duplicate names. '%s' appears more than once."), *NotifyName);
				return false;
			}

			SeenNotifyNames.Add(NotifyFName);
			OutAnimationNotifies.Add(NotifyName);
		}

		CanonicalizeAnimationNotifies(OutAnimationNotifies);
		return true;
	}

	bool TryBuildCompatibleSkeletonsFromValue(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& OutCompatibleSkeletons,
		FString& OutReason)
	{
		OutCompatibleSkeletons.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("Skeleton exact /compatible_skeletons expects an array value.");
			return false;
		}

		TSet<FString> SeenCompatibleSkeletons;
		const TArray<TSharedPtr<FJsonValue>>& ArrayValue = Value->AsArray();
		OutCompatibleSkeletons.Reserve(ArrayValue.Num());
		for (int32 Index = 0; Index < ArrayValue.Num(); ++Index)
		{
			FString InputReference;
			if (!TryReadString(ArrayValue[Index], InputReference))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /compatible_skeletons entry %d must be a string skeleton reference."), Index);
				return false;
			}

			FUnrealAssistantSkeletonCompatibleSkeletonSpec& CompatibleSkeleton = OutCompatibleSkeletons.AddDefaulted_GetRef();
			if (!TryLoadSkeletonReference(AssetData, InputReference, CompatibleSkeleton, OutReason))
			{
				return false;
			}

			if (SeenCompatibleSkeletons.Contains(CompatibleSkeleton.AssetPath))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /compatible_skeletons cannot contain duplicate asset paths. '%s' appears more than once."), *CompatibleSkeleton.AssetPath);
				return false;
			}

			SeenCompatibleSkeletons.Add(CompatibleSkeleton.AssetPath);
		}

		CanonicalizeCompatibleSkeletons(OutCompatibleSkeletons);
		return true;
	}

	bool TryExtractCurrentFinalState(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		TArray<FUnrealAssistantSkeletonSocketSpec>& OutSockets,
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& OutVirtualBones,
		TArray<FString>& OutAnimationNotifies,
		TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& OutCompatibleSkeletons,
		FString& OutReason)
	{
		const FSkeletonStructureRouteSpec* SocketsSpec = FindStructureRouteSpec(TEXT("/sockets"));
		const FSkeletonStructureRouteSpec* VirtualBonesSpec = FindStructureRouteSpec(TEXT("/virtual_bones"));
		const FSkeletonStructureRouteSpec* AnimationNotifiesSpec = FindStructureRouteSpec(TEXT("/animation_notifies"));
		const FSkeletonStructureRouteSpec* CompatibleSkeletonsSpec = FindStructureRouteSpec(TEXT("/compatible_skeletons"));
		if (SocketsSpec == nullptr || VirtualBonesSpec == nullptr || AnimationNotifiesSpec == nullptr || CompatibleSkeletonsSpec == nullptr)
		{
			OutReason = TEXT("Skeleton structure route metadata is incomplete.");
			return false;
		}

		if (!TryReadSocketSpecsFromSnapshotValue(GetCurrentStructureValue(BeforeSnapshot, *SocketsSpec), OutSockets))
		{
			OutReason = TEXT("Skeleton preview snapshot is missing a valid sockets array.");
			return false;
		}

		if (!TryReadVirtualBoneSpecsFromSnapshotValue(GetCurrentStructureValue(BeforeSnapshot, *VirtualBonesSpec), OutVirtualBones))
		{
			OutReason = TEXT("Skeleton preview snapshot is missing a valid virtual_bones array.");
			return false;
		}

		if (!TryReadStringArrayFromSnapshotValue(GetCurrentStructureValue(BeforeSnapshot, *AnimationNotifiesSpec), OutAnimationNotifies))
		{
			OutReason = TEXT("Skeleton preview snapshot is missing a valid animation_notifies array.");
			return false;
		}

		if (!TryReadCompatibleSkeletonSpecsFromSnapshotValue(GetCurrentStructureValue(BeforeSnapshot, *CompatibleSkeletonsSpec), OutCompatibleSkeletons))
		{
			OutReason = TEXT("Skeleton preview snapshot is missing a valid compatible_skeletons array.");
			return false;
		}

		return true;
	}

	bool ApplyStructureStepsToState(
		const TArray<FUnrealAssistantSkeletonStructureStep>& Steps,
		TArray<FUnrealAssistantSkeletonSocketSpec>& InOutSockets,
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec>& InOutVirtualBones,
		TArray<FString>& InOutAnimationNotifies,
		TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec>& InOutCompatibleSkeletons,
		FString& OutReason)
	{
		for (const FUnrealAssistantSkeletonStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("Skeleton structure step is missing route metadata.");
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case ESkeletonStructureKind::Sockets:
				InOutSockets = Step.Sockets;
				break;
			case ESkeletonStructureKind::VirtualBones:
				InOutVirtualBones = Step.VirtualBones;
				break;
			case ESkeletonStructureKind::AnimationNotifies:
				InOutAnimationNotifies = Step.AnimationNotifies;
				break;
			case ESkeletonStructureKind::CompatibleSkeletons:
				InOutCompatibleSkeletons = Step.CompatibleSkeletons;
				break;
			default:
				OutReason = TEXT("Unsupported Skeleton structure route kind.");
				return false;
			}
		}

		return true;
	}

	bool HasStructureStepKind(
		const TArray<FUnrealAssistantSkeletonStructureStep>& Steps,
		const ESkeletonStructureKind Kind)
	{
		for (const FUnrealAssistantSkeletonStructureStep& Step : Steps)
		{
			if (Step.RouteSpec != nullptr && Step.RouteSpec->Kind == Kind)
			{
				return true;
			}
		}

		return false;
	}

	bool TryValidateCombinedStructureState(
		USkeleton* Skeleton,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantSkeletonStructureStep>& Steps,
		FString& OutReason)
	{
		if (Skeleton == nullptr)
		{
			OutReason = TEXT("Skeleton is null.");
			return false;
		}

		TArray<FUnrealAssistantSkeletonSocketSpec> FinalSockets;
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec> FinalVirtualBones;
		TArray<FString> FinalAnimationNotifies;
		TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec> FinalCompatibleSkeletons;
		if (!TryExtractCurrentFinalState(BeforeSnapshot, FinalSockets, FinalVirtualBones, FinalAnimationNotifies, FinalCompatibleSkeletons, OutReason))
		{
			return false;
		}

		if (!ApplyStructureStepsToState(Steps, FinalSockets, FinalVirtualBones, FinalAnimationNotifies, FinalCompatibleSkeletons, OutReason))
		{
			return false;
		}

		TSet<FName> BaseBoneNames;
		const FReferenceSkeleton& ReferenceSkeleton = Skeleton->GetReferenceSkeleton();
		for (int32 BoneIndex = 0; BoneIndex < ReferenceSkeleton.GetNum(); ++BoneIndex)
		{
			BaseBoneNames.Add(ReferenceSkeleton.GetBoneName(BoneIndex));
		}

		TSet<FName> FinalVirtualBoneNames;
		for (const FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone : FinalVirtualBones)
		{
			const FName VirtualBoneName(*VirtualBone.Name);
			const FName SourceBoneName(*VirtualBone.SourceBone);
			const FName TargetBoneName(*VirtualBone.TargetBone);
			if (!BaseBoneNames.Contains(SourceBoneName) || !BaseBoneNames.Contains(TargetBoneName))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry '%s' must reference existing non-virtual bones on the live Skeleton."), *VirtualBone.Name);
				return false;
			}

			if (BaseBoneNames.Contains(VirtualBoneName))
			{
				bool bWasExistingVirtualBone = false;
				for (const FVirtualBone& ExistingVirtualBone : Skeleton->GetVirtualBones())
				{
					if (ExistingVirtualBone.VirtualBoneName == VirtualBoneName)
					{
						bWasExistingVirtualBone = true;
						break;
					}
				}
				if (!bWasExistingVirtualBone)
				{
					OutReason = FString::Printf(TEXT("Skeleton exact /virtual_bones entry '%s' conflicts with an existing non-virtual bone name."), *VirtualBone.Name);
					return false;
				}
			}

			FinalVirtualBoneNames.Add(VirtualBoneName);
		}

		TSet<FName> FinalAttachableBoneNames = BaseBoneNames;
		FinalAttachableBoneNames.Append(FinalVirtualBoneNames);
		for (const FUnrealAssistantSkeletonSocketSpec& Socket : FinalSockets)
		{
			if (!FinalAttachableBoneNames.Contains(FName(*Socket.BoneName)))
			{
				OutReason = FString::Printf(TEXT("Skeleton exact /sockets entry '%s' references bone_name '%s', which does not exist in the final Skeleton state."), *Socket.Name, *Socket.BoneName);
				return false;
			}
		}

		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantSkeletonStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("Skeleton preview snapshot is invalid.");
			return false;
		}

		TArray<FUnrealAssistantSkeletonSocketSpec> FinalSockets;
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec> CurrentVirtualBones;
		TArray<FUnrealAssistantSkeletonVirtualBoneSpec> FinalVirtualBones;
		TArray<FString> FinalAnimationNotifies;
		TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec> FinalCompatibleSkeletons;
		if (!TryExtractCurrentFinalState(BeforeSnapshot, FinalSockets, FinalVirtualBones, FinalAnimationNotifies, FinalCompatibleSkeletons, OutReason))
		{
			return false;
		}

		CurrentVirtualBones = FinalVirtualBones;
		if (!ApplyStructureStepsToState(Steps, FinalSockets, FinalVirtualBones, FinalAnimationNotifies, FinalCompatibleSkeletons, OutReason))
		{
			return false;
		}

		OutPreviewSnapshot->SetField(TEXT("sockets"), MakeSocketsJsonValue(FinalSockets));
		OutPreviewSnapshot->SetField(TEXT("virtual_bones"), MakeVirtualBonesJsonValue(FinalVirtualBones));
		OutPreviewSnapshot->SetField(TEXT("animation_notifies"), MakeStringArrayJsonValue(FinalAnimationNotifies));
		OutPreviewSnapshot->SetField(TEXT("compatible_skeletons"), MakeCompatibleSkeletonsJsonValue(FinalCompatibleSkeletons));

		TArray<FUnrealAssistantSkeletonBonePreviewSpec> CurrentBones;
		if (!TryReadBonesFromSnapshot(BeforeSnapshot, CurrentBones, OutReason))
		{
			return false;
		}

		TSet<FName> CurrentVirtualBoneNames;
		for (const FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone : CurrentVirtualBones)
		{
			CurrentVirtualBoneNames.Add(FName(*VirtualBone.Name));
		}

		TArray<FUnrealAssistantSkeletonBonePreviewSpec> PreviewBones;
		PreviewBones.Reserve(CurrentBones.Num() - CurrentVirtualBones.Num() + FinalVirtualBones.Num());
		for (const FUnrealAssistantSkeletonBonePreviewSpec& Bone : CurrentBones)
		{
			if (!CurrentVirtualBoneNames.Contains(FName(*Bone.Name)))
			{
				PreviewBones.Add(Bone);
			}
		}

		for (const FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone : FinalVirtualBones)
		{
			PreviewBones.Add({ VirtualBone.Name, VirtualBone.SourceBone });
		}

		OutPreviewSnapshot->SetField(TEXT("bones"), MakeBonesJsonValue(PreviewBones));

		TSharedPtr<FJsonObject> DefaultsObject = MakeShared<FJsonObject>();
		const TSharedPtr<FJsonObject>* ExistingDefaultsObject = nullptr;
		if (OutPreviewSnapshot->TryGetObjectField(TEXT("defaults"), ExistingDefaultsObject) && ExistingDefaultsObject != nullptr && ExistingDefaultsObject->IsValid())
		{
			DefaultsObject = UnrealAssistant::Patching::CloneJsonObject(*ExistingDefaultsObject);
		}

		DefaultsObject->SetNumberField(TEXT("bone_count"), PreviewBones.Num());
		DefaultsObject->SetNumberField(TEXT("socket_count"), FinalSockets.Num());
		DefaultsObject->SetNumberField(TEXT("virtual_bone_count"), FinalVirtualBones.Num());
		DefaultsObject->SetNumberField(TEXT("animation_notify_count"), FinalAnimationNotifies.Num());
		DefaultsObject->SetNumberField(TEXT("compatible_skeleton_count"), FinalCompatibleSkeletons.Num());
		OutPreviewSnapshot->SetObjectField(TEXT("defaults"), DefaultsObject);

		return true;
	}

	TSharedPtr<FJsonObject> MakeComparableSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const bool bIgnoreVirtualBoneGuid)
	{
		TSharedPtr<FJsonObject> ComparableSnapshot = UnrealAssistant::Patching::CloneJsonObject(Snapshot);
		if (!ComparableSnapshot.IsValid() || !bIgnoreVirtualBoneGuid)
		{
			return ComparableSnapshot;
		}

		const TSharedPtr<FJsonObject>* MetadataObject = nullptr;
		if (ComparableSnapshot->TryGetObjectField(TEXT("metadata"), MetadataObject) && MetadataObject != nullptr && MetadataObject->IsValid())
		{
			(*MetadataObject)->RemoveField(TEXT("virtual_bone_guid"));
		}

		return ComparableSnapshot;
	}

	void AddStructureStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FSkeletonStructureRouteSpec& Spec,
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

	void BuildDiffFromStructureSteps(
		const TArray<FUnrealAssistantSkeletonStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		OutChanges.Reserve(Steps.Num());
		for (const FUnrealAssistantSkeletonStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			AddStructureStepIfChanged(OutChanges, *Step.RouteSpec, Step.OldValue, Step.NewValue);
		}
	}

	bool TryApplyStructureSteps(
		USkeleton* Skeleton,
		const TArray<FUnrealAssistantSkeletonStructureStep>& Steps,
		FString& OutReason)
	{
		if (Skeleton == nullptr)
		{
			OutReason = TEXT("Skeleton is null.");
			return false;
		}

		const FUnrealAssistantSkeletonStructureStep* SocketsStep = nullptr;
		const FUnrealAssistantSkeletonStructureStep* VirtualBonesStep = nullptr;
		const FUnrealAssistantSkeletonStructureStep* AnimationNotifiesStep = nullptr;
		const FUnrealAssistantSkeletonStructureStep* CompatibleSkeletonsStep = nullptr;
		for (const FUnrealAssistantSkeletonStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("Skeleton structure step is missing route metadata.");
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case ESkeletonStructureKind::Sockets:
				SocketsStep = &Step;
				break;
			case ESkeletonStructureKind::VirtualBones:
				VirtualBonesStep = &Step;
				break;
			case ESkeletonStructureKind::AnimationNotifies:
				AnimationNotifiesStep = &Step;
				break;
			case ESkeletonStructureKind::CompatibleSkeletons:
				CompatibleSkeletonsStep = &Step;
				break;
			}
		}

		Skeleton->Modify();
		Skeleton->PreEditChange(nullptr);

		if (VirtualBonesStep != nullptr)
		{
			TArray<FName> BonesToRemove;
			BonesToRemove.Reserve(Skeleton->GetVirtualBones().Num());
			for (const FVirtualBone& ExistingVirtualBone : Skeleton->GetVirtualBones())
			{
				BonesToRemove.Add(ExistingVirtualBone.VirtualBoneName);
			}

			if (!BonesToRemove.IsEmpty())
			{
				Skeleton->RemoveVirtualBones(BonesToRemove);
			}

			for (const FUnrealAssistantSkeletonVirtualBoneSpec& VirtualBone : VirtualBonesStep->VirtualBones)
			{
				if (!Skeleton->AddNewNamedVirtualBone(FName(*VirtualBone.SourceBone), FName(*VirtualBone.TargetBone), FName(*VirtualBone.Name)))
				{
					OutReason = FString::Printf(TEXT("Failed to apply virtual bone '%s'."), *VirtualBone.Name);
					return false;
				}
			}
		}

		if (SocketsStep != nullptr)
		{
			Skeleton->Sockets.Reset();
			for (const FUnrealAssistantSkeletonSocketSpec& Socket : SocketsStep->Sockets)
			{
				if (Skeleton->GetReferenceSkeleton().FindBoneIndex(FName(*Socket.BoneName)) == INDEX_NONE)
				{
					OutReason = FString::Printf(TEXT("Socket '%s' references bone '%s', which no longer exists on the live Skeleton."), *Socket.Name, *Socket.BoneName);
					return false;
				}

				USkeletalMeshSocket* NewSocket = NewObject<USkeletalMeshSocket>(Skeleton, FName(*Socket.Name), RF_Transactional);
				if (NewSocket == nullptr)
				{
					OutReason = FString::Printf(TEXT("Failed to allocate Skeleton socket '%s'."), *Socket.Name);
					return false;
				}

				NewSocket->SocketName = FName(*Socket.Name);
				NewSocket->BoneName = FName(*Socket.BoneName);
				NewSocket->bForceAlwaysAnimated = Socket.bForceAlwaysAnimated;
				NewSocket->RelativeLocation = Socket.RelativeLocation;
				NewSocket->RelativeRotation = Socket.RelativeRotation;
				NewSocket->RelativeScale = Socket.RelativeScale;
				Skeleton->Sockets.Add(NewSocket);
			}
		}

#if WITH_EDITORONLY_DATA
		if (AnimationNotifiesStep != nullptr)
		{
			Skeleton->AnimationNotifies.Reset();
			for (const FString& AnimationNotify : AnimationNotifiesStep->AnimationNotifies)
			{
				Skeleton->AnimationNotifies.Add(FName(*AnimationNotify));
			}
		}
#else
		if (AnimationNotifiesStep != nullptr)
		{
			OutReason = TEXT("Animation notify editing requires editor-only Skeleton data.");
			return false;
		}
#endif

		if (CompatibleSkeletonsStep != nullptr)
		{
			const TArray<TSoftObjectPtr<USkeleton>> ExistingCompatibleSkeletons = Skeleton->GetCompatibleSkeletons();
			for (const TSoftObjectPtr<USkeleton>& ExistingCompatibleSkeleton : ExistingCompatibleSkeletons)
			{
				Skeleton->RemoveCompatibleSkeleton(ExistingCompatibleSkeleton);
			}

			for (const FUnrealAssistantSkeletonCompatibleSkeletonSpec& CompatibleSkeleton : CompatibleSkeletonsStep->CompatibleSkeletons)
			{
				Skeleton->AddCompatibleSkeletonSoft(CompatibleSkeleton.SoftReference);
			}
		}

		Skeleton->PostEditChange();
		Skeleton->MarkPackageDirty();
		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		USkeleton* Skeleton,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantSkeletonStructureStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		TSet<FString> SeenPaths;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			const FSkeletonStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), FString::Printf(TEXT("Skeleton structure route '%s' is not currently writable."), *Operation.Path), AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_OPERATION"), FString::Printf(TEXT("Skeleton structure route '%s' only supports replace."), *Operation.Path), AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_OPERATION"), FString::Printf(TEXT("Skeleton exact route '%s' appears more than once in the same request."), *NormalizedPath), AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			SeenPaths.Add(NormalizedPath);

			FUnrealAssistantSkeletonStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			bool bParsedSuccessfully = false;
			bool bIsEquivalent = false;
			switch (RouteSpec->Kind)
			{
			case ESkeletonStructureKind::Sockets:
			{
				bParsedSuccessfully = TryBuildSocketsFromValue(Operation.Value, Step.Sockets, ParseReason);
				Step.NewValue = MakeSocketsJsonValue(Step.Sockets);
				TArray<FUnrealAssistantSkeletonSocketSpec> CurrentSockets;
				if (bParsedSuccessfully && TryReadSocketSpecsFromSnapshotValue(Step.OldValue, CurrentSockets))
				{
					bIsEquivalent = AreSocketSpecsEquivalent(CurrentSockets, Step.Sockets);
				}
				break;
			}
			case ESkeletonStructureKind::VirtualBones:
			{
				bParsedSuccessfully = TryBuildVirtualBonesFromValue(Skeleton, Operation.Value, Step.VirtualBones, ParseReason);
				Step.NewValue = MakeVirtualBonesJsonValue(Step.VirtualBones);
				TArray<FUnrealAssistantSkeletonVirtualBoneSpec> CurrentVirtualBones;
				if (bParsedSuccessfully && TryReadVirtualBoneSpecsFromSnapshotValue(Step.OldValue, CurrentVirtualBones))
				{
					bIsEquivalent = AreVirtualBoneSpecsEquivalent(CurrentVirtualBones, Step.VirtualBones);
				}
				break;
			}
			case ESkeletonStructureKind::AnimationNotifies:
			{
				bParsedSuccessfully = TryBuildAnimationNotifiesFromValue(Operation.Value, Step.AnimationNotifies, ParseReason);
				Step.NewValue = MakeStringArrayJsonValue(Step.AnimationNotifies);
				TArray<FString> CurrentAnimationNotifies;
				if (bParsedSuccessfully && TryReadStringArrayFromSnapshotValue(Step.OldValue, CurrentAnimationNotifies))
				{
					bIsEquivalent = AreStringArraysEquivalent(CurrentAnimationNotifies, Step.AnimationNotifies);
				}
				break;
			}
			case ESkeletonStructureKind::CompatibleSkeletons:
			{
				bParsedSuccessfully = TryBuildCompatibleSkeletonsFromValue(AssetData, Operation.Value, Step.CompatibleSkeletons, ParseReason);
				Step.NewValue = MakeCompatibleSkeletonsJsonValue(Step.CompatibleSkeletons);
				TArray<FUnrealAssistantSkeletonCompatibleSkeletonSpec> CurrentCompatibleSkeletons;
				if (bParsedSuccessfully && TryReadCompatibleSkeletonSpecsFromSnapshotValue(Step.OldValue, CurrentCompatibleSkeletons))
				{
					bIsEquivalent = AreCompatibleSkeletonSpecsEquivalent(CurrentCompatibleSkeletons, Step.CompatibleSkeletons);
				}
				break;
			}
			default:
				ParseReason = TEXT("Unsupported Skeleton structure route kind.");
				break;
			}

			if (!bParsedSuccessfully)
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			if (bIsEquivalent)
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current Skeleton structure block and was skipped."), RouteSpec->Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		FString ValidationReason;
		if (!TryValidateCombinedStructureState(Skeleton, BeforeSnapshot, OutSteps, ValidationReason))
		{
			OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ValidationReason, AssetData.PackageName.ToString(), TEXT("patch")));
			return false;
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		USkeleton* Skeleton,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Skeleton, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantSkeletonStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, Skeleton, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Skeleton assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save Skeleton assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective Skeleton structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(Skeleton, StructureSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(Skeleton, TEXT("Skeleton"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Skeleton auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Skeleton, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		const bool bIgnoreVirtualBoneGuid = HasStructureStepKind(StructureSteps, ESkeletonStructureKind::VirtualBones);
		const TSharedPtr<FJsonObject> ComparablePreviewSnapshot = MakeComparableSnapshot(OutResult.AfterPreviewSnapshot, bIgnoreVirtualBoneGuid);
		const TSharedPtr<FJsonObject> ComparableAfterSnapshot = MakeComparableSnapshot(OutResult.AfterSnapshot, bIgnoreVirtualBoneGuid);
		if (!UnrealAssistant::Patching::AreJsonValuesEqual(MakeShared<FJsonValueObject>(ComparablePreviewSnapshot), MakeShared<FJsonValueObject>(ComparableAfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live Skeleton result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool UnrealAssistant::SkeletonStructure::HasExactStructureRoute(const FString& PatchPath)
{
	return FindStructureRouteSpec(PatchPath) != nullptr;
}

const TCHAR* UnrealAssistant::SkeletonStructure::GetStructurePatchHint()
{
	return SkeletonStructurePatchHint;
}

bool UnrealAssistant::SkeletonStructure::ExecutePatch(
	const FAssetData& AssetData,
	USkeleton* Skeleton,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecuteStructurePatchInternal(AssetData, Skeleton, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
