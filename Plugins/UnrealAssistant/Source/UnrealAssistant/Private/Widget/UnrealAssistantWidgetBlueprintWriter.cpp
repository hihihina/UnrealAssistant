#include "Widget/UnrealAssistantWidgetBlueprintWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Blueprint/UnrealAssistantBlueprintGraphWriter.h"
#include "Animation/WidgetAnimation.h"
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
#include "WidgetBlueprintEditorUtils.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/NamedSlotInterface.h"
#include "Components/PanelSlot.h"
#include "Components/PanelWidget.h"
#include "Components/Widget.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"

namespace
{
	constexpr const TCHAR* WidgetPatchHint = TEXT("Use export_asset_json first and patch reflected widget_tree properties under /widget_tree/widgets/<name>/properties or /slot/properties.");
	constexpr const TCHAR* WidgetStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /widget_tree block. Do not mix exact /widget_tree with WidgetBlueprint Layer 1 property routes or /graphs/... in the same request.");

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

	struct FUnrealAssistantWidgetStructurePropertyAssignment
	{
		TArray<FString> PropertyTokens;
		FString PropertyPath;
		TSharedPtr<FJsonValue> Value;
	};

	struct FCanonicalWidgetTreeNode;

	struct FCanonicalWidgetTreeNamedSlotContent
	{
		FString SlotName;
		TSharedPtr<FCanonicalWidgetTreeNode> Content;
	};

	struct FCanonicalWidgetTreeNode
	{
		FString Name;
		FString ClassPath;
		UClass* WidgetClass = nullptr;
		bool bIsVariable = false;
		bool bHasLabel = false;
		FString Label;
		bool bHasToolTipText = false;
		FString ToolTipText;
		bool bHasAccessibleText = false;
		FString AccessibleText;
		bool bHasVisibility = false;
		FString Visibility;
		bool bHasRenderOpacity = false;
		double RenderOpacity = 1.0;
		FString ExpectedSlotClassPath;
		UClass* ExpectedSlotClass = nullptr;
		TArray<FUnrealAssistantWidgetStructurePropertyAssignment> WidgetProperties;
		TArray<FUnrealAssistantWidgetStructurePropertyAssignment> SlotProperties;
		TArray<TSharedPtr<FCanonicalWidgetTreeNode>> Children;
		TArray<FCanonicalWidgetTreeNamedSlotContent> NamedSlots;
	};

	struct FCanonicalWidgetTree
	{
		TSharedPtr<FCanonicalWidgetTreeNode> Root;
		TArray<FCanonicalWidgetTreeNamedSlotContent> NamedSlotBindings;
	};

	struct FUnrealAssistantWidgetStructurePatchStep
	{
		FString Op;
		FString Path;
		FCanonicalWidgetTree WidgetTree;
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

	bool IsWidgetTreeStructurePatchPath(const FString& Path)
	{
		FString NormalizedPath = Path;
		NormalizedPath.TrimStartAndEndInline();
		return NormalizedPath.Equals(TEXT("/widget_tree"), ESearchCase::CaseSensitive) ||
			NormalizedPath.Equals(TEXT("widget_tree"), ESearchCase::CaseSensitive);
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

	bool AreJsonValuesCompatibleForWidgetStructurePreview(
		const TSharedPtr<FJsonValue>& Expected,
		const TSharedPtr<FJsonValue>& Actual)
	{
		if (!Expected.IsValid() && !Actual.IsValid())
		{
			return true;
		}

		if (!Expected.IsValid() || !Actual.IsValid() || Expected->Type != Actual->Type)
		{
			return false;
		}

		switch (Expected->Type)
		{
		case EJson::Null:
		case EJson::None:
			return true;
		case EJson::String:
			return Expected->AsString() == Actual->AsString();
		case EJson::Number:
			return FMath::IsNearlyEqual(Expected->AsNumber(), Actual->AsNumber());
		case EJson::Boolean:
			return Expected->AsBool() == Actual->AsBool();
		case EJson::Array:
		{
			const TArray<TSharedPtr<FJsonValue>>& ExpectedArray = Expected->AsArray();
			const TArray<TSharedPtr<FJsonValue>>& ActualArray = Actual->AsArray();
			if (ExpectedArray.Num() != ActualArray.Num())
			{
				return false;
			}

			for (int32 Index = 0; Index < ExpectedArray.Num(); ++Index)
			{
				if (!AreJsonValuesCompatibleForWidgetStructurePreview(ExpectedArray[Index], ActualArray[Index]))
				{
					return false;
				}
			}

			return true;
		}
		case EJson::Object:
		{
			const TSharedPtr<FJsonObject> ExpectedObject = Expected->AsObject();
			const TSharedPtr<FJsonObject> ActualObject = Actual->AsObject();
			if (!ExpectedObject.IsValid() || !ActualObject.IsValid())
			{
				return false;
			}

			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : ExpectedObject->Values)
			{
				const TSharedPtr<FJsonValue>* ActualValue = ActualObject->Values.Find(Pair.Key);
				if (ActualValue == nullptr || !AreJsonValuesCompatibleForWidgetStructurePreview(Pair.Value, *ActualValue))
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

	bool TryReadJsonString(const TSharedPtr<FJsonValue>& Value, FString& OutString)
	{
		OutString.Reset();
		return Value.IsValid() && Value->TryGetString(OutString);
	}

	bool TryReadJsonBool(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
	{
		OutBool = false;
		return Value.IsValid() && Value->Type == EJson::Boolean && (OutBool = Value->AsBool(), true);
	}

	bool TryReadJsonBoolLike(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
	{
		if (TryReadJsonBool(Value, OutBool))
		{
			return true;
		}

		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}
		const double NumericValue = Value->AsNumber();

		if (FMath::IsNearlyEqual(NumericValue, 0.0))
		{
			OutBool = false;
			return true;
		}

		if (FMath::IsNearlyEqual(NumericValue, 1.0))
		{
			OutBool = true;
			return true;
		}

		return false;
	}

	bool TryReadJsonNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		OutNumber = 0.0;
		return Value.IsValid() && Value->Type == EJson::Number && (OutNumber = Value->AsNumber(), true);
	}

	bool TryResolveWidgetClassPath(
		const FString& InputClassPath,
		UClass*& OutWidgetClass,
		FString& OutCanonicalClassPath,
		FString& OutReason)
	{
		OutWidgetClass = nullptr;
		OutCanonicalClassPath.Reset();

		const FString TrimmedClassPath = InputClassPath.TrimStartAndEnd();
		if (TrimmedClassPath.IsEmpty())
		{
			OutReason = TEXT("Widget tree entries require a non-empty class path.");
			return false;
		}

		UClass* ResolvedClass = FindObject<UClass>(nullptr, *TrimmedClassPath);
		if (ResolvedClass == nullptr)
		{
			const FSoftClassPath SoftClassPath(TrimmedClassPath);
			ResolvedClass = SoftClassPath.TryLoadClass<UWidget>();
		}

		if (ResolvedClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("Widget class '%s' could not be loaded."), *InputClassPath);
			return false;
		}

		if (!ResolvedClass->IsChildOf(UWidget::StaticClass()))
		{
			OutReason = FString::Printf(TEXT("Widget class '%s' is not a UWidget subclass."), *ResolvedClass->GetPathName());
			return false;
		}

		if (ResolvedClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			OutReason = FString::Printf(TEXT("Widget class '%s' is not instantiable."), *ResolvedClass->GetPathName());
			return false;
		}

		OutWidgetClass = ResolvedClass;
		OutCanonicalClassPath = ResolvedClass->GetPathName();
		return true;
	}

	bool TryResolvePanelSlotClassPath(
		const FString& InputClassPath,
		UClass*& OutSlotClass,
		FString& OutCanonicalClassPath,
		FString& OutReason)
	{
		OutSlotClass = nullptr;
		OutCanonicalClassPath.Reset();

		if (InputClassPath.TrimStartAndEnd().IsEmpty())
		{
			return true;
		}

		UClass* ResolvedClass = FindObject<UClass>(nullptr, *InputClassPath);
		if (ResolvedClass == nullptr)
		{
			const FSoftClassPath SoftClassPath(InputClassPath);
			ResolvedClass = SoftClassPath.TryLoadClass<UPanelSlot>();
		}

		if (ResolvedClass == nullptr || !ResolvedClass->IsChildOf(UPanelSlot::StaticClass()))
		{
			OutReason = FString::Printf(TEXT("PanelSlot class '%s' could not be resolved as a valid PanelSlot subclass."), *InputClassPath);
			return false;
		}

		OutSlotClass = ResolvedClass;
		OutCanonicalClassPath = ResolvedClass->GetPathName();
		return true;
	}

	void SortWidgetStructurePropertyAssignments(TArray<FUnrealAssistantWidgetStructurePropertyAssignment>& Assignments)
	{
		Assignments.Sort([](const FUnrealAssistantWidgetStructurePropertyAssignment& Left, const FUnrealAssistantWidgetStructurePropertyAssignment& Right)
		{
			return Left.PropertyPath < Right.PropertyPath;
		});
	}

	void CollectWidgetStructurePropertyAssignmentsRecursive(
		const TSharedPtr<FJsonObject>& Object,
		const TArray<FString>& Prefix,
		TArray<FUnrealAssistantWidgetStructurePropertyAssignment>& OutAssignments)
	{
		if (!Object.IsValid())
		{
			return;
		}

		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Object->Values)
		{
			TArray<FString> PropertyTokens = Prefix;
			PropertyTokens.Add(Pair.Key);

			// /widget_tree snapshots already carry slot topology in the dedicated "slot" object.
			// Ignore the mirrored runtime-only UWidget::Slot reference so exported snapshots remain replayable after rebuilds.
			if (PropertyTokens.Num() == 1 && PropertyTokens[0].Equals(TEXT("Slot"), ESearchCase::CaseSensitive))
			{
				continue;
			}

			if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Object)
			{
				CollectWidgetStructurePropertyAssignmentsRecursive(Pair.Value->AsObject(), PropertyTokens, OutAssignments);
				continue;
			}

			FUnrealAssistantWidgetStructurePropertyAssignment Assignment;
			Assignment.PropertyTokens = MoveTemp(PropertyTokens);
			Assignment.PropertyPath = FString::Join(Assignment.PropertyTokens, TEXT("."));
			Assignment.Value = CloneJsonValue(Pair.Value);
			OutAssignments.Add(MoveTemp(Assignment));
		}
	}

	void CollectWidgetStructurePropertyAssignments(
		const TSharedPtr<FJsonObject>& Object,
		TArray<FUnrealAssistantWidgetStructurePropertyAssignment>& OutAssignments)
	{
		OutAssignments.Reset();
		CollectWidgetStructurePropertyAssignmentsRecursive(Object, TArray<FString>(), OutAssignments);
		SortWidgetStructurePropertyAssignments(OutAssignments);
	}

	bool TryParseWidgetNode(
		const TSharedPtr<FJsonValue>& WidgetValue,
		TSet<FString>& UsedNames,
		TSharedPtr<FCanonicalWidgetTreeNode>& OutNode,
		FString& OutReason);

	bool TryParseWidgetNamedSlotEntries(
		const TArray<TSharedPtr<FJsonValue>>& EntryValues,
		const FString& ContextName,
		TSet<FString>& UsedNames,
		TArray<FCanonicalWidgetTreeNamedSlotContent>& OutEntries,
		FString& OutReason)
	{
		OutEntries.Reset();
		TSet<FString> SeenSlotNames;

		for (int32 EntryIndex = 0; EntryIndex < EntryValues.Num(); ++EntryIndex)
		{
			const TSharedPtr<FJsonValue>& EntryValue = EntryValues[EntryIndex];
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("%s named slot entry %d must be an object."), *ContextName, EntryIndex);
				return false;
			}

			const TSharedPtr<FJsonObject> EntryObject = EntryValue->AsObject();
			FString SlotName;
			if (!EntryObject->TryGetStringField(TEXT("slot_name"), SlotName) || SlotName.TrimStartAndEnd().IsEmpty())
			{
				OutReason = FString::Printf(TEXT("%s named slot entry %d requires a non-empty slot_name."), *ContextName, EntryIndex);
				return false;
			}

			FCanonicalWidgetTreeNamedSlotContent Entry;
			Entry.SlotName = SlotName.TrimStartAndEnd();
			if (SeenSlotNames.Contains(Entry.SlotName))
			{
				OutReason = FString::Printf(TEXT("%s named slot '%s' appears more than once."), *ContextName, *Entry.SlotName);
				return false;
			}
			SeenSlotNames.Add(Entry.SlotName);

			const TSharedPtr<FJsonValue>* ContentValue = EntryObject->Values.Find(TEXT("content"));
			if (ContentValue != nullptr && ContentValue->IsValid() && (*ContentValue)->Type != EJson::Null)
			{
				if (!TryParseWidgetNode(*ContentValue, UsedNames, Entry.Content, OutReason))
				{
					OutReason = FString::Printf(TEXT("%s named slot '%s' is invalid: %s"), *ContextName, *Entry.SlotName, *OutReason);
					return false;
				}
			}

			OutEntries.Add(MoveTemp(Entry));
		}

