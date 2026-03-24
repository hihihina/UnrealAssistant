#include "AI/UnrealAssistantBlackboardDataWriter.h"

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
	return ExecutePatchInternal(AssetData, BlackboardData, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
