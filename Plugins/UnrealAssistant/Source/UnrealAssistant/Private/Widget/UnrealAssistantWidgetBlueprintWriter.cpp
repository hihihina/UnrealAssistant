#include "Widget/UnrealAssistantWidgetBlueprintWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Blueprint/UnrealAssistantBlueprintGraphWriter.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Export/UnrealAssistantAssetExporter.h"
#include "FileHelpers.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Components/PanelSlot.h"
#include "Components/Widget.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"

namespace
{
	constexpr const TCHAR* WidgetPatchHint = TEXT("Use export_asset_json first and patch reflected widget_tree properties under /widget_tree/widgets/<name>/properties or /slot/properties.");

	enum class EUnrealAssistantResolvedValueKind : uint8
	{
		Bool,
		Int32,
		Int64,
		Double,
		Name,
		String,
		Text,
		Enum,
		Byte,
		Object,
		SoftObject,
		NameArray
	};

	enum class EUnrealAssistantWidgetTargetKind : uint8
	{
		DefaultField,
		VariableDefaultValue,
		WidgetProperty,
		SlotProperty
	};

	struct FUnrealAssistantResolvedBinding
	{
		UObject* TargetObject = nullptr;
		FProperty* RootProperty = nullptr;
		FProperty* LeafProperty = nullptr;
		void* LeafContainerPtr = nullptr;
		EUnrealAssistantResolvedValueKind ValueKind = EUnrealAssistantResolvedValueKind::String;
		const UEnum* Enum = nullptr;
	};

	struct FUnrealAssistantWidgetPatchStep
	{
		FString Op;
		FString Path;
		EUnrealAssistantWidgetTargetKind TargetKind = EUnrealAssistantWidgetTargetKind::DefaultField;
		FString FieldName;
		FString VariableName;
		FString WidgetName;
		TArray<FString> PropertyTokens;
		FUnrealAssistantResolvedBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	bool TryDeserializeJsonObject(const FString& JsonText, TSharedPtr<FJsonObject>& OutJsonObject)
	{
		OutJsonObject.Reset();
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		return FJsonSerializer::Deserialize(Reader, OutJsonObject) && OutJsonObject.IsValid();
	}

	bool IsGraphPatchPath(const FString& Path)
	{
		FString NormalizedPath = Path;
		NormalizedPath.TrimStartAndEndInline();
		return NormalizedPath.StartsWith(TEXT("/graphs/"), ESearchCase::CaseSensitive) ||
			NormalizedPath.StartsWith(TEXT("graphs/"), ESearchCase::CaseSensitive);
	}

	TSharedPtr<FJsonValue> CloneJsonValue(const TSharedPtr<FJsonValue>& Value);

	TSharedPtr<FJsonObject> CloneJsonObject(const TSharedPtr<FJsonObject>& Source)
	{
		TSharedPtr<FJsonObject> Clone = MakeShared<FJsonObject>();
		if (!Source.IsValid())
		{
			return Clone;
		}

		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Source->Values)
		{
			Clone->SetField(Pair.Key, CloneJsonValue(Pair.Value));
		}

		return Clone;
	}

	TSharedPtr<FJsonValue> CloneJsonValue(const TSharedPtr<FJsonValue>& Value)
	{
		if (!Value.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		switch (Value->Type)
		{
		case EJson::Null:
		case EJson::None:
			return MakeShared<FJsonValueNull>();
		case EJson::String:
			return MakeShared<FJsonValueString>(Value->AsString());
		case EJson::Number:
			return MakeShared<FJsonValueNumber>(Value->AsNumber());
		case EJson::Boolean:
			return MakeShared<FJsonValueBoolean>(Value->AsBool());
		case EJson::Array:
		{
			TArray<TSharedPtr<FJsonValue>> ClonedArray;
			ClonedArray.Reserve(Value->AsArray().Num());
			for (const TSharedPtr<FJsonValue>& Entry : Value->AsArray())
			{
				ClonedArray.Add(CloneJsonValue(Entry));
			}
			return MakeShared<FJsonValueArray>(ClonedArray);
		}
		case EJson::Object:
			return MakeShared<FJsonValueObject>(CloneJsonObject(Value->AsObject()));
		default:
			return MakeShared<FJsonValueNull>();
		}
	}

	bool AreJsonValuesEqual(const TSharedPtr<FJsonValue>& Left, const TSharedPtr<FJsonValue>& Right)
	{
		if (!Left.IsValid() && !Right.IsValid())
		{
			return true;
		}

		if (!Left.IsValid() || !Right.IsValid() || Left->Type != Right->Type)
		{
			return false;
		}

		switch (Left->Type)
		{
		case EJson::Null:
		case EJson::None:
			return true;
		case EJson::String:
			return Left->AsString() == Right->AsString();
		case EJson::Number:
			return FMath::IsNearlyEqual(Left->AsNumber(), Right->AsNumber());
		case EJson::Boolean:
			return Left->AsBool() == Right->AsBool();
		case EJson::Array:
		{
			const TArray<TSharedPtr<FJsonValue>>& LeftArray = Left->AsArray();
			const TArray<TSharedPtr<FJsonValue>>& RightArray = Right->AsArray();
			if (LeftArray.Num() != RightArray.Num())
			{
				return false;
			}

			for (int32 Index = 0; Index < LeftArray.Num(); ++Index)
			{
				if (!AreJsonValuesEqual(LeftArray[Index], RightArray[Index]))
				{
					return false;
				}
			}

			return true;
		}
		case EJson::Object:
		{
			const TSharedPtr<FJsonObject> LeftObject = Left->AsObject();
			const TSharedPtr<FJsonObject> RightObject = Right->AsObject();
			if (!LeftObject.IsValid() || !RightObject.IsValid() || LeftObject->Values.Num() != RightObject->Values.Num())
			{
				return false;
			}

			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : LeftObject->Values)
			{
				const TSharedPtr<FJsonValue>* RightValue = RightObject->Values.Find(Pair.Key);
				if (RightValue == nullptr || !AreJsonValuesEqual(Pair.Value, *RightValue))
				{
					return false;
				}
			}

			return true;
		}
		default:
			return false;
		}
	}

	FString GetBlueprintCompileStatusString(const UBlueprint* Blueprint)
	{
		if (Blueprint == nullptr)
		{
			return FString();
		}

		if (const UEnum* Enum = StaticEnum<EBlueprintStatus>())
		{
			return Enum->GetNameStringByValue(static_cast<int64>(Blueprint->Status));
		}

		return LexToString(static_cast<int32>(Blueprint->Status));
	}