		OutEntries.Sort([](const FCanonicalWidgetTreeNamedSlotContent& Left, const FCanonicalWidgetTreeNamedSlotContent& Right)
		{
			return Left.SlotName < Right.SlotName;
		});
		return true;
	}

	bool TryParseWidgetNode(
		const TSharedPtr<FJsonValue>& WidgetValue,
		TSet<FString>& UsedNames,
		TSharedPtr<FCanonicalWidgetTreeNode>& OutNode,
		FString& OutReason)
	{
		OutNode.Reset();

		if (!WidgetValue.IsValid() || WidgetValue->Type != EJson::Object)
		{
			OutReason = TEXT("Widget tree nodes must be JSON objects or null.");
			return false;
		}

		const TSharedPtr<FJsonObject> WidgetObject = WidgetValue->AsObject();
		FString WidgetName;
		if (!WidgetObject->TryGetStringField(TEXT("name"), WidgetName) || WidgetName.TrimStartAndEnd().IsEmpty())
		{
			OutReason = TEXT("Widget tree nodes require a non-empty name.");
			return false;
		}
		WidgetName = WidgetName.TrimStartAndEnd();

		if (UsedNames.Contains(WidgetName))
		{
			OutReason = FString::Printf(TEXT("Widget tree node name '%s' is duplicated inside exact /widget_tree."), *WidgetName);
			return false;
		}

		FString InputClassPath;
		if (!WidgetObject->TryGetStringField(TEXT("class"), InputClassPath))
		{
			OutReason = FString::Printf(TEXT("Widget tree node '%s' requires a class field."), *WidgetName);
			return false;
		}

		UClass* WidgetClass = nullptr;
		FString CanonicalClassPath;
		if (!TryResolveWidgetClassPath(InputClassPath, WidgetClass, CanonicalClassPath, OutReason))
		{
			OutReason = FString::Printf(TEXT("Widget tree node '%s' is invalid: %s"), *WidgetName, *OutReason);
			return false;
		}

		TSharedPtr<FCanonicalWidgetTreeNode> Node = MakeShared<FCanonicalWidgetTreeNode>();
		Node->Name = WidgetName;
		Node->ClassPath = CanonicalClassPath;
		Node->WidgetClass = WidgetClass;

		if (const TSharedPtr<FJsonValue>* IsVariableValue = WidgetObject->Values.Find(TEXT("is_variable")))
		{
			bool bIsVariable = false;
			if (!TryReadJsonBoolLike(*IsVariableValue, bIsVariable))
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' field is_variable must be a boolean or the export-compatible numeric form 0/1."), *WidgetName);
				return false;
			}
			Node->bIsVariable = bIsVariable;
		}

