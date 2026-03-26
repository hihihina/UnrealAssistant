#include "Mesh/UnrealAssistantStaticMeshWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Mesh/UnrealAssistantStaticMeshStructureWriter.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/BodySetup.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* StaticMeshPatchHint = TEXT("Use export_asset_json first to inspect writable StaticMesh routes under /defaults, /material_slots, /sockets, and /collision.");

	enum class EStaticMeshRouteTargetKind : uint8
	{
		Defaults,
		MaterialSlot,
		Socket,
		Collision
	};

	enum class EStaticMeshFieldKind : uint8
	{
		LightMapResolution,
		LightMapCoordinateIndex,
		Material,
		SocketTag,
		SocketLocation,
		SocketRotation,
		SocketScale,
		SimplePhysicalMaterial,
		DoubleSidedGeometry
	};

	struct FResolvedStaticMeshPath
	{
		FString Path;
		EStaticMeshRouteTargetKind TargetKind = EStaticMeshRouteTargetKind::Defaults;
		EStaticMeshFieldKind FieldKind = EStaticMeshFieldKind::LightMapResolution;
		FString Selector;
		int32 ArrayIndex = INDEX_NONE;
		FString Name;
		FString SecondaryName;
	};

	struct FUnrealAssistantStaticMeshPatchStep
	{
		FResolvedStaticMeshPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		int32 IntegerValue = 0;
		bool BoolValue = false;
		FVector VectorValue = FVector::ZeroVector;
		FRotator RotatorValue = FRotator::ZeroRotator;
		UMaterialInterface* MaterialValue = nullptr;
		UPhysicalMaterial* PhysicalMaterialValue = nullptr;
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
		const FString& Hint = StaticMeshPatchHint)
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

	bool TryGetStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		return Object.IsValid() && Object->TryGetStringField(FieldName, OutValue);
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
		FResolvedStaticMeshPath& OutTarget,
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

	bool TryResolveSocketTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Selector,
		FResolvedStaticMeshPath& OutTarget,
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
				OutReason = TEXT("Resolved socket entry is missing a stable name.");
				return false;
			}

			OutTarget.ArrayIndex = ResolvedIndex;
			return true;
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
			if (!TryGetStringField(SocketObject, TEXT("name"), SocketName) || SocketName.IsEmpty())
			{
				continue;
			}

			if (!SocketName.Equals(Selector, ESearchCase::IgnoreCase))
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
		return true;
	}

	bool TryResolveCollisionTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		FResolvedStaticMeshPath& OutTarget,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> CollisionObject;
		if (!TryGetObjectField(Snapshot, TEXT("collision"), CollisionObject))
		{
			OutReason = TEXT("Preview snapshot is missing the collision object.");
			return false;
		}

		bool bHasBodySetup = false;
		if (!CollisionObject->TryGetBoolField(TEXT("has_body_setup"), bHasBodySetup) || !bHasBodySetup)
		{
			OutReason = TEXT("This StaticMesh does not currently expose a BodySetup, so /collision Layer 1 routes are unavailable.");
			return false;
		}

		return true;
	}

	bool TryResolveTargetFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Path,
		FResolvedStaticMeshPath& OutTarget,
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

		if (Tokens.Num() == 2 && Tokens[0].Equals(TEXT("defaults"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = EStaticMeshRouteTargetKind::Defaults;
			if (Tokens[1].Equals(TEXT("light_map_resolution"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EStaticMeshFieldKind::LightMapResolution;
				return true;
			}

			if (Tokens[1].Equals(TEXT("light_map_coordinate_index"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EStaticMeshFieldKind::LightMapCoordinateIndex;
				return true;
			}

			OutReason = TEXT("Only /defaults/light_map_resolution and /defaults/light_map_coordinate_index are writable StaticMesh defaults routes.");
			return false;
		}

		if (Tokens.Num() == 3
			&& Tokens[0].Equals(TEXT("material_slots"), ESearchCase::CaseSensitive)
			&& Tokens[2].Equals(TEXT("material"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = EStaticMeshRouteTargetKind::MaterialSlot;
			OutTarget.FieldKind = EStaticMeshFieldKind::Material;
			OutTarget.Selector = Tokens[1];
			return TryResolveMaterialSlotTarget(Snapshot, OutTarget.Selector, OutTarget, OutReason);
		}

		if (Tokens.Num() >= 3 && Tokens[0].Equals(TEXT("sockets"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = EStaticMeshRouteTargetKind::Socket;
			OutTarget.Selector = Tokens[1];
			if (!TryResolveSocketTarget(Snapshot, OutTarget.Selector, OutTarget, OutReason))
			{
				return false;
			}

			if (Tokens.Num() == 3 && Tokens[2].Equals(TEXT("tag"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EStaticMeshFieldKind::SocketTag;
				return true;
			}

			if (Tokens.Num() == 4 && Tokens[2].Equals(TEXT("relative_transform"), ESearchCase::CaseSensitive))
			{
				if (Tokens[3].Equals(TEXT("location"), ESearchCase::CaseSensitive))
				{
					OutTarget.FieldKind = EStaticMeshFieldKind::SocketLocation;
					return true;
				}

				if (Tokens[3].Equals(TEXT("rotation"), ESearchCase::CaseSensitive))
				{
					OutTarget.FieldKind = EStaticMeshFieldKind::SocketRotation;
					return true;
				}

				if (Tokens[3].Equals(TEXT("scale"), ESearchCase::CaseSensitive))
				{
					OutTarget.FieldKind = EStaticMeshFieldKind::SocketScale;
					return true;
				}
			}

			OutReason = TEXT("Socket routes must use /sockets/<socket>/tag or /sockets/<socket>/relative_transform/location|rotation|scale.");
			return false;
		}

		if (Tokens.Num() == 2 && Tokens[0].Equals(TEXT("collision"), ESearchCase::CaseSensitive))
		{
			OutTarget.TargetKind = EStaticMeshRouteTargetKind::Collision;
			if (!TryResolveCollisionTarget(Snapshot, OutTarget, OutReason))
			{
				return false;
			}

			if (Tokens[1].Equals(TEXT("simple_physical_material"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EStaticMeshFieldKind::SimplePhysicalMaterial;
				return true;
			}

			if (Tokens[1].Equals(TEXT("double_sided_geometry"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = EStaticMeshFieldKind::DoubleSidedGeometry;
				return true;
			}

			OutReason = TEXT("Collision routes must use /collision/simple_physical_material or /collision/double_sided_geometry.");
			return false;
		}

		OutReason = TEXT("StaticMesh Layer 1 routes must stay within /defaults, /material_slots, /sockets, or /collision.");
		return false;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedStaticMeshPath& Target)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Target.TargetKind == EStaticMeshRouteTargetKind::Defaults)
		{
			TSharedPtr<FJsonObject> DefaultsObject;
			if (!TryGetObjectField(Snapshot, TEXT("defaults"), DefaultsObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			const TCHAR* FieldName = Target.FieldKind == EStaticMeshFieldKind::LightMapResolution
				? TEXT("light_map_resolution")
				: TEXT("light_map_coordinate_index");
			if (const TSharedPtr<FJsonValue>* Value = DefaultsObject->Values.Find(FieldName))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		if (Target.TargetKind == EStaticMeshRouteTargetKind::MaterialSlot)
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

		if (Target.TargetKind == EStaticMeshRouteTargetKind::Socket)
		{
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

			if (Target.FieldKind == EStaticMeshFieldKind::SocketTag)
			{
				if (const TSharedPtr<FJsonValue>* Value = SocketObject->Values.Find(TEXT("tag")))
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

			const TCHAR* FieldName = Target.FieldKind == EStaticMeshFieldKind::SocketLocation
				? TEXT("location")
				: (Target.FieldKind == EStaticMeshFieldKind::SocketRotation ? TEXT("rotation") : TEXT("scale"));
			if (const TSharedPtr<FJsonValue>* Value = RelativeTransformObject->Values.Find(FieldName))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> CollisionObject;
		if (!TryGetObjectField(Snapshot, TEXT("collision"), CollisionObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TCHAR* FieldName = Target.FieldKind == EStaticMeshFieldKind::SimplePhysicalMaterial
			? TEXT("simple_physical_material")
			: TEXT("double_sided_geometry");
		if (const TSharedPtr<FJsonValue>* Value = CollisionObject->Values.Find(FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantStaticMeshPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("StaticMesh route '%s' only supports replace."), *Operation.Path),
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
		case EStaticMeshFieldKind::LightMapResolution:
		case EStaticMeshFieldKind::LightMapCoordinateIndex:
		{
			if (!TryReadFiniteInteger(Operation.Value, OutStep.IntegerValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("StaticMesh default routes expect an integer number."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			if (OutStep.IntegerValue < 0)
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("StaticMesh default integer routes do not accept negative values."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueNumber>(OutStep.IntegerValue);
			return true;
		}

		case EStaticMeshFieldKind::Material:
		{
			FString ReferencePath;
			if (!TryReadOptionalReferenceString(Operation.Value, ReferencePath))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("StaticMesh material routes expect a material asset reference string or null."),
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

		case EStaticMeshFieldKind::SocketTag:
		{
			FString TagValue;
			if (!TryReadString(Operation.Value, TagValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("StaticMesh socket tag routes expect a string."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(TagValue);
			return true;
		}

		case EStaticMeshFieldKind::SocketLocation:
		case EStaticMeshFieldKind::SocketScale:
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

		case EStaticMeshFieldKind::SocketRotation:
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

		case EStaticMeshFieldKind::SimplePhysicalMaterial:
		{
			FString ReferencePath;
			if (!TryReadOptionalReferenceString(Operation.Value, ReferencePath))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("StaticMesh collision simple_physical_material expects a physical material reference string or null."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			FString ResolveObjectReason;
			FString StableReference;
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

		case EStaticMeshFieldKind::DoubleSidedGeometry:
		{
			if (!TryReadBool(Operation.Value, OutStep.BoolValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("StaticMesh collision double_sided_geometry expects a boolean."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueNumber>(OutStep.BoolValue ? 1 : 0);
			return true;
		}
		}

		OutError = MakePatchError(TEXT("INTERNAL_ERROR"), TEXT("Unhandled StaticMesh patch field kind."), AssetData.PackageName.ToString(), Operation.Path);
		return false;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantStaticMeshPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("Preview snapshot is invalid.");
			return false;
		}

		if (Step.Target.TargetKind == EStaticMeshRouteTargetKind::Defaults)
		{
			TSharedPtr<FJsonObject> DefaultsObject;
			if (!TryGetObjectField(Snapshot, TEXT("defaults"), DefaultsObject))
			{
				OutReason = TEXT("Preview snapshot is missing the defaults object.");
				return false;
			}

			const TCHAR* FieldName = Step.Target.FieldKind == EStaticMeshFieldKind::LightMapResolution
				? TEXT("light_map_resolution")
				: TEXT("light_map_coordinate_index");
			DefaultsObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}

		if (Step.Target.TargetKind == EStaticMeshRouteTargetKind::MaterialSlot)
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

		if (Step.Target.TargetKind == EStaticMeshRouteTargetKind::Socket)
		{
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

			if (Step.Target.FieldKind == EStaticMeshFieldKind::SocketTag)
			{
				SocketObject->SetField(TEXT("tag"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				return true;
			}

			TSharedPtr<FJsonObject> RelativeTransformObject;
			if (!TryGetObjectField(SocketObject, TEXT("relative_transform"), RelativeTransformObject))
			{
				OutReason = TEXT("Preview snapshot socket entry is missing relative_transform.");
				return false;
			}

			const TCHAR* FieldName = Step.Target.FieldKind == EStaticMeshFieldKind::SocketLocation
				? TEXT("location")
				: (Step.Target.FieldKind == EStaticMeshFieldKind::SocketRotation ? TEXT("rotation") : TEXT("scale"));
			RelativeTransformObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}

		TSharedPtr<FJsonObject> CollisionObject;
		if (!TryGetObjectField(Snapshot, TEXT("collision"), CollisionObject))
		{
			OutReason = TEXT("Preview snapshot is missing the collision object.");
			return false;
		}

		const TCHAR* FieldName = Step.Target.FieldKind == EStaticMeshFieldKind::SimplePhysicalMaterial
			? TEXT("simple_physical_material")
			: TEXT("double_sided_geometry");
		CollisionObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantStaticMeshPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantStaticMeshPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromPatchSteps(
		const TArray<FUnrealAssistantStaticMeshPatchStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantStaticMeshPatchStep& Step : Steps)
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
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantStaticMeshPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantStaticMeshPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current StaticMesh value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryResolveLiveMaterialSlotIndex(
		UStaticMesh* StaticMesh,
		const FResolvedStaticMeshPath& Target,
		int32& OutIndex,
		FString& OutReason)
	{
		OutIndex = INDEX_NONE;
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		const TArray<FStaticMaterial>& StaticMaterials = StaticMesh->GetStaticMaterials();
		if (StaticMaterials.IsValidIndex(Target.ArrayIndex))
		{
			const FStaticMaterial& Candidate = StaticMaterials[Target.ArrayIndex];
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
		for (int32 Index = 0; Index < StaticMaterials.Num(); ++Index)
		{
			const FStaticMaterial& Candidate = StaticMaterials[Index];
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
				OutReason = FString::Printf(TEXT("Material slot '%s' became ambiguous in the live StaticMesh."), *Target.Selector);
				return false;
			}

			MatchIndex = Index;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Material slot '%s' no longer exists in the live StaticMesh."), *Target.Selector);
			return false;
		}

		OutIndex = MatchIndex;
		return true;
	}

	bool TryResolveLiveSocket(
		UStaticMesh* StaticMesh,
		const FResolvedStaticMeshPath& Target,
		UStaticMeshSocket*& OutSocket,
		FString& OutReason)
	{
		OutSocket = nullptr;
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		if (StaticMesh->Sockets.IsValidIndex(Target.ArrayIndex))
		{
			UStaticMeshSocket* Candidate = StaticMesh->Sockets[Target.ArrayIndex];
			if (Candidate != nullptr && Candidate->SocketName.ToString().Equals(Target.Name, ESearchCase::IgnoreCase))
			{
				OutSocket = Candidate;
				return true;
			}
		}

		UStaticMeshSocket* MatchSocket = nullptr;
		for (UStaticMeshSocket* Candidate : StaticMesh->Sockets)
		{
			if (Candidate == nullptr || !Candidate->SocketName.ToString().Equals(Target.Name, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchSocket != nullptr)
			{
				OutReason = FString::Printf(TEXT("Socket '%s' became ambiguous in the live StaticMesh."), *Target.Name);
				return false;
			}

			MatchSocket = Candidate;
		}

		if (MatchSocket == nullptr)
		{
			OutReason = FString::Printf(TEXT("Socket '%s' no longer exists in the live StaticMesh."), *Target.Name);
			return false;
		}

		OutSocket = MatchSocket;
		return true;
	}

	bool TryApplyPatchSteps(
		UStaticMesh* StaticMesh,
		const TArray<FUnrealAssistantStaticMeshPatchStep>& Steps,
		FString& OutReason)
	{
		if (StaticMesh == nullptr)
		{
			OutReason = TEXT("StaticMesh is null.");
			return false;
		}

		TArray<FStaticMaterial> StaticMaterials = StaticMesh->GetStaticMaterials();
		bool bMaterialsModified = false;
		bool bCollisionModified = false;

		StaticMesh->Modify();
		StaticMesh->PreEditChange(nullptr);

		UBodySetup* BodySetup = StaticMesh->GetBodySetup();
		for (const FUnrealAssistantStaticMeshPatchStep& Step : Steps)
		{
			switch (Step.Target.FieldKind)
			{
			case EStaticMeshFieldKind::LightMapResolution:
				StaticMesh->SetLightMapResolution(Step.IntegerValue);
				break;

			case EStaticMeshFieldKind::LightMapCoordinateIndex:
				StaticMesh->SetLightMapCoordinateIndex(Step.IntegerValue);
				break;

			case EStaticMeshFieldKind::Material:
			{
				int32 MaterialIndex = INDEX_NONE;
				if (!TryResolveLiveMaterialSlotIndex(StaticMesh, Step.Target, MaterialIndex, OutReason))
				{
					return false;
				}

				if (!StaticMaterials.IsValidIndex(MaterialIndex))
				{
					OutReason = FString::Printf(TEXT("Material slot index %d is no longer valid."), MaterialIndex);
					return false;
				}

				StaticMaterials[MaterialIndex].MaterialInterface = Step.MaterialValue;
				bMaterialsModified = true;
				break;
			}

			case EStaticMeshFieldKind::SocketTag:
			case EStaticMeshFieldKind::SocketLocation:
			case EStaticMeshFieldKind::SocketRotation:
			case EStaticMeshFieldKind::SocketScale:
			{
				UStaticMeshSocket* Socket = nullptr;
				if (!TryResolveLiveSocket(StaticMesh, Step.Target, Socket, OutReason))
				{
					return false;
				}

				Socket->Modify();
				if (Step.Target.FieldKind == EStaticMeshFieldKind::SocketTag)
				{
					Socket->Tag = Step.NewValue->AsString();
				}
				else if (Step.Target.FieldKind == EStaticMeshFieldKind::SocketLocation)
				{
					Socket->RelativeLocation = Step.VectorValue;
				}
				else if (Step.Target.FieldKind == EStaticMeshFieldKind::SocketRotation)
				{
					Socket->RelativeRotation = Step.RotatorValue;
				}
				else
				{
					Socket->RelativeScale = Step.VectorValue;
				}
				break;
			}

			case EStaticMeshFieldKind::SimplePhysicalMaterial:
			case EStaticMeshFieldKind::DoubleSidedGeometry:
			{
				if (BodySetup == nullptr)
				{
					OutReason = TEXT("The live StaticMesh no longer has a BodySetup for /collision routes.");
					return false;
				}

				BodySetup->Modify();
				if (Step.Target.FieldKind == EStaticMeshFieldKind::SimplePhysicalMaterial)
				{
					BodySetup->PhysMaterial = Step.PhysicalMaterialValue;
				}
				else
				{
					BodySetup->bDoubleSidedGeometry = Step.BoolValue;
				}

				bCollisionModified = true;
				break;
			}
			}
		}

		if (bMaterialsModified)
		{
			StaticMesh->SetStaticMaterials(StaticMaterials);
		}

		if (bCollisionModified && BodySetup != nullptr)
		{
			BodySetup->InvalidatePhysicsData();
			BodySetup->CreatePhysicsMeshes();
		}

		StaticMesh->PostEditChange();
		StaticMesh->MarkPackageDirty();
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

		TArray<FUnrealAssistantStaticMeshPatchStep> PatchSteps;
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
		if (!TryApplyPatchSteps(StaticMesh, PatchSteps, ApplyReason))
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

bool FUnrealAssistantStaticMeshWriter::ExecutePatch(
	const FAssetData& AssetData,
	UStaticMesh* StaticMesh,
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
		if (UnrealAssistant::StaticMeshStructure::HasExactStructureRoute(Operation.Path))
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
			TEXT("StaticMesh Layer 2 exact collection requests under /sockets, /material_slots, and /collision must currently be sent separately from StaticMesh Layer 1 /defaults, /material_slots/<slot>/material, /sockets/<socket>/..., and /collision/... routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			UnrealAssistant::StaticMeshStructure::GetStructurePatchHint()
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return UnrealAssistant::StaticMeshStructure::ExecutePatch(
			AssetData,
			StaticMesh,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoSave,
			OutResult);
	}

	return ExecutePatchInternal(
		AssetData,
		StaticMesh,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoSave,
		OutResult);
}
