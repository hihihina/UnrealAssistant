#include "Sequence/UnrealAssistantLevelSequenceWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneFolder.h"
#include "MovieSceneMarkedFrame.h"
#include "MovieSceneTrack.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* LevelSequencePatchHint = TEXT("Use export_asset_json first and patch supported LevelSequence /defaults/playback routes, or replace the exact Layer 2 /folders and /marked_frames blocks.");
	constexpr const TCHAR* LevelSequenceStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /folders or /marked_frames blocks. Do not mix these exact Layer 2 structure routes with Layer 1 playback routes in one request.");

	enum class ELevelSequenceFieldKind : uint8
	{
		PlaybackRangeLowerValue,
		PlaybackRangeUpperValue,
		ViewRangeLowerValue,
		ViewRangeUpperValue,
		WorkingRangeLowerValue,
		WorkingRangeUpperValue,
		TickResolutionNumerator,
		TickResolutionDenominator,
		DisplayRateNumerator,
		DisplayRateDenominator,
		EvaluationType,
		ClockSource,
		PlaybackRangeLocked
	};

	enum class ELevelSequenceStructureKind : uint8
	{
		Folders,
		MarkedFrames
	};

	struct FLevelSequenceRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectPath;
		const TCHAR* ValueField;
		ELevelSequenceFieldKind FieldKind;
	};

	struct FLevelSequenceStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* FieldName;
		ELevelSequenceStructureKind Kind;
	};

	struct FUnrealAssistantLevelSequencePatchStep
	{
		const FLevelSequenceRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FLevelSequenceFolderTrackReference
	{
		FString Name;
		FString ClassPath;
		FString Signature;
	};

	struct FLevelSequenceFolderNode
	{
		FString Name;
		int32 SortingOrder = 0;
		FColor Color = FColor(255, 255, 255, 255);
		TArray<FGuid> ChildObjectBindings;
		TArray<FLevelSequenceFolderTrackReference> ChildTracks;
		TArray<FLevelSequenceFolderNode> ChildFolders;
	};

	struct FLevelSequenceMarkedFrameNode
	{
		int32 Frame = 0;
		FString Label;
		FString Comment;
		bool bUseCustomColor = false;
		FLinearColor CustomColor = FLinearColor(0.f, 1.f, 1.f, 0.4f);
		bool bDeterminismFence = false;
		bool bInclusiveTime = false;
	};

	struct FUnrealAssistantLevelSequenceStructureStep
	{
		const FLevelSequenceStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FLevelSequenceFolderNode> Folders;
		TArray<FLevelSequenceMarkedFrameNode> MarkedFrames;
	};

	struct FDesiredLevelSequenceState
	{
		TRange<FFrameNumber> PlaybackRange;
		TRange<double> ViewRange;
		TRange<double> WorkingRange;
		FFrameRate TickResolution = FFrameRate(24000, 1);
		FFrameRate DisplayRate = FFrameRate(24, 1);
		EMovieSceneEvaluationType EvaluationType = EMovieSceneEvaluationType::WithSubFrames;
		EUpdateClockSource ClockSource = EUpdateClockSource::Tick;
		bool bPlaybackRangeLocked = false;
	};

	const FLevelSequenceRouteSpec LevelSequenceRouteSpecs[] = {
		{ TEXT("/defaults/playback/playback_range/lower/value"), TEXT("defaults/playback/playback_range/lower"), TEXT("value"), ELevelSequenceFieldKind::PlaybackRangeLowerValue },
		{ TEXT("/defaults/playback/playback_range/upper/value"), TEXT("defaults/playback/playback_range/upper"), TEXT("value"), ELevelSequenceFieldKind::PlaybackRangeUpperValue },
		{ TEXT("/defaults/playback/view_range/lower/value"), TEXT("defaults/playback/view_range/lower"), TEXT("value"), ELevelSequenceFieldKind::ViewRangeLowerValue },
		{ TEXT("/defaults/playback/view_range/upper/value"), TEXT("defaults/playback/view_range/upper"), TEXT("value"), ELevelSequenceFieldKind::ViewRangeUpperValue },
		{ TEXT("/defaults/playback/working_range/lower/value"), TEXT("defaults/playback/working_range/lower"), TEXT("value"), ELevelSequenceFieldKind::WorkingRangeLowerValue },
		{ TEXT("/defaults/playback/working_range/upper/value"), TEXT("defaults/playback/working_range/upper"), TEXT("value"), ELevelSequenceFieldKind::WorkingRangeUpperValue },
		{ TEXT("/defaults/playback/tick_resolution/numerator"), TEXT("defaults/playback/tick_resolution"), TEXT("numerator"), ELevelSequenceFieldKind::TickResolutionNumerator },
		{ TEXT("/defaults/playback/tick_resolution/denominator"), TEXT("defaults/playback/tick_resolution"), TEXT("denominator"), ELevelSequenceFieldKind::TickResolutionDenominator },
		{ TEXT("/defaults/playback/display_rate/numerator"), TEXT("defaults/playback/display_rate"), TEXT("numerator"), ELevelSequenceFieldKind::DisplayRateNumerator },
		{ TEXT("/defaults/playback/display_rate/denominator"), TEXT("defaults/playback/display_rate"), TEXT("denominator"), ELevelSequenceFieldKind::DisplayRateDenominator },
		{ TEXT("/defaults/playback/evaluation_type"), TEXT("defaults/playback"), TEXT("evaluation_type"), ELevelSequenceFieldKind::EvaluationType },
		{ TEXT("/defaults/playback/clock_source"), TEXT("defaults/playback"), TEXT("clock_source"), ELevelSequenceFieldKind::ClockSource },
		{ TEXT("/defaults/playback/playback_range_locked"), TEXT("defaults/playback"), TEXT("playback_range_locked"), ELevelSequenceFieldKind::PlaybackRangeLocked }
	};

	const FLevelSequenceStructureRouteSpec LevelSequenceStructureRouteSpecs[] = {
		{ TEXT("/folders"), TEXT("folders"), ELevelSequenceStructureKind::Folders },
		{ TEXT("/marked_frames"), TEXT("marked_frames"), ELevelSequenceStructureKind::MarkedFrames }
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

	const FLevelSequenceRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FLevelSequenceRouteSpec& Spec : LevelSequenceRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	const FLevelSequenceStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FLevelSequenceStructureRouteSpec& Spec : LevelSequenceStructureRouteSpecs)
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
		const FString& Hint = LevelSequencePatchHint)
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

	bool TryReadInteger(const TSharedPtr<FJsonValue>& Value, int32& OutInteger)
	{
		double Number = 0.0;
		if (!TryReadNumber(Value, Number))
		{
			return false;
		}

		const double Rounded = FMath::RoundHalfFromZero(Number);
		if (!FMath::IsNearlyEqual(Number, Rounded, KINDA_SMALL_NUMBER))
		{
			return false;
		}

		OutInteger = static_cast<int32>(Rounded);
		return true;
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

	bool TryReadObject(const TSharedPtr<FJsonValue>& Value, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			return false;
		}

		OutObject = Value->AsObject();
		return OutObject.IsValid();
	}

	bool TryReadArray(const TSharedPtr<FJsonValue>& Value, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}

		OutArray = &Value->AsArray();
		return true;
	}

	template <typename EnumType>
	bool TryResolveEnumValueByName(
		const FString& InputName,
		EnumType& OutValue,
		FString& OutCanonicalName)
	{
		OutCanonicalName.Reset();

		const UEnum* Enum = StaticEnum<EnumType>();
		if (Enum == nullptr)
		{
			return false;
		}

		const FString TrimmedInput = InputName.TrimStartAndEnd();
		if (TrimmedInput.IsEmpty())
		{
			return false;
		}

		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const int64 CandidateValue = Enum->GetValueByIndex(Index);
			if (CandidateValue == INDEX_NONE)
			{
				continue;
			}

			const FString CanonicalName = Enum->GetNameStringByIndex(Index);
			const FString FullyQualifiedName = Enum->GetNameByIndex(Index).ToString();
			const FString DisplayName = Enum->GetDisplayNameTextByIndex(Index).ToString();
			if (CanonicalName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				FullyQualifiedName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				DisplayName.Equals(TrimmedInput, ESearchCase::IgnoreCase))
			{
				OutValue = static_cast<EnumType>(CandidateValue);
				OutCanonicalName = CanonicalName;
				return true;
			}
		}

		return false;
	}

	TSharedPtr<FJsonObject> MakeFrameRateJsonObject(const FFrameRate& FrameRate)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("numerator"), FrameRate.Numerator);
		Result->SetNumberField(TEXT("denominator"), FrameRate.Denominator);
		Result->SetNumberField(TEXT("as_decimal"), FrameRate.AsDecimal());
		return Result;
	}

	TSharedPtr<FJsonObject> MakeFrameBoundJsonObject(const TRangeBound<FFrameNumber>& Bound)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("open"), Bound.IsOpen());
		Result->SetBoolField(TEXT("inclusive"), Bound.IsInclusive());
		Result->SetBoolField(TEXT("exclusive"), Bound.IsExclusive());
		if (!Bound.IsOpen())
		{
			Result->SetNumberField(TEXT("value"), Bound.GetValue().Value);
		}
		return Result;
	}

	TSharedPtr<FJsonObject> MakeDoubleBoundJsonObject(const TRangeBound<double>& Bound)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("open"), Bound.IsOpen());
		Result->SetBoolField(TEXT("inclusive"), Bound.IsInclusive());
		Result->SetBoolField(TEXT("exclusive"), Bound.IsExclusive());
		if (!Bound.IsOpen())
		{
			Result->SetNumberField(TEXT("value"), Bound.GetValue());
		}
		return Result;
	}

	TSharedPtr<FJsonObject> MakeFrameRangeJsonObject(const TRange<FFrameNumber>& Range)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetObjectField(TEXT("lower"), MakeFrameBoundJsonObject(Range.GetLowerBound()));
		Result->SetObjectField(TEXT("upper"), MakeFrameBoundJsonObject(Range.GetUpperBound()));
		return Result;
	}

	TSharedPtr<FJsonObject> MakeDoubleRangeJsonObject(const TRange<double>& Range)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetObjectField(TEXT("lower"), MakeDoubleBoundJsonObject(Range.GetLowerBound()));
		Result->SetObjectField(TEXT("upper"), MakeDoubleBoundJsonObject(Range.GetUpperBound()));
		return Result;
	}

	TSharedPtr<FJsonObject> MakeColorJsonObject(const FColor& Color)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("r"), Color.R);
		Result->SetNumberField(TEXT("g"), Color.G);
		Result->SetNumberField(TEXT("b"), Color.B);
		Result->SetNumberField(TEXT("a"), Color.A);
		return Result;
	}

	TSharedPtr<FJsonObject> MakeLinearColorJsonObject(const FLinearColor& Color)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("r"), Color.R);
		Result->SetNumberField(TEXT("g"), Color.G);
		Result->SetNumberField(TEXT("b"), Color.B);
		Result->SetNumberField(TEXT("a"), Color.A);
		return Result;
	}

	TSharedPtr<FJsonValue> MakeFoldersJsonValue(const TArray<FLevelSequenceFolderNode>& Folders)
	{
		TArray<TSharedPtr<FJsonValue>> FolderValues;
		FolderValues.Reserve(Folders.Num());

		TFunction<TSharedPtr<FJsonValue>(const FLevelSequenceFolderNode&)> BuildFolderValue;
		BuildFolderValue = [&](const FLevelSequenceFolderNode& Folder) -> TSharedPtr<FJsonValue>
		{
			TSharedPtr<FJsonObject> FolderObject = MakeShared<FJsonObject>();
			FolderObject->SetStringField(TEXT("name"), Folder.Name);
			FolderObject->SetNumberField(TEXT("sorting_order"), Folder.SortingOrder);
			FolderObject->SetObjectField(TEXT("color"), MakeColorJsonObject(Folder.Color));

			TArray<TSharedPtr<FJsonValue>> BindingValues;
			BindingValues.Reserve(Folder.ChildObjectBindings.Num());
			for (const FGuid& BindingGuid : Folder.ChildObjectBindings)
			{
				BindingValues.Add(MakeShared<FJsonValueString>(BindingGuid.ToString(EGuidFormats::DigitsWithHyphensLower)));
			}
			FolderObject->SetArrayField(TEXT("child_object_bindings"), BindingValues);

			TArray<TSharedPtr<FJsonValue>> TrackValues;
			TrackValues.Reserve(Folder.ChildTracks.Num());
			for (const FLevelSequenceFolderTrackReference& Track : Folder.ChildTracks)
			{
				TSharedPtr<FJsonObject> TrackObject = MakeShared<FJsonObject>();
				TrackObject->SetStringField(TEXT("name"), Track.Name);
				TrackObject->SetStringField(TEXT("class"), Track.ClassPath);
				TrackObject->SetStringField(TEXT("signature"), Track.Signature);
				TrackValues.Add(MakeShared<FJsonValueObject>(TrackObject));
			}
			FolderObject->SetArrayField(TEXT("child_tracks"), TrackValues);

			TArray<TSharedPtr<FJsonValue>> ChildFolderValues;
			ChildFolderValues.Reserve(Folder.ChildFolders.Num());
			for (const FLevelSequenceFolderNode& ChildFolder : Folder.ChildFolders)
			{
				ChildFolderValues.Add(BuildFolderValue(ChildFolder));
			}
			FolderObject->SetArrayField(TEXT("child_folders"), ChildFolderValues);

			return MakeShared<FJsonValueObject>(FolderObject);
		};

		for (const FLevelSequenceFolderNode& Folder : Folders)
		{
			FolderValues.Add(BuildFolderValue(Folder));
		}

		return MakeShared<FJsonValueArray>(FolderValues);
	}

	TSharedPtr<FJsonValue> MakeMarkedFramesJsonValue(const TArray<FLevelSequenceMarkedFrameNode>& MarkedFrames)
	{
		TArray<TSharedPtr<FJsonValue>> MarkValues;
		MarkValues.Reserve(MarkedFrames.Num());
		for (const FLevelSequenceMarkedFrameNode& Mark : MarkedFrames)
		{
			TSharedPtr<FJsonObject> MarkObject = MakeShared<FJsonObject>();
			MarkObject->SetNumberField(TEXT("frame"), Mark.Frame);
			MarkObject->SetStringField(TEXT("label"), Mark.Label);
			MarkObject->SetStringField(TEXT("comment"), Mark.Comment);
			MarkObject->SetBoolField(TEXT("use_custom_color"), Mark.bUseCustomColor);
			if (Mark.bUseCustomColor)
			{
				MarkObject->SetObjectField(TEXT("custom_color"), MakeLinearColorJsonObject(Mark.CustomColor));
			}
			MarkObject->SetBoolField(TEXT("determinism_fence"), Mark.bDeterminismFence);
			MarkObject->SetBoolField(TEXT("inclusive_time"), Mark.bInclusiveTime);
			MarkValues.Add(MakeShared<FJsonValueObject>(MarkObject));
		}

		return MakeShared<FJsonValueArray>(MarkValues);
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FLevelSequenceStructureRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Snapshot->Values.Find(Spec.FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	bool TryParseColorObject(const TSharedPtr<FJsonObject>& Object, FColor& OutColor, FString& OutReason)
	{
		OutColor = FColor(255, 255, 255, 255);
		if (!Object.IsValid())
		{
			OutReason = TEXT("LevelSequence folder color must be an object.");
			return false;
		}

		int32 R = 255;
		int32 G = 255;
		int32 B = 255;
		int32 A = 255;
		const TPair<const TCHAR*, int32*> Components[] = {
			{ TEXT("r"), &R },
			{ TEXT("g"), &G },
			{ TEXT("b"), &B },
			{ TEXT("a"), &A }
		};

		for (const TPair<const TCHAR*, int32*>& Component : Components)
		{
			const TSharedPtr<FJsonValue>* Value = Object->Values.Find(Component.Key);
			if (Value == nullptr || !TryReadInteger(*Value, *Component.Value) || *Component.Value < 0 || *Component.Value > 255)
			{
				OutReason = FString::Printf(TEXT("LevelSequence folder color component '%s' must be an integer between 0 and 255."), Component.Key);
				return false;
			}
		}

		OutColor = FColor(static_cast<uint8>(R), static_cast<uint8>(G), static_cast<uint8>(B), static_cast<uint8>(A));
		return true;
	}

	bool TryParseLinearColorObject(const TSharedPtr<FJsonObject>& Object, FLinearColor& OutColor, FString& OutReason)
	{
		OutColor = FLinearColor(0.f, 1.f, 1.f, 0.4f);
		if (!Object.IsValid())
		{
			OutReason = TEXT("LevelSequence marked frame custom_color must be an object.");
			return false;
		}

		double R = 0.0;
		double G = 1.0;
		double B = 1.0;
		double A = 0.4;
		const TPair<const TCHAR*, double*> Components[] = {
			{ TEXT("r"), &R },
			{ TEXT("g"), &G },
			{ TEXT("b"), &B },
			{ TEXT("a"), &A }
		};

		for (const TPair<const TCHAR*, double*>& Component : Components)
		{
			const TSharedPtr<FJsonValue>* Value = Object->Values.Find(Component.Key);
			if (Value == nullptr || !TryReadNumber(*Value, *Component.Value))
			{
				OutReason = FString::Printf(TEXT("LevelSequence marked frame custom_color component '%s' must be numeric."), Component.Key);
				return false;
			}
		}

		OutColor = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
		return true;
	}

	bool TryParseFolderTrackReference(const TSharedPtr<FJsonObject>& Object, FLevelSequenceFolderTrackReference& OutTrack, FString& OutReason)
	{
		if (!Object.IsValid())
		{
			OutReason = TEXT("LevelSequence folder child_tracks entries must be objects.");
			return false;
		}

		const TSharedPtr<FJsonValue>* SignatureValue = Object->Values.Find(TEXT("signature"));
		if (SignatureValue == nullptr || !TryReadString(*SignatureValue, OutTrack.Signature) || OutTrack.Signature.IsEmpty())
		{
			OutReason = TEXT("LevelSequence folder child_tracks entries must include a non-empty signature.");
			return false;
		}

		if (const TSharedPtr<FJsonValue>* NameValue = Object->Values.Find(TEXT("name")))
		{
			TryReadString(*NameValue, OutTrack.Name);
		}

		if (const TSharedPtr<FJsonValue>* ClassValue = Object->Values.Find(TEXT("class")))
		{
			TryReadString(*ClassValue, OutTrack.ClassPath);
		}

		return true;
	}

	bool TryParseFolderNode(const TSharedPtr<FJsonObject>& Object, FLevelSequenceFolderNode& OutFolder, FString& OutReason)
	{
		if (!Object.IsValid())
		{
			OutReason = TEXT("LevelSequence /folders entries must be objects.");
			return false;
		}

		const TSharedPtr<FJsonValue>* NameValue = Object->Values.Find(TEXT("name"));
		if (NameValue == nullptr || !TryReadString(*NameValue, OutFolder.Name) || OutFolder.Name.IsEmpty())
		{
			OutReason = TEXT("LevelSequence folders must include a non-empty name.");
			return false;
		}

		if (const TSharedPtr<FJsonValue>* SortingOrderValue = Object->Values.Find(TEXT("sorting_order")))
		{
			if (!TryReadInteger(*SortingOrderValue, OutFolder.SortingOrder))
			{
				OutReason = TEXT("LevelSequence folder sorting_order must be an integer.");
				return false;
			}
		}

		if (const TSharedPtr<FJsonValue>* ColorValue = Object->Values.Find(TEXT("color")))
		{
			TSharedPtr<FJsonObject> ColorObject;
			if (!TryReadObject(*ColorValue, ColorObject) || !TryParseColorObject(ColorObject, OutFolder.Color, OutReason))
			{
				return false;
			}
		}

		if (const TSharedPtr<FJsonValue>* BindingArrayValue = Object->Values.Find(TEXT("child_object_bindings")))
		{
			const TArray<TSharedPtr<FJsonValue>>* BindingArray = nullptr;
			if (!TryReadArray(*BindingArrayValue, BindingArray))
			{
				OutReason = TEXT("LevelSequence folder child_object_bindings must be an array of GUID strings.");
				return false;
			}

			for (const TSharedPtr<FJsonValue>& Entry : *BindingArray)
			{
				FString BindingGuidString;
				if (!TryReadString(Entry, BindingGuidString))
				{
					OutReason = TEXT("LevelSequence folder child_object_bindings entries must be GUID strings.");
					return false;
				}

				FGuid BindingGuid;
				if (!FGuid::Parse(BindingGuidString, BindingGuid))
				{
					OutReason = FString::Printf(TEXT("LevelSequence folder child_object_bindings entry '%s' is not a valid GUID."), *BindingGuidString);
					return false;
				}

				OutFolder.ChildObjectBindings.Add(BindingGuid);
			}
		}

		if (const TSharedPtr<FJsonValue>* TrackArrayValue = Object->Values.Find(TEXT("child_tracks")))
		{
			const TArray<TSharedPtr<FJsonValue>>* TrackArray = nullptr;
			if (!TryReadArray(*TrackArrayValue, TrackArray))
			{
				OutReason = TEXT("LevelSequence folder child_tracks must be an array.");
				return false;
			}

			for (const TSharedPtr<FJsonValue>& Entry : *TrackArray)
			{
				TSharedPtr<FJsonObject> TrackObject;
				if (!TryReadObject(Entry, TrackObject))
				{
					OutReason = TEXT("LevelSequence folder child_tracks entries must be objects.");
					return false;
				}

				FLevelSequenceFolderTrackReference& Track = OutFolder.ChildTracks.AddDefaulted_GetRef();
				if (!TryParseFolderTrackReference(TrackObject, Track, OutReason))
				{
					return false;
				}
			}
		}

		if (const TSharedPtr<FJsonValue>* ChildFoldersValue = Object->Values.Find(TEXT("child_folders")))
		{
			const TArray<TSharedPtr<FJsonValue>>* ChildFolderArray = nullptr;
			if (!TryReadArray(*ChildFoldersValue, ChildFolderArray))
			{
				OutReason = TEXT("LevelSequence folder child_folders must be an array.");
				return false;
			}

			for (const TSharedPtr<FJsonValue>& Entry : *ChildFolderArray)
			{
				TSharedPtr<FJsonObject> ChildFolderObject;
				if (!TryReadObject(Entry, ChildFolderObject))
				{
					OutReason = TEXT("LevelSequence folder child_folders entries must be objects.");
					return false;
				}

				FLevelSequenceFolderNode& ChildFolder = OutFolder.ChildFolders.AddDefaulted_GetRef();
				if (!TryParseFolderNode(ChildFolderObject, ChildFolder, OutReason))
				{
					return false;
				}
			}
		}

		return true;
	}

	bool ValidateFolderReferencesRecursive(
		const FLevelSequenceFolderNode& Folder,
		TSet<FGuid>& InOutSeenBindingGuids,
		TSet<FString>& InOutSeenTrackSignatures,
		FString& OutReason)
	{
		for (const FGuid& BindingGuid : Folder.ChildObjectBindings)
		{
			if (InOutSeenBindingGuids.Contains(BindingGuid))
			{
				OutReason = FString::Printf(TEXT("LevelSequence folders reference object binding '%s' more than once."), *BindingGuid.ToString(EGuidFormats::DigitsWithHyphensLower));
				return false;
			}

			InOutSeenBindingGuids.Add(BindingGuid);
		}

		for (const FLevelSequenceFolderTrackReference& Track : Folder.ChildTracks)
		{
			if (InOutSeenTrackSignatures.Contains(Track.Signature))
			{
				OutReason = FString::Printf(TEXT("LevelSequence folders reference track signature '%s' more than once."), *Track.Signature);
				return false;
			}

			InOutSeenTrackSignatures.Add(Track.Signature);
		}

		for (const FLevelSequenceFolderNode& ChildFolder : Folder.ChildFolders)
		{
			if (!ValidateFolderReferencesRecursive(ChildFolder, InOutSeenBindingGuids, InOutSeenTrackSignatures, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryParseFoldersValue(const TSharedPtr<FJsonValue>& Value, TArray<FLevelSequenceFolderNode>& OutFolders, FString& OutReason)
	{
		OutFolders.Reset();
		const TArray<TSharedPtr<FJsonValue>>* FolderArray = nullptr;
		if (!TryReadArray(Value, FolderArray))
		{
			OutReason = TEXT("LevelSequence exact /folders expects an array value.");
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Entry : *FolderArray)
		{
			TSharedPtr<FJsonObject> FolderObject;
			if (!TryReadObject(Entry, FolderObject))
			{
				OutReason = TEXT("LevelSequence /folders entries must be objects.");
				return false;
			}

			FLevelSequenceFolderNode& Folder = OutFolders.AddDefaulted_GetRef();
			if (!TryParseFolderNode(FolderObject, Folder, OutReason))
			{
				return false;
			}
		}

		TSet<FGuid> SeenBindingGuids;
		TSet<FString> SeenTrackSignatures;
		for (const FLevelSequenceFolderNode& Folder : OutFolders)
		{
			if (!ValidateFolderReferencesRecursive(Folder, SeenBindingGuids, SeenTrackSignatures, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryParseMarkedFrameNode(const TSharedPtr<FJsonObject>& Object, FLevelSequenceMarkedFrameNode& OutMarkedFrame, FString& OutReason)
	{
		if (!Object.IsValid())
		{
			OutReason = TEXT("LevelSequence /marked_frames entries must be objects.");
			return false;
		}

		const TSharedPtr<FJsonValue>* FrameValue = Object->Values.Find(TEXT("frame"));
		if (FrameValue == nullptr || !TryReadInteger(*FrameValue, OutMarkedFrame.Frame))
		{
			OutReason = TEXT("LevelSequence marked frames must include an integer frame value.");
			return false;
		}

		const TSharedPtr<FJsonValue>* LabelValue = Object->Values.Find(TEXT("label"));
		if (LabelValue == nullptr || !TryReadString(*LabelValue, OutMarkedFrame.Label) || OutMarkedFrame.Label.IsEmpty())
		{
			OutReason = TEXT("LevelSequence marked frames must include a non-empty label.");
			return false;
		}

		if (const TSharedPtr<FJsonValue>* CommentValue = Object->Values.Find(TEXT("comment")))
		{
			if (!TryReadString(*CommentValue, OutMarkedFrame.Comment))
			{
				OutReason = TEXT("LevelSequence marked frame comment must be a string.");
				return false;
			}
		}

		if (const TSharedPtr<FJsonValue>* UseCustomColorValue = Object->Values.Find(TEXT("use_custom_color")))
		{
			if (!TryReadBool(*UseCustomColorValue, OutMarkedFrame.bUseCustomColor))
			{
				OutReason = TEXT("LevelSequence marked frame use_custom_color must be boolean.");
				return false;
			}
		}

		if (OutMarkedFrame.bUseCustomColor)
		{
			const TSharedPtr<FJsonValue>* CustomColorValue = Object->Values.Find(TEXT("custom_color"));
			TSharedPtr<FJsonObject> CustomColorObject;
			if (CustomColorValue == nullptr || !TryReadObject(*CustomColorValue, CustomColorObject) || !TryParseLinearColorObject(CustomColorObject, OutMarkedFrame.CustomColor, OutReason))
			{
				return false;
			}
		}

		if (const TSharedPtr<FJsonValue>* DeterminismValue = Object->Values.Find(TEXT("determinism_fence")))
		{
			if (!TryReadBool(*DeterminismValue, OutMarkedFrame.bDeterminismFence))
			{
				OutReason = TEXT("LevelSequence marked frame determinism_fence must be boolean.");
				return false;
			}
		}

		if (const TSharedPtr<FJsonValue>* InclusiveValue = Object->Values.Find(TEXT("inclusive_time")))
		{
			if (!TryReadBool(*InclusiveValue, OutMarkedFrame.bInclusiveTime))
			{
				OutReason = TEXT("LevelSequence marked frame inclusive_time must be boolean.");
				return false;
			}
		}

		return true;
	}

	bool TryParseMarkedFramesValue(const TSharedPtr<FJsonValue>& Value, TArray<FLevelSequenceMarkedFrameNode>& OutMarkedFrames, FString& OutReason)
	{
		OutMarkedFrames.Reset();
		const TArray<TSharedPtr<FJsonValue>>* MarkArray = nullptr;
		if (!TryReadArray(Value, MarkArray))
		{
			OutReason = TEXT("LevelSequence exact /marked_frames expects an array value.");
			return false;
		}

		TSet<int32> SeenFrames;
		for (const TSharedPtr<FJsonValue>& Entry : *MarkArray)
		{
			TSharedPtr<FJsonObject> MarkObject;
			if (!TryReadObject(Entry, MarkObject))
			{
				OutReason = TEXT("LevelSequence /marked_frames entries must be objects.");
				return false;
			}

			FLevelSequenceMarkedFrameNode& Mark = OutMarkedFrames.AddDefaulted_GetRef();
			if (!TryParseMarkedFrameNode(MarkObject, Mark, OutReason))
			{
				return false;
			}

			if (SeenFrames.Contains(Mark.Frame))
			{
				OutReason = FString::Printf(TEXT("LevelSequence marked frame frame '%d' is duplicated. exact /marked_frames requires unique frame numbers for deterministic writeback."), Mark.Frame);
				return false;
			}

			SeenFrames.Add(Mark.Frame);
		}

		OutMarkedFrames.Sort([](const FLevelSequenceMarkedFrameNode& A, const FLevelSequenceMarkedFrameNode& B)
		{
			return A.Frame < B.Frame;
		});
		return true;
	}

	bool TryGetTargetObject(
		const TSharedPtr<FJsonObject>& RootObject,
		const FLevelSequenceRouteSpec& Spec,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!RootObject.IsValid())
		{
			return false;
		}

		TArray<FString> Segments;
		FString(Spec.ObjectPath).ParseIntoArray(Segments, TEXT("/"), true);
		if (Segments.IsEmpty())
		{
			return false;
		}

		TSharedPtr<FJsonObject> CurrentObject = RootObject;
		for (const FString& Segment : Segments)
		{
			const TSharedPtr<FJsonValue>* Value = CurrentObject->Values.Find(Segment);
			if (Value == nullptr || !Value->IsValid() || (*Value)->Type != EJson::Object)
			{
				return false;
			}

			CurrentObject = (*Value)->AsObject();
			if (!CurrentObject.IsValid())
			{
				return false;
			}
		}

		OutObject = CurrentObject;
		return true;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FLevelSequenceRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> TargetObject;
		if (!TryGetTargetObject(Snapshot, Spec, TargetObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = TargetObject->Values.Find(Spec.ValueField))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	bool TryCanonicalizeValue(
		const FLevelSequenceRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		OutReason.Reset();

		switch (Spec.FieldKind)
		{
		case ELevelSequenceFieldKind::PlaybackRangeLowerValue:
		case ELevelSequenceFieldKind::PlaybackRangeUpperValue:
		case ELevelSequenceFieldKind::TickResolutionNumerator:
		case ELevelSequenceFieldKind::TickResolutionDenominator:
		case ELevelSequenceFieldKind::DisplayRateNumerator:
		case ELevelSequenceFieldKind::DisplayRateDenominator:
			{
				int32 IntegerValue = 0;
				if (!TryReadInteger(InputValue, IntegerValue))
				{
					OutReason = FString::Printf(TEXT("LevelSequence route '%s' expects an integer value."), Spec.Path);
					return false;
				}

				if ((Spec.FieldKind == ELevelSequenceFieldKind::TickResolutionNumerator ||
					Spec.FieldKind == ELevelSequenceFieldKind::TickResolutionDenominator ||
					Spec.FieldKind == ELevelSequenceFieldKind::DisplayRateNumerator ||
					Spec.FieldKind == ELevelSequenceFieldKind::DisplayRateDenominator) &&
					IntegerValue <= 0)
				{
					OutReason = FString::Printf(TEXT("LevelSequence route '%s' expects a positive integer."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueNumber>(IntegerValue);
				return true;
			}

		case ELevelSequenceFieldKind::ViewRangeLowerValue:
		case ELevelSequenceFieldKind::ViewRangeUpperValue:
		case ELevelSequenceFieldKind::WorkingRangeLowerValue:
		case ELevelSequenceFieldKind::WorkingRangeUpperValue:
			{
				double NumberValue = 0.0;
				if (!TryReadNumber(InputValue, NumberValue))
				{
					OutReason = FString::Printf(TEXT("LevelSequence route '%s' expects a finite numeric value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueNumber>(NumberValue);
				return true;
			}

		case ELevelSequenceFieldKind::EvaluationType:
			{
				FString EnumName;
				FString CanonicalName;
				EMovieSceneEvaluationType EnumValue = EMovieSceneEvaluationType::WithSubFrames;
				if (!TryReadString(InputValue, EnumName) ||
					!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
				{
					OutReason = TEXT("LevelSequence evaluation_type must be 'WithSubFrames' or 'FrameLocked'.");
					return false;
				}

				OutValue = MakeShared<FJsonValueString>(CanonicalName);
				return true;
			}

		case ELevelSequenceFieldKind::ClockSource:
			{
				FString EnumName;
				FString CanonicalName;
				EUpdateClockSource EnumValue = EUpdateClockSource::Tick;
				if (!TryReadString(InputValue, EnumName) ||
					!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
				{
					OutReason = TEXT("LevelSequence clock_source must be a valid EUpdateClockSource name.");
					return false;
				}

				if (EnumValue == EUpdateClockSource::Custom)
				{
					OutReason = TEXT("LevelSequence Layer 1 does not allow clock_source=Custom because it requires a custom clock object binding.");
					return false;
				}

				OutValue = MakeShared<FJsonValueString>(CanonicalName);
				return true;
			}

		case ELevelSequenceFieldKind::PlaybackRangeLocked:
			{
				bool bBoolValue = false;
				if (!TryReadBool(InputValue, bBoolValue))
				{
					OutReason = FString::Printf(TEXT("LevelSequence route '%s' expects a boolean value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueBoolean>(bBoolValue);
				return true;
			}
		}

		OutReason = TEXT("The requested LevelSequence route is not supported.");
		return false;
	}

	bool TryGetMovieScene(ULevelSequence* LevelSequence, UMovieScene*& OutMovieScene, FString& OutReason)
	{
		OutMovieScene = nullptr;
		if (LevelSequence == nullptr)
		{
			OutReason = TEXT("LevelSequence is null.");
			return false;
		}

		OutMovieScene = LevelSequence->GetMovieScene();
		if (OutMovieScene == nullptr)
		{
			LevelSequence->Modify();
			LevelSequence->Initialize();
			OutMovieScene = LevelSequence->GetMovieScene();
		}

		if (OutMovieScene == nullptr)
		{
			OutReason = TEXT("LevelSequence does not have a valid MovieScene.");
			return false;
		}

		return true;
	}

	void NormalizeDesiredState(FDesiredLevelSequenceState& State)
	{
		if (State.EvaluationType == EMovieSceneEvaluationType::FrameLocked &&
			State.ClockSource == EUpdateClockSource::Tick)
		{
			State.ClockSource = EUpdateClockSource::Platform;
		}
	}

	bool IsValidClosedFrameRange(const TRange<FFrameNumber>& Range)
	{
		const TRangeBound<FFrameNumber> Lower = Range.GetLowerBound();
		const TRangeBound<FFrameNumber> Upper = Range.GetUpperBound();
		if (Lower.IsOpen() || Upper.IsOpen())
		{
			return true;
		}

		return Lower.GetValue().Value <= Upper.GetValue().Value;
	}

	bool IsValidClosedDoubleRange(const TRange<double>& Range)
	{
		const TRangeBound<double> Lower = Range.GetLowerBound();
		const TRangeBound<double> Upper = Range.GetUpperBound();
		if (Lower.IsOpen() || Upper.IsOpen())
		{
			return true;
		}

		return Lower.GetValue() <= Upper.GetValue();
	}

	bool ValidateDesiredState(const FDesiredLevelSequenceState& State, FString& OutReason)
	{
		if (State.TickResolution.Numerator <= 0 || State.TickResolution.Denominator <= 0)
		{
			OutReason = TEXT("LevelSequence tick_resolution must use positive numerator and denominator.");
			return false;
		}

		if (State.DisplayRate.Numerator <= 0 || State.DisplayRate.Denominator <= 0)
		{
			OutReason = TEXT("LevelSequence display_rate must use positive numerator and denominator.");
			return false;
		}

		if (State.ClockSource == EUpdateClockSource::Custom)
		{
			OutReason = TEXT("LevelSequence Layer 1 does not support custom clock sources.");
			return false;
		}

		if (!IsValidClosedFrameRange(State.PlaybackRange))
		{
			OutReason = TEXT("LevelSequence playback_range must keep lower <= upper.");
			return false;
		}

		if (!IsValidClosedDoubleRange(State.ViewRange))
		{
			OutReason = TEXT("LevelSequence view_range must keep lower <= upper.");
			return false;
		}

		if (!IsValidClosedDoubleRange(State.WorkingRange))
		{
			OutReason = TEXT("LevelSequence working_range must keep lower <= upper.");
			return false;
		}

		return true;
	}

	bool TryInitializeDesiredState(ULevelSequence* LevelSequence, FDesiredLevelSequenceState& OutState, FString& OutReason)
	{
		UMovieScene* MovieScene = nullptr;
		if (!TryGetMovieScene(LevelSequence, MovieScene, OutReason))
		{
			return false;
		}

		OutState.PlaybackRange = MovieScene->GetPlaybackRange();
		OutState.ViewRange = MovieScene->GetEditorData().GetViewRange();
		OutState.WorkingRange = MovieScene->GetEditorData().GetWorkingRange();
		OutState.TickResolution = MovieScene->GetTickResolution();
		OutState.DisplayRate = MovieScene->GetDisplayRate();
		OutState.EvaluationType = MovieScene->GetEvaluationType();
		OutState.ClockSource = MovieScene->GetClockSource();
		OutState.bPlaybackRangeLocked = MovieScene->IsPlaybackRangeLocked();

		NormalizeDesiredState(OutState);
		return ValidateDesiredState(OutState, OutReason);
	}

	TRangeBound<FFrameNumber> MakeUpdatedFrameBound(const TRangeBound<FFrameNumber>& CurrentBound, int32 NewValue)
	{
		if (CurrentBound.IsExclusive())
		{
			return TRangeBound<FFrameNumber>::Exclusive(FFrameNumber(NewValue));
		}

		return TRangeBound<FFrameNumber>::Inclusive(FFrameNumber(NewValue));
	}

	TRangeBound<double> MakeUpdatedDoubleBound(const TRangeBound<double>& CurrentBound, double NewValue)
	{
		if (CurrentBound.IsExclusive())
		{
			return TRangeBound<double>::Exclusive(NewValue);
		}

		return TRangeBound<double>::Inclusive(NewValue);
	}

	bool TryApplyStepToDesiredState(
		const FUnrealAssistantLevelSequencePatchStep& Step,
		FDesiredLevelSequenceState& InOutState,
		FString& OutReason)
	{
		if (Step.RouteSpec == nullptr || !Step.NewValue.IsValid())
		{
			OutReason = TEXT("LevelSequence patch step is invalid.");
			return false;
		}

		switch (Step.RouteSpec->FieldKind)
		{
		case ELevelSequenceFieldKind::PlaybackRangeLowerValue:
			{
				int32 Value = 0;
				if (!TryReadInteger(Step.NewValue, Value))
				{
					OutReason = TEXT("LevelSequence playback_range lower bound must be an integer.");
					return false;
				}

				InOutState.PlaybackRange = TRange<FFrameNumber>(
					MakeUpdatedFrameBound(InOutState.PlaybackRange.GetLowerBound(), Value),
					InOutState.PlaybackRange.GetUpperBound());
				return true;
			}

		case ELevelSequenceFieldKind::PlaybackRangeUpperValue:
			{
				int32 Value = 0;
				if (!TryReadInteger(Step.NewValue, Value))
				{
					OutReason = TEXT("LevelSequence playback_range upper bound must be an integer.");
					return false;
				}

				InOutState.PlaybackRange = TRange<FFrameNumber>(
					InOutState.PlaybackRange.GetLowerBound(),
					MakeUpdatedFrameBound(InOutState.PlaybackRange.GetUpperBound(), Value));
				return true;
			}

		case ELevelSequenceFieldKind::ViewRangeLowerValue:
		case ELevelSequenceFieldKind::ViewRangeUpperValue:
		case ELevelSequenceFieldKind::WorkingRangeLowerValue:
		case ELevelSequenceFieldKind::WorkingRangeUpperValue:
			{
				double Value = 0.0;
				if (!TryReadNumber(Step.NewValue, Value))
				{
					OutReason = TEXT("LevelSequence range value must be numeric.");
					return false;
				}

				if (Step.RouteSpec->FieldKind == ELevelSequenceFieldKind::ViewRangeLowerValue)
				{
					InOutState.ViewRange = TRange<double>(
						MakeUpdatedDoubleBound(InOutState.ViewRange.GetLowerBound(), Value),
						InOutState.ViewRange.GetUpperBound());
				}
				else if (Step.RouteSpec->FieldKind == ELevelSequenceFieldKind::ViewRangeUpperValue)
				{
					InOutState.ViewRange = TRange<double>(
						InOutState.ViewRange.GetLowerBound(),
						MakeUpdatedDoubleBound(InOutState.ViewRange.GetUpperBound(), Value));
				}
				else if (Step.RouteSpec->FieldKind == ELevelSequenceFieldKind::WorkingRangeLowerValue)
				{
					InOutState.WorkingRange = TRange<double>(
						MakeUpdatedDoubleBound(InOutState.WorkingRange.GetLowerBound(), Value),
						InOutState.WorkingRange.GetUpperBound());
				}
				else
				{
					InOutState.WorkingRange = TRange<double>(
						InOutState.WorkingRange.GetLowerBound(),
						MakeUpdatedDoubleBound(InOutState.WorkingRange.GetUpperBound(), Value));
				}

				return true;
			}

		case ELevelSequenceFieldKind::TickResolutionNumerator:
		case ELevelSequenceFieldKind::TickResolutionDenominator:
		case ELevelSequenceFieldKind::DisplayRateNumerator:
		case ELevelSequenceFieldKind::DisplayRateDenominator:
			{
				int32 Value = 0;
				if (!TryReadInteger(Step.NewValue, Value) || Value <= 0)
				{
					OutReason = TEXT("LevelSequence frame-rate fields must be positive integers.");
					return false;
				}

				if (Step.RouteSpec->FieldKind == ELevelSequenceFieldKind::TickResolutionNumerator)
				{
					InOutState.TickResolution.Numerator = Value;
				}
				else if (Step.RouteSpec->FieldKind == ELevelSequenceFieldKind::TickResolutionDenominator)
				{
					InOutState.TickResolution.Denominator = Value;
				}
				else if (Step.RouteSpec->FieldKind == ELevelSequenceFieldKind::DisplayRateNumerator)
				{
					InOutState.DisplayRate.Numerator = Value;
				}
				else
				{
					InOutState.DisplayRate.Denominator = Value;
				}

				return true;
			}

		case ELevelSequenceFieldKind::EvaluationType:
			{
				FString InputValue;
				FString CanonicalName;
				EMovieSceneEvaluationType EnumValue = EMovieSceneEvaluationType::WithSubFrames;
				if (!TryReadString(Step.NewValue, InputValue) ||
					!TryResolveEnumValueByName(InputValue, EnumValue, CanonicalName))
				{
					OutReason = TEXT("LevelSequence evaluation_type is invalid.");
					return false;
				}

				InOutState.EvaluationType = EnumValue;
				return true;
			}

		case ELevelSequenceFieldKind::ClockSource:
			{
				FString InputValue;
				FString CanonicalName;
				EUpdateClockSource EnumValue = EUpdateClockSource::Tick;
				if (!TryReadString(Step.NewValue, InputValue) ||
					!TryResolveEnumValueByName(InputValue, EnumValue, CanonicalName))
				{
					OutReason = TEXT("LevelSequence clock_source is invalid.");
					return false;
				}

				if (EnumValue == EUpdateClockSource::Custom)
				{
					OutReason = TEXT("LevelSequence Layer 1 does not support custom clock sources.");
					return false;
				}

				InOutState.ClockSource = EnumValue;
				return true;
			}

		case ELevelSequenceFieldKind::PlaybackRangeLocked:
			{
				bool bValue = false;
				if (!TryReadBool(Step.NewValue, bValue))
				{
					OutReason = TEXT("LevelSequence playback_range_locked must be boolean.");
					return false;
				}

				InOutState.bPlaybackRangeLocked = bValue;
				return true;
			}
		}

		OutReason = TEXT("The requested LevelSequence route is not supported.");
		return false;
	}

	bool TryBuildDesiredState(
		ULevelSequence* LevelSequence,
		const TArray<FUnrealAssistantLevelSequencePatchStep>& Steps,
		FDesiredLevelSequenceState& OutState,
		FString& OutReason)
	{
		if (!TryInitializeDesiredState(LevelSequence, OutState, OutReason))
		{
			return false;
		}

		for (const FUnrealAssistantLevelSequencePatchStep& Step : Steps)
		{
			if (!TryApplyStepToDesiredState(Step, OutState, OutReason))
			{
				return false;
			}
		}

		NormalizeDesiredState(OutState);
		return ValidateDesiredState(OutState, OutReason);
	}

	bool ApplyDesiredStateToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FDesiredLevelSequenceState& DesiredState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> PlaybackObject;
		if (!Snapshot.IsValid() ||
			!TryGetTargetObject(Snapshot, LevelSequenceRouteSpecs[10], PlaybackObject))
		{
			OutReason = TEXT("LevelSequence preview snapshot is missing defaults.playback.");
			return false;
		}

		PlaybackObject->SetObjectField(TEXT("playback_range"), MakeFrameRangeJsonObject(DesiredState.PlaybackRange));
		PlaybackObject->SetObjectField(TEXT("view_range"), MakeDoubleRangeJsonObject(DesiredState.ViewRange));
		PlaybackObject->SetObjectField(TEXT("working_range"), MakeDoubleRangeJsonObject(DesiredState.WorkingRange));
		PlaybackObject->SetObjectField(TEXT("tick_resolution"), MakeFrameRateJsonObject(DesiredState.TickResolution));
		PlaybackObject->SetObjectField(TEXT("display_rate"), MakeFrameRateJsonObject(DesiredState.DisplayRate));
		PlaybackObject->SetStringField(TEXT("evaluation_type"), StaticEnum<EMovieSceneEvaluationType>()->GetNameStringByValue(static_cast<int64>(DesiredState.EvaluationType)));
		PlaybackObject->SetStringField(TEXT("clock_source"), StaticEnum<EUpdateClockSource>()->GetNameStringByValue(static_cast<int64>(DesiredState.ClockSource)));
		PlaybackObject->SetBoolField(TEXT("playback_range_locked"), DesiredState.bPlaybackRangeLocked);
		return true;
	}

	void AddDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FLevelSequenceRouteSpec& Spec,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		const TSharedPtr<FJsonValue> BeforeValue = GetCurrentValue(BeforeSnapshot, Spec);
		const TSharedPtr<FJsonValue> AfterValue = GetCurrentValue(AfterSnapshot, Spec);
		if (UnrealAssistant::Patching::AreJsonValuesEqual(BeforeValue, AfterValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Spec.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(BeforeValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(AfterValue);
	}

	void BuildDiffFromSnapshots(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterPreviewSnapshot,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FLevelSequenceRouteSpec& Spec : LevelSequenceRouteSpecs)
		{
			AddDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, Spec, OutChanges);
		}
	}

	bool DoWritableRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot)
	{
		for (const FLevelSequenceRouteSpec& Spec : LevelSequenceRouteSpecs)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentValue(ExpectedSnapshot, Spec),
				GetCurrentValue(ActualSnapshot, Spec)))
			{
				return false;
			}
		}

		return true;
	}

	void AddStructureDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FLevelSequenceStructureRouteSpec& Spec,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		const TSharedPtr<FJsonValue> BeforeValue = GetCurrentStructureValue(BeforeSnapshot, Spec);
		const TSharedPtr<FJsonValue> AfterValue = GetCurrentStructureValue(AfterSnapshot, Spec);
		if (UnrealAssistant::Patching::AreJsonValuesEqual(BeforeValue, AfterValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Spec.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(BeforeValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(AfterValue);
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot,
		const TArray<FUnrealAssistantLevelSequenceStructureStep>& Steps)
	{
		for (const FUnrealAssistantLevelSequenceStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentStructureValue(ExpectedSnapshot, *Step.RouteSpec),
				GetCurrentStructureValue(ActualSnapshot, *Step.RouteSpec)))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantLevelSequenceStructureStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TSet<FString> SeenPaths;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("LevelSequence structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					LevelSequenceStructurePatchHint));
				return false;
			}

			const FLevelSequenceStructureRouteSpec* RouteSpec = FindStructureRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("LevelSequence Layer 2 exact structure requests only accept /folders and /marked_frames. '%s' is not a structure route."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					LevelSequenceStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("DUPLICATE_PATCH_PATH"),
					FString::Printf(TEXT("LevelSequence structure route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					LevelSequenceStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			FUnrealAssistantLevelSequenceStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString CanonicalReason;
			if (RouteSpec->Kind == ELevelSequenceStructureKind::Folders)
			{
				if (!TryParseFoldersValue(Operation.Value, Step.Folders, CanonicalReason))
				{
					OutErrors.Add(MakePatchError(
						TEXT("INVALID_PATCH_VALUE"),
						CanonicalReason,
						AssetData.PackageName.ToString(),
						Operation.Path,
						LevelSequenceStructurePatchHint));
					return false;
				}

				Step.NewValue = MakeFoldersJsonValue(Step.Folders);
			}
			else
			{
				if (!TryParseMarkedFramesValue(Operation.Value, Step.MarkedFrames, CanonicalReason))
				{
					OutErrors.Add(MakePatchError(
						TEXT("INVALID_PATCH_VALUE"),
						CanonicalReason,
						AssetData.PackageName.ToString(),
						Operation.Path,
						LevelSequenceStructurePatchHint));
					return false;
				}

				Step.NewValue = MakeMarkedFramesJsonValue(Step.MarkedFrames);
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current LevelSequence structure and was skipped."), RouteSpec->Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	void ApplyStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FUnrealAssistantLevelSequenceStructureStep>& Steps)
	{
		if (!Snapshot.IsValid())
		{
			return;
		}

		for (const FUnrealAssistantLevelSequenceStructureStep& Step : Steps)
		{
			if (Step.RouteSpec != nullptr && Step.NewValue.IsValid())
			{
				Snapshot->SetField(Step.RouteSpec->FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			}
		}
	}

	void BuildStructureDiffFromSnapshots(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterPreviewSnapshot,
		const TArray<FUnrealAssistantLevelSequenceStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantLevelSequenceStructureStep& Step : Steps)
		{
			if (Step.RouteSpec != nullptr)
			{
				AddStructureDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, *Step.RouteSpec, OutChanges);
			}
		}
	}

	void CollectTrackSignatureMap(UMovieScene* MovieScene, TMap<FString, UMovieSceneTrack*>& OutTracksBySignature)
	{
		OutTracksBySignature.Reset();
		if (MovieScene == nullptr)
		{
			return;
		}

		auto AddTrack = [&](UMovieSceneTrack* Track)
		{
			if (Track == nullptr)
			{
				return;
			}

			OutTracksBySignature.FindOrAdd(Track->GetSignature().ToString(EGuidFormats::DigitsWithHyphensLower), Track);
		};

		for (UMovieSceneTrack* Track : MovieScene->GetTracks())
		{
			AddTrack(Track);
		}

		for (const FMovieSceneBinding& Binding : MovieScene->GetBindings())
		{
			for (UMovieSceneTrack* Track : Binding.GetTracks())
			{
				AddTrack(Track);
			}
		}
	}

	void CollectBindingGuids(UMovieScene* MovieScene, TSet<FGuid>& OutBindingGuids)
	{
		OutBindingGuids.Reset();
		if (MovieScene == nullptr)
		{
			return;
		}

		for (const FMovieSceneBinding& Binding : MovieScene->GetBindings())
		{
			OutBindingGuids.Add(Binding.GetObjectGuid());
		}
	}

	void ClearRootFolders(UMovieScene* MovieScene)
	{
		if (MovieScene == nullptr)
		{
			return;
		}

		while (MovieScene->GetRootFolders().Num() > 0)
		{
			MovieScene->RemoveRootFolder(0);
		}
	}

	bool TryCreateFolderRecursive(
		UMovieScene* MovieScene,
		UMovieSceneFolder* ParentFolder,
		const FLevelSequenceFolderNode& FolderNode,
		const TSet<FGuid>& ExistingBindingGuids,
		const TMap<FString, UMovieSceneTrack*>& TracksBySignature,
		FString& OutReason)
	{
		UMovieSceneFolder* NewFolder = NewObject<UMovieSceneFolder>(MovieScene, NAME_None, RF_Transactional);
		if (NewFolder == nullptr)
		{
			OutReason = FString::Printf(TEXT("Failed to allocate LevelSequence folder '%s'."), *FolderNode.Name);
			return false;
		}

		NewFolder->Modify();
		NewFolder->SetFolderName(FName(*FolderNode.Name));
#if WITH_EDITORONLY_DATA
		NewFolder->SetFolderColor(FolderNode.Color);
		NewFolder->SetSortingOrder(FolderNode.SortingOrder);
#endif

		if (ParentFolder != nullptr)
		{
			ParentFolder->AddChildFolder(NewFolder);
		}
		else
		{
			MovieScene->AddRootFolder(NewFolder);
		}

		for (const FGuid& BindingGuid : FolderNode.ChildObjectBindings)
		{
			if (!ExistingBindingGuids.Contains(BindingGuid))
			{
				OutReason = FString::Printf(TEXT("LevelSequence folder '%s' references object binding '%s', but that binding does not exist in the current sequence."), *FolderNode.Name, *BindingGuid.ToString(EGuidFormats::DigitsWithHyphensLower));
				return false;
			}

			NewFolder->AddChildObjectBinding(BindingGuid);
		}

		for (const FLevelSequenceFolderTrackReference& TrackReference : FolderNode.ChildTracks)
		{
			UMovieSceneTrack* const* TrackPtr = TracksBySignature.Find(TrackReference.Signature);
			if (TrackPtr == nullptr || *TrackPtr == nullptr)
			{
				OutReason = FString::Printf(TEXT("LevelSequence folder '%s' references track signature '%s', but that track does not exist in the current sequence."), *FolderNode.Name, *TrackReference.Signature);
				return false;
			}

			NewFolder->AddChildTrack(*TrackPtr);
		}

		for (const FLevelSequenceFolderNode& ChildFolder : FolderNode.ChildFolders)
		{
			if (!TryCreateFolderRecursive(MovieScene, NewFolder, ChildFolder, ExistingBindingGuids, TracksBySignature, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryApplyFolderStructureStep(
		UMovieScene* MovieScene,
		const FUnrealAssistantLevelSequenceStructureStep& Step,
		FString& OutReason)
	{
		TSet<FGuid> ExistingBindingGuids;
		CollectBindingGuids(MovieScene, ExistingBindingGuids);

		TMap<FString, UMovieSceneTrack*> TracksBySignature;
		CollectTrackSignatureMap(MovieScene, TracksBySignature);

		ClearRootFolders(MovieScene);
		for (const FLevelSequenceFolderNode& Folder : Step.Folders)
		{
			if (!TryCreateFolderRecursive(MovieScene, nullptr, Folder, ExistingBindingGuids, TracksBySignature, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryApplyMarkedFramesStructureStep(
		UMovieScene* MovieScene,
		const FUnrealAssistantLevelSequenceStructureStep& Step,
		FString& OutReason)
	{
		if (MovieScene == nullptr)
		{
			OutReason = TEXT("LevelSequence does not have a valid MovieScene.");
			return false;
		}

		MovieScene->SetMarkedFramesLocked(false);
		MovieScene->DeleteMarkedFrames();
		for (const FLevelSequenceMarkedFrameNode& Mark : Step.MarkedFrames)
		{
			FMovieSceneMarkedFrame NewMark(FFrameNumber(Mark.Frame));
			NewMark.Label = Mark.Label;
#if WITH_EDITORONLY_DATA
			NewMark.Comment = Mark.Comment;
			NewMark.bUseCustomColor = Mark.bUseCustomColor;
			NewMark.CustomColor = Mark.CustomColor;
#endif
			NewMark.bIsDeterminismFence = Mark.bDeterminismFence;
			NewMark.bIsInclusiveTime = Mark.bInclusiveTime;
			MovieScene->AddMarkedFrame(NewMark);
		}

		return true;
	}

	bool TryApplyStructureSteps(
		ULevelSequence* LevelSequence,
		const TArray<FUnrealAssistantLevelSequenceStructureStep>& Steps,
		FString& OutReason)
	{
		UMovieScene* MovieScene = nullptr;
		if (!TryGetMovieScene(LevelSequence, MovieScene, OutReason))
		{
			return false;
		}

		LevelSequence->Modify();
		MovieScene->Modify();
		LevelSequence->PreEditChange(nullptr);
		MovieScene->PreEditChange(nullptr);

		for (const FUnrealAssistantLevelSequenceStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind == ELevelSequenceStructureKind::Folders)
			{
				if (!TryApplyFolderStructureStep(MovieScene, Step, OutReason))
				{
					return false;
				}
			}
			else if (!TryApplyMarkedFramesStructureStep(MovieScene, Step, OutReason))
			{
				return false;
			}
		}

		MovieScene->PostEditChange();
		MovieScene->MarkPackageDirty();
		LevelSequence->PostEditChange();
		LevelSequence->MarkPackageDirty();
		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantLevelSequencePatchStep>& OutSteps,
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
					FString::Printf(TEXT("LevelSequence route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FLevelSequenceRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("LevelSequence route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active LevelSequence Layer 1 routes under /defaults/playback.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeValue(*RouteSpec, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalReason,
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentValue(BeforeSnapshot, *RouteSpec);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current LevelSequence value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantLevelSequencePatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(ULevelSequence* LevelSequence, const FDesiredLevelSequenceState& DesiredState, FString& OutReason)
	{
		UMovieScene* MovieScene = nullptr;
		if (!TryGetMovieScene(LevelSequence, MovieScene, OutReason))
		{
			return false;
		}

		LevelSequence->Modify();
		MovieScene->Modify();
		LevelSequence->PreEditChange(nullptr);
		MovieScene->PreEditChange(nullptr);

		MovieScene->SetTickResolutionDirectly(DesiredState.TickResolution);
		MovieScene->SetDisplayRate(DesiredState.DisplayRate);
		MovieScene->SetEvaluationType(DesiredState.EvaluationType);
		MovieScene->SetClockSource(DesiredState.ClockSource);
		MovieScene->SetPlaybackRange(DesiredState.PlaybackRange);
		MovieScene->SetViewRange(
			DesiredState.ViewRange.GetLowerBound().IsOpen() ? 0.0 : DesiredState.ViewRange.GetLowerBound().GetValue(),
			DesiredState.ViewRange.GetUpperBound().IsOpen() ? 0.0 : DesiredState.ViewRange.GetUpperBound().GetValue());
		MovieScene->SetWorkingRange(
			DesiredState.WorkingRange.GetLowerBound().IsOpen() ? 0.0 : DesiredState.WorkingRange.GetLowerBound().GetValue(),
			DesiredState.WorkingRange.GetUpperBound().IsOpen() ? 0.0 : DesiredState.WorkingRange.GetUpperBound().GetValue());
		MovieScene->SetPlaybackRangeLocked(DesiredState.bPlaybackRangeLocked);

		MovieScene->PostEditChange();
		MovieScene->MarkPackageDirty();
		LevelSequence->PostEditChange();
		LevelSequence->MarkPackageDirty();
		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		ULevelSequence* LevelSequence,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, LevelSequence, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantLevelSequenceStructureStep> PatchSteps;
		if (!BuildStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.AfterPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
		ApplyStructurePreviewSnapshot(OutResult.AfterPreviewSnapshot, PatchSteps);

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSnapshots(OutResult.BeforeSnapshot, OutResult.AfterPreviewSnapshot, PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("LevelSequence assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save LevelSequence assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective LevelSequence structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(LevelSequence, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), LevelSequenceStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(LevelSequence, TEXT("LevelSequence"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("LevelSequence auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, LevelSequence, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot, PatchSteps))
		{
			OutResult.Warnings.Add(TEXT("Live LevelSequence structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		ULevelSequence* LevelSequence,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, LevelSequence, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantLevelSequencePatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FDesiredLevelSequenceState DesiredState;
		FString PreviewReason;
		if (!TryBuildDesiredState(LevelSequence, PatchSteps, DesiredState, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.AfterPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
		if (!ApplyDesiredStateToPreviewSnapshot(OutResult.AfterPreviewSnapshot, DesiredState, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildDiffFromSnapshots(OutResult.BeforeSnapshot, OutResult.AfterPreviewSnapshot, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("LevelSequence assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save LevelSequence assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective LevelSequence changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(LevelSequence, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(LevelSequence, TEXT("LevelSequence"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("LevelSequence auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, LevelSequence, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live LevelSequence result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantLevelSequenceWriter::ExecutePatch(
	const FAssetData& AssetData,
	ULevelSequence* LevelSequence,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;

	bool bHasStructureOperations = false;
	bool bHasNonStructureOperations = false;
	for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
	{
		if (FindStructureRouteSpec(Operation.Path) != nullptr)
		{
			bHasStructureOperations = true;
		}
		else
		{
			bHasNonStructureOperations = true;
		}
	}

	if (bHasStructureOperations && bHasNonStructureOperations)
	{
		OutResult = {};
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("LevelSequence Layer 2 exact structure patches under /folders and /marked_frames must currently be sent separately from LevelSequence Layer 1 playback routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			LevelSequenceStructurePatchHint
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, LevelSequence, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, LevelSequence, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
