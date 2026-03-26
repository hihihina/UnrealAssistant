#include "Input/UnrealAssistantInputActionWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "InputAction.h"
#include "InputModifiers.h"
#include "InputTriggers.h"
#include "JsonObjectConverter.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PlayerMappableKeySettings.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* InputActionPatchHint = TEXT("Use export_asset_json first to inspect writable InputAction routes.");
	constexpr const TCHAR* InputActionStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /triggers or /modifiers block. Do not mix these exact Layer 2 structure routes with InputAction Layer 1 /defaults|/player_mappable_settings|/triggers/<trigger>/properties/<field>|/modifiers/<modifier>/properties/<field> routes.");

	enum class EInputActionFieldKind : uint8
	{
		ActionDescription,
		ValueType,
		AccumulationBehavior,
		TriggerWhenPaused,
		ConsumeInput,
		ConsumesActionAndAxisMappings,
		ReserveAllMappings
	};

	enum class EInputActionReflectedTargetKind : uint8
	{
		None,
		PlayerMappableSettings,
		Trigger,
		Modifier
	};

	enum class EInputActionStructureKind : uint8
	{
		Triggers,
		Modifiers
	};

	struct FInputActionRouteSpec
	{
		const TCHAR* Path;
		EInputActionFieldKind FieldKind;
	};

	struct FInputActionStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		EInputActionStructureKind Kind;
	};

	struct FInputActionStructurePropertySpec
	{
		FString PropertyName;
		TSharedPtr<FJsonValue> CanonicalValue;
	};

	struct FInputActionStructureEntryDefinition
	{
		UClass* EntryClass = nullptr;
		FString EntryClassPath;
		TArray<FInputActionStructurePropertySpec> PropertySpecs;
	};

	struct FResolvedInputActionReflectedBinding
	{
		EInputActionReflectedTargetKind TargetKind = EInputActionReflectedTargetKind::None;
		FString RoutePath;
		FString PropertyName;
		FString SnapshotFieldName;
		FString SnapshotCollectionFieldName;
		int32 TargetIndex = INDEX_NONE;
		FString TargetObjectName;
		TWeakObjectPtr<UObject> TargetObject;
		FProperty* Property = nullptr;
	};

	struct FUnrealAssistantInputActionPatchStep
	{
		const FInputActionRouteSpec* RouteSpec = nullptr;
		FResolvedInputActionReflectedBinding ReflectedBinding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;

		bool IsReflectedRoute() const
		{
			return RouteSpec == nullptr;
		}
	};

	struct FUnrealAssistantInputActionStructureStep
	{
		const FInputActionStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FInputActionStructureEntryDefinition> Entries;
	};

	struct FDesiredInputActionState
	{
		FString ActionDescription;
		EInputActionValueType ValueType = EInputActionValueType::Boolean;
		EInputActionAccumulationBehavior AccumulationBehavior = EInputActionAccumulationBehavior::TakeHighestAbsoluteValue;
		bool bTriggerWhenPaused = false;
		bool bConsumeInput = true;
		bool bConsumesActionAndAxisMappings = false;
		bool bReserveAllMappings = false;
	};

	const FInputActionRouteSpec InputActionRouteSpecs[] = {
		{ TEXT("/defaults/action_description"), EInputActionFieldKind::ActionDescription },
		{ TEXT("/defaults/value_type"), EInputActionFieldKind::ValueType },
		{ TEXT("/defaults/accumulation_behavior"), EInputActionFieldKind::AccumulationBehavior },
		{ TEXT("/defaults/trigger_when_paused"), EInputActionFieldKind::TriggerWhenPaused },
		{ TEXT("/defaults/consume_input"), EInputActionFieldKind::ConsumeInput },
		{ TEXT("/defaults/consumes_action_and_axis_mappings"), EInputActionFieldKind::ConsumesActionAndAxisMappings },
		{ TEXT("/defaults/reserve_all_mappings"), EInputActionFieldKind::ReserveAllMappings }
	};

	const FInputActionStructureRouteSpec InputActionStructureRouteSpecs[] = {
		{ TEXT("/triggers"), TEXT("triggers"), EInputActionStructureKind::Triggers },
		{ TEXT("/modifiers"), TEXT("modifiers"), EInputActionStructureKind::Modifiers }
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

	const FInputActionRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FInputActionRouteSpec& Spec : InputActionRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	const FInputActionStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FInputActionStructureRouteSpec& Spec : InputActionStructureRouteSpecs)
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
		const FString& Hint = InputActionPatchHint)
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
		const TSharedPtr<FJsonObject>& Snapshot,
		const TCHAR* FieldName,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* ObjectValue = Snapshot->Values.Find(FieldName);
		if (ObjectValue == nullptr || !ObjectValue->IsValid() || (*ObjectValue)->Type != EJson::Object)
		{
			return false;
		}

		OutObject = (*ObjectValue)->AsObject();
		return OutObject.IsValid();
	}

	bool TryGetDefaultsObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutDefaults)
	{
		return TryGetObjectField(Snapshot, TEXT("defaults"), OutDefaults);
	}

	TSharedPtr<FJsonObject> GetCollectionEntryObject(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& ArrayFieldName,
		int32 EntryIndex)
	{
		if (!Snapshot.IsValid() || EntryIndex == INDEX_NONE)
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!Snapshot->TryGetArrayField(ArrayFieldName, Entries) || Entries == nullptr || !Entries->IsValidIndex(EntryIndex))
		{
			return nullptr;
		}

		const TSharedPtr<FJsonValue>& EntryValue = (*Entries)[EntryIndex];
		return EntryValue.IsValid() && EntryValue->Type == EJson::Object ? EntryValue->AsObject() : nullptr;
	}

	TSharedPtr<FJsonObject> FindPropertyEntry(const TSharedPtr<FJsonObject>& Object, const FString& PropertyName)
	{
		if (!Object.IsValid())
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* Properties = nullptr;
		if (!Object->TryGetArrayField(TEXT("properties"), Properties) || Properties == nullptr)
		{
			return nullptr;
		}

		for (const TSharedPtr<FJsonValue>& EntryValue : *Properties)
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> EntryObject = EntryValue->AsObject();
			if (!EntryObject.IsValid())
			{
				continue;
			}

			FString CandidateName;
			if (EntryObject->TryGetStringField(TEXT("name"), CandidateName) &&
				CandidateName.Equals(PropertyName, ESearchCase::CaseSensitive))
			{
				return EntryObject;
			}
		}

		return nullptr;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FInputActionRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			return MakeShared<FJsonValueNull>();
		}

		FString FieldName = NormalizePatchPath(Spec.Path);
		FieldName.RightChopInline(FString(TEXT("/defaults/")).Len(), EAllowShrinking::No);
		if (const TSharedPtr<FJsonValue>* Value = Defaults->Values.Find(FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetCurrentReflectedValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedInputActionReflectedBinding& Binding)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Binding.TargetKind == EInputActionReflectedTargetKind::PlayerMappableSettings)
		{
			TSharedPtr<FJsonObject> PlayerMappableSettings;
			if (!TryGetObjectField(Snapshot, TEXT("player_mappable_settings"), PlayerMappableSettings))
			{
				return MakeShared<FJsonValueNull>();
			}

			if (!Binding.SnapshotFieldName.IsEmpty())
			{
				if (const TSharedPtr<FJsonValue>* Value = PlayerMappableSettings->Values.Find(Binding.SnapshotFieldName))
				{
					return UnrealAssistant::Patching::CloneJsonValue(*Value);
				}
			}

			const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(PlayerMappableSettings, Binding.PropertyName);
			if (!PropertyEntry.IsValid())
			{
				return MakeShared<FJsonValueNull>();
			}

			const TSharedPtr<FJsonValue>* Value = PropertyEntry->Values.Find(TEXT("value"));
			return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonObject> EntryObject = GetCollectionEntryObject(Snapshot, Binding.SnapshotCollectionFieldName, Binding.TargetIndex);
		if (!EntryObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(EntryObject, Binding.PropertyName);
		if (!PropertyEntry.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* Value = PropertyEntry->Values.Find(TEXT("value"));
		return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FInputActionStructureRouteSpec& Spec)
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

	bool TryReadBool(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
	{
		if (!Value.IsValid() || Value->Type != EJson::Boolean)
		{
			return false;
		}

		OutBool = Value->AsBool();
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
	bool TryResolveEnumValueByName(const FString& InputName, EnumType& OutValue, FString& OutCanonicalName)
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

	bool TryExtractReferencePath(
		const TSharedPtr<FJsonValue>& Value,
		FString& OutPath,
		bool& bExplicitNull,
		FString& OutReason)
	{
		OutPath.Reset();
		bExplicitNull = false;

		if (!Value.IsValid() || Value->Type == EJson::Null || Value->Type == EJson::None)
		{
			bExplicitNull = true;
			return true;
		}

		if (Value->Type == EJson::String)
		{
			OutPath = Value->AsString();
			return true;
		}

		if (Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a string, null, or exported object reference object.");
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

	bool TryLoadReferencedObject(
		const FString& ReferencePath,
		const UClass* ExpectedClass,
		UObject*& OutObject,
		FString& OutReason)
	{
		OutObject = nullptr;
		if (ReferencePath.IsEmpty())
		{
			return true;
		}

		OutObject = FSoftObjectPath(ReferencePath).TryLoad();
		if (OutObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced asset '%s' could not be loaded."), *ReferencePath);
			return false;
		}

		if (ExpectedClass != nullptr && !OutObject->IsA(ExpectedClass))
		{
			OutReason = FString::Printf(TEXT("Referenced asset '%s' is not compatible with expected class '%s'."), *ReferencePath, *ExpectedClass->GetPathName());
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeObjectReferenceJsonValue(UObject* LoadedObject, const FString& ReferencePath)
	{
		if (LoadedObject == nullptr)
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ReferenceObject = MakeShared<FJsonObject>();
		ReferenceObject->SetStringField(TEXT("reference"), LoadedObject->IsAsset() ? LoadedObject->GetOutermost()->GetName() : ReferencePath);
		ReferenceObject->SetStringField(TEXT("object_class"), LoadedObject->GetClass()->GetPathName());
		ReferenceObject->SetStringField(TEXT("object_name"), LoadedObject->GetName());
		ReferenceObject->SetStringField(TEXT("object_path"), LoadedObject->GetPathName());
		ReferenceObject->SetBoolField(TEXT("is_asset"), LoadedObject->IsAsset());
		return MakeShared<FJsonValueObject>(ReferenceObject);
	}

	bool ShouldPatchProperty(const FProperty* Property)
	{
		if (Property == nullptr)
		{
			return false;
		}

		if (!Property->HasAnyPropertyFlags(CPF_Edit))
		{
			return false;
		}

		if (Property->HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient | CPF_SkipSerialization))
		{
			return false;
		}

		if (CastField<FDelegateProperty>(Property) != nullptr || CastField<FMulticastDelegateProperty>(Property) != nullptr)
		{
			return false;
		}

		return true;
	}

	bool TryResolvePropertyBinding(
		UObject* TargetObject,
		const FString& PropertyName,
		FProperty*& OutProperty,
		FString& OutReason)
	{
		OutProperty = nullptr;
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("InputAction patch target object is null.");
			return false;
		}

		OutProperty = TargetObject->GetClass()->FindPropertyByName(FName(*PropertyName));
		if (OutProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("Property '%s' does not exist on '%s'."), *PropertyName, *TargetObject->GetClass()->GetPathName());
			return false;
		}

		if (!ShouldPatchProperty(OutProperty))
		{
			OutReason = FString::Printf(TEXT("Property '%s' is not an editable reflected property."), *PropertyName);
			return false;
		}

		return true;
	}

	bool TryResolvePlayerMappableAlias(
		const FString& FieldToken,
		FString& OutPropertyName,
		FString& OutSnapshotFieldName)
	{
		const FString DecodedField = DecodeJsonPointerToken(FieldToken);
		if (DecodedField.Equals(TEXT("mapping_name"), ESearchCase::IgnoreCase) ||
			DecodedField.Equals(TEXT("name"), ESearchCase::IgnoreCase))
		{
			OutPropertyName = TEXT("Name");
			OutSnapshotFieldName = TEXT("mapping_name");
			return true;
		}

		if (DecodedField.Equals(TEXT("display_name"), ESearchCase::IgnoreCase) ||
			DecodedField.Equals(TEXT("DisplayName"), ESearchCase::IgnoreCase))
		{
			OutPropertyName = TEXT("DisplayName");
			OutSnapshotFieldName = TEXT("display_name");
			return true;
		}

		if (DecodedField.Equals(TEXT("display_category"), ESearchCase::IgnoreCase) ||
			DecodedField.Equals(TEXT("DisplayCategory"), ESearchCase::IgnoreCase))
		{
			OutPropertyName = TEXT("DisplayCategory");
			OutSnapshotFieldName = TEXT("display_category");
			return true;
		}

		if (DecodedField.Equals(TEXT("metadata"), ESearchCase::IgnoreCase) ||
			DecodedField.Equals(TEXT("Metadata"), ESearchCase::IgnoreCase))
		{
			OutPropertyName = TEXT("Metadata");
			OutSnapshotFieldName = TEXT("metadata");
			return true;
		}

		if (DecodedField.Equals(TEXT("supported_key_profile_ids"), ESearchCase::IgnoreCase) ||
			DecodedField.Equals(TEXT("SupportedKeyProfileIds"), ESearchCase::IgnoreCase))
		{
			OutPropertyName = TEXT("SupportedKeyProfileIds");
			OutSnapshotFieldName = TEXT("supported_key_profile_ids");
			return true;
		}

		return false;
	}

	template <typename TObjectType>
	bool TryResolveObjectIndex(
		const TArray<TObjectPtr<TObjectType>>& Objects,
		const FString& SelectorToken,
		int32& OutIndex,
		FString& OutObjectName,
		TObjectType*& OutObject,
		FString& OutReason)
	{
		OutIndex = INDEX_NONE;
		OutObjectName.Reset();
		OutObject = nullptr;

		const FString Selector = DecodeJsonPointerToken(SelectorToken);
		if (Selector.IsNumeric())
		{
			const int32 ParsedIndex = FCString::Atoi(*Selector);
			if (!Objects.IsValidIndex(ParsedIndex) || Objects[ParsedIndex] == nullptr)
			{
				OutReason = FString::Printf(TEXT("InputAction object index '%s' is out of range."), *Selector);
				return false;
			}

			OutIndex = ParsedIndex;
			OutObject = Objects[ParsedIndex];
			OutObjectName = OutObject->GetName();
			return true;
		}

		for (int32 Index = 0; Index < Objects.Num(); ++Index)
		{
			TObjectType* Candidate = Objects[Index];
			if (Candidate == nullptr)
			{
				continue;
			}

			if (Candidate->GetName().Equals(Selector, ESearchCase::CaseSensitive))
			{
				OutIndex = Index;
				OutObject = Candidate;
				OutObjectName = Candidate->GetName();
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("InputAction object '%s' was not found."), *Selector);
		return false;
	}

	bool TryResolvePlayerMappableRoute(
		UInputAction* InputAction,
		const FString& Path,
		FResolvedInputActionReflectedBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 2 || !Tokens[0].Equals(TEXT("player_mappable_settings"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("InputAction player_mappable routes must be shaped like /player_mappable_settings/<field>.");
			return false;
		}

		UPlayerMappableKeySettings* PlayerMappableSettings = const_cast<UPlayerMappableKeySettings*>(InputAction != nullptr ? InputAction->GetPlayerMappableKeySettings().Get() : nullptr);
		if (PlayerMappableSettings == nullptr)
		{
			OutReason = TEXT("This InputAction has no player_mappable_settings object. Creating one is a structural edit and remains layer 2.");
			return false;
		}

		FString PropertyName;
		FString SnapshotFieldName;
		if (!TryResolvePlayerMappableAlias(Tokens[1], PropertyName, SnapshotFieldName))
		{
			OutReason = TEXT("Writable player_mappable_settings fields are mapping_name, display_name, display_category, metadata, and supported_key_profile_ids.");
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolvePropertyBinding(PlayerMappableSettings, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EInputActionReflectedTargetKind::PlayerMappableSettings;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.SnapshotFieldName = SnapshotFieldName;
		OutBinding.TargetObjectName = PlayerMappableSettings->GetName();
		OutBinding.TargetObject = PlayerMappableSettings;
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveCollectionRoute(
		UInputAction* InputAction,
		const FString& Path,
		const bool bResolveTrigger,
		FResolvedInputActionReflectedBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 4)
		{
			OutReason = TEXT("InputAction trigger/modifier routes must be shaped like /triggers/<indexOrObjectName>/properties/<field> or /modifiers/<indexOrObjectName>/properties/<field>.");
			return false;
		}

		const TCHAR* ExpectedRoot = bResolveTrigger ? TEXT("triggers") : TEXT("modifiers");
		if (!Tokens[0].Equals(ExpectedRoot, ESearchCase::CaseSensitive) ||
			!Tokens[2].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("InputAction trigger/modifier routes must target /properties/<field> on an existing trigger or modifier.");
			return false;
		}

		const FString PropertyName = DecodeJsonPointerToken(Tokens[3]);
		if (PropertyName.IsEmpty())
		{
			OutReason = TEXT("InputAction trigger/modifier property routes must include a property name.");
			return false;
		}

		int32 TargetIndex = INDEX_NONE;
		FString TargetObjectName;
		FProperty* Property = nullptr;
		UObject* TargetObject = nullptr;
		if (bResolveTrigger)
		{
			UInputTrigger* TriggerObject = nullptr;
			if (!TryResolveObjectIndex(InputAction->Triggers, Tokens[1], TargetIndex, TargetObjectName, TriggerObject, OutReason))
			{
				return false;
			}

			TargetObject = TriggerObject;
		}
		else
		{
			UInputModifier* ModifierObject = nullptr;
			if (!TryResolveObjectIndex(InputAction->Modifiers, Tokens[1], TargetIndex, TargetObjectName, ModifierObject, OutReason))
			{
				return false;
			}

			TargetObject = ModifierObject;
		}

		if (!TryResolvePropertyBinding(TargetObject, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = bResolveTrigger ? EInputActionReflectedTargetKind::Trigger : EInputActionReflectedTargetKind::Modifier;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.SnapshotCollectionFieldName = bResolveTrigger ? TEXT("triggers") : TEXT("modifiers");
		OutBinding.TargetIndex = TargetIndex;
		OutBinding.TargetObjectName = TargetObjectName;
		OutBinding.TargetObject = TargetObject;
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveReflectedRoute(
		UInputAction* InputAction,
		const FString& Path,
		FResolvedInputActionReflectedBinding& OutBinding,
		FString& OutReason)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		if (NormalizedPath.StartsWith(TEXT("/player_mappable_settings/"), ESearchCase::CaseSensitive))
		{
			return TryResolvePlayerMappableRoute(InputAction, NormalizedPath, OutBinding, OutReason);
		}

		if (NormalizedPath.StartsWith(TEXT("/triggers/"), ESearchCase::CaseSensitive))
		{
			return TryResolveCollectionRoute(InputAction, NormalizedPath, true, OutBinding, OutReason);
		}

		if (NormalizedPath.StartsWith(TEXT("/modifiers/"), ESearchCase::CaseSensitive))
		{
			return TryResolveCollectionRoute(InputAction, NormalizedPath, false, OutBinding, OutReason);
		}

		OutReason = TEXT("Use active /defaults routes or reflected /player_mappable_settings, /triggers, and /modifiers property routes.");
		return false;
	}

	bool TryCanonicalizeValue(
		const FInputActionRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EInputActionFieldKind::ActionDescription:
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected a string value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(StringValue);
			return true;
		}
		case EInputActionFieldKind::ValueType:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an input action value type string.");
				return false;
			}

			EInputActionValueType EnumValue = EInputActionValueType::Boolean;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Input action value type '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EInputActionFieldKind::AccumulationBehavior:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an accumulation behavior string.");
				return false;
			}

			EInputActionAccumulationBehavior EnumValue = EInputActionAccumulationBehavior::TakeHighestAbsoluteValue;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Input action accumulation behavior '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EInputActionFieldKind::TriggerWhenPaused:
		case EInputActionFieldKind::ConsumeInput:
		case EInputActionFieldKind::ConsumesActionAndAxisMappings:
		case EInputActionFieldKind::ReserveAllMappings:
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
		default:
			OutReason = TEXT("Unsupported InputAction patch field.");
			return false;
		}
	}

	bool TryCanonicalizeReflectedPropertyValue(
		FProperty* Property,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutCanonicalValue.Reset();
		if (Property == nullptr)
		{
			OutReason = TEXT("Target property is null.");
			return false;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
			{
				return false;
			}

			if (bExplicitNull || ReferencePath.IsEmpty())
			{
				OutCanonicalValue = MakeShared<FJsonValueNull>();
				return true;
			}

			UObject* LoadedObject = nullptr;
			if (!TryLoadReferencedObject(ReferencePath, ObjectProperty->PropertyClass, LoadedObject, OutReason))
			{
				return false;
			}

			OutCanonicalValue = MakeObjectReferenceJsonValue(LoadedObject, ReferencePath);
			return true;
		}

		TArray<uint8> Buffer;
		Buffer.SetNumUninitialized(Property->GetSize());
		Property->InitializeValue(Buffer.GetData());

		FText FailReason;
		const bool bSuccess = FJsonObjectConverter::JsonValueToUProperty(
			InputValue,
			const_cast<FProperty*>(Property),
			Buffer.GetData(),
			0,
			0,
			false,
			&FailReason);
		if (!bSuccess)
		{
			Property->DestroyValue(Buffer.GetData());
			OutReason = FailReason.IsEmpty()
				? FString::Printf(TEXT("Unable to convert JSON value for property '%s'."), *Property->GetName())
				: FailReason.ToString();
			return false;
		}

		OutCanonicalValue = FJsonObjectConverter::UPropertyToJsonValue(const_cast<FProperty*>(Property), Buffer.GetData(), 0, 0);
		Property->DestroyValue(Buffer.GetData());

		if (!OutCanonicalValue.IsValid())
		{
			OutReason = FString::Printf(TEXT("Unable to serialize canonical JSON for property '%s'."), *Property->GetName());
			return false;
		}

		return true;
	}

	void SortStructurePropertySpecs(TArray<FInputActionStructurePropertySpec>& PropertySpecs)
	{
		Algo::Sort(PropertySpecs, [](const FInputActionStructurePropertySpec& Left, const FInputActionStructurePropertySpec& Right)
		{
			return Left.PropertyName.Compare(Right.PropertyName, ESearchCase::IgnoreCase) < 0;
		});
	}

	bool AreStructurePropertySpecsEquivalent(
		const TArray<FInputActionStructurePropertySpec>& Left,
		const TArray<FInputActionStructurePropertySpec>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			const FInputActionStructurePropertySpec& LeftSpec = Left[Index];
			const FInputActionStructurePropertySpec& RightSpec = Right[Index];
			if (!LeftSpec.PropertyName.Equals(RightSpec.PropertyName, ESearchCase::IgnoreCase) ||
				!UnrealAssistant::Patching::AreJsonValuesEqual(LeftSpec.CanonicalValue, RightSpec.CanonicalValue))
			{
				return false;
			}
		}

		return true;
	}

	bool AreStructureEntryDefinitionsEquivalent(
		const TArray<FInputActionStructureEntryDefinition>& Left,
		const TArray<FInputActionStructureEntryDefinition>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			const FInputActionStructureEntryDefinition& LeftEntry = Left[Index];
			const FInputActionStructureEntryDefinition& RightEntry = Right[Index];
			if (!LeftEntry.EntryClassPath.Equals(RightEntry.EntryClassPath, ESearchCase::IgnoreCase) ||
				!AreStructurePropertySpecsEquivalent(LeftEntry.PropertySpecs, RightEntry.PropertySpecs))
			{
				return false;
			}
		}

		return true;
	}

	bool TryResolveStructureEntryClass(
		const FString& InputClassPath,
		const FInputActionStructureRouteSpec& RouteSpec,
		UClass*& OutClass,
		FString& OutReason)
	{
		OutClass = nullptr;

		FString ClassPath = InputClassPath;
		ClassPath.TrimStartAndEndInline();
		if (ClassPath.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("InputAction exact %s requires each entry to include a non-empty object_class."), RouteSpec.Path);
			return false;
		}

		UClass* LoadedClass = FindObject<UClass>(nullptr, *ClassPath);
		if (LoadedClass == nullptr)
		{
			LoadedClass = LoadObject<UClass>(nullptr, *ClassPath);
		}

		if (LoadedClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("InputAction exact %s could not load object_class '%s'."), RouteSpec.Path, *ClassPath);
			return false;
		}

		const UClass* RequiredBaseClass = RouteSpec.Kind == EInputActionStructureKind::Triggers
			? UInputTrigger::StaticClass()
			: UInputModifier::StaticClass();
		const TCHAR* RequiredBaseClassName = RouteSpec.Kind == EInputActionStructureKind::Triggers
			? TEXT("UInputTrigger")
			: TEXT("UInputModifier");
		if (!LoadedClass->IsChildOf(RequiredBaseClass))
		{
			OutReason = FString::Printf(TEXT("InputAction exact %s object_class '%s' is not derived from %s."), RouteSpec.Path, *ClassPath, RequiredBaseClassName);
			return false;
		}

		if (LoadedClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			OutReason = FString::Printf(TEXT("InputAction exact %s object_class '%s' is abstract or deprecated and cannot be instantiated."), RouteSpec.Path, *ClassPath);
			return false;
		}

		OutClass = LoadedClass;
		return true;
	}

	bool TryBuildStructurePropertySpecsFromArray(
		UClass* EntryClass,
		const TArray<TSharedPtr<FJsonValue>>& PropertiesArray,
		TArray<FInputActionStructurePropertySpec>& OutPropertySpecs,
		FString& OutReason)
	{
		OutPropertySpecs.Reset();

		if (EntryClass == nullptr)
		{
			OutReason = TEXT("InputAction structure entry class is null.");
			return false;
		}

		UObject* TemplateObject = EntryClass->GetDefaultObject();
		if (TemplateObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Class '%s' has no default object."), *EntryClass->GetPathName());
			return false;
		}

		TSet<FString> SeenPropertyNames;
		for (int32 PropertyIndex = 0; PropertyIndex < PropertiesArray.Num(); ++PropertyIndex)
		{
			const TSharedPtr<FJsonValue>& PropertyValue = PropertiesArray[PropertyIndex];
			if (!PropertyValue.IsValid() || PropertyValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("InputAction structure property entry at index %d must be an object with name and value."), PropertyIndex);
				return false;
			}

			const TSharedPtr<FJsonObject> PropertyObject = PropertyValue->AsObject();
			if (!PropertyObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("InputAction structure property entry at index %d is invalid."), PropertyIndex);
				return false;
			}

			FString PropertyName;
			if (!PropertyObject->TryGetStringField(TEXT("name"), PropertyName))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property entry at index %d is missing name."), PropertyIndex);
				return false;
			}
			PropertyName.TrimStartAndEndInline();
			if (PropertyName.IsEmpty())
			{
				OutReason = FString::Printf(TEXT("InputAction structure property entry at index %d has an empty name."), PropertyIndex);
				return false;
			}

			const FString PropertyNameKey = PropertyName.ToLower();
			if (SeenPropertyNames.Contains(PropertyNameKey))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' is duplicated."), *PropertyName);
				return false;
			}
			SeenPropertyNames.Add(PropertyNameKey);

			const TSharedPtr<FJsonValue>* Value = PropertyObject->Values.Find(TEXT("value"));
			if (Value == nullptr)
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' is missing value."), *PropertyName);
				return false;
			}

			FProperty* Property = nullptr;
			if (!TryResolvePropertyBinding(TemplateObject, PropertyName, Property, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' is invalid. %s"), *PropertyName, *OutReason);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizeReflectedPropertyValue(Property, *Value, CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' has an invalid value. %s"), *PropertyName, *OutReason);
				return false;
			}

			FInputActionStructurePropertySpec& PropertySpec = OutPropertySpecs.AddDefaulted_GetRef();
			PropertySpec.PropertyName = PropertyName;
			PropertySpec.CanonicalValue = CanonicalValue;
		}

		SortStructurePropertySpecs(OutPropertySpecs);
		return true;
	}

	bool TryBuildStructurePropertySpecsFromObject(
		UClass* EntryClass,
		const TSharedPtr<FJsonObject>& PropertiesObject,
		TArray<FInputActionStructurePropertySpec>& OutPropertySpecs,
		FString& OutReason)
	{
		OutPropertySpecs.Reset();

		if (EntryClass == nullptr)
		{
			OutReason = TEXT("InputAction structure entry class is null.");
			return false;
		}

		if (!PropertiesObject.IsValid())
		{
			OutReason = TEXT("InputAction structure properties object is invalid.");
			return false;
		}

		UObject* TemplateObject = EntryClass->GetDefaultObject();
		if (TemplateObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Class '%s' has no default object."), *EntryClass->GetPathName());
			return false;
		}

		TSet<FString> SeenPropertyNames;
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : PropertiesObject->Values)
		{
			FString PropertyName = Entry.Key;
			PropertyName.TrimStartAndEndInline();
			if (PropertyName.IsEmpty())
			{
				OutReason = TEXT("InputAction structure properties include an empty property name.");
				return false;
			}

			const FString PropertyNameKey = PropertyName.ToLower();
			if (SeenPropertyNames.Contains(PropertyNameKey))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' is duplicated."), *PropertyName);
				return false;
			}
			SeenPropertyNames.Add(PropertyNameKey);

			FProperty* Property = nullptr;
			if (!TryResolvePropertyBinding(TemplateObject, PropertyName, Property, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' is invalid. %s"), *PropertyName, *OutReason);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizeReflectedPropertyValue(Property, Entry.Value, CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' has an invalid value. %s"), *PropertyName, *OutReason);
				return false;
			}

			FInputActionStructurePropertySpec& PropertySpec = OutPropertySpecs.AddDefaulted_GetRef();
			PropertySpec.PropertyName = PropertyName;
			PropertySpec.CanonicalValue = CanonicalValue;
		}

		SortStructurePropertySpecs(OutPropertySpecs);
		return true;
	}

	bool TryBuildStructurePropertySpecs(
		UClass* EntryClass,
		const TSharedPtr<FJsonValue>& PropertiesValue,
		TArray<FInputActionStructurePropertySpec>& OutPropertySpecs,
		FString& OutReason)
	{
		OutPropertySpecs.Reset();
		if (!PropertiesValue.IsValid() || PropertiesValue->Type == EJson::Null || PropertiesValue->Type == EJson::None)
		{
			return true;
		}

		if (PropertiesValue->Type == EJson::Array)
		{
			return TryBuildStructurePropertySpecsFromArray(EntryClass, PropertiesValue->AsArray(), OutPropertySpecs, OutReason);
		}

		if (PropertiesValue->Type == EJson::Object)
		{
			return TryBuildStructurePropertySpecsFromObject(EntryClass, PropertiesValue->AsObject(), OutPropertySpecs, OutReason);
		}

		OutReason = TEXT("InputAction structure entry properties must be an array or object.");
		return false;
	}

	bool TryBuildStructureEntryDefinition(
		const TSharedPtr<FJsonObject>& EntryObject,
		const FInputActionStructureRouteSpec& RouteSpec,
		FInputActionStructureEntryDefinition& OutDefinition,
		FString& OutReason)
	{
		OutDefinition = {};
		if (!EntryObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("InputAction exact %s entry must be an object."), RouteSpec.Path);
			return false;
		}

		if (!EntryObject->TryGetStringField(TEXT("object_class"), OutDefinition.EntryClassPath))
		{
			OutReason = FString::Printf(TEXT("InputAction exact %s requires each entry to include object_class."), RouteSpec.Path);
			return false;
		}

		if (!TryResolveStructureEntryClass(OutDefinition.EntryClassPath, RouteSpec, OutDefinition.EntryClass, OutReason))
		{
			return false;
		}
		OutDefinition.EntryClassPath = OutDefinition.EntryClass->GetPathName();

		const TSharedPtr<FJsonValue>* PropertiesValue = EntryObject->Values.Find(TEXT("properties"));
		if (PropertiesValue != nullptr)
		{
			if (!TryBuildStructurePropertySpecs(OutDefinition.EntryClass, *PropertiesValue, OutDefinition.PropertySpecs, OutReason))
			{
				return false;
			}
		}
		else
		{
			OutDefinition.PropertySpecs.Reset();
		}

		return true;
	}

	bool TryBuildStructureEntryDefinitionsFromValue(
		const TSharedPtr<FJsonValue>& InputValue,
		const FInputActionStructureRouteSpec& RouteSpec,
		TArray<FInputActionStructureEntryDefinition>& OutDefinitions,
		FString& OutReason)
	{
		OutDefinitions.Reset();
		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = FString::Printf(TEXT("InputAction exact %s requires an array value."), RouteSpec.Path);
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& EntryValues = InputValue->AsArray();
		OutDefinitions.Reserve(EntryValues.Num());
		for (int32 EntryIndex = 0; EntryIndex < EntryValues.Num(); ++EntryIndex)
		{
			const TSharedPtr<FJsonValue>& EntryValue = EntryValues[EntryIndex];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("InputAction exact %s entry at index %d must be an object."), RouteSpec.Path, EntryIndex);
				return false;
			}

			FInputActionStructureEntryDefinition Definition;
			if (!TryBuildStructureEntryDefinition(EntryValue->AsObject(), RouteSpec, Definition, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputAction exact %s entry at index %d is invalid. %s"), RouteSpec.Path, EntryIndex, *OutReason);
				return false;
			}

			OutDefinitions.Add(MoveTemp(Definition));
		}

		return true;
	}

	bool TryReadStructureEntryDefinitionsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& SnapshotValue,
		const FInputActionStructureRouteSpec& RouteSpec,
		TArray<FInputActionStructureEntryDefinition>& OutDefinitions)
	{
		OutDefinitions.Reset();
		if (!SnapshotValue.IsValid() || SnapshotValue->Type == EJson::Null || SnapshotValue->Type == EJson::None)
		{
			return true;
		}

		FString ParseReason;
		return TryBuildStructureEntryDefinitionsFromValue(SnapshotValue, RouteSpec, OutDefinitions, ParseReason);
	}

	TSharedPtr<FJsonValue> MakeStructureEntryArrayJsonValue(const TArray<FInputActionStructureEntryDefinition>& Definitions)
	{
		TArray<TSharedPtr<FJsonValue>> EntryValues;
		EntryValues.Reserve(Definitions.Num());
		for (int32 EntryIndex = 0; EntryIndex < Definitions.Num(); ++EntryIndex)
		{
			const FInputActionStructureEntryDefinition& Definition = Definitions[EntryIndex];
			TSharedPtr<FJsonObject> EntryObject = MakeShared<FJsonObject>();
			EntryObject->SetNumberField(TEXT("index"), EntryIndex);
			EntryObject->SetStringField(TEXT("object_class"), Definition.EntryClassPath);

			TArray<TSharedPtr<FJsonValue>> PropertyValues;
			PropertyValues.Reserve(Definition.PropertySpecs.Num());
			for (const FInputActionStructurePropertySpec& PropertySpec : Definition.PropertySpecs)
			{
				TSharedPtr<FJsonObject> PropertyObject = MakeShared<FJsonObject>();
				PropertyObject->SetStringField(TEXT("name"), PropertySpec.PropertyName);
				PropertyObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(PropertySpec.CanonicalValue));
				PropertyValues.Add(MakeShared<FJsonValueObject>(PropertyObject));
			}

			EntryObject->SetArrayField(TEXT("properties"), PropertyValues);
			EntryValues.Add(MakeShared<FJsonValueObject>(EntryObject));
		}

		return MakeShared<FJsonValueArray>(EntryValues);
	}

	void BuildStructureDiffFromSteps(
		const TArray<FUnrealAssistantInputActionStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantInputActionStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr ||
				UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				continue;
			}

			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.RouteSpec->Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool TryGenerateStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantInputActionStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("InputAction structure preview snapshot is invalid.");
			return false;
		}

		for (const FUnrealAssistantInputActionStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("InputAction structure preview step is missing route metadata.");
				return false;
			}

			OutPreviewSnapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FUnrealAssistantInputActionStructureStep>& Steps)
	{
		for (const FUnrealAssistantInputActionStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				return false;
			}

			const TSharedPtr<FJsonValue> CurrentValue = GetCurrentStructureValue(Snapshot, *Step.RouteSpec);
			TArray<FInputActionStructureEntryDefinition> CurrentDefinitions;
			if (!TryReadStructureEntryDefinitionsFromSnapshotValue(CurrentValue, *Step.RouteSpec, CurrentDefinitions))
			{
				return false;
			}

			if (!AreStructureEntryDefinitionsEquivalent(CurrentDefinitions, Step.Entries))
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
		TArray<FUnrealAssistantInputActionStructureStep>& OutSteps,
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
					FString::Printf(TEXT("InputAction structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputActionStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("InputAction structure patch path '%s' appears multiple times in one request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputActionStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FInputActionStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("InputAction structure routes currently support only exact /triggers and exact /modifiers."),
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputActionStructurePatchHint));
				return false;
			}

			FUnrealAssistantInputActionStructureStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryBuildStructureEntryDefinitionsFromValue(Operation.Value, *RouteSpec, Step.Entries, ParseReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ParseReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputActionStructurePatchHint));
				return false;
			}
			Step.NewValue = MakeStructureEntryArrayJsonValue(Step.Entries);

			TArray<FInputActionStructureEntryDefinition> CurrentDefinitions;
			if (TryReadStructureEntryDefinitionsFromSnapshotValue(Step.OldValue, *RouteSpec, CurrentDefinitions) &&
				AreStructureEntryDefinitionsEquivalent(CurrentDefinitions, Step.Entries))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current InputAction structure block and was skipped."), RouteSpec->Path));
				OutSteps.Pop();
				continue;
			}
		}

		return true;
	}

	bool TryApplyPreviewReflectedValue(
		const TSharedPtr<FJsonObject>& PreviewSnapshot,
		const FResolvedInputActionReflectedBinding& Binding,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		if (!PreviewSnapshot.IsValid())
		{
			OutReason = TEXT("InputAction preview snapshot is invalid.");
			return false;
		}

		if (Binding.TargetKind == EInputActionReflectedTargetKind::PlayerMappableSettings)
		{
			TSharedPtr<FJsonObject> PlayerMappableSettings;
			if (!TryGetObjectField(PreviewSnapshot, TEXT("player_mappable_settings"), PlayerMappableSettings))
			{
				OutReason = TEXT("InputAction preview snapshot is missing player_mappable_settings.");
				return false;
			}

			if (!Binding.SnapshotFieldName.IsEmpty())
			{
				PlayerMappableSettings->SetField(Binding.SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(NewValue));
			}

			const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(PlayerMappableSettings, Binding.PropertyName);
			if (!PropertyEntry.IsValid())
			{
				OutReason = FString::Printf(TEXT("InputAction preview snapshot is missing player_mappable_settings property '%s'."), *Binding.PropertyName);
				return false;
			}

			PropertyEntry->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		const TSharedPtr<FJsonObject> EntryObject = GetCollectionEntryObject(PreviewSnapshot, Binding.SnapshotCollectionFieldName, Binding.TargetIndex);
		if (!EntryObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("InputAction preview snapshot is missing %s entry %d."), *Binding.SnapshotCollectionFieldName, Binding.TargetIndex);
			return false;
		}

		const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(EntryObject, Binding.PropertyName);
		if (!PropertyEntry.IsValid())
		{
			OutReason = FString::Printf(TEXT("InputAction preview snapshot is missing %s property '%s'."), *Binding.SnapshotCollectionFieldName, *Binding.PropertyName);
			return false;
		}

		PropertyEntry->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantInputActionPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(OutPreviewSnapshot, Defaults))
		{
			OutReason = TEXT("InputAction preview snapshot is missing defaults.");
			return false;
		}

		for (const FUnrealAssistantInputActionPatchStep& Step : Steps)
		{
			if (!Step.IsReflectedRoute())
			{
				FString FieldName = NormalizePatchPath(Step.RouteSpec->Path);
				FieldName.RightChopInline(FString(TEXT("/defaults/")).Len(), EAllowShrinking::No);
				Defaults->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				continue;
			}

			if (!TryApplyPreviewReflectedValue(OutPreviewSnapshot, Step.ReflectedBinding, Step.NewValue, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredInputActionState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		if (!TryGetDefaultsObject(Snapshot, Defaults))
		{
			OutReason = TEXT("InputAction preview snapshot is missing defaults.");
			return false;
		}

		if (!Defaults->TryGetStringField(TEXT("action_description"), OutState.ActionDescription))
		{
			OutReason = TEXT("InputAction preview snapshot is missing defaults.action_description.");
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!Defaults->TryGetStringField(TEXT("value_type"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.ValueType, CanonicalName))
			{
				OutReason = TEXT("InputAction preview snapshot is missing or has an invalid defaults.value_type.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!Defaults->TryGetStringField(TEXT("accumulation_behavior"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.AccumulationBehavior, CanonicalName))
			{
				OutReason = TEXT("InputAction preview snapshot is missing or has an invalid defaults.accumulation_behavior.");
				return false;
			}
		}

		if (!Defaults->TryGetBoolField(TEXT("trigger_when_paused"), OutState.bTriggerWhenPaused) ||
			!Defaults->TryGetBoolField(TEXT("consume_input"), OutState.bConsumeInput) ||
			!Defaults->TryGetBoolField(TEXT("consumes_action_and_axis_mappings"), OutState.bConsumesActionAndAxisMappings) ||
			!Defaults->TryGetBoolField(TEXT("reserve_all_mappings"), OutState.bReserveAllMappings))
		{
			OutReason = TEXT("InputAction preview snapshot is missing one or more boolean defaults fields.");
			return false;
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FUnrealAssistantInputActionPatchStep& Step)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Step.IsReflectedRoute() ? Step.ReflectedBinding.RoutePath : Step.RouteSpec->Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
	}

	bool DoWritableRouteValuesMatch(
		const TArray<FUnrealAssistantInputActionPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantInputActionPatchStep& Step : Steps)
		{
			const TSharedPtr<FJsonValue> LeftValue = Step.IsReflectedRoute()
				? GetCurrentReflectedValue(LeftSnapshot, Step.ReflectedBinding)
				: GetCurrentValue(LeftSnapshot, *Step.RouteSpec);
			const TSharedPtr<FJsonValue> RightValue = Step.IsReflectedRoute()
				? GetCurrentReflectedValue(RightSnapshot, Step.ReflectedBinding)
				: GetCurrentValue(RightSnapshot, *Step.RouteSpec);

			if (!UnrealAssistant::Patching::AreJsonValuesEqual(LeftValue, RightValue))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UInputAction* InputAction,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantInputActionPatchStep>& OutSteps,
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
					FString::Printf(TEXT("InputAction route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FUnrealAssistantInputActionPatchStep Step;
			if (const FInputActionRouteSpec* RouteSpec = FindRouteSpec(Operation.Path))
			{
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
					OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current InputAction value and was skipped."), *Operation.Path));
					continue;
				}

				Step.RouteSpec = RouteSpec;
				Step.OldValue = OldValue;
				Step.NewValue = CanonicalValue;
				OutSteps.Add(MoveTemp(Step));
				continue;
			}

			FString ResolveReason;
			if (!TryResolveReflectedRoute(InputAction, Operation.Path, Step.ReflectedBinding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeReflectedPropertyValue(Step.ReflectedBinding.Property, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentReflectedValue(BeforeSnapshot, Step.ReflectedBinding);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current InputAction value and was skipped."), *Operation.Path));
				continue;
			}

			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyDesiredState(UInputAction* InputAction, const FDesiredInputActionState& DesiredState, FString& OutReason)
	{
		if (InputAction == nullptr)
		{
			OutReason = TEXT("InputAction is null.");
			return false;
		}

		InputAction->Modify();
		InputAction->PreEditChange(nullptr);
		InputAction->ActionDescription = FText::FromString(DesiredState.ActionDescription);
		InputAction->ValueType = DesiredState.ValueType;
		InputAction->AccumulationBehavior = DesiredState.AccumulationBehavior;
		InputAction->bTriggerWhenPaused = DesiredState.bTriggerWhenPaused;
		InputAction->bConsumeInput = DesiredState.bConsumeInput;
		InputAction->bConsumesActionAndAxisMappings = DesiredState.bConsumesActionAndAxisMappings;
		InputAction->bReserveAllMappings = DesiredState.bReserveAllMappings;
		InputAction->PostEditChange();
		InputAction->MarkPackageDirty();
		return true;
	}

	bool TryApplyReflectedPropertyValue(
		FProperty* Property,
		void* ValuePtr,
		const TSharedPtr<FJsonValue>& CanonicalValue,
		FString& OutReason)
	{
		if (Property == nullptr || ValuePtr == nullptr)
		{
			OutReason = TEXT("Target property storage is invalid.");
			return false;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			UObject* LoadedObject = nullptr;
			if (CanonicalValue.IsValid() && CanonicalValue->Type != EJson::Null && CanonicalValue->Type != EJson::None)
			{
				FString ReferencePath;
				bool bExplicitNull = false;
				if (!TryExtractReferencePath(CanonicalValue, ReferencePath, bExplicitNull, OutReason))
				{
					return false;
				}

				if (!bExplicitNull && !ReferencePath.IsEmpty())
				{
					if (!TryLoadReferencedObject(ReferencePath, ObjectProperty->PropertyClass, LoadedObject, OutReason))
					{
						return false;
					}
				}
			}

			ObjectProperty->SetObjectPropertyValue(ValuePtr, LoadedObject);
			return true;
		}

		FText FailReason;
		const bool bSuccess = FJsonObjectConverter::JsonValueToUProperty(
			CanonicalValue,
			const_cast<FProperty*>(Property),
			ValuePtr,
			0,
			0,
			false,
			&FailReason);
		if (!bSuccess)
		{
			OutReason = FailReason.IsEmpty()
				? FString::Printf(TEXT("Unable to apply JSON value to property '%s'."), *Property->GetName())
				: FailReason.ToString();
			return false;
		}

		return true;
	}

	bool TryResolveLiveTargetObject(
		UInputAction* InputAction,
		const FResolvedInputActionReflectedBinding& Binding,
		UObject*& OutObject,
		FString& OutReason)
	{
		OutObject = nullptr;
		if (InputAction == nullptr)
		{
			OutReason = TEXT("InputAction is null.");
			return false;
		}

		switch (Binding.TargetKind)
		{
		case EInputActionReflectedTargetKind::PlayerMappableSettings:
			OutObject = const_cast<UPlayerMappableKeySettings*>(InputAction->GetPlayerMappableKeySettings().Get());
			if (OutObject == nullptr)
			{
				OutReason = TEXT("Player mappable settings no longer exist on this InputAction.");
				return false;
			}
			return true;

		case EInputActionReflectedTargetKind::Trigger:
			if (!InputAction->Triggers.IsValidIndex(Binding.TargetIndex) || InputAction->Triggers[Binding.TargetIndex] == nullptr)
			{
				OutReason = FString::Printf(TEXT("Trigger index %d is no longer valid."), Binding.TargetIndex);
				return false;
			}
			OutObject = InputAction->Triggers[Binding.TargetIndex];
			return true;

		case EInputActionReflectedTargetKind::Modifier:
			if (!InputAction->Modifiers.IsValidIndex(Binding.TargetIndex) || InputAction->Modifiers[Binding.TargetIndex] == nullptr)
			{
				OutReason = FString::Printf(TEXT("Modifier index %d is no longer valid."), Binding.TargetIndex);
				return false;
			}
			OutObject = InputAction->Modifiers[Binding.TargetIndex];
			return true;

		default:
			OutReason = TEXT("Unsupported InputAction reflected target kind.");
			return false;
		}
	}

	bool TryApplyReflectedStepToLiveInputAction(
		UInputAction* InputAction,
		const FUnrealAssistantInputActionPatchStep& Step,
		FString& OutReason)
	{
		if (!Step.IsReflectedRoute())
		{
			return true;
		}

		UObject* TargetObject = nullptr;
		if (!TryResolveLiveTargetObject(InputAction, Step.ReflectedBinding, TargetObject, OutReason))
		{
			return false;
		}

		FProperty* LiveProperty = nullptr;
		if (!TryResolvePropertyBinding(TargetObject, Step.ReflectedBinding.PropertyName, LiveProperty, OutReason))
		{
			return false;
		}

		InputAction->Modify();
		TargetObject->Modify();

		FPropertyChangedEvent PropertyChangedEvent(LiveProperty, EPropertyChangeType::ValueSet);
		TargetObject->PreEditChange(LiveProperty);

		void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(TargetObject);
		if (!TryApplyReflectedPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
		{
			return false;
		}

		TargetObject->PostEditChangeProperty(PropertyChangedEvent);
		InputAction->MarkPackageDirty();
		return true;
	}

	bool HasDefaultsRouteSteps(const TArray<FUnrealAssistantInputActionPatchStep>& Steps)
	{
		for (const FUnrealAssistantInputActionPatchStep& Step : Steps)
		{
			if (!Step.IsReflectedRoute())
			{
				return true;
			}
		}

		return false;
	}

	bool TryApplyStructurePropertySpecs(
		UObject* TargetObject,
		const TArray<FInputActionStructurePropertySpec>& PropertySpecs,
		FString& OutReason)
	{
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("InputAction structure target object is null.");
			return false;
		}

		TargetObject->Modify();
		for (const FInputActionStructurePropertySpec& PropertySpec : PropertySpecs)
		{
			FProperty* Property = nullptr;
			if (!TryResolvePropertyBinding(TargetObject, PropertySpec.PropertyName, Property, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputAction structure property '%s' is invalid. %s"), *PropertySpec.PropertyName, *OutReason);
				return false;
			}

			FPropertyChangedEvent PropertyChangedEvent(Property, EPropertyChangeType::ValueSet);
			TargetObject->PreEditChange(Property);

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(TargetObject);
			if (!TryApplyReflectedPropertyValue(Property, ValuePtr, PropertySpec.CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("Unable to apply InputAction structure property '%s'. %s"), *PropertySpec.PropertyName, *OutReason);
				return false;
			}

			TargetObject->PostEditChangeProperty(PropertyChangedEvent);
		}

		return true;
	}

	bool TryApplyStructureSteps(
		UInputAction* InputAction,
		const TArray<FUnrealAssistantInputActionStructureStep>& StructureSteps,
		FString& OutReason)
	{
		if (InputAction == nullptr)
		{
			OutReason = TEXT("InputAction is null.");
			return false;
		}

		InputAction->Modify();
		InputAction->PreEditChange(nullptr);

		for (const FUnrealAssistantInputActionStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("InputAction structure step is missing route metadata.");
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case EInputActionStructureKind::Triggers:
			{
				TArray<TObjectPtr<UInputTrigger>> NewTriggers;
				NewTriggers.Reserve(Step.Entries.Num());
				for (const FInputActionStructureEntryDefinition& Entry : Step.Entries)
				{
					if (Entry.EntryClass == nullptr || !Entry.EntryClass->IsChildOf(UInputTrigger::StaticClass()))
					{
						OutReason = FString::Printf(TEXT("InputAction exact /triggers entry class '%s' is invalid."), *Entry.EntryClassPath);
						return false;
					}

					UInputTrigger* Trigger = NewObject<UInputTrigger>(InputAction, Entry.EntryClass, NAME_None, RF_Transactional);
					if (Trigger == nullptr)
					{
						OutReason = FString::Printf(TEXT("Failed to create trigger object of class '%s'."), *Entry.EntryClassPath);
						return false;
					}

					if (!TryApplyStructurePropertySpecs(Trigger, Entry.PropertySpecs, OutReason))
					{
						OutReason = FString::Printf(TEXT("InputAction exact /triggers apply failed for class '%s'. %s"), *Entry.EntryClassPath, *OutReason);
						return false;
					}

					NewTriggers.Add(Trigger);
				}

				InputAction->Triggers = MoveTemp(NewTriggers);
				break;
			}

			case EInputActionStructureKind::Modifiers:
			{
				TArray<TObjectPtr<UInputModifier>> NewModifiers;
				NewModifiers.Reserve(Step.Entries.Num());
				for (const FInputActionStructureEntryDefinition& Entry : Step.Entries)
				{
					if (Entry.EntryClass == nullptr || !Entry.EntryClass->IsChildOf(UInputModifier::StaticClass()))
					{
						OutReason = FString::Printf(TEXT("InputAction exact /modifiers entry class '%s' is invalid."), *Entry.EntryClassPath);
						return false;
					}

					UInputModifier* Modifier = NewObject<UInputModifier>(InputAction, Entry.EntryClass, NAME_None, RF_Transactional);
					if (Modifier == nullptr)
					{
						OutReason = FString::Printf(TEXT("Failed to create modifier object of class '%s'."), *Entry.EntryClassPath);
						return false;
					}

					if (!TryApplyStructurePropertySpecs(Modifier, Entry.PropertySpecs, OutReason))
					{
						OutReason = FString::Printf(TEXT("InputAction exact /modifiers apply failed for class '%s'. %s"), *Entry.EntryClassPath, *OutReason);
						return false;
					}

					NewModifiers.Add(Modifier);
				}

				InputAction->Modifiers = MoveTemp(NewModifiers);
				break;
			}

			default:
				OutReason = TEXT("Unsupported InputAction structure route kind.");
				return false;
			}
		}

		InputAction->PostEditChange();
		InputAction->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UInputAction* InputAction,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputAction, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantInputActionPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, InputAction, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantInputActionPatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputAction assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save InputAction assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective InputAction changes were planned."));
			return true;
		}

		const bool bNeedsDefaultsApply = HasDefaultsRouteSteps(PatchSteps);
		FDesiredInputActionState DesiredState;
		if (bNeedsDefaultsApply)
		{
			FString DesiredStateReason;
			if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
			{
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
				return false;
			}
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		if (bNeedsDefaultsApply)
		{
			FString ApplyReason;
			if (!TryApplyDesiredState(InputAction, DesiredState, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
				return false;
			}
		}

		for (const FUnrealAssistantInputActionPatchStep& Step : PatchSteps)
		{
			if (!Step.IsReflectedRoute())
			{
				continue;
			}

			FString ApplyReason;
			if (!TryApplyReflectedStepToLiveInputAction(InputAction, Step, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.ReflectedBinding.RoutePath));
				return false;
			}
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(InputAction, TEXT("InputAction"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputAction auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputAction, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live InputAction result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UInputAction* InputAction,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputAction, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantInputActionStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGenerateStructurePreviewSnapshot(OutResult.BeforeSnapshot, StructureSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview"), InputActionStructurePatchHint));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSteps(StructureSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputAction assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save InputAction assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective InputAction structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(InputAction, StructureSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), InputActionStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(InputAction, TEXT("InputAction"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputAction auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputAction, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(OutResult.AfterSnapshot, StructureSteps))
		{
			OutResult.Warnings.Add(TEXT("Live InputAction structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantInputActionWriter::ExecutePatch(
	const FAssetData& AssetData,
	UInputAction* InputAction,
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
		if (FindStructureRouteSpec(Operation.Path) != nullptr)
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
		OutResult.Errors.Add(MakePatchError(
			TEXT("INVALID_REQUEST"),
			TEXT("InputAction Layer 2 exact /triggers and /modifiers requests must currently be sent separately from InputAction Layer 1 routes under /defaults, /player_mappable_settings/<field>, /triggers/<trigger>/properties/<field>, and /modifiers/<modifier>/properties/<field>."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			InputActionStructurePatchHint));
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, InputAction, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, InputAction, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
