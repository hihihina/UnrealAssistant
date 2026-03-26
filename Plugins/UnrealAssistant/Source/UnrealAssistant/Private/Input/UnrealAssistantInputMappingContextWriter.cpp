#include "Input/UnrealAssistantInputMappingContextWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EnhancedInputLibrary.h"
#include "InputModifiers.h"
#include "InputMappingContext.h"
#include "InputTriggers.h"
#include "JsonObjectConverter.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PlayerMappableKeySettings.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* InputMappingContextPatchHint = TEXT("Use export_asset_json first to inspect writable InputMappingContext routes.");
	constexpr const TCHAR* InputMappingContextStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /mappings block. Do not mix exact InputMappingContext Layer 2 /mappings requests with Layer 1 routes under /defaults, /input_mode_filter/options, or /mappings/<mapping>/...");

	enum class EInputMappingContextFieldKind : uint8
	{
		ContextDescription,
		RegistrationTrackingMode,
		InputModeFilterOptions
	};

	enum class EInputMappingContextReflectedTargetKind : uint8
	{
		None,
		MappingSettingBehavior,
		MappingPlayerMappableSettingsField,
		MappingPlayerMappableDisplayAlias,
		MappingTrigger,
		MappingModifier
	};

	enum class EInputMappingContextStructureKind : uint8
	{
		Mappings
	};

	struct FInputMappingContextRouteSpec
	{
		const TCHAR* Path;
		EInputMappingContextFieldKind FieldKind;
	};

	struct FInputMappingContextStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		EInputMappingContextStructureKind Kind;
	};

	struct FInputMappingContextStructurePropertySpec
	{
		FString PropertyName;
		TSharedPtr<FJsonValue> CanonicalValue;
	};

	struct FInputMappingContextStructureObjectDefinition
	{
		UClass* EntryClass = nullptr;
		FString EntryClassPath;
		TArray<FInputMappingContextStructurePropertySpec> PropertySpecs;
	};

	struct FInputMappingContextStructureMappingDefinition
	{
		const UInputAction* Action = nullptr;
		FString ActionObjectPath;
		FKey Key;
		TSharedPtr<FJsonValue> CanonicalActionValue;
		TSharedPtr<FJsonValue> CanonicalKeyValue;
		TSharedPtr<FJsonValue> CanonicalSettingBehaviorValue;
		bool bHasPlayerMappableSettings = false;
		FInputMappingContextStructureObjectDefinition PlayerMappableKeySettings;
		TArray<FInputMappingContextStructureObjectDefinition> TriggerDefinitions;
		TArray<FInputMappingContextStructureObjectDefinition> ModifierDefinitions;
	};

	struct FResolvedInputMappingContextReflectedBinding
	{
		EInputMappingContextReflectedTargetKind TargetKind = EInputMappingContextReflectedTargetKind::None;
		FString RoutePath;
		FString PropertyName;
		FString SnapshotFieldName;
		FString SnapshotNestedObjectFieldName;
		FString SnapshotCollectionFieldName;
		int32 MappingIndex = INDEX_NONE;
		int32 TargetIndex = INDEX_NONE;
		FString TargetObjectName;
		FProperty* Property = nullptr;
	};

	struct FUnrealAssistantInputMappingContextPatchStep
	{
		const FInputMappingContextRouteSpec* RouteSpec = nullptr;
		FResolvedInputMappingContextReflectedBinding ReflectedBinding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;

		bool IsReflectedRoute() const
		{
			return RouteSpec == nullptr;
		}
	};

	struct FUnrealAssistantInputMappingContextStructureStep
	{
		const FInputMappingContextStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FInputMappingContextStructureMappingDefinition> Mappings;
	};

	struct FDesiredInputMappingContextState
	{
		FString ContextDescription;
		EMappingContextRegistrationTrackingMode RegistrationTrackingMode = EMappingContextRegistrationTrackingMode::Untracked;
		EMappingContextInputModeFilterOptions InputModeFilterOptions = EMappingContextInputModeFilterOptions::UseProjectDefaultQuery;
	};

	const FInputMappingContextRouteSpec InputMappingContextRouteSpecs[] = {
		{ TEXT("/defaults/context_description"), EInputMappingContextFieldKind::ContextDescription },
		{ TEXT("/defaults/registration_tracking_mode"), EInputMappingContextFieldKind::RegistrationTrackingMode },
		{ TEXT("/input_mode_filter/options"), EInputMappingContextFieldKind::InputModeFilterOptions }
	};

	const FInputMappingContextStructureRouteSpec InputMappingContextStructureRouteSpecs[] = {
		{ TEXT("/mappings"), TEXT("mappings"), EInputMappingContextStructureKind::Mappings }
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

	const FInputMappingContextRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FInputMappingContextRouteSpec& Spec : InputMappingContextRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	const FInputMappingContextStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FInputMappingContextStructureRouteSpec& Spec : InputMappingContextStructureRouteSpecs)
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
		const FString& Hint = InputMappingContextPatchHint)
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

	TSharedPtr<FJsonObject> GetMappingEntryObject(const TSharedPtr<FJsonObject>& Snapshot, int32 MappingIndex)
	{
		return GetCollectionEntryObject(Snapshot, TEXT("mappings"), MappingIndex);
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

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FInputMappingContextRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Spec.FieldKind == EInputMappingContextFieldKind::ContextDescription ||
			Spec.FieldKind == EInputMappingContextFieldKind::RegistrationTrackingMode)
		{
			TSharedPtr<FJsonObject> Defaults;
			if (!TryGetObjectField(Snapshot, TEXT("defaults"), Defaults))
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

		TSharedPtr<FJsonObject> InputModeFilter;
		if (!TryGetObjectField(Snapshot, TEXT("input_mode_filter"), InputModeFilter))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = InputModeFilter->Values.Find(TEXT("options")))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetCurrentReflectedValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedInputMappingContextReflectedBinding& Binding)
	{
		const TSharedPtr<FJsonObject> MappingEntry = GetMappingEntryObject(Snapshot, Binding.MappingIndex);
		if (!MappingEntry.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		switch (Binding.TargetKind)
		{
		case EInputMappingContextReflectedTargetKind::MappingSettingBehavior:
		case EInputMappingContextReflectedTargetKind::MappingPlayerMappableDisplayAlias:
			if (const TSharedPtr<FJsonValue>* Value = MappingEntry->Values.Find(Binding.SnapshotFieldName))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}
			return MakeShared<FJsonValueNull>();

		case EInputMappingContextReflectedTargetKind::MappingPlayerMappableSettingsField:
		{
			TSharedPtr<FJsonObject> PlayerMappableSettings;
			if (!TryGetObjectField(MappingEntry, *Binding.SnapshotNestedObjectFieldName, PlayerMappableSettings))
			{
				return MakeShared<FJsonValueNull>();
			}

			if (const TSharedPtr<FJsonValue>* Value = PlayerMappableSettings->Values.Find(Binding.SnapshotFieldName))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(PlayerMappableSettings, Binding.PropertyName);
			if (!PropertyEntry.IsValid())
			{
				return MakeShared<FJsonValueNull>();
			}

			const TSharedPtr<FJsonValue>* Value = PropertyEntry->Values.Find(TEXT("value"));
			return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
		}

		case EInputMappingContextReflectedTargetKind::MappingTrigger:
		case EInputMappingContextReflectedTargetKind::MappingModifier:
		{
			const TSharedPtr<FJsonObject> EntryObject = GetCollectionEntryObject(MappingEntry, Binding.SnapshotCollectionFieldName, Binding.TargetIndex);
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

		default:
			return MakeShared<FJsonValueNull>();
		}
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FInputMappingContextStructureRouteSpec& Spec)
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

	TSharedPtr<FJsonValue> MakeInputKeyJsonValue(const FKey& Key)
	{
		TSharedPtr<FJsonObject> KeyObject = MakeShared<FJsonObject>();
		KeyObject->SetStringField(TEXT("name"), Key.GetFName().ToString());
		KeyObject->SetStringField(TEXT("display_name"), Key.GetDisplayName().ToString());
		KeyObject->SetBoolField(TEXT("is_valid"), Key.IsValid());
		KeyObject->SetBoolField(TEXT("is_modifier_key"), Key.IsModifierKey());
		KeyObject->SetBoolField(TEXT("is_gamepad_key"), Key.IsGamepadKey());
		KeyObject->SetBoolField(TEXT("is_mouse_button"), Key.IsMouseButton());
		KeyObject->SetBoolField(TEXT("is_axis1d"), Key.IsAxis1D());
		KeyObject->SetBoolField(TEXT("is_axis2d"), Key.IsAxis2D());
		KeyObject->SetBoolField(TEXT("is_axis3d"), Key.IsAxis3D());
		return MakeShared<FJsonValueObject>(KeyObject);
	}

	TSharedPtr<FJsonValue> MakePropertySpecArrayJsonValue(const TArray<FInputMappingContextStructurePropertySpec>& PropertySpecs)
	{
		TArray<TSharedPtr<FJsonValue>> PropertyValues;
		PropertyValues.Reserve(PropertySpecs.Num());
		for (const FInputMappingContextStructurePropertySpec& PropertySpec : PropertySpecs)
		{
			TSharedPtr<FJsonObject> PropertyObject = MakeShared<FJsonObject>();
			PropertyObject->SetStringField(TEXT("name"), PropertySpec.PropertyName);
			PropertyObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(PropertySpec.CanonicalValue));
			PropertyValues.Add(MakeShared<FJsonValueObject>(PropertyObject));
		}

		return MakeShared<FJsonValueArray>(PropertyValues);
	}

	TSharedPtr<FJsonValue> MakeObjectDefinitionJsonValue(const FInputMappingContextStructureObjectDefinition& Definition)
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("object_class"), Definition.EntryClassPath);
		Object->SetField(TEXT("properties"), MakePropertySpecArrayJsonValue(Definition.PropertySpecs));
		return MakeShared<FJsonValueObject>(Object);
	}

	TSharedPtr<FJsonValue> MakeStructureEntryArrayJsonValue(const TArray<FInputMappingContextStructureObjectDefinition>& Definitions)
	{
		TArray<TSharedPtr<FJsonValue>> EntryValues;
		EntryValues.Reserve(Definitions.Num());
		for (int32 EntryIndex = 0; EntryIndex < Definitions.Num(); ++EntryIndex)
		{
			TSharedPtr<FJsonObject> EntryObject = MakeShared<FJsonObject>();
			EntryObject->SetNumberField(TEXT("index"), EntryIndex);
			EntryObject->SetStringField(TEXT("object_class"), Definitions[EntryIndex].EntryClassPath);
			EntryObject->SetField(TEXT("properties"), MakePropertySpecArrayJsonValue(Definitions[EntryIndex].PropertySpecs));
			EntryValues.Add(MakeShared<FJsonValueObject>(EntryObject));
		}

		return MakeShared<FJsonValueArray>(EntryValues);
	}

	TSharedPtr<FJsonValue> MakeMappingsArrayJsonValue(const TArray<FInputMappingContextStructureMappingDefinition>& Definitions)
	{
		TArray<TSharedPtr<FJsonValue>> MappingValues;
		MappingValues.Reserve(Definitions.Num());
		for (int32 MappingIndex = 0; MappingIndex < Definitions.Num(); ++MappingIndex)
		{
			const FInputMappingContextStructureMappingDefinition& Definition = Definitions[MappingIndex];
			TSharedPtr<FJsonObject> MappingObject = MakeShared<FJsonObject>();
			MappingObject->SetNumberField(TEXT("index"), MappingIndex);
			MappingObject->SetField(TEXT("action"), UnrealAssistant::Patching::CloneJsonValue(Definition.CanonicalActionValue));
			MappingObject->SetField(TEXT("key"), UnrealAssistant::Patching::CloneJsonValue(Definition.CanonicalKeyValue));
			MappingObject->SetField(TEXT("setting_behavior"), UnrealAssistant::Patching::CloneJsonValue(Definition.CanonicalSettingBehaviorValue));
			MappingObject->SetField(
				TEXT("player_mappable_settings"),
				Definition.bHasPlayerMappableSettings
					? MakeObjectDefinitionJsonValue(Definition.PlayerMappableKeySettings)
					: MakeShared<FJsonValueNull>());
			MappingObject->SetField(TEXT("triggers"), MakeStructureEntryArrayJsonValue(Definition.TriggerDefinitions));
			MappingObject->SetField(TEXT("modifiers"), MakeStructureEntryArrayJsonValue(Definition.ModifierDefinitions));
			MappingValues.Add(MakeShared<FJsonValueObject>(MappingObject));
		}

		return MakeShared<FJsonValueArray>(MappingValues);
	}

	void SortStructurePropertySpecs(TArray<FInputMappingContextStructurePropertySpec>& PropertySpecs)
	{
		Algo::Sort(PropertySpecs, [](const FInputMappingContextStructurePropertySpec& Left, const FInputMappingContextStructurePropertySpec& Right)
		{
			return Left.PropertyName < Right.PropertyName;
		});
	}

	bool ArePropertySpecsEquivalent(
		const TArray<FInputMappingContextStructurePropertySpec>& Left,
		const TArray<FInputMappingContextStructurePropertySpec>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			if (!Left[Index].PropertyName.Equals(Right[Index].PropertyName, ESearchCase::CaseSensitive) ||
				!UnrealAssistant::Patching::AreJsonValuesEqual(Left[Index].CanonicalValue, Right[Index].CanonicalValue))
			{
				return false;
			}
		}

		return true;
	}

	bool AreObjectDefinitionsEquivalent(
		const FInputMappingContextStructureObjectDefinition& Left,
		const FInputMappingContextStructureObjectDefinition& Right)
	{
		return Left.EntryClassPath.Equals(Right.EntryClassPath, ESearchCase::CaseSensitive) &&
			ArePropertySpecsEquivalent(Left.PropertySpecs, Right.PropertySpecs);
	}

	bool AreObjectDefinitionArraysEquivalent(
		const TArray<FInputMappingContextStructureObjectDefinition>& Left,
		const TArray<FInputMappingContextStructureObjectDefinition>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			if (!AreObjectDefinitionsEquivalent(Left[Index], Right[Index]))
			{
				return false;
			}
		}

		return true;
	}

	bool AreMappingDefinitionsEquivalent(
		const TArray<FInputMappingContextStructureMappingDefinition>& Left,
		const TArray<FInputMappingContextStructureMappingDefinition>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			const FInputMappingContextStructureMappingDefinition& LeftMapping = Left[Index];
			const FInputMappingContextStructureMappingDefinition& RightMapping = Right[Index];
			if (!LeftMapping.ActionObjectPath.Equals(RightMapping.ActionObjectPath, ESearchCase::CaseSensitive) ||
				LeftMapping.Key.GetFName() != RightMapping.Key.GetFName() ||
				!UnrealAssistant::Patching::AreJsonValuesEqual(LeftMapping.CanonicalSettingBehaviorValue, RightMapping.CanonicalSettingBehaviorValue) ||
				LeftMapping.bHasPlayerMappableSettings != RightMapping.bHasPlayerMappableSettings)
			{
				return false;
			}

			if (LeftMapping.bHasPlayerMappableSettings &&
				!AreObjectDefinitionsEquivalent(LeftMapping.PlayerMappableKeySettings, RightMapping.PlayerMappableKeySettings))
			{
				return false;
			}

			if (!AreObjectDefinitionArraysEquivalent(LeftMapping.TriggerDefinitions, RightMapping.TriggerDefinitions) ||
				!AreObjectDefinitionArraysEquivalent(LeftMapping.ModifierDefinitions, RightMapping.ModifierDefinitions))
			{
				return false;
			}
		}

		return true;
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

	bool TryResolveStructPropertyBinding(
		const UStruct* Struct,
		const FString& PropertyName,
		FProperty*& OutProperty,
		FString& OutReason)
	{
		OutProperty = nullptr;
		if (Struct == nullptr)
		{
			OutReason = TEXT("Target struct is null.");
			return false;
		}

		OutProperty = Struct->FindPropertyByName(FName(*PropertyName));
		if (OutProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("Property '%s' does not exist on '%s'."), *PropertyName, *Struct->GetPathName());
			return false;
		}

		if (!ShouldPatchProperty(OutProperty))
		{
			OutReason = FString::Printf(TEXT("Property '%s' is not an editable reflected property."), *PropertyName);
			return false;
		}

		return true;
	}

	bool TryResolveObjectPropertyBinding(
		UObject* TargetObject,
		const FString& PropertyName,
		FProperty*& OutProperty,
		FString& OutReason)
	{
		if (TargetObject == nullptr)
		{
			OutProperty = nullptr;
			OutReason = TEXT("Target object is null.");
			return false;
		}

		return TryResolveStructPropertyBinding(TargetObject->GetClass(), PropertyName, OutProperty, OutReason);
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

	UPlayerMappableKeySettings* GetLocalPlayerMappableKeySettings(const FEnhancedActionKeyMapping& Mapping)
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(FEnhancedActionKeyMapping::StaticStruct(), TEXT("PlayerMappableKeySettings"));
		if (Property == nullptr)
		{
			return nullptr;
		}

		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(&Mapping);
		return Cast<UPlayerMappableKeySettings>(Property->GetObjectPropertyValue(ValuePtr));
	}

	bool DoesMappingUseLocalPlayerMappableSettings(const FEnhancedActionKeyMapping& Mapping)
	{
		const UPlayerMappableKeySettings* LocalSettings = GetLocalPlayerMappableKeySettings(Mapping);
		return LocalSettings != nullptr && LocalSettings == Mapping.GetPlayerMappableKeySettings();
	}

	bool TryResolveMappingIndex(
		const UInputMappingContext* InputMappingContext,
		const FString& SelectorToken,
		int32& OutIndex,
		FString& OutReason)
	{
		OutIndex = INDEX_NONE;
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		const FString Selector = DecodeJsonPointerToken(SelectorToken);
		if (Selector.IsEmpty())
		{
			OutReason = TEXT("Mapping selector is empty.");
			return false;
		}

		int32 ParsedIndex = INDEX_NONE;
		if (!LexTryParseString(ParsedIndex, *Selector))
		{
			OutReason = TEXT("InputMappingContext mapping routes must target an existing mappings[] index from export_asset_json.");
			return false;
		}

		if (!InputMappingContext->GetMappings().IsValidIndex(ParsedIndex))
		{
			OutReason = FString::Printf(TEXT("InputMappingContext mapping index '%s' is out of range."), *Selector);
			return false;
		}

		OutIndex = ParsedIndex;
		return true;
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
				OutReason = FString::Printf(TEXT("InputMappingContext object index '%s' is out of range."), *Selector);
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

		OutReason = FString::Printf(TEXT("InputMappingContext object '%s' was not found."), *Selector);
		return false;
	}

	bool TryResolveMappingSettingBehaviorRoute(
		UInputMappingContext* InputMappingContext,
		const TArray<FString>& Tokens,
		const FString& NormalizedPath,
		FResolvedInputMappingContextReflectedBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (Tokens.Num() != 3 || !Tokens[2].Equals(TEXT("setting_behavior"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("InputMappingContext setting_behavior routes must be shaped like /mappings/<mapping>/setting_behavior.");
			return false;
		}

		int32 MappingIndex = INDEX_NONE;
		if (!TryResolveMappingIndex(InputMappingContext, Tokens[1], MappingIndex, OutReason))
		{
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolveStructPropertyBinding(FEnhancedActionKeyMapping::StaticStruct(), TEXT("SettingBehavior"), Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EInputMappingContextReflectedTargetKind::MappingSettingBehavior;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = TEXT("SettingBehavior");
		OutBinding.SnapshotFieldName = TEXT("setting_behavior");
		OutBinding.MappingIndex = MappingIndex;
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveMappingPlayerMappableRoute(
		UInputMappingContext* InputMappingContext,
		const TArray<FString>& Tokens,
		const FString& NormalizedPath,
		FResolvedInputMappingContextReflectedBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		int32 MappingIndex = INDEX_NONE;
		if (!TryResolveMappingIndex(InputMappingContext, Tokens[1], MappingIndex, OutReason))
		{
			return false;
		}

		const FEnhancedActionKeyMapping& Mapping = InputMappingContext->GetMappings()[MappingIndex];
		UPlayerMappableKeySettings* LocalSettings = GetLocalPlayerMappableKeySettings(Mapping);
		if (LocalSettings == nullptr)
		{
			OutReason = TEXT("This mapping has no local player_mappable_settings override. Creating one is a structural edit and remains layer 2.");
			return false;
		}

		bool bAliasRoute = false;
		FString FieldToken;
		if (Tokens.Num() == 3)
		{
			if (!Tokens[2].Equals(TEXT("display_name"), ESearchCase::CaseSensitive) &&
				!Tokens[2].Equals(TEXT("display_category"), ESearchCase::CaseSensitive))
			{
				OutReason = TEXT("Writable direct mapping aliases are /display_name and /display_category.");
				return false;
			}

			if (!DoesMappingUseLocalPlayerMappableSettings(Mapping))
			{
				OutReason = TEXT("This mapping's effective display fields do not currently come from its local player_mappable_settings override. Edit /player_mappable_settings/<field> directly or switch setting_behavior first.");
				return false;
			}

			bAliasRoute = true;
			FieldToken = Tokens[2];
		}
		else if (Tokens.Num() == 4 && Tokens[2].Equals(TEXT("player_mappable_settings"), ESearchCase::CaseSensitive))
		{
			FieldToken = Tokens[3];
		}
		else
		{
			OutReason = TEXT("InputMappingContext player_mappable routes must be shaped like /mappings/<mapping>/display_name, /mappings/<mapping>/display_category, or /mappings/<mapping>/player_mappable_settings/<field>.");
			return false;
		}

		FString PropertyName;
		FString SnapshotFieldName;
		if (!TryResolvePlayerMappableAlias(FieldToken, PropertyName, SnapshotFieldName))
		{
			OutReason = TEXT("Writable player_mappable_settings fields are mapping_name, display_name, display_category, metadata, and supported_key_profile_ids.");
			return false;
		}

		if (bAliasRoute &&
			!SnapshotFieldName.Equals(TEXT("display_name"), ESearchCase::CaseSensitive) &&
			!SnapshotFieldName.Equals(TEXT("display_category"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Only display_name and display_category are exposed as direct mapping aliases.");
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolveObjectPropertyBinding(LocalSettings, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = bAliasRoute
			? EInputMappingContextReflectedTargetKind::MappingPlayerMappableDisplayAlias
			: EInputMappingContextReflectedTargetKind::MappingPlayerMappableSettingsField;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.SnapshotFieldName = SnapshotFieldName;
		OutBinding.SnapshotNestedObjectFieldName = TEXT("player_mappable_settings");
		OutBinding.MappingIndex = MappingIndex;
		OutBinding.TargetObjectName = LocalSettings->GetName();
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveMappingCollectionRoute(
		UInputMappingContext* InputMappingContext,
		const TArray<FString>& Tokens,
		const FString& NormalizedPath,
		const bool bResolveTrigger,
		FResolvedInputMappingContextReflectedBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		if (Tokens.Num() != 6 || !Tokens[4].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("InputMappingContext trigger/modifier routes must be shaped like /mappings/<mapping>/triggers/<indexOrObjectName>/properties/<field> or /mappings/<mapping>/modifiers/<indexOrObjectName>/properties/<field>.");
			return false;
		}

		const TCHAR* ExpectedRoot = bResolveTrigger ? TEXT("triggers") : TEXT("modifiers");
		if (!Tokens[2].Equals(ExpectedRoot, ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("InputMappingContext trigger/modifier routes must target /properties/<field> on an existing mapping trigger or modifier.");
			return false;
		}

		const FString PropertyName = DecodeJsonPointerToken(Tokens[5]);
		if (PropertyName.IsEmpty())
		{
			OutReason = TEXT("InputMappingContext reflected property name is empty.");
			return false;
		}

		int32 MappingIndex = INDEX_NONE;
		if (!TryResolveMappingIndex(InputMappingContext, Tokens[1], MappingIndex, OutReason))
		{
			return false;
		}

		const FEnhancedActionKeyMapping& Mapping = InputMappingContext->GetMappings()[MappingIndex];
		int32 TargetIndex = INDEX_NONE;
		FString TargetObjectName;
		UObject* TargetObject = nullptr;
		if (bResolveTrigger)
		{
			UInputTrigger* Trigger = nullptr;
			if (!TryResolveObjectIndex(Mapping.Triggers, Tokens[3], TargetIndex, TargetObjectName, Trigger, OutReason))
			{
				return false;
			}
			TargetObject = Trigger;
		}
		else
		{
			UInputModifier* Modifier = nullptr;
			if (!TryResolveObjectIndex(Mapping.Modifiers, Tokens[3], TargetIndex, TargetObjectName, Modifier, OutReason))
			{
				return false;
			}
			TargetObject = Modifier;
		}

		FProperty* Property = nullptr;
		if (!TryResolveObjectPropertyBinding(TargetObject, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = bResolveTrigger
			? EInputMappingContextReflectedTargetKind::MappingTrigger
			: EInputMappingContextReflectedTargetKind::MappingModifier;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.SnapshotCollectionFieldName = bResolveTrigger ? TEXT("triggers") : TEXT("modifiers");
		OutBinding.MappingIndex = MappingIndex;
		OutBinding.TargetIndex = TargetIndex;
		OutBinding.TargetObjectName = MoveTemp(TargetObjectName);
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveReflectedRoute(
		UInputMappingContext* InputMappingContext,
		const FString& Path,
		FResolvedInputMappingContextReflectedBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.IsEmpty() || !Tokens[0].Equals(TEXT("mappings"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Writable InputMappingContext mapping routes must begin with /mappings.");
			return false;
		}

		if (Tokens.Num() == 3 && Tokens[2].Equals(TEXT("setting_behavior"), ESearchCase::CaseSensitive))
		{
			return TryResolveMappingSettingBehaviorRoute(InputMappingContext, Tokens, NormalizedPath, OutBinding, OutReason);
		}

		if ((Tokens.Num() == 3 &&
				(Tokens[2].Equals(TEXT("display_name"), ESearchCase::CaseSensitive) ||
				 Tokens[2].Equals(TEXT("display_category"), ESearchCase::CaseSensitive))) ||
			(Tokens.Num() == 4 && Tokens[2].Equals(TEXT("player_mappable_settings"), ESearchCase::CaseSensitive)))
		{
			return TryResolveMappingPlayerMappableRoute(InputMappingContext, Tokens, NormalizedPath, OutBinding, OutReason);
		}

		if (Tokens.Num() == 6 && Tokens[2].Equals(TEXT("triggers"), ESearchCase::CaseSensitive))
		{
			return TryResolveMappingCollectionRoute(InputMappingContext, Tokens, NormalizedPath, true, OutBinding, OutReason);
		}

		if (Tokens.Num() == 6 && Tokens[2].Equals(TEXT("modifiers"), ESearchCase::CaseSensitive))
		{
			return TryResolveMappingCollectionRoute(InputMappingContext, Tokens, NormalizedPath, false, OutBinding, OutReason);
		}

		OutReason = TEXT("InputMappingContext route is not currently writable. Supported mapping routes are setting_behavior, direct display aliases, player_mappable_settings fields, and existing trigger/modifier properties.");
		return false;
	}

	bool TryCanonicalizeValue(
		const FInputMappingContextRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case EInputMappingContextFieldKind::ContextDescription:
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
		case EInputMappingContextFieldKind::RegistrationTrackingMode:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a registration tracking mode string.");
				return false;
			}

			EMappingContextRegistrationTrackingMode EnumValue = EMappingContextRegistrationTrackingMode::Untracked;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Registration tracking mode '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case EInputMappingContextFieldKind::InputModeFilterOptions:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an input mode filter option string.");
				return false;
			}

			EMappingContextInputModeFilterOptions EnumValue = EMappingContextInputModeFilterOptions::UseProjectDefaultQuery;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Input mode filter option '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported InputMappingContext patch field.");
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

	bool TryResolveInstancedObjectClass(
		const FString& InputClassPath,
		const UClass* RequiredBaseClass,
		const TCHAR* ContextLabel,
		UClass* DefaultClass,
		UClass*& OutClass,
		FString& OutReason)
	{
		OutClass = nullptr;

		FString ClassPath = InputClassPath;
		ClassPath.TrimStartAndEndInline();
		if (ClassPath.IsEmpty())
		{
			if (DefaultClass == nullptr)
			{
				OutReason = FString::Printf(TEXT("%s requires a non-empty object_class."), ContextLabel);
				return false;
			}

			OutClass = DefaultClass;
			return true;
		}

		UClass* LoadedClass = FindObject<UClass>(nullptr, *ClassPath);
		if (LoadedClass == nullptr)
		{
			LoadedClass = LoadObject<UClass>(nullptr, *ClassPath);
		}

		if (LoadedClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("%s could not load object_class '%s'."), ContextLabel, *ClassPath);
			return false;
		}

		if (RequiredBaseClass != nullptr && !LoadedClass->IsChildOf(RequiredBaseClass))
		{
			OutReason = FString::Printf(TEXT("%s object_class '%s' is not derived from '%s'."), ContextLabel, *ClassPath, *RequiredBaseClass->GetPathName());
			return false;
		}

		if (LoadedClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			OutReason = FString::Printf(TEXT("%s object_class '%s' is abstract or deprecated and cannot be instantiated."), ContextLabel, *ClassPath);
			return false;
		}

		OutClass = LoadedClass;
		return true;
	}

	bool TryBuildObjectPropertySpecsFromArray(
		UClass* EntryClass,
		const TArray<TSharedPtr<FJsonValue>>& PropertiesArray,
		TArray<FInputMappingContextStructurePropertySpec>& OutPropertySpecs,
		FString& OutReason)
	{
		OutPropertySpecs.Reset();
		if (EntryClass == nullptr)
		{
			OutReason = TEXT("Structure entry class is null.");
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
				OutReason = FString::Printf(TEXT("Structure property entry at index %d must be an object with name and value."), PropertyIndex);
				return false;
			}

			const TSharedPtr<FJsonObject> PropertyObject = PropertyValue->AsObject();
			if (!PropertyObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("Structure property entry at index %d is invalid."), PropertyIndex);
				return false;
			}

			FString PropertyName;
			if (!PropertyObject->TryGetStringField(TEXT("name"), PropertyName))
			{
				OutReason = FString::Printf(TEXT("Structure property entry at index %d is missing name."), PropertyIndex);
				return false;
			}

			PropertyName.TrimStartAndEndInline();
			if (PropertyName.IsEmpty())
			{
				OutReason = FString::Printf(TEXT("Structure property entry at index %d has an empty name."), PropertyIndex);
				return false;
			}

			const FString PropertyNameKey = PropertyName.ToLower();
			if (SeenPropertyNames.Contains(PropertyNameKey))
			{
				OutReason = FString::Printf(TEXT("Structure property '%s' is duplicated."), *PropertyName);
				return false;
			}
			SeenPropertyNames.Add(PropertyNameKey);

			const TSharedPtr<FJsonValue>* PropertyJsonValue = PropertyObject->Values.Find(TEXT("value"));
			if (PropertyJsonValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Structure property '%s' is missing value."), *PropertyName);
				return false;
			}

			FProperty* Property = nullptr;
			if (!TryResolveObjectPropertyBinding(TemplateObject, PropertyName, Property, OutReason))
			{
				OutReason = FString::Printf(TEXT("Structure property '%s' is invalid. %s"), *PropertyName, *OutReason);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizeReflectedPropertyValue(Property, *PropertyJsonValue, CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("Structure property '%s' has an invalid value. %s"), *PropertyName, *OutReason);
				return false;
			}

			FInputMappingContextStructurePropertySpec& PropertySpec = OutPropertySpecs.AddDefaulted_GetRef();
			PropertySpec.PropertyName = PropertyName;
			PropertySpec.CanonicalValue = CanonicalValue;
		}

		SortStructurePropertySpecs(OutPropertySpecs);
		return true;
	}

	bool TryBuildObjectPropertySpecsFromObject(
		UClass* EntryClass,
		const TSharedPtr<FJsonObject>& PropertiesObject,
		TArray<FInputMappingContextStructurePropertySpec>& OutPropertySpecs,
		FString& OutReason)
	{
		OutPropertySpecs.Reset();
		if (EntryClass == nullptr)
		{
			OutReason = TEXT("Structure entry class is null.");
			return false;
		}

		if (!PropertiesObject.IsValid())
		{
			OutReason = TEXT("Structure properties object is invalid.");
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
				OutReason = TEXT("Structure properties include an empty property name.");
				return false;
			}

			const FString PropertyNameKey = PropertyName.ToLower();
			if (SeenPropertyNames.Contains(PropertyNameKey))
			{
				OutReason = FString::Printf(TEXT("Structure property '%s' is duplicated."), *PropertyName);
				return false;
			}
			SeenPropertyNames.Add(PropertyNameKey);

			FProperty* Property = nullptr;
			if (!TryResolveObjectPropertyBinding(TemplateObject, PropertyName, Property, OutReason))
			{
				OutReason = FString::Printf(TEXT("Structure property '%s' is invalid. %s"), *PropertyName, *OutReason);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizeReflectedPropertyValue(Property, Entry.Value, CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("Structure property '%s' has an invalid value. %s"), *PropertyName, *OutReason);
				return false;
			}

			FInputMappingContextStructurePropertySpec& PropertySpec = OutPropertySpecs.AddDefaulted_GetRef();
			PropertySpec.PropertyName = PropertyName;
			PropertySpec.CanonicalValue = CanonicalValue;
		}

		SortStructurePropertySpecs(OutPropertySpecs);
		return true;
	}

	bool TryBuildObjectPropertySpecs(
		UClass* EntryClass,
		const TSharedPtr<FJsonValue>& PropertiesValue,
		TArray<FInputMappingContextStructurePropertySpec>& OutPropertySpecs,
		FString& OutReason)
	{
		OutPropertySpecs.Reset();
		if (!PropertiesValue.IsValid() || PropertiesValue->Type == EJson::Null || PropertiesValue->Type == EJson::None)
		{
			return true;
		}

		if (PropertiesValue->Type == EJson::Array)
		{
			return TryBuildObjectPropertySpecsFromArray(EntryClass, PropertiesValue->AsArray(), OutPropertySpecs, OutReason);
		}

		if (PropertiesValue->Type == EJson::Object)
		{
			return TryBuildObjectPropertySpecsFromObject(EntryClass, PropertiesValue->AsObject(), OutPropertySpecs, OutReason);
		}

		OutReason = TEXT("Structure entry properties must be an array or object.");
		return false;
	}

	bool TryBuildStructureObjectDefinition(
		const TSharedPtr<FJsonObject>& EntryObject,
		const UClass* RequiredBaseClass,
		const TCHAR* ContextLabel,
		UClass* DefaultClass,
		FInputMappingContextStructureObjectDefinition& OutDefinition,
		FString& OutReason)
	{
		OutDefinition = {};
		if (!EntryObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("%s entry must be an object."), ContextLabel);
			return false;
		}

		FString ClassPath;
		EntryObject->TryGetStringField(TEXT("object_class"), ClassPath);
		if (!TryResolveInstancedObjectClass(ClassPath, RequiredBaseClass, ContextLabel, DefaultClass, OutDefinition.EntryClass, OutReason))
		{
			return false;
		}
		OutDefinition.EntryClassPath = OutDefinition.EntryClass->GetPathName();

		const TSharedPtr<FJsonValue>* PropertiesValue = EntryObject->Values.Find(TEXT("properties"));
		if (PropertiesValue != nullptr)
		{
			if (!TryBuildObjectPropertySpecs(OutDefinition.EntryClass, *PropertiesValue, OutDefinition.PropertySpecs, OutReason))
			{
				return false;
			}
		}
		else
		{
			if (!TryBuildObjectPropertySpecsFromObject(OutDefinition.EntryClass, EntryObject, OutDefinition.PropertySpecs, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryBuildStructureObjectDefinitionsFromValue(
		const TSharedPtr<FJsonValue>& InputValue,
		const UClass* RequiredBaseClass,
		const TCHAR* ContextLabel,
		TArray<FInputMappingContextStructureObjectDefinition>& OutDefinitions,
		FString& OutReason)
	{
		OutDefinitions.Reset();
		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = FString::Printf(TEXT("%s requires an array value."), ContextLabel);
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& EntryValues = InputValue->AsArray();
		OutDefinitions.Reserve(EntryValues.Num());
		for (int32 EntryIndex = 0; EntryIndex < EntryValues.Num(); ++EntryIndex)
		{
			const TSharedPtr<FJsonValue>& EntryValue = EntryValues[EntryIndex];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("%s entry at index %d must be an object."), ContextLabel, EntryIndex);
				return false;
			}

			FInputMappingContextStructureObjectDefinition& Definition = OutDefinitions.AddDefaulted_GetRef();
			if (!TryBuildStructureObjectDefinition(EntryValue->AsObject(), RequiredBaseClass, ContextLabel, nullptr, Definition, OutReason))
			{
				OutReason = FString::Printf(TEXT("%s entry at index %d is invalid. %s"), ContextLabel, EntryIndex, *OutReason);
				return false;
			}
		}

		return true;
	}

	bool TryParseInputKeyValue(
		const TSharedPtr<FJsonValue>& InputValue,
		FKey& OutKey,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutKey = EKeys::Invalid;
		OutCanonicalValue.Reset();
		if (!InputValue.IsValid() || InputValue->Type == EJson::Null || InputValue->Type == EJson::None)
		{
			OutReason = TEXT("InputMappingContext exact /mappings requires each entry to include a non-null key.");
			return false;
		}

		FString KeyName;
		if (InputValue->Type == EJson::String)
		{
			KeyName = InputValue->AsString();
		}
		else if (InputValue->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> KeyObject = InputValue->AsObject();
			if (!KeyObject.IsValid() || !KeyObject->TryGetStringField(TEXT("name"), KeyName))
			{
				OutReason = TEXT("InputMappingContext exact /mappings key objects must include a non-empty 'name'.");
				return false;
			}
		}
		else
		{
			OutReason = TEXT("InputMappingContext exact /mappings key values must be a string or exported key object.");
			return false;
		}

		KeyName.TrimStartAndEndInline();
		OutKey = FKey(FName(*KeyName));
		if (!OutKey.IsValid())
		{
			OutReason = FString::Printf(TEXT("InputMappingContext exact /mappings key '%s' is not a valid Unreal input key."), *KeyName);
			return false;
		}

		OutCanonicalValue = MakeInputKeyJsonValue(OutKey);
		return true;
	}

	bool TryParseInputActionReference(
		const TSharedPtr<FJsonValue>& InputValue,
		const UInputAction*& OutAction,
		FString& OutObjectPath,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		bool bAllowNull,
		FString& OutReason)
	{
		OutAction = nullptr;
		OutObjectPath.Reset();
		OutCanonicalValue.Reset();

		FString ReferencePath;
		bool bExplicitNull = false;
		if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
		{
			return false;
		}

		if (bExplicitNull || ReferencePath.IsEmpty())
		{
			if (!bAllowNull)
			{
				OutReason = TEXT("InputMappingContext exact /mappings requires each entry to include a non-null action reference.");
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueNull>();
			return true;
		}

		UObject* LoadedObject = nullptr;
		if (!TryLoadReferencedObject(ReferencePath, UInputAction::StaticClass(), LoadedObject, OutReason))
		{
			return false;
		}

		OutAction = Cast<UInputAction>(LoadedObject);
		if (OutAction == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced action '%s' is not an InputAction."), *ReferencePath);
			return false;
		}

		OutObjectPath = OutAction->GetPathName();
		OutCanonicalValue = MakeObjectReferenceJsonValue(LoadedObject, ReferencePath);
		return true;
	}

	bool TryBuildMappingDefinitionFromObject(
		const TSharedPtr<FJsonObject>& MappingObject,
		FInputMappingContextStructureMappingDefinition& OutDefinition,
		bool bAllowNullAction,
		FString& OutReason)
	{
		OutDefinition = {};
		if (!MappingObject.IsValid())
		{
			OutReason = TEXT("InputMappingContext exact /mappings entries must be objects.");
			return false;
		}

		const TSharedPtr<FJsonValue>* ActionValue = MappingObject->Values.Find(TEXT("action"));
		if (ActionValue == nullptr ||
			!TryParseInputActionReference(*ActionValue, OutDefinition.Action, OutDefinition.ActionObjectPath, OutDefinition.CanonicalActionValue, bAllowNullAction, OutReason))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* KeyValue = MappingObject->Values.Find(TEXT("key"));
		if (KeyValue == nullptr ||
			!TryParseInputKeyValue(*KeyValue, OutDefinition.Key, OutDefinition.CanonicalKeyValue, OutReason))
		{
			if (KeyValue == nullptr)
			{
				OutReason = TEXT("InputMappingContext exact /mappings requires each entry to include key.");
			}
			return false;
		}

		FProperty* SettingBehaviorProperty = nullptr;
		if (!TryResolveStructPropertyBinding(FEnhancedActionKeyMapping::StaticStruct(), TEXT("SettingBehavior"), SettingBehaviorProperty, OutReason))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* SettingBehaviorValue = MappingObject->Values.Find(TEXT("setting_behavior"));
		if (SettingBehaviorValue == nullptr)
		{
			OutReason = TEXT("InputMappingContext exact /mappings requires each entry to include setting_behavior.");
			return false;
		}

		if (!TryCanonicalizeReflectedPropertyValue(SettingBehaviorProperty, *SettingBehaviorValue, OutDefinition.CanonicalSettingBehaviorValue, OutReason))
		{
			OutReason = FString::Printf(TEXT("InputMappingContext exact /mappings setting_behavior is invalid. %s"), *OutReason);
			return false;
		}

		const TSharedPtr<FJsonValue>* PlayerMappableSettingsValue = MappingObject->Values.Find(TEXT("player_mappable_settings"));
		if (PlayerMappableSettingsValue != nullptr &&
			PlayerMappableSettingsValue->IsValid() &&
			(*PlayerMappableSettingsValue)->Type != EJson::Null &&
			(*PlayerMappableSettingsValue)->Type != EJson::None)
		{
			if ((*PlayerMappableSettingsValue)->Type != EJson::Object)
			{
				OutReason = TEXT("InputMappingContext exact /mappings player_mappable_settings must be null or an object.");
				return false;
			}

			OutDefinition.bHasPlayerMappableSettings = true;
			if (!TryBuildStructureObjectDefinition(
				(*PlayerMappableSettingsValue)->AsObject(),
				UPlayerMappableKeySettings::StaticClass(),
				TEXT("InputMappingContext exact /mappings player_mappable_settings"),
				UPlayerMappableKeySettings::StaticClass(),
				OutDefinition.PlayerMappableKeySettings,
				OutReason))
			{
				return false;
			}
		}

		const TSharedPtr<FJsonValue>* TriggersValue = MappingObject->Values.Find(TEXT("triggers"));
		if (TriggersValue == nullptr)
		{
			OutReason = TEXT("InputMappingContext exact /mappings requires each entry to include triggers.");
			return false;
		}

		if (!TryBuildStructureObjectDefinitionsFromValue(
			*TriggersValue,
			UInputTrigger::StaticClass(),
			TEXT("InputMappingContext exact /mappings triggers"),
			OutDefinition.TriggerDefinitions,
			OutReason))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* ModifiersValue = MappingObject->Values.Find(TEXT("modifiers"));
		if (ModifiersValue == nullptr)
		{
			OutReason = TEXT("InputMappingContext exact /mappings requires each entry to include modifiers.");
			return false;
		}

		if (!TryBuildStructureObjectDefinitionsFromValue(
			*ModifiersValue,
			UInputModifier::StaticClass(),
			TEXT("InputMappingContext exact /mappings modifiers"),
			OutDefinition.ModifierDefinitions,
			OutReason))
		{
			return false;
		}

		return true;
	}

	bool TryBuildMappingDefinitionsFromValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FInputMappingContextStructureMappingDefinition>& OutDefinitions,
		FString& OutReason,
		bool bAllowNullAction = false)
	{
		OutDefinitions.Reset();
		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("InputMappingContext exact /mappings requires an array value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& MappingValues = InputValue->AsArray();
		OutDefinitions.Reserve(MappingValues.Num());
		for (int32 MappingIndex = 0; MappingIndex < MappingValues.Num(); ++MappingIndex)
		{
			const TSharedPtr<FJsonValue>& MappingValue = MappingValues[MappingIndex];
			if (!MappingValue.IsValid() || MappingValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("InputMappingContext exact /mappings entry at index %d must be an object."), MappingIndex);
				return false;
			}

			FInputMappingContextStructureMappingDefinition& Definition = OutDefinitions.AddDefaulted_GetRef();
			if (!TryBuildMappingDefinitionFromObject(MappingValue->AsObject(), Definition, bAllowNullAction, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext exact /mappings entry at index %d is invalid. %s"), MappingIndex, *OutReason);
				return false;
			}
		}

		return true;
	}

	bool TryReadMappingDefinitionsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& SnapshotValue,
		TArray<FInputMappingContextStructureMappingDefinition>& OutDefinitions)
	{
		OutDefinitions.Reset();
		if (!SnapshotValue.IsValid() || SnapshotValue->Type == EJson::Null || SnapshotValue->Type == EJson::None)
		{
			return true;
		}

		FString ParseReason;
		return TryBuildMappingDefinitionsFromValue(SnapshotValue, OutDefinitions, ParseReason, true);
	}

	void BuildStructureDiffFromSteps(
		const TArray<FUnrealAssistantInputMappingContextStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantInputMappingContextStructureStep& Step : Steps)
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
		const TArray<FUnrealAssistantInputMappingContextStructureStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("InputMappingContext structure preview snapshot is invalid.");
			return false;
		}

		for (const FUnrealAssistantInputMappingContextStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("InputMappingContext structure preview step is missing route metadata.");
				return false;
			}

			OutPreviewSnapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantInputMappingContextStructureStep>& OutSteps,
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
					FString::Printf(TEXT("InputMappingContext structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputMappingContextStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("InputMappingContext structure patch path '%s' appears multiple times in one request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputMappingContextStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FInputMappingContextStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("InputMappingContext structure routes currently support only exact /mappings."),
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputMappingContextStructurePatchHint));
				return false;
			}

			FUnrealAssistantInputMappingContextStructureStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryBuildMappingDefinitionsFromValue(Operation.Value, Step.Mappings, ParseReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ParseReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					InputMappingContextStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeMappingsArrayJsonValue(Step.Mappings);

			TArray<FInputMappingContextStructureMappingDefinition> CurrentDefinitions;
			if (TryReadMappingDefinitionsFromSnapshotValue(Step.OldValue, CurrentDefinitions) &&
				AreMappingDefinitionsEquivalent(CurrentDefinitions, Step.Mappings))
			{
				OutWarnings.Add(TEXT("Patch '/mappings' does not change the current InputMappingContext structure block and was skipped."));
				OutSteps.Pop();
				continue;
			}
		}

		return true;
	}

	TSharedPtr<FJsonObject> MakeEmptyQueryObject()
	{
		TSharedPtr<FJsonObject> EmptyQuery = MakeShared<FJsonObject>();
		EmptyQuery->SetBoolField(TEXT("is_empty"), true);
		EmptyQuery->SetStringField(TEXT("description"), FString());
		EmptyQuery->SetArrayField(TEXT("tags"), {});
		return EmptyQuery;
	}

	bool TryApplyPreviewReflectedValue(
		const TSharedPtr<FJsonObject>& PreviewSnapshot,
		const FResolvedInputMappingContextReflectedBinding& Binding,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		if (!PreviewSnapshot.IsValid())
		{
			OutReason = TEXT("InputMappingContext preview snapshot is invalid.");
			return false;
		}

		const TSharedPtr<FJsonObject> MappingEntry = GetMappingEntryObject(PreviewSnapshot, Binding.MappingIndex);
		if (!MappingEntry.IsValid())
		{
			OutReason = FString::Printf(TEXT("InputMappingContext preview snapshot is missing mappings entry %d."), Binding.MappingIndex);
			return false;
		}

		if (Binding.TargetKind == EInputMappingContextReflectedTargetKind::MappingSettingBehavior)
		{
			MappingEntry->SetField(Binding.SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		if (Binding.TargetKind == EInputMappingContextReflectedTargetKind::MappingPlayerMappableSettingsField ||
			Binding.TargetKind == EInputMappingContextReflectedTargetKind::MappingPlayerMappableDisplayAlias)
		{
			TSharedPtr<FJsonObject> PlayerMappableSettings;
			if (!TryGetObjectField(MappingEntry, *Binding.SnapshotNestedObjectFieldName, PlayerMappableSettings))
			{
				OutReason = TEXT("InputMappingContext preview snapshot is missing mapping player_mappable_settings.");
				return false;
			}

			PlayerMappableSettings->SetField(Binding.SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(NewValue));

			const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(PlayerMappableSettings, Binding.PropertyName);
			if (!PropertyEntry.IsValid())
			{
				OutReason = FString::Printf(TEXT("InputMappingContext preview snapshot is missing player_mappable_settings property '%s'."), *Binding.PropertyName);
				return false;
			}

			PropertyEntry->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));

			if (Binding.TargetKind == EInputMappingContextReflectedTargetKind::MappingPlayerMappableDisplayAlias)
			{
				MappingEntry->SetField(Binding.SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(NewValue));
			}

			return true;
		}

		const TSharedPtr<FJsonObject> EntryObject = GetCollectionEntryObject(MappingEntry, Binding.SnapshotCollectionFieldName, Binding.TargetIndex);
		if (!EntryObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("InputMappingContext preview snapshot is missing %s entry %d."), *Binding.SnapshotCollectionFieldName, Binding.TargetIndex);
			return false;
		}

		const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(EntryObject, Binding.PropertyName);
		if (!PropertyEntry.IsValid())
		{
			OutReason = FString::Printf(TEXT("InputMappingContext preview snapshot is missing %s property '%s'."), *Binding.SnapshotCollectionFieldName, *Binding.PropertyName);
			return false;
		}

		PropertyEntry->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));
		return true;
	}

	bool TryApplyDerivedPreviewState(const TSharedPtr<FJsonObject>& PreviewSnapshot, FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		TSharedPtr<FJsonObject> InputModeFilter;
		if (!TryGetObjectField(PreviewSnapshot, TEXT("defaults"), Defaults) ||
			!TryGetObjectField(PreviewSnapshot, TEXT("input_mode_filter"), InputModeFilter))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing defaults or input_mode_filter.");
			return false;
		}

		FString OptionsName;
		if (!InputModeFilter->TryGetStringField(TEXT("options"), OptionsName))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing input_mode_filter.options.");
			return false;
		}

		EMappingContextInputModeFilterOptions FilterOptions = EMappingContextInputModeFilterOptions::UseProjectDefaultQuery;
		FString CanonicalName;
		if (!TryResolveEnumValueByName(OptionsName, FilterOptions, CanonicalName))
		{
			OutReason = TEXT("InputMappingContext preview snapshot has an invalid input_mode_filter.options value.");
			return false;
		}

		const bool bShouldFilter = FilterOptions != EMappingContextInputModeFilterOptions::DoNotFilter;
		Defaults->SetBoolField(TEXT("should_filter_by_input_mode"), bShouldFilter);
		InputModeFilter->SetBoolField(TEXT("should_filter_by_input_mode"), bShouldFilter);

		if (FilterOptions == EMappingContextInputModeFilterOptions::DoNotFilter)
		{
			InputModeFilter->SetObjectField(TEXT("resolved_query"), MakeEmptyQueryObject());
		}
		else if (FilterOptions == EMappingContextInputModeFilterOptions::UseCustomQuery)
		{
			const TSharedPtr<FJsonValue>* QueryOverrideValue = InputModeFilter->Values.Find(TEXT("query_override"));
			if (QueryOverrideValue != nullptr && QueryOverrideValue->IsValid())
			{
				InputModeFilter->SetField(TEXT("resolved_query"), UnrealAssistant::Patching::CloneJsonValue(*QueryOverrideValue));
			}
		}

		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantInputMappingContextPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantInputMappingContextPatchStep& Step : Steps)
		{
			if (!Step.IsReflectedRoute())
			{
				if (Step.RouteSpec->FieldKind == EInputMappingContextFieldKind::ContextDescription ||
					Step.RouteSpec->FieldKind == EInputMappingContextFieldKind::RegistrationTrackingMode)
				{
					TSharedPtr<FJsonObject> Defaults;
					if (!TryGetObjectField(OutPreviewSnapshot, TEXT("defaults"), Defaults))
					{
						OutReason = TEXT("InputMappingContext preview snapshot is missing defaults.");
						return false;
					}

					FString FieldName = NormalizePatchPath(Step.RouteSpec->Path);
					FieldName.RightChopInline(FString(TEXT("/defaults/")).Len(), EAllowShrinking::No);
					Defaults->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}
				else
				{
					TSharedPtr<FJsonObject> InputModeFilter;
					if (!TryGetObjectField(OutPreviewSnapshot, TEXT("input_mode_filter"), InputModeFilter))
					{
						OutReason = TEXT("InputMappingContext preview snapshot is missing input_mode_filter.");
						return false;
					}

					InputModeFilter->SetField(TEXT("options"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}

				continue;
			}

			if (!TryApplyPreviewReflectedValue(OutPreviewSnapshot, Step.ReflectedBinding, Step.NewValue, OutReason))
			{
				return false;
			}
		}

		return TryApplyDerivedPreviewState(OutPreviewSnapshot, OutReason);
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredInputMappingContextState& OutState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Defaults;
		TSharedPtr<FJsonObject> InputModeFilter;
		if (!TryGetObjectField(Snapshot, TEXT("defaults"), Defaults) ||
			!TryGetObjectField(Snapshot, TEXT("input_mode_filter"), InputModeFilter))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing defaults or input_mode_filter.");
			return false;
		}

		if (!Defaults->TryGetStringField(TEXT("context_description"), OutState.ContextDescription))
		{
			OutReason = TEXT("InputMappingContext preview snapshot is missing defaults.context_description.");
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!Defaults->TryGetStringField(TEXT("registration_tracking_mode"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.RegistrationTrackingMode, CanonicalName))
			{
				OutReason = TEXT("InputMappingContext preview snapshot has an invalid defaults.registration_tracking_mode value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!InputModeFilter->TryGetStringField(TEXT("options"), EnumName) ||
				!TryResolveEnumValueByName(EnumName, OutState.InputModeFilterOptions, CanonicalName))
			{
				OutReason = TEXT("InputMappingContext preview snapshot has an invalid input_mode_filter.options value.");
				return false;
			}
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FUnrealAssistantInputMappingContextPatchStep& Step)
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
		const TArray<FUnrealAssistantInputMappingContextPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantInputMappingContextPatchStep& Step : Steps)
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
		UInputMappingContext* InputMappingContext,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantInputMappingContextPatchStep>& OutSteps,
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
					FString::Printf(TEXT("InputMappingContext route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FUnrealAssistantInputMappingContextPatchStep Step;
			if (const FInputMappingContextRouteSpec* RouteSpec = FindRouteSpec(Operation.Path))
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
					OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current InputMappingContext value and was skipped."), *Operation.Path));
					continue;
				}

				Step.RouteSpec = RouteSpec;
				Step.OldValue = OldValue;
				Step.NewValue = CanonicalValue;
				OutSteps.Add(MoveTemp(Step));
				continue;
			}

			FString ResolveReason;
			if (!TryResolveReflectedRoute(InputMappingContext, Operation.Path, Step.ReflectedBinding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					ResolveReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use active /defaults routes, /input_mode_filter/options, existing /mappings routes, or exact /mappings for full collection replacement. query_override remains declaration-only.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeReflectedPropertyValue(Step.ReflectedBinding.Property, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalReason,
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentReflectedValue(BeforeSnapshot, Step.ReflectedBinding);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current InputMappingContext value and was skipped."), *Operation.Path));
				continue;
			}

			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool SetEnumPropertyByName(UInputMappingContext* InputMappingContext, const TCHAR* PropertyName, int64 Value, FString& OutReason)
	{
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		FEnumProperty* EnumProperty = FindFProperty<FEnumProperty>(UInputMappingContext::StaticClass(), PropertyName);
		if (EnumProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("InputMappingContext property '%s' could not be found."), PropertyName);
			return false;
		}

		FNumericProperty* UnderlyingProperty = EnumProperty->GetUnderlyingProperty();
		if (UnderlyingProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("InputMappingContext enum property '%s' has no underlying numeric property."), PropertyName);
			return false;
		}

		void* ValuePtr = EnumProperty->ContainerPtrToValuePtr<void>(InputMappingContext);
		if (ValuePtr == nullptr)
		{
			OutReason = FString::Printf(TEXT("InputMappingContext enum property '%s' has no writable storage."), PropertyName);
			return false;
		}

		UnderlyingProperty->SetIntPropertyValue(ValuePtr, Value);
		return true;
	}

	bool TryApplyDesiredState(UInputMappingContext* InputMappingContext, const FDesiredInputMappingContextState& DesiredState, FString& OutReason)
	{
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		InputMappingContext->Modify();
		InputMappingContext->PreEditChange(nullptr);
		InputMappingContext->ContextDescription = FText::FromString(DesiredState.ContextDescription);

		if (!SetEnumPropertyByName(InputMappingContext, TEXT("RegistrationTrackingMode"), static_cast<int64>(DesiredState.RegistrationTrackingMode), OutReason))
		{
			return false;
		}

		if (!SetEnumPropertyByName(InputMappingContext, TEXT("InputModeFilterOptions"), static_cast<int64>(DesiredState.InputModeFilterOptions), OutReason))
		{
			return false;
		}

		InputMappingContext->PostEditChange();
		InputMappingContext->MarkPackageDirty();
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

	bool TrySetLocalPlayerMappableKeySettings(
		FEnhancedActionKeyMapping& Mapping,
		UPlayerMappableKeySettings* Settings,
		FString& OutReason)
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(FEnhancedActionKeyMapping::StaticStruct(), TEXT("PlayerMappableKeySettings"));
		if (Property == nullptr)
		{
			OutReason = TEXT("InputMappingContext mapping does not expose PlayerMappableKeySettings.");
			return false;
		}

		void* ValuePtr = Property->ContainerPtrToValuePtr<void>(&Mapping);
		if (ValuePtr == nullptr)
		{
			OutReason = TEXT("InputMappingContext mapping PlayerMappableKeySettings storage is invalid.");
			return false;
		}

		Property->SetObjectPropertyValue(ValuePtr, Settings);
		return true;
	}

	bool TrySetMappingsArray(
		UInputMappingContext* InputMappingContext,
		TArray<FEnhancedActionKeyMapping>&& NewMappings,
		FString& OutReason)
	{
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		FArrayProperty* MappingsProperty = FindFProperty<FArrayProperty>(UInputMappingContext::StaticClass(), TEXT("Mappings"));
		if (MappingsProperty == nullptr)
		{
			OutReason = TEXT("InputMappingContext property 'Mappings' could not be found.");
			return false;
		}

		TArray<FEnhancedActionKeyMapping>* Mappings = MappingsProperty->ContainerPtrToValuePtr<TArray<FEnhancedActionKeyMapping>>(InputMappingContext);
		if (Mappings == nullptr)
		{
			OutReason = TEXT("InputMappingContext property 'Mappings' has no writable storage.");
			return false;
		}

		*Mappings = MoveTemp(NewMappings);
		return true;
	}

	bool TryApplyStructurePropertySpecsToObject(
		UObject* TargetObject,
		const TArray<FInputMappingContextStructurePropertySpec>& PropertySpecs,
		FString& OutReason)
	{
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("InputMappingContext structure target object is null.");
			return false;
		}

		TargetObject->Modify();
		for (const FInputMappingContextStructurePropertySpec& PropertySpec : PropertySpecs)
		{
			FProperty* Property = nullptr;
			if (!TryResolveObjectPropertyBinding(TargetObject, PropertySpec.PropertyName, Property, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext structure property '%s' is invalid. %s"), *PropertySpec.PropertyName, *OutReason);
				return false;
			}

			FPropertyChangedEvent PropertyChangedEvent(Property, EPropertyChangeType::ValueSet);
			TargetObject->PreEditChange(Property);

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(TargetObject);
			if (!TryApplyReflectedPropertyValue(Property, ValuePtr, PropertySpec.CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("Unable to apply InputMappingContext structure property '%s'. %s"), *PropertySpec.PropertyName, *OutReason);
				return false;
			}

			TargetObject->PostEditChangeProperty(PropertyChangedEvent);
		}

		return true;
	}

	bool TryBuildLiveMappingFromDefinition(
		UObject* ObjectOuter,
		const FInputMappingContextStructureMappingDefinition& Definition,
		FEnhancedActionKeyMapping& OutMapping,
		FString& OutReason)
	{
		if (ObjectOuter == nullptr)
		{
			OutReason = TEXT("InputMappingContext structure outer is null.");
			return false;
		}

		OutMapping = FEnhancedActionKeyMapping(Definition.Action, Definition.Key);

		FProperty* SettingBehaviorProperty = nullptr;
		if (!TryResolveStructPropertyBinding(FEnhancedActionKeyMapping::StaticStruct(), TEXT("SettingBehavior"), SettingBehaviorProperty, OutReason))
		{
			return false;
		}

		void* SettingBehaviorValuePtr = SettingBehaviorProperty->ContainerPtrToValuePtr<void>(&OutMapping);
		if (!TryApplyReflectedPropertyValue(SettingBehaviorProperty, SettingBehaviorValuePtr, Definition.CanonicalSettingBehaviorValue, OutReason))
		{
			return false;
		}

		if (Definition.bHasPlayerMappableSettings)
		{
			if (Definition.PlayerMappableKeySettings.EntryClass == nullptr ||
				!Definition.PlayerMappableKeySettings.EntryClass->IsChildOf(UPlayerMappableKeySettings::StaticClass()))
			{
				OutReason = TEXT("InputMappingContext player_mappable_settings entry class is invalid.");
				return false;
			}

			UPlayerMappableKeySettings* LocalSettings = NewObject<UPlayerMappableKeySettings>(ObjectOuter, Definition.PlayerMappableKeySettings.EntryClass, NAME_None, RF_Transactional);
			if (LocalSettings == nullptr)
			{
				OutReason = FString::Printf(TEXT("Failed to create player_mappable_settings object of class '%s'."), *Definition.PlayerMappableKeySettings.EntryClassPath);
				return false;
			}

			if (!TryApplyStructurePropertySpecsToObject(LocalSettings, Definition.PlayerMappableKeySettings.PropertySpecs, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext player_mappable_settings apply failed. %s"), *OutReason);
				return false;
			}

			if (!TrySetLocalPlayerMappableKeySettings(OutMapping, LocalSettings, OutReason))
			{
				return false;
			}
		}

		TArray<TObjectPtr<UInputTrigger>> NewTriggers;
		NewTriggers.Reserve(Definition.TriggerDefinitions.Num());
		for (const FInputMappingContextStructureObjectDefinition& TriggerDefinition : Definition.TriggerDefinitions)
		{
			if (TriggerDefinition.EntryClass == nullptr || !TriggerDefinition.EntryClass->IsChildOf(UInputTrigger::StaticClass()))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext trigger entry class '%s' is invalid."), *TriggerDefinition.EntryClassPath);
				return false;
			}

			UInputTrigger* Trigger = NewObject<UInputTrigger>(ObjectOuter, TriggerDefinition.EntryClass, NAME_None, RF_Transactional);
			if (Trigger == nullptr)
			{
				OutReason = FString::Printf(TEXT("Failed to create trigger object of class '%s'."), *TriggerDefinition.EntryClassPath);
				return false;
			}

			if (!TryApplyStructurePropertySpecsToObject(Trigger, TriggerDefinition.PropertySpecs, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext trigger apply failed for class '%s'. %s"), *TriggerDefinition.EntryClassPath, *OutReason);
				return false;
			}

			NewTriggers.Add(Trigger);
		}
		OutMapping.Triggers = MoveTemp(NewTriggers);

		TArray<TObjectPtr<UInputModifier>> NewModifiers;
		NewModifiers.Reserve(Definition.ModifierDefinitions.Num());
		for (const FInputMappingContextStructureObjectDefinition& ModifierDefinition : Definition.ModifierDefinitions)
		{
			if (ModifierDefinition.EntryClass == nullptr || !ModifierDefinition.EntryClass->IsChildOf(UInputModifier::StaticClass()))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext modifier entry class '%s' is invalid."), *ModifierDefinition.EntryClassPath);
				return false;
			}

			UInputModifier* Modifier = NewObject<UInputModifier>(ObjectOuter, ModifierDefinition.EntryClass, NAME_None, RF_Transactional);
			if (Modifier == nullptr)
			{
				OutReason = FString::Printf(TEXT("Failed to create modifier object of class '%s'."), *ModifierDefinition.EntryClassPath);
				return false;
			}

			if (!TryApplyStructurePropertySpecsToObject(Modifier, ModifierDefinition.PropertySpecs, OutReason))
			{
				OutReason = FString::Printf(TEXT("InputMappingContext modifier apply failed for class '%s'. %s"), *ModifierDefinition.EntryClassPath, *OutReason);
				return false;
			}

			NewModifiers.Add(Modifier);
		}
		OutMapping.Modifiers = MoveTemp(NewModifiers);

		return true;
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FUnrealAssistantInputMappingContextStructureStep>& Steps)
	{
		for (const FUnrealAssistantInputMappingContextStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				return false;
			}

			const TSharedPtr<FJsonValue> CurrentValue = GetCurrentStructureValue(Snapshot, *Step.RouteSpec);
			TArray<FInputMappingContextStructureMappingDefinition> CurrentDefinitions;
			if (!TryReadMappingDefinitionsFromSnapshotValue(CurrentValue, CurrentDefinitions))
			{
				return false;
			}

			if (!AreMappingDefinitionsEquivalent(CurrentDefinitions, Step.Mappings))
			{
				return false;
			}
		}

		return true;
	}

	bool TryApplyStructureSteps(
		UInputMappingContext* InputMappingContext,
		const TArray<FUnrealAssistantInputMappingContextStructureStep>& StructureSteps,
		FString& OutReason)
	{
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		InputMappingContext->Modify();
		InputMappingContext->PreEditChange(nullptr);

		for (const FUnrealAssistantInputMappingContextStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("InputMappingContext structure step is missing route metadata.");
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case EInputMappingContextStructureKind::Mappings:
			{
				TArray<FEnhancedActionKeyMapping> NewMappings;
				NewMappings.Reserve(Step.Mappings.Num());
				for (const FInputMappingContextStructureMappingDefinition& MappingDefinition : Step.Mappings)
				{
					FEnhancedActionKeyMapping& NewMapping = NewMappings.AddDefaulted_GetRef();
					if (!TryBuildLiveMappingFromDefinition(InputMappingContext, MappingDefinition, NewMapping, OutReason))
					{
						return false;
					}
				}

				if (!TrySetMappingsArray(InputMappingContext, MoveTemp(NewMappings), OutReason))
				{
					return false;
				}
				break;
			}

			default:
				OutReason = TEXT("Unsupported InputMappingContext structure route kind.");
				return false;
			}
		}

		InputMappingContext->PostEditChange();
		UEnhancedInputLibrary::RequestRebuildControlMappingsUsingContext(InputMappingContext);
		InputMappingContext->MarkPackageDirty();
		return true;
	}

	bool TryResolveLiveTargetObject(
		UInputMappingContext* InputMappingContext,
		const FResolvedInputMappingContextReflectedBinding& Binding,
		UObject*& OutObject,
		FString& OutReason)
	{
		OutObject = nullptr;
		if (InputMappingContext == nullptr)
		{
			OutReason = TEXT("InputMappingContext is null.");
			return false;
		}

		if (!InputMappingContext->GetMappings().IsValidIndex(Binding.MappingIndex))
		{
			OutReason = FString::Printf(TEXT("Mapping index %d is no longer valid."), Binding.MappingIndex);
			return false;
		}

		FEnhancedActionKeyMapping& Mapping = InputMappingContext->GetMapping(Binding.MappingIndex);
		switch (Binding.TargetKind)
		{
		case EInputMappingContextReflectedTargetKind::MappingPlayerMappableSettingsField:
		case EInputMappingContextReflectedTargetKind::MappingPlayerMappableDisplayAlias:
			OutObject = GetLocalPlayerMappableKeySettings(Mapping);
			if (OutObject == nullptr)
			{
				OutReason = TEXT("Local player_mappable_settings override no longer exists on this mapping.");
				return false;
			}
			return true;

		case EInputMappingContextReflectedTargetKind::MappingTrigger:
			if (!Mapping.Triggers.IsValidIndex(Binding.TargetIndex) || Mapping.Triggers[Binding.TargetIndex] == nullptr)
			{
				OutReason = FString::Printf(TEXT("Trigger index %d is no longer valid on mapping %d."), Binding.TargetIndex, Binding.MappingIndex);
				return false;
			}
			OutObject = Mapping.Triggers[Binding.TargetIndex];
			return true;

		case EInputMappingContextReflectedTargetKind::MappingModifier:
			if (!Mapping.Modifiers.IsValidIndex(Binding.TargetIndex) || Mapping.Modifiers[Binding.TargetIndex] == nullptr)
			{
				OutReason = FString::Printf(TEXT("Modifier index %d is no longer valid on mapping %d."), Binding.TargetIndex, Binding.MappingIndex);
				return false;
			}
			OutObject = Mapping.Modifiers[Binding.TargetIndex];
			return true;

		default:
			OutReason = TEXT("Unsupported InputMappingContext reflected target kind.");
			return false;
		}
	}

	bool TryApplyReflectedStepToLiveInputMappingContext(
		UInputMappingContext* InputMappingContext,
		const FUnrealAssistantInputMappingContextPatchStep& Step,
		FString& OutReason)
	{
		if (!Step.IsReflectedRoute())
		{
			return true;
		}

		if (!InputMappingContext->GetMappings().IsValidIndex(Step.ReflectedBinding.MappingIndex))
		{
			OutReason = FString::Printf(TEXT("Mapping index %d is no longer valid."), Step.ReflectedBinding.MappingIndex);
			return false;
		}

		if (Step.ReflectedBinding.TargetKind == EInputMappingContextReflectedTargetKind::MappingSettingBehavior)
		{
			FProperty* LiveProperty = nullptr;
			if (!TryResolveStructPropertyBinding(FEnhancedActionKeyMapping::StaticStruct(), Step.ReflectedBinding.PropertyName, LiveProperty, OutReason))
			{
				return false;
			}

			FEnhancedActionKeyMapping& Mapping = InputMappingContext->GetMapping(Step.ReflectedBinding.MappingIndex);
			void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(&Mapping);
			return TryApplyReflectedPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason);
		}

		UObject* TargetObject = nullptr;
		if (!TryResolveLiveTargetObject(InputMappingContext, Step.ReflectedBinding, TargetObject, OutReason))
		{
			return false;
		}

		FProperty* LiveProperty = nullptr;
		if (!TryResolveObjectPropertyBinding(TargetObject, Step.ReflectedBinding.PropertyName, LiveProperty, OutReason))
		{
			return false;
		}

		TargetObject->Modify();
		FPropertyChangedEvent PropertyChangedEvent(LiveProperty, EPropertyChangeType::ValueSet);
		TargetObject->PreEditChange(LiveProperty);

		void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(TargetObject);
		if (!TryApplyReflectedPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
		{
			return false;
		}

		TargetObject->PostEditChangeProperty(PropertyChangedEvent);
		return true;
	}

	bool HasRootRouteSteps(const TArray<FUnrealAssistantInputMappingContextPatchStep>& Steps)
	{
		for (const FUnrealAssistantInputMappingContextPatchStep& Step : Steps)
		{
			if (!Step.IsReflectedRoute())
			{
				return true;
			}
		}

		return false;
	}

	bool HasReflectedRouteSteps(const TArray<FUnrealAssistantInputMappingContextPatchStep>& Steps)
	{
		for (const FUnrealAssistantInputMappingContextPatchStep& Step : Steps)
		{
			if (Step.IsReflectedRoute())
			{
				return true;
			}
		}

		return false;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UInputMappingContext* InputMappingContext,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputMappingContext, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantInputMappingContextPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, InputMappingContext, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantInputMappingContextPatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputMappingContext assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save InputMappingContext assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective InputMappingContext changes were planned."));
			return true;
		}

		const bool bNeedsRootApply = HasRootRouteSteps(PatchSteps);
		FDesiredInputMappingContextState DesiredState;
		if (bNeedsRootApply)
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

		if (bNeedsRootApply)
		{
			FString ApplyReason;
			if (!TryApplyDesiredState(InputMappingContext, DesiredState, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
				return false;
			}
		}

		const bool bNeedsReflectedApply = HasReflectedRouteSteps(PatchSteps);
		if (bNeedsReflectedApply)
		{
			InputMappingContext->Modify();
			InputMappingContext->PreEditChange(nullptr);
		}

		for (const FUnrealAssistantInputMappingContextPatchStep& Step : PatchSteps)
		{
			if (!Step.IsReflectedRoute())
			{
				continue;
			}

			FString ApplyReason;
			if (!TryApplyReflectedStepToLiveInputMappingContext(InputMappingContext, Step, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.ReflectedBinding.RoutePath));
				return false;
			}
		}

		if (bNeedsReflectedApply)
		{
			InputMappingContext->PostEditChange();
			InputMappingContext->MarkPackageDirty();
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(InputMappingContext, TEXT("InputMappingContext"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputMappingContext auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputMappingContext, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live InputMappingContext result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UInputMappingContext* InputMappingContext,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputMappingContext, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantInputMappingContextStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGenerateStructurePreviewSnapshot(OutResult.BeforeSnapshot, StructureSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview"), InputMappingContextStructurePatchHint));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSteps(StructureSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputMappingContext assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save InputMappingContext assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective InputMappingContext structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(InputMappingContext, StructureSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), InputMappingContextStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(InputMappingContext, TEXT("InputMappingContext"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("InputMappingContext auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, InputMappingContext, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(OutResult.AfterSnapshot, StructureSteps))
		{
			OutResult.Warnings.Add(TEXT("Live InputMappingContext structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantInputMappingContextWriter::ExecutePatch(
	const FAssetData& AssetData,
	UInputMappingContext* InputMappingContext,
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
			TEXT("InputMappingContext Layer 2 exact /mappings requests must currently be sent separately from Layer 1 routes under /defaults, /input_mode_filter/options, and /mappings/<mapping>/..."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			InputMappingContextStructurePatchHint));
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, InputMappingContext, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, InputMappingContext, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
