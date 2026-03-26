#include "World/UnrealAssistantWorldWriter.h"

#include "World/UnrealAssistantWorldStructureWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/LevelStreaming.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* WorldPatchHint = TEXT("Use export_asset_json first and patch supported World /world_settings or /streaming_levels routes.");

	enum class EWorldRouteTargetKind : uint8
	{
		WorldSettings,
		StreamingLevel
	};

	enum class EWorldFieldKind : uint8
	{
		WorldToMeters,
		EnableWorldBoundsChecks,
		KillZ,
		GlobalGravitySet,
		WorldGravityZ,
		DefaultGameMode,
		StreamingShouldBeLoaded,
		StreamingShouldBeVisible,
		StreamingShouldBeVisibleInEditor,
		StreamingLevelTransform
	};

	struct FWorldRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectName;
		const TCHAR* ValueField;
		EWorldFieldKind FieldKind;
	};

	struct FResolvedWorldRouteBinding
	{
		FString RoutePath;
		FString ObjectName;
		FString ValueField;
		FString StreamingLevelPackageName;
		EWorldRouteTargetKind TargetKind = EWorldRouteTargetKind::WorldSettings;
		EWorldFieldKind FieldKind = EWorldFieldKind::WorldToMeters;
		int32 StreamingLevelIndex = INDEX_NONE;
	};

	struct FUnrealAssistantWorldPatchStep
	{
		FResolvedWorldRouteBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	const FWorldRouteSpec WorldRouteSpecs[] = {
		{ TEXT("/world_settings/world_to_meters"), TEXT("world_settings"), TEXT("world_to_meters"), EWorldFieldKind::WorldToMeters },
		{ TEXT("/world_settings/enable_world_bounds_checks"), TEXT("world_settings"), TEXT("enable_world_bounds_checks"), EWorldFieldKind::EnableWorldBoundsChecks },
		{ TEXT("/world_settings/kill_z"), TEXT("world_settings"), TEXT("kill_z"), EWorldFieldKind::KillZ },
		{ TEXT("/world_settings/global_gravity_set"), TEXT("world_settings"), TEXT("global_gravity_set"), EWorldFieldKind::GlobalGravitySet },
		{ TEXT("/world_settings/world_gravity_z"), TEXT("world_settings"), TEXT("world_gravity_z"), EWorldFieldKind::WorldGravityZ },
		{ TEXT("/world_settings/default_game_mode"), TEXT("world_settings"), TEXT("default_game_mode"), EWorldFieldKind::DefaultGameMode }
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

	FString EncodeJsonPointerToken(const FString& Token)
	{
		FString Encoded = Token;
		Encoded.ReplaceInline(TEXT("~"), TEXT("~0"), ESearchCase::CaseSensitive);
		Encoded.ReplaceInline(TEXT("/"), TEXT("~1"), ESearchCase::CaseSensitive);
		return Encoded;
	}

	const FWorldRouteSpec* FindWorldSettingsRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FWorldRouteSpec& Spec : WorldRouteSpecs)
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
		const FString& Hint = WorldPatchHint)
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

	bool TryGetRootObject(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedWorldRouteBinding& Binding,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		if (Binding.TargetKind == EWorldRouteTargetKind::WorldSettings)
		{
			return TryGetObjectField(Snapshot, TEXT("world_settings"), OutObject);
		}

		const TArray<TSharedPtr<FJsonValue>>* StreamingLevels = nullptr;
		if (!Snapshot->TryGetArrayField(TEXT("streaming_levels"), StreamingLevels) ||
			StreamingLevels == nullptr ||
			!StreamingLevels->IsValidIndex(Binding.StreamingLevelIndex))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>& EntryValue = (*StreamingLevels)[Binding.StreamingLevelIndex];
		if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
		{
			return false;
		}

		OutObject = EntryValue->AsObject();
		return OutObject.IsValid();
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedWorldRouteBinding& Binding)
	{
		TSharedPtr<FJsonObject> TargetObject;
		if (!TryGetRootObject(Snapshot, Binding, TargetObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = TargetObject->Values.Find(Binding.ValueField))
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

	bool TryResolveGameModeClassReference(
		const FString& InputPath,
		TSubclassOf<AGameModeBase>& OutClass,
		FString& OutCanonicalPath,
		FString& OutReason)
	{
		OutClass = nullptr;
		OutCanonicalPath.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			return true;
		}

		auto NormalizeToClassPath = [](const FString& InPath, FString& OutPath) -> bool
		{
			if (InPath.IsEmpty())
			{
				return false;
			}

			if (InPath.Contains(TEXT(".")))
			{
				const int32 DotIndex = InPath.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
				if (DotIndex == INDEX_NONE)
				{
					return false;
				}

				const FString PackagePath = InPath.Left(DotIndex);
				FString ObjectName = InPath.Mid(DotIndex + 1);
				if (!ObjectName.EndsWith(TEXT("_C"), ESearchCase::CaseSensitive))
				{
					ObjectName += TEXT("_C");
				}

				OutPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *ObjectName);
				return true;
			}

			if (FPackageName::IsValidLongPackageName(InPath))
			{
				const FString AssetName = FPackageName::GetLongPackageAssetName(InPath);
				if (!AssetName.IsEmpty())
				{
					OutPath = FString::Printf(TEXT("%s.%s_C"), *InPath, *AssetName);
					return true;
				}
			}

			return false;
		};

		FString ClassPath = Candidate;
		if (!NormalizeToClassPath(Candidate, ClassPath))
		{
			OutReason = FString::Printf(TEXT("GameMode class reference '%s' is not a valid class path."), *Candidate);
			return false;
		}

		FSoftClassPath SoftClassPath(ClassPath);
		UClass* LoadedClass = SoftClassPath.TryLoadClass<AGameModeBase>();
		if (LoadedClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("GameMode class '%s' could not be loaded."), *ClassPath);
			return false;
		}

		if (!LoadedClass->IsChildOf(AGameModeBase::StaticClass()))
		{
			OutReason = FString::Printf(TEXT("Class '%s' is not a GameModeBase class."), *LoadedClass->GetPathName());
			return false;
		}

		OutClass = LoadedClass;
		OutCanonicalPath = LoadedClass->GetPathName();
		return true;
	}

	TSharedPtr<FJsonValue> MakeVectorJsonValue(const FVector& Vector)
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetNumberField(TEXT("x"), Vector.X);
		Object->SetNumberField(TEXT("y"), Vector.Y);
		Object->SetNumberField(TEXT("z"), Vector.Z);
		return MakeShared<FJsonValueObject>(Object);
	}

	TSharedPtr<FJsonValue> MakeRotatorJsonValue(const FRotator& Rotator)
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetNumberField(TEXT("pitch"), Rotator.Pitch);
		Object->SetNumberField(TEXT("yaw"), Rotator.Yaw);
		Object->SetNumberField(TEXT("roll"), Rotator.Roll);
		return MakeShared<FJsonValueObject>(Object);
	}

	TSharedPtr<FJsonValue> MakeTransformJsonValue(const FTransform& Transform)
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetField(TEXT("location"), MakeVectorJsonValue(Transform.GetLocation()));
		Object->SetField(TEXT("rotation"), MakeRotatorJsonValue(Transform.Rotator()));
		Object->SetField(TEXT("scale"), MakeVectorJsonValue(Transform.GetScale3D()));
		return MakeShared<FJsonValueObject>(Object);
	}

	bool TryReadVectorObject(const TSharedPtr<FJsonObject>& Object, FVector& OutVector, FString& OutReason)
	{
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		if (!Object.IsValid() ||
			!Object->TryGetNumberField(TEXT("x"), X) ||
			!Object->TryGetNumberField(TEXT("y"), Y) ||
			!Object->TryGetNumberField(TEXT("z"), Z) ||
			!FMath::IsFinite(X) ||
			!FMath::IsFinite(Y) ||
			!FMath::IsFinite(Z))
		{
			OutReason = TEXT("Expected a vector object with finite x, y, and z fields.");
			return false;
		}

		OutVector = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
		return true;
	}

	bool TryReadRotatorObject(const TSharedPtr<FJsonObject>& Object, FRotator& OutRotator, FString& OutReason)
	{
		double Pitch = 0.0;
		double Yaw = 0.0;
		double Roll = 0.0;
		if (!Object.IsValid() ||
			!Object->TryGetNumberField(TEXT("pitch"), Pitch) ||
			!Object->TryGetNumberField(TEXT("yaw"), Yaw) ||
			!Object->TryGetNumberField(TEXT("roll"), Roll) ||
			!FMath::IsFinite(Pitch) ||
			!FMath::IsFinite(Yaw) ||
			!FMath::IsFinite(Roll))
		{
			OutReason = TEXT("Expected a rotator object with finite pitch, yaw, and roll fields.");
			return false;
		}

		OutRotator = FRotator(static_cast<float>(Pitch), static_cast<float>(Yaw), static_cast<float>(Roll));
		return true;
	}

	bool TryReadTransformInput(const TSharedPtr<FJsonValue>& Value, FTransform& OutTransform, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a transform object.");
			return false;
		}

		const TSharedPtr<FJsonObject> Object = Value->AsObject();
		if (!Object.IsValid())
		{
			OutReason = TEXT("Expected a transform object.");
			return false;
		}

		const TSharedPtr<FJsonObject>* LocationObject = nullptr;
		const TSharedPtr<FJsonObject>* RotationObject = nullptr;
		const TSharedPtr<FJsonObject>* ScaleObject = nullptr;
		if (!Object->TryGetObjectField(TEXT("location"), LocationObject) ||
			!Object->TryGetObjectField(TEXT("rotation"), RotationObject) ||
			!Object->TryGetObjectField(TEXT("scale"), ScaleObject) ||
			LocationObject == nullptr ||
			RotationObject == nullptr ||
			ScaleObject == nullptr)
		{
			OutReason = TEXT("Transform objects must include location, rotation, and scale objects.");
			return false;
		}

		FVector Location = FVector::ZeroVector;
		FVector Scale = FVector::OneVector;
		FRotator Rotation = FRotator::ZeroRotator;
		if (!TryReadVectorObject(*LocationObject, Location, OutReason) ||
			!TryReadRotatorObject(*RotationObject, Rotation, OutReason) ||
			!TryReadVectorObject(*ScaleObject, Scale, OutReason))
		{
			return false;
		}

		OutTransform = FTransform(Rotation, Location, Scale);
		return true;
	}

	bool TryResolveStreamingLevelIndex(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& SelectorToken,
		int32& OutIndex,
		FString& OutPackageName,
		FString& OutReason)
	{
		OutIndex = INDEX_NONE;
		OutPackageName.Reset();

		const TArray<TSharedPtr<FJsonValue>>* StreamingLevels = nullptr;
		if (!Snapshot.IsValid() || !Snapshot->TryGetArrayField(TEXT("streaming_levels"), StreamingLevels) || StreamingLevels == nullptr)
		{
			OutReason = TEXT("World snapshot is missing streaming_levels.");
			return false;
		}

		const FString DecodedSelector = DecodeJsonPointerToken(SelectorToken);
		if (DecodedSelector.IsNumeric())
		{
			const int32 Index = FCString::Atoi(*DecodedSelector);
			if (!StreamingLevels->IsValidIndex(Index))
			{
				OutReason = FString::Printf(TEXT("Streaming level index '%s' is out of range."), *DecodedSelector);
				return false;
			}

			const TSharedPtr<FJsonValue>& EntryValue = (*StreamingLevels)[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Streaming level entry %d is invalid."), Index);
				return false;
			}

			const TSharedPtr<FJsonObject> EntryObject = EntryValue->AsObject();
			if (!EntryObject.IsValid() || !EntryObject->TryGetStringField(TEXT("package_name"), OutPackageName))
			{
				OutReason = FString::Printf(TEXT("Streaming level entry %d is missing package_name."), Index);
				return false;
			}

			OutIndex = Index;
			return true;
		}

		int32 MatchedIndex = INDEX_NONE;
		FString MatchedPackageName;
		for (int32 Index = 0; Index < StreamingLevels->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = (*StreamingLevels)[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> EntryObject = EntryValue->AsObject();
			if (!EntryObject.IsValid())
			{
				continue;
			}

			FString PackageName;
			if (!EntryObject->TryGetStringField(TEXT("package_name"), PackageName))
			{
				continue;
			}

			const bool bMatchesPackage = PackageName.Equals(DecodedSelector, ESearchCase::CaseSensitive);
			const bool bMatchesAssetName = FPackageName::GetLongPackageAssetName(PackageName).Equals(DecodedSelector, ESearchCase::CaseSensitive);
			if (!bMatchesPackage && !bMatchesAssetName)
			{
				continue;
			}

			if (MatchedIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(
					TEXT("Streaming level selector '%s' is ambiguous. Use an index or the full encoded package path such as '%s'."),
					*DecodedSelector,
					*EncodeJsonPointerToken(PackageName));
				return false;
			}

			MatchedIndex = Index;
			MatchedPackageName = PackageName;
		}

		if (MatchedIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Streaming level '%s' was not found."), *DecodedSelector);
			return false;
		}

		OutIndex = MatchedIndex;
		OutPackageName = MatchedPackageName;
		return true;
	}

	bool TryParseStreamingLevelRoute(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Path,
		FResolvedWorldRouteBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};

		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 4 ||
			!Tokens[0].Equals(TEXT("streaming_levels"), ESearchCase::CaseSensitive) ||
			!Tokens[2].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("World streaming-level routes must be shaped like /streaming_levels/<LevelIndexOrEncodedPackage>/properties/<field>.");
			return false;
		}

		int32 StreamingLevelIndex = INDEX_NONE;
		FString StreamingLevelPackageName;
		if (!TryResolveStreamingLevelIndex(Snapshot, Tokens[1], StreamingLevelIndex, StreamingLevelPackageName, OutReason))
		{
			return false;
		}

		const FString FieldToken = DecodeJsonPointerToken(Tokens[3]);
		EWorldFieldKind FieldKind = EWorldFieldKind::StreamingShouldBeLoaded;
		if (FieldToken.Equals(TEXT("should_be_loaded"), ESearchCase::CaseSensitive))
		{
			FieldKind = EWorldFieldKind::StreamingShouldBeLoaded;
		}
		else if (FieldToken.Equals(TEXT("should_be_visible"), ESearchCase::CaseSensitive))
		{
			FieldKind = EWorldFieldKind::StreamingShouldBeVisible;
		}
		else if (FieldToken.Equals(TEXT("should_be_visible_in_editor"), ESearchCase::CaseSensitive))
		{
			FieldKind = EWorldFieldKind::StreamingShouldBeVisibleInEditor;
		}
		else if (FieldToken.Equals(TEXT("level_transform"), ESearchCase::CaseSensitive))
		{
			FieldKind = EWorldFieldKind::StreamingLevelTransform;
		}
		else
		{
			OutReason = TEXT("Only should_be_loaded, should_be_visible, should_be_visible_in_editor, and level_transform are currently writable on existing streaming levels.");
			return false;
		}

		OutBinding.RoutePath = NormalizedPath;
		OutBinding.ObjectName = TEXT("streaming_levels");
		OutBinding.ValueField = FieldToken;
		OutBinding.StreamingLevelPackageName = StreamingLevelPackageName;
		OutBinding.TargetKind = EWorldRouteTargetKind::StreamingLevel;
		OutBinding.FieldKind = FieldKind;
		OutBinding.StreamingLevelIndex = StreamingLevelIndex;
		return true;
	}

	bool TryResolveRouteBinding(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Path,
		FResolvedWorldRouteBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (const FWorldRouteSpec* Spec = FindWorldSettingsRouteSpec(Path))
		{
			OutBinding.RoutePath = Spec->Path;
			OutBinding.ObjectName = Spec->ObjectName;
			OutBinding.ValueField = Spec->ValueField;
			OutBinding.TargetKind = EWorldRouteTargetKind::WorldSettings;
			OutBinding.FieldKind = Spec->FieldKind;
			return true;
		}

		return TryParseStreamingLevelRoute(Snapshot, Path, OutBinding, OutReason);
	}

	bool TryCanonicalizeValue(
		const FResolvedWorldRouteBinding& Binding,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Binding.FieldKind)
		{
		case EWorldFieldKind::EnableWorldBoundsChecks:
		case EWorldFieldKind::GlobalGravitySet:
		case EWorldFieldKind::StreamingShouldBeLoaded:
		case EWorldFieldKind::StreamingShouldBeVisible:
		case EWorldFieldKind::StreamingShouldBeVisibleInEditor:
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
		case EWorldFieldKind::WorldToMeters:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a finite numeric value.");
				return false;
			}

			if (NumberValue <= 0.0)
			{
				OutReason = TEXT("world_to_meters must be greater than zero.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}
		case EWorldFieldKind::KillZ:
		case EWorldFieldKind::WorldGravityZ:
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
		case EWorldFieldKind::DefaultGameMode:
		{
			FString ReferencePath;
			if (!TryReadReferenceInput(InputValue, ReferencePath, OutReason))
			{
				return false;
			}

			TSubclassOf<AGameModeBase> LoadedClass;
			FString CanonicalPath;
			if (!TryResolveGameModeClassReference(ReferencePath, LoadedClass, CanonicalPath, OutReason))
			{
				return false;
			}

			OutValue = ReferencePath.IsEmpty()
				? MakeShared<FJsonValueString>(FString())
				: MakeShared<FJsonValueString>(CanonicalPath);
			return true;
		}
		case EWorldFieldKind::StreamingLevelTransform:
		{
			FTransform Transform = FTransform::Identity;
			if (!TryReadTransformInput(InputValue, Transform, OutReason))
			{
				return false;
			}

			OutValue = MakeTransformJsonValue(Transform);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported World patch field.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantWorldPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantWorldPatchStep& Step : Steps)
		{
			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetRootObject(OutPreviewSnapshot, Step.Binding, TargetObject))
			{
				OutReason = FString::Printf(TEXT("World preview snapshot is missing route '%s'."), *Step.Binding.RoutePath);
				return false;
			}

			TargetObject->SetField(Step.Binding.ValueField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FUnrealAssistantWorldPatchStep& Step)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Step.Binding.RoutePath;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
	}

	bool DoWritableRouteValuesMatch(
		const TArray<FUnrealAssistantWorldPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantWorldPatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentValue(LeftSnapshot, Step.Binding),
				GetCurrentValue(RightSnapshot, Step.Binding)))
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
		TArray<FUnrealAssistantWorldPatchStep>& OutSteps,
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
					FString::Printf(TEXT("World route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FResolvedWorldRouteBinding Binding;
			FString ResolveReason;
			if (!TryResolveRouteBinding(BeforeSnapshot, Operation.Path, Binding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					ResolveReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use supported /world_settings routes or /streaming_levels/<LevelIndexOrEncodedPackage>/properties/<field> for existing streaming levels.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeValue(Binding, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalReason,
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentValue(BeforeSnapshot, Binding);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current World value and was skipped."), *Binding.RoutePath));
				continue;
			}

			FUnrealAssistantWorldPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Binding = MoveTemp(Binding);
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	ULevelStreaming* FindStreamingLevelByPackageName(UWorld* World, const FString& PackageName)
	{
		if (World == nullptr)
		{
			return nullptr;
		}

		for (ULevelStreaming* StreamingLevel : World->GetStreamingLevels())
		{
			if (StreamingLevel != nullptr && StreamingLevel->GetWorldAssetPackageName().Equals(PackageName, ESearchCase::CaseSensitive))
			{
				return StreamingLevel;
			}
		}

		return nullptr;
	}

	bool TrySetBoolProperty(UObject* Object, const TCHAR* PropertyName, bool bValue, FString& OutReason)
	{
		if (Object == nullptr)
		{
			OutReason = TEXT("Target object is null.");
			return false;
		}

		FBoolProperty* Property = FindFProperty<FBoolProperty>(Object->GetClass(), PropertyName);
		if (Property == nullptr)
		{
			OutReason = FString::Printf(TEXT("Bool property '%s' was not found on %s."), PropertyName, *Object->GetClass()->GetName());
			return false;
		}

		Property->SetPropertyValue_InContainer(Object, bValue);
		return true;
	}

	bool TrySetFloatProperty(UObject* Object, const TCHAR* PropertyName, double Value, FString& OutReason)
	{
		if (Object == nullptr)
		{
			OutReason = TEXT("Target object is null.");
			return false;
		}

		if (FFloatProperty* FloatProperty = FindFProperty<FFloatProperty>(Object->GetClass(), PropertyName))
		{
			FloatProperty->SetPropertyValue_InContainer(Object, static_cast<float>(Value));
			return true;
		}

		if (FDoubleProperty* DoubleProperty = FindFProperty<FDoubleProperty>(Object->GetClass(), PropertyName))
		{
			DoubleProperty->SetPropertyValue_InContainer(Object, Value);
			return true;
		}

		OutReason = FString::Printf(TEXT("Numeric property '%s' was not found on %s."), PropertyName, *Object->GetClass()->GetName());
		return false;
	}

	bool TrySetTransformProperty(UObject* Object, const TCHAR* PropertyName, const FTransform& Transform, FString& OutReason)
	{
		if (Object == nullptr)
		{
			OutReason = TEXT("Target object is null.");
			return false;
		}

		FStructProperty* Property = FindFProperty<FStructProperty>(Object->GetClass(), PropertyName);
		if (Property == nullptr || Property->Struct != TBaseStructure<FTransform>::Get())
		{
			OutReason = FString::Printf(TEXT("Transform property '%s' was not found on %s."), PropertyName, *Object->GetClass()->GetName());
			return false;
		}

		if (FTransform* TargetTransform = Property->ContainerPtrToValuePtr<FTransform>(Object))
		{
			*TargetTransform = Transform;
			return true;
		}

		OutReason = FString::Printf(TEXT("Transform property '%s' could not be updated on %s."), PropertyName, *Object->GetClass()->GetName());
		return false;
	}

	bool TryApplyPatchSteps(UWorld* World, const TArray<FUnrealAssistantWorldPatchStep>& Steps, FString& OutReason)
	{
		if (World == nullptr)
		{
			OutReason = TEXT("World is null.");
			return false;
		}

		AWorldSettings* WorldSettings = World->GetWorldSettings(false, false);
		if (WorldSettings == nullptr)
		{
			OutReason = TEXT("WorldSettings could not be resolved.");
			return false;
		}

		bool bTouchedWorld = false;
		bool bTouchedWorldSettings = false;
		TSet<ULevelStreaming*> TouchedStreamingLevels;

		for (const FUnrealAssistantWorldPatchStep& Step : Steps)
		{
			if (!bTouchedWorld)
			{
				World->Modify();
				bTouchedWorld = true;
			}

			if (Step.Binding.TargetKind == EWorldRouteTargetKind::WorldSettings)
			{
				if (!bTouchedWorldSettings)
				{
					WorldSettings->Modify();
					WorldSettings->PreEditChange(nullptr);
					bTouchedWorldSettings = true;
				}

				switch (Step.Binding.FieldKind)
				{
				case EWorldFieldKind::WorldToMeters:
					WorldSettings->WorldToMeters = static_cast<float>(Step.NewValue->AsNumber());
					break;
				case EWorldFieldKind::EnableWorldBoundsChecks:
					WorldSettings->bEnableWorldBoundsChecks = Step.NewValue->AsBool();
					break;
				case EWorldFieldKind::KillZ:
					WorldSettings->KillZ = static_cast<float>(Step.NewValue->AsNumber());
					break;
				case EWorldFieldKind::GlobalGravitySet:
					WorldSettings->bGlobalGravitySet = Step.NewValue->AsBool();
					break;
				case EWorldFieldKind::WorldGravityZ:
					if (!TrySetFloatProperty(WorldSettings, TEXT("GlobalGravityZ"), Step.NewValue->AsNumber(), OutReason))
					{
						return false;
					}
					break;
				case EWorldFieldKind::DefaultGameMode:
				{
					TSubclassOf<AGameModeBase> DefaultGameModeClass;
					FString CanonicalGameModePath;
					const FString GameModePath = Step.NewValue.IsValid() ? Step.NewValue->AsString() : FString();
					if (!TryResolveGameModeClassReference(GameModePath, DefaultGameModeClass, CanonicalGameModePath, OutReason))
					{
						return false;
					}

					WorldSettings->DefaultGameMode = DefaultGameModeClass;
					break;
				}
				default:
					OutReason = FString::Printf(TEXT("Unsupported WorldSettings patch field for route '%s'."), *Step.Binding.RoutePath);
					return false;
				}

				continue;
			}

			ULevelStreaming* StreamingLevel = FindStreamingLevelByPackageName(World, Step.Binding.StreamingLevelPackageName);
			if (StreamingLevel == nullptr)
			{
				OutReason = FString::Printf(TEXT("Streaming level '%s' could not be resolved in the live World."), *Step.Binding.StreamingLevelPackageName);
				return false;
			}

			if (!TouchedStreamingLevels.Contains(StreamingLevel))
			{
				StreamingLevel->Modify();
				StreamingLevel->PreEditChange(nullptr);
				TouchedStreamingLevels.Add(StreamingLevel);
			}

			switch (Step.Binding.FieldKind)
			{
			case EWorldFieldKind::StreamingShouldBeLoaded:
				if (!TrySetBoolProperty(StreamingLevel, TEXT("bShouldBeLoaded"), Step.NewValue->AsBool(), OutReason))
				{
					return false;
				}
				break;
			case EWorldFieldKind::StreamingShouldBeVisible:
				if (!TrySetBoolProperty(StreamingLevel, TEXT("bShouldBeVisible"), Step.NewValue->AsBool(), OutReason))
				{
					return false;
				}
				break;
			case EWorldFieldKind::StreamingShouldBeVisibleInEditor:
				if (!TrySetBoolProperty(StreamingLevel, TEXT("bShouldBeVisibleInEditor"), Step.NewValue->AsBool(), OutReason))
				{
					return false;
				}
				break;
			case EWorldFieldKind::StreamingLevelTransform:
			{
				FTransform Transform = FTransform::Identity;
				if (!TryReadTransformInput(Step.NewValue, Transform, OutReason))
				{
					return false;
				}

				if (!TrySetTransformProperty(StreamingLevel, TEXT("LevelTransform"), Transform, OutReason))
				{
					return false;
				}
				break;
			}
			default:
				OutReason = FString::Printf(TEXT("Unsupported streaming-level patch field for route '%s'."), *Step.Binding.RoutePath);
				return false;
			}
		}

		if (bTouchedWorldSettings)
		{
			WorldSettings->PostEditChange();
			WorldSettings->MarkPackageDirty();
		}

		for (ULevelStreaming* StreamingLevel : TouchedStreamingLevels)
		{
			if (StreamingLevel != nullptr)
			{
				StreamingLevel->PostEditChange();
				StreamingLevel->MarkPackageDirty();
			}
		}

		if (bTouchedWorld)
		{
			World->MarkPackageDirty();
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UWorld* World,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, World, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantWorldPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantWorldPatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, Step);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("World assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save World assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective World changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(World, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(World, TEXT("World"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("World auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, World, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live World result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantWorldWriter::ExecutePatch(
	const FAssetData& AssetData,
	UWorld* World,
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
		if (UnrealAssistant::WorldStructure::HasExactStructureRoute(Operation.Path))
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
			TEXT("World Layer 2 exact collection requests under /streaming_levels must currently be sent separately from World Layer 1 /world_settings/... and /streaming_levels/<level>/properties/... routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			UnrealAssistant::WorldStructure::GetStructurePatchHint()
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return UnrealAssistant::WorldStructure::ExecutePatch(
			AssetData,
			World,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoSave,
			OutResult);
	}

	return ExecutePatchInternal(AssetData, World, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
