#include "Niagara/UnrealAssistantNiagaraSystemWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "INiagaraEditorTypeUtilities.h"
#include "NiagaraEmitter.h"
#include "NiagaraSystem.h"
#include "NiagaraEditorModule.h"
#include "NiagaraTypeRegistry.h"
#include "NiagaraUserRedirectionParameterStore.h"
#include "NiagaraSystemEditorData.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* NiagaraSystemPatchHint = TEXT("Use export_asset_json first and patch supported NiagaraSystem /defaults or /fixed_bounds routes, or replace the exact Layer 2 /emitters or /user_parameters block.");
	constexpr const TCHAR* NiagaraSystemStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /emitters or /user_parameters block. Do not mix these exact Layer 2 structure routes with NiagaraSystem Layer 1 routes.");

	enum class ENiagaraSystemFieldKind : uint8
	{
		Determinism,
		RandomSeed,
		WarmupTime,
		WarmupTickDelta,
		HasFixedTickDelta,
		FixedTickDeltaTime,
		FixedBoundsEnabled,
		FixedBoundsMinX,
		FixedBoundsMinY,
		FixedBoundsMinZ,
		FixedBoundsMaxX,
		FixedBoundsMaxY,
		FixedBoundsMaxZ
	};

	enum class ENiagaraSystemStructureKind : uint8
	{
		Emitters,
		UserParameters
	};

	struct FNiagaraSystemRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* ObjectPath;
		const TCHAR* ValueField;
		ENiagaraSystemFieldKind FieldKind;
	};

	struct FUnrealAssistantNiagaraSystemPatchStep
	{
		const FNiagaraSystemRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FNiagaraSystemStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		ENiagaraSystemStructureKind Kind;
	};

	struct FUnrealAssistantNiagaraUserParameterSpec
	{
		FString Name;
		FString TypeName;
		FString TypeDisplayName;
		FString Value;
		FString ValueFormat;
		bool bWriteSupported = false;
		FNiagaraTypeDefinition Type;
	};

	struct FUnrealAssistantNiagaraEmitterHandleSpec
	{
		FString Name;
		FString Id;
		FString SourceEmitter;
		FString InstanceObject;
		FString Version;
		bool bEnabled = true;
		ENiagaraEmitterMode Mode = ENiagaraEmitterMode::Standard;
	};

	struct FUnrealAssistantCurrentNiagaraEmitterHandle
	{
		int32 Index = INDEX_NONE;
		FGuid Id;
		FString IdString;
		FString Name;
		FString SourceEmitter;
		FString InstanceObject;
		FString Version;
		bool bEnabled = true;
		ENiagaraEmitterMode Mode = ENiagaraEmitterMode::Standard;
	};

	struct FUnrealAssistantNiagaraSystemStructureStep
	{
		const FNiagaraSystemStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantNiagaraEmitterHandleSpec> Emitters;
		TArray<FUnrealAssistantNiagaraUserParameterSpec> UserParameters;
	};

	struct FDesiredNiagaraSystemState
	{
		bool bDeterminism = false;
		int32 RandomSeed = 0;
		float WarmupTime = 0.0f;
		float WarmupTickDelta = 0.0f;
		bool bFixedTickDelta = false;
		float FixedTickDeltaTime = 0.01667f;
		bool bFixedBounds = false;
		FBox FixedBounds = FBox(FVector(-10.0f), FVector(10.0f));
	};

	const FNiagaraSystemRouteSpec NiagaraSystemRouteSpecs[] = {
		{ TEXT("/defaults/determinism"), TEXT("defaults"), TEXT("determinism"), ENiagaraSystemFieldKind::Determinism },
		{ TEXT("/defaults/random_seed"), TEXT("defaults"), TEXT("random_seed"), ENiagaraSystemFieldKind::RandomSeed },
		{ TEXT("/defaults/warmup_time"), TEXT("defaults"), TEXT("warmup_time"), ENiagaraSystemFieldKind::WarmupTime },
		{ TEXT("/defaults/warmup_tick_delta"), TEXT("defaults"), TEXT("warmup_tick_delta"), ENiagaraSystemFieldKind::WarmupTickDelta },
		{ TEXT("/defaults/has_fixed_tick_delta"), TEXT("defaults"), TEXT("has_fixed_tick_delta"), ENiagaraSystemFieldKind::HasFixedTickDelta },
		{ TEXT("/defaults/fixed_tick_delta_time"), TEXT("defaults"), TEXT("fixed_tick_delta_time"), ENiagaraSystemFieldKind::FixedTickDeltaTime },
		{ TEXT("/fixed_bounds/enabled"), TEXT("fixed_bounds"), TEXT("enabled"), ENiagaraSystemFieldKind::FixedBoundsEnabled },
		{ TEXT("/fixed_bounds/box/min/x"), TEXT("fixed_bounds/box/min"), TEXT("x"), ENiagaraSystemFieldKind::FixedBoundsMinX },
		{ TEXT("/fixed_bounds/box/min/y"), TEXT("fixed_bounds/box/min"), TEXT("y"), ENiagaraSystemFieldKind::FixedBoundsMinY },
		{ TEXT("/fixed_bounds/box/min/z"), TEXT("fixed_bounds/box/min"), TEXT("z"), ENiagaraSystemFieldKind::FixedBoundsMinZ },
		{ TEXT("/fixed_bounds/box/max/x"), TEXT("fixed_bounds/box/max"), TEXT("x"), ENiagaraSystemFieldKind::FixedBoundsMaxX },
		{ TEXT("/fixed_bounds/box/max/y"), TEXT("fixed_bounds/box/max"), TEXT("y"), ENiagaraSystemFieldKind::FixedBoundsMaxY },
		{ TEXT("/fixed_bounds/box/max/z"), TEXT("fixed_bounds/box/max"), TEXT("z"), ENiagaraSystemFieldKind::FixedBoundsMaxZ }
	};

	const FNiagaraSystemStructureRouteSpec NiagaraSystemStructureRouteSpecs[] = {
		{ TEXT("/emitters"), TEXT("emitters"), ENiagaraSystemStructureKind::Emitters },
		{ TEXT("/user_parameters"), TEXT("user_parameters"), ENiagaraSystemStructureKind::UserParameters }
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

	const FNiagaraSystemRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FNiagaraSystemRouteSpec& Spec : NiagaraSystemRouteSpecs)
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
		const FString& Hint = NiagaraSystemPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	const FNiagaraSystemStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FNiagaraSystemStructureRouteSpec& Spec : NiagaraSystemStructureRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	const FNiagaraSystemStructureRouteSpec* FindStructureRouteSpec(ENiagaraSystemStructureKind Kind)
	{
		for (const FNiagaraSystemStructureRouteSpec& Spec : NiagaraSystemStructureRouteSpecs)
		{
			if (Spec.Kind == Kind)
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FNiagaraSystemStructureRouteSpec& Spec)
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

	bool TryGetStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		return Object.IsValid() && Object->TryGetStringField(FieldName, OutValue);
	}

	FString CanonicalizeGuidString(const FGuid& Guid)
	{
		return Guid.IsValid() ? Guid.ToString(EGuidFormats::DigitsWithHyphensLower) : FString();
	}

	FString GetNiagaraEmitterModeString(const ENiagaraEmitterMode Mode)
	{
		const UEnum* Enum = StaticEnum<ENiagaraEmitterMode>();
		return Enum != nullptr ? Enum->GetNameStringByValue(static_cast<int64>(Mode)) : FString();
	}

	bool TryParseGuidString(const FString& GuidString, FGuid& OutGuid)
	{
		OutGuid.Invalidate();
		return !GuidString.IsEmpty() && FGuid::Parse(GuidString, OutGuid);
	}

	bool TryResolveEmitterModeByName(const FString& ModeName, ENiagaraEmitterMode& OutMode)
	{
		const UEnum* Enum = StaticEnum<ENiagaraEmitterMode>();
		if (Enum == nullptr || ModeName.IsEmpty())
		{
			return false;
		}

		const int64 EnumValue = Enum->GetValueByNameString(ModeName, EGetByNameFlags::CaseSensitive);
		if (EnumValue == INDEX_NONE)
		{
			return false;
		}

		OutMode = static_cast<ENiagaraEmitterMode>(EnumValue);
		return true;
	}

	bool TryResolveNiagaraTypeByIdentifier(const FString& TypeIdentifier, FNiagaraTypeDefinition& OutType)
	{
		if (TypeIdentifier.IsEmpty())
		{
			return false;
		}

		const TOptional<FNiagaraTypeDefinition> RegisteredType = FNiagaraTypeRegistry::GetRegisteredTypeByName(FName(*TypeIdentifier));
		if (RegisteredType.IsSet())
		{
			OutType = RegisteredType.GetValue();
			return true;
		}

		for (const FNiagaraTypeDefinition& CandidateType : FNiagaraTypeRegistry::GetRegisteredUserVariableTypes())
		{
			if (CandidateType.GetNameText().ToString().Equals(TypeIdentifier, ESearchCase::IgnoreCase))
			{
				OutType = CandidateType;
				return true;
			}
		}

		return false;
	}

	bool IsSupportedNiagaraUserParameterType(const FNiagaraTypeDefinition& Type)
	{
		const TSharedPtr<INiagaraEditorTypeUtilities, ESPMode::ThreadSafe> TypeUtilities = FNiagaraEditorModule::Get().GetTypeUtilities(Type);
		return TypeUtilities.IsValid() && TypeUtilities->CanHandlePinDefaults();
	}

	bool TryBuildCanonicalUserParameterSpec(
		const TSharedPtr<FJsonObject>& ParameterObject,
		FUnrealAssistantNiagaraUserParameterSpec& OutSpec,
		FString& OutReason)
	{
		OutSpec = {};
		OutReason.Reset();

		if (!ParameterObject.IsValid())
		{
			OutReason = TEXT("NiagaraSystem exact /user_parameters requires each array entry to be an object.");
			return false;
		}

		if (!TryGetStringField(ParameterObject, TEXT("name"), OutSpec.Name) || OutSpec.Name.IsEmpty())
		{
			OutReason = TEXT("NiagaraSystem exact /user_parameters requires every entry to provide a non-empty string 'name'.");
			return false;
		}

		FString RequestedTypeIdentifier;
		if (!TryGetStringField(ParameterObject, TEXT("type_name"), RequestedTypeIdentifier) || RequestedTypeIdentifier.IsEmpty())
		{
			TryGetStringField(ParameterObject, TEXT("type"), RequestedTypeIdentifier);
		}

		if (!TryResolveNiagaraTypeByIdentifier(RequestedTypeIdentifier, OutSpec.Type))
		{
			OutReason = FString::Printf(
				TEXT("NiagaraSystem user parameter '%s' uses unknown type identifier '%s'. Export the asset again and reuse the exported type_name."),
				*OutSpec.Name,
				*RequestedTypeIdentifier);
			return false;
		}

		FNiagaraVariable CanonicalVariable(OutSpec.Type, FName(*OutSpec.Name));
		FNiagaraUserRedirectionParameterStore::MakeUserVariable(CanonicalVariable);
		OutSpec.Name = CanonicalVariable.GetName().ToString();
		OutSpec.TypeName = OutSpec.Type.GetName();
		OutSpec.TypeDisplayName = OutSpec.Type.GetNameText().ToString();
		OutSpec.bWriteSupported = IsSupportedNiagaraUserParameterType(OutSpec.Type);
		OutSpec.ValueFormat = OutSpec.bWriteSupported ? TEXT("niagara_pin_default") : TEXT("display_text");
		TryGetStringField(ParameterObject, TEXT("value"), OutSpec.Value);

		if (OutSpec.bWriteSupported)
		{
			const TSharedPtr<INiagaraEditorTypeUtilities, ESPMode::ThreadSafe> TypeUtilities = FNiagaraEditorModule::Get().GetTypeUtilities(OutSpec.Type);
			if (!TypeUtilities.IsValid() || !TypeUtilities->CanHandlePinDefaults())
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem user parameter '%s' resolved to an unsupported writable type utility state."), *OutSpec.Name);
				return false;
			}

			FNiagaraVariable ParameterWithValue = CanonicalVariable;
			ParameterWithValue.AllocateData();
			if (!TypeUtilities->SetValueFromPinDefaultString(OutSpec.Value, ParameterWithValue))
			{
				OutReason = FString::Printf(
					TEXT("NiagaraSystem user parameter '%s' expects a valid Niagara pin-default string for type '%s'."),
					*OutSpec.Name,
					*OutSpec.TypeDisplayName);
				return false;
			}

			OutSpec.Value = TypeUtilities->GetPinDefaultStringFromValue(ParameterWithValue);
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeUserParameterJsonValue(const FUnrealAssistantNiagaraUserParameterSpec& Parameter)
	{
		TSharedPtr<FJsonObject> ParameterObject = MakeShared<FJsonObject>();
		ParameterObject->SetStringField(TEXT("name"), Parameter.Name);
		ParameterObject->SetStringField(TEXT("type"), Parameter.TypeDisplayName);
		ParameterObject->SetStringField(TEXT("type_name"), Parameter.TypeName);
		ParameterObject->SetStringField(TEXT("value_format"), Parameter.ValueFormat);
		ParameterObject->SetBoolField(TEXT("write_supported"), Parameter.bWriteSupported);
		ParameterObject->SetStringField(TEXT("value"), Parameter.Value);
		return MakeShared<FJsonValueObject>(ParameterObject);
	}

	TSharedPtr<FJsonValue> MakeUserParametersJsonValue(const TArray<FUnrealAssistantNiagaraUserParameterSpec>& Parameters)
	{
		TArray<TSharedPtr<FJsonValue>> JsonParameters;
		JsonParameters.Reserve(Parameters.Num());
		for (const FUnrealAssistantNiagaraUserParameterSpec& Parameter : Parameters)
		{
			JsonParameters.Add(MakeUserParameterJsonValue(Parameter));
		}

		return MakeShared<FJsonValueArray>(JsonParameters);
	}

	bool TryReadBool(const TSharedPtr<FJsonValue>& Value, bool& OutBool);

	bool TryParseUserParametersValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FUnrealAssistantNiagaraUserParameterSpec>& OutParameters,
		FString& OutReason)
	{
		OutParameters.Reset();
		OutReason.Reset();

		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("NiagaraSystem exact /user_parameters expects an array value.");
			return false;
		}

		TSet<FString> SeenParameterNames;
		for (const TSharedPtr<FJsonValue>& EntryValue : InputValue->AsArray())
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = TEXT("NiagaraSystem exact /user_parameters requires each array entry to be an object.");
				return false;
			}

			FUnrealAssistantNiagaraUserParameterSpec Parameter;
			if (!TryBuildCanonicalUserParameterSpec(EntryValue->AsObject(), Parameter, OutReason))
			{
				return false;
			}

			if (SeenParameterNames.Contains(Parameter.Name))
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem user parameter '%s' is duplicated inside exact /user_parameters."), *Parameter.Name);
				return false;
			}
			SeenParameterNames.Add(Parameter.Name);
			OutParameters.Add(MoveTemp(Parameter));
		}

		Algo::Sort(OutParameters, [](const FUnrealAssistantNiagaraUserParameterSpec& Left, const FUnrealAssistantNiagaraUserParameterSpec& Right)
		{
			return Left.Name < Right.Name;
		});
		return true;
	}

	bool TryBuildCanonicalEmitterHandleSpec(
		const TSharedPtr<FJsonObject>& EmitterObject,
		FUnrealAssistantNiagaraEmitterHandleSpec& OutSpec,
		FString& OutReason)
	{
		OutSpec = {};
		OutReason.Reset();

		if (!EmitterObject.IsValid())
		{
			OutReason = TEXT("NiagaraSystem exact /emitters requires each array entry to be an object.");
			return false;
		}

		if (!TryGetStringField(EmitterObject, TEXT("name"), OutSpec.Name) || OutSpec.Name.IsEmpty())
		{
			OutReason = TEXT("NiagaraSystem exact /emitters requires every entry to provide a non-empty string 'name'.");
			return false;
		}

		if (!EmitterObject->TryGetBoolField(TEXT("enabled"), OutSpec.bEnabled))
		{
			const TSharedPtr<FJsonValue>* EnabledValue = EmitterObject->Values.Find(TEXT("enabled"));
			if (EnabledValue == nullptr || !TryReadBool(*EnabledValue, OutSpec.bEnabled))
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem emitter '%s' requires a boolean 'enabled' field."), *OutSpec.Name);
				return false;
			}
		}

		FString ModeName;
		if (!TryGetStringField(EmitterObject, TEXT("mode"), ModeName) || !TryResolveEmitterModeByName(ModeName, OutSpec.Mode))
		{
			OutReason = FString::Printf(TEXT("NiagaraSystem emitter '%s' requires a valid Niagara emitter mode string in 'mode'."), *OutSpec.Name);
			return false;
		}

		TryGetStringField(EmitterObject, TEXT("id"), OutSpec.Id);
		TryGetStringField(EmitterObject, TEXT("source_emitter"), OutSpec.SourceEmitter);
		if (!TryGetStringField(EmitterObject, TEXT("instance_object"), OutSpec.InstanceObject) || OutSpec.InstanceObject.IsEmpty())
		{
			TryGetStringField(EmitterObject, TEXT("source_object"), OutSpec.InstanceObject);
		}

		FString VersionString;
		TryGetStringField(EmitterObject, TEXT("version"), VersionString);
		if (!VersionString.IsEmpty())
		{
			FGuid VersionGuid;
			if (!TryParseGuidString(VersionString, VersionGuid))
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem emitter '%s' has an invalid version guid '%s'."), *OutSpec.Name, *VersionString);
				return false;
			}

			OutSpec.Version = CanonicalizeGuidString(VersionGuid);
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeEmitterHandleJsonValue(const FUnrealAssistantNiagaraEmitterHandleSpec& Emitter)
	{
		TSharedPtr<FJsonObject> EmitterObject = MakeShared<FJsonObject>();
		EmitterObject->SetStringField(TEXT("name"), Emitter.Name);
		EmitterObject->SetBoolField(TEXT("enabled"), Emitter.bEnabled);
		EmitterObject->SetStringField(TEXT("mode"), GetNiagaraEmitterModeString(Emitter.Mode));
		if (!Emitter.SourceEmitter.IsEmpty())
		{
			EmitterObject->SetStringField(TEXT("source_emitter"), Emitter.SourceEmitter);
		}
		if (!Emitter.InstanceObject.IsEmpty())
		{
			EmitterObject->SetStringField(TEXT("instance_object"), Emitter.InstanceObject);
		}
		if (!Emitter.Version.IsEmpty())
		{
			EmitterObject->SetStringField(TEXT("version"), Emitter.Version);
		}
		return MakeShared<FJsonValueObject>(EmitterObject);
	}

	TSharedPtr<FJsonValue> MakeEmittersJsonValue(const TArray<FUnrealAssistantNiagaraEmitterHandleSpec>& Emitters)
	{
		TArray<TSharedPtr<FJsonValue>> JsonEmitters;
		JsonEmitters.Reserve(Emitters.Num());
		for (const FUnrealAssistantNiagaraEmitterHandleSpec& Emitter : Emitters)
		{
			JsonEmitters.Add(MakeEmitterHandleJsonValue(Emitter));
		}

		return MakeShared<FJsonValueArray>(JsonEmitters);
	}

	bool TryParseEmittersValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FUnrealAssistantNiagaraEmitterHandleSpec>& OutEmitters,
		FString& OutReason)
	{
		OutEmitters.Reset();
		OutReason.Reset();

		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("NiagaraSystem exact /emitters expects an array value.");
			return false;
		}

		TSet<FString> SeenEmitterNames;
		for (const TSharedPtr<FJsonValue>& EntryValue : InputValue->AsArray())
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = TEXT("NiagaraSystem exact /emitters requires each array entry to be an object.");
				return false;
			}

			FUnrealAssistantNiagaraEmitterHandleSpec Emitter;
			if (!TryBuildCanonicalEmitterHandleSpec(EntryValue->AsObject(), Emitter, OutReason))
			{
				return false;
			}

			if (SeenEmitterNames.Contains(Emitter.Name))
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem emitter '%s' is duplicated inside exact /emitters."), *Emitter.Name);
				return false;
			}

			SeenEmitterNames.Add(Emitter.Name);
			OutEmitters.Add(MoveTemp(Emitter));
		}

		return true;
	}

	bool AreEmitterSpecsEquivalent(
		const TArray<FUnrealAssistantNiagaraEmitterHandleSpec>& LeftEmitters,
		const TArray<FUnrealAssistantNiagaraEmitterHandleSpec>& RightEmitters)
	{
		if (LeftEmitters.Num() != RightEmitters.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftEmitters.Num(); ++Index)
		{
			const FUnrealAssistantNiagaraEmitterHandleSpec& Left = LeftEmitters[Index];
			const FUnrealAssistantNiagaraEmitterHandleSpec& Right = RightEmitters[Index];
			if (!Left.Name.Equals(Right.Name, ESearchCase::CaseSensitive) ||
				Left.bEnabled != Right.bEnabled ||
				Left.Mode != Right.Mode ||
				!Left.SourceEmitter.Equals(Right.SourceEmitter, ESearchCase::CaseSensitive) ||
				!Left.InstanceObject.Equals(Right.InstanceObject, ESearchCase::CaseSensitive) ||
				!Left.Version.Equals(Right.Version, ESearchCase::CaseSensitive))
			{
				return false;
			}
		}

		return true;
	}

	bool AreAppliedEmitterSpecsCompatible(
		const TArray<FUnrealAssistantNiagaraEmitterHandleSpec>& ExpectedEmitters,
		const TArray<FUnrealAssistantNiagaraEmitterHandleSpec>& ActualEmitters)
	{
		if (ExpectedEmitters.Num() != ActualEmitters.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < ExpectedEmitters.Num(); ++Index)
		{
			const FUnrealAssistantNiagaraEmitterHandleSpec& Expected = ExpectedEmitters[Index];
			const FUnrealAssistantNiagaraEmitterHandleSpec& Actual = ActualEmitters[Index];
			if (!Expected.Name.Equals(Actual.Name, ESearchCase::CaseSensitive) ||
				Expected.bEnabled != Actual.bEnabled ||
				Expected.Mode != Actual.Mode ||
				!Expected.SourceEmitter.Equals(Actual.SourceEmitter, ESearchCase::CaseSensitive) ||
				!Expected.Version.Equals(Actual.Version, ESearchCase::CaseSensitive))
			{
				return false;
			}
		}

		return true;
	}

	void CollectCurrentEmitterHandles(
		UNiagaraSystem* NiagaraSystem,
		TArray<FUnrealAssistantCurrentNiagaraEmitterHandle>& OutEmitters)
	{
		OutEmitters.Reset();
		if (NiagaraSystem == nullptr)
		{
			return;
		}

		const TArray<FNiagaraEmitterHandle>& EmitterHandles = NiagaraSystem->GetEmitterHandles();
		OutEmitters.Reserve(EmitterHandles.Num());
		for (int32 Index = 0; Index < EmitterHandles.Num(); ++Index)
		{
			const FNiagaraEmitterHandle& EmitterHandle = EmitterHandles[Index];
			const FVersionedNiagaraEmitter Instance = EmitterHandle.GetInstance();

			FUnrealAssistantCurrentNiagaraEmitterHandle& Current = OutEmitters.AddDefaulted_GetRef();
			Current.Index = Index;
			Current.Id = EmitterHandle.GetId();
			Current.IdString = CanonicalizeGuidString(Current.Id);
			Current.Name = EmitterHandle.GetName().ToString();
			Current.InstanceObject = Instance.Emitter != nullptr ? Instance.Emitter->GetPathName() : FString();
			Current.Version = CanonicalizeGuidString(Instance.Version);
			Current.bEnabled = EmitterHandle.GetIsEnabled();
			Current.Mode = EmitterHandle.GetEmitterMode();

			if (const FVersionedNiagaraEmitterData* EmitterData = EmitterHandle.GetEmitterData())
			{
#if WITH_EDITORONLY_DATA
				Current.SourceEmitter = EmitterData->GetParent().Emitter != nullptr ? EmitterData->GetParent().Emitter->GetPathName() : FString();
#endif
			}
		}
	}

	FUnrealAssistantNiagaraEmitterHandleSpec MakeEmitterSpecFromCurrent(const FUnrealAssistantCurrentNiagaraEmitterHandle& CurrentEmitter)
	{
		FUnrealAssistantNiagaraEmitterHandleSpec Result;
		Result.Name = CurrentEmitter.Name;
		Result.Id = CurrentEmitter.IdString;
		Result.SourceEmitter = CurrentEmitter.SourceEmitter;
		Result.InstanceObject = CurrentEmitter.InstanceObject;
		Result.Version = CurrentEmitter.Version;
		Result.bEnabled = CurrentEmitter.bEnabled;
		Result.Mode = CurrentEmitter.Mode;
		return Result;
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
			const double Number = Value->AsNumber();
			if (FMath::IsNearlyEqual(Number, 0.0))
			{
				OutBool = false;
				return true;
			}

			if (FMath::IsNearlyEqual(Number, 1.0))
			{
				OutBool = true;
				return true;
			}
		}

		return false;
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

	TSharedPtr<FJsonObject> MakeVectorJsonObject(const FVector& Vector)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("x"), Vector.X);
		Result->SetNumberField(TEXT("y"), Vector.Y);
		Result->SetNumberField(TEXT("z"), Vector.Z);
		return Result;
	}

	TSharedPtr<FJsonObject> MakeBoxJsonObject(const FBox& Box)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetObjectField(TEXT("min"), MakeVectorJsonObject(Box.Min));
		Result->SetObjectField(TEXT("max"), MakeVectorJsonObject(Box.Max));
		return Result;
	}

	bool TryGetTargetObject(
		const TSharedPtr<FJsonObject>& RootObject,
		const FNiagaraSystemRouteSpec& Spec,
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

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FNiagaraSystemRouteSpec& Spec)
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

	int32 CalculateWarmupTickCount(const float WarmupTime, const float WarmupTickDelta)
	{
		if (FMath::IsNearlyZero(WarmupTickDelta) || WarmupTickDelta < 0.0f)
		{
			return 0;
		}

		return FMath::FloorToInt(WarmupTime / WarmupTickDelta);
	}

	bool IsValidBox(const FBox& Box)
	{
		return Box.Min.X <= Box.Max.X &&
			Box.Min.Y <= Box.Max.Y &&
			Box.Min.Z <= Box.Max.Z;
	}

	bool TryCanonicalizeValue(
		const FNiagaraSystemRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		OutReason.Reset();

		switch (Spec.FieldKind)
		{
		case ENiagaraSystemFieldKind::Determinism:
		case ENiagaraSystemFieldKind::HasFixedTickDelta:
		case ENiagaraSystemFieldKind::FixedBoundsEnabled:
			{
				bool bBoolValue = false;
				if (!TryReadBool(InputValue, bBoolValue))
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects a boolean value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueBoolean>(bBoolValue);
				return true;
			}

		case ENiagaraSystemFieldKind::RandomSeed:
			{
				int32 IntegerValue = 0;
				if (!TryReadInteger(InputValue, IntegerValue))
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects an integer value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueNumber>(IntegerValue);
				return true;
			}

		default:
			{
				double NumberValue = 0.0;
				if (!TryReadNumber(InputValue, NumberValue))
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects a finite numeric value."), Spec.Path);
					return false;
				}

				if ((Spec.FieldKind == ENiagaraSystemFieldKind::WarmupTime ||
					Spec.FieldKind == ENiagaraSystemFieldKind::WarmupTickDelta ||
					Spec.FieldKind == ENiagaraSystemFieldKind::FixedTickDeltaTime) &&
					NumberValue < 0.0)
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem route '%s' expects a non-negative numeric value."), Spec.Path);
					return false;
				}

				OutValue = MakeShared<FJsonValueNumber>(NumberValue);
				return true;
			}
		}
	}

	bool TryInitializeDesiredState(UNiagaraSystem* NiagaraSystem, FDesiredNiagaraSystemState& OutState, FString& OutReason)
	{
		if (NiagaraSystem == nullptr)
		{
			OutReason = TEXT("NiagaraSystem is null.");
			return false;
		}

		OutState.bDeterminism = NiagaraSystem->NeedsDeterminism();
		OutState.RandomSeed = NiagaraSystem->GetRandomSeed();
		OutState.WarmupTime = NiagaraSystem->GetWarmupTime();
		OutState.WarmupTickDelta = NiagaraSystem->GetWarmupTickDelta();
		OutState.bFixedTickDelta = NiagaraSystem->HasFixedTickDelta();
		OutState.FixedTickDeltaTime = NiagaraSystem->GetFixedTickDeltaTime();
		OutState.bFixedBounds = NiagaraSystem->bFixedBounds;
		OutState.FixedBounds = NiagaraSystem->GetFixedBounds();
		return true;
	}

	bool ValidateDesiredState(const FDesiredNiagaraSystemState& State, FString& OutReason)
	{
		if (State.WarmupTime < 0.0f)
		{
			OutReason = TEXT("NiagaraSystem warmup_time cannot be negative.");
			return false;
		}

		if (State.WarmupTickDelta < 0.0f)
		{
			OutReason = TEXT("NiagaraSystem warmup_tick_delta cannot be negative.");
			return false;
		}

		if (State.bFixedTickDelta && State.FixedTickDeltaTime <= 0.0f)
		{
			OutReason = TEXT("NiagaraSystem fixed_tick_delta_time must be positive when fixed tick delta is enabled.");
			return false;
		}

		if (!IsValidBox(State.FixedBounds))
		{
			OutReason = TEXT("NiagaraSystem fixed_bounds box must keep min <= max on all axes.");
			return false;
		}

		return true;
	}

	bool TryApplyStepToDesiredState(
		const FUnrealAssistantNiagaraSystemPatchStep& Step,
		FDesiredNiagaraSystemState& InOutState,
		FString& OutReason)
	{
		if (Step.RouteSpec == nullptr || !Step.NewValue.IsValid())
		{
			OutReason = TEXT("NiagaraSystem patch step is invalid.");
			return false;
		}

		switch (Step.RouteSpec->FieldKind)
		{
		case ENiagaraSystemFieldKind::Determinism:
			if (!TryReadBool(Step.NewValue, InOutState.bDeterminism))
			{
				OutReason = TEXT("NiagaraSystem determinism must be boolean.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::HasFixedTickDelta:
			if (!TryReadBool(Step.NewValue, InOutState.bFixedTickDelta))
			{
				OutReason = TEXT("NiagaraSystem has_fixed_tick_delta must be boolean.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::FixedBoundsEnabled:
			if (!TryReadBool(Step.NewValue, InOutState.bFixedBounds))
			{
				OutReason = TEXT("NiagaraSystem fixed_bounds.enabled must be boolean.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::RandomSeed:
			if (!TryReadInteger(Step.NewValue, InOutState.RandomSeed))
			{
				OutReason = TEXT("NiagaraSystem random_seed must be an integer.");
				return false;
			}
			return true;

		case ENiagaraSystemFieldKind::WarmupTime:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem warmup_time must be numeric.");
					return false;
				}

				InOutState.WarmupTime = static_cast<float>(Number);
				return true;
			}

		case ENiagaraSystemFieldKind::WarmupTickDelta:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem warmup_tick_delta must be numeric.");
					return false;
				}

				InOutState.WarmupTickDelta = static_cast<float>(Number);
				return true;
			}

		case ENiagaraSystemFieldKind::FixedTickDeltaTime:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem fixed_tick_delta_time must be numeric.");
					return false;
				}

				InOutState.FixedTickDeltaTime = static_cast<float>(Number);
				return true;
			}

		case ENiagaraSystemFieldKind::FixedBoundsMinX:
		case ENiagaraSystemFieldKind::FixedBoundsMinY:
		case ENiagaraSystemFieldKind::FixedBoundsMinZ:
		case ENiagaraSystemFieldKind::FixedBoundsMaxX:
		case ENiagaraSystemFieldKind::FixedBoundsMaxY:
		case ENiagaraSystemFieldKind::FixedBoundsMaxZ:
			{
				double Number = 0.0;
				if (!TryReadNumber(Step.NewValue, Number))
				{
					OutReason = TEXT("NiagaraSystem fixed_bounds vector components must be numeric.");
					return false;
				}

				const float Value = static_cast<float>(Number);
				if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMinX)
				{
					InOutState.FixedBounds.Min.X = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMinY)
				{
					InOutState.FixedBounds.Min.Y = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMinZ)
				{
					InOutState.FixedBounds.Min.Z = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMaxX)
				{
					InOutState.FixedBounds.Max.X = Value;
				}
				else if (Step.RouteSpec->FieldKind == ENiagaraSystemFieldKind::FixedBoundsMaxY)
				{
					InOutState.FixedBounds.Max.Y = Value;
				}
				else
				{
					InOutState.FixedBounds.Max.Z = Value;
				}

				return true;
			}
		}

		OutReason = TEXT("The requested NiagaraSystem route is not supported.");
		return false;
	}

	bool TryBuildDesiredState(
		UNiagaraSystem* NiagaraSystem,
		const TArray<FUnrealAssistantNiagaraSystemPatchStep>& Steps,
		FDesiredNiagaraSystemState& OutState,
		FString& OutReason)
	{
		if (!TryInitializeDesiredState(NiagaraSystem, OutState, OutReason))
		{
			return false;
		}

		for (const FUnrealAssistantNiagaraSystemPatchStep& Step : Steps)
		{
			if (!TryApplyStepToDesiredState(Step, OutState, OutReason))
			{
				if (OutReason.IsEmpty())
				{
					OutReason = FString::Printf(TEXT("Failed to apply NiagaraSystem route '%s' to preview state."), Step.RouteSpec != nullptr ? Step.RouteSpec->Path : TEXT("<unknown>"));
				}
				return false;
			}
		}

		return ValidateDesiredState(OutState, OutReason);
	}

	bool ApplyDesiredStateToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FDesiredNiagaraSystemState& DesiredState,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("NiagaraSystem preview snapshot is invalid.");
			return false;
		}

		const int32 WarmupTickCount = CalculateWarmupTickCount(DesiredState.WarmupTime, DesiredState.WarmupTickDelta);

		TSharedPtr<FJsonObject> DefaultsObject;
		TSharedPtr<FJsonObject> FixedBoundsObject;
		if (!TryGetTargetObject(Snapshot, NiagaraSystemRouteSpecs[0], DefaultsObject) ||
			!TryGetTargetObject(Snapshot, NiagaraSystemRouteSpecs[6], FixedBoundsObject))
		{
			OutReason = TEXT("NiagaraSystem preview snapshot is missing defaults or fixed_bounds blocks.");
			return false;
		}

		DefaultsObject->SetBoolField(TEXT("determinism"), DesiredState.bDeterminism);
		DefaultsObject->SetNumberField(TEXT("random_seed"), DesiredState.RandomSeed);
		DefaultsObject->SetNumberField(TEXT("warmup_time"), DesiredState.WarmupTime);
		DefaultsObject->SetNumberField(TEXT("warmup_tick_count"), WarmupTickCount);
		DefaultsObject->SetNumberField(TEXT("warmup_tick_delta"), DesiredState.WarmupTickDelta);
		DefaultsObject->SetBoolField(TEXT("has_fixed_tick_delta"), DesiredState.bFixedTickDelta);
		DefaultsObject->SetNumberField(TEXT("fixed_tick_delta_time"), DesiredState.FixedTickDeltaTime);
		DefaultsObject->SetBoolField(TEXT("fixed_bounds_enabled"), DesiredState.bFixedBounds);

		FixedBoundsObject->SetBoolField(TEXT("enabled"), DesiredState.bFixedBounds);
		FixedBoundsObject->SetObjectField(TEXT("box"), MakeBoxJsonObject(DesiredState.FixedBounds));
		return true;
	}

	void AddDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FNiagaraSystemRouteSpec& Spec,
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
		for (const FNiagaraSystemRouteSpec& Spec : NiagaraSystemRouteSpecs)
		{
			AddDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, Spec, OutChanges);
		}
	}

	bool DoWritableRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot)
	{
		for (const FNiagaraSystemRouteSpec& Spec : NiagaraSystemRouteSpecs)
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

	bool TryBuildCurrentUserParameterMaps(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		TMap<FString, FUnrealAssistantNiagaraUserParameterSpec>& OutCurrentSpecsByName,
		TMap<FString, TSharedPtr<FJsonValue>>& OutCurrentJsonByName,
		FString& OutReason)
	{
		OutCurrentSpecsByName.Reset();
		OutCurrentJsonByName.Reset();
		OutReason.Reset();

		const FNiagaraSystemStructureRouteSpec* UserParametersSpec = FindStructureRouteSpec(ENiagaraSystemStructureKind::UserParameters);
		if (UserParametersSpec == nullptr)
		{
			OutReason = TEXT("NiagaraSystem /user_parameters route metadata is missing.");
			return false;
		}

		const TSharedPtr<FJsonValue> CurrentValue = GetCurrentStructureValue(BeforeSnapshot, *UserParametersSpec);
		if (!CurrentValue.IsValid() || CurrentValue->Type == EJson::Null)
		{
			return true;
		}

		TArray<FUnrealAssistantNiagaraUserParameterSpec> CurrentParameters;
		if (!TryParseUserParametersValue(CurrentValue, CurrentParameters, OutReason))
		{
			return false;
		}

		for (const FUnrealAssistantNiagaraUserParameterSpec& CurrentParameter : CurrentParameters)
		{
			OutCurrentSpecsByName.Add(CurrentParameter.Name, CurrentParameter);
		}

		for (const TSharedPtr<FJsonValue>& EntryValue : CurrentValue->AsArray())
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = TEXT("NiagaraSystem current /user_parameters export is malformed.");
				return false;
			}

			FString Name;
			if (!TryGetStringField(EntryValue->AsObject(), TEXT("name"), Name) || Name.IsEmpty())
			{
				OutReason = TEXT("NiagaraSystem current /user_parameters export is missing a parameter name.");
				return false;
			}

			OutCurrentJsonByName.Add(Name, UnrealAssistant::Patching::CloneJsonValue(EntryValue));
		}

		return true;
	}

	const FUnrealAssistantNiagaraEmitterHandleSpec* FindMatchingCurrentEmitterSpec(
		const FUnrealAssistantNiagaraEmitterHandleSpec& DesiredEmitter,
		const TArray<FUnrealAssistantNiagaraEmitterHandleSpec>& CurrentEmitters)
	{
		const FUnrealAssistantNiagaraEmitterHandleSpec* MatchById = nullptr;
		const FUnrealAssistantNiagaraEmitterHandleSpec* MatchByInstanceObject = nullptr;
		const FUnrealAssistantNiagaraEmitterHandleSpec* MatchByName = nullptr;

		for (const FUnrealAssistantNiagaraEmitterHandleSpec& CurrentEmitter : CurrentEmitters)
		{
			if (!DesiredEmitter.Id.IsEmpty() &&
				DesiredEmitter.Id.Equals(CurrentEmitter.Id, ESearchCase::CaseSensitive))
			{
				MatchById = &CurrentEmitter;
			}

			if (!DesiredEmitter.InstanceObject.IsEmpty() &&
				DesiredEmitter.InstanceObject.Equals(CurrentEmitter.InstanceObject, ESearchCase::CaseSensitive))
			{
				MatchByInstanceObject = &CurrentEmitter;
			}

			if (DesiredEmitter.Name.Equals(CurrentEmitter.Name, ESearchCase::CaseSensitive))
			{
				MatchByName = &CurrentEmitter;
			}
		}

		const FUnrealAssistantNiagaraEmitterHandleSpec* Match = MatchById != nullptr ? MatchById : (MatchByInstanceObject != nullptr ? MatchByInstanceObject : MatchByName);
		if (Match == nullptr)
		{
			return nullptr;
		}

		if ((!DesiredEmitter.SourceEmitter.IsEmpty() && !DesiredEmitter.SourceEmitter.Equals(Match->SourceEmitter, ESearchCase::CaseSensitive)) ||
			(!DesiredEmitter.Version.IsEmpty() && !DesiredEmitter.Version.Equals(Match->Version, ESearchCase::CaseSensitive)))
		{
			return nullptr;
		}

		return Match;
	}

	bool AreStructureValuesEquivalent(
		const TSharedPtr<FJsonValue>& LeftValue,
		const TSharedPtr<FJsonValue>& RightValue,
		const FNiagaraSystemStructureRouteSpec& Spec,
		FString& OutReason)
	{
		OutReason.Reset();

		if (Spec.Kind == ENiagaraSystemStructureKind::UserParameters)
		{
			return UnrealAssistant::Patching::AreJsonValuesEqual(LeftValue, RightValue);
		}

		if (Spec.Kind == ENiagaraSystemStructureKind::Emitters)
		{
			TArray<FUnrealAssistantNiagaraEmitterHandleSpec> LeftEmitters;
			if (!TryParseEmittersValue(LeftValue, LeftEmitters, OutReason))
			{
				return false;
			}

			TArray<FUnrealAssistantNiagaraEmitterHandleSpec> RightEmitters;
			if (!TryParseEmittersValue(RightValue, RightEmitters, OutReason))
			{
				return false;
			}

			return AreEmitterSpecsEquivalent(LeftEmitters, RightEmitters);
		}

		return UnrealAssistant::Patching::AreJsonValuesEqual(LeftValue, RightValue);
	}

	void ApplyStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FUnrealAssistantNiagaraSystemStructureStep>& Steps)
	{
		if (!Snapshot.IsValid())
		{
			return;
		}

		for (const FUnrealAssistantNiagaraSystemStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			Snapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}
	}

	void AddStructureDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FNiagaraSystemStructureRouteSpec& Spec,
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

	void BuildStructureDiffFromSnapshots(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterPreviewSnapshot,
		const TArray<FUnrealAssistantNiagaraSystemStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantNiagaraSystemStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			AddStructureDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, *Step.RouteSpec, OutChanges);
		}
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot,
		const TArray<FUnrealAssistantNiagaraSystemStructureStep>& Steps)
	{
		for (const FUnrealAssistantNiagaraSystemStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind == ENiagaraSystemStructureKind::Emitters)
			{
				FString ParseReason;
				TArray<FUnrealAssistantNiagaraEmitterHandleSpec> ExpectedEmitters;
				if (!TryParseEmittersValue(GetCurrentStructureValue(ExpectedSnapshot, *Step.RouteSpec), ExpectedEmitters, ParseReason))
				{
					return false;
				}

				TArray<FUnrealAssistantNiagaraEmitterHandleSpec> ActualEmitters;
				if (!TryParseEmittersValue(GetCurrentStructureValue(ActualSnapshot, *Step.RouteSpec), ActualEmitters, ParseReason))
				{
					return false;
				}

				if (!AreAppliedEmitterSpecsCompatible(ExpectedEmitters, ActualEmitters))
				{
					return false;
				}

				continue;
			}

			FString CompareReason;
			if (!AreStructureValuesEquivalent(
				GetCurrentStructureValue(ExpectedSnapshot, *Step.RouteSpec),
				GetCurrentStructureValue(ActualSnapshot, *Step.RouteSpec),
				*Step.RouteSpec,
				CompareReason))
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
		TArray<FUnrealAssistantNiagaraSystemStructureStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TMap<FString, FUnrealAssistantNiagaraUserParameterSpec> CurrentSpecsByName;
		TMap<FString, TSharedPtr<FJsonValue>> CurrentJsonByName;
		FString CurrentReason;
		if (!TryBuildCurrentUserParameterMaps(BeforeSnapshot, CurrentSpecsByName, CurrentJsonByName, CurrentReason))
		{
			OutErrors.Add(MakePatchError(
				TEXT("INTERNAL_ERROR"),
				CurrentReason,
				AssetData.PackageName.ToString(),
				TEXT("/user_parameters"),
				NiagaraSystemStructurePatchHint));
			return false;
		}

		TArray<FUnrealAssistantNiagaraEmitterHandleSpec> CurrentEmitters;
		bool bCurrentEmittersLoaded = false;

		TSet<FString> SeenPaths;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("NiagaraSystem structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					NiagaraSystemStructurePatchHint));
				return false;
			}

			const FNiagaraSystemStructureRouteSpec* RouteSpec = FindStructureRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("NiagaraSystem Layer 2 exact structure requests only accept /emitters or /user_parameters. '%s' is not a structure route."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					NiagaraSystemStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("DUPLICATE_PATCH_PATH"),
					FString::Printf(TEXT("NiagaraSystem structure route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					NiagaraSystemStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			FUnrealAssistantNiagaraSystemStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (RouteSpec->Kind == ENiagaraSystemStructureKind::UserParameters)
			{
				if (!TryParseUserParametersValue(Operation.Value, Step.UserParameters, ParseReason))
				{
					OutErrors.Add(MakePatchError(
						TEXT("INVALID_PATCH_VALUE"),
						ParseReason,
						AssetData.PackageName.ToString(),
						Operation.Path,
						NiagaraSystemStructurePatchHint));
					return false;
				}

				TSet<FString> DesiredNames;
				int32 AddedParameterCount = 0;
				int32 RemovedParameterCount = 0;
				for (const FUnrealAssistantNiagaraUserParameterSpec& DesiredParameter : Step.UserParameters)
				{
					DesiredNames.Add(DesiredParameter.Name);

					const FUnrealAssistantNiagaraUserParameterSpec* CurrentSpec = CurrentSpecsByName.Find(DesiredParameter.Name);
					if (CurrentSpec == nullptr)
					{
						if (!DesiredParameter.bWriteSupported)
						{
							OutErrors.Add(MakePatchError(
								TEXT("INVALID_PATCH_VALUE"),
								FString::Printf(
									TEXT("NiagaraSystem exact /user_parameters cannot add unsupported parameter type '%s' for '%s'."),
									*DesiredParameter.TypeDisplayName,
									*DesiredParameter.Name),
								AssetData.PackageName.ToString(),
								Operation.Path,
								NiagaraSystemStructurePatchHint));
							return false;
						}

						++AddedParameterCount;
						continue;
					}

					if (!CurrentSpec->TypeName.Equals(DesiredParameter.TypeName, ESearchCase::CaseSensitive))
					{
						OutErrors.Add(MakePatchError(
							TEXT("INVALID_PATCH_VALUE"),
							FString::Printf(
								TEXT("NiagaraSystem exact /user_parameters does not support changing parameter '%s' from type '%s' to '%s'. Remove the old parameter and add a new one explicitly."),
								*DesiredParameter.Name,
								*CurrentSpec->TypeDisplayName,
								*DesiredParameter.TypeDisplayName),
							AssetData.PackageName.ToString(),
							Operation.Path,
							NiagaraSystemStructurePatchHint));
						return false;
					}

					if (!DesiredParameter.bWriteSupported)
					{
						const TSharedPtr<FJsonValue>* CurrentJsonValue = CurrentJsonByName.Find(DesiredParameter.Name);
						const TSharedPtr<FJsonValue> DesiredJsonValue = MakeUserParameterJsonValue(DesiredParameter);
						if (CurrentJsonValue == nullptr || !UnrealAssistant::Patching::AreJsonValuesEqual(*CurrentJsonValue, DesiredJsonValue))
						{
							OutErrors.Add(MakePatchError(
								TEXT("INVALID_PATCH_VALUE"),
								FString::Printf(
									TEXT("NiagaraSystem exact /user_parameters currently requires unsupported parameter '%s' to remain byte-for-byte identical in the payload or be removed."),
									*DesiredParameter.Name),
								AssetData.PackageName.ToString(),
								Operation.Path,
								NiagaraSystemStructurePatchHint));
							return false;
						}
					}
				}

				for (const TPair<FString, FUnrealAssistantNiagaraUserParameterSpec>& CurrentPair : CurrentSpecsByName)
				{
					if (!DesiredNames.Contains(CurrentPair.Key))
					{
						++RemovedParameterCount;
					}
				}

				if (AddedParameterCount > 0 && RemovedParameterCount > 0)
				{
					OutWarnings.Add(TEXT("NiagaraSystem exact /user_parameters request both adds and removes parameters. Rename-like edits are treated as remove+add and do not preserve existing graph references."));
				}

				Step.NewValue = MakeUserParametersJsonValue(Step.UserParameters);
			}
			else if (RouteSpec->Kind == ENiagaraSystemStructureKind::Emitters)
			{
				if (!bCurrentEmittersLoaded)
				{
					if (!TryParseEmittersValue(Step.OldValue, CurrentEmitters, ParseReason))
					{
						OutErrors.Add(MakePatchError(
							TEXT("INTERNAL_ERROR"),
							ParseReason,
							AssetData.PackageName.ToString(),
							TEXT("/emitters"),
							NiagaraSystemStructurePatchHint));
						return false;
					}

					bCurrentEmittersLoaded = true;
				}

				if (!TryParseEmittersValue(Operation.Value, Step.Emitters, ParseReason))
				{
					OutErrors.Add(MakePatchError(
						TEXT("INVALID_PATCH_VALUE"),
						ParseReason,
						AssetData.PackageName.ToString(),
						Operation.Path,
						NiagaraSystemStructurePatchHint));
					return false;
				}

				int32 AddedEmitterCount = 0;
				TSet<const FUnrealAssistantNiagaraEmitterHandleSpec*> MatchedCurrentEmitters;
				for (const FUnrealAssistantNiagaraEmitterHandleSpec& DesiredEmitter : Step.Emitters)
				{
					const FUnrealAssistantNiagaraEmitterHandleSpec* CurrentEmitter = FindMatchingCurrentEmitterSpec(DesiredEmitter, CurrentEmitters);
					if (CurrentEmitter != nullptr)
					{
						MatchedCurrentEmitters.Add(CurrentEmitter);
						continue;
					}

					if (DesiredEmitter.SourceEmitter.IsEmpty() && DesiredEmitter.InstanceObject.IsEmpty())
					{
						OutErrors.Add(MakePatchError(
							TEXT("INVALID_PATCH_VALUE"),
							FString::Printf(
								TEXT("NiagaraSystem exact /emitters needs 'source_emitter' or 'instance_object' when emitter '%s' does not match an existing handle."),
								*DesiredEmitter.Name),
							AssetData.PackageName.ToString(),
							Operation.Path,
							NiagaraSystemStructurePatchHint));
						return false;
					}

					++AddedEmitterCount;
				}

				const int32 RemovedEmitterCount = CurrentEmitters.Num() - MatchedCurrentEmitters.Num();
				if (AddedEmitterCount > 0 && RemovedEmitterCount > 0)
				{
					OutWarnings.Add(TEXT("NiagaraSystem exact /emitters request both adds and removes emitters. Replacement-like edits may generate new handle ids and unique instance names."));
				}

				Step.NewValue = MakeEmittersJsonValue(Step.Emitters);
			}
			else
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("NiagaraSystem structure route '%s' is not supported."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					NiagaraSystemStructurePatchHint));
				return false;
			}

			FString CompareReason;
			if (AreStructureValuesEquivalent(Step.OldValue, Step.NewValue, *RouteSpec, CompareReason))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current NiagaraSystem structure block and was skipped."), RouteSpec->Path));
				continue;
			}

			if (!CompareReason.IsEmpty())
			{
				OutErrors.Add(MakePatchError(
					TEXT("INTERNAL_ERROR"),
					CompareReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					NiagaraSystemStructurePatchHint));
				return false;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantNiagaraSystemPatchStep>& OutSteps,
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
					FString::Printf(TEXT("NiagaraSystem route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FNiagaraSystemRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("NiagaraSystem route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active NiagaraSystem Layer 1 routes under /defaults or /fixed_bounds.")));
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
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current NiagaraSystem value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantNiagaraSystemPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryBuildAllocatedUserParameterVariable(
		const FUnrealAssistantNiagaraUserParameterSpec& ParameterSpec,
		FNiagaraVariable& OutVariable,
		FString& OutReason)
	{
		OutReason.Reset();

		OutVariable = FNiagaraVariable(ParameterSpec.Type, FName(*ParameterSpec.Name));
		FNiagaraUserRedirectionParameterStore::MakeUserVariable(OutVariable);
		OutVariable.AllocateData();

		if (!ParameterSpec.bWriteSupported)
		{
			return true;
		}

		const TSharedPtr<INiagaraEditorTypeUtilities, ESPMode::ThreadSafe> TypeUtilities = FNiagaraEditorModule::Get().GetTypeUtilities(ParameterSpec.Type);
		if (!TypeUtilities.IsValid() || !TypeUtilities->CanHandlePinDefaults())
		{
			OutReason = FString::Printf(
				TEXT("NiagaraSystem user parameter '%s' is missing pin-default editor type utilities for type '%s'."),
				*ParameterSpec.Name,
				*ParameterSpec.TypeDisplayName);
			return false;
		}

		if (!TypeUtilities->SetValueFromPinDefaultString(ParameterSpec.Value, OutVariable))
		{
			OutReason = FString::Printf(
				TEXT("NiagaraSystem user parameter '%s' could not parse pin-default value '%s' for type '%s'."),
				*ParameterSpec.Name,
				*ParameterSpec.Value,
				*ParameterSpec.TypeDisplayName);
			return false;
		}

		return true;
	}

	void CollectCanonicalUserParameters(
		const FNiagaraUserRedirectionParameterStore& ParameterStore,
		TArray<FNiagaraVariable>& OutParameters)
	{
		OutParameters.Reset();
		ParameterStore.GetUserParameters(OutParameters);
		for (FNiagaraVariable& Parameter : OutParameters)
		{
			ParameterStore.RedirectUserVariable(Parameter);
		}

		Algo::Sort(OutParameters, [](const FNiagaraVariable& Left, const FNiagaraVariable& Right)
		{
			return Left.GetName().LexicalLess(Right.GetName());
		});
	}

	const FUnrealAssistantCurrentNiagaraEmitterHandle* FindMatchingCurrentEmitterHandle(
		const FUnrealAssistantNiagaraEmitterHandleSpec& DesiredEmitter,
		const TArray<FUnrealAssistantCurrentNiagaraEmitterHandle>& CurrentEmitters)
	{
		const FUnrealAssistantCurrentNiagaraEmitterHandle* MatchById = nullptr;
		const FUnrealAssistantCurrentNiagaraEmitterHandle* MatchByInstanceObject = nullptr;
		const FUnrealAssistantCurrentNiagaraEmitterHandle* MatchByName = nullptr;

		for (const FUnrealAssistantCurrentNiagaraEmitterHandle& CurrentEmitter : CurrentEmitters)
		{
			if (!DesiredEmitter.Id.IsEmpty() &&
				DesiredEmitter.Id.Equals(CurrentEmitter.IdString, ESearchCase::CaseSensitive))
			{
				MatchById = &CurrentEmitter;
			}

			if (!DesiredEmitter.InstanceObject.IsEmpty() &&
				DesiredEmitter.InstanceObject.Equals(CurrentEmitter.InstanceObject, ESearchCase::CaseSensitive))
			{
				MatchByInstanceObject = &CurrentEmitter;
			}

			if (DesiredEmitter.Name.Equals(CurrentEmitter.Name, ESearchCase::CaseSensitive))
			{
				MatchByName = &CurrentEmitter;
			}
		}

		const FUnrealAssistantCurrentNiagaraEmitterHandle* Match = MatchById != nullptr ? MatchById : (MatchByInstanceObject != nullptr ? MatchByInstanceObject : MatchByName);
		if (Match == nullptr)
		{
			return nullptr;
		}

		if ((!DesiredEmitter.SourceEmitter.IsEmpty() && !DesiredEmitter.SourceEmitter.Equals(Match->SourceEmitter, ESearchCase::CaseSensitive)) ||
			(!DesiredEmitter.Version.IsEmpty() && !DesiredEmitter.Version.Equals(Match->Version, ESearchCase::CaseSensitive)))
		{
			return nullptr;
		}

		return Match;
	}

	FNiagaraEmitterHandle* FindLiveEmitterHandleById(UNiagaraSystem* NiagaraSystem, const FGuid& HandleId)
	{
		if (NiagaraSystem == nullptr || !HandleId.IsValid())
		{
			return nullptr;
		}

		for (FNiagaraEmitterHandle& EmitterHandle : NiagaraSystem->GetEmitterHandles())
		{
			if (EmitterHandle.GetId() == HandleId)
			{
				return &EmitterHandle;
			}
		}

		return nullptr;
	}

	FString MakeUniqueTemporaryEmitterName(const TSet<FString>& ReservedNames, int32& InOutCounter)
	{
		for (;;)
		{
			const FString Candidate = FString::Printf(TEXT("__UA_TempEmitter_%d"), ++InOutCounter);
			if (!ReservedNames.Contains(Candidate))
			{
				return Candidate;
			}
		}
	}

	bool TryResolveEmitterCreationSource(
		const FUnrealAssistantNiagaraEmitterHandleSpec& DesiredEmitter,
		const TArray<FUnrealAssistantCurrentNiagaraEmitterHandle>& CurrentEmitters,
		const FUnrealAssistantCurrentNiagaraEmitterHandle*& OutDuplicateSource,
		UNiagaraEmitter*& OutSourceEmitter,
		FGuid& OutVersionGuid,
		FString& OutReason)
	{
		OutDuplicateSource = nullptr;
		OutSourceEmitter = nullptr;
		OutVersionGuid.Invalidate();
		OutReason.Reset();

		if (!DesiredEmitter.InstanceObject.IsEmpty())
		{
			for (const FUnrealAssistantCurrentNiagaraEmitterHandle& CurrentEmitter : CurrentEmitters)
			{
				if (DesiredEmitter.InstanceObject.Equals(CurrentEmitter.InstanceObject, ESearchCase::CaseSensitive))
				{
					OutDuplicateSource = &CurrentEmitter;
					break;
				}
			}

			if (OutDuplicateSource == nullptr)
			{
				OutSourceEmitter = LoadObject<UNiagaraEmitter>(nullptr, *DesiredEmitter.InstanceObject);
				if (OutSourceEmitter == nullptr)
				{
					OutReason = FString::Printf(
						TEXT("NiagaraSystem exact /emitters could not load instance_object '%s' for emitter '%s'."),
						*DesiredEmitter.InstanceObject,
						*DesiredEmitter.Name);
					return false;
				}
			}
		}

		if (OutDuplicateSource == nullptr && OutSourceEmitter == nullptr && !DesiredEmitter.SourceEmitter.IsEmpty())
		{
			OutSourceEmitter = LoadObject<UNiagaraEmitter>(nullptr, *DesiredEmitter.SourceEmitter);
			if (OutSourceEmitter == nullptr)
			{
				OutReason = FString::Printf(
					TEXT("NiagaraSystem exact /emitters could not load source_emitter '%s' for emitter '%s'."),
					*DesiredEmitter.SourceEmitter,
					*DesiredEmitter.Name);
				return false;
			}
		}

		if (OutDuplicateSource == nullptr && OutSourceEmitter == nullptr)
		{
			OutReason = FString::Printf(
				TEXT("NiagaraSystem exact /emitters needs a resolvable 'instance_object' or 'source_emitter' for emitter '%s'."),
				*DesiredEmitter.Name);
			return false;
		}

		if (!DesiredEmitter.Version.IsEmpty())
		{
			if (!TryParseGuidString(DesiredEmitter.Version, OutVersionGuid))
			{
				OutReason = FString::Printf(
					TEXT("NiagaraSystem exact /emitters received an invalid version guid '%s' for emitter '%s'."),
					*DesiredEmitter.Version,
					*DesiredEmitter.Name);
				return false;
			}
		}
		else if (OutDuplicateSource != nullptr)
		{
			if (!TryParseGuidString(OutDuplicateSource->Version, OutVersionGuid))
			{
				OutReason = FString::Printf(
					TEXT("NiagaraSystem current emitter '%s' is missing a valid source version for duplication."),
					*OutDuplicateSource->Name);
				return false;
			}
		}
		else if (OutSourceEmitter != nullptr)
		{
			OutVersionGuid = OutSourceEmitter->GetExposedVersion().VersionGuid;
		}

		if (!OutVersionGuid.IsValid())
		{
			OutReason = FString::Printf(TEXT("NiagaraSystem emitter '%s' requires a valid source version."), *DesiredEmitter.Name);
			return false;
		}

		return true;
	}

	bool TryApplyUserParametersStructureStep(
		UNiagaraSystem* NiagaraSystem,
		const FUnrealAssistantNiagaraSystemStructureStep& Step,
		FString& OutReason)
	{
		if (NiagaraSystem == nullptr)
		{
			OutReason = TEXT("NiagaraSystem is null.");
			return false;
		}

		FNiagaraUserRedirectionParameterStore& ParameterStore = NiagaraSystem->GetExposedParameters();

		TMap<FString, FNiagaraVariable> DesiredWritableParameters;
		for (const FUnrealAssistantNiagaraUserParameterSpec& DesiredParameter : Step.UserParameters)
		{
			if (!DesiredParameter.bWriteSupported)
			{
				continue;
			}

			FNiagaraVariable DesiredVariableWithValue;
			if (!TryBuildAllocatedUserParameterVariable(DesiredParameter, DesiredVariableWithValue, OutReason))
			{
				return false;
			}

			DesiredWritableParameters.Add(DesiredParameter.Name, MoveTemp(DesiredVariableWithValue));
		}

		TArray<FNiagaraVariable> CurrentUserParameters;
		CollectCanonicalUserParameters(ParameterStore, CurrentUserParameters);

		TMap<FString, FNiagaraVariable> CurrentParametersByName;
		TSet<FString> DesiredParameterNames;
		for (const FNiagaraVariable& CurrentParameter : CurrentUserParameters)
		{
			CurrentParametersByName.Add(CurrentParameter.GetName().ToString(), CurrentParameter);
		}

		for (const FUnrealAssistantNiagaraUserParameterSpec& DesiredParameter : Step.UserParameters)
		{
			DesiredParameterNames.Add(DesiredParameter.Name);
		}

		for (const FNiagaraVariable& CurrentParameter : CurrentUserParameters)
		{
			if (!DesiredParameterNames.Contains(CurrentParameter.GetName().ToString()))
			{
				NiagaraSystem->HandleVariableRemoved(CurrentParameter, false);
			}
		}

		for (const FUnrealAssistantNiagaraUserParameterSpec& DesiredParameter : Step.UserParameters)
		{
			FNiagaraVariable DesiredVariable(DesiredParameter.Type, FName(*DesiredParameter.Name));
			FNiagaraUserRedirectionParameterStore::MakeUserVariable(DesiredVariable);

			if (!CurrentParametersByName.Contains(DesiredParameter.Name) && !ParameterStore.AddParameter(DesiredVariable))
			{
				OutReason = FString::Printf(
					TEXT("NiagaraSystem failed to add user parameter '%s' of type '%s'."),
					*DesiredParameter.Name,
					*DesiredParameter.TypeDisplayName);
				return false;
			}

			if (!DesiredParameter.bWriteSupported)
			{
				continue;
			}

			const FNiagaraVariable* DesiredVariableWithValue = DesiredWritableParameters.Find(DesiredParameter.Name);
			if (DesiredVariableWithValue == nullptr || !DesiredVariableWithValue->IsDataAllocated())
			{
				OutReason = FString::Printf(
					TEXT("NiagaraSystem user parameter '%s' could not allocate writable value data."),
					*DesiredParameter.Name);
				return false;
			}

			if (!ParameterStore.SetParameterData(DesiredVariableWithValue->GetData(), *DesiredVariableWithValue, true))
			{
				OutReason = FString::Printf(
					TEXT("NiagaraSystem failed to set user parameter '%s' value."),
					*DesiredParameter.Name);
				return false;
			}
		}

		return true;
	}

	bool TryApplyEmittersStructureStep(
		UNiagaraSystem* NiagaraSystem,
		const FUnrealAssistantNiagaraSystemStructureStep& Step,
		FString& OutReason)
	{
		if (NiagaraSystem == nullptr)
		{
			OutReason = TEXT("NiagaraSystem is null.");
			return false;
		}

		TArray<FUnrealAssistantCurrentNiagaraEmitterHandle> OriginalEmitters;
		CollectCurrentEmitterHandles(NiagaraSystem, OriginalEmitters);

		TMap<int32, FGuid> PreservedEmitterIdsByDesiredIndex;
		TMap<FGuid, FString> PreservedFinalNames;
		TSet<FGuid> ClaimedOriginalEmitterIds;
		TSet<FString> DesiredNames;
		for (const FUnrealAssistantNiagaraEmitterHandleSpec& DesiredEmitter : Step.Emitters)
		{
			DesiredNames.Add(DesiredEmitter.Name);
		}

		for (int32 DesiredIndex = 0; DesiredIndex < Step.Emitters.Num(); ++DesiredIndex)
		{
			const FUnrealAssistantNiagaraEmitterHandleSpec& DesiredEmitter = Step.Emitters[DesiredIndex];
			const FUnrealAssistantCurrentNiagaraEmitterHandle* Match = FindMatchingCurrentEmitterHandle(DesiredEmitter, OriginalEmitters);
			if (Match != nullptr && !ClaimedOriginalEmitterIds.Contains(Match->Id))
			{
				ClaimedOriginalEmitterIds.Add(Match->Id);
				PreservedEmitterIdsByDesiredIndex.Add(DesiredIndex, Match->Id);
				PreservedFinalNames.Add(Match->Id, DesiredEmitter.Name);
			}
		}

		TSet<FString> ReservedNames;
		for (const FUnrealAssistantCurrentNiagaraEmitterHandle& CurrentEmitter : OriginalEmitters)
		{
			ReservedNames.Add(CurrentEmitter.Name);
		}
		for (const FString& DesiredName : DesiredNames)
		{
			ReservedNames.Add(DesiredName);
		}

		int32 TempNameCounter = 0;
		for (const FUnrealAssistantCurrentNiagaraEmitterHandle& CurrentEmitter : OriginalEmitters)
		{
			const FString* PreservedName = PreservedFinalNames.Find(CurrentEmitter.Id);
			const bool bWillBeRemoved = PreservedName == nullptr;
			const bool bNeedsTemporaryRename =
				(PreservedName != nullptr && !CurrentEmitter.Name.Equals(*PreservedName, ESearchCase::CaseSensitive)) ||
				(bWillBeRemoved && DesiredNames.Contains(CurrentEmitter.Name));

			if (!bNeedsTemporaryRename)
			{
				continue;
			}

			FNiagaraEmitterHandle* LiveHandle = FindLiveEmitterHandleById(NiagaraSystem, CurrentEmitter.Id);
			if (LiveHandle == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem could not resolve emitter '%s' for temporary rename."), *CurrentEmitter.Name);
				return false;
			}

			const FString TempName = MakeUniqueTemporaryEmitterName(ReservedNames, TempNameCounter);
			ReservedNames.Add(TempName);
			LiveHandle->SetName(FName(*TempName), *NiagaraSystem);
		}

		TArray<FGuid> DesiredOrderIds;
		DesiredOrderIds.Reserve(Step.Emitters.Num());

		for (int32 DesiredIndex = 0; DesiredIndex < Step.Emitters.Num(); ++DesiredIndex)
		{
			const FUnrealAssistantNiagaraEmitterHandleSpec& DesiredEmitter = Step.Emitters[DesiredIndex];
			if (const FGuid* PreservedId = PreservedEmitterIdsByDesiredIndex.Find(DesiredIndex))
			{
				FNiagaraEmitterHandle* LiveHandle = FindLiveEmitterHandleById(NiagaraSystem, *PreservedId);
				if (LiveHandle == nullptr)
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem could not resolve preserved emitter '%s'."), *DesiredEmitter.Name);
					return false;
				}

				LiveHandle->SetIsEnabled(DesiredEmitter.bEnabled, *NiagaraSystem, false);
				if (LiveHandle->GetEmitterMode() != DesiredEmitter.Mode)
				{
					LiveHandle->SetEmitterMode(*NiagaraSystem, DesiredEmitter.Mode);
				}

				DesiredOrderIds.Add(*PreservedId);
				continue;
			}

			const FUnrealAssistantCurrentNiagaraEmitterHandle* DuplicateSource = nullptr;
			UNiagaraEmitter* SourceEmitter = nullptr;
			FGuid VersionGuid;
			if (!TryResolveEmitterCreationSource(DesiredEmitter, OriginalEmitters, DuplicateSource, SourceEmitter, VersionGuid, OutReason))
			{
				return false;
			}

			FNiagaraEmitterHandle NewHandle;
			if (DuplicateSource != nullptr)
			{
				FNiagaraEmitterHandle* LiveSourceHandle = FindLiveEmitterHandleById(NiagaraSystem, DuplicateSource->Id);
				if (LiveSourceHandle == nullptr)
				{
					OutReason = FString::Printf(TEXT("NiagaraSystem could not resolve emitter source '%s' for duplication."), *DuplicateSource->Name);
					return false;
				}

				NewHandle = NiagaraSystem->DuplicateEmitterHandle(*LiveSourceHandle, FName(*DesiredEmitter.Name));
			}
			else
			{
				NewHandle = NiagaraSystem->AddEmitterHandle(*SourceEmitter, FName(*DesiredEmitter.Name), VersionGuid);
			}

			FNiagaraEmitterHandle* LiveNewHandle = FindLiveEmitterHandleById(NiagaraSystem, NewHandle.GetId());
			if (LiveNewHandle == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem failed to resolve newly added emitter '%s'."), *DesiredEmitter.Name);
				return false;
			}

			LiveNewHandle->SetIsEnabled(DesiredEmitter.bEnabled, *NiagaraSystem, false);
			if (LiveNewHandle->GetEmitterMode() != DesiredEmitter.Mode)
			{
				LiveNewHandle->SetEmitterMode(*NiagaraSystem, DesiredEmitter.Mode);
			}

			DesiredOrderIds.Add(LiveNewHandle->GetId());
		}

		for (const TPair<FGuid, FString>& FinalNamePair : PreservedFinalNames)
		{
			FNiagaraEmitterHandle* LiveHandle = FindLiveEmitterHandleById(NiagaraSystem, FinalNamePair.Key);
			if (LiveHandle == nullptr)
			{
				OutReason = TEXT("NiagaraSystem could not restore preserved emitter names.");
				return false;
			}

			if (!LiveHandle->GetName().ToString().Equals(FinalNamePair.Value, ESearchCase::CaseSensitive))
			{
				LiveHandle->SetName(FName(*FinalNamePair.Value), *NiagaraSystem);
			}
		}

		TSet<FGuid> EmitterIdsToRemove;
		for (const FUnrealAssistantCurrentNiagaraEmitterHandle& CurrentEmitter : OriginalEmitters)
		{
			if (!ClaimedOriginalEmitterIds.Contains(CurrentEmitter.Id))
			{
				EmitterIdsToRemove.Add(CurrentEmitter.Id);
			}
		}

		if (!EmitterIdsToRemove.IsEmpty())
		{
			NiagaraSystem->RemoveEmitterHandlesById(EmitterIdsToRemove);
		}

		TArray<FNiagaraEmitterHandle> ReorderedHandles;
		ReorderedHandles.Reserve(DesiredOrderIds.Num());
		for (const FGuid& DesiredId : DesiredOrderIds)
		{
			FNiagaraEmitterHandle* LiveHandle = FindLiveEmitterHandleById(NiagaraSystem, DesiredId);
			if (LiveHandle == nullptr)
			{
				OutReason = TEXT("NiagaraSystem could not reorder emitters after applying exact /emitters.");
				return false;
			}

			ReorderedHandles.Add(*LiveHandle);
		}

		NiagaraSystem->GetEmitterHandles() = MoveTemp(ReorderedHandles);
		return true;
	}

	bool TryApplyStructureSteps(
		UNiagaraSystem* NiagaraSystem,
		const TArray<FUnrealAssistantNiagaraSystemStructureStep>& Steps,
		FString& OutReason)
	{
		if (NiagaraSystem == nullptr)
		{
			OutReason = TEXT("NiagaraSystem is null.");
			return false;
		}

		UNiagaraSystemEditorData* EditorData = Cast<UNiagaraSystemEditorData>(NiagaraSystem->GetEditorData());

		NiagaraSystem->Modify();
		if (EditorData != nullptr)
		{
			EditorData->Modify();
		}
		NiagaraSystem->PreEditChange(nullptr);

		for (const FUnrealAssistantNiagaraSystemStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind == ENiagaraSystemStructureKind::Emitters &&
				!TryApplyEmittersStructureStep(NiagaraSystem, Step, OutReason))
			{
				return false;
			}

			if (Step.RouteSpec->Kind == ENiagaraSystemStructureKind::UserParameters &&
				!TryApplyUserParametersStructureStep(NiagaraSystem, Step, OutReason))
			{
				return false;
			}
		}

		if (EditorData != nullptr)
		{
			EditorData->SyncUserScriptVariables(NiagaraSystem);
		}

		NiagaraSystem->RequestCompile(false);
		NiagaraSystem->PostEditChange();
		NiagaraSystem->MarkPackageDirty();
		return true;
	}

	bool TryApplyDesiredState(UNiagaraSystem* NiagaraSystem, const FDesiredNiagaraSystemState& DesiredState, FString& OutReason)
	{
		if (NiagaraSystem == nullptr)
		{
			OutReason = TEXT("NiagaraSystem is null.");
			return false;
		}

		auto SetBoolProperty = [&](const TCHAR* PropertyName, bool bValue) -> bool
		{
			const FBoolProperty* Property = FindFProperty<FBoolProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem property '%s' could not be resolved."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, bValue);
			return true;
		};

		auto SetIntProperty = [&](const TCHAR* PropertyName, int32 IntValue) -> bool
		{
			const FIntProperty* Property = FindFProperty<FIntProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem property '%s' could not be resolved."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, IntValue);
			return true;
		};

		auto SetFloatProperty = [&](const TCHAR* PropertyName, float FloatValue) -> bool
		{
			const FFloatProperty* Property = FindFProperty<FFloatProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				OutReason = FString::Printf(TEXT("NiagaraSystem property '%s' could not be resolved."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, FloatValue);
			return true;
		};

		NiagaraSystem->Modify();
		NiagaraSystem->PreEditChange(nullptr);
		if (!SetBoolProperty(TEXT("bDeterminism"), DesiredState.bDeterminism) ||
			!SetIntProperty(TEXT("RandomSeed"), DesiredState.RandomSeed))
		{
			return false;
		}

		// Niagara recomputes WarmupTickCount on each setter call, so tick delta must be
		// applied first to preserve the requested warmup_time after quantization.
		NiagaraSystem->SetWarmupTickDelta(DesiredState.WarmupTickDelta);
		NiagaraSystem->SetWarmupTime(DesiredState.WarmupTime);
		if (!SetBoolProperty(TEXT("bFixedTickDelta"), DesiredState.bFixedTickDelta) ||
			!SetFloatProperty(TEXT("FixedTickDeltaTime"), DesiredState.FixedTickDeltaTime))
		{
			return false;
		}

		NiagaraSystem->bFixedBounds = DesiredState.bFixedBounds;
		NiagaraSystem->SetFixedBounds(DesiredState.FixedBounds);
		NiagaraSystem->PostEditChange();
		NiagaraSystem->MarkPackageDirty();
		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UNiagaraSystem* NiagaraSystem,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraSystem, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantNiagaraSystemStructureStep> PatchSteps;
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraSystem assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save NiagaraSystem assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective NiagaraSystem structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(NiagaraSystem, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), NiagaraSystemStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(NiagaraSystem, TEXT("NiagaraSystem"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraSystem auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraSystem, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot, PatchSteps))
		{
			OutResult.Warnings.Add(TEXT("Live NiagaraSystem structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UNiagaraSystem* NiagaraSystem,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraSystem, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantNiagaraSystemPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FDesiredNiagaraSystemState DesiredState;
		FString PreviewReason;
		if (!TryBuildDesiredState(NiagaraSystem, PatchSteps, DesiredState, PreviewReason))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraSystem assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save NiagaraSystem assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective NiagaraSystem changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(NiagaraSystem, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(NiagaraSystem, TEXT("NiagaraSystem"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraSystem auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, NiagaraSystem, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live NiagaraSystem result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantNiagaraSystemWriter::ExecutePatch(
	const FAssetData& AssetData,
	UNiagaraSystem* NiagaraSystem,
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
			TEXT("NiagaraSystem Layer 2 exact /emitters and /user_parameters requests must currently be sent separately from NiagaraSystem Layer 1 routes under /defaults and /fixed_bounds."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			NiagaraSystemStructurePatchHint
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, NiagaraSystem, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, NiagaraSystem, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