		if (const TSharedPtr<FJsonValue>* LabelValue = WidgetObject->Values.Find(TEXT("label")))
		{
			FString Label;
			if (!TryReadJsonString(*LabelValue, Label))
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' field label must be a string."), *WidgetName);
				return false;
			}
			Node->bHasLabel = true;
			Node->Label = Label;
		}

		if (const TSharedPtr<FJsonValue>* ToolTipValue = WidgetObject->Values.Find(TEXT("tooltip_text")))
		{
			FString ToolTipText;
			if (!TryReadJsonString(*ToolTipValue, ToolTipText))
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' field tooltip_text must be a string."), *WidgetName);
				return false;
			}
			Node->bHasToolTipText = true;
			Node->ToolTipText = ToolTipText;
		}

		if (const TSharedPtr<FJsonValue>* AccessibleTextValue = WidgetObject->Values.Find(TEXT("accessible_text")))
		{
			FString AccessibleText;
			if (!TryReadJsonString(*AccessibleTextValue, AccessibleText))
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' field accessible_text must be a string."), *WidgetName);
				return false;
			}
			Node->bHasAccessibleText = true;
			Node->AccessibleText = AccessibleText;
		}

		if (const TSharedPtr<FJsonValue>* VisibilityValue = WidgetObject->Values.Find(TEXT("visibility")))
		{
			FString Visibility;
			if (!TryReadJsonString(*VisibilityValue, Visibility))
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' field visibility must be a string."), *WidgetName);
				return false;
			}
			Node->bHasVisibility = true;
			Node->Visibility = Visibility;
		}

		if (const TSharedPtr<FJsonValue>* RenderOpacityValue = WidgetObject->Values.Find(TEXT("render_opacity")))
		{
			double RenderOpacity = 0.0;
			if (!TryReadJsonNumber(*RenderOpacityValue, RenderOpacity))
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' field render_opacity must be a number."), *WidgetName);
				return false;
			}
			Node->bHasRenderOpacity = true;
			Node->RenderOpacity = RenderOpacity;
		}

		if (const TSharedPtr<FJsonObject>* PropertiesObject = nullptr; WidgetObject->TryGetObjectField(TEXT("properties"), PropertiesObject) && PropertiesObject != nullptr && PropertiesObject->IsValid())
		{
			CollectWidgetStructurePropertyAssignments(*PropertiesObject, Node->WidgetProperties);
		}

		if (const TSharedPtr<FJsonObject>* SlotObject = nullptr; WidgetObject->TryGetObjectField(TEXT("slot"), SlotObject) && SlotObject != nullptr && SlotObject->IsValid())
		{
			FString SlotClassPath;
			if ((*SlotObject)->TryGetStringField(TEXT("class"), SlotClassPath))
			{
				if (!TryResolvePanelSlotClassPath(SlotClassPath, Node->ExpectedSlotClass, Node->ExpectedSlotClassPath, OutReason))
				{
					OutReason = FString::Printf(TEXT("Widget tree node '%s' slot is invalid: %s"), *WidgetName, *OutReason);
					return false;
				}
			}

			if (const TSharedPtr<FJsonObject>* SlotPropertiesObject = nullptr; (*SlotObject)->TryGetObjectField(TEXT("properties"), SlotPropertiesObject) && SlotPropertiesObject != nullptr && SlotPropertiesObject->IsValid())
			{
				CollectWidgetStructurePropertyAssignments(*SlotPropertiesObject, Node->SlotProperties);
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (WidgetObject->TryGetArrayField(TEXT("children"), Children) && Children != nullptr)
		{
			if (!WidgetClass->IsChildOf(UPanelWidget::StaticClass()) && Children->Num() > 0)
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' is not a panel widget and cannot have children."), *WidgetName);
				return false;
			}

			Node->Children.Reserve(Children->Num());
			for (int32 ChildIndex = 0; ChildIndex < Children->Num(); ++ChildIndex)
			{
				TSharedPtr<FCanonicalWidgetTreeNode> ChildNode;
				if (!TryParseWidgetNode((*Children)[ChildIndex], UsedNames, ChildNode, OutReason))
				{
					OutReason = FString::Printf(TEXT("Widget tree node '%s' child %d is invalid: %s"), *WidgetName, ChildIndex, *OutReason);
					return false;
				}
				Node->Children.Add(MoveTemp(ChildNode));
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* NamedSlots = nullptr;
		if (WidgetObject->TryGetArrayField(TEXT("named_slots"), NamedSlots) && NamedSlots != nullptr)
		{
			if (!WidgetClass->ImplementsInterface(UNamedSlotInterface::StaticClass()) && NamedSlots->Num() > 0)
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' does not implement NamedSlotInterface and cannot declare named_slots."), *WidgetName);
				return false;
			}

			if (!TryParseWidgetNamedSlotEntries(*NamedSlots, FString::Printf(TEXT("Widget '%s'"), *WidgetName), UsedNames, Node->NamedSlots, OutReason))
			{
				return false;
			}
		}

		UsedNames.Add(WidgetName);
		OutNode = MoveTemp(Node);
		return true;
	}

	bool TryParseWidgetTreeStructureValue(
		const TSharedPtr<FJsonValue>& InputValue,
		FCanonicalWidgetTree& OutWidgetTree,
		FString& OutReason)
	{
		OutWidgetTree = {};

		if (!InputValue.IsValid() || InputValue->Type != EJson::Object)
		{
			OutReason = TEXT("Exact /widget_tree requires an object value with root and optional named_slot_bindings.");
			return false;
		}

		const TSharedPtr<FJsonObject> WidgetTreeObject = InputValue->AsObject();
		TSet<FString> UsedNames;

		const TSharedPtr<FJsonValue>* RootValue = WidgetTreeObject->Values.Find(TEXT("root"));
		if (RootValue == nullptr)
		{
			OutReason = TEXT("Exact /widget_tree requires the field 'root'.");
			return false;
		}

		if (RootValue->IsValid() && (*RootValue)->Type != EJson::Null)
		{
			if (!TryParseWidgetNode(*RootValue, UsedNames, OutWidgetTree.Root, OutReason))
			{
				OutReason = FString::Printf(TEXT("Widget tree root is invalid: %s"), *OutReason);
				return false;
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* NamedSlotBindings = nullptr;
		if (WidgetTreeObject->TryGetArrayField(TEXT("named_slot_bindings"), NamedSlotBindings) && NamedSlotBindings != nullptr)
		{
			if (!TryParseWidgetNamedSlotEntries(*NamedSlotBindings, TEXT("WidgetTree"), UsedNames, OutWidgetTree.NamedSlotBindings, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	FString NormalizePatchPath(const FString& Path)
	{
		FString Normalized = Path;
		Normalized.TrimStartAndEndInline();
		if (!Normalized.StartsWith(TEXT("/"), ESearchCase::CaseSensitive))
		{
			Normalized = TEXT("/") + Normalized;
		}

		while (Normalized.Len() > 1 && Normalized.EndsWith(TEXT("/"), ESearchCase::CaseSensitive))
		{
			Normalized.LeftChopInline(1, EAllowShrinking::No);
		}

		return Normalized;
	}

	TArray<FName> MakePropertyChain(const TArray<FString>& PropertyTokens)
	{
		TArray<FName> PropertyChain;
		PropertyChain.Reserve(PropertyTokens.Num());
		for (const FString& Token : PropertyTokens)
		{
			PropertyChain.Add(FName(*Token));
		}
		return PropertyChain;
	}

	bool TryResolveStructurePropertyBinding(
		UObject* TargetObject,
		const TArray<FString>& PropertyTokens,
		FUnrealAssistantResolvedBinding& OutBinding,
		FString& OutReason)
	{
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("Target object is null.");
			return false;
		}

		if (PropertyTokens.IsEmpty())
		{
			OutReason = TEXT("Property path is empty.");
			return false;
		}

		return TryResolvePropertyBinding(TargetObject, MakePropertyChain(PropertyTokens), OutBinding, OutReason);
	}

	bool TryValidateStructurePropertyAssignments(
		UObject* TargetObject,
		const TArray<FUnrealAssistantWidgetStructurePropertyAssignment>& Assignments,
		FString& OutReason)
	{
		for (const FUnrealAssistantWidgetStructurePropertyAssignment& Assignment : Assignments)
		{
			FUnrealAssistantResolvedBinding Binding;
			if (!TryResolveStructurePropertyBinding(TargetObject, Assignment.PropertyTokens, Binding, OutReason))
			{
				OutReason = FString::Printf(TEXT("Property '%s' is invalid: %s"), *Assignment.PropertyPath, *OutReason);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizeValue(Binding, Assignment.Value, CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("Property '%s' is invalid: %s"), *Assignment.PropertyPath, *OutReason);
				return false;
			}
		}

		return true;
	}

	bool TryValidateWidgetScalarField(
		UObject* TargetObject,
		const TArray<FString>& PropertyTokens,
		const TSharedPtr<FJsonValue>& Value,
		const FString& FieldName,
		FString& OutReason)
	{
		FUnrealAssistantResolvedBinding Binding;
		if (!TryResolveStructurePropertyBinding(TargetObject, PropertyTokens, Binding, OutReason))
		{
			OutReason = FString::Printf(TEXT("Field '%s' is invalid: %s"), *FieldName, *OutReason);
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalValue;
		if (!TryCanonicalizeValue(Binding, Value, CanonicalValue, OutReason))
		{
			OutReason = FString::Printf(TEXT("Field '%s' is invalid: %s"), *FieldName, *OutReason);
			return false;
		}

		return true;
	}

	bool TryValidateWidgetNode(
		const TSharedPtr<FCanonicalWidgetTreeNode>& Node,
		FString& OutReason)
	{
		if (!Node.IsValid() || Node->WidgetClass == nullptr)
		{
			OutReason = TEXT("Widget tree node is missing a valid class.");
			return false;
		}

		UObject* WidgetTemplate = Node->WidgetClass->GetDefaultObject();
		if (WidgetTemplate == nullptr)
		{
			OutReason = FString::Printf(TEXT("Widget class '%s' does not have a default object."), *Node->ClassPath);
			return false;
		}

		if (Node->bHasToolTipText)
		{
			if (!TryValidateWidgetScalarField(
				WidgetTemplate,
				{ TEXT("ToolTipText") },
				MakeShared<FJsonValueString>(Node->ToolTipText),
				TEXT("tooltip_text"),
				OutReason))
			{
				return false;
			}
		}

		if (Node->bHasAccessibleText)
		{
			if (!TryValidateWidgetScalarField(
				WidgetTemplate,
				{ TEXT("AccessibleText") },
				MakeShared<FJsonValueString>(Node->AccessibleText),
				TEXT("accessible_text"),
				OutReason))
			{
				return false;
			}
		}

		if (Node->bHasVisibility)
		{
			if (!TryValidateWidgetScalarField(
				WidgetTemplate,
				{ TEXT("Visibility") },
				MakeShared<FJsonValueString>(Node->Visibility),
				TEXT("visibility"),
				OutReason))
			{
				return false;
			}
		}

		if (Node->bHasRenderOpacity)
		{
			if (!TryValidateWidgetScalarField(
				WidgetTemplate,
				{ TEXT("RenderOpacity") },
				MakeShared<FJsonValueNumber>(Node->RenderOpacity),
				TEXT("render_opacity"),
				OutReason))
			{
				return false;
			}
		}

		if (!TryValidateStructurePropertyAssignments(WidgetTemplate, Node->WidgetProperties, OutReason))
		{
			return false;
		}

		if (!Node->SlotProperties.IsEmpty())
		{
			if (Node->ExpectedSlotClass == nullptr)
			{
				OutReason = FString::Printf(TEXT("Widget tree node '%s' has slot properties but no slot class."), *Node->Name);
				return false;
			}

			UObject* SlotTemplate = Node->ExpectedSlotClass->GetDefaultObject();
			if (SlotTemplate == nullptr)
			{
				OutReason = FString::Printf(TEXT("PanelSlot class '%s' does not have a default object."), *Node->ExpectedSlotClassPath);
				return false;
			}

			if (!TryValidateStructurePropertyAssignments(SlotTemplate, Node->SlotProperties, OutReason))
			{
				return false;
			}
		}

		for (const TSharedPtr<FCanonicalWidgetTreeNode>& ChildNode : Node->Children)
		{
			if (!TryValidateWidgetNode(ChildNode, OutReason))
			{
				return false;
			}
		}

		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : Node->NamedSlots)
		{
			if (Entry.Content.IsValid() && !TryValidateWidgetNode(Entry.Content, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryValidateWidgetTreeStructure(
		const FCanonicalWidgetTree& WidgetTree,
		FString& OutReason)
	{
		if (WidgetTree.Root.IsValid() && !TryValidateWidgetNode(WidgetTree.Root, OutReason))
		{
			OutReason = FString::Printf(TEXT("Widget tree root is invalid: %s"), *OutReason);
			return false;
		}

		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : WidgetTree.NamedSlotBindings)
		{
			if (Entry.Content.IsValid() && !TryValidateWidgetNode(Entry.Content, OutReason))
			{
				OutReason = FString::Printf(TEXT("Top-level named slot '%s' is invalid: %s"), *Entry.SlotName, *OutReason);
				return false;
			}
		}

		return true;
	}

	void CollectWidgetTreeNodeNames(
		const TSharedPtr<FCanonicalWidgetTreeNode>& Node,
		TSet<FString>& OutNames)
	{
		if (!Node.IsValid())
		{
			return;
		}

		OutNames.Add(Node->Name);
		for (const TSharedPtr<FCanonicalWidgetTreeNode>& ChildNode : Node->Children)
		{
			CollectWidgetTreeNodeNames(ChildNode, OutNames);
		}

		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : Node->NamedSlots)
		{
			CollectWidgetTreeNodeNames(Entry.Content, OutNames);
		}
	}

	void CollectWidgetTreeNames(
		const FCanonicalWidgetTree& WidgetTree,
		TSet<FString>& OutNames)
	{
		OutNames.Reset();
		CollectWidgetTreeNodeNames(WidgetTree.Root, OutNames);
		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : WidgetTree.NamedSlotBindings)
		{
			CollectWidgetTreeNodeNames(Entry.Content, OutNames);
		}
	}

	void BuildLiveWidgetMap(
		UWidgetBlueprint* WidgetBlueprint,
		TMap<FString, UWidget*>& OutWidgetsByName)
	{
		OutWidgetsByName.Reset();
		if (WidgetBlueprint == nullptr)
		{
			return;
		}

		for (UWidget* Widget : WidgetBlueprint->GetAllSourceWidgets())
		{
			if (Widget != nullptr)
			{
				OutWidgetsByName.Add(Widget->GetName(), Widget);
			}
		}
	}

	void CollectProtectedWidgetNames(
		UWidgetBlueprint* WidgetBlueprint,
		TSet<FString>& OutGraphReferencedNames,
		TSet<FString>& OutBindingReferencedNames,
		TSet<FString>& OutAnimationReferencedNames)
	{
		OutGraphReferencedNames.Reset();
		OutBindingReferencedNames.Reset();
		OutAnimationReferencedNames.Reset();

		if (WidgetBlueprint == nullptr)
		{
			return;
		}

		for (UWidget* Widget : WidgetBlueprint->GetAllSourceWidgets())
		{
			if (Widget != nullptr && FBlueprintEditorUtils::IsVariableUsed(WidgetBlueprint, Widget->GetFName()))
			{
				OutGraphReferencedNames.Add(Widget->GetName());
			}
		}

		for (const FDelegateEditorBinding& Binding : WidgetBlueprint->Bindings)
		{
			if (!Binding.ObjectName.IsEmpty())
			{
				OutBindingReferencedNames.Add(Binding.ObjectName);
			}
		}

		for (const TObjectPtr<UWidgetAnimation>& Animation : WidgetBlueprint->Animations)
		{
			if (Animation == nullptr)
			{
				continue;
			}

			for (const FWidgetAnimationBinding& Binding : Animation->AnimationBindings)
			{
				if (!Binding.WidgetName.IsNone())
				{
					OutAnimationReferencedNames.Add(Binding.WidgetName.ToString());
				}

				if (!Binding.SlotWidgetName.IsNone())
				{
					OutAnimationReferencedNames.Add(Binding.SlotWidgetName.ToString());
				}
			}
		}
	}

	FString DescribeProtectedWidgetUsage(
		const FString& WidgetName,
		const TSet<FString>& GraphReferencedNames,
		const TSet<FString>& BindingReferencedNames,
		const TSet<FString>& AnimationReferencedNames)
	{
		TArray<FString> Uses;
		if (GraphReferencedNames.Contains(WidgetName))
		{
			Uses.Add(TEXT("graph variable references"));
		}
		if (BindingReferencedNames.Contains(WidgetName))
		{
			Uses.Add(TEXT("WidgetBlueprint bindings"));
		}
		if (AnimationReferencedNames.Contains(WidgetName))
		{
			Uses.Add(TEXT("widget animations"));
		}

		return FString::Join(Uses, TEXT(", "));
	}

	void CollectDesiredWidgetNodes(
		const TSharedPtr<FCanonicalWidgetTreeNode>& Node,
		TMap<FString, TSharedPtr<FCanonicalWidgetTreeNode>>& OutNodesByName)
	{
		if (!Node.IsValid())
		{
			return;
		}

		OutNodesByName.Add(Node->Name, Node);
		for (const TSharedPtr<FCanonicalWidgetTreeNode>& ChildNode : Node->Children)
		{
			CollectDesiredWidgetNodes(ChildNode, OutNodesByName);
		}

		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : Node->NamedSlots)
		{
			CollectDesiredWidgetNodes(Entry.Content, OutNodesByName);
		}
	}

	bool TryValidateProtectedWidgetChanges(
		UWidgetBlueprint* WidgetBlueprint,
		const FCanonicalWidgetTree& WidgetTree,
		FString& OutReason)
	{
		TMap<FString, UWidget*> ExistingWidgetsByName;
		BuildLiveWidgetMap(WidgetBlueprint, ExistingWidgetsByName);

		TSet<FString> DesiredNames;
		CollectWidgetTreeNames(WidgetTree, DesiredNames);

		TSet<FString> GraphReferencedNames;
		TSet<FString> BindingReferencedNames;
		TSet<FString> AnimationReferencedNames;
		CollectProtectedWidgetNames(WidgetBlueprint, GraphReferencedNames, BindingReferencedNames, AnimationReferencedNames);

		for (const TPair<FString, UWidget*>& Pair : ExistingWidgetsByName)
		{
			if (DesiredNames.Contains(Pair.Key))
			{
				continue;
			}

			const FString ProtectedUse = DescribeProtectedWidgetUsage(Pair.Key, GraphReferencedNames, BindingReferencedNames, AnimationReferencedNames);
			if (!ProtectedUse.IsEmpty())
			{
				OutReason = FString::Printf(
					TEXT("Widget '%s' cannot be removed from exact /widget_tree because it is still referenced by %s. Keep the widget name in /widget_tree, or update those references first."),
					*Pair.Key,
					*ProtectedUse);
				return false;
			}
		}

		TMap<FString, TSharedPtr<FCanonicalWidgetTreeNode>> DesiredNodesByName;
		CollectDesiredWidgetNodes(WidgetTree.Root, DesiredNodesByName);
		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : WidgetTree.NamedSlotBindings)
		{
			CollectDesiredWidgetNodes(Entry.Content, DesiredNodesByName);
		}

		for (const TPair<FString, TSharedPtr<FCanonicalWidgetTreeNode>>& Pair : DesiredNodesByName)
		{
			const UWidget* const* ExistingWidgetPtr = ExistingWidgetsByName.Find(Pair.Key);
			if (ExistingWidgetPtr == nullptr || *ExistingWidgetPtr == nullptr || !Pair.Value.IsValid())
			{
				continue;
			}

			const FString ProtectedUse = DescribeProtectedWidgetUsage(Pair.Key, GraphReferencedNames, BindingReferencedNames, AnimationReferencedNames);
			if (ProtectedUse.IsEmpty())
			{
				continue;
			}

			const UWidget* ExistingWidget = *ExistingWidgetPtr;
			if (ExistingWidget->GetClass() != Pair.Value->WidgetClass)
			{
				OutReason = FString::Printf(
					TEXT("Widget '%s' cannot change class through exact /widget_tree because it is still referenced by %s. Preserve the current widget class for that name, or update those references first."),
					*Pair.Key,
					*ProtectedUse);
				return false;
			}

			if (ExistingWidget->bIsVariable && !Pair.Value->bIsVariable)
			{
				OutReason = FString::Printf(
					TEXT("Widget '%s' cannot disable is_variable through exact /widget_tree because it is still referenced by %s."),
					*Pair.Key,
					*ProtectedUse);
				return false;
			}
		}

		return true;
	}

	TSharedPtr<FJsonObject> MakeWidgetStructurePropertiesJsonObject(
		const TArray<FUnrealAssistantWidgetStructurePropertyAssignment>& Assignments)
	{
		TSharedPtr<FJsonObject> RootObject = MakeShared<FJsonObject>();
		for (const FUnrealAssistantWidgetStructurePropertyAssignment& Assignment : Assignments)
		{
			TSharedPtr<FJsonObject> CurrentObject = RootObject;
			for (int32 TokenIndex = 0; TokenIndex < Assignment.PropertyTokens.Num(); ++TokenIndex)
			{
				const FString& Token = Assignment.PropertyTokens[TokenIndex];
				if (TokenIndex == Assignment.PropertyTokens.Num() - 1)
				{
					CurrentObject->SetField(Token, CloneJsonValue(Assignment.Value));
					break;
				}

				const TSharedPtr<FJsonValue>* ExistingValue = CurrentObject->Values.Find(Token);
				if (ExistingValue == nullptr || !ExistingValue->IsValid() || (*ExistingValue)->Type != EJson::Object)
				{
					TSharedPtr<FJsonObject> NewObject = MakeShared<FJsonObject>();
					CurrentObject->SetObjectField(Token, NewObject);
					CurrentObject = NewObject;
				}
				else
				{
					CurrentObject = (*ExistingValue)->AsObject();
				}
			}
		}

		return RootObject;
	}

	TSharedPtr<FJsonValue> MakeCanonicalWidgetNodeJsonValue(
		const TSharedPtr<FCanonicalWidgetTreeNode>& Node)
	{
		if (!Node.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> WidgetObject = MakeShared<FJsonObject>();
		WidgetObject->SetStringField(TEXT("name"), Node->Name);
		WidgetObject->SetStringField(TEXT("class"), Node->ClassPath);
		WidgetObject->SetStringField(TEXT("label"), Node->bHasLabel ? Node->Label : FString());
		WidgetObject->SetStringField(TEXT("tooltip_text"), Node->bHasToolTipText ? Node->ToolTipText : FString());
		WidgetObject->SetStringField(TEXT("accessible_text"), Node->bHasAccessibleText ? Node->AccessibleText : FString());
		WidgetObject->SetStringField(TEXT("visibility"), Node->bHasVisibility ? Node->Visibility : FString());
		WidgetObject->SetNumberField(TEXT("render_opacity"), Node->bHasRenderOpacity ? Node->RenderOpacity : 1.0);
		WidgetObject->SetBoolField(TEXT("is_variable"), Node->bIsVariable);

		if (Node->ExpectedSlotClass != nullptr || !Node->SlotProperties.IsEmpty())
		{
			TSharedPtr<FJsonObject> SlotObject = MakeShared<FJsonObject>();
			if (!Node->ExpectedSlotClassPath.IsEmpty())
			{
				SlotObject->SetStringField(TEXT("class"), Node->ExpectedSlotClassPath);
			}
			SlotObject->SetObjectField(TEXT("properties"), MakeWidgetStructurePropertiesJsonObject(Node->SlotProperties));
			WidgetObject->SetObjectField(TEXT("slot"), SlotObject);
		}
		else
		{
			WidgetObject->SetField(TEXT("slot"), MakeShared<FJsonValueNull>());
		}

		WidgetObject->SetObjectField(TEXT("properties"), MakeWidgetStructurePropertiesJsonObject(Node->WidgetProperties));

		TArray<TSharedPtr<FJsonValue>> ChildrenValues;
		ChildrenValues.Reserve(Node->Children.Num());
		for (const TSharedPtr<FCanonicalWidgetTreeNode>& ChildNode : Node->Children)
		{
			ChildrenValues.Add(MakeCanonicalWidgetNodeJsonValue(ChildNode));
		}
		WidgetObject->SetArrayField(TEXT("children"), ChildrenValues);

		TArray<TSharedPtr<FJsonValue>> NamedSlotValues;
		NamedSlotValues.Reserve(Node->NamedSlots.Num());
		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : Node->NamedSlots)
		{
			TSharedPtr<FJsonObject> EntryObject = MakeShared<FJsonObject>();
			EntryObject->SetStringField(TEXT("slot_name"), Entry.SlotName);
			EntryObject->SetField(TEXT("content"), MakeCanonicalWidgetNodeJsonValue(Entry.Content));
			NamedSlotValues.Add(MakeShared<FJsonValueObject>(EntryObject));
		}
		WidgetObject->SetArrayField(TEXT("named_slots"), NamedSlotValues);

		return MakeShared<FJsonValueObject>(WidgetObject);
	}

	TSharedPtr<FJsonValue> MakeCanonicalWidgetTreeJsonValue(
		const FCanonicalWidgetTree& WidgetTree)
	{
		TSharedPtr<FJsonObject> WidgetTreeObject = MakeShared<FJsonObject>();
		WidgetTreeObject->SetField(TEXT("root"), MakeCanonicalWidgetNodeJsonValue(WidgetTree.Root));

		TArray<TSharedPtr<FJsonValue>> NamedSlotBindingValues;
		NamedSlotBindingValues.Reserve(WidgetTree.NamedSlotBindings.Num());
		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : WidgetTree.NamedSlotBindings)
		{
			TSharedPtr<FJsonObject> EntryObject = MakeShared<FJsonObject>();
			EntryObject->SetStringField(TEXT("slot_name"), Entry.SlotName);
			EntryObject->SetField(TEXT("content"), MakeCanonicalWidgetNodeJsonValue(Entry.Content));
			NamedSlotBindingValues.Add(MakeShared<FJsonValueObject>(EntryObject));
		}
		WidgetTreeObject->SetArrayField(TEXT("named_slot_bindings"), NamedSlotBindingValues);

		return MakeShared<FJsonValueObject>(WidgetTreeObject);
	}

	TSharedPtr<FJsonValue> GetCurrentWidgetTreeStructureValue(const TSharedPtr<FJsonObject>& Snapshot)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* ExistingValue = Snapshot->Values.Find(TEXT("widget_tree"));
		return ExistingValue != nullptr ? CloneJsonValue(*ExistingValue) : MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> MakeComparableWidgetTreeStructureValue(const TSharedPtr<FJsonObject>& Snapshot)
	{
		const TSharedPtr<FJsonValue> CurrentValue = GetCurrentWidgetTreeStructureValue(Snapshot);
		FCanonicalWidgetTree ParsedWidgetTree;
		FString ParseReason;
		if (TryParseWidgetTreeStructureValue(CurrentValue, ParsedWidgetTree, ParseReason))
		{
			return MakeCanonicalWidgetTreeJsonValue(ParsedWidgetTree);
		}

		return CurrentValue;
	}

	void ApplyStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FUnrealAssistantWidgetStructurePatchStep>& Steps)
	{
		if (!Snapshot.IsValid())
		{
			return;
		}

		for (const FUnrealAssistantWidgetStructurePatchStep& Step : Steps)
		{
			if (NormalizePatchPath(Step.Path) != TEXT("/widget_tree"))
			{
				continue;
			}

			Snapshot->SetField(TEXT("widget_tree"), CloneJsonValue(Step.NewValue));

			TSharedPtr<FJsonObject> DefaultsObject;
			if (TryGetObjectFieldChecked(Snapshot, TEXT("defaults"), DefaultsObject))
			{
				DefaultsObject->SetStringField(TEXT("root_widget_name"), Step.WidgetTree.Root.IsValid() ? Step.WidgetTree.Root->Name : FString());
			}
		}
	}

	TSharedPtr<FJsonObject> BuildStructureDiffObject(
		const TArray<FUnrealAssistantWidgetStructurePatchStep>& PatchSteps)
	{
		TSharedPtr<FJsonObject> DiffObject = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Changes;
		Changes.Reserve(PatchSteps.Num());

		for (const FUnrealAssistantWidgetStructurePatchStep& Step : PatchSteps)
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

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot,
		const TArray<FUnrealAssistantWidgetStructurePatchStep>& PatchSteps)
	{
		for (const FUnrealAssistantWidgetStructurePatchStep& Step : PatchSteps)
		{
			if (NormalizePatchPath(Step.Path) != TEXT("/widget_tree"))
			{
				continue;
			}

			const TSharedPtr<FJsonValue> LeftValue = MakeComparableWidgetTreeStructureValue(LeftSnapshot);
			const TSharedPtr<FJsonValue> RightValue = MakeComparableWidgetTreeStructureValue(RightSnapshot);
			if (!AreJsonValuesCompatibleForWidgetStructurePreview(LeftValue, RightValue))
			{
				return false;
			}
		}

		return true;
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

	bool TryEnsureWidgetObjectForNode(
		UWidgetBlueprint* WidgetBlueprint,
		const TSharedPtr<FCanonicalWidgetTreeNode>& Node,
		TMap<FString, UWidget*>& InOutWidgetsByName,
		FString& OutReason)
	{
		if (!Node.IsValid() || Node->WidgetClass == nullptr || WidgetBlueprint == nullptr || WidgetBlueprint->WidgetTree == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint or widget tree node is invalid.");
			return false;
		}

		UWidget* ExistingWidget = InOutWidgetsByName.FindRef(Node->Name);
		if (ExistingWidget != nullptr && ExistingWidget->GetClass() != Node->WidgetClass)
		{
			TSet<UWidget*> WidgetsToReplace;
			WidgetsToReplace.Add(ExistingWidget);
			FWidgetBlueprintEditorUtils::ReplaceWidgets(
				WidgetBlueprint,
				WidgetsToReplace,
				Node->WidgetClass,
				FWidgetBlueprintEditorUtils::EReplaceWidgetNamingMethod::MaintainNameAndReferencesForUnmatchingClass);

			BuildLiveWidgetMap(WidgetBlueprint, InOutWidgetsByName);
			ExistingWidget = InOutWidgetsByName.FindRef(Node->Name);
			if (ExistingWidget == nullptr || ExistingWidget->GetClass() != Node->WidgetClass)
			{
				OutReason = FString::Printf(TEXT("Failed to replace widget '%s' with class '%s'."), *Node->Name, *Node->ClassPath);
				return false;
			}
		}

		if (ExistingWidget == nullptr)
		{
			WidgetBlueprint->Modify();
			WidgetBlueprint->WidgetTree->SetFlags(RF_Transactional);
			WidgetBlueprint->WidgetTree->Modify();

			ExistingWidget = WidgetBlueprint->WidgetTree->ConstructWidget<UWidget>(Node->WidgetClass, FName(*Node->Name));
			if (ExistingWidget == nullptr)
			{
				OutReason = FString::Printf(TEXT("Failed to construct widget '%s' with class '%s'."), *Node->Name, *Node->ClassPath);
				return false;
			}

			WidgetBlueprint->OnVariableAdded(ExistingWidget->GetFName());
			BuildLiveWidgetMap(WidgetBlueprint, InOutWidgetsByName);
			ExistingWidget = InOutWidgetsByName.FindRef(Node->Name);
			if (ExistingWidget == nullptr)
			{
				OutReason = FString::Printf(TEXT("Constructed widget '%s' could not be found in the widget tree."), *Node->Name);
				return false;
			}
		}

		for (const TSharedPtr<FCanonicalWidgetTreeNode>& ChildNode : Node->Children)
		{
			if (!TryEnsureWidgetObjectForNode(WidgetBlueprint, ChildNode, InOutWidgetsByName, OutReason))
			{
				return false;
			}
		}

		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : Node->NamedSlots)
		{
			if (Entry.Content.IsValid() && !TryEnsureWidgetObjectForNode(WidgetBlueprint, Entry.Content, InOutWidgetsByName, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryEnsureWidgetObjectsForTree(
		UWidgetBlueprint* WidgetBlueprint,
		const FCanonicalWidgetTree& WidgetTree,
		TMap<FString, UWidget*>& InOutWidgetsByName,
		FString& OutReason)
	{
		if (WidgetTree.Root.IsValid() && !TryEnsureWidgetObjectForNode(WidgetBlueprint, WidgetTree.Root, InOutWidgetsByName, OutReason))
		{
			return false;
		}

		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : WidgetTree.NamedSlotBindings)
		{
			if (Entry.Content.IsValid() && !TryEnsureWidgetObjectForNode(WidgetBlueprint, Entry.Content, InOutWidgetsByName, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryDetachWidgetFromCurrentPlacement(
		UWidgetBlueprint* WidgetBlueprint,
		UWidget* Widget,
		FString& OutReason)
	{
		if (WidgetBlueprint == nullptr || WidgetBlueprint->WidgetTree == nullptr || Widget == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint, widget tree, or widget is null.");
			return false;
		}

		if (UPanelWidget* Parent = Widget->GetParent())
		{
			Parent->SetFlags(RF_Transactional);
			Parent->Modify();
			if (!Parent->RemoveChild(Widget))
			{
				OutReason = FString::Printf(TEXT("Failed to detach widget '%s' from its current panel parent."), *Widget->GetName());
				return false;
			}
			return true;
		}

		if (WidgetBlueprint->WidgetTree->RootWidget == Widget)
		{
			WidgetBlueprint->WidgetTree->SetFlags(RF_Transactional);
			WidgetBlueprint->WidgetTree->Modify();
			WidgetBlueprint->WidgetTree->RootWidget = nullptr;
			return true;
		}

		TScriptInterface<INamedSlotInterface> NamedSlotHost = FWidgetBlueprintEditorUtils::FindNamedSlotHostForContent(Widget, WidgetBlueprint->WidgetTree);
		if (NamedSlotHost)
		{
			const FName SlotName = NamedSlotHost->FindSlotForContent(Widget);
			if (SlotName == NAME_None)
			{
				OutReason = FString::Printf(TEXT("Failed to resolve the named slot host for widget '%s'."), *Widget->GetName());
				return false;
			}

			if (UObject* HostObject = NamedSlotHost.GetObject())
			{
				HostObject->SetFlags(RF_Transactional);
				HostObject->Modify();
			}
			NamedSlotHost->SetContentForSlot(SlotName, nullptr);
		}

		return true;
	}

	void ClearNamedSlotHostContent(const TScriptInterface<INamedSlotInterface>& NamedSlotHost)
	{
		if (!NamedSlotHost)
		{
			return;
		}

		TArray<FName> SlotNames;
		NamedSlotHost->GetSlotNames(SlotNames);
		for (const FName SlotName : SlotNames)
		{
			NamedSlotHost->SetContentForSlot(SlotName, nullptr);
		}
	}

	bool TryApplyValueToTargetObject(
		UObject* TargetObject,
		const TArray<FString>& PropertyTokens,
		const TSharedPtr<FJsonValue>& Value,
		FString& OutReason)
	{
		FUnrealAssistantResolvedBinding Binding;
		if (!TryResolveStructurePropertyBinding(TargetObject, PropertyTokens, Binding, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalValue;
		if (!TryCanonicalizeValue(Binding, Value, CanonicalValue, OutReason))
		{
			return false;
		}

		TargetObject->Modify();
		FPropertyChangedEvent PropertyChangedEvent(Binding.RootProperty, EPropertyChangeType::ValueSet);
		TargetObject->PreEditChange(Binding.RootProperty);
		if (!TryApplyCanonicalValue(Binding, CanonicalValue, OutReason))
		{
			return false;
		}

		TargetObject->PostEditChangeProperty(PropertyChangedEvent);
		return true;
	}

	bool TryApplyStructurePropertyAssignments(
		UObject* TargetObject,
		const TArray<FUnrealAssistantWidgetStructurePropertyAssignment>& Assignments,
		FString& OutReason)
	{
		for (const FUnrealAssistantWidgetStructurePropertyAssignment& Assignment : Assignments)
		{
			if (!TryApplyValueToTargetObject(TargetObject, Assignment.PropertyTokens, Assignment.Value, OutReason))
			{
				OutReason = FString::Printf(TEXT("Property '%s' failed: %s"), *Assignment.PropertyPath, *OutReason);
				return false;
			}
		}

		return true;
	}

	bool TryApplyWidgetNodeProperties(
		UWidget* Widget,
		const TSharedPtr<FCanonicalWidgetTreeNode>& Node,
		FString& OutReason)
	{
		if (Widget == nullptr || !Node.IsValid())
		{
			OutReason = TEXT("Widget or widget tree node is invalid.");
			return false;
		}

		Widget->SetFlags(RF_Transactional);
		Widget->Modify();
		Widget->bIsVariable = Node->bIsVariable;
		Widget->SetDisplayLabel(Node->bHasLabel ? Node->Label : FString());

		if (Node->bHasToolTipText &&
			!TryApplyValueToTargetObject(Widget, { TEXT("ToolTipText") }, MakeShared<FJsonValueString>(Node->ToolTipText), OutReason))
		{
			OutReason = FString::Printf(TEXT("Widget '%s' tooltip_text failed: %s"), *Node->Name, *OutReason);
			return false;
		}

		if (Node->bHasAccessibleText &&
			!TryApplyValueToTargetObject(Widget, { TEXT("AccessibleText") }, MakeShared<FJsonValueString>(Node->AccessibleText), OutReason))
		{
			OutReason = FString::Printf(TEXT("Widget '%s' accessible_text failed: %s"), *Node->Name, *OutReason);
			return false;
		}

		if (Node->bHasVisibility &&
			!TryApplyValueToTargetObject(Widget, { TEXT("Visibility") }, MakeShared<FJsonValueString>(Node->Visibility), OutReason))
		{
			OutReason = FString::Printf(TEXT("Widget '%s' visibility failed: %s"), *Node->Name, *OutReason);
			return false;
		}

		if (Node->bHasRenderOpacity &&
			!TryApplyValueToTargetObject(Widget, { TEXT("RenderOpacity") }, MakeShared<FJsonValueNumber>(Node->RenderOpacity), OutReason))
		{
			OutReason = FString::Printf(TEXT("Widget '%s' render_opacity failed: %s"), *Node->Name, *OutReason);
			return false;
		}

		if (!TryApplyStructurePropertyAssignments(Widget, Node->WidgetProperties, OutReason))
		{
			OutReason = FString::Printf(TEXT("Widget '%s' properties failed: %s"), *Node->Name, *OutReason);
			return false;
		}

		if (Node->ExpectedSlotClass != nullptr)
		{
			if (Widget->Slot == nullptr)
			{
				OutReason = FString::Printf(TEXT("Widget '%s' is missing a slot after reattachment."), *Node->Name);
				return false;
			}

			if (Widget->Slot->GetClass() != Node->ExpectedSlotClass)
			{
				OutReason = FString::Printf(
					TEXT("Widget '%s' expected slot class '%s' but actual slot class is '%s'."),
					*Node->Name,
					*Node->ExpectedSlotClassPath,
					*Widget->Slot->GetClass()->GetPathName());
				return false;
			}
		}

		if (!Node->SlotProperties.IsEmpty())
		{
			if (Widget->Slot == nullptr)
			{
				OutReason = FString::Printf(TEXT("Widget '%s' has slot properties but no live slot."), *Node->Name);
				return false;
			}

			if (!TryApplyStructurePropertyAssignments(Widget->Slot, Node->SlotProperties, OutReason))
			{
				OutReason = FString::Printf(TEXT("Widget '%s' slot properties failed: %s"), *Node->Name, *OutReason);
				return false;
			}
		}

		return true;
	}

	bool TryAttachAndApplyWidgetNode(
		const TSharedPtr<FCanonicalWidgetTreeNode>& Node,
		const TMap<FString, UWidget*>& WidgetsByName,
		FString& OutReason)
	{
		if (!Node.IsValid())
		{
			return true;
		}

		UWidget* const* WidgetPtr = WidgetsByName.Find(Node->Name);
		if (WidgetPtr == nullptr || *WidgetPtr == nullptr)
		{
			OutReason = FString::Printf(TEXT("Widget '%s' was not available during structure apply."), *Node->Name);
			return false;
		}

		UWidget* Widget = *WidgetPtr;
		if (!TryApplyWidgetNodeProperties(Widget, Node, OutReason))
		{
			return false;
		}

		if (!Node->Children.IsEmpty())
		{
			UPanelWidget* PanelWidget = Cast<UPanelWidget>(Widget);
			if (PanelWidget == nullptr)
			{
				OutReason = FString::Printf(TEXT("Widget '%s' is not a panel widget and cannot own children."), *Node->Name);
				return false;
			}

			PanelWidget->SetFlags(RF_Transactional);
			PanelWidget->Modify();
			for (const TSharedPtr<FCanonicalWidgetTreeNode>& ChildNode : Node->Children)
			{
				if (!ChildNode.IsValid())
				{
					continue;
				}

				UWidget* const* ChildWidgetPtr = WidgetsByName.Find(ChildNode->Name);
				if (ChildWidgetPtr == nullptr || *ChildWidgetPtr == nullptr)
				{
					OutReason = FString::Printf(TEXT("Child widget '%s' was not available during structure apply."), *ChildNode->Name);
					return false;
				}

				if (PanelWidget->AddChild(*ChildWidgetPtr) == nullptr)
				{
					OutReason = FString::Printf(TEXT("Panel widget '%s' rejected child '%s'."), *Node->Name, *ChildNode->Name);
					return false;
				}

				if (!TryAttachAndApplyWidgetNode(ChildNode, WidgetsByName, OutReason))
				{
					return false;
				}
			}
		}

		if (!Node->NamedSlots.IsEmpty())
		{
			INamedSlotInterface* NamedSlotHost = Cast<INamedSlotInterface>(Widget);
			if (NamedSlotHost == nullptr)
			{
				OutReason = FString::Printf(TEXT("Widget '%s' does not implement NamedSlotInterface."), *Node->Name);
				return false;
			}

			TSet<FName> AvailableSlotNames;
			TArray<FName> SlotNames;
			NamedSlotHost->GetSlotNames(SlotNames);
			for (const FName SlotName : SlotNames)
			{
				AvailableSlotNames.Add(SlotName);
			}

			for (const FCanonicalWidgetTreeNamedSlotContent& Entry : Node->NamedSlots)
			{
				const FName SlotName(*Entry.SlotName);
				if (!AvailableSlotNames.Contains(SlotName))
				{
					OutReason = FString::Printf(TEXT("Widget '%s' does not expose a named slot '%s'."), *Node->Name, *Entry.SlotName);
					return false;
				}

				UWidget* ContentWidget = nullptr;
				if (Entry.Content.IsValid())
				{
					ContentWidget = WidgetsByName.FindRef(Entry.Content->Name);
					if (ContentWidget == nullptr)
					{
						OutReason = FString::Printf(TEXT("Named-slot content '%s' was not available during structure apply."), *Entry.Content->Name);
						return false;
					}
				}

				Widget->Modify();
				NamedSlotHost->SetContentForSlot(SlotName, ContentWidget);
				if (Entry.Content.IsValid() && !TryAttachAndApplyWidgetNode(Entry.Content, WidgetsByName, OutReason))
				{
					return false;
				}
			}
		}

		return true;
	}

	bool IsExtraWidgetCoveredByAnotherExtra(
		UWidgetBlueprint* WidgetBlueprint,
		UWidget* Widget,
		const TSet<FString>& DesiredNames)
	{
		if (WidgetBlueprint == nullptr || WidgetBlueprint->WidgetTree == nullptr || Widget == nullptr)
		{
			return false;
		}

		if (UPanelWidget* Parent = Widget->GetParent())
		{
			return !DesiredNames.Contains(Parent->GetName());
		}

		if (UWidget* NamedSlotHostWidget = FWidgetBlueprintEditorUtils::FindNamedSlotHostWidgetForContent(Widget, WidgetBlueprint->WidgetTree))
		{
			return !DesiredNames.Contains(NamedSlotHostWidget->GetName());
		}

		return false;
	}

	bool TryBuildStructurePatchPlan(
		const FAssetData& AssetData,
		UWidgetBlueprint* WidgetBlueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantWidgetStructurePatchStep>& OutPatchSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutPatchSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TSet<FString> SeenPaths;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("WidgetBlueprint exact route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					WidgetStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_REQUEST"),
					FString::Printf(TEXT("WidgetBlueprint exact route '%s' appears more than once in the same request."), *NormalizedPath),
					AssetData.PackageName.ToString(),
					Operation.Path,
					WidgetStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			if (NormalizedPath != TEXT("/widget_tree"))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("WidgetBlueprint structure routes currently support only exact /widget_tree, but received '%s'."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					WidgetStructurePatchHint));
				return false;
			}

			FUnrealAssistantWidgetStructurePatchStep Step;
			Step.Op = TEXT("replace");
			Step.Path = TEXT("/widget_tree");
			Step.OldValue = GetCurrentWidgetTreeStructureValue(BeforeSnapshot);

			FString ParseReason;
			if (!TryParseWidgetTreeStructureValue(Operation.Value, Step.WidgetTree, ParseReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path, WidgetStructurePatchHint));
				return false;
			}

			if (!TryValidateWidgetTreeStructure(Step.WidgetTree, ParseReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path, WidgetStructurePatchHint));
				return false;
			}

			if (!TryValidateProtectedWidgetChanges(WidgetBlueprint, Step.WidgetTree, ParseReason))
			{
				OutErrors.Add(MakePatchError(TEXT("PATCH_ROUTE_BLOCKED"), ParseReason, AssetData.PackageName.ToString(), Operation.Path, WidgetStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeCanonicalWidgetTreeJsonValue(Step.WidgetTree);
			if (AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(TEXT("Patch '/widget_tree' does not change the current WidgetBlueprint tree structure and was skipped."));
				continue;
			}

			OutPatchSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyStructureStepToLiveWidgetBlueprint(
		UWidgetBlueprint* WidgetBlueprint,
		const FUnrealAssistantWidgetStructurePatchStep& Step,
		FString& OutReason)
	{
		if (WidgetBlueprint == nullptr || WidgetBlueprint->WidgetTree == nullptr)
		{
			OutReason = TEXT("WidgetBlueprint or WidgetTree is null.");
			return false;
		}

		TMap<FString, UWidget*> WidgetsByName;
		BuildLiveWidgetMap(WidgetBlueprint, WidgetsByName);

		if (!TryEnsureWidgetObjectsForTree(WidgetBlueprint, Step.WidgetTree, WidgetsByName, OutReason))
		{
			return false;
		}

		BuildLiveWidgetMap(WidgetBlueprint, WidgetsByName);

		TSet<FString> DesiredNames;
		CollectWidgetTreeNames(Step.WidgetTree, DesiredNames);

		for (const FString& WidgetName : DesiredNames)
		{
			if (UWidget* Widget = WidgetsByName.FindRef(WidgetName))
			{
				if (!TryDetachWidgetFromCurrentPlacement(WidgetBlueprint, Widget, OutReason))
				{
					return false;
				}
			}
		}

		WidgetBlueprint->WidgetTree->SetFlags(RF_Transactional);
		WidgetBlueprint->WidgetTree->Modify();
		WidgetBlueprint->WidgetTree->RootWidget = nullptr;
		ClearNamedSlotHostContent(TScriptInterface<INamedSlotInterface>(WidgetBlueprint->WidgetTree));

		for (const FString& WidgetName : DesiredNames)
		{
			if (UWidget* Widget = WidgetsByName.FindRef(WidgetName))
			{
				if (UPanelWidget* PanelWidget = Cast<UPanelWidget>(Widget))
				{
					PanelWidget->SetFlags(RF_Transactional);
					PanelWidget->Modify();
					while (PanelWidget->GetChildrenCount() > 0)
					{
						PanelWidget->RemoveChild(PanelWidget->GetChildAt(0));
					}
				}

				if (INamedSlotInterface* NamedSlotHost = Cast<INamedSlotInterface>(Widget))
				{
					ClearNamedSlotHostContent(TScriptInterface<INamedSlotInterface>(Widget));
				}
			}
		}

		if (Step.WidgetTree.Root.IsValid())
		{
			UWidget* RootWidget = WidgetsByName.FindRef(Step.WidgetTree.Root->Name);
			if (RootWidget == nullptr)
			{
				OutReason = FString::Printf(TEXT("Root widget '%s' was not available during structure apply."), *Step.WidgetTree.Root->Name);
				return false;
			}

			WidgetBlueprint->WidgetTree->RootWidget = RootWidget;
			if (!TryAttachAndApplyWidgetNode(Step.WidgetTree.Root, WidgetsByName, OutReason))
			{
				return false;
			}
		}

		for (const FCanonicalWidgetTreeNamedSlotContent& Entry : Step.WidgetTree.NamedSlotBindings)
		{
			UWidget* ContentWidget = nullptr;
			if (Entry.Content.IsValid())
			{
				ContentWidget = WidgetsByName.FindRef(Entry.Content->Name);
				if (ContentWidget == nullptr)
				{
					OutReason = FString::Printf(TEXT("Top-level named-slot content '%s' was not available during structure apply."), *Entry.Content->Name);
					return false;
				}
			}

			WidgetBlueprint->WidgetTree->SetContentForSlot(FName(*Entry.SlotName), ContentWidget);
			if (Entry.Content.IsValid() && !TryAttachAndApplyWidgetNode(Entry.Content, WidgetsByName, OutReason))
			{
				return false;
			}
		}

		BuildLiveWidgetMap(WidgetBlueprint, WidgetsByName);
		TSet<UWidget*> WidgetsToDelete;
		for (const TPair<FString, UWidget*>& Pair : WidgetsByName)
		{
			if (DesiredNames.Contains(Pair.Key) || Pair.Value == nullptr)
			{
				continue;
			}

			if (!IsExtraWidgetCoveredByAnotherExtra(WidgetBlueprint, Pair.Value, DesiredNames))
			{
				WidgetsToDelete.Add(Pair.Value);
			}
		}

		if (!WidgetsToDelete.IsEmpty())
		{
			FWidgetBlueprintEditorUtils::DeleteWidgets(
				WidgetBlueprint,
				WidgetsToDelete,
				FWidgetBlueprintEditorUtils::EDeleteWidgetWarningType::DeleteSilently);
		}

		return true;
	}

	bool ExecuteStructurePatchInternal(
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

		TArray<FUnrealAssistantWidgetStructurePatchStep> PatchSteps;
		if (!TryBuildStructurePatchPlan(AssetData, WidgetBlueprint, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.AfterPreviewSnapshot = CloneJsonObject(OutResult.BeforeSnapshot);
		ApplyStructurePreviewSnapshot(OutResult.AfterPreviewSnapshot, PatchSteps);
		OutResult.PlannedChangeCount = PatchSteps.Num();
		OutResult.PreviewDiff = BuildStructureDiffObject(PatchSteps);

		if (bDryRun)
		{
			OutResult.CompileResult = MakeSkippedResult(TEXT("Dry-run does not compile WidgetBlueprint assets."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("Dry-run does not save WidgetBlueprint assets."));
			return true;
		}

		if (PatchSteps.IsEmpty())
		{
			OutResult.AfterSnapshot = CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.CompileResult = MakeSkippedResult(TEXT("No effective WidgetBlueprint structure changes were planned."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("No effective WidgetBlueprint structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		for (const FUnrealAssistantWidgetStructurePatchStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!TryApplyStructureStepToLiveWidgetBlueprint(WidgetBlueprint, Step, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.Path, WidgetStructurePatchHint));
				return false;
			}
		}

		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(WidgetBlueprint);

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

		if (!DoStructureRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot, PatchSteps))
		{
			OutResult.Warnings.Add(TEXT("Live WidgetBlueprint exact /widget_tree result differs from the dry-run preview snapshot after compile/save."));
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
	bool bHasStructureOperations = false;
	bool bHasPropertyOperations = false;
	for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
	{
		if (IsGraphPatchPath(Operation.Path))
		{
			bHasGraphOperations = true;
		}
		else if (IsWidgetTreeStructurePatchPath(Operation.Path))
		{
			bHasStructureOperations = true;
		}
		else
		{
			bHasPropertyOperations = true;
		}
	}

	if ((bHasGraphOperations && (bHasStructureOperations || bHasPropertyOperations)) ||
		(bHasStructureOperations && bHasPropertyOperations))
	{
		OutResult = {};
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("WidgetBlueprint exact /widget_tree, WidgetBlueprint property patches, and WidgetBlueprint graph patches must be sent in separate requests."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			TEXT("Send exact /widget_tree separately from /graphs/... and separately from /widget_tree/widgets/<widget>/... property routes.")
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

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, WidgetBlueprint, PatchOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, WidgetBlueprint, PatchOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
}