	bool TryExportSnapshotJsonObject(
		const FAssetData& AssetData,
		UWidgetBlueprint* WidgetBlueprint,
		TSharedPtr<FJsonObject>& OutSnapshot,
		FUnrealAssistantCommandError& OutError)
	{
		FUnrealAssistantAssetExportResult ExportResult;
		if (!FUnrealAssistantAssetExporter::Export(
			AssetData,
			WidgetBlueprint,
			UnrealAssistant::Protocol::BridgeFullExportMode,
			ExportResult,
			OutError))
		{
			return false;
		}

		if (!TryDeserializeJsonObject(ExportResult.Json, OutSnapshot))
		{
			OutError.Code = TEXT("INTERNAL_ERROR");
			OutError.Message = TEXT("Failed to parse the exported WidgetBlueprint snapshot JSON.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Check the export_asset_json implementation for invalid JSON output.");
			return false;
		}

		return true;
	}

	bool IsBlueprintDefinedVariable(UBlueprint* Blueprint, const FString& VariableName)
	{
		if (Blueprint == nullptr)
		{
			return false;
		}

		const FName VariableFName(*VariableName);
		for (const FBPVariableDescription& VariableDescription : Blueprint->NewVariables)
		{
			if (VariableDescription.VarName == VariableFName)
			{
				return true;
			}
		}

		return false;
	}

	bool TryGetObjectFieldChecked(
		const TSharedPtr<FJsonObject>& Object,
		const FString& FieldName,
		TSharedPtr<FJsonObject>& OutFieldObject)
	{
		OutFieldObject.Reset();

		const TSharedPtr<FJsonObject>* FieldObject = nullptr;
		if (!Object.IsValid() || !Object->TryGetObjectField(FieldName, FieldObject) || FieldObject == nullptr || !FieldObject->IsValid())
		{
			return false;
		}

		OutFieldObject = *FieldObject;
		return true;
	}

	bool TryFindWidgetNodeRecursive(
		const TSharedPtr<FJsonValue>& WidgetValue,
		const FString& WidgetName,
		TSharedPtr<FJsonObject>& OutWidgetObject)
	{
		if (!WidgetValue.IsValid() || WidgetValue->Type != EJson::Object)
		{
			return false;
		}

		const TSharedPtr<FJsonObject> WidgetObject = WidgetValue->AsObject();
		FString CandidateName;
		if (WidgetObject.IsValid() && WidgetObject->TryGetStringField(TEXT("name"), CandidateName) && CandidateName == WidgetName)
		{
			OutWidgetObject = WidgetObject;
			return true;
		}

		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (WidgetObject.IsValid() && WidgetObject->TryGetArrayField(TEXT("children"), Children) && Children != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& ChildValue : *Children)
			{
				if (TryFindWidgetNodeRecursive(ChildValue, WidgetName, OutWidgetObject))
				{
					return true;
				}
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* NamedSlots = nullptr;
		if (WidgetObject.IsValid() && WidgetObject->TryGetArrayField(TEXT("named_slots"), NamedSlots) && NamedSlots != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& SlotValue : *NamedSlots)
			{
				if (!SlotValue.IsValid() || SlotValue->Type != EJson::Object)
				{
					continue;
				}

				const TSharedPtr<FJsonObject> SlotObject = SlotValue->AsObject();
				const TSharedPtr<FJsonValue>* ContentValue = SlotObject->Values.Find(TEXT("content"));
				if (ContentValue != nullptr && TryFindWidgetNodeRecursive(*ContentValue, WidgetName, OutWidgetObject))
				{
					return true;
				}
			}
		}

		return false;
	}

