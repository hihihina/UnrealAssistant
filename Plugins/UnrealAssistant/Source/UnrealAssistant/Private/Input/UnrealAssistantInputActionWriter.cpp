#include "Input/UnrealAssistantInputActionWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "InputAction.h"
#include "JsonObjectConverter.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PlayerMappableKeySettings.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* InputActionPatchHint = TEXT("Use export_asset_json first to inspect writable InputAction routes.");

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

	struct FInputActionRouteSpec
	{
		const TCHAR* Path;
		EInputActionFieldKind FieldKind;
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
	return ExecutePatchInternal(AssetData, InputAction, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
