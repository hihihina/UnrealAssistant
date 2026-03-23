#include "Data/UnrealAssistantDataAssetWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/DataAsset.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* DataAssetPatchHint = TEXT("Use export_asset_json first and patch top-level editable reflected properties via /properties/<PropertyName>.");
	constexpr const TCHAR* DataAssetPropertyRoot = TEXT("/properties/");

	struct FResolvedDataAssetPropertyBinding
	{
		FString PropertyName;
		FProperty* Property = nullptr;
	};

	struct FUnrealAssistantDataAssetPatchStep
	{
		FResolvedDataAssetPropertyBinding Binding;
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

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = DataAssetPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool ShouldPatchProperty(const FProperty* Property)
	{
		if (Property == nullptr)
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

		return Property->HasAnyPropertyFlags(CPF_Edit);
	}

	bool TryParsePropertyPath(const FString& Path, FString& OutPropertyName, FString& OutReason)
	{
		OutPropertyName.Reset();
		const FString NormalizedPath = NormalizePatchPath(Path);
		if (!NormalizedPath.StartsWith(DataAssetPropertyRoot, ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("DataAsset writable routes must start with /properties/.");
			return false;
		}

		OutPropertyName = NormalizedPath.RightChop(FString(DataAssetPropertyRoot).Len());
		if (OutPropertyName.IsEmpty() || OutPropertyName.Contains(TEXT("/")))
		{
			OutReason = TEXT("DataAsset property patch paths must be shaped like /properties/<PropertyName>.");
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonObject> FindPropertyEntry(const TSharedPtr<FJsonObject>& Snapshot, const FString& PropertyName)
	{
		if (!Snapshot.IsValid())
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* Properties = nullptr;
		if (!Snapshot->TryGetArrayField(TEXT("properties"), Properties) || Properties == nullptr)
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

	TSharedPtr<FJsonValue> GetCurrentPropertyValue(const TSharedPtr<FJsonObject>& Snapshot, const FString& PropertyName)
	{
		const TSharedPtr<FJsonObject> EntryObject = FindPropertyEntry(Snapshot, PropertyName);
		if (!EntryObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* Value = EntryObject->Values.Find(TEXT("value"));
		return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
	}

	bool TryResolvePropertyBinding(
		UDataAsset* DataAsset,
		const FString& PropertyName,
		FResolvedDataAssetPropertyBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (DataAsset == nullptr)
		{
			OutReason = TEXT("DataAsset is null.");
			return false;
		}

		FProperty* Property = DataAsset->GetClass()->FindPropertyByName(FName(*PropertyName));
		if (Property == nullptr)
		{
			OutReason = FString::Printf(TEXT("DataAsset property '%s' does not exist."), *PropertyName);
			return false;
		}

		if (!ShouldPatchProperty(Property))
		{
			OutReason = FString::Printf(TEXT("DataAsset property '%s' is not an editable reflected property."), *PropertyName);
			return false;
		}

		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = Property;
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

	bool TryReadNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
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

	bool TryResolveEnumValueByName(const UEnum* Enum, const FString& InputName, int64& OutValue, FString& OutCanonicalName)
	{
		OutCanonicalName.Reset();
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
				OutValue = CandidateValue;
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

	bool TryCanonicalizePropertyValue(
		FProperty* Property,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		if (Property == nullptr)
		{
			OutReason = TEXT("Target property is null.");
			return false;
		}

		if (CastField<FBoolProperty>(Property) != nullptr)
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

		if (CastField<FIntProperty>(Property) != nullptr || CastField<FInt64Property>(Property) != nullptr ||
			CastField<FFloatProperty>(Property) != nullptr || CastField<FDoubleProperty>(Property) != nullptr)
		{
			double NumericValue = 0.0;
			if (!TryReadNumber(InputValue, NumericValue))
			{
				OutReason = TEXT("Expected a numeric value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumericValue);
			return true;
		}

		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an enum name string.");
				return false;
			}

			int64 EnumValue = 0;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumProperty->GetEnum(), EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *EnumName, *Property->GetName());
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}

		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			if (ByteProperty->Enum != nullptr)
			{
				FString EnumName;
				if (!TryReadString(InputValue, EnumName))
				{
					OutReason = TEXT("Expected an enum name string.");
					return false;
				}

				int64 EnumValue = 0;
				FString CanonicalName;
				if (!TryResolveEnumValueByName(ByteProperty->Enum, EnumName, EnumValue, CanonicalName))
				{
					OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *EnumName, *Property->GetName());
					return false;
				}

				OutValue = MakeShared<FJsonValueString>(CanonicalName);
				return true;
			}

			if (InputValue.IsValid() && InputValue->Type == EJson::Boolean)
			{
				OutValue = MakeShared<FJsonValueBoolean>(InputValue->AsBool());
				return true;
			}

			double NumericValue = 0.0;
			if (!TryReadNumber(InputValue, NumericValue))
			{
				OutReason = TEXT("Expected a boolean or numeric uint8-compatible value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(static_cast<double>(FMath::Clamp(FMath::RoundToInt(NumericValue), 0, 255)));
			return true;
		}

		if (CastField<FNameProperty>(Property) != nullptr || CastField<FStrProperty>(Property) != nullptr || CastField<FTextProperty>(Property) != nullptr)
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
				OutValue = MakeShared<FJsonValueNull>();
				return true;
			}

			UObject* LoadedObject = nullptr;
			if (!TryLoadReferencedObject(ReferencePath, ObjectProperty->PropertyClass, LoadedObject, OutReason))
			{
				return false;
			}

			OutValue = MakeObjectReferenceJsonValue(LoadedObject, ReferencePath);
			return true;
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
			{
				OutReason = TEXT("Expected an array value.");
				return false;
			}

			TArray<TSharedPtr<FJsonValue>> CanonicalArray;
			for (const TSharedPtr<FJsonValue>& EntryValue : InputValue->AsArray())
			{
				TSharedPtr<FJsonValue> CanonicalEntry;
				FString EntryReason;
				if (!TryCanonicalizePropertyValue(ArrayProperty->Inner, EntryValue, CanonicalEntry, EntryReason))
				{
					OutReason = FString::Printf(TEXT("Array element is invalid: %s"), *EntryReason);
					return false;
				}

				CanonicalArray.Add(CanonicalEntry);
			}

			OutValue = MakeShared<FJsonValueArray>(CanonicalArray);
			return true;
		}

		OutReason = FString::Printf(TEXT("Property '%s' uses an unsupported DataAsset patch type."), *Property->GetName());
		return false;
	}

	bool TryApplyPropertyValue(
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

		if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(Property))
		{
			BoolProperty->SetPropertyValue(ValuePtr, CanonicalValue->AsBool());
			return true;
		}

		if (const FIntProperty* IntProperty = CastField<FIntProperty>(Property))
		{
			IntProperty->SetPropertyValue(ValuePtr, static_cast<int32>(FMath::RoundToInt(CanonicalValue->AsNumber())));
			return true;
		}

		if (const FInt64Property* Int64Property = CastField<FInt64Property>(Property))
		{
			Int64Property->SetPropertyValue(ValuePtr, static_cast<int64>(FMath::RoundToDouble(CanonicalValue->AsNumber())));
			return true;
		}

		if (const FFloatProperty* FloatProperty = CastField<FFloatProperty>(Property))
		{
			FloatProperty->SetPropertyValue(ValuePtr, static_cast<float>(CanonicalValue->AsNumber()));
			return true;
		}

		if (const FDoubleProperty* DoubleProperty = CastField<FDoubleProperty>(Property))
		{
			DoubleProperty->SetPropertyValue(ValuePtr, CanonicalValue->AsNumber());
			return true;
		}

		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			int64 EnumValue = 0;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumProperty->GetEnum(), CanonicalValue->AsString(), EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *CanonicalValue->AsString(), *Property->GetName());
				return false;
			}

			EnumProperty->GetUnderlyingProperty()->SetIntPropertyValue(ValuePtr, EnumValue);
			return true;
		}

		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			if (ByteProperty->Enum != nullptr)
			{
				int64 EnumValue = 0;
				FString CanonicalName;
				if (!TryResolveEnumValueByName(ByteProperty->Enum, CanonicalValue->AsString(), EnumValue, CanonicalName))
				{
					OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *CanonicalValue->AsString(), *Property->GetName());
					return false;
				}

				ByteProperty->SetPropertyValue(ValuePtr, static_cast<uint8>(EnumValue));
				return true;
			}

			const uint8 ByteValue = CanonicalValue->Type == EJson::Boolean
				? static_cast<uint8>(CanonicalValue->AsBool() ? 1 : 0)
				: static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(CanonicalValue->AsNumber()), 0, 255));
			ByteProperty->SetPropertyValue(ValuePtr, ByteValue);
			return true;
		}

		if (const FNameProperty* NameProperty = CastField<FNameProperty>(Property))
		{
			NameProperty->SetPropertyValue(ValuePtr, FName(*CanonicalValue->AsString()));
			return true;
		}

		if (const FStrProperty* StringProperty = CastField<FStrProperty>(Property))
		{
			StringProperty->SetPropertyValue(ValuePtr, CanonicalValue->AsString());
			return true;
		}

		if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
		{
			TextProperty->SetPropertyValue(ValuePtr, FText::FromString(CanonicalValue->AsString()));
			return true;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			UObject* LoadedObject = nullptr;
			if (CanonicalValue.IsValid() && CanonicalValue->Type == EJson::Object)
			{
				FString ReferencePath;
				bool bExplicitNull = false;
				if (!TryExtractReferencePath(CanonicalValue, ReferencePath, bExplicitNull, OutReason))
				{
					return false;
				}

				if (!bExplicitNull && !ReferencePath.IsEmpty() && !TryLoadReferencedObject(ReferencePath, ObjectProperty->PropertyClass, LoadedObject, OutReason))
				{
					return false;
				}
			}

			ObjectProperty->SetObjectPropertyValue(ValuePtr, LoadedObject);
			return true;
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			const TArray<TSharedPtr<FJsonValue>>& ArrayValues = CanonicalValue->AsArray();
			FScriptArrayHelper ArrayHelper(ArrayProperty, ValuePtr);
			ArrayHelper.Resize(ArrayValues.Num());
			for (int32 Index = 0; Index < ArrayValues.Num(); ++Index)
			{
				FString EntryReason;
				if (!TryApplyPropertyValue(ArrayProperty->Inner, ArrayHelper.GetRawPtr(Index), ArrayValues[Index], EntryReason))
				{
					OutReason = FString::Printf(TEXT("Failed to apply array element %d: %s"), Index, *EntryReason);
					return false;
				}
			}

			return true;
		}

		OutReason = FString::Printf(TEXT("Property '%s' uses an unsupported DataAsset patch type."), *Property->GetName());
		return false;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantDataAssetPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantDataAssetPatchStep& Step : Steps)
		{
			const TSharedPtr<FJsonObject> EntryObject = FindPropertyEntry(OutPreviewSnapshot, Step.Binding.PropertyName);
			if (!EntryObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("Preview snapshot is missing DataAsset property '%s'."), *Step.Binding.PropertyName);
				return false;
			}

			EntryObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	void AddStepIfChanged(TArray<FUnrealAssistantJsonPatchChange>& OutChanges, const FUnrealAssistantDataAssetPatchStep& Step)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = FString::Printf(TEXT("/properties/%s"), *Step.Binding.PropertyName);
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
	}

	bool DoWritableRouteValuesMatch(
		const TArray<FUnrealAssistantDataAssetPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantDataAssetPatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentPropertyValue(LeftSnapshot, Step.Binding.PropertyName),
				GetCurrentPropertyValue(RightSnapshot, Step.Binding.PropertyName)))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UDataAsset* DataAsset,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantDataAssetPatchStep>& OutSteps,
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
					FString::Printf(TEXT("DataAsset route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FString PropertyName;
			FString ParseReason;
			if (!TryParsePropertyPath(Operation.Path, PropertyName, ParseReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), ParseReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			FResolvedDataAssetPropertyBinding Binding;
			FString ResolveReason;
			if (!TryResolvePropertyBinding(DataAsset, PropertyName, Binding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizePropertyValue(Binding.Property, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentPropertyValue(BeforeSnapshot, Binding.PropertyName);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current DataAsset value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantDataAssetPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Binding = Binding;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyPatchSteps(UDataAsset* DataAsset, const TArray<FUnrealAssistantDataAssetPatchStep>& Steps, FString& OutReason)
	{
		if (DataAsset == nullptr)
		{
			OutReason = TEXT("DataAsset is null.");
			return false;
		}

		DataAsset->Modify();
		DataAsset->PreEditChange(nullptr);
		for (const FUnrealAssistantDataAssetPatchStep& Step : Steps)
		{
			void* ValuePtr = Step.Binding.Property->ContainerPtrToValuePtr<void>(DataAsset);
			if (ValuePtr == nullptr)
			{
				OutReason = FString::Printf(TEXT("DataAsset property '%s' has no writable storage."), *Step.Binding.PropertyName);
				return false;
			}

			FString ApplyReason;
			if (!TryApplyPropertyValue(Step.Binding.Property, ValuePtr, Step.NewValue, ApplyReason))
			{
				OutReason = FString::Printf(TEXT("Failed to apply DataAsset property '%s': %s"), *Step.Binding.PropertyName, *ApplyReason);
				return false;
			}
		}

		DataAsset->PostEditChange();
		DataAsset->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UDataAsset* DataAsset,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, DataAsset, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantDataAssetPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, DataAsset, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantDataAssetPatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("DataAsset assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save DataAsset assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective DataAsset changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(DataAsset, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(DataAsset, TEXT("DataAsset"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("DataAsset auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, DataAsset, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live DataAsset result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantDataAssetWriter::ExecutePatch(
	const FAssetData& AssetData,
	UDataAsset* DataAsset,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, DataAsset, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
