#include "Mesh/UnrealAssistantSkeletalMeshWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Mesh/UnrealAssistantSkeletalMeshStructureWriter.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* SkeletalMeshPatchHint = TEXT("Use export_asset_json first to inspect writable SkeletalMesh routes under /bounds, /lods, /material_slots, and /sockets.");

	enum class ESkeletalMeshRouteTargetKind : uint8
	{
		Bounds,
		Lod,
		MaterialSlot,
		Socket
	};

	enum class ESkeletalMeshFieldKind : uint8
	{
		PositiveBoundsExtension,
		NegativeBoundsExtension,
		PhysicsAsset,
		LodScreenSize,
		Material,
		SocketBoneName,
		SocketForceAlwaysAnimated,
		SocketLocation,
		SocketRotation,
		SocketScale
	};

	struct FResolvedSkeletalMeshPath
	{
		FString Path;
		ESkeletalMeshRouteTargetKind TargetKind = ESkeletalMeshRouteTargetKind::Bounds;
		ESkeletalMeshFieldKind FieldKind = ESkeletalMeshFieldKind::PositiveBoundsExtension;
		FString Selector;
		int32 ArrayIndex = INDEX_NONE;
		int32 LogicalIndex = INDEX_NONE;
		FString Name;
		FString SecondaryName;
	};

	struct FUnrealAssistantSkeletalMeshPatchStep
	{
		FResolvedSkeletalMeshPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		double NumberValue = 0.0;
		bool BoolValue = false;
		FVector VectorValue = FVector::ZeroVector;
		FRotator RotatorValue = FRotator::ZeroRotator;
		FName BoneName = NAME_None;
		UMaterialInterface* MaterialValue = nullptr;
		UPhysicsAsset* PhysicsAssetValue = nullptr;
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
		const FString& Hint = SkeletalMeshPatchHint)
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

	bool TryGetStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		return Object.IsValid() && Object->TryGetStringField(FieldName, OutValue);
	}

	bool TryGetNumberField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, double& OutValue)
	{
		OutValue = 0.0;
		return Object.IsValid() && Object->TryGetNumberField(FieldName, OutValue) && FMath::IsFinite(OutValue);
	}

	bool TryGetMaterialSlotsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Snapshot.IsValid() && Snapshot->TryGetArrayField(TEXT("material_slots"), OutArray) && OutArray != nullptr;
	}

	bool TryGetSocketsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Snapshot.IsValid() && Snapshot->TryGetArrayField(TEXT("sockets"), OutArray) && OutArray != nullptr;
	}

	bool TryGetLodsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Snapshot.IsValid() && Snapshot->TryGetArrayField(TEXT("lods"), OutArray) && OutArray != nullptr;
	}

	bool TryGetMaterialSlotNames(const TSharedPtr<FJsonObject>& SlotObject, FString& OutSlotName, FString& OutImportedSlotName)
	{
		OutSlotName.Reset();
		OutImportedSlotName.Reset();
		if (!SlotObject.IsValid())
		{
			return false;
		}

		SlotObject->TryGetStringField(TEXT("slot_name"), OutSlotName);
		SlotObject->TryGetStringField(TEXT("imported_slot_name"), OutImportedSlotName);
		return !OutSlotName.IsEmpty() || !OutImportedSlotName.IsEmpty();
	}

	bool TryResolveMaterialSlotTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Selector,
		FResolvedSkeletalMeshPath& OutTarget,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* MaterialSlots = nullptr;
		if (!TryGetMaterialSlotsArray(Snapshot, MaterialSlots))
		{
			OutReason = TEXT("Preview snapshot is missing the material_slots array.");
			return false;
		}

		int32 ResolvedIndex = INDEX_NONE;
		if (LexTryParseString(ResolvedIndex, *Selector))
		{
			TSharedPtr<FJsonObject> SlotObject;
			if (!TryGetArrayObjectAt(MaterialSlots, ResolvedIndex, SlotObject))
			{
				OutReason = FString::Printf(TEXT("Material slot index '%s' is out of range."), *Selector);
				return false;
			}

			TryGetMaterialSlotNames(SlotObject, OutTarget.Name, OutTarget.SecondaryName);
			OutTarget.ArrayIndex = ResolvedIndex;
			return true;
		}

		int32 MatchIndex = INDEX_NONE;
		FString MatchSlotName;
		FString MatchImportedSlotName;
		for (int32 Index = 0; Index < MaterialSlots->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> SlotObject;
			if (!TryGetArrayObjectAt(MaterialSlots, Index, SlotObject))
			{
				continue;
			}

			FString SlotName;
			FString ImportedSlotName;
			TryGetMaterialSlotNames(SlotObject, SlotName, ImportedSlotName);
			if (!SlotName.Equals(Selector, ESearchCase::IgnoreCase) && !ImportedSlotName.Equals(Selector, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Material slot selector '%s' is ambiguous. Use an array index instead."), *Selector);
				return false;
			}

			MatchIndex = Index;
			MatchSlotName = SlotName;
			MatchImportedSlotName = ImportedSlotName;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Material slot '%s' was not found in the current material_slots array."), *Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		OutTarget.Name = MatchSlotName;
		OutTarget.SecondaryName = MatchImportedSlotName;
		return true;
	}

	bool IsMeshOnlySocketWritable(
		USkeletalMesh* SkeletalMesh,
		const FString& SocketName,
		FString& OutReason)
	{
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		int32 MatchCount = 0;
		for (const TObjectPtr<USkeletalMeshSocket>& Socket : SkeletalMesh->GetMeshOnlySocketList())
		{
			if (Socket != nullptr && Socket->SocketName.ToString().Equals(SocketName, ESearchCase::IgnoreCase))
			{
				++MatchCount;
			}
		}

		if (MatchCount == 1)
		{
			return true;
		}

		if (MatchCount > 1)
		{
			OutReason = FString::Printf(TEXT("Mesh socket '%s' is ambiguous on the live SkeletalMesh."), *SocketName);
			return false;
		}

		OutReason = FString::Printf(TEXT("Socket '%s' is inherited from the Skeleton or no longer mesh-owned. Edit it through the Skeleton asset instead."), *SocketName);
		return false;
	}

	bool TryResolveSocketTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		USkeletalMesh* SkeletalMesh,
		const FString& Selector,
		FResolvedSkeletalMeshPath& OutTarget,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Sockets = nullptr;
		if (!TryGetSocketsArray(Snapshot, Sockets))
		{
			OutReason = TEXT("Preview snapshot is missing the sockets array.");
			return false;
		}

		int32 ResolvedIndex = INDEX_NONE;
		if (LexTryParseString(ResolvedIndex, *Selector))
		{
			TSharedPtr<FJsonObject> SocketObject;
			if (!TryGetArrayObjectAt(Sockets, ResolvedIndex, SocketObject))
			{
				OutReason = FString::Printf(TEXT("Socket index '%s' is out of range."), *Selector);
				return false;
			}

			if (!TryGetStringField(SocketObject, TEXT("name"), OutTarget.Name) || OutTarget.Name.IsEmpty())
			{
				OutReason = FString::Printf(TEXT("Socket entry '%s' is missing a stable name."), *Selector);
				return false;
			}

			OutTarget.ArrayIndex = ResolvedIndex;
			return IsMeshOnlySocketWritable(SkeletalMesh, OutTarget.Name, OutReason);
		}

		int32 MatchIndex = INDEX_NONE;
		FString MatchName;
		for (int32 Index = 0; Index < Sockets->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> SocketObject;
			if (!TryGetArrayObjectAt(Sockets, Index, SocketObject))
			{
				continue;
			}

			FString SocketName;
			if (!TryGetStringField(SocketObject, TEXT("name"), SocketName) || !SocketName.Equals(Selector, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Socket selector '%s' is ambiguous. Use an array index instead."), *Selector);
				return false;
			}

			MatchIndex = Index;
			MatchName = SocketName;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Socket '%s' was not found in the current sockets array."), *Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		OutTarget.Name = MatchName;
		return IsMeshOnlySocketWritable(SkeletalMesh, OutTarget.Name, OutReason);
	}

	bool TryResolveLodTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Selector,
		FResolvedSkeletalMeshPath& OutTarget,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Lods = nullptr;
		if (!TryGetLodsArray(Snapshot, Lods))
		{
			OutReason = TEXT("Preview snapshot is missing the lods array.");
			return false;
		}

		int32 RequestedLod = INDEX_NONE;
		if (!LexTryParseString(RequestedLod, *Selector))
		{
			OutReason = TEXT("LOD selectors must use a numeric LOD index.");
			return false;
		}

		int32 MatchIndex = INDEX_NONE;
		for (int32 Index = 0; Index < Lods->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> LodObject;
			if (!TryGetArrayObjectAt(Lods, Index, LodObject))
			{
				continue;
			}

			double ExportedLodIndex = 0.0;
			if (!TryGetNumberField(LodObject, TEXT("index"), ExportedLodIndex))
			{
				continue;
			}

			if (FMath::RoundToInt(ExportedLodIndex) != RequestedLod)
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("LOD selector '%s' is ambiguous in the current export."), *Selector);
				return false;
			}

			MatchIndex = Index;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("LOD '%s' was not found in the current lods array."), *Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		OutTarget.LogicalIndex = RequestedLod;
		return true;
	}

	bool TryResolveTargetFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		USkeletalMesh* SkeletalMesh,
		const FString& Path,
		FResolvedSkeletalMeshPath& OutTarget,
		FString& OutReason)
	{
		OutTarget = {};
		OutTarget.Path = NormalizePatchPath(Path);

		TArray<FString> Tokens;
		OutTarget.Path.ParseIntoArray(Tokens, TEXT("/"), true);
		for (FString& Token : Tokens)
		{
			Token = DecodeJsonPointerToken(Token);
		}

		if (Tokens.Num() == 2 && Tokens[0].Equals(TEXT("bounds"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = ESkeletalMeshRouteTargetKind::Bounds;
			if (Tokens[1].Equals(TEXT("positive_extension"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletalMeshFieldKind::PositiveBoundsExtension;
				return true;
			}

			if (Tokens[1].Equals(TEXT("negative_extension"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletalMeshFieldKind::NegativeBoundsExtension;
				return true;
			}

			if (Tokens[1].Equals(TEXT("physics_asset"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletalMeshFieldKind::PhysicsAsset;
				return true;
			}

			OutReason = TEXT("Bounds routes must use /bounds/positive_extension, /bounds/negative_extension, or /bounds/physics_asset.");
			return false;
		}

		if (Tokens.Num() == 3
			&& Tokens[0].Equals(TEXT("lods"), ESearchCase::CaseSensitive)
			&& Tokens[2].Equals(TEXT("screen_size"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = ESkeletalMeshRouteTargetKind::Lod;
			OutTarget.FieldKind = ESkeletalMeshFieldKind::LodScreenSize;
			OutTarget.Selector = Tokens[1];
			return TryResolveLodTarget(Snapshot, OutTarget.Selector, OutTarget, OutReason);
		}

		if (Tokens.Num() == 3
			&& Tokens[0].Equals(TEXT("material_slots"), ESearchCase::CaseSensitive)
			&& Tokens[2].Equals(TEXT("material"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = ESkeletalMeshRouteTargetKind::MaterialSlot;
			OutTarget.FieldKind = ESkeletalMeshFieldKind::Material;
			OutTarget.Selector = Tokens[1];
			return TryResolveMaterialSlotTarget(Snapshot, OutTarget.Selector, OutTarget, OutReason);
		}

		if (Tokens.Num() >= 3 && Tokens[0].Equals(TEXT("sockets"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = ESkeletalMeshRouteTargetKind::Socket;
			OutTarget.Selector = Tokens[1];
			if (!TryResolveSocketTarget(Snapshot, SkeletalMesh, OutTarget.Selector, OutTarget, OutReason))
			{
				return false;
			}

			if (Tokens.Num() == 3 && Tokens[2].Equals(TEXT("bone_name"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletalMeshFieldKind::SocketBoneName;
				return true;
			}

			if (Tokens.Num() == 3 && Tokens[2].Equals(TEXT("force_always_animated"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletalMeshFieldKind::SocketForceAlwaysAnimated;
				return true;
			}

			if (Tokens.Num() == 4 && Tokens[2].Equals(TEXT("relative_transform"), ESearchCase::CaseSensitive))
			{
				if (Tokens[3].Equals(TEXT("location"), ESearchCase::CaseSensitive))
				{
					OutTarget.FieldKind = ESkeletalMeshFieldKind::SocketLocation;
					return true;
				}

				if (Tokens[3].Equals(TEXT("rotation"), ESearchCase::CaseSensitive))
				{
					OutTarget.FieldKind = ESkeletalMeshFieldKind::SocketRotation;
					return true;
				}

				if (Tokens[3].Equals(TEXT("scale"), ESearchCase::CaseSensitive))
				{
					OutTarget.FieldKind = ESkeletalMeshFieldKind::SocketScale;
					return true;
				}
			}

			OutReason = TEXT("Socket routes must use /sockets/<socket>/bone_name, /sockets/<socket>/force_always_animated, or /sockets/<socket>/relative_transform/location|rotation|scale.");
			return false;
		}

		OutReason = TEXT("SkeletalMesh Layer 1 routes must stay within /bounds, /lods, /material_slots, or /sockets.");
		return false;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedSkeletalMeshPath& Target)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Target.TargetKind == ESkeletalMeshRouteTargetKind::Bounds)
		{
			TSharedPtr<FJsonObject> BoundsObject;
			if (!TryGetObjectField(Snapshot, TEXT("bounds"), BoundsObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			const TCHAR* FieldName = nullptr;
			switch (Target.FieldKind)
			{
			case ESkeletalMeshFieldKind::PositiveBoundsExtension:
				FieldName = TEXT("positive_extension");
				break;
			case ESkeletalMeshFieldKind::NegativeBoundsExtension:
				FieldName = TEXT("negative_extension");
				break;
			case ESkeletalMeshFieldKind::PhysicsAsset:
				FieldName = TEXT("physics_asset");
				break;
			default:
				break;
			}

			if (FieldName != nullptr)
			{
				if (const TSharedPtr<FJsonValue>* Value = BoundsObject->Values.Find(FieldName))
				{
					return UnrealAssistant::Patching::CloneJsonValue(*Value);
				}
			}

			return MakeShared<FJsonValueNull>();
		}

		if (Target.TargetKind == ESkeletalMeshRouteTargetKind::Lod)
		{
			const TArray<TSharedPtr<FJsonValue>>* Lods = nullptr;
			if (!TryGetLodsArray(Snapshot, Lods))
			{
				return MakeShared<FJsonValueNull>();
			}

			TSharedPtr<FJsonObject> LodObject;
			if (!TryGetArrayObjectAt(Lods, Target.ArrayIndex, LodObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			if (const TSharedPtr<FJsonValue>* Value = LodObject->Values.Find(TEXT("screen_size")))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		if (Target.TargetKind == ESkeletalMeshRouteTargetKind::MaterialSlot)
		{
			const TArray<TSharedPtr<FJsonValue>>* MaterialSlots = nullptr;
			if (!TryGetMaterialSlotsArray(Snapshot, MaterialSlots))
			{
				return MakeShared<FJsonValueNull>();
			}

			TSharedPtr<FJsonObject> SlotObject;
			if (!TryGetArrayObjectAt(MaterialSlots, Target.ArrayIndex, SlotObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			if (const TSharedPtr<FJsonValue>* Value = SlotObject->Values.Find(TEXT("material")))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		const TArray<TSharedPtr<FJsonValue>>* Sockets = nullptr;
		if (!TryGetSocketsArray(Snapshot, Sockets))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> SocketObject;
		if (!TryGetArrayObjectAt(Sockets, Target.ArrayIndex, SocketObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Target.FieldKind == ESkeletalMeshFieldKind::SocketBoneName)
		{
			if (const TSharedPtr<FJsonValue>* Value = SocketObject->Values.Find(TEXT("bone_name")))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		if (Target.FieldKind == ESkeletalMeshFieldKind::SocketForceAlwaysAnimated)
		{
			if (const TSharedPtr<FJsonValue>* Value = SocketObject->Values.Find(TEXT("force_always_animated")))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> RelativeTransformObject;
		if (!TryGetObjectField(SocketObject, TEXT("relative_transform"), RelativeTransformObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TCHAR* FieldName = Target.FieldKind == ESkeletalMeshFieldKind::SocketLocation
			? TEXT("location")
			: (Target.FieldKind == ESkeletalMeshFieldKind::SocketRotation ? TEXT("rotation") : TEXT("scale"));
		if (const TSharedPtr<FJsonValue>* Value = RelativeTransformObject->Values.Find(FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		USkeletalMesh* SkeletalMesh,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantSkeletalMeshPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("SkeletalMesh route '%s' only supports replace."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		FString ResolveReason;
		if (!TryResolveTargetFromSnapshot(BeforeSnapshot, SkeletalMesh, Operation.Path, OutStep.Target, ResolveReason))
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
		case ESkeletalMeshFieldKind::PositiveBoundsExtension:
		case ESkeletalMeshFieldKind::NegativeBoundsExtension:
		case ESkeletalMeshFieldKind::SocketLocation:
		case ESkeletalMeshFieldKind::SocketScale:
		{
			FString VectorReason;
			if (!TryReadVectorValue(Operation.Value, OutStep.VectorValue, VectorReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					VectorReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeVectorJsonValue(OutStep.VectorValue);
			return true;
		}

		case ESkeletalMeshFieldKind::PhysicsAsset:
		{
			FString ReferencePath;
			FString ReferenceReason;
			if (!TryReadReferenceInput(Operation.Value, ReferencePath, ReferenceReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ReferenceReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			FString ResolveObjectReason;
			FString StableReference;
			if (!TryResolveTypedReference<UPhysicsAsset>(ReferencePath, OutStep.PhysicsAssetValue, StableReference, ResolveObjectReason))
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

		case ESkeletalMeshFieldKind::LodScreenSize:
		{
			if (!TryReadFiniteNumber(Operation.Value, OutStep.NumberValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("SkeletalMesh LOD screen_size routes expect a finite numeric value."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			if (OutStep.NumberValue < 0.0)
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("SkeletalMesh LOD screen_size routes do not accept negative values."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueNumber>(OutStep.NumberValue);
			return true;
		}

		case ESkeletalMeshFieldKind::Material:
		{
			FString ReferencePath;
			FString ReferenceReason;
			if (!TryReadReferenceInput(Operation.Value, ReferencePath, ReferenceReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ReferenceReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			FString ResolveObjectReason;
			FString StableReference;
			if (!TryResolveTypedReference<UMaterialInterface>(ReferencePath, OutStep.MaterialValue, StableReference, ResolveObjectReason))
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

		case ESkeletalMeshFieldKind::SocketBoneName:
		{
			FString BoneNameString;
			if (!TryReadString(Operation.Value, BoneNameString))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("SkeletalMesh socket bone_name routes expect a bone name string."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			BoneNameString.TrimStartAndEndInline();
			if (BoneNameString.IsEmpty())
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("SkeletalMesh socket bone_name cannot be empty."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.BoneName = FName(*BoneNameString);
			if (SkeletalMesh == nullptr || SkeletalMesh->GetRefSkeleton().FindBoneIndex(OutStep.BoneName) == INDEX_NONE)
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Bone '%s' does not exist on the live SkeletalMesh."), *BoneNameString),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(OutStep.BoneName.ToString());
			return true;
		}

		case ESkeletalMeshFieldKind::SocketForceAlwaysAnimated:
		{
			if (!TryReadBool(Operation.Value, OutStep.BoolValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("SkeletalMesh socket force_always_animated routes expect a boolean."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueBoolean>(OutStep.BoolValue);
			return true;
		}

		case ESkeletalMeshFieldKind::SocketRotation:
		{
			FString RotatorReason;
			if (!TryReadRotatorValue(Operation.Value, OutStep.RotatorValue, RotatorReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					RotatorReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeRotatorJsonValue(OutStep.RotatorValue);
			return true;
		}
		}

		OutError = MakePatchError(TEXT("INTERNAL_ERROR"), TEXT("Unhandled SkeletalMesh patch field kind."), AssetData.PackageName.ToString(), Operation.Path);
		return false;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantSkeletalMeshPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("Preview snapshot is invalid.");
			return false;
		}

		if (Step.Target.TargetKind == ESkeletalMeshRouteTargetKind::Bounds)
		{
			TSharedPtr<FJsonObject> BoundsObject;
			if (!TryGetObjectField(Snapshot, TEXT("bounds"), BoundsObject))
			{
				OutReason = TEXT("Preview snapshot is missing the bounds object.");
				return false;
			}

			const TCHAR* FieldName = nullptr;
			switch (Step.Target.FieldKind)
			{
			case ESkeletalMeshFieldKind::PositiveBoundsExtension:
				FieldName = TEXT("positive_extension");
				break;
			case ESkeletalMeshFieldKind::NegativeBoundsExtension:
				FieldName = TEXT("negative_extension");
				break;
			case ESkeletalMeshFieldKind::PhysicsAsset:
				FieldName = TEXT("physics_asset");
				break;
			default:
				break;
			}

			if (FieldName == nullptr)
			{
				OutReason = TEXT("Preview bounds route is invalid.");
				return false;
			}

			BoundsObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}

		if (Step.Target.TargetKind == ESkeletalMeshRouteTargetKind::Lod)
		{
			const TArray<TSharedPtr<FJsonValue>>* Lods = nullptr;
			if (!TryGetLodsArray(Snapshot, Lods))
			{
				OutReason = TEXT("Preview snapshot is missing the lods array.");
				return false;
			}

			TSharedPtr<FJsonObject> LodObject;
			if (!TryGetArrayObjectAt(Lods, Step.Target.ArrayIndex, LodObject))
			{
				OutReason = TEXT("Preview snapshot LOD entry could not be resolved.");
				return false;
			}

			LodObject->SetField(TEXT("screen_size"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}

		if (Step.Target.TargetKind == ESkeletalMeshRouteTargetKind::MaterialSlot)
		{
			const TArray<TSharedPtr<FJsonValue>>* MaterialSlots = nullptr;
			if (!TryGetMaterialSlotsArray(Snapshot, MaterialSlots))
			{
				OutReason = TEXT("Preview snapshot is missing the material_slots array.");
				return false;
			}

			TSharedPtr<FJsonObject> SlotObject;
			if (!TryGetArrayObjectAt(MaterialSlots, Step.Target.ArrayIndex, SlotObject))
			{
				OutReason = TEXT("Preview snapshot material slot entry could not be resolved.");
				return false;
			}

			SlotObject->SetField(TEXT("material"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}

		const TArray<TSharedPtr<FJsonValue>>* Sockets = nullptr;
		if (!TryGetSocketsArray(Snapshot, Sockets))
		{
			OutReason = TEXT("Preview snapshot is missing the sockets array.");
			return false;
		}

		TSharedPtr<FJsonObject> SocketObject;
		if (!TryGetArrayObjectAt(Sockets, Step.Target.ArrayIndex, SocketObject))
		{
			OutReason = TEXT("Preview snapshot socket entry could not be resolved.");
			return false;
		}

		if (Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketBoneName)
		{
			SocketObject->SetField(TEXT("bone_name"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}

		if (Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketForceAlwaysAnimated)
		{
			SocketObject->SetField(TEXT("force_always_animated"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}

		TSharedPtr<FJsonObject> RelativeTransformObject;
		if (!TryGetObjectField(SocketObject, TEXT("relative_transform"), RelativeTransformObject))
		{
			OutReason = TEXT("Preview snapshot socket entry is missing relative_transform.");
			return false;
		}

		const TCHAR* FieldName = Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketLocation
			? TEXT("location")
			: (Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketRotation ? TEXT("rotation") : TEXT("scale"));
		RelativeTransformObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantSkeletalMeshPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantSkeletalMeshPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromPatchSteps(
		const TArray<FUnrealAssistantSkeletalMeshPatchStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantSkeletalMeshPatchStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.Target.Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		USkeletalMesh* SkeletalMesh,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantSkeletalMeshPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantSkeletalMeshPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, SkeletalMesh, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current SkeletalMesh value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryResolveLiveMaterialSlotIndex(
		USkeletalMesh* SkeletalMesh,
		const FResolvedSkeletalMeshPath& Target,
		int32& OutIndex,
		FString& OutReason)
	{
		OutIndex = INDEX_NONE;
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		const TArray<FSkeletalMaterial>& Materials = SkeletalMesh->GetMaterials();
		if (Materials.IsValidIndex(Target.ArrayIndex))
		{
			const FSkeletalMaterial& Candidate = Materials[Target.ArrayIndex];
			if (Target.Name.IsEmpty()
				|| Candidate.MaterialSlotName.ToString().Equals(Target.Name, ESearchCase::IgnoreCase)
				|| Candidate.ImportedMaterialSlotName.ToString().Equals(Target.Name, ESearchCase::IgnoreCase)
				|| (!Target.SecondaryName.IsEmpty() && Candidate.ImportedMaterialSlotName.ToString().Equals(Target.SecondaryName, ESearchCase::IgnoreCase)))
			{
				OutIndex = Target.ArrayIndex;
				return true;
			}
		}

		int32 MatchIndex = INDEX_NONE;
		for (int32 Index = 0; Index < Materials.Num(); ++Index)
		{
			const FSkeletalMaterial& Candidate = Materials[Index];
			const FString SlotName = Candidate.MaterialSlotName.ToString();
			const FString ImportedSlotName = Candidate.ImportedMaterialSlotName.ToString();
			if (!SlotName.Equals(Target.Name, ESearchCase::IgnoreCase)
				&& !ImportedSlotName.Equals(Target.Name, ESearchCase::IgnoreCase)
				&& (Target.SecondaryName.IsEmpty() || !ImportedSlotName.Equals(Target.SecondaryName, ESearchCase::IgnoreCase)))
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Material slot '%s' became ambiguous in the live SkeletalMesh."), *Target.Selector);
				return false;
			}

			MatchIndex = Index;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Material slot '%s' no longer exists in the live SkeletalMesh."), *Target.Selector);
			return false;
		}

		OutIndex = MatchIndex;
		return true;
	}

	bool TryResolveLiveSocket(
		USkeletalMesh* SkeletalMesh,
		const FResolvedSkeletalMeshPath& Target,
		USkeletalMeshSocket*& OutSocket,
		FString& OutReason)
	{
		OutSocket = nullptr;
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		USkeletalMeshSocket* MatchSocket = nullptr;
		for (const TObjectPtr<USkeletalMeshSocket>& Candidate : SkeletalMesh->GetMeshOnlySocketList())
		{
			if (Candidate == nullptr || !Candidate->SocketName.ToString().Equals(Target.Name, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchSocket != nullptr)
			{
				OutReason = FString::Printf(TEXT("Socket '%s' became ambiguous in the live SkeletalMesh."), *Target.Name);
				return false;
			}

			MatchSocket = Candidate.Get();
		}

		if (MatchSocket == nullptr)
		{
			OutReason = FString::Printf(TEXT("Socket '%s' no longer exists as a mesh-owned socket on the live SkeletalMesh."), *Target.Name);
			return false;
		}

		OutSocket = MatchSocket;
		return true;
	}

	bool TryApplyPatchSteps(
		USkeletalMesh* SkeletalMesh,
		const TArray<FUnrealAssistantSkeletalMeshPatchStep>& Steps,
		FString& OutReason)
	{
		if (SkeletalMesh == nullptr)
		{
			OutReason = TEXT("SkeletalMesh is null.");
			return false;
		}

		TArray<FSkeletalMaterial> Materials = SkeletalMesh->GetMaterials();
		bool bMaterialsModified = false;

		SkeletalMesh->Modify();
		SkeletalMesh->PreEditChange(nullptr);

		for (const FUnrealAssistantSkeletalMeshPatchStep& Step : Steps)
		{
			switch (Step.Target.FieldKind)
			{
			case ESkeletalMeshFieldKind::PositiveBoundsExtension:
				SkeletalMesh->SetPositiveBoundsExtension(Step.VectorValue);
				break;

			case ESkeletalMeshFieldKind::NegativeBoundsExtension:
				SkeletalMesh->SetNegativeBoundsExtension(Step.VectorValue);
				break;

			case ESkeletalMeshFieldKind::PhysicsAsset:
				SkeletalMesh->SetPhysicsAsset(Step.PhysicsAssetValue);
				break;

			case ESkeletalMeshFieldKind::LodScreenSize:
			{
				FSkeletalMeshLODInfo* LODInfo = SkeletalMesh->GetLODInfo(Step.Target.LogicalIndex);
				if (LODInfo == nullptr)
				{
					OutReason = FString::Printf(TEXT("LOD %d no longer exists in the live SkeletalMesh."), Step.Target.LogicalIndex);
					return false;
				}

				LODInfo->ScreenSize.Default = static_cast<float>(Step.NumberValue);
				break;
			}

			case ESkeletalMeshFieldKind::Material:
			{
				int32 MaterialIndex = INDEX_NONE;
				if (!TryResolveLiveMaterialSlotIndex(SkeletalMesh, Step.Target, MaterialIndex, OutReason))
				{
					return false;
				}

				if (!Materials.IsValidIndex(MaterialIndex))
				{
					OutReason = FString::Printf(TEXT("Material slot index %d is no longer valid."), MaterialIndex);
					return false;
				}

				Materials[MaterialIndex].MaterialInterface = Step.MaterialValue;
				bMaterialsModified = true;
				break;
			}

			case ESkeletalMeshFieldKind::SocketBoneName:
			case ESkeletalMeshFieldKind::SocketForceAlwaysAnimated:
			case ESkeletalMeshFieldKind::SocketLocation:
			case ESkeletalMeshFieldKind::SocketRotation:
			case ESkeletalMeshFieldKind::SocketScale:
			{
				USkeletalMeshSocket* Socket = nullptr;
				if (!TryResolveLiveSocket(SkeletalMesh, Step.Target, Socket, OutReason))
				{
					return false;
				}

				Socket->Modify();
				if (Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketBoneName)
				{
					if (SkeletalMesh->GetRefSkeleton().FindBoneIndex(Step.BoneName) == INDEX_NONE)
					{
						OutReason = FString::Printf(TEXT("Bone '%s' no longer exists on the live SkeletalMesh."), *Step.BoneName.ToString());
						return false;
					}

#if WITH_EDITOR
					Socket->SetSocketParent(SkeletalMesh, Step.BoneName);
#else
					Socket->BoneName = Step.BoneName;
#endif
				}
				else if (Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketForceAlwaysAnimated)
				{
					Socket->bForceAlwaysAnimated = Step.BoolValue;
				}
				else if (Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketLocation)
				{
					Socket->RelativeLocation = Step.VectorValue;
				}
				else if (Step.Target.FieldKind == ESkeletalMeshFieldKind::SocketRotation)
				{
					Socket->RelativeRotation = Step.RotatorValue;
				}
				else
				{
					Socket->RelativeScale = Step.VectorValue;
				}
				break;
			}
			}
		}

		if (bMaterialsModified)
		{
			SkeletalMesh->SetMaterials(Materials);
		}

		SkeletalMesh->PostEditChange();
		SkeletalMesh->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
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

		TArray<FUnrealAssistantSkeletalMeshPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, SkeletalMesh, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
		if (!TryApplyPatchSteps(SkeletalMesh, PatchSteps, ApplyReason))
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

bool FUnrealAssistantSkeletalMeshWriter::ExecutePatch(
	const FAssetData& AssetData,
	USkeletalMesh* SkeletalMesh,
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
		if (UnrealAssistant::SkeletalMeshStructure::HasExactStructureRoute(Operation.Path))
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
			TEXT("SkeletalMesh Layer 2 exact collection requests under /sockets and /material_slots must currently be sent separately from SkeletalMesh Layer 1 /bounds, /lods/<lod>/screen_size, /material_slots/<slot>/material, and /sockets/<socket>/... routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			UnrealAssistant::SkeletalMeshStructure::GetStructurePatchHint()
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return UnrealAssistant::SkeletalMeshStructure::ExecutePatch(
			AssetData,
			SkeletalMesh,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoSave,
			OutResult);
	}

	return ExecutePatchInternal(
		AssetData,
		SkeletalMesh,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoSave,
		OutResult);
}
