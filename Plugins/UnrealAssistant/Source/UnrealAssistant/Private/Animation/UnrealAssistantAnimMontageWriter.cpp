#include "Animation/UnrealAssistantAnimMontageWriter.h"

#include "Algo/Sort.h"
#include "Animation/AnimMontage.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* AnimMontagePatchHint = TEXT("Use export_asset_json first and patch supported AnimMontage /defaults routes, or replace the exact Layer 2 /sections block.");
	constexpr const TCHAR* AnimMontageStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /sections block. Do not mix this exact Layer 2 structure route with AnimMontage Layer 1 routes.");

	enum class EAnimMontageFieldKind : uint8
	{
		RateScale,
		EnableAutoBlendOut,
		BlendInTime,
		BlendOutTime
	};

	enum class EAnimMontageStructureKind : uint8
	{
		Sections
	};

	struct FAnimMontageRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ContainerField;
		const TCHAR* ValueField;
		EAnimMontageFieldKind FieldKind;
	};

	struct FAnimMontageStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* FieldName;
		EAnimMontageStructureKind Kind;
	};

	struct FUnrealAssistantAnimMontagePatchStep
	{
		const FAnimMontageRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FUnrealAssistantAnimMontageSectionSpec
	{
		FString Name;
		FName SectionName = NAME_None;
		double StartTime = 0.0;
		FString NextSection;
		FName NextSectionName = NAME_None;
	};

	struct FUnrealAssistantAnimMontageStructureStep
	{
		const FAnimMontageStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantAnimMontageSectionSpec> Sections;
	};

	struct FDesiredAnimMontageState
	{
		double RateScale = 1.0;
		bool bEnableAutoBlendOut = true;
		double BlendInTime = 0.0;
		double BlendOutTime = 0.0;
	};

	const FAnimMontageRouteSpec AnimMontageRouteSpecs[] = {
		{ TEXT("/defaults/rate_scale"), nullptr, TEXT("rate_scale"), EAnimMontageFieldKind::RateScale },
		{ TEXT("/defaults/enable_auto_blend_out"), nullptr, TEXT("enable_auto_blend_out"), EAnimMontageFieldKind::EnableAutoBlendOut },
		{ TEXT("/defaults/blend_in/blend_time"), TEXT("blend_in"), TEXT("blend_time"), EAnimMontageFieldKind::BlendInTime },
		{ TEXT("/defaults/blend_out/blend_time"), TEXT("blend_out"), TEXT("blend_time"), EAnimMontageFieldKind::BlendOutTime }
	};

	const FAnimMontageStructureRouteSpec AnimMontageStructureRouteSpecs[] = {
		{ TEXT("/sections"), TEXT("sections"), EAnimMontageStructureKind::Sections }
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

	const FAnimMontageRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FAnimMontageRouteSpec& Spec : AnimMontageRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	const FAnimMontageStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FAnimMontageStructureRouteSpec& Spec : AnimMontageStructureRouteSpecs)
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
		const FString& Hint = AnimMontagePatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetDefaultsObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutDefaults)
	{
		OutDefaults.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* DefaultsValue = Snapshot->Values.Find(TEXT("defaults"));
		if (DefaultsValue == nullptr || !DefaultsValue->IsValid() || (*DefaultsValue)->Type != EJson::Object)
		{
			return false;
		}

		OutDefaults = (*DefaultsValue)->AsObject();
		return OutDefaults.IsValid();
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FAnimMontageRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonObject>* ContainerObject = nullptr;
		if (Spec.ContainerField != nullptr)
		{
			if (!Defaults->TryGetObjectField(Spec.ContainerField, ContainerObject) || ContainerObject == nullptr || !ContainerObject->IsValid())
			{
				return MakeShared<FJsonValueNull>();
			}

			if (const TSharedPtr<FJsonValue>* NestedValue = (*ContainerObject)->Values.Find(Spec.ValueField))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*NestedValue);
			}

			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Defaults->Values.Find(Spec.ValueField))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FAnimMontageStructureRouteSpec& RouteSpec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Snapshot->Values.Find(RouteSpec.FieldName))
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

	bool TryCanonicalizeValue(
		const FAnimMontageRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EAnimMontageFieldKind::EnableAutoBlendOut:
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
		case EAnimMontageFieldKind::RateScale:
		case EAnimMontageFieldKind::BlendInTime:
		case EAnimMontageFieldKind::BlendOutTime:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a finite numeric value.");
				return false;
			}

			if ((Spec.FieldKind == EAnimMontageFieldKind::BlendInTime || Spec.FieldKind == EAnimMontageFieldKind::BlendOutTime) && NumberValue < 0.0)
			{
				OutReason = TEXT("Blend times must be greater than or equal to zero.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported AnimMontage patch field.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantAnimMontagePatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);

		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(OutPreviewSnapshot, Defaults))
		{
			OutReason = TEXT("AnimMontage preview snapshot is missing defaults.");
			return false;
		}

		for (const FUnrealAssistantAnimMontagePatchStep& Step : Steps)
		{
			if (Step.RouteSpec->ContainerField != nullptr)
			{
				const TSharedPtr<FJsonObject>* ContainerObject = nullptr;
				if (!Defaults->TryGetObjectField(Step.RouteSpec->ContainerField, ContainerObject) || ContainerObject == nullptr || !ContainerObject->IsValid())
				{
					OutReason = FString::Printf(TEXT("AnimMontage preview snapshot is missing defaults.%s."), Step.RouteSpec->ContainerField);
					return false;
				}

				(*ContainerObject)->SetField(Step.RouteSpec->ValueField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			}
			else
			{
				Defaults->SetField(Step.RouteSpec->ValueField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			}
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredAnimMontageState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			OutReason = TEXT("AnimMontage preview snapshot is missing defaults.");
			return false;
		}

		if (!Defaults->TryGetNumberField(TEXT("rate_scale"), OutState.RateScale))
		{
			OutReason = TEXT("AnimMontage preview snapshot is missing defaults.rate_scale.");
			return false;
		}

		if (!Defaults->TryGetBoolField(TEXT("enable_auto_blend_out"), OutState.bEnableAutoBlendOut))
		{
			OutReason = TEXT("AnimMontage preview snapshot is missing defaults.enable_auto_blend_out.");
			return false;
		}

		const TSharedPtr<FJsonObject>* BlendInObject = nullptr;
		if (!Defaults->TryGetObjectField(TEXT("blend_in"), BlendInObject) || BlendInObject == nullptr || !BlendInObject->IsValid() || !(*BlendInObject)->TryGetNumberField(TEXT("blend_time"), OutState.BlendInTime))
		{
			OutReason = TEXT("AnimMontage preview snapshot is missing defaults.blend_in.blend_time.");
			return false;
		}

		const TSharedPtr<FJsonObject>* BlendOutObject = nullptr;
		if (!Defaults->TryGetObjectField(TEXT("blend_out"), BlendOutObject) || BlendOutObject == nullptr || !BlendOutObject->IsValid() || !(*BlendOutObject)->TryGetNumberField(TEXT("blend_time"), OutState.BlendOutTime))
		{
			OutReason = TEXT("AnimMontage preview snapshot is missing defaults.blend_out.blend_time.");
			return false;
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FAnimMontageRouteSpec& Spec,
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

	TSharedPtr<FJsonValue> MakeSectionJsonValue(const FUnrealAssistantAnimMontageSectionSpec& Section)
	{
		TSharedPtr<FJsonObject> SectionObject = MakeShared<FJsonObject>();
		SectionObject->SetStringField(TEXT("name"), Section.Name);
		SectionObject->SetNumberField(TEXT("start_time"), Section.StartTime);
		SectionObject->SetStringField(TEXT("next_section"), Section.NextSection);
		return MakeShared<FJsonValueObject>(SectionObject);
	}

	TSharedPtr<FJsonValue> MakeSectionsJsonValue(const TArray<FUnrealAssistantAnimMontageSectionSpec>& Sections)
	{
		TArray<TSharedPtr<FJsonValue>> SectionValues;
		SectionValues.Reserve(Sections.Num());
		for (const FUnrealAssistantAnimMontageSectionSpec& Section : Sections)
		{
			SectionValues.Add(MakeSectionJsonValue(Section));
		}

		return MakeShared<FJsonValueArray>(SectionValues);
	}

	bool TryParseSectionEntry(
		UAnimMontage* AnimMontage,
		const TSharedPtr<FJsonObject>& SectionObject,
		FUnrealAssistantAnimMontageSectionSpec& OutSection,
		FString& OutReason)
	{
		if (!SectionObject.IsValid())
		{
			OutReason = TEXT("AnimMontage exact /sections requires each array entry to be an object.");
			return false;
		}

		const TSharedPtr<FJsonValue>* NameValue = SectionObject->Values.Find(TEXT("name"));
		FString RawName;
		if (NameValue == nullptr || !TryReadString(*NameValue, RawName))
		{
			OutReason = TEXT("AnimMontage exact /sections requires each entry to provide a string 'name'.");
			return false;
		}

		RawName.TrimStartAndEndInline();
		const FName CanonicalSectionName(*RawName);
		if (RawName.IsEmpty() || CanonicalSectionName.IsNone())
		{
			OutReason = TEXT("AnimMontage exact /sections requires non-empty section names that do not resolve to NAME_None.");
			return false;
		}

		const TSharedPtr<FJsonValue>* StartTimeValue = SectionObject->Values.Find(TEXT("start_time"));
		double StartTime = 0.0;
		if (StartTimeValue == nullptr || !TryReadNumber(*StartTimeValue, StartTime))
		{
			OutReason = TEXT("AnimMontage exact /sections requires each entry to provide a finite numeric 'start_time'.");
			return false;
		}

		const double PlayLength = AnimMontage != nullptr ? static_cast<double>(AnimMontage->GetPlayLength()) : 0.0;
		if (StartTime < 0.0)
		{
			OutReason = TEXT("AnimMontage exact /sections requires start_time to be greater than or equal to zero.");
			return false;
		}

		if (PlayLength > 0.0 && StartTime > PlayLength)
		{
			OutReason = FString::Printf(TEXT("AnimMontage exact /sections requires start_time to stay within the montage play length (%.6f)."), PlayLength);
			return false;
		}

		FString RawNextSection;
		const TSharedPtr<FJsonValue>* NextSectionValue = SectionObject->Values.Find(TEXT("next_section"));
		if (NextSectionValue != nullptr && NextSectionValue->IsValid())
		{
			if ((*NextSectionValue)->Type == EJson::Null)
			{
				RawNextSection.Reset();
			}
			else if (!TryReadString(*NextSectionValue, RawNextSection))
			{
				OutReason = TEXT("AnimMontage exact /sections requires 'next_section' to be a string or null when present.");
				return false;
			}
		}

		RawNextSection.TrimStartAndEndInline();
		const FName CanonicalNextSectionName(*RawNextSection);

		OutSection.Name = CanonicalSectionName.ToString();
		OutSection.SectionName = CanonicalSectionName;
		OutSection.StartTime = StartTime;
		OutSection.NextSection = CanonicalNextSectionName.IsNone() ? FString() : CanonicalNextSectionName.ToString();
		OutSection.NextSectionName = CanonicalNextSectionName;
		return true;
	}

	bool TryParseSectionsValue(
		UAnimMontage* AnimMontage,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantAnimMontageSectionSpec>& OutSections,
		FString& OutReason)
	{
		OutSections.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("AnimMontage exact /sections expects an array value.");
			return false;
		}

		TSet<FName> SeenSectionNames;
		const TArray<TSharedPtr<FJsonValue>>& SectionValues = Value->AsArray();
		OutSections.Reserve(SectionValues.Num());
		for (const TSharedPtr<FJsonValue>& SectionValue : SectionValues)
		{
			if (!SectionValue.IsValid() || SectionValue->Type != EJson::Object)
			{
				OutReason = TEXT("AnimMontage exact /sections requires each array entry to be an object.");
				return false;
			}

			FUnrealAssistantAnimMontageSectionSpec& Section = OutSections.AddDefaulted_GetRef();
			if (!TryParseSectionEntry(AnimMontage, SectionValue->AsObject(), Section, OutReason))
			{
				return false;
			}

			if (SeenSectionNames.Contains(Section.SectionName))
			{
				OutReason = FString::Printf(TEXT("AnimMontage exact /sections cannot contain duplicate section names. '%s' appears more than once."), *Section.Name);
				return false;
			}

			SeenSectionNames.Add(Section.SectionName);
		}

		for (const FUnrealAssistantAnimMontageSectionSpec& Section : OutSections)
		{
			if (!Section.NextSectionName.IsNone() && !SeenSectionNames.Contains(Section.NextSectionName))
			{
				OutReason = FString::Printf(TEXT("AnimMontage exact /sections requires next_section '%s' to reference another section in the same payload or be empty."), *Section.NextSection);
				return false;
			}
		}

		Algo::Sort(OutSections, [](const FUnrealAssistantAnimMontageSectionSpec& Left, const FUnrealAssistantAnimMontageSectionSpec& Right)
		{
			if (Left.StartTime == Right.StartTime)
			{
				return Left.Name < Right.Name;
			}

			return Left.StartTime < Right.StartTime;
		});

		return true;
	}

	void ApplyStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FUnrealAssistantAnimMontageStructureStep>& Steps)
	{
		if (!Snapshot.IsValid())
		{
			return;
		}

		for (const FUnrealAssistantAnimMontageStructureStep& Step : Steps)
		{
			if (Step.RouteSpec != nullptr && Step.NewValue.IsValid())
			{
				Snapshot->SetField(Step.RouteSpec->FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			}
		}
	}

	void AddStructureDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterPreviewSnapshot,
		const FAnimMontageStructureRouteSpec& RouteSpec,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		const TSharedPtr<FJsonValue> BeforeValue = GetCurrentStructureValue(BeforeSnapshot, RouteSpec);
		const TSharedPtr<FJsonValue> AfterValue = GetCurrentStructureValue(AfterPreviewSnapshot, RouteSpec);
		if (UnrealAssistant::Patching::AreJsonValuesEqual(BeforeValue, AfterValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = RouteSpec.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(BeforeValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(AfterValue);
	}

	void BuildStructureDiffFromSnapshots(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterPreviewSnapshot,
		const TArray<FUnrealAssistantAnimMontageStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantAnimMontageStructureStep& Step : Steps)
		{
			if (Step.RouteSpec != nullptr)
			{
				AddStructureDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, *Step.RouteSpec, OutChanges);
			}
		}
	}

	bool DoWritableRouteValuesMatch(const TSharedPtr<FJsonObject>& LeftSnapshot, const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FAnimMontageRouteSpec& Spec : AnimMontageRouteSpecs)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentValue(LeftSnapshot, Spec),
				GetCurrentValue(RightSnapshot, Spec)))
			{
				return false;
			}
		}

		return true;
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot,
		const TArray<FUnrealAssistantAnimMontageStructureStep>& Steps)
	{
		for (const FUnrealAssistantAnimMontageStructureStep& Step : Steps)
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
		UAnimMontage* AnimMontage,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantAnimMontageStructureStep>& OutSteps,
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
					FString::Printf(TEXT("AnimMontage structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					AnimMontageStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("AnimMontage exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					AnimMontageStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FAnimMontageStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("AnimMontage structure routes currently support only exact /sections."),
					AssetData.PackageName.ToString(),
					Operation.Path,
					AnimMontageStructurePatchHint));
				return false;
			}

			FUnrealAssistantAnimMontageStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryParseSectionsValue(AnimMontage, Operation.Value, Step.Sections, ParseReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ParseReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					AnimMontageStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeSectionsJsonValue(Step.Sections);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(TEXT("Patch '/sections' does not change the current AnimMontage section block and was skipped."));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantAnimMontagePatchStep>& OutSteps,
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
					FString::Printf(TEXT("AnimMontage route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FAnimMontageRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("AnimMontage route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active AnimMontage Layer 1 routes under /defaults, or send exact /sections separately. notify arrangement remains export-only for now.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current AnimMontage value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantAnimMontagePatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyStructureSteps(UAnimMontage* AnimMontage, const TArray<FUnrealAssistantAnimMontageStructureStep>& Steps, FString& OutReason)
	{
		if (AnimMontage == nullptr)
		{
			OutReason = TEXT("AnimMontage is null.");
			return false;
		}

		AnimMontage->Modify();
		AnimMontage->PreEditChange(nullptr);

		for (const FUnrealAssistantAnimMontageStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind != EAnimMontageStructureKind::Sections)
			{
				OutReason = TEXT("Unsupported AnimMontage structure route kind.");
				return false;
			}

			AnimMontage->CompositeSections.Reset();
			AnimMontage->CompositeSections.Reserve(Step.Sections.Num());
			for (const FUnrealAssistantAnimMontageSectionSpec& DesiredSection : Step.Sections)
			{
				FCompositeSection& LiveSection = AnimMontage->CompositeSections.AddDefaulted_GetRef();
				LiveSection.SectionName = DesiredSection.SectionName;
				LiveSection.Link(AnimMontage, static_cast<float>(DesiredSection.StartTime));
				LiveSection.NextSectionName = DesiredSection.NextSectionName;
			}
		}

#if WITH_EDITOR
		AnimMontage->UpdateLinkableElements();
#endif
		AnimMontage->RefreshCacheData();
		AnimMontage->PostEditChange();
		AnimMontage->MarkPackageDirty();
		return true;
	}

	bool TryApplyDesiredState(UAnimMontage* AnimMontage, const FDesiredAnimMontageState& DesiredState, FString& OutReason)
	{
		if (AnimMontage == nullptr)
		{
			OutReason = TEXT("AnimMontage is null.");
			return false;
		}

		AnimMontage->Modify();
		AnimMontage->PreEditChange(nullptr);
		AnimMontage->RateScale = static_cast<float>(DesiredState.RateScale);
		AnimMontage->bEnableAutoBlendOut = DesiredState.bEnableAutoBlendOut;
		AnimMontage->BlendIn.SetBlendTime(static_cast<float>(DesiredState.BlendInTime));
		AnimMontage->BlendOut.SetBlendTime(static_cast<float>(DesiredState.BlendOutTime));
		AnimMontage->PostEditChange();
		AnimMontage->MarkPackageDirty();
		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UAnimMontage* AnimMontage,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, AnimMontage, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantAnimMontageStructureStep> PatchSteps;
		if (!BuildStructurePatchPlan(AssetData, AnimMontage, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.AfterPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
		ApplyStructurePreviewSnapshot(OutResult.AfterPreviewSnapshot, PatchSteps);

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSnapshots(OutResult.BeforeSnapshot, OutResult.AfterPreviewSnapshot, PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("AnimMontage assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save AnimMontage assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective AnimMontage structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(AnimMontage, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), AnimMontageStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(AnimMontage, TEXT("AnimMontage"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("AnimMontage auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, AnimMontage, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot, PatchSteps))
		{
			OutResult.Warnings.Add(TEXT("Live AnimMontage structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UAnimMontage* AnimMontage,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, AnimMontage, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantAnimMontagePatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantAnimMontagePatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, *Step.RouteSpec, Step.OldValue, Step.NewValue);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("AnimMontage assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save AnimMontage assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective AnimMontage changes were planned."));
			return true;
		}

		FDesiredAnimMontageState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(AnimMontage, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(AnimMontage, TEXT("AnimMontage"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("AnimMontage auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, AnimMontage, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live AnimMontage result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantAnimMontageWriter::ExecutePatch(
	const FAssetData& AssetData,
	UAnimMontage* AnimMontage,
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
			TEXT("AnimMontage Layer 2 exact /sections requests must currently be sent separately from AnimMontage Layer 1 routes under /defaults."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			AnimMontageStructurePatchHint
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, AnimMontage, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, AnimMontage, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
