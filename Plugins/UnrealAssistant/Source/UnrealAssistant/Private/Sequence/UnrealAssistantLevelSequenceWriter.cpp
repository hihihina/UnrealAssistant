#include "Sequence/UnrealAssistantLevelSequenceWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* LevelSequencePatchHint = TEXT("Use export_asset_json first and patch supported LevelSequence /defaults/playback routes.");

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

	struct FLevelSequenceRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectPath;
		const TCHAR* ValueField;
		ELevelSequenceFieldKind FieldKind;
	};

	struct FUnrealAssistantLevelSequencePatchStep
	{
		const FLevelSequenceRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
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
	return ExecutePatchInternal(AssetData, LevelSequence, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
