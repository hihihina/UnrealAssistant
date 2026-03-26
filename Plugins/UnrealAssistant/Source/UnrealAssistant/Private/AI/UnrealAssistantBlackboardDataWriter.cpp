#include "AI/UnrealAssistantBlackboardDataWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "BehaviorTree/BlackboardData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "JsonObjectConverter.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* BlackboardDataPatchHint = TEXT("Use export_asset_json first and patch existing local keys via /keys/<KeyNameOrIndex>/<field> or /keys/<KeyNameOrIndex>/key_type/properties/<field>.");
	constexpr const TCHAR* BlackboardDataStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /keys block. Do not mix this exact Layer 2 structure route with BlackboardData Layer 1 /keys/<key>/... routes.");

	enum class EBlackboardResolvedTargetKind : uint8
	{
		EntryField,
		KeyTypeProperty
	};

	enum class EBlackboardKeyFieldKind : uint8
	{
		Description,
		Category,
		InstanceSynced
	};

	struct FResolvedBlackboardKeyBinding
	{
		EBlackboardResolvedTargetKind TargetKind = EBlackboardResolvedTargetKind::EntryField;
		int32 KeyIndex = INDEX_NONE;
		FString KeyName;
		EBlackboardKeyFieldKind FieldKind = EBlackboardKeyFieldKind::Description;
		FString RoutePath;
		FString PropertyName;
		FProperty* Property = nullptr;
	};

	struct FUnrealAssistantBlackboardPatchStep
	{
		FResolvedBlackboardKeyBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	enum class EBlackboardStructureKind : uint8
	{
		Keys
	};

	struct FBlackboardStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		EBlackboardStructureKind Kind;
	};

	struct FUnrealAssistantBlackboardKeyTypePropertySpec
	{
		FString PropertyName;
		TSharedPtr<FJsonValue> CanonicalValue;
	};

	struct FUnrealAssistantBlackboardKeyDefinition
	{
		FString Name;
		bool bInstanceSynced = false;
		FString Description;
		FString Category;
		UClass* KeyTypeClass = nullptr;
		FString KeyTypeClassPath;
		TArray<FUnrealAssistantBlackboardKeyTypePropertySpec> KeyTypeProperties;
	};

	struct FUnrealAssistantBlackboardStructureStep
	{
		const FBlackboardStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantBlackboardKeyDefinition> Keys;
	};

	const FBlackboardStructureRouteSpec BlackboardStructureRouteSpecs[] = {
		{ TEXT("/keys"), TEXT("keys"), EBlackboardStructureKind::Keys }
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
		const FString& Hint = BlackboardDataPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	const FBlackboardStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FBlackboardStructureRouteSpec& Spec : BlackboardStructureRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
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

	bool TryReadBoolish(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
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
			OutBool = !FMath::IsNearlyZero(Value->AsNumber());
			return true;
		}

		return false;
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

	bool TryResolveObjectPropertyBinding(
		UObject* TargetObject,
		const FString& PropertyName,
		FProperty*& OutProperty,
		FString& OutReason)
	{
		OutProperty = nullptr;
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("Target object is null.");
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
			return MakeShared<FJsonValueString>(TEXT(""));
		}

		const FString StableReference = LoadedObject->IsAsset()
			? LoadedObject->GetOutermost()->GetName()
			: (ReferencePath.IsEmpty() ? LoadedObject->GetPathName() : ReferencePath);
		return MakeShared<FJsonValueString>(StableReference);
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

	TSharedPtr<FJsonObject> GetPropertiesObject(const TSharedPtr<FJsonObject>& Object)
	{
		if (!Object.IsValid())
		{
			return nullptr;
		}

		const TSharedPtr<FJsonValue>* PropertiesValue = Object->Values.Find(TEXT("properties"));
		if (PropertiesValue == nullptr || !PropertiesValue->IsValid() || (*PropertiesValue)->Type != EJson::Object)
		{
			return nullptr;
		}

		return (*PropertiesValue)->AsObject();
	}

	bool TryResolveKeyIndex(UBlackboardData* BlackboardData, const FString& Selector, int32& OutKeyIndex, FString& OutReason)
	{
		OutKeyIndex = INDEX_NONE;
		if (BlackboardData == nullptr)
		{
			OutReason = TEXT("BlackboardData is null.");
			return false;
		}

		if (Selector.IsNumeric())
		{
			const int32 ParsedIndex = FCString::Atoi(*Selector);
			if (!BlackboardData->Keys.IsValidIndex(ParsedIndex))
			{
				OutReason = FString::Printf(TEXT("Blackboard key index '%s' is out of range."), *Selector);
				return false;
			}

			OutKeyIndex = ParsedIndex;
			return true;
		}

		for (int32 Index = 0; Index < BlackboardData->Keys.Num(); ++Index)
		{
			if (BlackboardData->Keys[Index].EntryName.ToString().Equals(Selector, ESearchCase::CaseSensitive))
			{
				OutKeyIndex = Index;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Blackboard key '%s' was not found among local keys."), *Selector);
		return false;
	}

	bool TryParseKeyRoute(
		UBlackboardData* BlackboardData,
		const FString& Path,
		FResolvedBlackboardKeyBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.IsEmpty() || !Tokens[0].Equals(TEXT("keys"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("BlackboardData writable routes must begin with /keys.");
			return false;
		}

		if (!TryResolveKeyIndex(BlackboardData, Tokens.IsValidIndex(1) ? Tokens[1] : FString(), OutBinding.KeyIndex, OutReason))
		{
			return false;
		}

		OutBinding.KeyName = BlackboardData->Keys[OutBinding.KeyIndex].EntryName.ToString();
		OutBinding.RoutePath = NormalizedPath;

		if (Tokens.Num() == 3)
		{
			if (Tokens[2].Equals(TEXT("description"), ESearchCase::CaseSensitive))
			{
				OutBinding.TargetKind = EBlackboardResolvedTargetKind::EntryField;
				OutBinding.FieldKind = EBlackboardKeyFieldKind::Description;
				return true;
			}

			if (Tokens[2].Equals(TEXT("category"), ESearchCase::CaseSensitive))
			{
				OutBinding.TargetKind = EBlackboardResolvedTargetKind::EntryField;
				OutBinding.FieldKind = EBlackboardKeyFieldKind::Category;
				return true;
			}

			if (Tokens[2].Equals(TEXT("instance_synced"), ESearchCase::CaseSensitive))
			{
				OutBinding.TargetKind = EBlackboardResolvedTargetKind::EntryField;
				OutBinding.FieldKind = EBlackboardKeyFieldKind::InstanceSynced;
				return true;
			}

			OutReason = TEXT("Only /description, /category, and /instance_synced are currently writable on existing blackboard keys.");
			return false;
		}

		if (Tokens.Num() == 5 &&
			Tokens[2].Equals(TEXT("key_type"), ESearchCase::CaseSensitive) &&
			Tokens[3].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			UBlackboardKeyType* KeyType = BlackboardData->Keys[OutBinding.KeyIndex].KeyType;
			if (KeyType == nullptr)
			{
				OutReason = TEXT("This blackboard key has no key_type object.");
				return false;
			}

			const FString PropertyName = DecodeJsonPointerToken(Tokens[4]);
			if (PropertyName.IsEmpty())
			{
				OutReason = TEXT("Blackboard key_type property name is empty.");
				return false;
			}

			FProperty* Property = nullptr;
			if (!TryResolveObjectPropertyBinding(KeyType, PropertyName, Property, OutReason))
			{
				return false;
			}

			OutBinding.TargetKind = EBlackboardResolvedTargetKind::KeyTypeProperty;
			OutBinding.PropertyName = PropertyName;
			OutBinding.Property = Property;
			return true;
		}

		OutReason = TEXT("BlackboardData writable routes must be shaped like /keys/<KeyNameOrIndex>/<field> or /keys/<KeyNameOrIndex>/key_type/properties/<field>.");
		return false;
	}

	TSharedPtr<FJsonObject> GetKeyEntryObject(const TSharedPtr<FJsonObject>& Snapshot, int32 KeyIndex)
	{
		if (!Snapshot.IsValid())
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* KeysArray = nullptr;
		if (!Snapshot->TryGetArrayField(TEXT("keys"), KeysArray) || KeysArray == nullptr || !KeysArray->IsValidIndex(KeyIndex))
		{
			return nullptr;
		}

		const TSharedPtr<FJsonValue>& EntryValue = (*KeysArray)[KeyIndex];
		return EntryValue.IsValid() && EntryValue->Type == EJson::Object ? EntryValue->AsObject() : nullptr;
	}

	TSharedPtr<FJsonValue> GetCurrentRouteValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedBlackboardKeyBinding& Binding)
	{
		const TSharedPtr<FJsonObject> EntryObject = GetKeyEntryObject(Snapshot, Binding.KeyIndex);
		if (!EntryObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Binding.TargetKind == EBlackboardResolvedTargetKind::EntryField)
		{
			const TCHAR* FieldName = TEXT("description");
			switch (Binding.FieldKind)
			{
			case EBlackboardKeyFieldKind::Description:
				FieldName = TEXT("description");
				break;
			case EBlackboardKeyFieldKind::Category:
				FieldName = TEXT("category");
				break;
			case EBlackboardKeyFieldKind::InstanceSynced:
				FieldName = TEXT("instance_synced");
				break;
			}

			const TSharedPtr<FJsonValue>* FieldValue = EntryObject->Values.Find(FieldName);
			return FieldValue != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*FieldValue) : MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> KeyTypeObject;
		if (!TryGetObjectField(EntryObject, TEXT("key_type"), KeyTypeObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonObject> PropertiesObject = GetPropertiesObject(KeyTypeObject);
		if (!PropertiesObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* Value = PropertiesObject->Values.Find(Binding.PropertyName);
		return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FBlackboardStructureRouteSpec& Spec)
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

	bool TryReadIntegralNumber(const TSharedPtr<FJsonValue>& Value, int32& OutValue)
	{
		OutValue = 0;
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		const double Numeric = Value->AsNumber();
		if (!FMath::IsFinite(Numeric))
		{
			return false;
		}

		const int32 Rounded = static_cast<int32>(Numeric);
		if (!FMath::IsNearlyEqual(static_cast<double>(Rounded), Numeric))
		{
			return false;
		}

		OutValue = Rounded;
		return true;
	}

	int32 GetSnapshotFirstLocalKeyId(const TSharedPtr<FJsonObject>& Snapshot)
	{
		if (!Snapshot.IsValid())
		{
			return 0;
		}

		TSharedPtr<FJsonObject> DefaultsObject;
		if (!TryGetObjectField(Snapshot, TEXT("defaults"), DefaultsObject) || !DefaultsObject.IsValid())
		{
			return 0;
		}

		const TSharedPtr<FJsonValue>* FirstLocalKeyIdValue = DefaultsObject->Values.Find(TEXT("first_local_key_id"));
		int32 FirstLocalKeyId = 0;
		if (FirstLocalKeyIdValue != nullptr && TryReadIntegralNumber(*FirstLocalKeyIdValue, FirstLocalKeyId) && FirstLocalKeyId >= 0)
		{
			return FirstLocalKeyId;
		}

		return 0;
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

	bool TryCanonicalizeValue(
		const FResolvedBlackboardKeyBinding& Binding,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		if (Binding.TargetKind == EBlackboardResolvedTargetKind::KeyTypeProperty)
		{
			return TryCanonicalizeReflectedPropertyValue(Binding.Property, InputValue, OutValue, OutReason);
		}

		switch (Binding.FieldKind)
		{
		case EBlackboardKeyFieldKind::Description:
		case EBlackboardKeyFieldKind::Category:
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
		case EBlackboardKeyFieldKind::InstanceSynced:
		{
			bool bValue = false;
			if (!TryReadBoolish(InputValue, bValue))
			{
				OutReason = TEXT("Expected a boolean or 0/1 number for instance_synced.");
				return false;
			}

			OutValue = MakeShared<FJsonValueBoolean>(bValue);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported blackboard key field.");
			return false;
		}
	}

	void SortKeyTypePropertySpecs(TArray<FUnrealAssistantBlackboardKeyTypePropertySpec>& PropertySpecs)
	{
		Algo::Sort(PropertySpecs, [](const FUnrealAssistantBlackboardKeyTypePropertySpec& Left, const FUnrealAssistantBlackboardKeyTypePropertySpec& Right)
		{
			return Left.PropertyName.Compare(Right.PropertyName, ESearchCase::IgnoreCase) < 0;
		});
	}

	bool AreKeyTypePropertySpecsEquivalent(
		const TArray<FUnrealAssistantBlackboardKeyTypePropertySpec>& Left,
		const TArray<FUnrealAssistantBlackboardKeyTypePropertySpec>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			const FUnrealAssistantBlackboardKeyTypePropertySpec& LeftSpec = Left[Index];
			const FUnrealAssistantBlackboardKeyTypePropertySpec& RightSpec = Right[Index];
			if (!LeftSpec.PropertyName.Equals(RightSpec.PropertyName, ESearchCase::IgnoreCase) ||
				!UnrealAssistant::Patching::AreJsonValuesEqual(LeftSpec.CanonicalValue, RightSpec.CanonicalValue))
			{
				return false;
			}
		}

		return true;
	}

	bool AreBlackboardKeyDefinitionsEquivalent(
		const TArray<FUnrealAssistantBlackboardKeyDefinition>& Left,
		const TArray<FUnrealAssistantBlackboardKeyDefinition>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			const FUnrealAssistantBlackboardKeyDefinition& LeftKey = Left[Index];
			const FUnrealAssistantBlackboardKeyDefinition& RightKey = Right[Index];
			if (!LeftKey.Name.Equals(RightKey.Name, ESearchCase::IgnoreCase) ||
				LeftKey.bInstanceSynced != RightKey.bInstanceSynced ||
				!LeftKey.Description.Equals(RightKey.Description, ESearchCase::CaseSensitive) ||
				!LeftKey.Category.Equals(RightKey.Category, ESearchCase::IgnoreCase) ||
				!LeftKey.KeyTypeClassPath.Equals(RightKey.KeyTypeClassPath, ESearchCase::IgnoreCase) ||
				!AreKeyTypePropertySpecsEquivalent(LeftKey.KeyTypeProperties, RightKey.KeyTypeProperties))
			{
				return false;
			}
		}

		return true;
	}

	bool TryResolveBlackboardKeyTypeClass(const FString& InputClassPath, UClass*& OutClass, FString& OutReason)
	{
		OutClass = nullptr;

		FString ClassPath = InputClassPath;
		ClassPath.TrimStartAndEndInline();
		if (ClassPath.IsEmpty())
		{
			OutReason = TEXT("BlackboardData exact /keys requires key_type.class to be a non-empty class path.");
			return false;
		}

		UClass* LoadedClass = FindObject<UClass>(nullptr, *ClassPath);
		if (LoadedClass == nullptr)
		{
			LoadedClass = LoadObject<UClass>(nullptr, *ClassPath);
		}

		if (LoadedClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys could not load key_type.class '%s'."), *ClassPath);
			return false;
		}

		if (!LoadedClass->IsChildOf(UBlackboardKeyType::StaticClass()))
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys key_type.class '%s' is not derived from UBlackboardKeyType."), *ClassPath);
			return false;
		}

		if (LoadedClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys key_type.class '%s' is abstract or deprecated and cannot be instantiated."), *ClassPath);
			return false;
		}

		OutClass = LoadedClass;
		return true;
	}

	bool TryBuildKeyTypePropertySpecs(
		UClass* KeyTypeClass,
		const TSharedPtr<FJsonObject>& PropertiesObject,
		TArray<FUnrealAssistantBlackboardKeyTypePropertySpec>& OutPropertySpecs,
		FString& OutReason)
	{
		OutPropertySpecs.Reset();
		if (KeyTypeClass == nullptr)
		{
			OutReason = TEXT("BlackboardData exact /keys key_type.class is null.");
			return false;
		}

		if (!PropertiesObject.IsValid())
		{
			OutReason = TEXT("BlackboardData exact /keys requires key_type.properties to be an object.");
			return false;
		}

		UBlackboardKeyType* KeyTypeTemplate = Cast<UBlackboardKeyType>(KeyTypeClass->GetDefaultObject());
		if (KeyTypeTemplate == nullptr)
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys key_type.class '%s' has no valid default object."), *KeyTypeClass->GetPathName());
			return false;
		}

		TSet<FString> SeenPropertyNames;
		for (const TPair<FString, TSharedPtr<FJsonValue>>& PropertyPair : PropertiesObject->Values)
		{
			FString PropertyName = PropertyPair.Key;
			PropertyName.TrimStartAndEndInline();
			if (PropertyName.IsEmpty())
			{
				OutReason = TEXT("BlackboardData exact /keys key_type.properties contains an empty property name.");
				return false;
			}

			const FString PropertyKey = PropertyName.ToLower();
			if (SeenPropertyNames.Contains(PropertyKey))
			{
				OutReason = FString::Printf(TEXT("BlackboardData exact /keys key_type.properties contains duplicate property '%s'."), *PropertyName);
				return false;
			}

			FProperty* Property = nullptr;
			FString ResolveReason;
			if (!TryResolveObjectPropertyBinding(KeyTypeTemplate, PropertyName, Property, ResolveReason))
			{
				OutReason = FString::Printf(TEXT("BlackboardData exact /keys key_type property '%s' is invalid. %s"), *PropertyName, *ResolveReason);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeReflectedPropertyValue(Property, PropertyPair.Value, CanonicalValue, CanonicalReason))
			{
				OutReason = FString::Printf(TEXT("BlackboardData exact /keys key_type property '%s' is invalid. %s"), *PropertyName, *CanonicalReason);
				return false;
			}

			FUnrealAssistantBlackboardKeyTypePropertySpec& PropertySpec = OutPropertySpecs.AddDefaulted_GetRef();
			PropertySpec.PropertyName = PropertyName;
			PropertySpec.CanonicalValue = CanonicalValue;
			SeenPropertyNames.Add(PropertyKey);
		}

		SortKeyTypePropertySpecs(OutPropertySpecs);
		return true;
	}

	bool TryBuildBlackboardKeyDefinitionFromObject(
		const TSharedPtr<FJsonObject>& KeyObject,
		const int32 EntryIndex,
		TSet<FString>& InOutSeenKeyNames,
		FUnrealAssistantBlackboardKeyDefinition& OutDefinition,
		FString& OutReason)
	{
		OutDefinition = {};
		if (!KeyObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry %d must be an object."), EntryIndex);
			return false;
		}

		if (!KeyObject->TryGetStringField(TEXT("name"), OutDefinition.Name) || OutDefinition.Name.TrimStartAndEnd().IsEmpty())
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry %d must provide a non-empty string 'name'."), EntryIndex);
			return false;
		}
		OutDefinition.Name.TrimStartAndEndInline();

		const FString NameKey = OutDefinition.Name.ToLower();
		if (InOutSeenKeyNames.Contains(NameKey))
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys cannot contain duplicate key names. '%s' appears more than once."), *OutDefinition.Name);
			return false;
		}

		const TSharedPtr<FJsonValue>* InstanceSyncedValue = KeyObject->Values.Find(TEXT("instance_synced"));
		if (InstanceSyncedValue != nullptr)
		{
			if (!TryReadBoolish(*InstanceSyncedValue, OutDefinition.bInstanceSynced))
			{
				OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry '%s' has invalid instance_synced. Expected boolean or 0/1 number."), *OutDefinition.Name);
				return false;
			}
		}
		else
		{
			OutDefinition.bInstanceSynced = false;
		}

		const TSharedPtr<FJsonValue>* DescriptionValue = KeyObject->Values.Find(TEXT("description"));
		if (DescriptionValue != nullptr)
		{
			if (!TryReadString(*DescriptionValue, OutDefinition.Description))
			{
				OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry '%s' has invalid description. Expected a string."), *OutDefinition.Name);
				return false;
			}
		}

		const TSharedPtr<FJsonValue>* CategoryValue = KeyObject->Values.Find(TEXT("category"));
		if (CategoryValue != nullptr)
		{
			if (!TryReadString(*CategoryValue, OutDefinition.Category))
			{
				OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry '%s' has invalid category. Expected a string."), *OutDefinition.Name);
				return false;
			}
		}

		TSharedPtr<FJsonObject> KeyTypeObject;
		if (!TryGetObjectField(KeyObject, TEXT("key_type"), KeyTypeObject) || !KeyTypeObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry '%s' must provide a key_type object."), *OutDefinition.Name);
			return false;
		}

		if (!KeyTypeObject->TryGetStringField(TEXT("class"), OutDefinition.KeyTypeClassPath) || OutDefinition.KeyTypeClassPath.TrimStartAndEnd().IsEmpty())
		{
			OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry '%s' must provide key_type.class."), *OutDefinition.Name);
			return false;
		}
		OutDefinition.KeyTypeClassPath.TrimStartAndEndInline();

		if (!TryResolveBlackboardKeyTypeClass(OutDefinition.KeyTypeClassPath, OutDefinition.KeyTypeClass, OutReason))
		{
			return false;
		}
		OutDefinition.KeyTypeClassPath = OutDefinition.KeyTypeClass->GetPathName();

		TSharedPtr<FJsonObject> PropertiesObject = GetPropertiesObject(KeyTypeObject);
		if (!TryBuildKeyTypePropertySpecs(OutDefinition.KeyTypeClass, PropertiesObject, OutDefinition.KeyTypeProperties, OutReason))
		{
			return false;
		}

		InOutSeenKeyNames.Add(NameKey);
		return true;
	}

	bool TryBuildBlackboardKeyDefinitionsFromValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantBlackboardKeyDefinition>& OutDefinitions,
		FString& OutReason)
	{
		OutDefinitions.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("BlackboardData exact /keys expects an array value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>& KeysArray = Value->AsArray();
		OutDefinitions.Reserve(KeysArray.Num());

		TSet<FString> SeenKeyNames;
		for (int32 EntryIndex = 0; EntryIndex < KeysArray.Num(); ++EntryIndex)
		{
			const TSharedPtr<FJsonValue>& EntryValue = KeysArray[EntryIndex];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("BlackboardData exact /keys entry %d must be an object."), EntryIndex);
				return false;
			}

			FUnrealAssistantBlackboardKeyDefinition& Definition = OutDefinitions.AddDefaulted_GetRef();
			if (!TryBuildBlackboardKeyDefinitionFromObject(EntryValue->AsObject(), EntryIndex, SeenKeyNames, Definition, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryReadKeyDefinitionsFromSnapshotValue(
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantBlackboardKeyDefinition>& OutDefinitions)
	{
		FString ParseReason;
		return TryBuildBlackboardKeyDefinitionsFromValue(Value, OutDefinitions, ParseReason);
	}

	TSharedPtr<FJsonObject> MakeBlackboardKeyTypePropertiesObject(const TArray<FUnrealAssistantBlackboardKeyTypePropertySpec>& PropertySpecs)
	{
		TSharedPtr<FJsonObject> PropertiesObject = MakeShared<FJsonObject>();
		for (const FUnrealAssistantBlackboardKeyTypePropertySpec& PropertySpec : PropertySpecs)
		{
			PropertiesObject->SetField(PropertySpec.PropertyName, UnrealAssistant::Patching::CloneJsonValue(PropertySpec.CanonicalValue));
		}

		return PropertiesObject;
	}

	TSharedPtr<FJsonValue> MakeBlackboardKeyTypeJsonValue(const FUnrealAssistantBlackboardKeyDefinition& Definition)
	{
		TSharedPtr<FJsonObject> KeyTypeObject = MakeShared<FJsonObject>();
		KeyTypeObject->SetStringField(TEXT("class"), Definition.KeyTypeClassPath);
		KeyTypeObject->SetObjectField(TEXT("properties"), MakeBlackboardKeyTypePropertiesObject(Definition.KeyTypeProperties));
		return MakeShared<FJsonValueObject>(KeyTypeObject);
	}

	TSharedPtr<FJsonValue> MakeBlackboardKeyJsonValue(const FUnrealAssistantBlackboardKeyDefinition& Definition, const int32 EntryIndex, const int32 KeyId)
	{
		TSharedPtr<FJsonObject> EntryObject = MakeShared<FJsonObject>();
		EntryObject->SetNumberField(TEXT("index"), EntryIndex);
		EntryObject->SetNumberField(TEXT("key_id"), KeyId);
		EntryObject->SetStringField(TEXT("name"), Definition.Name);
		EntryObject->SetBoolField(TEXT("inherited"), false);
		EntryObject->SetBoolField(TEXT("instance_synced"), Definition.bInstanceSynced);
#if WITH_EDITORONLY_DATA
		EntryObject->SetStringField(TEXT("description"), Definition.Description);
		EntryObject->SetStringField(TEXT("category"), Definition.Category);
#endif
		EntryObject->SetField(TEXT("key_type"), MakeBlackboardKeyTypeJsonValue(Definition));
		return MakeShared<FJsonValueObject>(EntryObject);
	}

	TSharedPtr<FJsonValue> MakeBlackboardKeysJsonValue(const TArray<FUnrealAssistantBlackboardKeyDefinition>& Definitions, const int32 FirstLocalKeyId)
	{
		TArray<TSharedPtr<FJsonValue>> KeyValues;
		KeyValues.Reserve(Definitions.Num());
		for (int32 EntryIndex = 0; EntryIndex < Definitions.Num(); ++EntryIndex)
		{
			KeyValues.Add(MakeBlackboardKeyJsonValue(Definitions[EntryIndex], EntryIndex, FirstLocalKeyId + EntryIndex));
		}

		return MakeShared<FJsonValueArray>(KeyValues);
	}

	bool TryApplyPreviewStep(
		const TSharedPtr<FJsonObject>& PreviewSnapshot,
		const FUnrealAssistantBlackboardPatchStep& Step,
		FString& OutReason)
	{
		const TSharedPtr<FJsonObject> EntryObject = GetKeyEntryObject(PreviewSnapshot, Step.Binding.KeyIndex);
		if (!EntryObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing blackboard key '%s'."), *Step.Binding.KeyName);
			return false;
		}

		if (Step.Binding.TargetKind == EBlackboardResolvedTargetKind::EntryField)
		{
			switch (Step.Binding.FieldKind)
			{
			case EBlackboardKeyFieldKind::Description:
				EntryObject->SetField(TEXT("description"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				return true;
			case EBlackboardKeyFieldKind::Category:
				EntryObject->SetField(TEXT("category"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				return true;
			case EBlackboardKeyFieldKind::InstanceSynced:
				EntryObject->SetField(TEXT("instance_synced"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				return true;
			}
		}

		TSharedPtr<FJsonObject> KeyTypeObject;
		if (!TryGetObjectField(EntryObject, TEXT("key_type"), KeyTypeObject))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing key_type for blackboard key '%s'."), *Step.Binding.KeyName);
			return false;
		}

		const TSharedPtr<FJsonObject> PropertiesObject = GetPropertiesObject(KeyTypeObject);
		if (!PropertiesObject.IsValid())
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing key_type properties for blackboard key '%s'."), *Step.Binding.KeyName);
			return false;
		}

		PropertiesObject->SetField(Step.Binding.PropertyName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantBlackboardPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantBlackboardPatchStep& Step : Steps)
		{
			if (!TryApplyPreviewStep(OutPreviewSnapshot, Step, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void AddStepIfChanged(TArray<FUnrealAssistantJsonPatchChange>& OutChanges, const FUnrealAssistantBlackboardPatchStep& Step)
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
		const TArray<FUnrealAssistantBlackboardPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantBlackboardPatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentRouteValue(LeftSnapshot, Step.Binding),
				GetCurrentRouteValue(RightSnapshot, Step.Binding)))
			{
				return false;
			}
		}

		return true;
	}

	void BuildStructureDiffFromSteps(
		const TArray<FUnrealAssistantBlackboardStructureStep>& StructureSteps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		OutChanges.Reserve(StructureSteps.Num());
		for (const FUnrealAssistantBlackboardStructureStep& Step : StructureSteps)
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
		const TArray<FUnrealAssistantBlackboardStructureStep>& StructureSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		if (!OutPreviewSnapshot.IsValid())
		{
			OutReason = TEXT("BlackboardData preview snapshot is invalid.");
			return false;
		}

		for (const FUnrealAssistantBlackboardStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("BlackboardData structure step is missing route metadata.");
				return false;
			}

			OutPreviewSnapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ActualSnapshot,
		const TArray<FUnrealAssistantBlackboardStructureStep>& StructureSteps)
	{
		for (const FUnrealAssistantBlackboardStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case EBlackboardStructureKind::Keys:
			{
				TArray<FUnrealAssistantBlackboardKeyDefinition> LiveDefinitions;
				if (!TryReadKeyDefinitionsFromSnapshotValue(GetCurrentStructureValue(ActualSnapshot, *Step.RouteSpec), LiveDefinitions) ||
					!AreBlackboardKeyDefinitionsEquivalent(Step.Keys, LiveDefinitions))
				{
					return false;
				}
				break;
			}

			default:
				return false;
			}
		}

		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBlackboardStructureStep>& OutSteps,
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
					FString::Printf(TEXT("BlackboardData structure route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlackboardDataStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("BlackboardData exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlackboardDataStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FBlackboardStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("BlackboardData structure routes currently support only exact /keys."),
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlackboardDataStructurePatchHint));
				return false;
			}

			FUnrealAssistantBlackboardStructureStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryBuildBlackboardKeyDefinitionsFromValue(Operation.Value, Step.Keys, ParseReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ParseReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					BlackboardDataStructurePatchHint));
				return false;
			}

			const int32 FirstLocalKeyId = GetSnapshotFirstLocalKeyId(BeforeSnapshot);
			Step.NewValue = MakeBlackboardKeysJsonValue(Step.Keys, FirstLocalKeyId);

			TArray<FUnrealAssistantBlackboardKeyDefinition> CurrentDefinitions;
			if (TryReadKeyDefinitionsFromSnapshotValue(Step.OldValue, CurrentDefinitions) &&
				AreBlackboardKeyDefinitionsEquivalent(CurrentDefinitions, Step.Keys))
			{
				OutWarnings.Add(TEXT("Patch '/keys' does not change the current BlackboardData key block and was skipped."));
				OutSteps.Pop();
				continue;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UBlackboardData* BlackboardData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBlackboardPatchStep>& OutSteps,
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
					FString::Printf(TEXT("BlackboardData route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FResolvedBlackboardKeyBinding Binding;
			FString ResolveReason;
			if (!TryParseKeyRoute(BlackboardData, Operation.Path, Binding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeValue(Binding, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentRouteValue(BeforeSnapshot, Binding);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current BlackboardData value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantBlackboardPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Binding = Binding;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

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

	bool TryApplyKeyTypePropertySpecs(
		UBlackboardKeyType* KeyType,
		const TArray<FUnrealAssistantBlackboardKeyTypePropertySpec>& PropertySpecs,
		FString& OutReason)
	{
		if (KeyType == nullptr)
		{
			OutReason = TEXT("Blackboard key_type object is null.");
			return false;
		}

		KeyType->Modify();
		for (const FUnrealAssistantBlackboardKeyTypePropertySpec& PropertySpec : PropertySpecs)
		{
			FProperty* LiveProperty = nullptr;
			if (!TryResolveObjectPropertyBinding(KeyType, PropertySpec.PropertyName, LiveProperty, OutReason))
			{
				OutReason = FString::Printf(TEXT("Blackboard key_type property '%s' is invalid. %s"), *PropertySpec.PropertyName, *OutReason);
				return false;
			}

			FPropertyChangedEvent PropertyChangedEvent(LiveProperty, EPropertyChangeType::ValueSet);
			KeyType->PreEditChange(LiveProperty);

			void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(KeyType);
			if (!TryApplyReflectedPropertyValue(LiveProperty, ValuePtr, PropertySpec.CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("Unable to apply blackboard key_type property '%s'. %s"), *PropertySpec.PropertyName, *OutReason);
				return false;
			}

			KeyType->PostEditChangeProperty(PropertyChangedEvent);
		}

		return true;
	}

	bool TryApplyStructureSteps(
		UBlackboardData* BlackboardData,
		const TArray<FUnrealAssistantBlackboardStructureStep>& StructureSteps,
		FString& OutReason)
	{
		if (BlackboardData == nullptr)
		{
			OutReason = TEXT("BlackboardData is null.");
			return false;
		}

		BlackboardData->Modify();
		BlackboardData->PreEditChange(nullptr);

		for (const FUnrealAssistantBlackboardStructureStep& Step : StructureSteps)
		{
			if (Step.RouteSpec == nullptr)
			{
				OutReason = TEXT("BlackboardData structure step is missing route metadata.");
				return false;
			}

			switch (Step.RouteSpec->Kind)
			{
			case EBlackboardStructureKind::Keys:
			{
				BlackboardData->Keys.Reset(Step.Keys.Num());
				for (const FUnrealAssistantBlackboardKeyDefinition& Definition : Step.Keys)
				{
					if (Definition.KeyTypeClass == nullptr)
					{
						OutReason = FString::Printf(TEXT("Blackboard key '%s' has no resolved key_type.class."), *Definition.Name);
						return false;
					}

					FBlackboardEntry Entry;
					Entry.EntryName = FName(*Definition.Name);
					Entry.bInstanceSynced = Definition.bInstanceSynced ? 1 : 0;
#if WITH_EDITORONLY_DATA
					Entry.EntryDescription = Definition.Description;
					Entry.EntryCategory = FName(*Definition.Category);
#endif

					UBlackboardKeyType* KeyType = NewObject<UBlackboardKeyType>(
						BlackboardData,
						Definition.KeyTypeClass,
						NAME_None,
						RF_Transactional);
					if (KeyType == nullptr)
					{
						OutReason = FString::Printf(TEXT("Failed to instantiate blackboard key_type '%s' for key '%s'."), *Definition.KeyTypeClass->GetPathName(), *Definition.Name);
						return false;
					}

					if (!TryApplyKeyTypePropertySpecs(KeyType, Definition.KeyTypeProperties, OutReason))
					{
						return false;
					}

					Entry.KeyType = KeyType;
					BlackboardData->Keys.Add(MoveTemp(Entry));
				}
				break;
			}

			default:
				OutReason = TEXT("Unsupported BlackboardData structure route kind.");
				return false;
			}
		}

		BlackboardData->UpdateIfHasSynchronizedKeys();
		BlackboardData->UpdateParentKeys();
		BlackboardData->UpdateKeyIDs();
		BlackboardData->PostEditChange();
		BlackboardData->MarkPackageDirty();
		return true;
	}

	bool TryApplyPatchSteps(UBlackboardData* BlackboardData, const TArray<FUnrealAssistantBlackboardPatchStep>& Steps, FString& OutReason)
	{
		if (BlackboardData == nullptr)
		{
			OutReason = TEXT("BlackboardData is null.");
			return false;
		}

		BlackboardData->Modify();
		BlackboardData->PreEditChange(nullptr);

		for (const FUnrealAssistantBlackboardPatchStep& Step : Steps)
		{
			if (!BlackboardData->Keys.IsValidIndex(Step.Binding.KeyIndex))
			{
				OutReason = FString::Printf(TEXT("Blackboard key index %d is no longer valid."), Step.Binding.KeyIndex);
				return false;
			}

			FBlackboardEntry& Entry = BlackboardData->Keys[Step.Binding.KeyIndex];
			if (Step.Binding.TargetKind == EBlackboardResolvedTargetKind::EntryField)
			{
				switch (Step.Binding.FieldKind)
				{
				case EBlackboardKeyFieldKind::Description:
#if WITH_EDITORONLY_DATA
					Entry.EntryDescription = Step.NewValue->AsString();
#else
					OutReason = TEXT("Blackboard key descriptions are editor-only and not writable in this build.");
					return false;
#endif
					break;

				case EBlackboardKeyFieldKind::Category:
#if WITH_EDITORONLY_DATA
					Entry.EntryCategory = FName(*Step.NewValue->AsString());
#else
					OutReason = TEXT("Blackboard key categories are editor-only and not writable in this build.");
					return false;
#endif
					break;

				case EBlackboardKeyFieldKind::InstanceSynced:
					Entry.bInstanceSynced = Step.NewValue->AsBool() ? 1 : 0;
					break;
				}

				continue;
			}

			if (Entry.KeyType == nullptr)
			{
				OutReason = FString::Printf(TEXT("Blackboard key '%s' has no key_type object."), *Step.Binding.KeyName);
				return false;
			}

			FProperty* LiveProperty = nullptr;
			if (!TryResolveObjectPropertyBinding(Entry.KeyType, Step.Binding.PropertyName, LiveProperty, OutReason))
			{
				return false;
			}

			Entry.KeyType->Modify();
			FPropertyChangedEvent PropertyChangedEvent(LiveProperty, EPropertyChangeType::ValueSet);
			Entry.KeyType->PreEditChange(LiveProperty);

			void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(Entry.KeyType);
			if (!TryApplyReflectedPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
			{
				return false;
			}

			Entry.KeyType->PostEditChangeProperty(PropertyChangedEvent);
		}

		BlackboardData->UpdateIfHasSynchronizedKeys();
		BlackboardData->UpdateParentKeys();
		BlackboardData->UpdateKeyIDs();
		BlackboardData->PostEditChange();
		BlackboardData->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UBlackboardData* BlackboardData,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlackboardData, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBlackboardPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, BlackboardData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantBlackboardPatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlackboardData assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save BlackboardData assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective BlackboardData changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(BlackboardData, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(BlackboardData, TEXT("BlackboardData"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlackboardData auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlackboardData, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live BlackboardData result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UBlackboardData* BlackboardData,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlackboardData, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBlackboardStructureStep> StructureSteps;
		if (!BuildStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, StructureSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGenerateStructurePreviewSnapshot(OutResult.BeforeSnapshot, StructureSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview"), BlackboardDataStructurePatchHint));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSteps(StructureSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlackboardData assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save BlackboardData assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective BlackboardData structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(BlackboardData, StructureSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), BlackboardDataStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(BlackboardData, TEXT("BlackboardData"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BlackboardData auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BlackboardData, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(OutResult.AfterSnapshot, StructureSteps))
		{
			OutResult.Warnings.Add(TEXT("Live BlackboardData structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantBlackboardDataWriter::ExecutePatch(
	const FAssetData& AssetData,
	UBlackboardData* BlackboardData,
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
			TEXT("BlackboardData Layer 2 exact /keys requests must currently be sent separately from BlackboardData Layer 1 routes under /keys/<key>/description|category|instance_synced|key_type/properties/<field>."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			BlackboardDataStructurePatchHint));
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, BlackboardData, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, BlackboardData, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
