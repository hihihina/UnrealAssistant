#include "Animation/UnrealAssistantSkeletonWriter.h"

#include "Animation/UnrealAssistantSkeletonStructureWriter.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* SkeletonPatchHint = TEXT("Use export_asset_json first to inspect writable Skeleton routes under /sockets.");

	enum class ESkeletonFieldKind : uint8
	{
		SocketBoneName,
		SocketForceAlwaysAnimated,
		SocketLocation,
		SocketRotation,
		SocketScale
	};

	struct FResolvedSkeletonPath
	{
		FString Path;
		FString Selector;
		int32 ArrayIndex = INDEX_NONE;
		FString Name;
		ESkeletonFieldKind FieldKind = ESkeletonFieldKind::SocketBoneName;
	};

	struct FUnrealAssistantSkeletonPatchStep
	{
		FResolvedSkeletonPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		FName BoneName = NAME_None;
		bool BoolValue = false;
		FVector VectorValue = FVector::ZeroVector;
		FRotator RotatorValue = FRotator::ZeroRotator;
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
		const FString& Hint = SkeletonPatchHint)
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

	bool TryGetSocketsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Snapshot.IsValid() && Snapshot->TryGetArrayField(TEXT("sockets"), OutArray) && OutArray != nullptr;
	}

	bool TryGetStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		return Object.IsValid() && Object->TryGetStringField(FieldName, OutValue);
	}

	bool TryResolveSocketTarget(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Selector,
		FResolvedSkeletonPath& OutTarget,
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
			return true;
		}

		int32 MatchIndex = INDEX_NONE;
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
			OutTarget.Name = SocketName;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Socket '%s' was not found in the preview snapshot."), *Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		return true;
	}

	bool TryResolveTargetFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& PatchPath,
		FResolvedSkeletonPath& OutTarget,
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

		if (Tokens.Num() < 3 || Tokens.Num() > 4 || !Tokens[0].Equals(TEXT("sockets"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Skeleton patch paths must be /sockets/<socket>/<field> or /sockets/<socket>/relative_transform/<field>.");
			return false;
		}

		OutTarget.Selector = Tokens[1];
		if (!TryResolveSocketTarget(Snapshot, OutTarget.Selector, OutTarget, OutReason))
		{
			return false;
		}

		if (Tokens.Num() == 3)
		{
			if (Tokens[2].Equals(TEXT("bone_name"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletonFieldKind::SocketBoneName;
				return true;
			}

			if (Tokens[2].Equals(TEXT("force_always_animated"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletonFieldKind::SocketForceAlwaysAnimated;
				return true;
			}
		}
		else if (Tokens[2].Equals(TEXT("relative_transform"), ESearchCase::CaseSensitive))
		{
			if (Tokens[3].Equals(TEXT("location"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletonFieldKind::SocketLocation;
				return true;
			}

			if (Tokens[3].Equals(TEXT("rotation"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletonFieldKind::SocketRotation;
				return true;
			}

			if (Tokens[3].Equals(TEXT("scale"), ESearchCase::CaseSensitive))
			{
				OutTarget.FieldKind = ESkeletonFieldKind::SocketScale;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Route '%s' is not writable for Skeleton sockets."), *OutTarget.Path);
		return false;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedSkeletonPath& Target)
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

		if (Target.FieldKind == ESkeletonFieldKind::SocketBoneName)
		{
			if (const TSharedPtr<FJsonValue>* Value = SocketObject->Values.Find(TEXT("bone_name")))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		if (Target.FieldKind == ESkeletonFieldKind::SocketForceAlwaysAnimated)
		{
			if (const TSharedPtr<FJsonValue>* Value = SocketObject->Values.Find(TEXT("force_always_animated")))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonObject>* RelativeTransformObject = nullptr;
		if (!SocketObject->TryGetObjectField(TEXT("relative_transform"), RelativeTransformObject) || RelativeTransformObject == nullptr || !RelativeTransformObject->IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TCHAR* FieldName = Target.FieldKind == ESkeletonFieldKind::SocketLocation
			? TEXT("location")
			: (Target.FieldKind == ESkeletonFieldKind::SocketRotation ? TEXT("rotation") : TEXT("scale"));
		if (const TSharedPtr<FJsonValue>* Value = (*RelativeTransformObject)->Values.Find(FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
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

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		USkeleton* Skeleton,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantSkeletonPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("Skeleton route '%s' only supports replace."), *Operation.Path),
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
		case ESkeletonFieldKind::SocketBoneName:
		{
			FString BoneNameString;
			if (!TryReadString(Operation.Value, BoneNameString))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Route '%s' expects a bone name string."), *OutStep.Target.Path),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			BoneNameString.TrimStartAndEndInline();
			if (BoneNameString.IsEmpty())
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Route '%s' does not allow an empty bone name."), *OutStep.Target.Path),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.BoneName = FName(*BoneNameString);
			if (Skeleton == nullptr || Skeleton->GetReferenceSkeleton().FindBoneIndex(OutStep.BoneName) == INDEX_NONE)
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					FString::Printf(TEXT("Bone '%s' does not exist on the live Skeleton."), *BoneNameString),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(OutStep.BoneName.ToString());
			return true;
		}

		case ESkeletonFieldKind::SocketForceAlwaysAnimated:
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

		case ESkeletonFieldKind::SocketLocation:
		case ESkeletonFieldKind::SocketScale:
		{
			FString ValueReason;
			if (!TryReadVectorValue(Operation.Value, OutStep.VectorValue, ValueReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ValueReason, AssetData.PackageName.ToString(), Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeVectorJsonValue(OutStep.VectorValue);
			return true;
		}

		case ESkeletonFieldKind::SocketRotation:
		{
			FString ValueReason;
			if (!TryReadRotatorValue(Operation.Value, OutStep.RotatorValue, ValueReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ValueReason, AssetData.PackageName.ToString(), Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeRotatorJsonValue(OutStep.RotatorValue);
			return true;
		}
		}

		OutError = MakePatchError(
			TEXT("INTERNAL_ERROR"),
			FString::Printf(TEXT("Unhandled Skeleton patch field for route '%s'."), *OutStep.Target.Path),
			AssetData.PackageName.ToString(),
			Operation.Path);
		return false;
	}

	void BuildDiffFromPatchSteps(
		const TArray<FUnrealAssistantSkeletonPatchStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		OutChanges.Reserve(Steps.Num());
		for (const FUnrealAssistantSkeletonPatchStep& Step : Steps)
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
		const TArray<FUnrealAssistantSkeletonPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("Failed to clone the preview snapshot.");
			return false;
		}

		for (const FUnrealAssistantSkeletonPatchStep& Step : Steps)
		{
			const TArray<TSharedPtr<FJsonValue>>* Sockets = nullptr;
			if (!TryGetSocketsArray(OutPreviewSnapshot, Sockets))
			{
				OutReason = TEXT("Preview snapshot is missing the sockets array.");
				return false;
			}

			TSharedPtr<FJsonObject> SocketObject;
			if (!TryGetArrayObjectAt(Sockets, Step.Target.ArrayIndex, SocketObject))
			{
				OutReason = FString::Printf(TEXT("Preview socket '%s' no longer exists at array index %d."), *Step.Target.Path, Step.Target.ArrayIndex);
				return false;
			}

			if (Step.Target.FieldKind == ESkeletonFieldKind::SocketBoneName)
			{
				SocketObject->SetField(TEXT("bone_name"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				continue;
			}

			if (Step.Target.FieldKind == ESkeletonFieldKind::SocketForceAlwaysAnimated)
			{
				SocketObject->SetField(TEXT("force_always_animated"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				continue;
			}

			const TSharedPtr<FJsonObject>* RelativeTransformObject = nullptr;
			if (!SocketObject->TryGetObjectField(TEXT("relative_transform"), RelativeTransformObject) || RelativeTransformObject == nullptr || !RelativeTransformObject->IsValid())
			{
				OutReason = FString::Printf(TEXT("Preview socket '%s' is missing relative_transform."), *Step.Target.Name);
				return false;
			}

			const TCHAR* FieldName = Step.Target.FieldKind == ESkeletonFieldKind::SocketLocation
				? TEXT("location")
				: (Step.Target.FieldKind == ESkeletonFieldKind::SocketRotation ? TEXT("rotation") : TEXT("scale"));
			(*RelativeTransformObject)->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		USkeleton* Skeleton,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantSkeletonPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantSkeletonPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, Skeleton, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current Skeleton value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryResolveLiveSocket(
		USkeleton* Skeleton,
		const FResolvedSkeletonPath& Target,
		USkeletalMeshSocket*& OutSocket,
		FString& OutReason)
	{
		OutSocket = nullptr;
		if (Skeleton == nullptr)
		{
			OutReason = TEXT("Skeleton is null.");
			return false;
		}

		USkeletalMeshSocket* MatchSocket = nullptr;
		for (const TObjectPtr<USkeletalMeshSocket>& Candidate : Skeleton->Sockets)
		{
			if (Candidate == nullptr || !Candidate->SocketName.ToString().Equals(Target.Name, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchSocket != nullptr)
			{
				OutReason = FString::Printf(TEXT("Socket '%s' became ambiguous in the live Skeleton."), *Target.Name);
				return false;
			}

			MatchSocket = Candidate.Get();
		}

		if (MatchSocket == nullptr)
		{
			OutReason = FString::Printf(TEXT("Socket '%s' no longer exists in the live Skeleton."), *Target.Name);
			return false;
		}

		OutSocket = MatchSocket;
		return true;
	}

	bool TryApplyPatchSteps(
		USkeleton* Skeleton,
		const TArray<FUnrealAssistantSkeletonPatchStep>& Steps,
		FString& OutReason)
	{
		if (Skeleton == nullptr)
		{
			OutReason = TEXT("Skeleton is null.");
			return false;
		}

		Skeleton->Modify();
		Skeleton->PreEditChange(nullptr);

		for (const FUnrealAssistantSkeletonPatchStep& Step : Steps)
		{
			USkeletalMeshSocket* Socket = nullptr;
			if (!TryResolveLiveSocket(Skeleton, Step.Target, Socket, OutReason))
			{
				return false;
			}

			Socket->Modify();
			switch (Step.Target.FieldKind)
			{
			case ESkeletonFieldKind::SocketBoneName:
				if (Skeleton->GetReferenceSkeleton().FindBoneIndex(Step.BoneName) == INDEX_NONE)
				{
					OutReason = FString::Printf(TEXT("Bone '%s' no longer exists on the live Skeleton."), *Step.BoneName.ToString());
					return false;
				}
				Socket->BoneName = Step.BoneName;
				break;
			case ESkeletonFieldKind::SocketForceAlwaysAnimated:
				Socket->bForceAlwaysAnimated = Step.BoolValue;
				break;
			case ESkeletonFieldKind::SocketLocation:
				Socket->RelativeLocation = Step.VectorValue;
				break;
			case ESkeletonFieldKind::SocketRotation:
				Socket->RelativeRotation = Step.RotatorValue;
				break;
			case ESkeletonFieldKind::SocketScale:
				Socket->RelativeScale = Step.VectorValue;
				break;
			}
		}

		Skeleton->PostEditChange();
		Skeleton->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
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

		TArray<FUnrealAssistantSkeletonPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, Skeleton, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Skeleton assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save Skeleton assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective Skeleton changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(Skeleton, PatchSteps, ApplyReason))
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

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live Skeleton result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantSkeletonWriter::ExecutePatch(
	const FAssetData& AssetData,
	USkeleton* Skeleton,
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
		if (UnrealAssistant::SkeletonStructure::HasExactStructureRoute(Operation.Path))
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
			TEXT("Skeleton Layer 2 exact collection requests under /sockets, /virtual_bones, /animation_notifies, and /compatible_skeletons must currently be sent separately from Skeleton Layer 1 /sockets/<socket>/... routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			UnrealAssistant::SkeletonStructure::GetStructurePatchHint()
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return UnrealAssistant::SkeletonStructure::ExecutePatch(
			AssetData,
			Skeleton,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoSave,
			OutResult);
	}

	return ExecutePatchInternal(
		AssetData,
		Skeleton,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoSave,
		OutResult);
}
