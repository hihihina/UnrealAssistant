#include "Blueprint/UnrealAssistantBlueprintWriter.h"

#include "Algo/Sort.h"
#include "Algo/Unique.h"
#include "Animation/AnimBlueprint.h"
#include "AssetRegistry/AssetData.h"
#include "Blueprint/UnrealAssistantBlueprintGraphWriter.h"
#include "Components/ActorComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Dom/JsonValue.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Export/UnrealAssistantAssetExporter.h"
#include "FileHelpers.h"
#include "GameFramework/Actor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/SpringArmComponent.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SubobjectData.h"
#include "SubobjectDataHandle.h"
#include "SubobjectDataSubsystem.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UnrealType.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"

namespace
{
	constexpr const TCHAR* BlueprintPatchHint = TEXT("Use export_asset_json first to inspect writable fields.");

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

	enum class EUnrealAssistantBlueprintTargetKind : uint8
	{
		DefaultField,
		VariableDefaultValue,
		ComponentProperty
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

	struct FUnrealAssistantBlueprintPatchStep
	{
		FString Op;
		FString Path;
		EUnrealAssistantBlueprintTargetKind TargetKind = EUnrealAssistantBlueprintTargetKind::DefaultField;
		FString FieldName;
		FString VariableName;
		FString ComponentId;
		FUnrealAssistantResolvedBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FUnrealAssistantBlueprintVariableStructureStep
	{
		FString Op;
		FString Path;
		FString VariableName;
		FString TypeName;
		FEdGraphPinType PinType;
		FString DefaultValueString;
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

	bool IsVariableStructurePatchPath(const FString& Path)
	{
		FString TrimmedPath = Path;
		TrimmedPath.TrimStartAndEndInline();
		TrimmedPath.RemoveFromStart(TEXT("/"));

		TArray<FString> Tokens;
		TrimmedPath.ParseIntoArray(Tokens, TEXT("/"), true);
		return Tokens.Num() >= 2 && Tokens[0] == TEXT("variables") && !(Tokens.Num() == 3 && Tokens[2] == TEXT("default_value"));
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

	TSharedPtr<FJsonValue> MakeJsonStringArrayValue(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> JsonValues;
		JsonValues.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			JsonValues.Add(MakeShared<FJsonValueString>(Value));
		}
		return MakeShared<FJsonValueArray>(JsonValues);
	}

	TArray<FString> GetWritableDefaultFieldNames()
	{
		return {
			TEXT("preview_mesh"),
			TEXT("preview_animation_blueprint"),
			TEXT("preview_animation_blueprint_application_method"),
			TEXT("preview_animation_blueprint_tag"),
			TEXT("use_multi_threaded_animation_update"),
			TEXT("warn_about_blueprint_usage"),
			TEXT("enable_linked_anim_layer_instance_sharing"),
			TEXT("tags"),
			TEXT("actor_hidden_in_game"),
			TEXT("can_be_damaged"),
			TEXT("use_controller_rotation_pitch"),
			TEXT("use_controller_rotation_yaw"),
			TEXT("use_controller_rotation_roll")
		};
	}

	TArray<FString> GetWritableComponentFieldNames()
	{
		return {
			TEXT("component_tags"),
			TEXT("generate_overlap_events"),
			TEXT("collision_enabled"),
			TEXT("collision_profile_name"),
			TEXT("can_character_step_up_on"),
			TEXT("target_arm_length"),
			TEXT("max_walk_speed")
		};
	}

	bool TryGetNonEmptyString(const TSharedPtr<FJsonValue>& Value, FString& OutString)
	{
		if (!Value.IsValid() || Value->Type != EJson::String)
		{
			return false;
		}

		OutString = Value->AsString();
		return !OutString.IsEmpty();
	}

	bool TryGetStringArray(const TSharedPtr<FJsonValue>& Value, TArray<FString>& OutValues)
	{
		OutValues.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Entry : Value->AsArray())
		{
			FString StringValue;
			if (!TryGetNonEmptyString(Entry, StringValue))
			{
				return false;
			}

			OutValues.Add(MoveTemp(StringValue));
		}

		OutValues.Sort();
		OutValues.SetNum(Algo::Unique(OutValues));
		return true;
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
		UBlueprint* Blueprint,
		TSharedPtr<FJsonObject>& OutSnapshot,
		FUnrealAssistantCommandError& OutError)
	{
		FUnrealAssistantAssetExportResult ExportResult;
		if (!FUnrealAssistantAssetExporter::Export(
			AssetData,
			Blueprint,
			UnrealAssistant::Protocol::BridgeFullExportMode,
			ExportResult,
			OutError))
		{
			return false;
		}

		if (!TryDeserializeJsonObject(ExportResult.Json, OutSnapshot))
		{
			OutError.Code = TEXT("INTERNAL_ERROR");
			OutError.Message = TEXT("Failed to parse the exported Blueprint snapshot JSON.");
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

	FString BuildComponentId(const FSubobjectData& Data, const UActorComponent* ComponentTemplate)
	{
		FString ComponentId = Data.GetVariableName().ToString();
		if (ComponentId.IsEmpty() && ComponentTemplate != nullptr)
		{
			ComponentId = ComponentTemplate->GetName();
		}
		if (ComponentId.IsEmpty() && ComponentTemplate != nullptr)
		{
			ComponentId = FString::Printf(TEXT("%s_%08X"), *ComponentTemplate->GetClass()->GetName(), GetTypeHash(ComponentTemplate->GetPathName()));
		}
		return ComponentId;
	}

	bool TryFindBlueprintComponent(UBlueprint* Blueprint, const FString& ComponentId, UObject*& OutObject)
	{
		OutObject = nullptr;

		USubobjectDataSubsystem* SubobjectDataSubsystem = USubobjectDataSubsystem::Get();
		if (Blueprint == nullptr || SubobjectDataSubsystem == nullptr)
		{
			return false;
		}

		TSet<FString> SeenComponents;
		TArray<FSubobjectDataHandle> Handles;
		SubobjectDataSubsystem->K2_GatherSubobjectDataForBlueprint(Blueprint, Handles);

		for (const FSubobjectDataHandle& Handle : Handles)
		{
			FSubobjectData Data;
			if (!SubobjectDataSubsystem->K2_FindSubobjectDataFromHandle(Handle, Data) || !Data.IsValid() || !Data.IsComponent())
			{
				continue;
			}

			UActorComponent* ComponentTemplate = const_cast<UActorComponent*>(Cast<UActorComponent>(Data.GetObjectForBlueprint(Blueprint)));
			if (ComponentTemplate == nullptr)
			{
				continue;
			}

			if (SeenComponents.Contains(ComponentTemplate->GetPathName()))
			{
				continue;
			}
			SeenComponents.Add(ComponentTemplate->GetPathName());

			if (BuildComponentId(Data, ComponentTemplate) == ComponentId)
			{
				OutObject = ComponentTemplate;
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

		OutReason = FString::Printf(TEXT("Property '%s' is not part of the supported Blueprint write types."), *LeafProperty->GetName());
		return false;
	}

	const void* GetLeafValuePtr(const FUnrealAssistantResolvedBinding& Binding)
	{
		return Binding.LeafProperty != nullptr && Binding.LeafContainerPtr != nullptr
			? Binding.LeafProperty->ContainerPtrToValuePtr<void>(Binding.LeafContainerPtr)
			: nullptr;
	}

	void* GetMutableLeafValuePtr(const FUnrealAssistantResolvedBinding& Binding)
	{
		return Binding.LeafProperty != nullptr && Binding.LeafContainerPtr != nullptr
			? Binding.LeafProperty->ContainerPtrToValuePtr<void>(Binding.LeafContainerPtr)
			: nullptr;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = BlueprintPatchHint)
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

	bool TryFindComponentSnapshotObject(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& ComponentId,
		TSharedPtr<FJsonObject>& OutComponentObject)
	{
		OutComponentObject.Reset();

		const TArray<TSharedPtr<FJsonValue>>* Components = nullptr;
		if (!Snapshot.IsValid() || !Snapshot->TryGetArrayField(TEXT("components"), Components) || Components == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Entry : *Components)
		{
			if (!Entry.IsValid() || Entry->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> ComponentObject = Entry->AsObject();
			FString EntryId;
			if (ComponentObject.IsValid() && ComponentObject->TryGetStringField(TEXT("id"), EntryId) && EntryId == ComponentId)
			{
				OutComponentObject = ComponentObject;
				return true;
			}
		}

		return false;
	}

	bool TryFindVariableSnapshotObject(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& VariableName,
		TSharedPtr<FJsonObject>& OutVariableObject)
	{
		OutVariableObject.Reset();

		TSharedPtr<FJsonObject> VariablesObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("variables"), VariablesObject))
		{
			return false;
		}

		return TryGetObjectFieldChecked(VariablesObject, VariableName, OutVariableObject);
	}

	bool TryBuildBlueprintVariablePinType(
		const FString& InputTypeName,
		FEdGraphPinType& OutPinType,
		FString& OutCanonicalTypeName,
		FString& OutReason)
	{
		const FString NormalizedType = InputTypeName.TrimStartAndEnd().ToLower();
		if (NormalizedType.IsEmpty())
		{
			OutReason = TEXT("Variable definition is missing the type field.");
			return false;
		}

		OutPinType = FEdGraphPinType();
		OutPinType.PinSubCategory = NAME_None;
		OutPinType.ContainerType = EPinContainerType::None;
		OutPinType.PinValueType = FEdGraphTerminalType();
		OutCanonicalTypeName = NormalizedType;

		if (NormalizedType == TEXT("bool") || NormalizedType == TEXT("boolean"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
			OutCanonicalTypeName = TEXT("bool");
			return true;
		}

		if (NormalizedType == TEXT("int") || NormalizedType == TEXT("int32"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_Int;
			OutCanonicalTypeName = TEXT("int");
			return true;
		}

		if (NormalizedType == TEXT("int64"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_Int64;
			return true;
		}

		if (NormalizedType == TEXT("float"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_Float;
			return true;
		}

		if (NormalizedType == TEXT("double"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_Double;
			return true;
		}

		if (NormalizedType == TEXT("name"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_Name;
			return true;
		}

		if (NormalizedType == TEXT("string"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_String;
			return true;
		}

		if (NormalizedType == TEXT("text"))
		{
			OutPinType.PinCategory = UEdGraphSchema_K2::PC_Text;
			return true;
		}

		OutReason = FString::Printf(
			TEXT("Variable type '%s' is not supported by the Blueprint variable structure writer yet. Supported primitive declaration types are bool, int, int64, float, double, name, string, and text."),
			*InputTypeName);
		return false;
	}

	bool TryCanonicalizeBlueprintVariableDefaultValue(
		const FString& CanonicalTypeName,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutDefaultValueString,
		FString& OutReason)
	{
		OutCanonicalValue.Reset();
		OutDefaultValueString.Reset();

		auto RequireJsonType = [&OutReason](const TSharedPtr<FJsonValue>& Value, EJson RequiredType, const TCHAR* ExpectedDescription)
		{
			if (!Value.IsValid() || Value->Type != RequiredType)
			{
				OutReason = FString::Printf(TEXT("Variable default_value must be %s."), ExpectedDescription);
				return false;
			}

			return true;
		};

		if (CanonicalTypeName == TEXT("bool"))
		{
			const bool bValue = InputValue.IsValid() ? InputValue->AsBool() : false;
			if (InputValue.IsValid() && InputValue->Type != EJson::Boolean)
			{
				OutReason = TEXT("Variable default_value for bool must be true or false.");
				return false;
			}

			OutCanonicalValue = MakeShared<FJsonValueBoolean>(bValue);
			OutDefaultValueString = bValue ? TEXT("true") : TEXT("false");
			return true;
		}

		if (CanonicalTypeName == TEXT("int"))
		{
			if (InputValue.IsValid() && InputValue->Type != EJson::Number)
			{
				OutReason = TEXT("Variable default_value for int must be a JSON number.");
				return false;
			}

			const int32 Value = InputValue.IsValid() ? static_cast<int32>(InputValue->AsNumber()) : 0;
			OutCanonicalValue = MakeShared<FJsonValueNumber>(Value);
			OutDefaultValueString = FString::FromInt(Value);
			return true;
		}

		if (CanonicalTypeName == TEXT("int64"))
		{
			if (InputValue.IsValid() && InputValue->Type != EJson::Number)
			{
				OutReason = TEXT("Variable default_value for int64 must be a JSON number.");
				return false;
			}

			const int64 Value = InputValue.IsValid() ? static_cast<int64>(InputValue->AsNumber()) : 0;
			OutCanonicalValue = MakeShared<FJsonValueNumber>(static_cast<double>(Value));
			OutDefaultValueString = LexToString(Value);
			return true;
		}

		if (CanonicalTypeName == TEXT("float") || CanonicalTypeName == TEXT("double"))
		{
			if (InputValue.IsValid() && InputValue->Type != EJson::Number)
			{
				OutReason = TEXT("Variable default_value for float/double must be a JSON number.");
				return false;
			}

			const double Value = InputValue.IsValid() ? InputValue->AsNumber() : 0.0;
			OutCanonicalValue = MakeShared<FJsonValueNumber>(Value);
			OutDefaultValueString = FString::SanitizeFloat(Value);
			return true;
		}

		if (CanonicalTypeName == TEXT("name") || CanonicalTypeName == TEXT("string") || CanonicalTypeName == TEXT("text"))
		{
			if (InputValue.IsValid() && InputValue->Type != EJson::String)
			{
				OutReason = TEXT("Variable default_value for name/string/text must be a JSON string.");
				return false;
			}

			const FString Value = InputValue.IsValid() ? InputValue->AsString() : FString();
			OutCanonicalValue = MakeShared<FJsonValueString>(Value);
			OutDefaultValueString = Value;
			return true;
		}

		OutReason = FString::Printf(TEXT("Variable default_value type '%s' is not supported yet."), *CanonicalTypeName);
		return false;
	}

	bool TryParseBlueprintVariableDefinition(
		const TSharedPtr<FJsonValue>& DefinitionValue,
		FEdGraphPinType& OutPinType,
		FString& OutTypeName,
		FString& OutDefaultValueString,
		TSharedPtr<FJsonValue>& OutCanonicalDefinition,
		FString& OutReason)
	{
		OutCanonicalDefinition.Reset();
		OutDefaultValueString.Reset();
		OutTypeName.Reset();

		if (!DefinitionValue.IsValid() || DefinitionValue->Type != EJson::Object)
		{
			OutReason = TEXT("Variable add/replace requires an object value with at least { type, default_value }.");
			return false;
		}

		const TSharedPtr<FJsonObject> DefinitionObject = DefinitionValue->AsObject();
		FString TypeName;
		if (!DefinitionObject.IsValid() || !DefinitionObject->TryGetStringField(TEXT("type"), TypeName))
		{
			OutReason = TEXT("Variable definition is missing the string field 'type'.");
			return false;
		}

		if (!TryBuildBlueprintVariablePinType(TypeName, OutPinType, OutTypeName, OutReason))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* DefaultValuePtr = DefinitionObject->Values.Find(TEXT("default_value"));
		TSharedPtr<FJsonValue> CanonicalDefaultValue;
		if (!TryCanonicalizeBlueprintVariableDefaultValue(
			OutTypeName,
			DefaultValuePtr != nullptr ? *DefaultValuePtr : nullptr,
			CanonicalDefaultValue,
			OutDefaultValueString,
			OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalDefinitionObject = MakeShared<FJsonObject>();
		CanonicalDefinitionObject->SetStringField(TEXT("type"), OutTypeName);
		CanonicalDefinitionObject->SetField(TEXT("default_value"), CloneJsonValue(CanonicalDefaultValue));
		OutCanonicalDefinition = MakeShared<FJsonValueObject>(CanonicalDefinitionObject);
		return true;
	}

	bool TryGetSnapshotValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FUnrealAssistantBlueprintPatchStep& Step,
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
		case EUnrealAssistantBlueprintTargetKind::DefaultField:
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

		case EUnrealAssistantBlueprintTargetKind::VariableDefaultValue:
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

		case EUnrealAssistantBlueprintTargetKind::ComponentProperty:
		{
			TSharedPtr<FJsonObject> ComponentObject;
			if (!TryFindComponentSnapshotObject(Snapshot, Step.ComponentId, ComponentObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot component '%s' was not found."), *Step.ComponentId);
				return false;
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			if (!TryGetObjectFieldChecked(ComponentObject, TEXT("properties"), PropertiesObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot component '%s' is missing the properties object."), *Step.ComponentId);
				return false;
			}

			const TSharedPtr<FJsonValue>* ExistingValue = PropertiesObject->Values.Find(Step.FieldName);
			if (ExistingValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Snapshot component field '%s' was not found."), *Step.Path);
				return false;
			}

			OutValue = *ExistingValue;
			return true;
		}

		default:
			OutReason = TEXT("Unsupported Blueprint patch target.");
			return false;
		}
	}

	bool ApplyStepToSnapshot(
		const FUnrealAssistantBlueprintPatchStep& Step,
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
		case EUnrealAssistantBlueprintTargetKind::DefaultField:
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

		case EUnrealAssistantBlueprintTargetKind::VariableDefaultValue:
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

		case EUnrealAssistantBlueprintTargetKind::ComponentProperty:
		{
			TSharedPtr<FJsonObject> ComponentObject;
			if (!TryFindComponentSnapshotObject(Snapshot, Step.ComponentId, ComponentObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot component '%s' was not found."), *Step.ComponentId);
				return false;
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			if (!TryGetObjectFieldChecked(ComponentObject, TEXT("properties"), PropertiesObject))
			{
				OutReason = FString::Printf(TEXT("Snapshot component '%s' is missing the properties object."), *Step.ComponentId);
				return false;
			}

			PropertiesObject->SetField(Step.FieldName, CloneJsonValue(Step.NewValue));
			return true;
		}

		default:
			OutReason = TEXT("Unsupported Blueprint patch target.");
			return false;
		}
	}

	bool IsTagArrayPath(const FString& Path)
	{
		return Path.Equals(TEXT("/defaults/tags"), ESearchCase::CaseSensitive) ||
			Path.EndsWith(TEXT("/properties/component_tags"), ESearchCase::CaseSensitive);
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

		auto TryNormalizeToObjectPath = [](const FString& InPath, FString& OutPath) -> bool
		{
			if (InPath.IsEmpty())
			{
				return false;
			}

			if (InPath.Contains(TEXT(".")))
			{
				OutPath = InPath;
				return true;
			}

			if (FPackageName::IsValidLongPackageName(InPath))
			{
				const FString AssetName = FPackageName::GetLongPackageAssetName(InPath);
				if (!AssetName.IsEmpty())
				{
					OutPath = FString::Printf(TEXT("%s.%s"), *InPath, *AssetName);
					return true;
				}
			}

			return false;
		};

		FString ObjectPath = Candidate;
		UObject* ResolvedObject = FindObject<UObject>(nullptr, *Candidate);

		if (ResolvedObject == nullptr)
		{
			TryNormalizeToObjectPath(Candidate, ObjectPath);
			ResolvedObject = FindObject<UObject>(nullptr, *ObjectPath);
		}

		if (ResolvedObject == nullptr)
		{
			FString LoadPath = Candidate;
			TryNormalizeToObjectPath(Candidate, LoadPath);

			const FSoftObjectPath SoftObjectPath(LoadPath);
			if (!SoftObjectPath.IsValid())
			{
				OutReason = FString::Printf(TEXT("Object reference '%s' is not a valid Unreal object path."), *InputPath);
				return false;
			}

			ResolvedObject = SoftObjectPath.TryLoad();
			ObjectPath = LoadPath;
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
			TArray<FString> Values;
			if (!TryGetStringArray(InputValue, Values))
			{
				OutReason = TEXT("Expected an array of non-empty strings.");
				return false;
			}

			OutCanonicalValue = MakeJsonStringArrayValue(Values);
			return true;
		}

		default:
			OutReason = TEXT("Unsupported property type for Blueprint patching.");
			return false;
		}
	}

	bool TryCanonicalizeArrayMutationValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FString>& OutValues,
		FString& OutReason)
	{
		OutValues.Reset();

		if (!InputValue.IsValid())
		{
			OutReason = TEXT("Tag array patch requires a value.");
			return false;
		}

		if (InputValue->Type == EJson::String)
		{
			FString SingleValue = InputValue->AsString();
			if (SingleValue.IsEmpty())
			{
				OutReason = TEXT("Tag values must be non-empty strings.");
				return false;
			}

			OutValues.Add(MoveTemp(SingleValue));
			return true;
		}

		if (TryGetStringArray(InputValue, OutValues))
		{
			return true;
		}

		OutReason = TEXT("Expected a string or an array of strings.");
		return false;
	}

	bool TryComputeArrayMutationValue(
		const FString& OperationName,
		const TSharedPtr<FJsonValue>& OldValue,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutNewValue,
		FString& OutReason)
	{
		TArray<FString> ExistingValues;
		if (!TryGetStringArray(OldValue, ExistingValues))
		{
			OutReason = TEXT("Existing snapshot value is not a string array.");
			return false;
		}

		TArray<FString> PatchValues;
		if (!TryCanonicalizeArrayMutationValue(InputValue, PatchValues, OutReason))
		{
			return false;
		}

		TSet<FString> ResultSet(ExistingValues);
		if (OperationName.Equals(TEXT("add"), ESearchCase::IgnoreCase))
		{
			for (const FString& Value : PatchValues)
			{
				ResultSet.Add(Value);
			}
		}
		else if (OperationName.Equals(TEXT("remove"), ESearchCase::IgnoreCase))
		{
			for (const FString& Value : PatchValues)
			{
				ResultSet.Remove(Value);
			}
		}
		else
		{
			OutReason = TEXT("Unsupported array mutation op.");
			return false;
		}

		TArray<FString> ResultValues = ResultSet.Array();
		ResultValues.Sort();
		OutNewValue = MakeJsonStringArrayValue(ResultValues);
		return true;
	}

	bool TryResolveDefaultTarget(
		UBlueprint* Blueprint,
		const FString& FieldName,
		FUnrealAssistantBlueprintPatchStep& OutStep,
		FString& OutReason)
	{
		if (Blueprint == nullptr || Blueprint->GeneratedClass == nullptr)
		{
			OutReason = TEXT("Blueprint generated class is unavailable.");
			return false;
		}

		if (UAnimBlueprint* AnimBlueprint = Cast<UAnimBlueprint>(Blueprint))
		{
			OutStep.TargetKind = EUnrealAssistantBlueprintTargetKind::DefaultField;
			OutStep.FieldName = FieldName;

			if (FieldName == TEXT("preview_mesh"))
			{
				return TryResolvePropertyBinding(AnimBlueprint, { TEXT("PreviewSkeletalMesh") }, OutStep.Binding, OutReason);
			}

			if (FieldName == TEXT("preview_animation_blueprint"))
			{
				return TryResolvePropertyBinding(AnimBlueprint, { TEXT("PreviewAnimationBlueprint") }, OutStep.Binding, OutReason);
			}

			if (FieldName == TEXT("preview_animation_blueprint_application_method"))
			{
				return TryResolvePropertyBinding(AnimBlueprint, { TEXT("PreviewAnimationBlueprintApplicationMethod") }, OutStep.Binding, OutReason);
			}

			if (FieldName == TEXT("preview_animation_blueprint_tag"))
			{
				return TryResolvePropertyBinding(AnimBlueprint, { TEXT("PreviewAnimationBlueprintTag") }, OutStep.Binding, OutReason);
			}

			if (FieldName == TEXT("use_multi_threaded_animation_update"))
			{
				return TryResolvePropertyBinding(AnimBlueprint, { TEXT("bUseMultiThreadedAnimationUpdate") }, OutStep.Binding, OutReason);
			}

			if (FieldName == TEXT("warn_about_blueprint_usage"))
			{
				return TryResolvePropertyBinding(AnimBlueprint, { TEXT("bWarnAboutBlueprintUsage") }, OutStep.Binding, OutReason);
			}

			if (FieldName == TEXT("enable_linked_anim_layer_instance_sharing"))
			{
				return TryResolvePropertyBinding(AnimBlueprint, { TEXT("bEnableLinkedAnimLayerInstanceSharing") }, OutStep.Binding, OutReason);
			}

			OutReason = FString::Printf(TEXT("Default field '%s' is not writable on AnimBlueprint assets."), *FieldName);
			return false;
		}

		AActor* ActorCDO = Cast<AActor>(Blueprint->GeneratedClass->GetDefaultObject());
		if (ActorCDO == nullptr)
		{
			OutReason = TEXT("Only actor-based Blueprints currently support default field patching.");
			return false;
		}
		APawn* PawnCDO = Cast<APawn>(ActorCDO);

		OutStep.TargetKind = EUnrealAssistantBlueprintTargetKind::DefaultField;
		OutStep.FieldName = FieldName;

		if (FieldName == TEXT("tags"))
		{
			return TryResolvePropertyBinding(ActorCDO, { TEXT("Tags") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("actor_hidden_in_game"))
		{
			return TryResolvePropertyBinding(ActorCDO, { TEXT("bHidden") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("can_be_damaged"))
		{
			return TryResolvePropertyBinding(ActorCDO, { TEXT("bCanBeDamaged") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("use_controller_rotation_pitch"))
		{
			if (PawnCDO == nullptr)
			{
				OutReason = TEXT("Field 'use_controller_rotation_pitch' is only writable on Pawn/Character Blueprints.");
				return false;
			}
			return TryResolvePropertyBinding(PawnCDO, { TEXT("bUseControllerRotationPitch") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("use_controller_rotation_yaw"))
		{
			if (PawnCDO == nullptr)
			{
				OutReason = TEXT("Field 'use_controller_rotation_yaw' is only writable on Pawn/Character Blueprints.");
				return false;
			}
			return TryResolvePropertyBinding(PawnCDO, { TEXT("bUseControllerRotationYaw") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("use_controller_rotation_roll"))
		{
			if (PawnCDO == nullptr)
			{
				OutReason = TEXT("Field 'use_controller_rotation_roll' is only writable on Pawn/Character Blueprints.");
				return false;
			}
			return TryResolvePropertyBinding(PawnCDO, { TEXT("bUseControllerRotationRoll") }, OutStep.Binding, OutReason);
		}

		OutReason = FString::Printf(TEXT("Default field '%s' is not writable."), *FieldName);
		return false;
	}

	bool TryResolveVariableTarget(
		UBlueprint* Blueprint,
		const FString& VariableName,
		FUnrealAssistantBlueprintPatchStep& OutStep,
		FString& OutReason)
	{
		if (Blueprint == nullptr || Blueprint->GeneratedClass == nullptr)
		{
			OutReason = TEXT("Blueprint generated class is unavailable.");
			return false;
		}

		if (!IsBlueprintDefinedVariable(Blueprint, VariableName))
		{
			OutReason = FString::Printf(TEXT("Variable '%s' is not a Blueprint-defined variable."), *VariableName);
			return false;
		}

		UObject* BlueprintCDO = Blueprint->GeneratedClass->GetDefaultObject();
		if (BlueprintCDO == nullptr)
		{
			OutReason = TEXT("Blueprint generated class does not have a default object.");
			return false;
		}

		OutStep.TargetKind = EUnrealAssistantBlueprintTargetKind::VariableDefaultValue;
		OutStep.VariableName = VariableName;
		return TryResolvePropertyBinding(BlueprintCDO, { FName(*VariableName) }, OutStep.Binding, OutReason);
	}

	bool TryResolveComponentTarget(
		UBlueprint* Blueprint,
		const FString& ComponentId,
		const FString& FieldName,
		FUnrealAssistantBlueprintPatchStep& OutStep,
		FString& OutReason)
	{
		UObject* ComponentObject = nullptr;
		if (!TryFindBlueprintComponent(Blueprint, ComponentId, ComponentObject))
		{
			OutReason = FString::Printf(TEXT("Component '%s' was not found on the Blueprint."), *ComponentId);
			return false;
		}

		OutStep.TargetKind = EUnrealAssistantBlueprintTargetKind::ComponentProperty;
		OutStep.ComponentId = ComponentId;
		OutStep.FieldName = FieldName;

		if (FieldName == TEXT("component_tags"))
		{
			return TryResolvePropertyBinding(ComponentObject, { TEXT("ComponentTags") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("generate_overlap_events"))
		{
			return TryResolvePropertyBinding(ComponentObject, { TEXT("bGenerateOverlapEvents") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("collision_enabled"))
		{
			return TryResolvePropertyBinding(ComponentObject, { TEXT("BodyInstance"), TEXT("CollisionEnabled") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("collision_profile_name"))
		{
			return TryResolvePropertyBinding(ComponentObject, { TEXT("BodyInstance"), TEXT("CollisionProfileName") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("can_character_step_up_on"))
		{
			return TryResolvePropertyBinding(ComponentObject, { TEXT("CanCharacterStepUpOn") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("target_arm_length"))
		{
			if (!ComponentObject->IsA<USpringArmComponent>())
			{
				OutReason = TEXT("Field 'target_arm_length' is only writable on SpringArmComponent.");
				return false;
			}
			return TryResolvePropertyBinding(ComponentObject, { TEXT("TargetArmLength") }, OutStep.Binding, OutReason);
		}

		if (FieldName == TEXT("max_walk_speed"))
		{
			if (!ComponentObject->IsA<UCharacterMovementComponent>())
			{
				OutReason = TEXT("Field 'max_walk_speed' is only writable on CharacterMovementComponent.");
				return false;
			}
			return TryResolvePropertyBinding(ComponentObject, { TEXT("MaxWalkSpeed") }, OutStep.Binding, OutReason);
		}

		OutReason = FString::Printf(TEXT("Component field '%s' is not writable."), *FieldName);
		return false;
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantBlueprintPatchStep& OutStep,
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

		if (NormalizedOp != TEXT("replace") && NormalizedOp != TEXT("add") && NormalizedOp != TEXT("remove"))
		{
			OutError = MakePatchError(
				TEXT("UNSUPPORTED_OPERATION"),
				FString::Printf(TEXT("Patch operation '%s' is not supported."), *Operation.Op),
				AssetPath,
				Operation.Path);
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
			if (!TryResolveDefaultTarget(Blueprint, Tokens[1], OutStep, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
				return false;
			}
		}
		else if (Tokens[0] == TEXT("variables") && Tokens.Num() == 3 && Tokens[2] == TEXT("default_value"))
		{
			if (!TryResolveVariableTarget(Blueprint, Tokens[1], OutStep, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
				return false;
			}
		}
		else if (Tokens[0] == TEXT("components") && Tokens.Num() == 4 && Tokens[2] == TEXT("properties"))
		{
			if (!TryResolveComponentTarget(Blueprint, Tokens[1], Tokens[3], OutStep, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
				return false;
			}
		}
		else
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_PATH"),
				FString::Printf(TEXT("Path '%s' is not a writable Blueprint patch route."), *Operation.Path),
				AssetPath,
				Operation.Path);
			return false;
		}

		if ((NormalizedOp == TEXT("add") || NormalizedOp == TEXT("remove")) && !IsTagArrayPath(Operation.Path))
		{
			OutError = MakePatchError(
				TEXT("UNSUPPORTED_OPERATION"),
				FString::Printf(TEXT("Patch op '%s' is only supported for tag arrays."), *NormalizedOp),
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
		if (NormalizedOp == TEXT("replace"))
		{
			if (!Operation.Value.IsValid())
			{
				OutError = MakePatchError(TEXT("INVALID_REQUEST"), TEXT("replace patch op requires a value."), AssetPath, Operation.Path);
				return false;
			}

			if (!TryCanonicalizeValue(OutStep.Binding, Operation.Value, OutStep.NewValue, CanonicalizeReason))
			{
				OutError = MakePatchError(TEXT("TYPE_MISMATCH"), CanonicalizeReason, AssetPath, Operation.Path);
				return false;
			}
		}
		else
		{
			if (!TryComputeArrayMutationValue(NormalizedOp, OutStep.OldValue, Operation.Value, OutStep.NewValue, CanonicalizeReason))
			{
				OutError = MakePatchError(TEXT("TYPE_MISMATCH"), CanonicalizeReason, AssetPath, Operation.Path);
				return false;
			}
		}

		if (AreJsonValuesEqual(OutStep.OldValue, OutStep.NewValue))
		{
			OutWarning = FString::Printf(TEXT("Patch '%s' does not change the current value and was skipped."), *Operation.Path);
		}

		return true;
	}

	TSharedPtr<FJsonObject> BuildDiffObject(const TArray<FUnrealAssistantBlueprintPatchStep>& PatchSteps)
	{
		TSharedPtr<FJsonObject> DiffObject = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Changes;
		Changes.Reserve(PatchSteps.Num());

		for (const FUnrealAssistantBlueprintPatchStep& Step : PatchSteps)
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

		void* ValuePtr = GetMutableLeafValuePtr(Binding);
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
			OutReason = TEXT("Unsupported property type for Blueprint patching.");
			return false;
		}
	}

	bool TryApplyStepToLiveBlueprint(UBlueprint* Blueprint, const FUnrealAssistantBlueprintPatchStep& Step, FString& OutReason)
	{
		if (Blueprint == nullptr)
		{
			OutReason = TEXT("Blueprint is null.");
			return false;
		}

		UObject* TargetObject = Step.Binding.TargetObject;
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("Blueprint patch target object is null.");
			return false;
		}

		Blueprint->Modify();
		if (Blueprint->GeneratedClass != nullptr)
		{
			Blueprint->GeneratedClass->Modify();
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
			FString::Printf(TEXT("Blueprint '%s' failed to compile after applying the patch."), Blueprint != nullptr ? *Blueprint->GetPathName() : TEXT("<null>")),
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
				TEXT("Blueprint is null and cannot be saved."),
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
			FString::Printf(TEXT("Blueprint package '%s' failed to save."), Package != nullptr ? *Package->GetName() : TEXT("<null>")),
			Blueprint->GetPathName(),
			FString(),
			TEXT("Check whether the package is writable or currently locked by source control.")
		};
		return false;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBlueprintPatchStep>& OutPatchSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutPatchSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantBlueprintPatchStep Step;
			FUnrealAssistantCommandError Error;
			FString Warning;
			if (!TryBuildPatchStep(AssetData, Blueprint, BeforeSnapshot, Operation, Step, Error, Warning))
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
		const TArray<FUnrealAssistantBlueprintPatchStep>& PatchSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FUnrealAssistantCommandError& OutError)
	{
		OutPreviewSnapshot = CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantBlueprintPatchStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!ApplyStepToSnapshot(Step, OutPreviewSnapshot, ApplyReason))
			{
				OutError = {
					TEXT("INTERNAL_ERROR"),
					ApplyReason,
					FString(),
					Step.Path,
					TEXT("Check the exported Blueprint snapshot shape for unsupported differences.")
				};
				return false;
			}
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantBlueprintPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!TryExportSnapshotJsonObject(AssetData, Blueprint, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBlueprintPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, Blueprint, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
			OutResult.CompileResult = MakeSkippedResult(TEXT("Dry-run does not compile Blueprint assets."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("Dry-run does not save Blueprint assets."));
			return true;
		}

		if (PatchSteps.IsEmpty())
		{
			OutResult.AfterSnapshot = CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.CompileResult = MakeSkippedResult(TEXT("No effective Blueprint changes were planned."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("No effective Blueprint changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		for (const FUnrealAssistantBlueprintPatchStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!TryApplyStepToLiveBlueprint(Blueprint, Step, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.Path));
				return false;
			}
		}

		FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);

		if (bAutoCompile)
		{
			FUnrealAssistantCommandError CompileError;
			if (!TryCompileBlueprint(Blueprint, OutResult.CompileResult, CompileError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(CompileError));
				return false;
			}
		}
		else
		{
			OutResult.CompileResult = MakeSkippedResult(TEXT("Blueprint auto-compile is disabled in settings."));
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!TrySaveBlueprint(Blueprint, OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = MakeSkippedResult(TEXT("Blueprint auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!TryExportSnapshotJsonObject(AssetData, Blueprint, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!AreJsonValuesEqual(MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot), MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live Blueprint result differs from the dry-run preview snapshot after compile/save."));
		}

		return true;
	}

	bool TryBuildVariableStructureStep(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& WorkingSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantBlueprintVariableStructureStep& OutStep,
		FUnrealAssistantCommandError& OutError,
		FString& OutWarning)
	{
		OutStep = {};
		OutWarning.Reset();

		const FString AssetPath = AssetData.PackageName.ToString();
		const FString NormalizedOp = Operation.Op.TrimStartAndEnd().ToLower();
		if (NormalizedOp != TEXT("add") && NormalizedOp != TEXT("remove") && NormalizedOp != TEXT("replace"))
		{
			OutError = MakePatchError(
				TEXT("UNSUPPORTED_OPERATION"),
				FString::Printf(TEXT("Blueprint variable structure patch operation '%s' is not supported."), *Operation.Op),
				AssetPath,
				Operation.Path,
				TEXT("Use add/remove/replace on /variables/<variable>. replace currently recreates a missing variable declaration."));
			return false;
		}

		const TArray<FString> Tokens = TokenizePatchPath(Operation.Path);
		if (Tokens.Num() != 2 || Tokens[0] != TEXT("variables"))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_PATH"),
				TEXT("Blueprint variable structure patch paths must use /variables/<variable>."),
				AssetPath,
				Operation.Path);
			return false;
		}

		OutStep.Op = NormalizedOp;
		OutStep.Path = Operation.Path;
		OutStep.VariableName = Tokens[1];

		TSharedPtr<FJsonObject> ExistingVariableObject;
		const bool bVariableExists = TryFindVariableSnapshotObject(WorkingSnapshot, OutStep.VariableName, ExistingVariableObject);

		if (NormalizedOp == TEXT("remove"))
		{
			if (!bVariableExists)
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("Blueprint variable '%s' was not found."), *OutStep.VariableName),
					AssetPath,
					Operation.Path);
				return false;
			}

			OutStep.OldValue = MakeShared<FJsonValueObject>(CloneJsonObject(ExistingVariableObject));
			OutStep.NewValue = MakeShared<FJsonValueNull>();
			return true;
		}

		if (!Operation.Value.IsValid())
		{
			OutError = MakePatchError(
				TEXT("INVALID_REQUEST"),
				TEXT("Blueprint variable add/replace requires an object value with { type, default_value }."),
				AssetPath,
				Operation.Path);
			return false;
		}

		if (NormalizedOp == TEXT("add") && bVariableExists)
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_PATH"),
				FString::Printf(TEXT("Blueprint variable '%s' already exists."), *OutStep.VariableName),
				AssetPath,
				Operation.Path,
				TEXT("Use /variables/<variable>/default_value for existing variable defaults, or remove the declaration before adding it again."));
			return false;
		}

		if (NormalizedOp == TEXT("replace") && bVariableExists)
		{
			const TSharedPtr<FJsonValue> ExistingValue = MakeShared<FJsonValueObject>(CloneJsonObject(ExistingVariableObject));
			if (AreJsonValuesEqual(ExistingValue, Operation.Value))
			{
				OutWarning = FString::Printf(TEXT("Blueprint variable '%s' already matches the requested declaration."), *OutStep.VariableName);
				return true;
			}

			OutError = MakePatchError(
				TEXT("UNSUPPORTED_OPERATION"),
				FString::Printf(TEXT("Blueprint variable replace for existing declaration '%s' is not supported yet."), *OutStep.VariableName),
				AssetPath,
				Operation.Path,
				TEXT("Use /variables/<variable>/default_value for default-only changes, or remove and then recreate the variable declaration."));
			return false;
		}

		FString ParseReason;
		if (!TryParseBlueprintVariableDefinition(
			Operation.Value,
			OutStep.PinType,
			OutStep.TypeName,
			OutStep.DefaultValueString,
			OutStep.NewValue,
			ParseReason))
		{
			OutError = MakePatchError(TEXT("TYPE_MISMATCH"), ParseReason, AssetPath, Operation.Path);
			return false;
		}

		if (bVariableExists)
		{
			OutStep.OldValue = MakeShared<FJsonValueObject>(CloneJsonObject(ExistingVariableObject));
		}
		else
		{
			OutStep.OldValue = MakeShared<FJsonValueNull>();
		}
		return true;
	}

	bool ApplyVariableStructureStepToSnapshot(
		const FUnrealAssistantBlueprintVariableStructureStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> VariablesObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("variables"), VariablesObject))
		{
			OutReason = TEXT("Blueprint snapshot is missing the variables object.");
			return false;
		}

		if (Step.Op == TEXT("remove"))
		{
			VariablesObject->RemoveField(Step.VariableName);
			return true;
		}

		VariablesObject->SetField(Step.VariableName, CloneJsonValue(Step.NewValue));
		return true;
	}

	TSharedPtr<FJsonObject> BuildVariableStructureDiffObject(const TArray<FUnrealAssistantBlueprintVariableStructureStep>& PatchSteps)
	{
		TSharedPtr<FJsonObject> DiffObject = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Changes;
		Changes.Reserve(PatchSteps.Num());

		for (const FUnrealAssistantBlueprintVariableStructureStep& Step : PatchSteps)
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

	bool BuildVariableStructurePatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBlueprintVariableStructureStep>& OutPatchSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutPatchSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TSharedPtr<FJsonObject> WorkingSnapshot = CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantBlueprintVariableStructureStep Step;
			FUnrealAssistantCommandError Error;
			FString Warning;
			if (!TryBuildVariableStructureStep(AssetData, WorkingSnapshot, Operation, Step, Error, Warning))
			{
				OutErrors.Add(MoveTemp(Error));
				continue;
			}

			if (!Warning.IsEmpty())
			{
				OutWarnings.Add(MoveTemp(Warning));
				continue;
			}

			FString ApplyReason;
			if (!ApplyVariableStructureStepToSnapshot(Step, WorkingSnapshot, ApplyReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.Path));
				continue;
			}

			OutPatchSteps.Add(MoveTemp(Step));
		}

		return OutErrors.IsEmpty();
	}

	bool TryGenerateVariableStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantBlueprintVariableStructureStep>& PatchSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FUnrealAssistantCommandError& OutError)
	{
		OutPreviewSnapshot = CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantBlueprintVariableStructureStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!ApplyVariableStructureStepToSnapshot(Step, OutPreviewSnapshot, ApplyReason))
			{
				OutError = {
					TEXT("INTERNAL_ERROR"),
					ApplyReason,
					FString(),
					Step.Path,
					TEXT("Check the exported Blueprint variable snapshot shape for unsupported differences.")
				};
				return false;
			}
		}

		return true;
	}

	bool TryApplyVariableStructureStepToLiveBlueprint(
		UBlueprint* Blueprint,
		const FUnrealAssistantBlueprintVariableStructureStep& Step,
		FString& OutReason)
	{
		if (Blueprint == nullptr)
		{
			OutReason = TEXT("Blueprint is null.");
			return false;
		}

		Blueprint->Modify();
		if (Step.Op == TEXT("remove"))
		{
			FBlueprintEditorUtils::RemoveMemberVariable(Blueprint, FName(*Step.VariableName));
			return true;
		}

		if (!FBlueprintEditorUtils::AddMemberVariable(Blueprint, FName(*Step.VariableName), Step.PinType, Step.DefaultValueString))
		{
			OutReason = FString::Printf(TEXT("Failed to create Blueprint variable '%s'."), *Step.VariableName);
			return false;
		}

		return true;
	}

	bool ExecuteVariableStructurePatchInternal(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantBlueprintPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!TryExportSnapshotJsonObject(AssetData, Blueprint, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBlueprintVariableStructureStep> PatchSteps;
		if (!BuildVariableStructurePatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.PlannedChangeCount = PatchSteps.Num();
		if (!TryGenerateVariableStructurePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		OutResult.PreviewDiff = BuildVariableStructureDiffObject(PatchSteps);

		if (bDryRun)
		{
			OutResult.CompileResult = MakeSkippedResult(TEXT("Dry-run does not compile Blueprint assets."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("Dry-run does not save Blueprint assets."));
			return true;
		}

		if (PatchSteps.IsEmpty())
		{
			OutResult.AfterSnapshot = CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.CompileResult = MakeSkippedResult(TEXT("No effective Blueprint variable-structure changes were planned."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("No effective Blueprint variable-structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		for (const FUnrealAssistantBlueprintVariableStructureStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!TryApplyVariableStructureStepToLiveBlueprint(Blueprint, Step, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.Path));
				return false;
			}
		}

		FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);

		if (bAutoCompile)
		{
			FUnrealAssistantCommandError CompileError;
			if (!TryCompileBlueprint(Blueprint, OutResult.CompileResult, CompileError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(CompileError));
				return false;
			}
		}
		else
		{
			OutResult.CompileResult = MakeSkippedResult(TEXT("Blueprint auto-compile is disabled in settings."));
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!TrySaveBlueprint(Blueprint, OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = MakeSkippedResult(TEXT("Blueprint auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!TryExportSnapshotJsonObject(AssetData, Blueprint, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!AreJsonValuesEqual(MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot), MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live Blueprint variable-structure result differs from the dry-run preview snapshot after compile/save."));
		}

		return true;
	}

	bool BuildRestoreOperationsFromSnapshots(
		const TSharedPtr<FJsonObject>& CurrentSnapshot,
		const TSharedPtr<FJsonObject>& TargetSnapshot,
		TArray<FUnrealAssistantPatchOperation>& OutOperations,
		FUnrealAssistantCommandError& OutError)
	{
		OutOperations.Reset();
		if (!CurrentSnapshot.IsValid() || !TargetSnapshot.IsValid())
		{
			OutError = {
				TEXT("ROLLBACK_FAILED"),
				TEXT("Rollback requires both current and target snapshots."),
				FString(),
				FString(),
				TEXT("Confirm the audit record still contains before_snapshot.")
			};
			return false;
		}

		auto AddReplaceIfChanged = [&OutOperations](const FString& Path, const TSharedPtr<FJsonValue>& CurrentValue, const TSharedPtr<FJsonValue>& TargetValue)
		{
			if (!AreJsonValuesEqual(CurrentValue, TargetValue))
			{
				FUnrealAssistantPatchOperation Operation;
				Operation.Op = TEXT("replace");
				Operation.Path = Path;
				Operation.Value = CloneJsonValue(TargetValue);
				OutOperations.Add(MoveTemp(Operation));
			}
		};

		TSharedPtr<FJsonObject> CurrentDefaults;
		TSharedPtr<FJsonObject> TargetDefaults;
		if (TryGetObjectFieldChecked(CurrentSnapshot, TEXT("defaults"), CurrentDefaults) &&
			TryGetObjectFieldChecked(TargetSnapshot, TEXT("defaults"), TargetDefaults))
		{
			for (const FString& FieldName : GetWritableDefaultFieldNames())
			{
				const TSharedPtr<FJsonValue>* CurrentValue = CurrentDefaults->Values.Find(FieldName);
				const TSharedPtr<FJsonValue>* TargetValue = TargetDefaults->Values.Find(FieldName);
				if (TargetValue != nullptr)
				{
					AddReplaceIfChanged(FString::Printf(TEXT("/defaults/%s"), *FieldName), CurrentValue != nullptr ? *CurrentValue : MakeShared<FJsonValueNull>(), *TargetValue);
				}
			}
		}

		TSharedPtr<FJsonObject> CurrentVariables;
		TSharedPtr<FJsonObject> TargetVariables;
		if (TryGetObjectFieldChecked(CurrentSnapshot, TEXT("variables"), CurrentVariables) &&
			TryGetObjectFieldChecked(TargetSnapshot, TEXT("variables"), TargetVariables))
		{
			TArray<FString> CurrentVariableNames;
			TArray<FString> TargetVariableNames;
			CurrentVariables->Values.GetKeys(CurrentVariableNames);
			TargetVariables->Values.GetKeys(TargetVariableNames);
			CurrentVariableNames.Sort();
			TargetVariableNames.Sort();

			TSet<FString> CurrentVariableSet(CurrentVariableNames);
			TSet<FString> TargetVariableSet(TargetVariableNames);

			for (const FString& VariableName : CurrentVariableNames)
			{
				if (!TargetVariableSet.Contains(VariableName))
				{
					FUnrealAssistantPatchOperation Operation;
					Operation.Op = TEXT("remove");
					Operation.Path = FString::Printf(TEXT("/variables/%s"), *VariableName);
					OutOperations.Add(MoveTemp(Operation));
				}
			}

			for (const FString& VariableName : TargetVariableNames)
			{
				TSharedPtr<FJsonObject> TargetVariableObject;
				if (!TryGetObjectFieldChecked(TargetVariables, VariableName, TargetVariableObject))
				{
					continue;
				}

				if (!CurrentVariableSet.Contains(VariableName))
				{
					FUnrealAssistantPatchOperation Operation;
					Operation.Op = TEXT("replace");
					Operation.Path = FString::Printf(TEXT("/variables/%s"), *VariableName);
					Operation.Value = MakeShared<FJsonValueObject>(CloneJsonObject(TargetVariableObject));
					OutOperations.Add(MoveTemp(Operation));
					continue;
				}

				TSharedPtr<FJsonObject> CurrentVariableObject;
				if (!TryGetObjectFieldChecked(CurrentVariables, VariableName, CurrentVariableObject))
				{
					continue;
				}

				FString CurrentTypeName;
				FString TargetTypeName;
				const bool bHasCurrentType = CurrentVariableObject->TryGetStringField(TEXT("type"), CurrentTypeName);
				const bool bHasTargetType = TargetVariableObject->TryGetStringField(TEXT("type"), TargetTypeName);
				if (bHasCurrentType && bHasTargetType && !CurrentTypeName.Equals(TargetTypeName, ESearchCase::CaseSensitive))
				{
					FUnrealAssistantPatchOperation RemoveOperation;
					RemoveOperation.Op = TEXT("remove");
					RemoveOperation.Path = FString::Printf(TEXT("/variables/%s"), *VariableName);
					OutOperations.Add(MoveTemp(RemoveOperation));

					FUnrealAssistantPatchOperation ReplaceOperation;
					ReplaceOperation.Op = TEXT("replace");
					ReplaceOperation.Path = FString::Printf(TEXT("/variables/%s"), *VariableName);
					ReplaceOperation.Value = MakeShared<FJsonValueObject>(CloneJsonObject(TargetVariableObject));
					OutOperations.Add(MoveTemp(ReplaceOperation));
					continue;
				}

				const TSharedPtr<FJsonValue>* TargetDefault = TargetVariableObject->Values.Find(TEXT("default_value"));
				if (TargetDefault == nullptr)
				{
					continue;
				}

				TSharedPtr<FJsonValue> CurrentDefault = MakeShared<FJsonValueNull>();
				if (CurrentVariableObject.IsValid())
				{
					if (const TSharedPtr<FJsonValue>* CurrentDefaultPtr = CurrentVariableObject->Values.Find(TEXT("default_value")))
					{
						CurrentDefault = *CurrentDefaultPtr;
					}
				}

				AddReplaceIfChanged(FString::Printf(TEXT("/variables/%s/default_value"), *VariableName), CurrentDefault, *TargetDefault);
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* TargetComponents = nullptr;
		if (TargetSnapshot->TryGetArrayField(TEXT("components"), TargetComponents) && TargetComponents != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& TargetComponentValue : *TargetComponents)
			{
				if (!TargetComponentValue.IsValid() || TargetComponentValue->Type != EJson::Object)
				{
					continue;
				}

				const TSharedPtr<FJsonObject> TargetComponentObject = TargetComponentValue->AsObject();
				FString ComponentId;
				if (!TargetComponentObject.IsValid() || !TargetComponentObject->TryGetStringField(TEXT("id"), ComponentId) || ComponentId.IsEmpty())
				{
					continue;
				}

				TSharedPtr<FJsonObject> TargetPropertiesObject;
				if (!TryGetObjectFieldChecked(TargetComponentObject, TEXT("properties"), TargetPropertiesObject))
				{
					continue;
				}

				TSharedPtr<FJsonObject> CurrentComponentObject;
				TSharedPtr<FJsonObject> CurrentPropertiesObject;
				if (TryFindComponentSnapshotObject(CurrentSnapshot, ComponentId, CurrentComponentObject))
				{
					TryGetObjectFieldChecked(CurrentComponentObject, TEXT("properties"), CurrentPropertiesObject);
				}

				for (const FString& FieldName : GetWritableComponentFieldNames())
				{
					const TSharedPtr<FJsonValue>* TargetValue = TargetPropertiesObject->Values.Find(FieldName);
					if (TargetValue == nullptr)
					{
						continue;
					}

					TSharedPtr<FJsonValue> CurrentValue = MakeShared<FJsonValueNull>();
					if (CurrentPropertiesObject.IsValid())
					{
						if (const TSharedPtr<FJsonValue>* CurrentValuePtr = CurrentPropertiesObject->Values.Find(FieldName))
						{
							CurrentValue = *CurrentValuePtr;
						}
					}

					AddReplaceIfChanged(FString::Printf(TEXT("/components/%s/properties/%s"), *ComponentId, *FieldName), CurrentValue, *TargetValue);
				}
			}
		}

		return true;
	}
}

bool FUnrealAssistantBlueprintWriter::ExportBridgeSnapshot(
	const FAssetData& AssetData,
	UBlueprint* Blueprint,
	TSharedPtr<FJsonObject>& OutSnapshot,
	FUnrealAssistantCommandError& OutError)
{
	return TryExportSnapshotJsonObject(AssetData, Blueprint, OutSnapshot, OutError);
}

bool FUnrealAssistantBlueprintWriter::ExecutePatch(
	const FAssetData& AssetData,
	UBlueprint* Blueprint,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantBlueprintPatchResult& OutResult)
{
	bool bHasGraphOperations = false;
	bool bHasVariableStructureOperations = false;
	bool bHasNonGraphOperations = false;
	for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
	{
		if (IsGraphPatchPath(Operation.Path))
		{
			bHasGraphOperations = true;
		}
		else if (IsVariableStructurePatchPath(Operation.Path))
		{
			bHasVariableStructureOperations = true;
		}
		else
		{
			bHasNonGraphOperations = true;
		}
	}

	if (bHasGraphOperations && (bHasNonGraphOperations || bHasVariableStructureOperations))
	{
		OutResult = {};
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("Blueprint graph patches cannot be mixed with Blueprint property or Blueprint variable-structure patches in the same request yet."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			TEXT("Send graph routes under /graphs/... in a separate apply_patch request.")
		});
		return false;
	}

	if (bHasVariableStructureOperations && bHasNonGraphOperations)
	{
		OutResult = {};
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("Blueprint variable-structure patches and Blueprint property patches cannot be mixed in the same request yet."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			TEXT("Send /variables/<variable> declaration edits in a separate apply_patch request from Layer 1 property edits.")
		});
		return false;
	}

	if (bHasGraphOperations)
	{
		return FUnrealAssistantBlueprintGraphWriter::ExecutePatch(
			AssetData,
			Blueprint,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (bHasVariableStructureOperations)
	{
		return ExecuteVariableStructurePatchInternal(AssetData, Blueprint, PatchOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, Blueprint, PatchOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
}

bool FUnrealAssistantBlueprintWriter::RestoreSnapshot(
	const FAssetData& AssetData,
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& TargetSnapshot,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantBlueprintPatchResult& OutResult)
{
	FUnrealAssistantCommandError SnapshotError;
	TSharedPtr<FJsonObject> CurrentSnapshot;
	if (!TryExportSnapshotJsonObject(AssetData, Blueprint, CurrentSnapshot, SnapshotError))
	{
		OutResult = {};
		OutResult.Errors.Add(MoveTemp(SnapshotError));
		return false;
	}

	TArray<FUnrealAssistantPatchOperation> RestoreOperations;
	if (!BuildRestoreOperationsFromSnapshots(CurrentSnapshot, TargetSnapshot, RestoreOperations, SnapshotError))
	{
		OutResult = {};
		OutResult.Errors.Add(MoveTemp(SnapshotError));
		return false;
	}

	return ExecutePatchInternal(AssetData, Blueprint, RestoreOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
}