	bool TryFindWidgetSnapshotObject(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& WidgetName,
		TSharedPtr<FJsonObject>& OutWidgetObject)
	{
		OutWidgetObject.Reset();

		TSharedPtr<FJsonObject> WidgetTreeObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("widget_tree"), WidgetTreeObject))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* RootValue = WidgetTreeObject->Values.Find(TEXT("root"));
		if (RootValue != nullptr && TryFindWidgetNodeRecursive(*RootValue, WidgetName, OutWidgetObject))
		{
			return true;
		}

		const TArray<TSharedPtr<FJsonValue>>* NamedSlotBindings = nullptr;
		if (WidgetTreeObject->TryGetArrayField(TEXT("named_slot_bindings"), NamedSlotBindings) && NamedSlotBindings != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& BindingValue : *NamedSlotBindings)
			{
				if (!BindingValue.IsValid() || BindingValue->Type != EJson::Object)
				{
					continue;
				}

				const TSharedPtr<FJsonObject> BindingObject = BindingValue->AsObject();
				const TSharedPtr<FJsonValue>* ContentValue = BindingObject->Values.Find(TEXT("content"));
				if (ContentValue != nullptr && TryFindWidgetNodeRecursive(*ContentValue, WidgetName, OutWidgetObject))
				{
					return true;
				}
			}
		}

		return false;
	}

	bool TryGetNestedSnapshotValue(
		const TSharedPtr<FJsonObject>& Object,
		const TArray<FString>& PropertyTokens,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		if (!Object.IsValid() || PropertyTokens.IsEmpty())
		{
			OutReason = TEXT("Snapshot object or property tokens are invalid.");
			return false;
		}

		TSharedPtr<FJsonObject> CurrentObject = Object;
		for (int32 Index = 0; Index < PropertyTokens.Num(); ++Index)
		{
			const FString& Token = PropertyTokens[Index];
			const TSharedPtr<FJsonValue>* ExistingValue = CurrentObject->Values.Find(Token);
			if (ExistingValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Snapshot field '%s' was not found."), *Token);
				return false;
			}

			if (Index == PropertyTokens.Num() - 1)
			{
				OutValue = *ExistingValue;
				return true;
			}

			if (!ExistingValue->IsValid() || (*ExistingValue)->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Snapshot field '%s' is not an object."), *Token);
				return false;
			}

			CurrentObject = (*ExistingValue)->AsObject();
		}

		OutReason = TEXT("Failed to resolve the snapshot property chain.");
		return false;
	}

	bool TrySetNestedSnapshotValue(
		const TSharedPtr<FJsonObject>& Object,
		const TArray<FString>& PropertyTokens,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		if (!Object.IsValid() || PropertyTokens.IsEmpty())
		{
			OutReason = TEXT("Snapshot object or property tokens are invalid.");
			return false;
		}

		TSharedPtr<FJsonObject> CurrentObject = Object;
		for (int32 Index = 0; Index < PropertyTokens.Num(); ++Index)
		{
			const FString& Token = PropertyTokens[Index];
			if (Index == PropertyTokens.Num() - 1)
			{
				CurrentObject->SetField(Token, CloneJsonValue(NewValue));
				return true;
			}

			const TSharedPtr<FJsonValue>* ExistingValue = CurrentObject->Values.Find(Token);
			if (ExistingValue == nullptr || !ExistingValue->IsValid() || (*ExistingValue)->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Snapshot field '%s' is missing or not an object."), *Token);
				return false;
			}

			CurrentObject = (*ExistingValue)->AsObject();
		}

		OutReason = TEXT("Failed to set the snapshot property chain.");
		return false;
	}

	bool TryFindWidget(UWidgetBlueprint* WidgetBlueprint, const FString& WidgetName, UWidget*& OutWidget)
	{
		OutWidget = nullptr;
		if (WidgetBlueprint == nullptr || WidgetName.IsEmpty())
		{
			return false;
		}

		if (WidgetBlueprint->WidgetTree != nullptr)
		{
			OutWidget = WidgetBlueprint->WidgetTree->FindWidget(FName(*WidgetName));
		}

		if (OutWidget == nullptr && WidgetBlueprint->GeneratedClass != nullptr)
		{
			if (const UWidgetBlueprintGeneratedClass* GeneratedClass = Cast<UWidgetBlueprintGeneratedClass>(WidgetBlueprint->GeneratedClass))
			{
				if (UWidgetTree* ArchetypeTree = GeneratedClass->GetWidgetTreeArchetype())
				{
					OutWidget = ArchetypeTree->FindWidget(FName(*WidgetName));
				}
			}
		}

		return OutWidget != nullptr;
	}

	bool TryResolveObjectReference(
		const FString& InputPath,
		UObject*& OutObject,
		FString& OutObjectPath,
		FString& OutStableReference,
		FString& OutReason)
	{
		OutObject = nullptr;
		OutObjectPath.Reset();
		OutStableReference.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			return true;
		}

		FString ObjectPath = Candidate;
		UObject* ResolvedObject = FindObject<UObject>(nullptr, *Candidate);
		if (ResolvedObject == nullptr)
		{
			const FSoftObjectPath SoftObjectPath(Candidate);
			if (!SoftObjectPath.IsValid())
			{
				OutReason = FString::Printf(TEXT("Object reference '%s' is not a valid Unreal object path."), *InputPath);
				return false;
			}

			ResolvedObject = SoftObjectPath.TryLoad();
			ObjectPath = SoftObjectPath.ToString();
		}

		if (ResolvedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Object reference '%s' could not be loaded."), *InputPath);
			return false;
		}

		OutObject = ResolvedObject;
		OutObjectPath = OutObject->GetPathName();
		OutStableReference = OutObject->IsAsset() ? OutObject->GetOutermost()->GetName() : OutObjectPath;
		return true;
	}

	bool TryResolveEnumValueByName(
		const UEnum* Enum,
		const FString& InputName,
		int64& OutValue,
		FString& OutCanonicalName)
	{
		OutValue = 0;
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
			const FString CanonicalName = Enum->GetNameStringByIndex(Index);
			const FString FullyQualifiedName = Enum->GetNameByIndex(Index).ToString();
			const FString DisplayName = Enum->GetDisplayNameTextByIndex(Index).ToString();
			if (CanonicalName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				FullyQualifiedName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				DisplayName.Equals(TrimmedInput, ESearchCase::IgnoreCase))
			{
				OutValue = Enum->GetValueByIndex(Index);
				OutCanonicalName = CanonicalName;
				return true;
			}
		}

		return false;
	}

	bool TryResolvePropertyBinding(
		UObject* TargetObject,
		const TArray<FName>& PropertyChain,
		FUnrealAssistantResolvedBinding& OutBinding,
		FString& OutReason)
	{
		if (TargetObject == nullptr || PropertyChain.IsEmpty())
		{
			OutReason = TEXT("Missing target object or property chain.");
			return false;
		}

		void* CurrentContainerPtr = TargetObject;
		UStruct* CurrentStruct = TargetObject->GetClass();
		FProperty* RootProperty = nullptr;
		FProperty* LeafProperty = nullptr;
		void* LeafContainerPtr = nullptr;

		for (int32 Index = 0; Index < PropertyChain.Num(); ++Index)
		{
			FProperty* Property = CurrentStruct != nullptr ? CurrentStruct->FindPropertyByName(PropertyChain[Index]) : nullptr;
			if (Property == nullptr)
			{
				const FString StructName = CurrentStruct != nullptr ? CurrentStruct->GetName() : TEXT("<null>");
				OutReason = FString::Printf(TEXT("Property '%s' was not found on '%s'."), *PropertyChain[Index].ToString(), *StructName);
				return false;
			}

			if (Index == 0)
			{
				RootProperty = Property;
			}

			if (Index == PropertyChain.Num() - 1)
			{
				LeafProperty = Property;
				LeafContainerPtr = CurrentContainerPtr;
				break;
			}

			FStructProperty* StructProperty = CastField<FStructProperty>(Property);
			if (StructProperty == nullptr)
			{
				OutReason = FString::Printf(TEXT("Intermediate property '%s' is not a struct."), *PropertyChain[Index].ToString());
				return false;
			}

			CurrentContainerPtr = StructProperty->ContainerPtrToValuePtr<void>(CurrentContainerPtr);
			CurrentStruct = StructProperty->Struct;
		}

		OutBinding.TargetObject = TargetObject;
		OutBinding.RootProperty = RootProperty;
		OutBinding.LeafProperty = LeafProperty;
		OutBinding.LeafContainerPtr = LeafContainerPtr;
		OutBinding.Enum = nullptr;

		if (CastField<FBoolProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Bool;
			return true;
		}

		if (CastField<FIntProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Int32;
			return true;
		}

		if (CastField<FInt64Property>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Int64;
			return true;
		}

		if (CastField<FFloatProperty>(LeafProperty) || CastField<FDoubleProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Double;
			return true;
		}

		if (CastField<FNameProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Name;
			return true;
		}

		if (CastField<FStrProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::String;
			return true;
		}

		if (CastField<FTextProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Text;
			return true;
		}

		if (FEnumProperty* EnumProperty = CastField<FEnumProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Enum;
			OutBinding.Enum = EnumProperty->GetEnum();
			return true;
		}

		if (FByteProperty* ByteProperty = CastField<FByteProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Byte;
			OutBinding.Enum = ByteProperty->Enum;
			return true;
		}

		if (CastField<FSoftObjectProperty>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::SoftObject;
			return true;
		}

		if (CastField<FObjectPropertyBase>(LeafProperty))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Object;
			return true;
		}

		if (FArrayProperty* ArrayProperty = CastField<FArrayProperty>(LeafProperty))
		{
			if (CastField<FNameProperty>(ArrayProperty->Inner))
			{
				OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::NameArray;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Property '%s' is not part of the supported WidgetBlueprint write types."), *LeafProperty->GetName());
		return false;
	}

	bool TryCanonicalizeValue(
		const FUnrealAssistantResolvedBinding& Binding,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutCanonicalValue.Reset();

		switch (Binding.ValueKind)
		{
		case EUnrealAssistantResolvedValueKind::Bool:
			if (!InputValue.IsValid() || InputValue->Type != EJson::Boolean)
			{
				OutReason = TEXT("Expected a boolean value.");
				return false;
			}
			OutCanonicalValue = MakeShared<FJsonValueBoolean>(InputValue->AsBool());
			return true;

		case EUnrealAssistantResolvedValueKind::Int32:
		{
			if (!InputValue.IsValid() || InputValue->Type != EJson::Number)
			{
				OutReason = TEXT("Expected a number value.");
				return false;
			}

			const double Number = InputValue->AsNumber();
			const double Rounded = FMath::RoundToDouble(Number);
			if (!FMath::IsNearlyEqual(Number, Rounded) ||
				Rounded < static_cast<double>(MIN_int32) ||
				Rounded > static_cast<double>(MAX_int32))
			{
				OutReason = TEXT("Expected an int32-compatible integer value.");
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueNumber>(Rounded);
			return true;
		}

		case EUnrealAssistantResolvedValueKind::Int64:
		{
			if (!InputValue.IsValid() || InputValue->Type != EJson::Number)
			{
				OutReason = TEXT("Expected a number value.");
				return false;
			}

			const double Number = InputValue->AsNumber();
			const double Rounded = FMath::RoundToDouble(Number);
			if (!FMath::IsNearlyEqual(Number, Rounded))
			{
				OutReason = TEXT("Expected an int64-compatible integer value.");
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueNumber>(Rounded);
			return true;
		}

		case EUnrealAssistantResolvedValueKind::Double:
			if (!InputValue.IsValid() || InputValue->Type != EJson::Number)
			{
				OutReason = TEXT("Expected a number value.");
				return false;
			}
			OutCanonicalValue = MakeShared<FJsonValueNumber>(InputValue->AsNumber());
			return true;

		case EUnrealAssistantResolvedValueKind::Name:
		case EUnrealAssistantResolvedValueKind::String:
		case EUnrealAssistantResolvedValueKind::Text:
		{
			FString StringValue;
			if (!InputValue.IsValid() || !InputValue->TryGetString(StringValue))
			{
				OutReason = TEXT("Expected a string value.");
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueString>(StringValue);
			return true;
		}

		case EUnrealAssistantResolvedValueKind::Enum:
		{
			FString EnumName;
			if (!InputValue.IsValid() || !InputValue->TryGetString(EnumName))
			{
				OutReason = TEXT("Expected an enum name string.");
				return false;
			}

			int64 EnumValue = 0;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(Binding.Enum, EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for '%s'."), *EnumName, Binding.Enum != nullptr ? *Binding.Enum->GetName() : TEXT("<null>"));
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}

		case EUnrealAssistantResolvedValueKind::Byte:
		{
			if (Binding.Enum != nullptr)
			{
				FString EnumName;
				if (!InputValue.IsValid() || !InputValue->TryGetString(EnumName))
				{
					OutReason = TEXT("Expected an enum name string.");
					return false;
				}

				int64 EnumValue = 0;
				FString CanonicalName;
				if (!TryResolveEnumValueByName(Binding.Enum, EnumName, EnumValue, CanonicalName))
				{
					OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for '%s'."), *EnumName, *Binding.Enum->GetName());
					return false;
				}

				OutCanonicalValue = MakeShared<FJsonValueString>(CanonicalName);
				return true;
			}

			if (!InputValue.IsValid() || InputValue->Type != EJson::Number)
			{
				OutReason = TEXT("Expected a byte-compatible number value.");
				return false;
			}

			const double Number = InputValue->AsNumber();
			const double Rounded = FMath::RoundToDouble(Number);
			if (!FMath::IsNearlyEqual(Number, Rounded) || Rounded < 0.0 || Rounded > 255.0)
			{
				OutReason = TEXT("Expected a byte-compatible integer value.");
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueNumber>(Rounded);
			return true;
		}

		case EUnrealAssistantResolvedValueKind::Object:
		case EUnrealAssistantResolvedValueKind::SoftObject:
		{
			if (!InputValue.IsValid() || InputValue->Type == EJson::Null)
			{
				OutCanonicalValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			FString ObjectReference;
			if (!InputValue->TryGetString(ObjectReference))
			{
				OutReason = TEXT("Expected an object reference string.");
				return false;
			}

			UObject* ResolvedObject = nullptr;
			FString ResolvedObjectPath;
			FString StableReference;
			if (!TryResolveObjectReference(ObjectReference, ResolvedObject, ResolvedObjectPath, StableReference, OutReason))
			{
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueString>(StableReference);
			return true;
		}

		case EUnrealAssistantResolvedValueKind::NameArray:
		{
			if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
			{
				OutReason = TEXT("Expected an array of strings.");
				return false;
			}

			TArray<TSharedPtr<FJsonValue>> CanonicalValues;
			CanonicalValues.Reserve(InputValue->AsArray().Num());
			for (const TSharedPtr<FJsonValue>& Entry : InputValue->AsArray())
			{
				FString Value;
				if (!Entry.IsValid() || !Entry->TryGetString(Value) || Value.IsEmpty())
				{
					OutReason = TEXT("Expected an array of non-empty strings.");
					return false;
				}
				CanonicalValues.Add(MakeShared<FJsonValueString>(Value));
			}
			OutCanonicalValue = MakeShared<FJsonValueArray>(CanonicalValues);
			return true;
		}

		default:
			OutReason = TEXT("Unsupported property type for WidgetBlueprint patching.");
			return false;
		}
	}

	bool TryApplyCanonicalValue(
		const FUnrealAssistantResolvedBinding& Binding,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		if (Binding.LeafProperty == nullptr || Binding.TargetObject == nullptr)
		{
			OutReason = TEXT("Binding is incomplete.");
			return false;
		}

		void* ValuePtr = Binding.LeafProperty->ContainerPtrToValuePtr<void>(Binding.LeafContainerPtr);
		if (ValuePtr == nullptr)
		{
			OutReason = TEXT("Failed to resolve the target value pointer.");
			return false;
		}

		switch (Binding.ValueKind)
		{
		case EUnrealAssistantResolvedValueKind::Bool:
			CastFieldChecked<FBoolProperty>(Binding.LeafProperty)->SetPropertyValue(ValuePtr, NewValue->AsBool());
			return true;

		case EUnrealAssistantResolvedValueKind::Int32:
			CastFieldChecked<FIntProperty>(Binding.LeafProperty)->SetPropertyValue(ValuePtr, static_cast<int32>(FMath::RoundToInt(NewValue->AsNumber())));
			return true;

		case EUnrealAssistantResolvedValueKind::Int64:
			CastFieldChecked<FInt64Property>(Binding.LeafProperty)->SetPropertyValue(ValuePtr, static_cast<int64>(FMath::RoundToDouble(NewValue->AsNumber())));
			return true;

		case EUnrealAssistantResolvedValueKind::Double:
			if (FFloatProperty* FloatProperty = CastField<FFloatProperty>(Binding.LeafProperty))
			{
				FloatProperty->SetPropertyValue(ValuePtr, static_cast<float>(NewValue->AsNumber()));
				return true;
			}

			CastFieldChecked<FDoubleProperty>(Binding.LeafProperty)->SetPropertyValue(ValuePtr, NewValue->AsNumber());
			return true;

		case EUnrealAssistantResolvedValueKind::Name:
			CastFieldChecked<FNameProperty>(Binding.LeafProperty)->SetPropertyValue(ValuePtr, FName(*NewValue->AsString()));
			return true;

		case EUnrealAssistantResolvedValueKind::String:
			CastFieldChecked<FStrProperty>(Binding.LeafProperty)->SetPropertyValue(ValuePtr, NewValue->AsString());
			return true;

		case EUnrealAssistantResolvedValueKind::Text:
			CastFieldChecked<FTextProperty>(Binding.LeafProperty)->SetPropertyValue(ValuePtr, FText::FromString(NewValue->AsString()));
			return true;

		case EUnrealAssistantResolvedValueKind::Enum:
		case EUnrealAssistantResolvedValueKind::Byte:
		case EUnrealAssistantResolvedValueKind::Object:
		case EUnrealAssistantResolvedValueKind::SoftObject:
		{
			FString ImportText;
			if (Binding.ValueKind == EUnrealAssistantResolvedValueKind::Enum || (Binding.ValueKind == EUnrealAssistantResolvedValueKind::Byte && Binding.Enum != nullptr))
			{
				ImportText = NewValue->AsString();
			}
			else if (Binding.ValueKind == EUnrealAssistantResolvedValueKind::Byte)
			{
				ImportText = LexToString(static_cast<uint8>(FMath::RoundToInt(NewValue->AsNumber())));
			}
			else
			{
				const FString StableReference = NewValue->AsString();
				if (StableReference.IsEmpty())
				{
					ImportText = TEXT("None");
				}
				else
				{
					UObject* ResolvedObject = nullptr;
					FString ResolvedObjectPath;
					FString StableOutput;
					if (!TryResolveObjectReference(StableReference, ResolvedObject, ResolvedObjectPath, StableOutput, OutReason))
					{
						return false;
					}
					ImportText = ResolvedObjectPath;
				}
			}

			if (!Binding.LeafProperty->ImportText_Direct(*ImportText, ValuePtr, Binding.TargetObject, PPF_None, GWarn))
			{
				OutReason = FString::Printf(TEXT("Property '%s' rejected value '%s'."), *Binding.LeafProperty->GetName(), *ImportText);
				return false;
			}
			return true;
		}

		case EUnrealAssistantResolvedValueKind::NameArray:
		{
			const TArray<TSharedPtr<FJsonValue>>& ArrayValues = NewValue->AsArray();
			FArrayProperty* ArrayProperty = CastFieldChecked<FArrayProperty>(Binding.LeafProperty);
			FNameProperty* InnerNameProperty = CastFieldChecked<FNameProperty>(ArrayProperty->Inner);
			FScriptArrayHelper ArrayHelper(ArrayProperty, ValuePtr);
			ArrayHelper.EmptyValues();
			ArrayHelper.Resize(ArrayValues.Num());
			for (int32 Index = 0; Index < ArrayValues.Num(); ++Index)
			{
				InnerNameProperty->SetPropertyValue(ArrayHelper.GetRawPtr(Index), FName(*ArrayValues[Index]->AsString()));
			}
			return true;
		}

		default:
			OutReason = TEXT("Unsupported property type for WidgetBlueprint patching.");
			return false;
		}
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = WidgetPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	TArray<FString> TokenizePatchPath(const FString& Path)
	{
		FString TrimmedPath = Path;
		TrimmedPath.TrimStartAndEndInline();
		TrimmedPath.RemoveFromStart(TEXT("/"));

		TArray<FString> Tokens;
		TrimmedPath.ParseIntoArray(Tokens, TEXT("/"), true);
		return Tokens;
	}

	bool TryResolveDefaultTarget(
		UWidgetBlueprint* WidgetBlueprint,
		const FString& FieldName,
		FUnrealAssistantWidgetPatchStep& OutStep,
		FString& OutReason)
	{
		if (WidgetBlueprint == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint is null.");
			return false;
		}

		OutStep.TargetKind = EUnrealAssistantWidgetTargetKind::DefaultField;
		OutStep.FieldName = FieldName;

		if (FieldName == TEXT("palette_category"))
		{
			return TryResolvePropertyBinding(WidgetBlueprint, { TEXT("PaletteCategory") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("can_call_initialized_without_player_context"))
		{
			return TryResolvePropertyBinding(WidgetBlueprint, { TEXT("bCanCallInitializedWithoutPlayerContext") }, OutStep.Binding, OutReason);
		}

		OutReason = FString::Printf(TEXT("Default field '%s' is not writable on WidgetBlueprint assets."), *FieldName);
		return false;
	}

	bool TryResolveVariableTarget(
		UWidgetBlueprint* WidgetBlueprint,
		const FString& VariableName,
		FUnrealAssistantWidgetPatchStep& OutStep,
		FString& OutReason)
	{
		if (WidgetBlueprint == nullptr || WidgetBlueprint->GeneratedClass == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint generated class is unavailable.");
			return false;
		}

		if (!IsBlueprintDefinedVariable(WidgetBlueprint, VariableName))
		{
			OutReason = FString::Printf(TEXT("Variable '%s' is not a WidgetBlueprint-defined variable."), *VariableName);
			return false;
		}

		UObject* BlueprintCDO = WidgetBlueprint->GeneratedClass->GetDefaultObject();
		if (BlueprintCDO == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint generated class does not have a default object.");
			return false;
		}

		OutStep.TargetKind = EUnrealAssistantWidgetTargetKind::VariableDefaultValue;
		OutStep.VariableName = VariableName;
		return TryResolvePropertyBinding(BlueprintCDO, { FName(*VariableName) }, OutStep.Binding, OutReason);
	}

	bool TryResolveWidgetPropertyTarget(
		UWidgetBlueprint* WidgetBlueprint,
		const FString& WidgetName,
		const TArray<FString>& PropertyTokens,
		bool bSlotProperty,
		FUnrealAssistantWidgetPatchStep& OutStep,
		FString& OutReason)
	{
		if (PropertyTokens.IsEmpty())
		{
			OutReason = TEXT("Widget property path is empty.");
			return false;
		}

		UWidget* Widget = nullptr;
		if (!TryFindWidget(WidgetBlueprint, WidgetName, Widget))
		{
			OutReason = FString::Printf(TEXT("Widget '%s' was not found in the WidgetBlueprint tree."), *WidgetName);
			return false;
		}

		UObject* TargetObject = Widget;
		if (bSlotProperty)
		{
			if (Widget->Slot == nullptr)
			{
				OutReason = FString::Printf(TEXT("Widget '%s' does not currently have a writable slot object."), *WidgetName);
				return false;
			}
			TargetObject = Widget->Slot;
		}

		TArray<FName> PropertyChain;
		PropertyChain.Reserve(PropertyTokens.Num());
		for (const FString& Token : PropertyTokens)
		{
			PropertyChain.Add(FName(*Token));
		}

		OutStep.TargetKind = bSlotProperty
			? EUnrealAssistantWidgetTargetKind::SlotProperty
			: EUnrealAssistantWidgetTargetKind::WidgetProperty;
		OutStep.WidgetName = WidgetName;
		OutStep.PropertyTokens = PropertyTokens;
		return TryResolvePropertyBinding(TargetObject, PropertyChain, OutStep.Binding, OutReason);
	}

	bool TryGetSnapshotValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FUnrealAssistantWidgetPatchStep& Step,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("Snapshot is invalid.");
			return false;
		}

		switch (Step.TargetKind)
		{
		case EUnrealAssistantWidgetTargetKind::DefaultField:
		{
			TSharedPtr<FJsonObject> DefaultsObject;
			if (!TryGetObjectFieldChecked(Snapshot, TEXT("defaults"), DefaultsObject))
			{
				OutReason = TEXT("Snapshot is missing the defaults object.");
				return false;
			}

			const TSharedPtr<FJsonValue>* ExistingValue = DefaultsObject->Values.Find(Step.FieldName);
			if (ExistingValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Snapshot field '/defaults/%s' was not found."), *Step.FieldName);
				return false;
			}

			OutValue = *ExistingValue;
			return true;
		}

		case EUnrealAssistantWidgetTargetKind::VariableDefaultValue:
		{
			TSharedPtr<FJsonObject> VariablesObject;
			if (!TryGetObjectFieldChecked(Snapshot, TEXT("variables"), VariablesObject))
			{
				OutReason = TEXT("Snapshot is missing the variables object.");
				return false;
			}

			TSharedPtr<FJsonObject> VariableObject;
			if (!TryGetObjectFieldChecked(VariablesObject, Step.VariableName, VariableObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot variable '%s' was not found."), *Step.VariableName);
				return false;
			}

			const TSharedPtr<FJsonValue>* ExistingValue = VariableObject->Values.Find(TEXT("default_value"));
			if (ExistingValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Snapshot variable '%s' is missing default_value."), *Step.VariableName);
				return false;
			}

			OutValue = *ExistingValue;
			return true;
		}

		case EUnrealAssistantWidgetTargetKind::WidgetProperty:
		case EUnrealAssistantWidgetTargetKind::SlotProperty:
		{
			TSharedPtr<FJsonObject> WidgetObject;
			if (!TryFindWidgetSnapshotObject(Snapshot, Step.WidgetName, WidgetObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot widget '%s' was not found."), *Step.WidgetName);
				return false;
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			if (Step.TargetKind == EUnrealAssistantWidgetTargetKind::WidgetProperty)
			{
				if (!TryGetObjectFieldChecked(WidgetObject, TEXT("properties"), PropertiesObject))
				{
					OutReason = FString::Printf(TEXT("Snapshot widget '%s' is missing the properties object."), *Step.WidgetName);
					return false;
				}
			}
			else
			{
				TSharedPtr<FJsonObject> SlotObject;
				if (!TryGetObjectFieldChecked(WidgetObject, TEXT("slot"), SlotObject))
				{
					OutReason = FString::Printf(TEXT("Snapshot widget '%s' is missing the slot object."), *Step.WidgetName);
					return false;
				}

				if (!TryGetObjectFieldChecked(SlotObject, TEXT("properties"), PropertiesObject))
				{
					OutReason = FString::Printf(TEXT("Snapshot widget '%s' slot is missing the properties object."), *Step.WidgetName);
					return false;
				}
			}

			return TryGetNestedSnapshotValue(PropertiesObject, Step.PropertyTokens, OutValue, OutReason);
		}

		default:
			OutReason = TEXT("Unsupported WidgetBlueprint patch target.");
			return false;
		}
	}

	bool ApplyStepToSnapshot(
		const FUnrealAssistantWidgetPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		if (!Snapshot.IsValid())
		{
			OutReason = TEXT("Snapshot is invalid.");
			return false;
		}

		switch (Step.TargetKind)
		{
		case EUnrealAssistantWidgetTargetKind::DefaultField:
		{
			TSharedPtr<FJsonObject> DefaultsObject;
			if (!TryGetObjectFieldChecked(Snapshot, TEXT("defaults"), DefaultsObject))
			{
				OutReason = TEXT("Snapshot is missing the defaults object.");
				return false;
			}

			DefaultsObject->SetField(Step.FieldName, CloneJsonValue(Step.NewValue));
			return true;
		}

		case EUnrealAssistantWidgetTargetKind::VariableDefaultValue:
		{
			TSharedPtr<FJsonObject> VariablesObject;
			if (!TryGetObjectFieldChecked(Snapshot, TEXT("variables"), VariablesObject))
			{
				OutReason = TEXT("Snapshot is missing the variables object.");
				return false;
			}

			TSharedPtr<FJsonObject> VariableObject;
			if (!TryGetObjectFieldChecked(VariablesObject, Step.VariableName, VariableObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot variable '%s' was not found."), *Step.VariableName);
				return false;
			}

			VariableObject->SetField(TEXT("default_value"), CloneJsonValue(Step.NewValue));
			return true;
		}

		case EUnrealAssistantWidgetTargetKind::WidgetProperty:
		case EUnrealAssistantWidgetTargetKind::SlotProperty:
		{
			TSharedPtr<FJsonObject> WidgetObject;
			if (!TryFindWidgetSnapshotObject(Snapshot, Step.WidgetName, WidgetObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot widget '%s' was not found."), *Step.WidgetName);
				return false;
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			if (Step.TargetKind == EUnrealAssistantWidgetTargetKind::WidgetProperty)
			{
				if (!TryGetObjectFieldChecked(WidgetObject, TEXT("properties"), PropertiesObject))
				{
					OutReason = FString::Printf(TEXT("Snapshot widget '%s' is missing the properties object."), *Step.WidgetName);
					return false;
				}
			}
			else
			{
				TSharedPtr<FJsonObject> SlotObject;
				if (!TryGetObjectFieldChecked(WidgetObject, TEXT("slot"), SlotObject))
				{
					OutReason = FString::Printf(TEXT("Snapshot widget '%s' is missing the slot object."), *Step.WidgetName);
					return false;
				}

				if (!TryGetObjectFieldChecked(SlotObject, TEXT("properties"), PropertiesObject))
				{
					OutReason = FString::Printf(TEXT("Snapshot widget '%s' slot is missing the properties object."), *Step.WidgetName);
					return false;
				}
			}

			return TrySetNestedSnapshotValue(PropertiesObject, Step.PropertyTokens, Step.NewValue, OutReason);
		}

		default:
			OutReason = TEXT("Unsupported WidgetBlueprint patch target.");
			return false;
		}
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		UWidgetBlueprint* WidgetBlueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantWidgetPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError,
		FString& OutWarning)
	{
		OutStep = {};
		OutWarning.Reset();

		const FString AssetPath = AssetData.PackageName.ToString();
		const FString NormalizedOp = Operation.Op.TrimStartAndEnd().ToLower();
		if (NormalizedOp.IsEmpty())
		{
			OutError = MakePatchError(TEXT("INVALID_REQUEST"), TEXT("Patch operation is missing the op field."), AssetPath, Operation.Path);
			return false;
		}

		if (NormalizedOp != TEXT("replace"))
		{
			OutError = MakePatchError(
				TEXT("UNSUPPORTED_OPERATION"),
				FString::Printf(TEXT("WidgetBlueprint patch operation '%s' is not supported."), *Operation.Op),
				AssetPath,
				Operation.Path,
				TEXT("WidgetBlueprint write support currently uses replace only."));
			return false;
		}

		if (!Operation.Value.IsValid())
		{
			OutError = MakePatchError(TEXT("INVALID_REQUEST"), TEXT("replace patch op requires a value."), AssetPath, Operation.Path);
			return false;
		}

		OutStep.Op = NormalizedOp;
		OutStep.Path = Operation.Path;

		const TArray<FString> Tokens = TokenizePatchPath(Operation.Path);
		if (Tokens.IsEmpty())
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), TEXT("Patch path is empty."), AssetPath, Operation.Path);
			return false;
		}

		FString ResolveReason;
		if (Tokens[0] == TEXT("defaults") && Tokens.Num() == 2)
		{
			if (!TryResolveDefaultTarget(WidgetBlueprint, Tokens[1], OutStep, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
				return false;
			}
		}
		else if (Tokens[0] == TEXT("variables") && Tokens.Num() == 3 && Tokens[2] == TEXT("default_value"))
		{
			if (!TryResolveVariableTarget(WidgetBlueprint, Tokens[1], OutStep, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
				return false;
			}
		}
		else if (Tokens[0] == TEXT("widget_tree") && Tokens.Num() >= 5 && Tokens[1] == TEXT("widgets"))
		{
			const FString& WidgetName = Tokens[2];
			if (Tokens[3] == TEXT("properties"))
			{
				TArray<FString> PropertyTokens = Tokens;
				PropertyTokens.RemoveAt(0, 4);
				if (!TryResolveWidgetPropertyTarget(WidgetBlueprint, WidgetName, PropertyTokens, false, OutStep, ResolveReason))
				{
					OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}
			}
			else if (Tokens.Num() >= 6 && Tokens[3] == TEXT("slot") && Tokens[4] == TEXT("properties"))
			{
				TArray<FString> PropertyTokens = Tokens;
				PropertyTokens.RemoveAt(0, 5);
				if (!TryResolveWidgetPropertyTarget(WidgetBlueprint, WidgetName, PropertyTokens, true, OutStep, ResolveReason))
				{
					OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}
			}
			else
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("Path '%s' is not a supported WidgetBlueprint write route."), *Operation.Path),
					AssetPath,
					Operation.Path);
				return false;
			}
		}
		else
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_PATH"),
				FString::Printf(TEXT("Path '%s' is not a writable WidgetBlueprint patch route."), *Operation.Path),
				AssetPath,
				Operation.Path);
			return false;
		}

		FString SnapshotReason;
		if (!TryGetSnapshotValue(BeforeSnapshot, OutStep, OutStep.OldValue, SnapshotReason))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), SnapshotReason, AssetPath, Operation.Path);
			return false;
		}

		FString CanonicalizeReason;
		if (!TryCanonicalizeValue(OutStep.Binding, Operation.Value, OutStep.NewValue, CanonicalizeReason))
		{
			OutError = MakePatchError(TEXT("TYPE_MISMATCH"), CanonicalizeReason, AssetPath, Operation.Path);
			return false;
		}

		if (AreJsonValuesEqual(OutStep.OldValue, OutStep.NewValue))
		{
			OutWarning = FString::Printf(TEXT("Patch '%s' does not change the current value and was skipped."), *Operation.Path);
		}

		return true;
	}

	TSharedPtr<FJsonObject> BuildDiffObject(const TArray<FUnrealAssistantWidgetPatchStep>& PatchSteps)
	{
		TSharedPtr<FJsonObject> DiffObject = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Changes;
		Changes.Reserve(PatchSteps.Num());

		for (const FUnrealAssistantWidgetPatchStep& Step : PatchSteps)
		{
			TSharedPtr<FJsonObject> ChangeObject = MakeShared<FJsonObject>();
			ChangeObject->SetStringField(TEXT("op"), Step.Op);
			ChangeObject->SetStringField(TEXT("path"), Step.Path);
			ChangeObject->SetField(TEXT("before"), CloneJsonValue(Step.OldValue));
			ChangeObject->SetField(TEXT("after"), CloneJsonValue(Step.NewValue));
			Changes.Add(MakeShared<FJsonValueObject>(ChangeObject));
		}

		DiffObject->SetNumberField(TEXT("count"), PatchSteps.Num());
		DiffObject->SetArrayField(TEXT("changes"), Changes);
		return DiffObject;
	}

	TSharedPtr<FJsonObject> MakeSkippedResult(const FString& Reason)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("attempted"), false);
		Result->SetBoolField(TEXT("success"), true);
		Result->SetBoolField(TEXT("skipped"), true);
		Result->SetStringField(TEXT("reason"), Reason);
		return Result;
	}

	TSharedPtr<FJsonObject> MakeCompileResult(UBlueprint* Blueprint, bool bAttempted, bool bSuccess, int32 ErrorCount, int32 WarningCount)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("attempted"), bAttempted);
		Result->SetBoolField(TEXT("success"), bSuccess);
		Result->SetBoolField(TEXT("skipped"), !bAttempted);
		Result->SetStringField(TEXT("status"), GetBlueprintCompileStatusString(Blueprint));
		Result->SetNumberField(TEXT("error_count"), ErrorCount);
		Result->SetNumberField(TEXT("warning_count"), WarningCount);
		return Result;
	}

	TSharedPtr<FJsonObject> MakeSaveResult(UPackage* Package, bool bAttempted, bool bSuccess, const FString& Reason = FString())
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("attempted"), bAttempted);
		Result->SetBoolField(TEXT("success"), bSuccess);
		Result->SetBoolField(TEXT("skipped"), !bAttempted);
		Result->SetStringField(TEXT("package_name"), Package != nullptr ? Package->GetName() : FString());
		if (!Reason.IsEmpty())
		{
			Result->SetStringField(TEXT("reason"), Reason);
		}
		return Result;
	}

	bool TryApplyStepToLiveWidgetBlueprint(UWidgetBlueprint* WidgetBlueprint, const FUnrealAssistantWidgetPatchStep& Step, FString& OutReason)
	{
		if (WidgetBlueprint == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint is null.");
			return false;
		}

		UObject* TargetObject = Step.Binding.TargetObject;
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint patch target object is null.");
			return false;
		}

		WidgetBlueprint->Modify();
		if (WidgetBlueprint->GeneratedClass != nullptr)
		{
			WidgetBlueprint->GeneratedClass->Modify();
		}
		TargetObject->Modify();

		FPropertyChangedEvent PropertyChangedEvent(Step.Binding.RootProperty, EPropertyChangeType::ValueSet);
		TargetObject->PreEditChange(Step.Binding.RootProperty);

		if (!TryApplyCanonicalValue(Step.Binding, Step.NewValue, OutReason))
		{
			return false;
		}

		TargetObject->PostEditChangeProperty(PropertyChangedEvent);
		return true;
	}

	bool IsCompileSuccessful(const UBlueprint* Blueprint, int32 ErrorCount)
	{
		return Blueprint != nullptr && ErrorCount == 0 && Blueprint->Status != BS_Error;
	}

	bool TryCompileBlueprint(
		UBlueprint* Blueprint,
		TSharedPtr<FJsonObject>& OutCompileResult,
		FUnrealAssistantCommandError& OutError)
	{
		FCompilerResultsLog CompilerLog;
		FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::None, &CompilerLog);

		const bool bSuccess = IsCompileSuccessful(Blueprint, CompilerLog.NumErrors);
		OutCompileResult = MakeCompileResult(Blueprint, true, bSuccess, CompilerLog.NumErrors, CompilerLog.NumWarnings);
		if (bSuccess)
		{
			return true;
		}

		OutError = {
			TEXT("COMPILE_FAILED"),
			FString::Printf(TEXT("WidgetBlueprint '%s' failed to compile after applying the patch."), Blueprint != nullptr ? *Blueprint->GetPathName() : TEXT("<null>")),
			Blueprint != nullptr ? Blueprint->GetPathName() : FString(),
			FString(),
			TEXT("Review compile_result for the compiler status and retry with a safer patch.")
		};
		return false;
	}

	bool TrySaveBlueprint(
		UBlueprint* Blueprint,
		TSharedPtr<FJsonObject>& OutSaveResult,
		FUnrealAssistantCommandError& OutError)
	{
		if (Blueprint == nullptr)
		{
			OutError = {
				TEXT("SAVE_FAILED"),
				TEXT("WidgetBlueprint is null and cannot be saved."),
				FString(),
				FString(),
				FString()
			};
			return false;
		}

		UPackage* Package = Blueprint->GetPackage();
		TArray<UPackage*> PackagesToSave = { Package };
		const bool bSaveSuccess = Package != nullptr && UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, false);
		OutSaveResult = MakeSaveResult(Package, true, bSaveSuccess);

		if (bSaveSuccess)
		{
			return true;
		}

		OutError = {
			TEXT("SAVE_FAILED"),
			FString::Printf(TEXT("WidgetBlueprint package '%s' failed to save."), Package != nullptr ? *Package->GetName() : TEXT("<null>")),
			Blueprint->GetPathName(),
			FString(),
			TEXT("Check whether the package is writable or currently locked by source control.")
		};
		return false;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UWidgetBlueprint* WidgetBlueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantWidgetPatchStep>& OutPatchSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutPatchSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantWidgetPatchStep Step;
			FUnrealAssistantCommandError Error;
			FString Warning;
			if (!TryBuildPatchStep(AssetData, WidgetBlueprint, BeforeSnapshot, Operation, Step, Error, Warning))
			{
				OutErrors.Add(MoveTemp(Error));
				continue;
			}

			if (!Warning.IsEmpty())
			{
				OutWarnings.Add(MoveTemp(Warning));
				continue;
			}

			OutPatchSteps.Add(MoveTemp(Step));
		}

		return OutErrors.IsEmpty();
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantWidgetPatchStep>& PatchSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FUnrealAssistantCommandError& OutError)
	{
		OutPreviewSnapshot = CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantWidgetPatchStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!ApplyStepToSnapshot(Step, OutPreviewSnapshot, ApplyReason))
			{
				OutError = {
					TEXT("INTERNAL_ERROR"),
					ApplyReason,
					FString(),
					Step.Path,
					TEXT("Check the exported WidgetBlueprint snapshot shape for unsupported differences.")
				};
				return false;
			}
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UWidgetBlueprint* WidgetBlueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!TryExportSnapshotJsonObject(AssetData, WidgetBlueprint, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantWidgetPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, WidgetBlueprint, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.PlannedChangeCount = PatchSteps.Num();
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		OutResult.PreviewDiff = BuildDiffObject(PatchSteps);

		if (bDryRun)
		{
			OutResult.CompileResult = MakeSkippedResult(TEXT("Dry-run does not compile WidgetBlueprint assets."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("Dry-run does not save WidgetBlueprint assets."));
			return true;
		}

		if (PatchSteps.IsEmpty())
		{
			OutResult.AfterSnapshot = CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.CompileResult = MakeSkippedResult(TEXT("No effective WidgetBlueprint changes were planned."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("No effective WidgetBlueprint changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		for (const FUnrealAssistantWidgetPatchStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!TryApplyStepToLiveWidgetBlueprint(WidgetBlueprint, Step, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.Path));
				return false;
			}
		}

		FBlueprintEditorUtils::MarkBlueprintAsModified(WidgetBlueprint);

		if (bAutoCompile)
		{
			FUnrealAssistantCommandError CompileError;
			if (!TryCompileBlueprint(WidgetBlueprint, OutResult.CompileResult, CompileError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(CompileError));
				return false;
			}
		}
		else
		{
			OutResult.CompileResult = MakeSkippedResult(TEXT("WidgetBlueprint auto-compile is disabled in settings."));
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!TrySaveBlueprint(WidgetBlueprint, OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = MakeSkippedResult(TEXT("WidgetBlueprint auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!TryExportSnapshotJsonObject(AssetData, WidgetBlueprint, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!AreJsonValuesEqual(MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot), MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live WidgetBlueprint result differs from the dry-run preview snapshot after compile/save."));
		}

		return true;
	}
}

bool FUnrealAssistantWidgetBlueprintWriter::ExecutePatch(
	const FAssetData& AssetData,
	UWidgetBlueprint* WidgetBlueprint,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	bool bHasGraphOperations = false;
	bool bHasNonGraphOperations = false;
	for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
	{
		if (IsGraphPatchPath(Operation.Path))
		{
			bHasGraphOperations = true;
		}
		else
		{
			bHasNonGraphOperations = true;
		}
	}

	if (bHasGraphOperations && bHasNonGraphOperations)
	{
		OutResult = {};
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("WidgetBlueprint property patches and WidgetBlueprint graph patches cannot be mixed in the same request yet."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			TEXT("Send graph routes under /graphs/... in a separate apply_patch request.")
		});
		return false;
	}

	if (bHasGraphOperations)
	{
		return FUnrealAssistantBlueprintGraphWriter::ExecutePatch(
			AssetData,
			Cast<UBlueprint>(WidgetBlueprint),
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	return ExecutePatchInternal(AssetData, WidgetBlueprint, PatchOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
}
