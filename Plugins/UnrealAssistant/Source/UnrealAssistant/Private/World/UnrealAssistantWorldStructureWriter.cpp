#include "World/UnrealAssistantWorldStructureWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EditorLevelUtils.h"
#include "Engine/LevelStreaming.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* WorldStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /streaming_levels block. Do not mix this exact Layer 2 route with World Layer 1 /world_settings/... or /streaming_levels/<level>/properties/... routes.");

	struct FWorldStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
	};

	struct FWorldStreamingLevelSpec
	{
		FString PackageName;
		bool bShouldBeLoaded = false;
		bool bShouldBeVisible = false;
		bool bShouldBeVisibleInEditor = false;
		FTransform LevelTransform = FTransform::Identity;
	};

	struct FUnrealAssistantWorldStructureStep
	{
		const FWorldStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FWorldStreamingLevelSpec> StreamingLevels;
	};

	const FWorldStructureRouteSpec WorldStructureRouteSpec = {
		TEXT("/streaming_levels"),
		TEXT("streaming_levels")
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

	const FWorldStructureRouteSpec* FindStructureRouteSpec(const FString& PatchPath)
	{
		const FString NormalizedPath = NormalizePatchPath(PatchPath);
		return NormalizedPath.Equals(WorldStructureRouteSpec.Path, ESearchCase::CaseSensitive)
			? &WorldStructureRouteSpec
			: nullptr;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = WorldStructurePatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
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

	bool TryGetObjectField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, TSharedPtr<FJsonObject>& OutObject)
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
		if (!Object.IsValid()
			|| !Object->TryGetNumberField(TEXT("x"), X)
			|| !Object->TryGetNumberField(TEXT("y"), Y)
			|| !Object->TryGetNumberField(TEXT("z"), Z)
			|| !FMath::IsFinite(X)
			|| !FMath::IsFinite(Y)
			|| !FMath::IsFinite(Z))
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
		if (!Object.IsValid()
			|| !Object->TryGetNumberField(TEXT("pitch"), Pitch)
			|| !Object->TryGetNumberField(TEXT("yaw"), Yaw)
			|| !Object->TryGetNumberField(TEXT("roll"), Roll)
			|| !FMath::IsFinite(Pitch)
			|| !FMath::IsFinite(Yaw)
			|| !FMath::IsFinite(Roll))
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
		if (!Object->TryGetObjectField(TEXT("location"), LocationObject)
			|| !Object->TryGetObjectField(TEXT("rotation"), RotationObject)
			|| !Object->TryGetObjectField(TEXT("scale"), ScaleObject)
			|| LocationObject == nullptr
			|| RotationObject == nullptr
			|| ScaleObject == nullptr)
		{
			OutReason = TEXT("Transform objects must include location, rotation, and scale objects.");
			return false;
		}

		FVector Location = FVector::ZeroVector;
		FVector Scale = FVector::OneVector;
		FRotator Rotation = FRotator::ZeroRotator;
		if (!TryReadVectorObject(*LocationObject, Location, OutReason)
			|| !TryReadRotatorObject(*RotationObject, Rotation, OutReason)
			|| !TryReadVectorObject(*ScaleObject, Scale, OutReason))
		{
			return false;
		}

		OutTransform = FTransform(Rotation, Location, Scale);
		return true;
	}

	bool TryNormalizeWorldPackageName(const FString& InputPath, FString& OutPackageName, FString& OutReason)
	{
		OutPackageName.Reset();
		OutReason.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			OutReason = TEXT("Streaming level entries must provide a non-empty package_name.");
			return false;
		}

		const FString PackageName = Candidate.Contains(TEXT("."))
			? FPackageName::ObjectPathToPackageName(Candidate)
			: Candidate;
		if (!FPackageName::IsValidLongPackageName(PackageName))
		{
			OutReason = FString::Printf(TEXT("Streaming level package '%s' is not a valid long package path."), *Candidate);
			return false;
		}

		const FString AssetName = FPackageName::GetLongPackageAssetName(PackageName);
		if (AssetName.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("Streaming level package '%s' does not resolve to a valid asset name."), *PackageName);
			return false;
		}

		const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *PackageName, *AssetName);
		if (LoadObject<UWorld>(nullptr, *ObjectPath) == nullptr)
		{
			OutReason = FString::Printf(TEXT("Streaming level world '%s' could not be loaded."), *PackageName);
			return false;
		}

		OutPackageName = PackageName;
		return true;
	}

	bool TryParseStreamingLevelSpec(
		const FString& OwnerWorldPackageName,
		const TSharedPtr<FJsonObject>& EntryObject,
		int32 EntryIndex,
		FWorldStreamingLevelSpec& OutLevel,
		FString& OutReason)
	{
		OutLevel = {};

		if (!EntryObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("World exact /streaming_levels requires each array entry to be an object. Entry %d is invalid."), EntryIndex);
			return false;
		}

		FString InputPackageName;
		if (!TryReadStringField(EntryObject, TEXT("package_name"), InputPackageName))
		{
			OutReason = FString::Printf(TEXT("World exact /streaming_levels entry %d must provide a string 'package_name'."), EntryIndex);
			return false;
		}

		if (!TryNormalizeWorldPackageName(InputPackageName, OutLevel.PackageName, OutReason))
		{
			OutReason = FString::Printf(TEXT("World exact /streaming_levels entry %d has an invalid package_name. %s"), EntryIndex, *OutReason);
			return false;
		}

		if (NormalizeIdentityKey(OutLevel.PackageName) == NormalizeIdentityKey(OwnerWorldPackageName))
		{
			OutReason = FString::Printf(TEXT("World exact /streaming_levels cannot reference the persistent world itself ('%s')."), *OutLevel.PackageName);
			return false;
		}

		if (!TryReadBoolField(EntryObject, TEXT("should_be_loaded"), OutLevel.bShouldBeLoaded)
			|| !TryReadBoolField(EntryObject, TEXT("should_be_visible"), OutLevel.bShouldBeVisible)
			|| !TryReadBoolField(EntryObject, TEXT("should_be_visible_in_editor"), OutLevel.bShouldBeVisibleInEditor))
		{
			OutReason = FString::Printf(TEXT("World exact /streaming_levels entry '%s' must provide boolean should_be_loaded, should_be_visible, and should_be_visible_in_editor fields."), *OutLevel.PackageName);
			return false;
		}

		const TSharedPtr<FJsonValue>* TransformValue = EntryObject->Values.Find(TEXT("level_transform"));
		if (TransformValue == nullptr || !TryReadTransformInput(*TransformValue, OutLevel.LevelTransform, OutReason))
		{
			OutReason = FString::Printf(TEXT("World exact /streaming_levels entry '%s' must provide a valid level_transform object. %s"), *OutLevel.PackageName, *OutReason);
			return false;
		}

		return true;
	}

	void SortStreamingLevelsCanonical(TArray<FWorldStreamingLevelSpec>& StreamingLevels)
	{
		Algo::Sort(StreamingLevels, [](const FWorldStreamingLevelSpec& Left, const FWorldStreamingLevelSpec& Right)
		{
			return Left.PackageName < Right.PackageName;
		});
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Snapshot->Values.Find(WorldStructureRouteSpec.RootField))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> MakeStreamingLevelsJsonValue(const TArray<FWorldStreamingLevelSpec>& StreamingLevels)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(StreamingLevels.Num());
		for (const FWorldStreamingLevelSpec& Level : StreamingLevels)
		{
			TSharedPtr<FJsonObject> EntryObject = MakeShared<FJsonObject>();
			EntryObject->SetStringField(TEXT("package_name"), Level.PackageName);
			EntryObject->SetBoolField(TEXT("should_be_loaded"), Level.bShouldBeLoaded);
			EntryObject->SetBoolField(TEXT("should_be_visible"), Level.bShouldBeVisible);
			EntryObject->SetBoolField(TEXT("should_be_visible_in_editor"), Level.bShouldBeVisibleInEditor);
			EntryObject->SetField(TEXT("level_transform"), MakeTransformJsonValue(Level.LevelTransform));
			Values.Add(MakeShared<FJsonValueObject>(EntryObject));
		}

		return MakeShared<FJsonValueArray>(Values);
	}

	bool TryBuildStreamingLevelsFromValue(
		const FString& OwnerWorldPackageName,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FWorldStreamingLevelSpec>& OutStreamingLevels,
		FString& OutReason)
	{
		OutStreamingLevels.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("World exact /streaming_levels expects an array value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& EntryValues = Value->AsArray();
		TSet<FString> SeenPackages;
		for (int32 Index = 0; Index < EntryValues.Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& EntryValue = EntryValues[Index];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("World exact /streaming_levels requires each array entry to be an object. Entry %d is invalid."), Index);
				return false;
			}

			FWorldStreamingLevelSpec Level;
			if (!TryParseStreamingLevelSpec(OwnerWorldPackageName, EntryValue->AsObject(), Index, Level, OutReason))
			{
				return false;
			}

			const FString IdentityKey = NormalizeIdentityKey(Level.PackageName);
			if (SeenPackages.Contains(IdentityKey))
			{
				OutReason = FString::Printf(TEXT("World exact /streaming_levels cannot contain duplicate package_name entries. '%s' appears more than once."), *Level.PackageName);
				return false;
			}

			SeenPackages.Add(IdentityKey);
			OutStreamingLevels.Add(MoveTemp(Level));
		}

		SortStreamingLevelsCanonical(OutStreamingLevels);
		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantWorldStructureStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("World preview snapshot is invalid.");
			return false;
		}

		Snapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));

		TSharedPtr<FJsonObject> DefaultsObject;
		if (!TryGetObjectField(Snapshot, TEXT("defaults"), DefaultsObject))
		{
			OutReason = TEXT("World preview snapshot is missing the defaults object.");
			return false;
		}

		DefaultsObject->SetNumberField(TEXT("streaming_level_count"), Step.StreamingLevels.Num());
		DefaultsObject->SetNumberField(TEXT("level_count"), Step.StreamingLevels.Num() + 1);
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantWorldStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantWorldStructureStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromStructureSteps(
		const TArray<FUnrealAssistantWorldStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantWorldStructureStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.RouteSpec->Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool DoStructureRouteValuesMatch(
		const TArray<FUnrealAssistantWorldStructureStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantWorldStructureStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentStructureValue(LeftSnapshot),
				GetCurrentStructureValue(RightSnapshot)))
			{
				return false;
			}
		}

		return true;
	}

	bool TryCreateStreamingLevelEntry(UWorld* World, const FString& PackageName, ULevelStreaming*& OutStreamingLevel, FString& OutReason)
	{
		OutStreamingLevel = nullptr;
		if (World == nullptr)
		{
			OutReason = TEXT("World is null.");
			return false;
		}

		ULevelStreamingDynamic* NewStreamingLevel = NewObject<ULevelStreamingDynamic>(World, ULevelStreamingDynamic::StaticClass(), NAME_None, RF_NoFlags, nullptr);
		if (NewStreamingLevel == nullptr)
		{
			OutReason = FString::Printf(TEXT("Failed to create a new ULevelStreamingDynamic for '%s'."), *PackageName);
			return false;
		}

		NewStreamingLevel->SetWorldAssetByPackageName(FName(*PackageName));
		NewStreamingLevel->LevelColor = FLinearColor::MakeRandomColor();
		World->AddStreamingLevel(NewStreamingLevel);

		TArray<ULevelStreaming*> LevelsToRefresh;
		LevelsToRefresh.Add(NewStreamingLevel);
		World->RefreshStreamingLevels(LevelsToRefresh);

		OutStreamingLevel = NewStreamingLevel;
		return true;
	}

	bool TryRemoveStreamingLevelEntry(UWorld* World, ULevelStreaming* StreamingLevel, FString& OutReason)
	{
		if (World == nullptr || StreamingLevel == nullptr)
		{
			return true;
		}

		if (ULevel* LoadedLevel = StreamingLevel->GetLoadedLevel())
		{
			if (!UEditorLevelUtils::RemoveLevelFromWorld(LoadedLevel, false, false))
			{
				OutReason = FString::Printf(TEXT("Failed to remove streaming level '%s' from the world."), *StreamingLevel->GetWorldAssetPackageName());
				return false;
			}

			return true;
		}

		StreamingLevel->MarkAsGarbage();
		if (!World->RemoveStreamingLevel(StreamingLevel))
		{
			OutReason = FString::Printf(TEXT("Failed to remove streaming level '%s' from the world."), *StreamingLevel->GetWorldAssetPackageName());
			return false;
		}

		World->RefreshStreamingLevels();
		return true;
	}

	bool TryApplyStreamingLevels(UWorld* World, const TArray<FWorldStreamingLevelSpec>& StreamingLevels, FString& OutReason)
	{
		if (World == nullptr)
		{
			OutReason = TEXT("World is null.");
			return false;
		}

		TArray<ULevelStreaming*> ExistingLevels;
		for (ULevelStreaming* ExistingLevel : World->GetStreamingLevels())
		{
			if (ExistingLevel != nullptr)
			{
				ExistingLevels.Add(ExistingLevel);
			}
		}

		TMap<FString, ULevelStreaming*> ExistingByPackage;
		for (ULevelStreaming* ExistingLevel : ExistingLevels)
		{
			const FString IdentityKey = NormalizeIdentityKey(ExistingLevel->GetWorldAssetPackageName());
			if (ExistingByPackage.Contains(IdentityKey))
			{
				OutReason = FString::Printf(TEXT("Live World contains duplicate streaming level package '%s'."), *ExistingLevel->GetWorldAssetPackageName());
				return false;
			}

			ExistingByPackage.Add(IdentityKey, ExistingLevel);
		}

		World->Modify();
		World->PreEditChange(nullptr);

		TArray<ULevelStreaming*> FinalStreamingLevels;
		FinalStreamingLevels.Reserve(StreamingLevels.Num());

		TArray<ULevelStreaming*> TouchedStreamingLevels;
		TSet<ULevelStreaming*> FinalLevelSet;

		for (const FWorldStreamingLevelSpec& LevelSpec : StreamingLevels)
		{
			ULevelStreaming* StreamingLevel = nullptr;
			if (ULevelStreaming** ExistingLevel = ExistingByPackage.Find(NormalizeIdentityKey(LevelSpec.PackageName)))
			{
				StreamingLevel = *ExistingLevel;
			}
			else if (!TryCreateStreamingLevelEntry(World, LevelSpec.PackageName, StreamingLevel, OutReason))
			{
				return false;
			}

			if (StreamingLevel == nullptr)
			{
				OutReason = FString::Printf(TEXT("Streaming level '%s' could not be materialized."), *LevelSpec.PackageName);
				return false;
			}

			if (!TouchedStreamingLevels.Contains(StreamingLevel))
			{
				StreamingLevel->Modify();
				StreamingLevel->PreEditChange(nullptr);
				TouchedStreamingLevels.Add(StreamingLevel);
			}

			if (!StreamingLevel->GetWorldAssetPackageName().Equals(LevelSpec.PackageName, ESearchCase::CaseSensitive))
			{
				StreamingLevel->SetWorldAssetByPackageName(FName(*LevelSpec.PackageName));
			}

			StreamingLevel->SetShouldBeLoaded(LevelSpec.bShouldBeLoaded);
			StreamingLevel->SetShouldBeVisible(LevelSpec.bShouldBeVisible);
#if WITH_EDITOR
			StreamingLevel->SetShouldBeVisibleInEditor(LevelSpec.bShouldBeVisibleInEditor);
#endif
			StreamingLevel->LevelTransform = LevelSpec.LevelTransform;

			FinalStreamingLevels.Add(StreamingLevel);
			FinalLevelSet.Add(StreamingLevel);
		}

		for (ULevelStreaming* ExistingLevel : ExistingLevels)
		{
			if (ExistingLevel != nullptr && !FinalLevelSet.Contains(ExistingLevel))
			{
				if (!TryRemoveStreamingLevelEntry(World, ExistingLevel, OutReason))
				{
					return false;
				}
			}
		}

		World->SetStreamingLevels(MoveTemp(FinalStreamingLevels));
		World->RefreshStreamingLevels();

		for (ULevelStreaming* StreamingLevel : TouchedStreamingLevels)
		{
			if (StreamingLevel != nullptr)
			{
				StreamingLevel->PostEditChange();
				StreamingLevel->MarkPackageDirty();
			}
		}

		World->PostEditChange();
		World->MarkPackageDirty();
		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantWorldStructureStep>& OutSteps,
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
					FString::Printf(TEXT("World exact structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenRoutes.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("World exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FWorldStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("World exact structure routes currently support only /streaming_levels."),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FUnrealAssistantWorldStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot);

			FString ParseReason;
			if (!TryBuildStreamingLevelsFromValue(AssetData.PackageName.ToString(), Operation.Value, Step.StreamingLevels, ParseReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			Step.NewValue = MakeStreamingLevelsJsonValue(Step.StreamingLevels);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current World structure and was skipped."), *NormalizedPath));
				continue;
			}

			SeenRoutes.Add(NormalizedPath);
			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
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

		TArray<FUnrealAssistantWorldStructureStep> StructureSteps;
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("World assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save World assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective World structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStreamingLevels(World, StructureSteps[0].StreamingLevels, ApplyReason))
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

		if (!DoStructureRouteValuesMatch(StructureSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live World result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool UnrealAssistant::WorldStructure::HasExactStructureRoute(const FString& PatchPath)
{
	return FindStructureRouteSpec(PatchPath) != nullptr;
}

const TCHAR* UnrealAssistant::WorldStructure::GetStructurePatchHint()
{
	return WorldStructurePatchHint;
}

bool UnrealAssistant::WorldStructure::ExecutePatch(
	const FAssetData& AssetData,
	UWorld* World,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecuteStructurePatchInternal(
		AssetData,
		World,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoSave,
		OutResult);
}
