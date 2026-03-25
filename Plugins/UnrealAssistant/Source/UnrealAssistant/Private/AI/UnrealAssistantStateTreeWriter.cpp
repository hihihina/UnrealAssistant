#include "AI/UnrealAssistantStateTreeWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "JsonObjectConverter.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "StateTree.h"
#include "StateTreeConditionBase.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeConsiderationBase.h"
#include "StateTreeEditingSubsystem.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeEvaluatorBase.h"
#include "StateTreeState.h"
#include "StateTreeTaskBase.h"
#include "StateTreeTypes.h"
#include "StructUtils/PropertyBag.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* StateTreePatchHint = TEXT("Use export_asset_json first and patch existing /parameters, /evaluators, /global_tasks, or /states routes. Exact /evaluators, /global_tasks, /bindings, and /states structure replacements are layer 2.");
	constexpr const TCHAR* StateTreeStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /evaluators, /global_tasks, /bindings, or /states blocks. Do not mix these exact layer-2 structure routes with layer-1 property routes in one request.");

	enum class EStateTreeResolvedTargetKind : uint8
	{
		RootParameter,
		StateParameter,
		StateProperty,
		TransitionProperty,
		EditorNodeProperty,
		EvaluatorStructure,
		GlobalTaskStructure,
		BindingStructure,
		StateStructure
	};

	enum class EStateTreeNodeCollectionKind : uint8
	{
		None,
		Evaluators,
		GlobalTasks,
		EnterConditions,
		Tasks,
		Considerations,
		SingleTask,
		TransitionConditions
	};

	struct FStateTreeDirectFieldSpec
	{
		const TCHAR* RouteFieldName;
		const TCHAR* PropertyName;
	};

	struct FResolvedStateTreeBinding
	{
		EStateTreeResolvedTargetKind TargetKind = EStateTreeResolvedTargetKind::RootParameter;
		EStateTreeNodeCollectionKind CollectionKind = EStateTreeNodeCollectionKind::None;
		FString RoutePath;
		FString PropertyName;
		FString SnapshotFieldName;
		FProperty* Property = nullptr;
		TArray<int32> StatePath;
		int32 EntryIndex = INDEX_NONE;
		int32 SecondaryIndex = INDEX_NONE;
		bool bTargetsNodeStruct = false;
		bool bInstanceUsesObject = false;
	};

	struct FUnrealAssistantStateTreePatchStep
	{
		FResolvedStateTreeBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	enum class EStateTreeEditorNodeSchemaKind : uint8
	{
		EvaluatorOnly,
		TaskOnly,
		ConditionOnly,
		ConsiderationOnly
	};

	const FStateTreeDirectFieldSpec StateFieldSpecs[] =
	{
		{ TEXT("description"), TEXT("Description") },
		{ TEXT("selection_behavior"), TEXT("SelectionBehavior") },
		{ TEXT("tasks_completion"), TEXT("TasksCompletion") },
		{ TEXT("enabled"), TEXT("bEnabled") },
		{ TEXT("weight"), TEXT("Weight") },
		{ TEXT("has_custom_tick_rate"), TEXT("bHasCustomTickRate") },
		{ TEXT("custom_tick_rate"), TEXT("CustomTickRate") },
		{ TEXT("check_prerequisites_when_activating_child_directly"), TEXT("bCheckPrerequisitesWhenActivatingChildDirectly") },
		{ TEXT("has_required_event_to_enter"), TEXT("bHasRequiredEventToEnter") }
	};

	const FStateTreeDirectFieldSpec TransitionFieldSpecs[] =
	{
		{ TEXT("trigger"), TEXT("Trigger") },
		{ TEXT("priority"), TEXT("Priority") },
		{ TEXT("transition_enabled"), TEXT("bTransitionEnabled") },
		{ TEXT("delay_enabled"), TEXT("bDelayTransition") },
		{ TEXT("delay_duration"), TEXT("DelayDuration") },
		{ TEXT("delay_random_variance"), TEXT("DelayRandomVariance") }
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

	bool IsStateTreeStructurePatchPath(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		return NormalizedPath.Equals(TEXT("/evaluators"), ESearchCase::CaseSensitive)
			|| NormalizedPath.Equals(TEXT("/global_tasks"), ESearchCase::CaseSensitive)
			|| NormalizedPath.Equals(TEXT("/bindings"), ESearchCase::CaseSensitive)
			|| NormalizedPath.Equals(TEXT("/states"), ESearchCase::CaseSensitive);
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
		const FString& Hint = StateTreePatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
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
			OutPath = Value->AsString().TrimStartAndEnd();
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

		if (Object->TryGetStringField(TEXT("asset_path"), OutPath) && !OutPath.IsEmpty())
		{
			return true;
		}

		if (Object->TryGetStringField(TEXT("object_path"), OutPath) && !OutPath.IsEmpty())
		{
			return true;
		}

		if (Object->TryGetStringField(TEXT("reference"), OutPath) && !OutPath.IsEmpty())
		{
			return true;
		}

		OutReason = TEXT("Object reference values must include asset_path, object_path, or reference.");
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
			OutReason = FString::Printf(TEXT("Referenced object '%s' could not be loaded."), *ReferencePath);
			return false;
		}

		if (ExpectedClass != nullptr && !OutObject->IsA(ExpectedClass))
		{
			OutReason = FString::Printf(TEXT("Referenced object '%s' is not compatible with expected class '%s'."), *ReferencePath, *ExpectedClass->GetPathName());
			return false;
		}

		return true;
	}

	bool TryLoadReferencedClass(
		const FString& ReferencePath,
		const UClass* MetaClass,
		UClass*& OutClass,
		FString& OutReason)
	{
		OutClass = nullptr;
		if (ReferencePath.IsEmpty())
		{
			return true;
		}

		UObject* LoadedObject = nullptr;
		if (!TryLoadReferencedObject(ReferencePath, UClass::StaticClass(), LoadedObject, OutReason))
		{
			return false;
		}

		OutClass = Cast<UClass>(LoadedObject);
		if (OutClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced class '%s' could not be resolved as UClass."), *ReferencePath);
			return false;
		}

		if (MetaClass != nullptr && !OutClass->IsChildOf(MetaClass))
		{
			OutReason = FString::Printf(TEXT("Referenced class '%s' is not compatible with expected base class '%s'."), *ReferencePath, *MetaClass->GetPathName());
			return false;
		}

		return true;
	}

	bool TryResolveEnumValueByName(const UEnum* Enum, const FString& RequestedName, int64& OutValue, FString& OutCanonicalName)
	{
		OutValue = 0;
		OutCanonicalName.Reset();
		if (Enum == nullptr)
		{
			return false;
		}

		const auto TryValue = [&](const FString& Candidate) -> bool
		{
			if (Candidate.IsEmpty())
			{
				return false;
			}

			const int64 FoundValue = Enum->GetValueByNameString(Candidate, EGetByNameFlags::CaseSensitive);
			if (FoundValue == INDEX_NONE)
			{
				return false;
			}

			OutValue = FoundValue;
			OutCanonicalName = Enum->GetNameStringByValue(FoundValue);
			return true;
		};

		if (TryValue(RequestedName))
		{
			return true;
		}

		FString ShortName = RequestedName;
		const int32 ScopeSeparator = RequestedName.Find(TEXT("::"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (ScopeSeparator != INDEX_NONE)
		{
			ShortName = RequestedName.Mid(ScopeSeparator + 2);
			if (TryValue(ShortName))
			{
				return true;
			}
		}

		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const int64 CandidateValue = Enum->GetValueByIndex(Index);
			if (CandidateValue == INDEX_NONE)
			{
				continue;
			}

			const FString FullName = Enum->GetNameStringByIndex(Index);
			FString CandidateShortName = FullName;
			const int32 CandidateScopeSeparator = FullName.Find(TEXT("::"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			if (CandidateScopeSeparator != INDEX_NONE)
			{
				CandidateShortName = FullName.Mid(CandidateScopeSeparator + 2);
			}

			if (CandidateShortName.Equals(ShortName, ESearchCase::IgnoreCase))
			{
				OutValue = CandidateValue;
				OutCanonicalName = FullName;
				return true;
			}
		}

		return false;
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
		const UStruct* StructType,
		const FString& PropertyName,
		FProperty*& OutProperty,
		FString& OutReason)
	{
		OutProperty = nullptr;
		if (StructType == nullptr)
		{
			OutReason = TEXT("Target struct type is null.");
			return false;
		}

		OutProperty = const_cast<UStruct*>(StructType)->FindPropertyByName(FName(*PropertyName));
		if (OutProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("Property '%s' does not exist on '%s'."), *PropertyName, *StructType->GetPathName());
			return false;
		}

		if (!ShouldPatchProperty(OutProperty))
		{
			OutReason = FString::Printf(TEXT("Property '%s' on '%s' is not writable through Layer 1."), *PropertyName, *StructType->GetPathName());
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

		return TryResolveStructPropertyBinding(TargetObject->GetClass(), PropertyName, OutProperty, OutReason);
	}

	bool TryParseArrayIndexToken(
		const FString& Token,
		const FString& ContextName,
		int32& OutIndex,
		FString& OutReason)
	{
		OutIndex = INDEX_NONE;
		const FString Decoded = DecodeJsonPointerToken(Token).TrimStartAndEnd();
		if (Decoded.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("%s selector is empty."), *ContextName);
			return false;
		}

		if (!LexTryParseString(OutIndex, *Decoded) || OutIndex < 0)
		{
			OutReason = FString::Printf(TEXT("%s selector '%s' is not a valid non-negative array index. Use the indexes from export_asset_json."), *ContextName, *Decoded);
			return false;
		}

		return true;
	}

	bool TryGetEditorData(UStateTree* StateTree, UStateTreeEditorData*& OutEditorData, FString& OutReason)
	{
		OutEditorData = nullptr;
		if (StateTree == nullptr)
		{
			OutReason = TEXT("StateTree is null.");
			return false;
		}

#if WITH_EDITORONLY_DATA
		OutEditorData = Cast<UStateTreeEditorData>(StateTree->EditorData);
#endif
		if (OutEditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		return true;
	}

	bool TryGetRootParameterBag(
		UStateTree* StateTree,
		UStateTreeEditorData*& OutEditorData,
		FInstancedPropertyBag*& OutPropertyBag,
		FString& OutReason)
	{
		OutEditorData = nullptr;
		OutPropertyBag = nullptr;
		if (!TryGetEditorData(StateTree, OutEditorData, OutReason))
		{
			return false;
		}

		OutPropertyBag = const_cast<FInstancedPropertyBag*>(&OutEditorData->GetRootParametersPropertyBag());
		if (OutPropertyBag == nullptr || !OutPropertyBag->IsValid() || OutPropertyBag->GetPropertyBagStruct() == nullptr)
		{
			OutReason = TEXT("StateTree root parameter bag is unavailable.");
			return false;
		}

		return true;
	}

	const FStateTreeDirectFieldSpec* FindStateFieldSpec(const FString& FieldToken)
	{
		for (const FStateTreeDirectFieldSpec& Spec : StateFieldSpecs)
		{
			if (FieldToken.Equals(Spec.RouteFieldName, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	const FStateTreeDirectFieldSpec* FindTransitionFieldSpec(const FString& FieldToken)
	{
		for (const FStateTreeDirectFieldSpec& Spec : TransitionFieldSpecs)
		{
			if (FieldToken.Equals(Spec.RouteFieldName, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	bool TryGetObjectField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Object.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonObject>* FieldObject = nullptr;
		if (!Object->TryGetObjectField(FieldName, FieldObject) || FieldObject == nullptr || !FieldObject->IsValid())
		{
			return false;
		}

		OutObject = *FieldObject;
		return true;
	}

	TSharedPtr<FJsonObject> GetCollectionEntryObject(const TSharedPtr<FJsonObject>& Object, const FString& ArrayFieldName, int32 EntryIndex)
	{
		if (!Object.IsValid() || EntryIndex < 0)
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!Object->TryGetArrayField(ArrayFieldName, Entries) || Entries == nullptr || !Entries->IsValidIndex(EntryIndex))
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

	TSharedPtr<FJsonObject> GetStateEntryObject(const TSharedPtr<FJsonObject>& Snapshot, const TArray<int32>& StatePath)
	{
		if (!Snapshot.IsValid() || StatePath.IsEmpty())
		{
			return nullptr;
		}

		TSharedPtr<FJsonObject> StateObject = GetCollectionEntryObject(Snapshot, TEXT("states"), StatePath[0]);
		for (int32 PathIndex = 1; StateObject.IsValid() && PathIndex < StatePath.Num(); ++PathIndex)
		{
			StateObject = GetCollectionEntryObject(StateObject, TEXT("children"), StatePath[PathIndex]);
		}

		return StateObject;
	}

	TSharedPtr<FJsonValue> CloneFieldValue(const TSharedPtr<FJsonObject>& Object, const FString& FieldName)
	{
		if (!Object.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
		return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetParameterValueFromObject(const TSharedPtr<FJsonObject>& ParameterObject, const FString& PropertyName)
	{
		const TSharedPtr<FJsonObject> EntryObject = FindPropertyEntry(ParameterObject, PropertyName);
		if (!EntryObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		return CloneFieldValue(EntryObject, TEXT("value"));
	}

	TSharedPtr<FJsonValue> GetEditorNodeValueFromObject(const TSharedPtr<FJsonObject>& NodeObject, const FString& PropertyName)
	{
		if (!NodeObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* DirectValue = NodeObject->Values.Find(PropertyName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*DirectValue);
		}

		const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(NodeObject, PropertyName);
		return PropertyEntry.IsValid()
			? CloneFieldValue(PropertyEntry, TEXT("value"))
			: MakeShared<FJsonValueNull>();
	}

	bool TrySetEditorNodeValueInObject(
		const TSharedPtr<FJsonObject>& NodeObject,
		const FString& PropertyName,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		if (!NodeObject.IsValid())
		{
			OutReason = TEXT("StateTree preview snapshot is missing the target node/instance block.");
			return false;
		}

		if (NodeObject->HasField(PropertyName))
		{
			NodeObject->SetField(PropertyName, UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		const TSharedPtr<FJsonObject> PropertyEntry = FindPropertyEntry(NodeObject, PropertyName);
		if (PropertyEntry.IsValid())
		{
			PropertyEntry->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		OutReason = FString::Printf(TEXT("StateTree preview snapshot is missing property '%s'."), *PropertyName);
		return false;
	}

	TSharedPtr<FJsonObject> GetEditorNodeSnapshotObject(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedStateTreeBinding& Binding)
	{
		switch (Binding.CollectionKind)
		{
		case EStateTreeNodeCollectionKind::Evaluators:
			return GetCollectionEntryObject(Snapshot, TEXT("evaluators"), Binding.EntryIndex);

		case EStateTreeNodeCollectionKind::GlobalTasks:
			return GetCollectionEntryObject(Snapshot, TEXT("global_tasks"), Binding.EntryIndex);

		case EStateTreeNodeCollectionKind::EnterConditions:
		case EStateTreeNodeCollectionKind::Tasks:
		case EStateTreeNodeCollectionKind::Considerations:
		case EStateTreeNodeCollectionKind::SingleTask:
		case EStateTreeNodeCollectionKind::TransitionConditions:
			break;

		default:
			return nullptr;
		}

		const TSharedPtr<FJsonObject> StateObject = GetStateEntryObject(Snapshot, Binding.StatePath);
		if (!StateObject.IsValid())
		{
			return nullptr;
		}

		switch (Binding.CollectionKind)
		{
		case EStateTreeNodeCollectionKind::EnterConditions:
			return GetCollectionEntryObject(StateObject, TEXT("enter_conditions"), Binding.EntryIndex);

		case EStateTreeNodeCollectionKind::Tasks:
			return GetCollectionEntryObject(StateObject, TEXT("tasks"), Binding.EntryIndex);

		case EStateTreeNodeCollectionKind::Considerations:
			return GetCollectionEntryObject(StateObject, TEXT("considerations"), Binding.EntryIndex);

		case EStateTreeNodeCollectionKind::SingleTask:
		{
			TSharedPtr<FJsonObject> SingleTaskObject;
			return TryGetObjectField(StateObject, TEXT("single_task"), SingleTaskObject) ? SingleTaskObject : nullptr;
		}

		case EStateTreeNodeCollectionKind::TransitionConditions:
		{
			const TSharedPtr<FJsonObject> TransitionObject = GetCollectionEntryObject(StateObject, TEXT("transitions"), Binding.EntryIndex);
			return GetCollectionEntryObject(TransitionObject, TEXT("conditions"), Binding.SecondaryIndex);
		}

		default:
			return nullptr;
		}
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedStateTreeBinding& Binding)
	{
		switch (Binding.TargetKind)
		{
		case EStateTreeResolvedTargetKind::EvaluatorStructure:
		{
			if (const TArray<TSharedPtr<FJsonValue>>* ArrayField = nullptr; Snapshot->TryGetArrayField(TEXT("evaluators"), ArrayField) && ArrayField != nullptr)
			{
				return MakeShared<FJsonValueArray>(*ArrayField);
			}
			return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>());
		}

		case EStateTreeResolvedTargetKind::GlobalTaskStructure:
		{
			if (const TArray<TSharedPtr<FJsonValue>>* ArrayField = nullptr; Snapshot->TryGetArrayField(TEXT("global_tasks"), ArrayField) && ArrayField != nullptr)
			{
				return MakeShared<FJsonValueArray>(*ArrayField);
			}
			return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>());
		}

		case EStateTreeResolvedTargetKind::BindingStructure:
		{
			if (const TArray<TSharedPtr<FJsonValue>>* ArrayField = nullptr; Snapshot->TryGetArrayField(TEXT("bindings"), ArrayField) && ArrayField != nullptr)
			{
				return MakeShared<FJsonValueArray>(*ArrayField);
			}
			return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>());
		}

		case EStateTreeResolvedTargetKind::StateStructure:
		{
			if (const TArray<TSharedPtr<FJsonValue>>* ArrayField = nullptr; Snapshot->TryGetArrayField(TEXT("states"), ArrayField) && ArrayField != nullptr)
			{
				return MakeShared<FJsonValueArray>(*ArrayField);
			}
			return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>());
		}

		case EStateTreeResolvedTargetKind::RootParameter:
		{
			TSharedPtr<FJsonObject> ParametersObject;
			return TryGetObjectField(Snapshot, TEXT("parameters"), ParametersObject)
				? GetParameterValueFromObject(ParametersObject, Binding.PropertyName)
				: MakeShared<FJsonValueNull>();
		}

		case EStateTreeResolvedTargetKind::StateParameter:
		{
			const TSharedPtr<FJsonObject> StateObject = GetStateEntryObject(Snapshot, Binding.StatePath);
			TSharedPtr<FJsonObject> ParametersObject;
			TSharedPtr<FJsonObject> BagObject;
			if (!TryGetObjectField(StateObject, TEXT("parameters"), ParametersObject) ||
				!TryGetObjectField(ParametersObject, TEXT("bag"), BagObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			return GetParameterValueFromObject(BagObject, Binding.PropertyName);
		}

		case EStateTreeResolvedTargetKind::StateProperty:
		{
			const TSharedPtr<FJsonObject> StateObject = GetStateEntryObject(Snapshot, Binding.StatePath);
			return CloneFieldValue(StateObject, Binding.SnapshotFieldName);
		}

		case EStateTreeResolvedTargetKind::TransitionProperty:
		{
			const TSharedPtr<FJsonObject> StateObject = GetStateEntryObject(Snapshot, Binding.StatePath);
			const TSharedPtr<FJsonObject> TransitionObject = GetCollectionEntryObject(StateObject, TEXT("transitions"), Binding.EntryIndex);
			return CloneFieldValue(TransitionObject, Binding.SnapshotFieldName);
		}

		case EStateTreeResolvedTargetKind::EditorNodeProperty:
		{
			const TSharedPtr<FJsonObject> EditorNodeObject = GetEditorNodeSnapshotObject(Snapshot, Binding);
			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetObjectField(EditorNodeObject, Binding.bTargetsNodeStruct ? TEXT("node") : TEXT("instance"), TargetObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			return GetEditorNodeValueFromObject(TargetObject, Binding.PropertyName);
		}

		default:
			return MakeShared<FJsonValueNull>();
		}
	}

	bool TryResolvePropertyBagBinding(
		FInstancedPropertyBag* PropertyBag,
		const FString& PropertyName,
		FProperty*& OutProperty,
		FString& OutReason)
	{
		OutProperty = nullptr;
		if (PropertyBag == nullptr || PropertyBag->GetPropertyBagStruct() == nullptr)
		{
			OutReason = TEXT("StateTree parameter bag is unavailable.");
			return false;
		}

		const FPropertyBagPropertyDesc* PropertyDesc = PropertyBag->FindPropertyDescByName(FName(*PropertyName));
		if (PropertyDesc == nullptr)
		{
			OutReason = FString::Printf(TEXT("StateTree parameter '%s' does not exist."), *PropertyName);
			return false;
		}

		if (PropertyDesc->CachedProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("StateTree parameter '%s' does not have a reflected cached property."), *PropertyName);
			return false;
		}

		OutProperty = const_cast<FProperty*>(PropertyDesc->CachedProperty);
		return true;
	}

	bool TryResolveEditorNodeBinding(
		FStateTreeEditorNode& EditorNode,
		const bool bTargetsNodeStruct,
		const FString& PropertyName,
		FProperty*& OutProperty,
		bool& bOutInstanceUsesObject,
		FString& OutReason)
	{
		OutProperty = nullptr;
		bOutInstanceUsesObject = false;

		if (bTargetsNodeStruct)
		{
			if (!EditorNode.Node.IsValid() || EditorNode.Node.GetScriptStruct() == nullptr || EditorNode.Node.GetMemory() == nullptr)
			{
				OutReason = TEXT("The requested StateTree node struct is unavailable.");
				return false;
			}

			return TryResolveStructPropertyBinding(EditorNode.Node.GetScriptStruct(), PropertyName, OutProperty, OutReason);
		}

		if (EditorNode.InstanceObject != nullptr)
		{
			bOutInstanceUsesObject = true;
			return TryResolveObjectPropertyBinding(EditorNode.InstanceObject, PropertyName, OutProperty, OutReason);
		}

		if (!EditorNode.Instance.IsValid() || EditorNode.Instance.GetScriptStruct() == nullptr || EditorNode.Instance.GetMemory() == nullptr)
		{
			OutReason = TEXT("The requested StateTree instance struct is unavailable.");
			return false;
		}

		return TryResolveStructPropertyBinding(EditorNode.Instance.GetScriptStruct(), PropertyName, OutProperty, OutReason);
	}

	bool TryResolveStateByPath(
		UStateTreeEditorData* EditorData,
		const TArray<int32>& StatePath,
		UStateTreeState*& OutState,
		FString& OutReason)
	{
		OutState = nullptr;
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		if (StatePath.IsEmpty())
		{
			OutReason = TEXT("StateTree state path is empty.");
			return false;
		}

		if (!EditorData->SubTrees.IsValidIndex(StatePath[0]) || EditorData->SubTrees[StatePath[0]] == nullptr)
		{
			OutReason = FString::Printf(TEXT("StateTree root state index %d is invalid."), StatePath[0]);
			return false;
		}

		OutState = EditorData->SubTrees[StatePath[0]];
		for (int32 PathIndex = 1; PathIndex < StatePath.Num(); ++PathIndex)
		{
			if (!OutState->Children.IsValidIndex(StatePath[PathIndex]) || OutState->Children[StatePath[PathIndex]] == nullptr)
			{
				OutReason = FString::Printf(TEXT("StateTree child state index %d is invalid at depth %d."), StatePath[PathIndex], PathIndex);
				OutState = nullptr;
				return false;
			}

			OutState = OutState->Children[StatePath[PathIndex]];
		}

		return true;
	}

	bool TryResolveStatePathTokens(
		UStateTreeEditorData* EditorData,
		const TArray<FString>& Tokens,
		int32 StartIndex,
		TArray<int32>& OutStatePath,
		int32& OutNextTokenIndex,
		UStateTreeState*& OutState,
		FString& OutReason)
	{
		OutStatePath.Reset();
		OutNextTokenIndex = StartIndex;
		OutState = nullptr;

		int32 RootIndex = INDEX_NONE;
		if (!TryParseArrayIndexToken(Tokens.IsValidIndex(StartIndex) ? Tokens[StartIndex] : FString(), TEXT("StateTree root state"), RootIndex, OutReason))
		{
			return false;
		}

		OutStatePath.Add(RootIndex);
		if (!TryResolveStateByPath(EditorData, OutStatePath, OutState, OutReason))
		{
			return false;
		}

		OutNextTokenIndex = StartIndex + 1;
		while (Tokens.IsValidIndex(OutNextTokenIndex) && Tokens[OutNextTokenIndex].Equals(TEXT("children"), ESearchCase::CaseSensitive))
		{
			if (!Tokens.IsValidIndex(OutNextTokenIndex + 1))
			{
				OutReason = TEXT("StateTree child routes must include a child index after /children.");
				return false;
			}

			int32 ChildIndex = INDEX_NONE;
			if (!TryParseArrayIndexToken(Tokens[OutNextTokenIndex + 1], TEXT("StateTree child state"), ChildIndex, OutReason))
			{
				return false;
			}

			OutStatePath.Add(ChildIndex);
			if (!TryResolveStateByPath(EditorData, OutStatePath, OutState, OutReason))
			{
				return false;
			}

			OutNextTokenIndex += 2;
		}

		return true;
	}

	bool TryResolveLiveEditorNode(
		UStateTreeEditorData* EditorData,
		const FResolvedStateTreeBinding& Binding,
		UStateTreeState*& OutState,
		FStateTreeEditorNode*& OutEditorNode,
		FString& OutReason)
	{
		OutState = nullptr;
		OutEditorNode = nullptr;
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		auto ResolveFromArray = [&OutEditorNode, &OutReason](TArray<FStateTreeEditorNode>& Array, int32 EntryIndex, const FString& ArrayName) -> bool
		{
			if (!Array.IsValidIndex(EntryIndex))
			{
				OutReason = FString::Printf(TEXT("StateTree %s index %d is invalid."), *ArrayName, EntryIndex);
				return false;
			}

			OutEditorNode = &Array[EntryIndex];
			return true;
		};

		switch (Binding.CollectionKind)
		{
		case EStateTreeNodeCollectionKind::Evaluators:
			return ResolveFromArray(EditorData->Evaluators, Binding.EntryIndex, TEXT("evaluator"));

		case EStateTreeNodeCollectionKind::GlobalTasks:
			return ResolveFromArray(EditorData->GlobalTasks, Binding.EntryIndex, TEXT("global task"));

		default:
			break;
		}

		if (!TryResolveStateByPath(EditorData, Binding.StatePath, OutState, OutReason))
		{
			return false;
		}

		switch (Binding.CollectionKind)
		{
		case EStateTreeNodeCollectionKind::EnterConditions:
			return ResolveFromArray(OutState->EnterConditions, Binding.EntryIndex, TEXT("enter condition"));

		case EStateTreeNodeCollectionKind::Tasks:
			return ResolveFromArray(OutState->Tasks, Binding.EntryIndex, TEXT("task"));

		case EStateTreeNodeCollectionKind::Considerations:
			return ResolveFromArray(OutState->Considerations, Binding.EntryIndex, TEXT("consideration"));

		case EStateTreeNodeCollectionKind::SingleTask:
			if (!OutState->SingleTask.Node.IsValid())
			{
				OutReason = TEXT("The target state does not currently have a single_task node.");
				return false;
			}
			OutEditorNode = &OutState->SingleTask;
			return true;

		case EStateTreeNodeCollectionKind::TransitionConditions:
			if (!OutState->Transitions.IsValidIndex(Binding.EntryIndex))
			{
				OutReason = FString::Printf(TEXT("StateTree transition index %d is invalid."), Binding.EntryIndex);
				return false;
			}
			if (!OutState->Transitions[Binding.EntryIndex].Conditions.IsValidIndex(Binding.SecondaryIndex))
			{
				OutReason = FString::Printf(TEXT("StateTree transition condition index %d is invalid."), Binding.SecondaryIndex);
				return false;
			}
			OutEditorNode = &OutState->Transitions[Binding.EntryIndex].Conditions[Binding.SecondaryIndex];
			return true;

		default:
			OutReason = TEXT("Unsupported StateTree node collection.");
			return false;
		}
	}

	bool TryParseRootParameterPath(
		UStateTree* StateTree,
		const FString& NormalizedPath,
		const TArray<FString>& Tokens,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (Tokens.Num() != 4 ||
			!Tokens[0].Equals(TEXT("parameters"), ESearchCase::CaseSensitive) ||
			!Tokens[1].Equals(TEXT("properties"), ESearchCase::CaseSensitive) ||
			!Tokens[3].Equals(TEXT("value"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("StateTree root parameter routes must be shaped like /parameters/properties/<ParameterName>/value.");
			return false;
		}

		const FString PropertyName = DecodeJsonPointerToken(Tokens[2]);
		if (PropertyName.IsEmpty())
		{
			OutReason = TEXT("StateTree root parameter routes must include a parameter name.");
			return false;
		}

		UStateTreeEditorData* EditorData = nullptr;
		FInstancedPropertyBag* RootParameterBag = nullptr;
		if (!TryGetRootParameterBag(StateTree, EditorData, RootParameterBag, OutReason))
		{
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolvePropertyBagBinding(RootParameterBag, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EStateTreeResolvedTargetKind::RootParameter;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveGlobalNodeRoute(
		UStateTreeEditorData* EditorData,
		const FString& NormalizedPath,
		const TArray<FString>& Tokens,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		const bool bRealShape =
			Tokens.Num() == 4 &&
			(!Tokens[0].Equals(TEXT("evaluators"), ESearchCase::CaseSensitive) &&
			 !Tokens[0].Equals(TEXT("global_tasks"), ESearchCase::CaseSensitive)) == false &&
			(!Tokens[2].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
			 !Tokens[2].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false;
		const bool bLegacyAlias =
			Tokens.Num() == 5 &&
			(!Tokens[0].Equals(TEXT("evaluators"), ESearchCase::CaseSensitive) &&
			 !Tokens[0].Equals(TEXT("global_tasks"), ESearchCase::CaseSensitive)) == false &&
			(!Tokens[2].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
			 !Tokens[2].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false &&
			Tokens[3].Equals(TEXT("properties"), ESearchCase::CaseSensitive);

		if (!bRealShape && !bLegacyAlias)
		{
			OutReason = TEXT("StateTree global node routes must be shaped like /evaluators/<index>/node/<field>, /evaluators/<index>/instance/<field>, /global_tasks/<index>/node/<field>, or /global_tasks/<index>/instance/<field>.");
			return false;
		}

		int32 EntryIndex = INDEX_NONE;
		if (!TryParseArrayIndexToken(Tokens[1], Tokens[0], EntryIndex, OutReason))
		{
			return false;
		}

		FStateTreeEditorNode* EditorNode = nullptr;
		if (Tokens[0].Equals(TEXT("evaluators"), ESearchCase::CaseSensitive))
		{
			if (!EditorData->Evaluators.IsValidIndex(EntryIndex))
			{
				OutReason = FString::Printf(TEXT("StateTree evaluator index %d is invalid."), EntryIndex);
				return false;
			}
			EditorNode = &EditorData->Evaluators[EntryIndex];
			OutBinding.CollectionKind = EStateTreeNodeCollectionKind::Evaluators;
		}
		else
		{
			if (!EditorData->GlobalTasks.IsValidIndex(EntryIndex))
			{
				OutReason = FString::Printf(TEXT("StateTree global task index %d is invalid."), EntryIndex);
				return false;
			}
			EditorNode = &EditorData->GlobalTasks[EntryIndex];
			OutBinding.CollectionKind = EStateTreeNodeCollectionKind::GlobalTasks;
		}

		const FString PropertyName = DecodeJsonPointerToken(Tokens[bRealShape ? 3 : 4]);
		if (PropertyName.IsEmpty())
		{
			OutReason = TEXT("StateTree node property routes must include a property name.");
			return false;
		}

		FProperty* Property = nullptr;
		bool bInstanceUsesObject = false;
		if (!TryResolveEditorNodeBinding(*EditorNode, Tokens[2].Equals(TEXT("node"), ESearchCase::CaseSensitive), PropertyName, Property, bInstanceUsesObject, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EStateTreeResolvedTargetKind::EditorNodeProperty;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = Property;
		OutBinding.EntryIndex = EntryIndex;
		OutBinding.bTargetsNodeStruct = Tokens[2].Equals(TEXT("node"), ESearchCase::CaseSensitive);
		OutBinding.bInstanceUsesObject = bInstanceUsesObject;
		return true;
	}

	bool TryResolveStateParameterRoute(
		UStateTreeState* State,
		const FString& NormalizedPath,
		const TArray<FString>& Tokens,
		int32 Cursor,
		const TArray<int32>& StatePath,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const bool bRealShape = Tokens.Num() == Cursor + 5 &&
			Tokens[Cursor].Equals(TEXT("parameters"), ESearchCase::CaseSensitive) &&
			Tokens[Cursor + 1].Equals(TEXT("bag"), ESearchCase::CaseSensitive) &&
			Tokens[Cursor + 2].Equals(TEXT("properties"), ESearchCase::CaseSensitive) &&
			Tokens[Cursor + 4].Equals(TEXT("value"), ESearchCase::CaseSensitive);
		const bool bLegacyAlias = Tokens.Num() == Cursor + 4 &&
			Tokens[Cursor].Equals(TEXT("parameters"), ESearchCase::CaseSensitive) &&
			Tokens[Cursor + 1].Equals(TEXT("properties"), ESearchCase::CaseSensitive) &&
			Tokens[Cursor + 3].Equals(TEXT("value"), ESearchCase::CaseSensitive);

		if (!bRealShape && !bLegacyAlias)
		{
			OutReason = TEXT("StateTree state parameter routes must be shaped like /states/<state>/parameters/bag/properties/<ParameterName>/value.");
			return false;
		}

		const FString PropertyName = DecodeJsonPointerToken(Tokens[Cursor + (bRealShape ? 3 : 2)]);
		if (PropertyName.IsEmpty())
		{
			OutReason = TEXT("StateTree state parameter routes must include a parameter name.");
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolvePropertyBagBinding(&State->Parameters.Parameters, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EStateTreeResolvedTargetKind::StateParameter;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = Property;
		OutBinding.StatePath = StatePath;
		return true;
	}

	bool TryResolveStateNodeCollectionRoute(
		UStateTreeState* State,
		const FString& NormalizedPath,
		const TArray<FString>& Tokens,
		int32 Cursor,
		const TArray<int32>& StatePath,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (State == nullptr)
		{
			OutReason = TEXT("Target StateTree state is null.");
			return false;
		}

		const FString CollectionToken = Tokens[Cursor];
		TArray<FStateTreeEditorNode>* NodeArray = nullptr;
		EStateTreeNodeCollectionKind CollectionKind = EStateTreeNodeCollectionKind::None;
		if (CollectionToken.Equals(TEXT("enter_conditions"), ESearchCase::CaseSensitive))
		{
			NodeArray = &State->EnterConditions;
			CollectionKind = EStateTreeNodeCollectionKind::EnterConditions;
		}
		else if (CollectionToken.Equals(TEXT("tasks"), ESearchCase::CaseSensitive))
		{
			NodeArray = &State->Tasks;
			CollectionKind = EStateTreeNodeCollectionKind::Tasks;
		}
		else if (CollectionToken.Equals(TEXT("considerations"), ESearchCase::CaseSensitive))
		{
			NodeArray = &State->Considerations;
			CollectionKind = EStateTreeNodeCollectionKind::Considerations;
		}
		else
		{
			OutReason = TEXT("StateTree state node routes currently support enter_conditions, tasks, and considerations.");
			return false;
		}

		const bool bRealShape =
			Tokens.Num() == Cursor + 4 &&
			(!Tokens[Cursor + 2].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
			 !Tokens[Cursor + 2].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false;
		const bool bLegacyAlias =
			Tokens.Num() == Cursor + 5 &&
			(!Tokens[Cursor + 2].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
			 !Tokens[Cursor + 2].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false &&
			Tokens[Cursor + 3].Equals(TEXT("properties"), ESearchCase::CaseSensitive);

		if (!bRealShape && !bLegacyAlias)
		{
			OutReason = TEXT("StateTree state node routes must be shaped like /states/<state>/<collection>/<index>/node/<field> or /states/<state>/<collection>/<index>/instance/<field>.");
			return false;
		}

		int32 EntryIndex = INDEX_NONE;
		if (!TryParseArrayIndexToken(Tokens[Cursor + 1], CollectionToken, EntryIndex, OutReason))
		{
			return false;
		}

		if (NodeArray == nullptr || !NodeArray->IsValidIndex(EntryIndex))
		{
			OutReason = FString::Printf(TEXT("StateTree %s index %d is invalid."), *CollectionToken, EntryIndex);
			return false;
		}

		const FString PropertyName = DecodeJsonPointerToken(Tokens[Cursor + (bRealShape ? 3 : 4)]);
		if (PropertyName.IsEmpty())
		{
			OutReason = TEXT("StateTree state node property routes must include a property name.");
			return false;
		}

		FProperty* Property = nullptr;
		bool bInstanceUsesObject = false;
		if (!TryResolveEditorNodeBinding((*NodeArray)[EntryIndex], Tokens[Cursor + 2].Equals(TEXT("node"), ESearchCase::CaseSensitive), PropertyName, Property, bInstanceUsesObject, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EStateTreeResolvedTargetKind::EditorNodeProperty;
		OutBinding.CollectionKind = CollectionKind;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = Property;
		OutBinding.StatePath = StatePath;
		OutBinding.EntryIndex = EntryIndex;
		OutBinding.bTargetsNodeStruct = Tokens[Cursor + 2].Equals(TEXT("node"), ESearchCase::CaseSensitive);
		OutBinding.bInstanceUsesObject = bInstanceUsesObject;
		return true;
	}

	bool TryResolveSingleTaskRoute(
		UStateTreeState* State,
		const FString& NormalizedPath,
		const TArray<FString>& Tokens,
		int32 Cursor,
		const TArray<int32>& StatePath,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (State == nullptr)
		{
			OutReason = TEXT("Target StateTree state is null.");
			return false;
		}

		const bool bRealShape =
			Tokens.Num() == Cursor + 3 &&
			Tokens[Cursor].Equals(TEXT("single_task"), ESearchCase::CaseSensitive) &&
			(!Tokens[Cursor + 1].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
			 !Tokens[Cursor + 1].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false;
		const bool bLegacyAlias =
			Tokens.Num() == Cursor + 4 &&
			Tokens[Cursor].Equals(TEXT("single_task"), ESearchCase::CaseSensitive) &&
			(!Tokens[Cursor + 1].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
			 !Tokens[Cursor + 1].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false &&
			Tokens[Cursor + 2].Equals(TEXT("properties"), ESearchCase::CaseSensitive);

		if (!bRealShape && !bLegacyAlias)
		{
			OutReason = TEXT("StateTree single_task routes must be shaped like /states/<state>/single_task/node/<field> or /states/<state>/single_task/instance/<field>.");
			return false;
		}

		if (!State->SingleTask.Node.IsValid())
		{
			OutReason = TEXT("The target state does not currently have a single_task node.");
			return false;
		}

		const FString PropertyName = DecodeJsonPointerToken(Tokens[Cursor + (bRealShape ? 2 : 3)]);
		if (PropertyName.IsEmpty())
		{
			OutReason = TEXT("StateTree single_task property routes must include a property name.");
			return false;
		}

		FProperty* Property = nullptr;
		bool bInstanceUsesObject = false;
		if (!TryResolveEditorNodeBinding(State->SingleTask, Tokens[Cursor + 1].Equals(TEXT("node"), ESearchCase::CaseSensitive), PropertyName, Property, bInstanceUsesObject, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EStateTreeResolvedTargetKind::EditorNodeProperty;
		OutBinding.CollectionKind = EStateTreeNodeCollectionKind::SingleTask;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = Property;
		OutBinding.StatePath = StatePath;
		OutBinding.bTargetsNodeStruct = Tokens[Cursor + 1].Equals(TEXT("node"), ESearchCase::CaseSensitive);
		OutBinding.bInstanceUsesObject = bInstanceUsesObject;
		return true;
	}

	bool TryResolveTransitionRoute(
		UStateTreeState* State,
		const FString& NormalizedPath,
		const TArray<FString>& Tokens,
		int32 Cursor,
		const TArray<int32>& StatePath,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (State == nullptr)
		{
			OutReason = TEXT("Target StateTree state is null.");
			return false;
		}

		if (Tokens.Num() < Cursor + 3 || !Tokens[Cursor].Equals(TEXT("transitions"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("StateTree transition routes must begin with /states/<state>/transitions/<index>.");
			return false;
		}

		int32 TransitionIndex = INDEX_NONE;
		if (!TryParseArrayIndexToken(Tokens[Cursor + 1], TEXT("StateTree transition"), TransitionIndex, OutReason))
		{
			return false;
		}

		if (!State->Transitions.IsValidIndex(TransitionIndex))
		{
			OutReason = FString::Printf(TEXT("StateTree transition index %d is invalid."), TransitionIndex);
			return false;
		}

		if (Tokens.IsValidIndex(Cursor + 2) && Tokens[Cursor + 2].Equals(TEXT("conditions"), ESearchCase::CaseSensitive))
		{
			const bool bRealShape =
				Tokens.Num() == Cursor + 6 &&
				(!Tokens[Cursor + 4].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
				 !Tokens[Cursor + 4].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false;
			const bool bLegacyAlias =
				Tokens.Num() == Cursor + 7 &&
				(!Tokens[Cursor + 4].Equals(TEXT("node"), ESearchCase::CaseSensitive) &&
				 !Tokens[Cursor + 4].Equals(TEXT("instance"), ESearchCase::CaseSensitive)) == false &&
				Tokens[Cursor + 5].Equals(TEXT("properties"), ESearchCase::CaseSensitive);

			if (!bRealShape && !bLegacyAlias)
			{
				OutReason = TEXT("StateTree transition-condition routes must be shaped like /states/<state>/transitions/<index>/conditions/<condition>/node/<field> or /instance/<field>.");
				return false;
			}

			int32 ConditionIndex = INDEX_NONE;
			if (!TryParseArrayIndexToken(Tokens[Cursor + 3], TEXT("StateTree transition condition"), ConditionIndex, OutReason))
			{
				return false;
			}

			FStateTreeTransition& Transition = State->Transitions[TransitionIndex];
			if (!Transition.Conditions.IsValidIndex(ConditionIndex))
			{
				OutReason = FString::Printf(TEXT("StateTree transition condition index %d is invalid."), ConditionIndex);
				return false;
			}

			const FString PropertyName = DecodeJsonPointerToken(Tokens[Cursor + (bRealShape ? 5 : 6)]);
			if (PropertyName.IsEmpty())
			{
				OutReason = TEXT("StateTree transition-condition routes must include a property name.");
				return false;
			}

			FProperty* Property = nullptr;
			bool bInstanceUsesObject = false;
			if (!TryResolveEditorNodeBinding(Transition.Conditions[ConditionIndex], Tokens[Cursor + 4].Equals(TEXT("node"), ESearchCase::CaseSensitive), PropertyName, Property, bInstanceUsesObject, OutReason))
			{
				return false;
			}

			OutBinding.TargetKind = EStateTreeResolvedTargetKind::EditorNodeProperty;
			OutBinding.CollectionKind = EStateTreeNodeCollectionKind::TransitionConditions;
			OutBinding.RoutePath = NormalizedPath;
			OutBinding.PropertyName = PropertyName;
			OutBinding.Property = Property;
			OutBinding.StatePath = StatePath;
			OutBinding.EntryIndex = TransitionIndex;
			OutBinding.SecondaryIndex = ConditionIndex;
			OutBinding.bTargetsNodeStruct = Tokens[Cursor + 4].Equals(TEXT("node"), ESearchCase::CaseSensitive);
			OutBinding.bInstanceUsesObject = bInstanceUsesObject;
			return true;
		}

		if (Tokens.Num() != Cursor + 3)
		{
			OutReason = TEXT("StateTree writable transition routes currently support direct transition fields and existing transition-condition node/instance properties only.");
			return false;
		}

		const FString FieldToken = DecodeJsonPointerToken(Tokens[Cursor + 2]);
		const FStateTreeDirectFieldSpec* Spec = FindTransitionFieldSpec(FieldToken);
		if (Spec == nullptr)
		{
			OutReason = TEXT("Writable StateTree transition fields are trigger, priority, transition_enabled, delay_enabled, delay_duration, and delay_random_variance.");
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolveStructPropertyBinding(FStateTreeTransition::StaticStruct(), Spec->PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EStateTreeResolvedTargetKind::TransitionProperty;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = Spec->PropertyName;
		OutBinding.SnapshotFieldName = Spec->RouteFieldName;
		OutBinding.Property = Property;
		OutBinding.StatePath = StatePath;
		OutBinding.EntryIndex = TransitionIndex;
		return true;
	}

	bool TryResolveStateRoute(
		UStateTreeEditorData* EditorData,
		const FString& NormalizedPath,
		const TArray<FString>& Tokens,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		if (Tokens.Num() < 3 || !Tokens[0].Equals(TEXT("states"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("StateTree state routes must begin with /states/<stateIndex>.");
			return false;
		}

		TArray<int32> StatePath;
		int32 Cursor = INDEX_NONE;
		UStateTreeState* State = nullptr;
		if (!TryResolveStatePathTokens(EditorData, Tokens, 1, StatePath, Cursor, State, OutReason))
		{
			return false;
		}

		if (!Tokens.IsValidIndex(Cursor))
		{
			OutReason = TEXT("StateTree state routes must target a writable field under the selected state.");
			return false;
		}

		if (Tokens[Cursor].Equals(TEXT("parameters"), ESearchCase::CaseSensitive))
		{
			return TryResolveStateParameterRoute(State, NormalizedPath, Tokens, Cursor, StatePath, OutBinding, OutReason);
		}

		if (Tokens[Cursor].Equals(TEXT("enter_conditions"), ESearchCase::CaseSensitive) ||
			Tokens[Cursor].Equals(TEXT("tasks"), ESearchCase::CaseSensitive) ||
			Tokens[Cursor].Equals(TEXT("considerations"), ESearchCase::CaseSensitive))
		{
			return TryResolveStateNodeCollectionRoute(State, NormalizedPath, Tokens, Cursor, StatePath, OutBinding, OutReason);
		}

		if (Tokens[Cursor].Equals(TEXT("single_task"), ESearchCase::CaseSensitive))
		{
			return TryResolveSingleTaskRoute(State, NormalizedPath, Tokens, Cursor, StatePath, OutBinding, OutReason);
		}

		if (Tokens[Cursor].Equals(TEXT("transitions"), ESearchCase::CaseSensitive))
		{
			return TryResolveTransitionRoute(State, NormalizedPath, Tokens, Cursor, StatePath, OutBinding, OutReason);
		}

		if (Tokens.Num() != Cursor + 1)
		{
			OutReason = TEXT("StateTree writable state routes currently support direct state fields, state parameters, existing node/instance properties, and transition fields.");
			return false;
		}

		const FString FieldToken = DecodeJsonPointerToken(Tokens[Cursor]);
		const FStateTreeDirectFieldSpec* Spec = FindStateFieldSpec(FieldToken);
		if (Spec == nullptr)
		{
			OutReason = TEXT("Writable StateTree state fields are description, selection_behavior, tasks_completion, enabled, weight, has_custom_tick_rate, custom_tick_rate, check_prerequisites_when_activating_child_directly, and has_required_event_to_enter.");
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolveStructPropertyBinding(UStateTreeState::StaticClass(), Spec->PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EStateTreeResolvedTargetKind::StateProperty;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = Spec->PropertyName;
		OutBinding.SnapshotFieldName = Spec->RouteFieldName;
		OutBinding.Property = Property;
		OutBinding.StatePath = StatePath;
		return true;
	}

	bool TryResolveWritableRoute(
		UStateTree* StateTree,
		const FString& Path,
		FResolvedStateTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);

		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.IsEmpty())
		{
			OutReason = TEXT("StateTree patch path is empty.");
			return false;
		}

		if (NormalizedPath.Equals(TEXT("/evaluators"), ESearchCase::CaseSensitive))
		{
			OutBinding.TargetKind = EStateTreeResolvedTargetKind::EvaluatorStructure;
			OutBinding.RoutePath = NormalizedPath;
			return true;
		}

		if (NormalizedPath.Equals(TEXT("/global_tasks"), ESearchCase::CaseSensitive))
		{
			OutBinding.TargetKind = EStateTreeResolvedTargetKind::GlobalTaskStructure;
			OutBinding.RoutePath = NormalizedPath;
			return true;
		}

		if (NormalizedPath.Equals(TEXT("/bindings"), ESearchCase::CaseSensitive))
		{
			OutBinding.TargetKind = EStateTreeResolvedTargetKind::BindingStructure;
			OutBinding.RoutePath = NormalizedPath;
			return true;
		}

		if (NormalizedPath.Equals(TEXT("/states"), ESearchCase::CaseSensitive))
		{
			OutBinding.TargetKind = EStateTreeResolvedTargetKind::StateStructure;
			OutBinding.RoutePath = NormalizedPath;
			return true;
		}

		if (Tokens[0].Equals(TEXT("parameters"), ESearchCase::CaseSensitive))
		{
			return TryParseRootParameterPath(StateTree, NormalizedPath, Tokens, OutBinding, OutReason);
		}

		UStateTreeEditorData* EditorData = nullptr;
		if (!TryGetEditorData(StateTree, EditorData, OutReason))
		{
			return false;
		}

		if (Tokens[0].Equals(TEXT("evaluators"), ESearchCase::CaseSensitive) ||
			Tokens[0].Equals(TEXT("global_tasks"), ESearchCase::CaseSensitive))
		{
			return TryResolveGlobalNodeRoute(EditorData, NormalizedPath, Tokens, OutBinding, OutReason);
		}

		if (Tokens[0].Equals(TEXT("states"), ESearchCase::CaseSensitive))
		{
			return TryResolveStateRoute(EditorData, NormalizedPath, Tokens, OutBinding, OutReason);
		}

		OutReason = TEXT("StateTree writable routes currently live under /parameters, /evaluators, /global_tasks, or /states.");
		return false;
	}

	bool TryCanonicalizePropertyValue(
		FProperty* Property,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason);

	bool TryApplyPropertyValue(
		FProperty* Property,
		void* ValuePtr,
		const TSharedPtr<FJsonValue>& CanonicalValue,
		FString& OutReason);

	bool TryCanonicalizeStateTreeStructureValue(
		const FResolvedStateTreeBinding& Binding,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason);

	bool TryApplyStateTreeStructureValue(
		UStateTreeEditorData* EditorData,
		const FResolvedStateTreeBinding& Binding,
		const TSharedPtr<FJsonValue>& CanonicalValue,
		FString& OutReason);

	bool TryGetJsonObjectValue(const TSharedPtr<FJsonValue>& Value, TSharedPtr<FJsonObject>& OutObject, FString& OutReason)
	{
		OutObject.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a JSON object.");
			return false;
		}

		OutObject = Value->AsObject();
		if (!OutObject.IsValid())
		{
			OutReason = TEXT("The JSON object is invalid.");
			return false;
		}

		return true;
	}

	bool TryGetJsonArrayValue(const TSharedPtr<FJsonValue>& Value, const TArray<TSharedPtr<FJsonValue>>*& OutArray, FString& OutReason)
	{
		OutArray = nullptr;
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("Expected a JSON array.");
			return false;
		}

		OutArray = &Value->AsArray();
		return true;
	}

	bool TryParseGuidString(const FString& GuidString, FGuid& OutGuid, FString& OutReason, const bool bAllowEmpty = false)
	{
		OutGuid.Invalidate();
		const FString Trimmed = GuidString.TrimStartAndEnd();
		if (Trimmed.IsEmpty())
		{
			if (bAllowEmpty)
			{
				return true;
			}

			OutReason = TEXT("GUID value is empty.");
			return false;
		}

		if (!FGuid::Parse(Trimmed, OutGuid))
		{
			OutReason = FString::Printf(TEXT("'%s' is not a valid GUID."), *Trimmed);
			return false;
		}

		return true;
	}

	bool TryResolveGameplayTagFromString(const FString& TagString, FGameplayTag& OutTag, FString& OutReason)
	{
		OutTag = FGameplayTag();
		const FString Trimmed = TagString.TrimStartAndEnd();
		if (Trimmed.IsEmpty() || Trimmed.Equals(TEXT("None"), ESearchCase::CaseSensitive))
		{
			return true;
		}

		OutTag = FGameplayTag::RequestGameplayTag(FName(*Trimmed), false);
		if (!OutTag.IsValid())
		{
			OutReason = FString::Printf(TEXT("GameplayTag '%s' is not registered."), *Trimmed);
			return false;
		}

		return true;
	}

	template<typename TEnum>
	bool TryParseEnumString(const FString& EnumString, TEnum& OutValue, FString& OutCanonicalName, FString& OutReason)
	{
		const UEnum* Enum = StaticEnum<TEnum>();
		if (Enum == nullptr)
		{
			OutReason = TEXT("Unable to resolve enum metadata.");
			return false;
		}

		int64 NumericValue = 0;
		if (!TryResolveEnumValueByName(Enum, EnumString.TrimStartAndEnd(), NumericValue, OutCanonicalName))
		{
			OutReason = FString::Printf(TEXT("'%s' is not a valid %s value."), *EnumString, *Enum->GetName());
			return false;
		}

		OutValue = static_cast<TEnum>(NumericValue);
		return true;
	}

	bool TryReadObjectField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, TSharedPtr<FJsonObject>& OutValue, FString& OutReason)
	{
		if (!TryGetObjectField(Object, FieldName, OutValue))
		{
			OutReason = FString::Printf(TEXT("Missing object field '%s'."), *FieldName);
			return false;
		}

		return true;
	}

	bool TryReadArrayField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, const TArray<TSharedPtr<FJsonValue>>*& OutArray, FString& OutReason)
	{
		OutArray = nullptr;
		if (!Object.IsValid() || !Object->TryGetArrayField(FieldName, OutArray) || OutArray == nullptr)
		{
			OutReason = FString::Printf(TEXT("Missing array field '%s'."), *FieldName);
			return false;
		}

		return true;
	}

	bool TryReadStringFieldStrict(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, FString& OutValue, FString& OutReason)
	{
		OutValue.Reset();
		if (!Object.IsValid() || !Object->TryGetStringField(FieldName, OutValue))
		{
			OutReason = FString::Printf(TEXT("Missing string field '%s'."), *FieldName);
			return false;
		}

		return true;
	}

	bool TryReadBoolFieldStrict(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, bool& OutValue, FString& OutReason)
	{
		OutValue = false;
		if (!Object.IsValid() || !Object->TryGetBoolField(FieldName, OutValue))
		{
			OutReason = FString::Printf(TEXT("Missing bool field '%s'."), *FieldName);
			return false;
		}

		return true;
	}

	bool TryReadNumberFieldStrict(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, double& OutValue, FString& OutReason)
	{
		OutValue = 0.0;
		if (!Object.IsValid() || !Object->TryGetNumberField(FieldName, OutValue))
		{
			OutReason = FString::Printf(TEXT("Missing numeric field '%s'."), *FieldName);
			return false;
		}

		return true;
	}

	bool TryResolvePropertyBagValueType(const FString& TypeName, EPropertyBagPropertyType& OutType, FString& OutCanonicalName, FString& OutReason)
	{
		return TryParseEnumString<EPropertyBagPropertyType>(TypeName, OutType, OutCanonicalName, OutReason);
	}

	bool TryResolvePropertyBagContainerType(const FString& TypeName, EPropertyBagContainerType& OutType, FString& OutCanonicalName, FString& OutReason)
	{
		return TryParseEnumString<EPropertyBagContainerType>(TypeName, OutType, OutCanonicalName, OutReason);
	}

	TSharedPtr<FJsonObject> MakeCanonicalPropertyPathObject(const FPropertyBindingPath& Path)
	{
		TSharedPtr<FJsonObject> PathObject = MakeShared<FJsonObject>();
		PathObject->SetStringField(TEXT("struct_id"), Path.GetStructID().IsValid() ? Path.GetStructID().ToString(EGuidFormats::DigitsWithHyphensLower) : FString());
		PathObject->SetStringField(TEXT("path"), Path.ToString());
		PathObject->SetNumberField(TEXT("segment_count"), Path.GetSegments().Num());

		TArray<TSharedPtr<FJsonValue>> SegmentValues;
		for (const FPropertyBindingPathSegment& Segment : Path.GetSegments())
		{
			TSharedPtr<FJsonObject> SegmentObject = MakeShared<FJsonObject>();
			SegmentObject->SetStringField(TEXT("name"), Segment.GetName().ToString());
			SegmentObject->SetNumberField(TEXT("array_index"), Segment.GetArrayIndex());
			SegmentObject->SetStringField(TEXT("instance_struct"), Segment.GetInstanceStruct() != nullptr ? Segment.GetInstanceStruct()->GetPathName() : FString());
			SegmentObject->SetStringField(TEXT("instanced_struct_access_type"), StaticEnum<EPropertyBindingPropertyAccessType>() != nullptr
				? StaticEnum<EPropertyBindingPropertyAccessType>()->GetNameStringByValue(static_cast<int64>(Segment.GetInstancedStructAccessType()))
				: FString());
			SegmentValues.Add(MakeShared<FJsonValueObject>(SegmentObject));
		}

		PathObject->SetArrayField(TEXT("segments"), SegmentValues);
		return PathObject;
	}

	bool TryCanonicalizePropertyPathObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString StructIdString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("struct_id"), StructIdString, OutReason))
		{
			return false;
		}

		FGuid StructId;
		if (!TryParseGuidString(StructIdString, StructId, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree property path struct_id is invalid: %s"), *OutReason);
			return false;
		}

		FString PathString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("path"), PathString, OutReason))
		{
			return false;
		}

		FPropertyBindingPath Path(StructId);
		if (!PathString.TrimStartAndEnd().IsEmpty() && !Path.FromString(PathString))
		{
			OutReason = FString::Printf(TEXT("StateTree property path '%s' could not be parsed."), *PathString);
			return false;
		}

		OutObject = MakeCanonicalPropertyPathObject(Path);
		return true;
	}

	TSharedPtr<FJsonObject> MakeCanonicalStateTreeDataHandleObject(const TSharedPtr<FJsonObject>& InputObject)
	{
		return UnrealAssistant::Patching::CloneJsonObject(InputObject);
	}

	bool TryCanonicalizeStateTreeStateHandleObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		double NumericIndex = 0.0;
		if (!TryReadNumberFieldStrict(InputObject, TEXT("index"), NumericIndex, OutReason))
		{
			return false;
		}

		bool bIsValid = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("is_valid"), bIsValid, OutReason))
		{
			return false;
		}

		FString Description;
		if (!TryReadStringFieldStrict(InputObject, TEXT("description"), Description, OutReason))
		{
			return false;
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetNumberField(TEXT("index"), FMath::RoundToInt(NumericIndex));
		OutObject->SetBoolField(TEXT("is_valid"), bIsValid);
		OutObject->SetStringField(TEXT("description"), Description);
		return true;
	}

	bool TryCanonicalizeStateTreeDataHandleObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString SourceName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("source"), SourceName, OutReason))
		{
			return false;
		}

		EStateTreeDataSourceType SourceType = EStateTreeDataSourceType::None;
		FString CanonicalSourceName;
		if (!TryParseEnumString<EStateTreeDataSourceType>(SourceName, SourceType, CanonicalSourceName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree data handle source is invalid: %s"), *OutReason);
			return false;
		}

		double NumericIndex = 0.0;
		if (!TryReadNumberFieldStrict(InputObject, TEXT("index"), NumericIndex, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> StateHandleObject;
		if (!TryReadObjectField(InputObject, TEXT("state_handle"), StateHandleObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalStateHandleObject;
		if (!TryCanonicalizeStateTreeStateHandleObject(StateHandleObject, CanonicalStateHandleObject, OutReason))
		{
			return false;
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetStringField(TEXT("source"), CanonicalSourceName);
		OutObject->SetNumberField(TEXT("index"), FMath::RoundToInt(NumericIndex));
		OutObject->SetObjectField(TEXT("state_handle"), CanonicalStateHandleObject);
		return true;
	}

	bool TryCanonicalizeStateTreeEventObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString TagString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("tag"), TagString, OutReason))
		{
			return false;
		}

		FGameplayTag ParsedTag;
		if (!TryResolveGameplayTagFromString(TagString, ParsedTag, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree event tag is invalid: %s"), *OutReason);
			return false;
		}

		FString PayloadStructPath;
		if (!TryReadStringFieldStrict(InputObject, TEXT("payload_struct"), PayloadStructPath, OutReason))
		{
			return false;
		}

		if (!PayloadStructPath.TrimStartAndEnd().IsEmpty())
		{
			UObject* PayloadObject = nullptr;
			if (!TryLoadReferencedObject(PayloadStructPath, UScriptStruct::StaticClass(), PayloadObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree payload_struct is invalid: %s"), *OutReason);
				return false;
			}

			PayloadStructPath = PayloadObject != nullptr ? PayloadObject->GetPathName() : FString();
		}

		bool bConsume = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("consume_event_on_select"), bConsume, OutReason))
		{
			return false;
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetStringField(TEXT("tag"), ParsedTag.IsValid() ? ParsedTag.ToString() : FString(TEXT("None")));
		OutObject->SetStringField(TEXT("payload_struct"), PayloadStructPath);
		OutObject->SetBoolField(TEXT("consume_event_on_select"), bConsume);
		OutObject->SetBoolField(TEXT("is_valid"), ParsedTag.IsValid() || !PayloadStructPath.IsEmpty());
		return true;
	}

	bool TryCanonicalizeStateTreeStateLinkObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString Name;
		if (!TryReadStringFieldStrict(InputObject, TEXT("name"), Name, OutReason))
		{
			return false;
		}

		FString IdString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		FGuid ParsedId;
		if (!TryParseGuidString(IdString, ParsedId, OutReason, true))
		{
			OutReason = FString::Printf(TEXT("StateTree link id is invalid: %s"), *OutReason);
			return false;
		}

		FString LinkTypeName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("link_type"), LinkTypeName, OutReason))
		{
			return false;
		}

		EStateTreeTransitionType LinkType = EStateTreeTransitionType::None;
		FString CanonicalLinkType;
		if (!TryParseEnumString<EStateTreeTransitionType>(LinkTypeName, LinkType, CanonicalLinkType, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree link_type is invalid: %s"), *OutReason);
			return false;
		}

		FString FallbackName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("fallback"), FallbackName, OutReason))
		{
			return false;
		}

		EStateTreeSelectionFallback Fallback = EStateTreeSelectionFallback::None;
		FString CanonicalFallbackName;
		if (!TryParseEnumString<EStateTreeSelectionFallback>(FallbackName, Fallback, CanonicalFallbackName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree link fallback is invalid: %s"), *OutReason);
			return false;
		}

		TSharedPtr<FJsonObject> StateHandleObject;
		if (!TryReadObjectField(InputObject, TEXT("state_handle"), StateHandleObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalStateHandleObject;
		if (!TryCanonicalizeStateTreeStateHandleObject(StateHandleObject, CanonicalStateHandleObject, OutReason))
		{
			return false;
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetStringField(TEXT("name"), Name);
		OutObject->SetStringField(TEXT("id"), ParsedId.IsValid() ? ParsedId.ToString(EGuidFormats::DigitsWithHyphensLower) : FString());
		OutObject->SetStringField(TEXT("link_type"), CanonicalLinkType);
		OutObject->SetStringField(TEXT("fallback"), CanonicalFallbackName);
		OutObject->SetObjectField(TEXT("state_handle"), CanonicalStateHandleObject);
		return true;
	}

	bool TryApplyJsonPropertiesToContainer(
		const UStruct* StructType,
		void* Container,
		const TSharedPtr<FJsonObject>& PropertiesObject,
		FString& OutReason)
	{
		if (!PropertiesObject.IsValid())
		{
			return true;
		}

		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : PropertiesObject->Values)
		{
			FProperty* Property = nullptr;
			if (!TryResolveStructPropertyBinding(StructType, Pair.Key, Property, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property '%s' is invalid: %s"), *Pair.Key, *OutReason);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizePropertyValue(Property, Pair.Value, CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property '%s' could not be canonicalized: %s"), *Pair.Key, *OutReason);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Container);
			if (!TryApplyPropertyValue(Property, ValuePtr, CanonicalValue, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property '%s' could not be applied: %s"), *Pair.Key, *OutReason);
				return false;
			}
		}

		return true;
	}

	bool TryCanonicalizePropertyBagObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		bool bIsValid = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("is_valid"), bIsValid, OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* PropertyArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("properties"), PropertyArray, OutReason))
		{
			return false;
		}

		TArray<TSharedPtr<FJsonValue>> CanonicalProperties;
		for (int32 PropertyIndex = 0; PropertyIndex < PropertyArray->Num(); ++PropertyIndex)
		{
			TSharedPtr<FJsonObject> PropertyObject;
			if (!TryGetJsonObjectValue((*PropertyArray)[PropertyIndex], PropertyObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property bag property %d is invalid: %s"), PropertyIndex, *OutReason);
				return false;
			}

			FString IdString;
			if (!TryReadStringFieldStrict(PropertyObject, TEXT("id"), IdString, OutReason))
			{
				return false;
			}

			FGuid PropertyId;
			if (!TryParseGuidString(IdString, PropertyId, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property bag property %d has invalid id: %s"), PropertyIndex, *OutReason);
				return false;
			}

			FString PropertyName;
			if (!TryReadStringFieldStrict(PropertyObject, TEXT("name"), PropertyName, OutReason))
			{
				return false;
			}

			FString ValueTypeName;
			if (!TryReadStringFieldStrict(PropertyObject, TEXT("value_type"), ValueTypeName, OutReason))
			{
				return false;
			}

			EPropertyBagPropertyType ValueType = EPropertyBagPropertyType::None;
			FString CanonicalValueTypeName;
			if (!TryResolvePropertyBagValueType(ValueTypeName, ValueType, CanonicalValueTypeName, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property bag property '%s' has invalid value_type: %s"), *PropertyName, *OutReason);
				return false;
			}

			FString ValueTypeObjectPath;
			if (!TryReadStringFieldStrict(PropertyObject, TEXT("value_type_object"), ValueTypeObjectPath, OutReason))
			{
				return false;
			}

			if (!ValueTypeObjectPath.TrimStartAndEnd().IsEmpty())
			{
				UObject* LoadedValueTypeObject = nullptr;
				if (!TryLoadReferencedObject(ValueTypeObjectPath, nullptr, LoadedValueTypeObject, OutReason))
				{
					OutReason = FString::Printf(TEXT("StateTree property bag property '%s' has invalid value_type_object: %s"), *PropertyName, *OutReason);
					return false;
				}

				ValueTypeObjectPath = LoadedValueTypeObject != nullptr ? LoadedValueTypeObject->GetPathName() : FString();
			}

			double NumericFlags = 0.0;
			if (!TryReadNumberFieldStrict(PropertyObject, TEXT("property_flags"), NumericFlags, OutReason))
			{
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>* ContainerArray = nullptr;
			if (!TryReadArrayField(PropertyObject, TEXT("container_types"), ContainerArray, OutReason))
			{
				return false;
			}

			TArray<TSharedPtr<FJsonValue>> CanonicalContainerTypes;
			for (const TSharedPtr<FJsonValue>& ContainerValue : *ContainerArray)
			{
				if (!ContainerValue.IsValid() || ContainerValue->Type != EJson::String)
				{
					OutReason = FString::Printf(TEXT("StateTree property bag property '%s' contains a non-string container type."), *PropertyName);
					return false;
				}

				EPropertyBagContainerType ContainerType = EPropertyBagContainerType::None;
				FString CanonicalContainerName;
				if (!TryResolvePropertyBagContainerType(ContainerValue->AsString(), ContainerType, CanonicalContainerName, OutReason))
				{
					OutReason = FString::Printf(TEXT("StateTree property bag property '%s' has invalid container type: %s"), *PropertyName, *OutReason);
					return false;
				}

				CanonicalContainerTypes.Add(MakeShared<FJsonValueString>(CanonicalContainerName));
			}

			TSharedPtr<FJsonObject> MetadataObject;
			if (!TryReadObjectField(PropertyObject, TEXT("metadata"), MetadataObject, OutReason))
			{
				return false;
			}

			TSharedPtr<FJsonObject> CanonicalPropertyObject = MakeShared<FJsonObject>();
			CanonicalPropertyObject->SetStringField(TEXT("id"), PropertyId.ToString(EGuidFormats::DigitsWithHyphensLower));
			CanonicalPropertyObject->SetStringField(TEXT("name"), PropertyName);
			CanonicalPropertyObject->SetStringField(TEXT("value_type"), CanonicalValueTypeName);
			CanonicalPropertyObject->SetStringField(TEXT("value_type_object"), ValueTypeObjectPath);
			CanonicalPropertyObject->SetNumberField(TEXT("property_flags"), static_cast<int64>(NumericFlags));
			CanonicalPropertyObject->SetArrayField(TEXT("container_types"), CanonicalContainerTypes);
			CanonicalPropertyObject->SetObjectField(TEXT("metadata"), UnrealAssistant::Patching::CloneJsonObject(MetadataObject));

			const TSharedPtr<FJsonValue>* ValueField = PropertyObject->Values.Find(TEXT("value"));
			if (ValueField != nullptr)
			{
				CanonicalPropertyObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(*ValueField));
			}

			FString SerializedValue;
			if (PropertyObject->TryGetStringField(TEXT("serialized_value"), SerializedValue))
			{
				CanonicalPropertyObject->SetStringField(TEXT("serialized_value"), SerializedValue);
			}

			CanonicalProperties.Add(MakeShared<FJsonValueObject>(CanonicalPropertyObject));
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetBoolField(TEXT("is_valid"), bIsValid);
		OutObject->SetNumberField(TEXT("property_count"), CanonicalProperties.Num());
		FString BagStructPath;
		InputObject->TryGetStringField(TEXT("bag_struct"), BagStructPath);
		OutObject->SetStringField(TEXT("bag_struct"), BagStructPath);
		OutObject->SetArrayField(TEXT("properties"), CanonicalProperties);
		return true;
	}

	bool TryCanonicalizePropertyValue(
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

		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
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

			UClass* LoadedClass = nullptr;
			if (!TryLoadReferencedClass(ReferencePath, ClassProperty->MetaClass, LoadedClass, OutReason))
			{
				return false;
			}

			OutCanonicalValue = MakeObjectReferenceJsonValue(LoadedClass, ReferencePath);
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
			Property,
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

		OutCanonicalValue = FJsonObjectConverter::UPropertyToJsonValue(Property, Buffer.GetData(), 0, 0);
		Property->DestroyValue(Buffer.GetData());

		if (!OutCanonicalValue.IsValid())
		{
			OutReason = FString::Printf(TEXT("Unable to serialize canonical JSON for property '%s'."), *Property->GetName());
			return false;
		}

		return true;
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

		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			UClass* LoadedClass = nullptr;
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
					if (!TryLoadReferencedClass(ReferencePath, ClassProperty->MetaClass, LoadedClass, OutReason))
					{
						return false;
					}
				}
			}

			ClassProperty->SetObjectPropertyValue(ValuePtr, LoadedClass);
			return true;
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
			Property,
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

	bool TryApplyPreviewValue(
		const TSharedPtr<FJsonObject>& PreviewSnapshot,
		const FResolvedStateTreeBinding& Binding,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		switch (Binding.TargetKind)
		{
		case EStateTreeResolvedTargetKind::EvaluatorStructure:
		{
			PreviewSnapshot->SetArrayField(TEXT("evaluators"), NewValue.IsValid() ? NewValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
			return true;
		}

		case EStateTreeResolvedTargetKind::GlobalTaskStructure:
		{
			PreviewSnapshot->SetArrayField(TEXT("global_tasks"), NewValue.IsValid() ? NewValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
			return true;
		}

		case EStateTreeResolvedTargetKind::BindingStructure:
		{
			PreviewSnapshot->SetArrayField(TEXT("bindings"), NewValue.IsValid() ? NewValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
			return true;
		}

		case EStateTreeResolvedTargetKind::StateStructure:
		{
			PreviewSnapshot->SetArrayField(TEXT("states"), NewValue.IsValid() ? NewValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
			return true;
		}

		case EStateTreeResolvedTargetKind::RootParameter:
		{
			TSharedPtr<FJsonObject> ParametersObject;
			if (!TryGetObjectField(PreviewSnapshot, TEXT("parameters"), ParametersObject))
			{
				OutReason = TEXT("StateTree preview snapshot is missing root parameters.");
				return false;
			}

			const TSharedPtr<FJsonObject> EntryObject = FindPropertyEntry(ParametersObject, Binding.PropertyName);
			if (!EntryObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("StateTree preview snapshot is missing root parameter '%s'."), *Binding.PropertyName);
				return false;
			}

			EntryObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		case EStateTreeResolvedTargetKind::StateParameter:
		{
			const TSharedPtr<FJsonObject> StateObject = GetStateEntryObject(PreviewSnapshot, Binding.StatePath);
			TSharedPtr<FJsonObject> ParametersObject;
			TSharedPtr<FJsonObject> BagObject;
			if (!TryGetObjectField(StateObject, TEXT("parameters"), ParametersObject) ||
				!TryGetObjectField(ParametersObject, TEXT("bag"), BagObject))
			{
				OutReason = TEXT("StateTree preview snapshot is missing state parameter bag.");
				return false;
			}

			const TSharedPtr<FJsonObject> EntryObject = FindPropertyEntry(BagObject, Binding.PropertyName);
			if (!EntryObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("StateTree preview snapshot is missing state parameter '%s'."), *Binding.PropertyName);
				return false;
			}

			EntryObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		case EStateTreeResolvedTargetKind::StateProperty:
		{
			const TSharedPtr<FJsonObject> StateObject = GetStateEntryObject(PreviewSnapshot, Binding.StatePath);
			if (!StateObject.IsValid())
			{
				OutReason = TEXT("StateTree preview snapshot is missing the target state object.");
				return false;
			}

			StateObject->SetField(Binding.SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		case EStateTreeResolvedTargetKind::TransitionProperty:
		{
			const TSharedPtr<FJsonObject> StateObject = GetStateEntryObject(PreviewSnapshot, Binding.StatePath);
			const TSharedPtr<FJsonObject> TransitionObject = GetCollectionEntryObject(StateObject, TEXT("transitions"), Binding.EntryIndex);
			if (!TransitionObject.IsValid())
			{
				OutReason = TEXT("StateTree preview snapshot is missing the target transition object.");
				return false;
			}

			TransitionObject->SetField(Binding.SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(NewValue));
			return true;
		}

		case EStateTreeResolvedTargetKind::EditorNodeProperty:
		{
			const TSharedPtr<FJsonObject> EditorNodeObject = GetEditorNodeSnapshotObject(PreviewSnapshot, Binding);
			if (!EditorNodeObject.IsValid())
			{
				OutReason = TEXT("StateTree preview snapshot is missing the target node object.");
				return false;
			}

			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetObjectField(EditorNodeObject, Binding.bTargetsNodeStruct ? TEXT("node") : TEXT("instance"), TargetObject))
			{
				OutReason = TEXT("StateTree preview snapshot is missing the target node/instance property block.");
				return false;
			}

			return TrySetEditorNodeValueInObject(TargetObject, Binding.PropertyName, NewValue, OutReason);
		}

		default:
			OutReason = TEXT("Unsupported StateTree preview target.");
			return false;
		}
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantStateTreePatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantStateTreePatchStep& Step : Steps)
		{
			if (!TryApplyPreviewValue(OutPreviewSnapshot, Step.Binding, Step.NewValue, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void AddStepIfChanged(TArray<FUnrealAssistantJsonPatchChange>& OutChanges, const FUnrealAssistantStateTreePatchStep& Step)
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
		const TArray<FUnrealAssistantStateTreePatchStep>& Steps,
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot)
	{
		for (const FUnrealAssistantStateTreePatchStep& Step : Steps)
		{
			const TSharedPtr<FJsonValue> ExpectedValue = GetCurrentValue(ExpectedSnapshot, Step.Binding);
			const TSharedPtr<FJsonValue> ActualValue = GetCurrentValue(ActualSnapshot, Step.Binding);
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(ExpectedValue, ActualValue))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UStateTree* StateTree,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantStateTreePatchStep>& OutSteps,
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
					FString::Printf(TEXT("StateTree route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FUnrealAssistantStateTreePatchStep Step;
			FString ResolveReason;
			if (!TryResolveWritableRoute(StateTree, Operation.Path, Step.Binding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					ResolveReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use export_asset_json first and patch existing root/state parameters, state settings, transition settings, or existing node/instance field routes. Structural edits remain layer 2.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			const bool bIsStructureRoute =
				Step.Binding.TargetKind == EStateTreeResolvedTargetKind::EvaluatorStructure ||
				Step.Binding.TargetKind == EStateTreeResolvedTargetKind::GlobalTaskStructure ||
				Step.Binding.TargetKind == EStateTreeResolvedTargetKind::BindingStructure ||
				Step.Binding.TargetKind == EStateTreeResolvedTargetKind::StateStructure;

			if (bIsStructureRoute)
			{
				if (!TryCanonicalizeStateTreeStructureValue(Step.Binding, Operation.Value, CanonicalValue, CanonicalReason))
				{
					const FString ErrorCode = CanonicalReason.Contains(TEXT("not active yet"), ESearchCase::IgnoreCase)
						? TEXT("UNSUPPORTED_PATCH_PATH")
						: TEXT("INVALID_PATCH_VALUE");
					OutErrors.Add(MakePatchError(
						ErrorCode,
						CanonicalReason,
						AssetData.PackageName.ToString(),
						Operation.Path,
						StateTreeStructurePatchHint));
					return false;
				}
			}
			else if (!TryCanonicalizePropertyValue(Step.Binding.Property, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalReason,
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentValue(BeforeSnapshot, Step.Binding);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current StateTree value and was skipped."), *Step.Binding.RoutePath));
				continue;
			}

			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	TSharedPtr<FJsonObject> MakeCompileResult(
		const UStateTree* StateTree,
		const bool bAttempted,
		const bool bSuccess,
		const FString& Reason)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("attempted"), bAttempted);
		Result->SetBoolField(TEXT("success"), bSuccess);
		Result->SetBoolField(TEXT("skipped"), !bAttempted);
		Result->SetBoolField(TEXT("ready_to_run"), StateTree != nullptr ? StateTree->IsReadyToRun() : false);
		Result->SetNumberField(TEXT("compiled_hash"), StateTree != nullptr ? static_cast<double>(StateTree->LastCompiledEditorDataHash) : 0.0);
		if (!Reason.IsEmpty())
		{
			Result->SetStringField(TEXT("reason"), Reason);
		}
		return Result;
	}

	bool TryCompileStateTree(
		const FAssetData& AssetData,
		UStateTree* StateTree,
		TSharedPtr<FJsonObject>& OutCompileResult,
		FUnrealAssistantCommandError& OutError)
	{
		if (StateTree == nullptr)
		{
			OutError = MakePatchError(TEXT("COMPILE_FAILED"), TEXT("StateTree is null and cannot compile."), AssetData.PackageName.ToString(), TEXT("compile"));
			return false;
		}

		FStateTreeCompilerLog CompilerLog;
		const bool bCompileSuccess = UStateTreeEditingSubsystem::CompileStateTree(StateTree, CompilerLog);
		OutCompileResult = MakeCompileResult(
			StateTree,
			true,
			bCompileSuccess,
			bCompileSuccess
				? TEXT("StateTree compiled successfully.")
				: TEXT("StateTree compile failed. Review the editor log for compiler diagnostics."));

		if (bCompileSuccess)
		{
			return true;
		}

		OutError = MakePatchError(
			TEXT("COMPILE_FAILED"),
			FString::Printf(TEXT("StateTree '%s' failed to compile after applying the patch."), *AssetData.PackageName.ToString()),
			AssetData.PackageName.ToString(),
			TEXT("compile"),
			TEXT("Review compile_result and the editor log, then retry with a safer patch."));
		return false;
	}

	bool TryApplyPatchSteps(UStateTree* StateTree, const TArray<FUnrealAssistantStateTreePatchStep>& Steps, FString& OutReason)
	{
		UStateTreeEditorData* EditorData = nullptr;
		if (!TryGetEditorData(StateTree, EditorData, OutReason))
		{
			return false;
		}

		StateTree->Modify();
		EditorData->Modify();

		bool bRootParametersChanged = false;
		TSet<FGuid> ChangedStateParameterIds;
		bool bStructureChanged = false;

		for (const FUnrealAssistantStateTreePatchStep& Step : Steps)
		{
			switch (Step.Binding.TargetKind)
			{
			case EStateTreeResolvedTargetKind::EvaluatorStructure:
			case EStateTreeResolvedTargetKind::GlobalTaskStructure:
			case EStateTreeResolvedTargetKind::BindingStructure:
			case EStateTreeResolvedTargetKind::StateStructure:
			{
				if (!TryApplyStateTreeStructureValue(EditorData, Step.Binding, Step.NewValue, OutReason))
				{
					return false;
				}

				bStructureChanged = true;
				break;
			}

			case EStateTreeResolvedTargetKind::RootParameter:
			{
				FInstancedPropertyBag* RootParameterBag = nullptr;
				UStateTreeEditorData* LocalEditorData = nullptr;
				if (!TryGetRootParameterBag(StateTree, LocalEditorData, RootParameterBag, OutReason))
				{
					return false;
				}

				const FPropertyBagPropertyDesc* PropertyDesc = RootParameterBag->FindPropertyDescByName(FName(*Step.Binding.PropertyName));
				if (PropertyDesc == nullptr || PropertyDesc->CachedProperty == nullptr)
				{
					OutReason = FString::Printf(TEXT("StateTree root parameter '%s' is no longer available."), *Step.Binding.PropertyName);
					return false;
				}

				FStructView MutableBagValue = RootParameterBag->GetMutableValue();
				void* ValuePtr = MutableBagValue.GetMemory() != nullptr
					? PropertyDesc->CachedProperty->ContainerPtrToValuePtr<void>(MutableBagValue.GetMemory())
					: nullptr;
				if (ValuePtr == nullptr)
				{
					OutReason = FString::Printf(TEXT("StateTree root parameter '%s' does not have writable storage."), *Step.Binding.PropertyName);
					return false;
				}

				if (!TryApplyPropertyValue(const_cast<FProperty*>(PropertyDesc->CachedProperty), ValuePtr, Step.NewValue, OutReason))
				{
					return false;
				}

				bRootParametersChanged = true;
				break;
			}

			case EStateTreeResolvedTargetKind::StateParameter:
			{
				UStateTreeState* State = nullptr;
				if (!TryResolveStateByPath(EditorData, Step.Binding.StatePath, State, OutReason))
				{
					return false;
				}

				State->Modify();
				const FPropertyBagPropertyDesc* PropertyDesc = State->Parameters.Parameters.FindPropertyDescByName(FName(*Step.Binding.PropertyName));
				if (PropertyDesc == nullptr || PropertyDesc->CachedProperty == nullptr)
				{
					OutReason = FString::Printf(TEXT("StateTree state parameter '%s' is no longer available."), *Step.Binding.PropertyName);
					return false;
				}

				FStructView MutableBagValue = State->Parameters.Parameters.GetMutableValue();
				void* ValuePtr = MutableBagValue.GetMemory() != nullptr
					? PropertyDesc->CachedProperty->ContainerPtrToValuePtr<void>(MutableBagValue.GetMemory())
					: nullptr;
				if (ValuePtr == nullptr)
				{
					OutReason = FString::Printf(TEXT("StateTree state parameter '%s' does not have writable storage."), *Step.Binding.PropertyName);
					return false;
				}

				if (!TryApplyPropertyValue(const_cast<FProperty*>(PropertyDesc->CachedProperty), ValuePtr, Step.NewValue, OutReason))
				{
					return false;
				}

				ChangedStateParameterIds.Add(State->ID);
				break;
			}

			case EStateTreeResolvedTargetKind::StateProperty:
			{
				UStateTreeState* State = nullptr;
				if (!TryResolveStateByPath(EditorData, Step.Binding.StatePath, State, OutReason))
				{
					return false;
				}

				FProperty* LiveProperty = nullptr;
				if (!TryResolveStructPropertyBinding(UStateTreeState::StaticClass(), Step.Binding.PropertyName, LiveProperty, OutReason))
				{
					return false;
				}

				State->Modify();
				void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(State);
				if (!TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
				{
					return false;
				}
				break;
			}

			case EStateTreeResolvedTargetKind::TransitionProperty:
			{
				UStateTreeState* State = nullptr;
				if (!TryResolveStateByPath(EditorData, Step.Binding.StatePath, State, OutReason))
				{
					return false;
				}

				if (!State->Transitions.IsValidIndex(Step.Binding.EntryIndex))
				{
					OutReason = FString::Printf(TEXT("StateTree transition index %d is no longer valid."), Step.Binding.EntryIndex);
					return false;
				}

				FProperty* LiveProperty = nullptr;
				if (!TryResolveStructPropertyBinding(FStateTreeTransition::StaticStruct(), Step.Binding.PropertyName, LiveProperty, OutReason))
				{
					return false;
				}

				State->Modify();
				FStateTreeTransition& Transition = State->Transitions[Step.Binding.EntryIndex];
				void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(&Transition);
				if (!TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
				{
					return false;
				}
				break;
			}

			case EStateTreeResolvedTargetKind::EditorNodeProperty:
			{
				UStateTreeState* OwnerState = nullptr;
				FStateTreeEditorNode* EditorNode = nullptr;
				if (!TryResolveLiveEditorNode(EditorData, Step.Binding, OwnerState, EditorNode, OutReason))
				{
					return false;
				}

				if (EditorNode == nullptr)
				{
					OutReason = TEXT("The target StateTree editor node is unavailable.");
					return false;
				}

				if (Step.Binding.bTargetsNodeStruct)
				{
					FProperty* LiveProperty = nullptr;
					if (!TryResolveStructPropertyBinding(EditorNode->Node.GetScriptStruct(), Step.Binding.PropertyName, LiveProperty, OutReason))
					{
						return false;
					}

					if (OwnerState != nullptr)
					{
						OwnerState->Modify();
					}
					else
					{
						EditorData->Modify();
					}

					void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(EditorNode->Node.GetMutableMemory());
					if (!TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
					{
						return false;
					}

					break;
				}

				if (EditorNode->InstanceObject != nullptr)
				{
					FProperty* LiveProperty = nullptr;
					if (!TryResolveObjectPropertyBinding(EditorNode->InstanceObject, Step.Binding.PropertyName, LiveProperty, OutReason))
					{
						return false;
					}

					EditorNode->InstanceObject->Modify();
					FPropertyChangedEvent PropertyChangedEvent(LiveProperty, EPropertyChangeType::ValueSet);
					EditorNode->InstanceObject->PreEditChange(LiveProperty);

					void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(EditorNode->InstanceObject);
					if (!TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
					{
						return false;
					}

					EditorNode->InstanceObject->PostEditChangeProperty(PropertyChangedEvent);
					break;
				}

				FProperty* LiveProperty = nullptr;
				if (!TryResolveStructPropertyBinding(EditorNode->Instance.GetScriptStruct(), Step.Binding.PropertyName, LiveProperty, OutReason))
				{
					return false;
				}

				if (OwnerState != nullptr)
				{
					OwnerState->Modify();
				}
				else
				{
					EditorData->Modify();
				}

				void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(EditorNode->Instance.GetMutableMemory());
				if (!TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
				{
					return false;
				}
				break;
			}

			default:
				OutReason = TEXT("Unsupported StateTree patch step target.");
				return false;
			}
		}

		if (bRootParametersChanged)
		{
			EditorData->OnParametersChanged(*StateTree);
		}

		for (const FGuid& StateId : ChangedStateParameterIds)
		{
			EditorData->OnStateParametersChanged(*StateTree, StateId);
		}

		if (bStructureChanged)
		{
			UStateTreeEditingSubsystem::ValidateStateTree(StateTree);

			TArray<FGuid> AllStateIds;
			EditorData->VisitHierarchy([&AllStateIds](UStateTreeState& State, UStateTreeState*)
			{
				AllStateIds.Add(State.ID);
				return EStateTreeVisitor::Continue;
			});

			for (const FGuid& StateId : AllStateIds)
			{
				EditorData->OnStateParametersChanged(*StateTree, StateId);
			}

			TMap<FGuid, const FPropertyBindingDataView> AllStructValues;
			EditorData->GetAllStructValues(AllStructValues);
			EditorData->GetPropertyEditorBindings()->RemoveInvalidBindings(AllStructValues);
		}

		StateTree->MarkPackageDirty();
		return true;
	}

	const UScriptStruct* GetStateTreeEditorNodeBaseStruct(const EStateTreeEditorNodeSchemaKind SchemaKind)
	{
		switch (SchemaKind)
		{
		case EStateTreeEditorNodeSchemaKind::EvaluatorOnly:
			return FStateTreeEvaluatorBase::StaticStruct();
		case EStateTreeEditorNodeSchemaKind::TaskOnly:
			return FStateTreeTaskBase::StaticStruct();
		case EStateTreeEditorNodeSchemaKind::ConditionOnly:
			return FStateTreeConditionBase::StaticStruct();
		case EStateTreeEditorNodeSchemaKind::ConsiderationOnly:
			return FStateTreeConsiderationBase::StaticStruct();
		default:
			return nullptr;
		}
	}

	bool TryResolvePropertyBindingPathObject(
		const TSharedPtr<FJsonObject>& PathObject,
		FPropertyBindingPath& OutPath,
		FString& OutReason)
	{
		OutPath.Reset();

		FString StructIdString;
		if (!TryReadStringFieldStrict(PathObject, TEXT("struct_id"), StructIdString, OutReason))
		{
			return false;
		}

		FGuid StructId;
		if (!TryParseGuidString(StructIdString, StructId, OutReason))
		{
			return false;
		}

		FString PathString;
		if (!TryReadStringFieldStrict(PathObject, TEXT("path"), PathString, OutReason))
		{
			return false;
		}

		OutPath.SetStructID(StructId);
		if (!PathString.TrimStartAndEnd().IsEmpty() && !OutPath.FromString(PathString))
		{
			OutReason = FString::Printf(TEXT("Property binding path '%s' could not be parsed."), *PathString);
			return false;
		}

		return true;
	}

	bool TryResolveStateTreeDataHandleObject(
		const TSharedPtr<FJsonObject>& HandleObject,
		FStateTreeDataHandle& OutHandle,
		FString& OutReason)
	{
		OutHandle = FStateTreeDataHandle::Invalid;

		FString SourceName;
		if (!TryReadStringFieldStrict(HandleObject, TEXT("source"), SourceName, OutReason))
		{
			return false;
		}

		EStateTreeDataSourceType SourceType = EStateTreeDataSourceType::None;
		FString CanonicalSourceName;
		if (!TryParseEnumString<EStateTreeDataSourceType>(SourceName, SourceType, CanonicalSourceName, OutReason))
		{
			return false;
		}

		double NumericIndex = 0.0;
		if (!TryReadNumberFieldStrict(HandleObject, TEXT("index"), NumericIndex, OutReason))
		{
			return false;
		}

		int32 Index = FMath::RoundToInt(NumericIndex);
		if (SourceType == EStateTreeDataSourceType::None)
		{
			return true;
		}

		TSharedPtr<FJsonObject> StateHandleObject;
		if (!TryReadObjectField(HandleObject, TEXT("state_handle"), StateHandleObject, OutReason))
		{
			return false;
		}

		double StateIndexValue = 0.0;
		if (!TryReadNumberFieldStrict(StateHandleObject, TEXT("index"), StateIndexValue, OutReason))
		{
			return false;
		}

		const int32 StateIndex = FMath::RoundToInt(StateIndexValue);
		const FStateTreeStateHandle StateHandle = StateIndex >= 0 ? FStateTreeStateHandle(StateIndex) : FStateTreeStateHandle::Invalid;

		if (SourceType == EStateTreeDataSourceType::GlobalParameterData || SourceType == EStateTreeDataSourceType::ExternalGlobalParameterData)
		{
			OutHandle = FStateTreeDataHandle(SourceType);
			return true;
		}

		if (!FStateTreeDataHandle::IsValidIndex(Index))
		{
			OutReason = FString::Printf(TEXT("StateTree data handle index %d is invalid."), Index);
			return false;
		}

		OutHandle = FStateTreeDataHandle(SourceType, Index, StateHandle);
		return true;
	}

	bool TryApplyPropertyBagFromCanonical(
		const TSharedPtr<FJsonObject>& BagObject,
		FInstancedPropertyBag& OutBag,
		FString& OutReason)
	{
		OutBag.Reset();

		const TArray<TSharedPtr<FJsonValue>>* PropertyArray = nullptr;
		if (!TryReadArrayField(BagObject, TEXT("properties"), PropertyArray, OutReason))
		{
			return false;
		}

		TArray<FPropertyBagPropertyDesc> PropertyDescs;
		PropertyDescs.Reserve(PropertyArray->Num());

		for (const TSharedPtr<FJsonValue>& PropertyValue : *PropertyArray)
		{
			TSharedPtr<FJsonObject> PropertyObject;
			if (!TryGetJsonObjectValue(PropertyValue, PropertyObject, OutReason))
			{
				return false;
			}

			FString PropertyName;
			if (!TryReadStringFieldStrict(PropertyObject, TEXT("name"), PropertyName, OutReason))
			{
				return false;
			}

			FString ValueTypeName;
			if (!TryReadStringFieldStrict(PropertyObject, TEXT("value_type"), ValueTypeName, OutReason))
			{
				return false;
			}

			EPropertyBagPropertyType ValueType = EPropertyBagPropertyType::None;
			FString CanonicalValueTypeName;
			if (!TryResolvePropertyBagValueType(ValueTypeName, ValueType, CanonicalValueTypeName, OutReason))
			{
				return false;
			}

			FString ValueTypeObjectPath;
			PropertyObject->TryGetStringField(TEXT("value_type_object"), ValueTypeObjectPath);
			UObject* ValueTypeObject = nullptr;
			if (!ValueTypeObjectPath.TrimStartAndEnd().IsEmpty())
			{
				if (!TryLoadReferencedObject(ValueTypeObjectPath, nullptr, ValueTypeObject, OutReason))
				{
					return false;
				}
			}

			FPropertyBagContainerTypes ContainerTypes;
			const TArray<TSharedPtr<FJsonValue>>* ContainerArray = nullptr;
			if (!TryReadArrayField(PropertyObject, TEXT("container_types"), ContainerArray, OutReason))
			{
				return false;
			}

			for (const TSharedPtr<FJsonValue>& ContainerValue : *ContainerArray)
			{
				if (!ContainerValue.IsValid() || ContainerValue->Type != EJson::String)
				{
					OutReason = TEXT("Property bag container_types entries must be strings.");
					return false;
				}

				EPropertyBagContainerType ContainerType = EPropertyBagContainerType::None;
				FString CanonicalContainerType;
				if (!TryResolvePropertyBagContainerType(ContainerValue->AsString(), ContainerType, CanonicalContainerType, OutReason))
				{
					return false;
				}

				ContainerTypes.Add(ContainerType);
			}

			FPropertyBagPropertyDesc Desc(FName(*PropertyName), ContainerTypes, ValueType, ValueTypeObject);

			FString IdString;
			if (!TryReadStringFieldStrict(PropertyObject, TEXT("id"), IdString, OutReason))
			{
				return false;
			}

			if (!TryParseGuidString(IdString, Desc.ID, OutReason))
			{
				return false;
			}

			double NumericFlags = 0.0;
			if (!TryReadNumberFieldStrict(PropertyObject, TEXT("property_flags"), NumericFlags, OutReason))
			{
				return false;
			}
			Desc.PropertyFlags = static_cast<uint64>(NumericFlags);

#if WITH_EDITORONLY_DATA
			TSharedPtr<FJsonObject> MetadataObject;
			if (TryGetObjectField(PropertyObject, TEXT("metadata"), MetadataObject))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& MetadataPair : MetadataObject->Values)
				{
					if (MetadataPair.Value.IsValid() && MetadataPair.Value->Type == EJson::String)
					{
						Desc.MetaData.Emplace(FName(*MetadataPair.Key), MetadataPair.Value->AsString());
					}
				}
			}
#endif

			PropertyDescs.Add(MoveTemp(Desc));
		}

		if (OutBag.AddProperties(PropertyDescs) != EPropertyBagAlterationResult::Success)
		{
			OutReason = TEXT("Unable to create the requested StateTree property bag layout.");
			return false;
		}

		for (const TSharedPtr<FJsonValue>& PropertyValue : *PropertyArray)
		{
			TSharedPtr<FJsonObject> PropertyObject = PropertyValue->AsObject();
			const FString PropertyName = PropertyObject->GetStringField(TEXT("name"));
			const FPropertyBagPropertyDesc* PropertyDesc = OutBag.FindPropertyDescByName(FName(*PropertyName));
			if (PropertyDesc == nullptr || PropertyDesc->CachedProperty == nullptr)
			{
				OutReason = FString::Printf(TEXT("Property bag property '%s' was not created."), *PropertyName);
				return false;
			}

			const TSharedPtr<FJsonValue>* ValueField = PropertyObject->Values.Find(TEXT("value"));
			if (ValueField != nullptr)
			{
				TSharedPtr<FJsonValue> CanonicalValue;
				if (!TryCanonicalizePropertyValue(const_cast<FProperty*>(PropertyDesc->CachedProperty), *ValueField, CanonicalValue, OutReason))
				{
					OutReason = FString::Printf(TEXT("Property bag property '%s' value is invalid: %s"), *PropertyName, *OutReason);
					return false;
				}

				FStructView MutableBagValue = OutBag.GetMutableValue();
				void* ValuePtr = MutableBagValue.GetMemory() != nullptr
					? PropertyDesc->CachedProperty->ContainerPtrToValuePtr<void>(MutableBagValue.GetMemory())
					: nullptr;
				if (ValuePtr == nullptr)
				{
					OutReason = FString::Printf(TEXT("Property bag property '%s' does not have writable storage."), *PropertyName);
					return false;
				}

				if (!TryApplyPropertyValue(const_cast<FProperty*>(PropertyDesc->CachedProperty), ValuePtr, CanonicalValue, OutReason))
				{
					return false;
				}
			}
			else
			{
				FString SerializedValue;
				if (PropertyObject->TryGetStringField(TEXT("serialized_value"), SerializedValue))
				{
					if (OutBag.SetValueSerializedString(FName(*PropertyName), SerializedValue) != EPropertyBagResult::Success)
					{
						OutReason = FString::Printf(TEXT("Property bag property '%s' serialized value could not be applied."), *PropertyName);
						return false;
					}
				}
			}
		}

		return true;
	}

	bool TryValidateStateTreeEditorNodeStruct(const UScriptStruct* NodeStruct, const EStateTreeEditorNodeSchemaKind SchemaKind, FString& OutReason)
	{
		const UScriptStruct* BaseStruct = GetStateTreeEditorNodeBaseStruct(SchemaKind);
		if (NodeStruct == nullptr || BaseStruct == nullptr)
		{
			OutReason = TEXT("StateTree node schema metadata is unavailable.");
			return false;
		}

		if (!NodeStruct->IsChildOf(BaseStruct))
		{
			OutReason = FString::Printf(TEXT("Node struct '%s' is not compatible with expected base '%s'."), *NodeStruct->GetPathName(), *BaseStruct->GetPathName());
			return false;
		}

		return true;
	}

	bool TryCanonicalizeStateTreeEditorNodeObject(
		const TSharedPtr<FJsonObject>& InputObject,
		const EStateTreeEditorNodeSchemaKind SchemaKind,
		const FString& RoleName,
		const int32 NodeIndex,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString IdString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		FGuid NodeId;
		if (!TryParseGuidString(IdString, NodeId, OutReason))
		{
			return false;
		}

		FString NodeStructPath;
		if (!TryReadStringFieldStrict(InputObject, TEXT("node_struct"), NodeStructPath, OutReason))
		{
			return false;
		}

		UObject* LoadedStructObject = nullptr;
		if (!TryLoadReferencedObject(NodeStructPath, UScriptStruct::StaticClass(), LoadedStructObject, OutReason))
		{
			return false;
		}

		const UScriptStruct* NodeStruct = Cast<UScriptStruct>(LoadedStructObject);
		if (!TryValidateStateTreeEditorNodeStruct(NodeStruct, SchemaKind, OutReason))
		{
			return false;
		}

		FInstancedStruct TempNode;
		TempNode.InitializeAs(NodeStruct);
		const FStateTreeNodeBase* NodeBase = TempNode.GetPtr<FStateTreeNodeBase>();
		const UStruct* DesiredInstanceType = NodeBase != nullptr ? NodeBase->GetInstanceDataType() : nullptr;

		double NumericIndent = 0.0;
		if (!TryReadNumberFieldStrict(InputObject, TEXT("expression_indent"), NumericIndent, OutReason))
		{
			return false;
		}

		FString OperandName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("expression_operand"), OperandName, OutReason))
		{
			return false;
		}

		EStateTreeExpressionOperand Operand = EStateTreeExpressionOperand::And;
		FString CanonicalOperandName;
		if (!TryParseEnumString<EStateTreeExpressionOperand>(OperandName, Operand, CanonicalOperandName, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> NodeProperties;
		if (!TryReadObjectField(InputObject, TEXT("node"), NodeProperties, OutReason))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* InstanceField = InputObject->Values.Find(TEXT("instance"));
		if (InstanceField == nullptr)
		{
			OutReason = TEXT("StateTree node is missing instance.");
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalInstanceValue = UnrealAssistant::Patching::CloneJsonValue(*InstanceField);
		if ((*InstanceField).IsValid() && (*InstanceField)->Type == EJson::Object)
		{
			CanonicalInstanceValue = MakeShared<FJsonValueObject>(UnrealAssistant::Patching::CloneJsonObject((*InstanceField)->AsObject()));
		}
		else if ((*InstanceField).IsValid() && (*InstanceField)->Type != EJson::Null)
		{
			OutReason = TEXT("StateTree node instance must be an object or null.");
			return false;
		}

		FString InstanceObjectPath;
		InputObject->TryGetStringField(TEXT("instance_object"), InstanceObjectPath);
		FString NodeName;
		InputObject->TryGetStringField(TEXT("name"), NodeName);
		FString Description;
		InputObject->TryGetStringField(TEXT("description"), Description);

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetNumberField(TEXT("index"), NodeIndex);
		OutObject->SetStringField(TEXT("role"), RoleName);
		OutObject->SetStringField(TEXT("id"), NodeId.ToString(EGuidFormats::DigitsWithHyphensLower));
		OutObject->SetStringField(TEXT("name"), NodeName);
		OutObject->SetStringField(TEXT("description"), Description);
		OutObject->SetStringField(TEXT("node_struct"), NodeStruct->GetPathName());
		OutObject->SetStringField(TEXT("instance_struct"), Cast<const UScriptStruct>(DesiredInstanceType) != nullptr ? DesiredInstanceType->GetPathName() : FString());
		OutObject->SetStringField(TEXT("instance_object"), InstanceObjectPath);
		OutObject->SetNumberField(TEXT("expression_indent"), FMath::RoundToInt(NumericIndent));
		OutObject->SetStringField(TEXT("expression_operand"), CanonicalOperandName);
		OutObject->SetObjectField(TEXT("node"), UnrealAssistant::Patching::CloneJsonObject(NodeProperties));
		OutObject->SetField(TEXT("instance"), CanonicalInstanceValue);
		return true;
	}

	bool TryInstantiateStateTreeEditorNodeFromCanonical(
		const TSharedPtr<FJsonObject>& NodeObject,
		const EStateTreeEditorNodeSchemaKind SchemaKind,
		UObject* Outer,
		FStateTreeEditorNode& OutNode,
		FString& OutReason)
	{
		OutNode.Reset();
		if (Outer == nullptr)
		{
			OutReason = TEXT("StateTree node outer is null.");
			return false;
		}

		FString IdString;
		if (!TryReadStringFieldStrict(NodeObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		if (!TryParseGuidString(IdString, OutNode.ID, OutReason))
		{
			return false;
		}

		FString NodeStructPath;
		if (!TryReadStringFieldStrict(NodeObject, TEXT("node_struct"), NodeStructPath, OutReason))
		{
			return false;
		}

		UObject* LoadedStructObject = nullptr;
		if (!TryLoadReferencedObject(NodeStructPath, UScriptStruct::StaticClass(), LoadedStructObject, OutReason))
		{
			return false;
		}

		const UScriptStruct* NodeStruct = Cast<UScriptStruct>(LoadedStructObject);
		if (!TryValidateStateTreeEditorNodeStruct(NodeStruct, SchemaKind, OutReason))
		{
			return false;
		}

		OutNode.Node.InitializeAs(NodeStruct);

		double NumericIndent = 0.0;
		if (!TryReadNumberFieldStrict(NodeObject, TEXT("expression_indent"), NumericIndent, OutReason))
		{
			return false;
		}
		OutNode.ExpressionIndent = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(NumericIndent), 0, 255));

		FString OperandName;
		if (!TryReadStringFieldStrict(NodeObject, TEXT("expression_operand"), OperandName, OutReason))
		{
			return false;
		}

		FString CanonicalOperandName;
		if (!TryParseEnumString<EStateTreeExpressionOperand>(OperandName, OutNode.ExpressionOperand, CanonicalOperandName, OutReason))
		{
			return false;
		}

		const FStateTreeNodeBase* NodeBase = OutNode.Node.GetPtr<FStateTreeNodeBase>();
		const UStruct* DesiredInstanceType = NodeBase != nullptr ? NodeBase->GetInstanceDataType() : nullptr;
		if (const UScriptStruct* InstanceStruct = Cast<const UScriptStruct>(DesiredInstanceType))
		{
			OutNode.Instance.InitializeAs(InstanceStruct);
		}
		else if (const UClass* InstanceClass = Cast<const UClass>(DesiredInstanceType))
		{
			OutNode.InstanceObject = NewObject<UObject>(Outer, InstanceClass, NAME_None, RF_Transactional);
		}

		TSharedPtr<FJsonObject> NodeProperties;
		if (!TryReadObjectField(NodeObject, TEXT("node"), NodeProperties, OutReason))
		{
			return false;
		}

		if (!TryApplyJsonPropertiesToContainer(OutNode.Node.GetScriptStruct(), OutNode.Node.GetMutableMemory(), NodeProperties, OutReason))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* InstanceField = NodeObject->Values.Find(TEXT("instance"));
		if (InstanceField == nullptr)
		{
			OutReason = TEXT("StateTree node is missing instance.");
			return false;
		}

		if (OutNode.InstanceObject != nullptr)
		{
			if ((*InstanceField).IsValid() && (*InstanceField)->Type == EJson::Object)
			{
				if (!TryApplyJsonPropertiesToContainer(OutNode.InstanceObject->GetClass(), OutNode.InstanceObject, (*InstanceField)->AsObject(), OutReason))
				{
					return false;
				}
			}
		}
		else if (OutNode.Instance.IsValid())
		{
			if ((*InstanceField).IsValid() && (*InstanceField)->Type == EJson::Object)
			{
				if (!TryApplyJsonPropertiesToContainer(OutNode.Instance.GetScriptStruct(), OutNode.Instance.GetMutableMemory(), (*InstanceField)->AsObject(), OutReason))
				{
					return false;
				}
			}
		}

		return true;
	}

	bool TryCanonicalizeStateTreeEditorNodeArray(
		const TSharedPtr<FJsonValue>& InputValue,
		const EStateTreeEditorNodeSchemaKind SchemaKind,
		const FString& RoleName,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutCanonicalValue.Reset();

		const TArray<TSharedPtr<FJsonValue>>* NodeArray = nullptr;
		if (!TryGetJsonArrayValue(InputValue, NodeArray, OutReason))
		{
			return false;
		}

		TArray<TSharedPtr<FJsonValue>> CanonicalNodes;
		CanonicalNodes.Reserve(NodeArray->Num());

		for (int32 NodeIndex = 0; NodeIndex < NodeArray->Num(); ++NodeIndex)
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryGetJsonObjectValue((*NodeArray)[NodeIndex], NodeObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree %s entry %d is invalid: %s"), *RoleName, NodeIndex, *OutReason);
				return false;
			}

			TSharedPtr<FJsonObject> CanonicalNodeObject;
			if (!TryCanonicalizeStateTreeEditorNodeObject(NodeObject, SchemaKind, RoleName, NodeIndex, CanonicalNodeObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree %s entry %d is invalid: %s"), *RoleName, NodeIndex, *OutReason);
				return false;
			}

			CanonicalNodes.Add(MakeShared<FJsonValueObject>(CanonicalNodeObject));
		}

		OutCanonicalValue = MakeShared<FJsonValueArray>(CanonicalNodes);
		return true;
	}

	bool TryApplyStateTreeEditorNodeArrayFromCanonical(
		const TSharedPtr<FJsonValue>& CanonicalValue,
		const EStateTreeEditorNodeSchemaKind SchemaKind,
		const FString& RoleName,
		UObject* Outer,
		TArray<FStateTreeEditorNode>& OutNodes,
		FString& OutReason)
	{
		if (Outer == nullptr)
		{
			OutReason = TEXT("StateTree node outer is null.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* NodeArray = nullptr;
		if (!TryGetJsonArrayValue(CanonicalValue, NodeArray, OutReason))
		{
			return false;
		}

		TArray<FStateTreeEditorNode> NewNodes;
		NewNodes.Reserve(NodeArray->Num());

		for (int32 NodeIndex = 0; NodeIndex < NodeArray->Num(); ++NodeIndex)
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryGetJsonObjectValue((*NodeArray)[NodeIndex], NodeObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree %s entry %d is invalid: %s"), *RoleName, NodeIndex, *OutReason);
				return false;
			}

			FStateTreeEditorNode NewNode;
			if (!TryInstantiateStateTreeEditorNodeFromCanonical(NodeObject, SchemaKind, Outer, NewNode, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree %s entry %d could not be instantiated: %s"), *RoleName, NodeIndex, *OutReason);
				return false;
			}

			NewNodes.Add(MoveTemp(NewNode));
		}

		OutNodes = MoveTemp(NewNodes);
		return true;
	}

	bool TryCanonicalizeStateTreeColorObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString IdString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		FGuid ParsedId;
		if (!TryParseGuidString(IdString, ParsedId, OutReason, true))
		{
			OutReason = FString::Printf(TEXT("StateTree color id is invalid: %s"), *OutReason);
			return false;
		}

		FString DisplayName;
		InputObject->TryGetStringField(TEXT("display_name"), DisplayName);

		TSharedPtr<FJsonValue> CanonicalValue = MakeShared<FJsonValueNull>();
		if (const TSharedPtr<FJsonValue>* ValueField = InputObject->Values.Find(TEXT("value")))
		{
			if ((*ValueField).IsValid() && (*ValueField)->Type != EJson::Object && (*ValueField)->Type != EJson::Null)
			{
				OutReason = TEXT("StateTree color value must be an object or null.");
				return false;
			}

			CanonicalValue = UnrealAssistant::Patching::CloneJsonValue(*ValueField);
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetStringField(TEXT("id"), ParsedId.IsValid() ? ParsedId.ToString(EGuidFormats::DigitsWithHyphensLower) : FString());
		OutObject->SetStringField(TEXT("display_name"), DisplayName);
		OutObject->SetField(TEXT("value"), CanonicalValue);
		return true;
	}

	bool TryInstantiateStateTreeEventFromCanonical(
		const TSharedPtr<FJsonObject>& EventObject,
		FStateTreeEventDesc& OutEvent,
		FString& OutReason)
	{
		OutEvent = {};

		FString TagString;
		if (!TryReadStringFieldStrict(EventObject, TEXT("tag"), TagString, OutReason))
		{
			return false;
		}

		FGameplayTag ParsedTag;
		if (!TryResolveGameplayTagFromString(TagString, ParsedTag, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree event tag is invalid: %s"), *OutReason);
			return false;
		}

		FString PayloadStructPath;
		if (!TryReadStringFieldStrict(EventObject, TEXT("payload_struct"), PayloadStructPath, OutReason))
		{
			return false;
		}

		UObject* LoadedPayloadStruct = nullptr;
		if (!PayloadStructPath.TrimStartAndEnd().IsEmpty())
		{
			if (!TryLoadReferencedObject(PayloadStructPath, UScriptStruct::StaticClass(), LoadedPayloadStruct, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree payload_struct is invalid: %s"), *OutReason);
				return false;
			}
		}

		bool bConsumeEventOnSelect = false;
		if (!TryReadBoolFieldStrict(EventObject, TEXT("consume_event_on_select"), bConsumeEventOnSelect, OutReason))
		{
			return false;
		}

		OutEvent.Tag = ParsedTag;
		OutEvent.PayloadStruct = Cast<UScriptStruct>(LoadedPayloadStruct);
		OutEvent.bConsumeEventOnSelect = bConsumeEventOnSelect;
		return true;
	}

	bool TryInstantiateStateTreeStateHandleFromCanonical(
		const TSharedPtr<FJsonObject>& StateHandleObject,
		FStateTreeStateHandle& OutHandle,
		FString& OutReason)
	{
		OutHandle = FStateTreeStateHandle::Invalid;

		double NumericIndex = 0.0;
		if (!TryReadNumberFieldStrict(StateHandleObject, TEXT("index"), NumericIndex, OutReason))
		{
			return false;
		}

		bool bIsValid = false;
		if (!TryReadBoolFieldStrict(StateHandleObject, TEXT("is_valid"), bIsValid, OutReason))
		{
			return false;
		}

		FString Description;
		if (!TryReadStringFieldStrict(StateHandleObject, TEXT("description"), Description, OutReason))
		{
			return false;
		}

		if (!bIsValid)
		{
			return true;
		}

		const int32 Index = FMath::RoundToInt(NumericIndex);
		if (!FStateTreeDataHandle::IsValidIndex(Index))
		{
			OutReason = FString::Printf(TEXT("StateTree state_handle index %d is invalid."), Index);
			return false;
		}

		OutHandle = FStateTreeStateHandle(Index);
		return true;
	}

	bool TryInstantiateStateTreeStateLinkFromCanonical(
		const TSharedPtr<FJsonObject>& LinkObject,
		FStateTreeStateLink& OutLink,
		FString& OutReason)
	{
		OutLink = {};

		FString Name;
		if (!TryReadStringFieldStrict(LinkObject, TEXT("name"), Name, OutReason))
		{
			return false;
		}

		FString IdString;
		if (!TryReadStringFieldStrict(LinkObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		FGuid ParsedId;
		if (!TryParseGuidString(IdString, ParsedId, OutReason, true))
		{
			OutReason = FString::Printf(TEXT("StateTree link id is invalid: %s"), *OutReason);
			return false;
		}

		FString LinkTypeName;
		if (!TryReadStringFieldStrict(LinkObject, TEXT("link_type"), LinkTypeName, OutReason))
		{
			return false;
		}

		FString CanonicalLinkType;
		EStateTreeTransitionType LinkType = EStateTreeTransitionType::None;
		if (!TryParseEnumString<EStateTreeTransitionType>(LinkTypeName, LinkType, CanonicalLinkType, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree link_type is invalid: %s"), *OutReason);
			return false;
		}

		FString FallbackName;
		if (!TryReadStringFieldStrict(LinkObject, TEXT("fallback"), FallbackName, OutReason))
		{
			return false;
		}

		FString CanonicalFallbackName;
		EStateTreeSelectionFallback Fallback = EStateTreeSelectionFallback::None;
		if (!TryParseEnumString<EStateTreeSelectionFallback>(FallbackName, Fallback, CanonicalFallbackName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree link fallback is invalid: %s"), *OutReason);
			return false;
		}

		TSharedPtr<FJsonObject> StateHandleObject;
		if (!TryReadObjectField(LinkObject, TEXT("state_handle"), StateHandleObject, OutReason))
		{
			return false;
		}

		FStateTreeStateHandle StateHandle = FStateTreeStateHandle::Invalid;
		if (!TryInstantiateStateTreeStateHandleFromCanonical(StateHandleObject, StateHandle, OutReason))
		{
			return false;
		}

#if WITH_EDITORONLY_DATA
		OutLink.Name = FName(*Name);
		OutLink.ID = ParsedId;
		OutLink.LinkType = LinkType;
#endif
		OutLink.StateHandle = StateHandle;
		OutLink.Fallback = Fallback;
		return true;
	}

	bool TryCanonicalizeStateTreeParametersObject(
		const TSharedPtr<FJsonObject>& InputObject,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		bool bIsFixedLayout = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("is_fixed_layout"), bIsFixedLayout, OutReason))
		{
			return false;
		}

		FString IdString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		FGuid ParsedId;
		if (!TryParseGuidString(IdString, ParsedId, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree parameters id is invalid: %s"), *OutReason);
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* OverrideArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("property_overrides"), OverrideArray, OutReason))
		{
			return false;
		}

		TSet<FGuid> SeenOverrides;
		TArray<TSharedPtr<FJsonValue>> CanonicalOverrides;
		CanonicalOverrides.Reserve(OverrideArray->Num());

		for (int32 OverrideIndex = 0; OverrideIndex < OverrideArray->Num(); ++OverrideIndex)
		{
			const TSharedPtr<FJsonValue>& OverrideValue = (*OverrideArray)[OverrideIndex];
			if (!OverrideValue.IsValid() || OverrideValue->Type != EJson::String)
			{
				OutReason = FString::Printf(TEXT("StateTree property_overrides entry %d must be a GUID string."), OverrideIndex);
				return false;
			}

			FGuid OverrideId;
			if (!TryParseGuidString(OverrideValue->AsString(), OverrideId, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property_overrides entry %d is invalid: %s"), OverrideIndex, *OutReason);
				return false;
			}

			if (SeenOverrides.Contains(OverrideId))
			{
				OutReason = FString::Printf(TEXT("StateTree property_overrides entry %d duplicates GUID '%s'."), OverrideIndex, *OverrideId.ToString(EGuidFormats::DigitsWithHyphensLower));
				return false;
			}

			SeenOverrides.Add(OverrideId);
			CanonicalOverrides.Add(MakeShared<FJsonValueString>(OverrideId.ToString(EGuidFormats::DigitsWithHyphensLower)));
		}

		TSharedPtr<FJsonObject> BagObject;
		if (!TryReadObjectField(InputObject, TEXT("bag"), BagObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalBagObject;
		if (!TryCanonicalizePropertyBagObject(BagObject, CanonicalBagObject, OutReason))
		{
			return false;
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetBoolField(TEXT("is_fixed_layout"), bIsFixedLayout);
		OutObject->SetStringField(TEXT("id"), ParsedId.ToString(EGuidFormats::DigitsWithHyphensLower));
		OutObject->SetArrayField(TEXT("property_overrides"), CanonicalOverrides);
		OutObject->SetObjectField(TEXT("bag"), CanonicalBagObject);
		return true;
	}

	bool TryCanonicalizeStateTreeTransitionObject(
		const TSharedPtr<FJsonObject>& InputObject,
		const int32 TransitionIndex,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString IdString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		FGuid TransitionId;
		if (!TryParseGuidString(IdString, TransitionId, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree transition id is invalid: %s"), *OutReason);
			return false;
		}

		FString TriggerName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("trigger"), TriggerName, OutReason))
		{
			return false;
		}

		FString CanonicalTriggerName;
		EStateTreeTransitionTrigger Trigger = EStateTreeTransitionTrigger::None;
		if (!TryParseEnumString<EStateTreeTransitionTrigger>(TriggerName, Trigger, CanonicalTriggerName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree transition trigger is invalid: %s"), *OutReason);
			return false;
		}

		FString PriorityName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("priority"), PriorityName, OutReason))
		{
			return false;
		}

		FString CanonicalPriorityName;
		EStateTreeTransitionPriority Priority = EStateTreeTransitionPriority::Normal;
		if (!TryParseEnumString<EStateTreeTransitionPriority>(PriorityName, Priority, CanonicalPriorityName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree transition priority is invalid: %s"), *OutReason);
			return false;
		}

		bool bTransitionEnabled = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("transition_enabled"), bTransitionEnabled, OutReason))
		{
			return false;
		}

		bool bDelayEnabled = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("delay_enabled"), bDelayEnabled, OutReason))
		{
			return false;
		}

		double DelayDuration = 0.0;
		if (!TryReadNumberFieldStrict(InputObject, TEXT("delay_duration"), DelayDuration, OutReason))
		{
			return false;
		}

		double DelayRandomVariance = 0.0;
		if (!TryReadNumberFieldStrict(InputObject, TEXT("delay_random_variance"), DelayRandomVariance, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> RequiredEventObject;
		if (!TryReadObjectField(InputObject, TEXT("required_event"), RequiredEventObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalRequiredEventObject;
		if (!TryCanonicalizeStateTreeEventObject(RequiredEventObject, CanonicalRequiredEventObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> StateLinkObject;
		if (!TryReadObjectField(InputObject, TEXT("state"), StateLinkObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalStateLinkObject;
		if (!TryCanonicalizeStateTreeStateLinkObject(StateLinkObject, CanonicalStateLinkObject, OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* ConditionArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("conditions"), ConditionArray, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalConditionsValue;
		if (!TryCanonicalizeStateTreeEditorNodeArray(
			MakeShared<FJsonValueArray>(*ConditionArray),
			EStateTreeEditorNodeSchemaKind::ConditionOnly,
			TEXT("TransitionCondition"),
			CanonicalConditionsValue,
			OutReason))
		{
			return false;
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetNumberField(TEXT("index"), TransitionIndex);
		OutObject->SetStringField(TEXT("id"), TransitionId.ToString(EGuidFormats::DigitsWithHyphensLower));
		OutObject->SetStringField(TEXT("trigger"), CanonicalTriggerName);
		OutObject->SetStringField(TEXT("priority"), CanonicalPriorityName);
		OutObject->SetBoolField(TEXT("transition_enabled"), bTransitionEnabled);
		OutObject->SetBoolField(TEXT("delay_enabled"), bDelayEnabled);
		OutObject->SetNumberField(TEXT("delay_duration"), DelayDuration);
		OutObject->SetNumberField(TEXT("delay_random_variance"), DelayRandomVariance);
		OutObject->SetNumberField(TEXT("condition_count"), CanonicalConditionsValue.IsValid() ? CanonicalConditionsValue->AsArray().Num() : 0);
		OutObject->SetObjectField(TEXT("required_event"), CanonicalRequiredEventObject);
		OutObject->SetObjectField(TEXT("state"), CanonicalStateLinkObject);
		OutObject->SetArrayField(TEXT("conditions"), CanonicalConditionsValue.IsValid() ? CanonicalConditionsValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
		return true;
	}

	bool TryCanonicalizeStateTreeStateObject(
		const TSharedPtr<FJsonObject>& InputObject,
		const FString& ParentPath,
		const int32 Depth,
		TSet<FGuid>& SeenStateIds,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		FString IdString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		FGuid StateId;
		if (!TryParseGuidString(IdString, StateId, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state id is invalid: %s"), *OutReason);
			return false;
		}

		if (SeenStateIds.Contains(StateId))
		{
			OutReason = FString::Printf(TEXT("StateTree state id '%s' is duplicated inside exact /states."), *StateId.ToString(EGuidFormats::DigitsWithHyphensLower));
			return false;
		}
		SeenStateIds.Add(StateId);

		FString StateName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("name"), StateName, OutReason))
		{
			return false;
		}

		if (StateName.TrimStartAndEnd().IsEmpty())
		{
			OutReason = TEXT("StateTree state name must not be empty.");
			return false;
		}

		const FString CurrentPath = ParentPath.IsEmpty() ? StateName : ParentPath + TEXT("/") + StateName;

		FString Description;
		if (!TryReadStringFieldStrict(InputObject, TEXT("description"), Description, OutReason))
		{
			return false;
		}

		FString TagString;
		if (!TryReadStringFieldStrict(InputObject, TEXT("tag"), TagString, OutReason))
		{
			return false;
		}

		FGameplayTag ParsedTag;
		if (!TryResolveGameplayTagFromString(TagString, ParsedTag, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state tag is invalid: %s"), *OutReason);
			return false;
		}

		FString TypeName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("type"), TypeName, OutReason))
		{
			return false;
		}

		FString CanonicalTypeName;
		EStateTreeStateType StateType = EStateTreeStateType::State;
		if (!TryParseEnumString<EStateTreeStateType>(TypeName, StateType, CanonicalTypeName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state type is invalid: %s"), *OutReason);
			return false;
		}

		FString SelectionBehaviorName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("selection_behavior"), SelectionBehaviorName, OutReason))
		{
			return false;
		}

		FString CanonicalSelectionBehaviorName;
		EStateTreeStateSelectionBehavior SelectionBehavior = EStateTreeStateSelectionBehavior::TrySelectChildrenInOrder;
		if (!TryParseEnumString<EStateTreeStateSelectionBehavior>(SelectionBehaviorName, SelectionBehavior, CanonicalSelectionBehaviorName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state selection_behavior is invalid: %s"), *OutReason);
			return false;
		}

		FString TasksCompletionName;
		if (!TryReadStringFieldStrict(InputObject, TEXT("tasks_completion"), TasksCompletionName, OutReason))
		{
			return false;
		}

		FString CanonicalTasksCompletionName;
		EStateTreeTaskCompletionType TasksCompletion = EStateTreeTaskCompletionType::Any;
		if (!TryParseEnumString<EStateTreeTaskCompletionType>(TasksCompletionName, TasksCompletion, CanonicalTasksCompletionName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state tasks_completion is invalid: %s"), *OutReason);
			return false;
		}

		bool bEnabled = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("enabled"), bEnabled, OutReason))
		{
			return false;
		}

		double Weight = 0.0;
		if (!TryReadNumberFieldStrict(InputObject, TEXT("weight"), Weight, OutReason))
		{
			return false;
		}

		bool bHasCustomTickRate = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("has_custom_tick_rate"), bHasCustomTickRate, OutReason))
		{
			return false;
		}

		double CustomTickRate = 0.0;
		if (!TryReadNumberFieldStrict(InputObject, TEXT("custom_tick_rate"), CustomTickRate, OutReason))
		{
			return false;
		}

		bool bCheckPrerequisitesWhenActivatingChildDirectly = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("check_prerequisites_when_activating_child_directly"), bCheckPrerequisitesWhenActivatingChildDirectly, OutReason))
		{
			return false;
		}

		bool bHasRequiredEventToEnter = false;
		if (!TryReadBoolFieldStrict(InputObject, TEXT("has_required_event_to_enter"), bHasRequiredEventToEnter, OutReason))
		{
			return false;
		}

		FString LinkedAssetPath;
		if (!TryReadStringFieldStrict(InputObject, TEXT("linked_asset"), LinkedAssetPath, OutReason))
		{
			return false;
		}

		if (!LinkedAssetPath.TrimStartAndEnd().IsEmpty())
		{
			UObject* LoadedLinkedAsset = nullptr;
			if (!TryLoadReferencedObject(LinkedAssetPath, UStateTree::StaticClass(), LoadedLinkedAsset, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree linked_asset is invalid: %s"), *OutReason);
				return false;
			}

			LinkedAssetPath = LoadedLinkedAsset != nullptr ? LoadedLinkedAsset->GetPathName() : FString();
		}

		TSharedPtr<FJsonObject> ColorObject;
		if (!TryReadObjectField(InputObject, TEXT("color"), ColorObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalColorObject;
		if (!TryCanonicalizeStateTreeColorObject(ColorObject, CanonicalColorObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> LinkedSubtreeObject;
		if (!TryReadObjectField(InputObject, TEXT("linked_subtree"), LinkedSubtreeObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalLinkedSubtreeObject;
		if (!TryCanonicalizeStateTreeStateLinkObject(LinkedSubtreeObject, CanonicalLinkedSubtreeObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> RequiredEventObject;
		if (!TryReadObjectField(InputObject, TEXT("required_event_to_enter"), RequiredEventObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalRequiredEventObject;
		if (!TryCanonicalizeStateTreeEventObject(RequiredEventObject, CanonicalRequiredEventObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> ParametersObject;
		if (!TryReadObjectField(InputObject, TEXT("parameters"), ParametersObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalParametersObject;
		if (!TryCanonicalizeStateTreeParametersObject(ParametersObject, CanonicalParametersObject, OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* EnterConditionArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("enter_conditions"), EnterConditionArray, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalEnterConditionsValue;
		if (!TryCanonicalizeStateTreeEditorNodeArray(
			MakeShared<FJsonValueArray>(*EnterConditionArray),
			EStateTreeEditorNodeSchemaKind::ConditionOnly,
			TEXT("EnterCondition"),
			CanonicalEnterConditionsValue,
			OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* TaskArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("tasks"), TaskArray, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalTasksValue;
		if (!TryCanonicalizeStateTreeEditorNodeArray(
			MakeShared<FJsonValueArray>(*TaskArray),
			EStateTreeEditorNodeSchemaKind::TaskOnly,
			TEXT("Task"),
			CanonicalTasksValue,
			OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* ConsiderationArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("considerations"), ConsiderationArray, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalConsiderationsValue;
		if (!TryCanonicalizeStateTreeEditorNodeArray(
			MakeShared<FJsonValueArray>(*ConsiderationArray),
			EStateTreeEditorNodeSchemaKind::ConsiderationOnly,
			TEXT("Consideration"),
			CanonicalConsiderationsValue,
			OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonValue> CanonicalSingleTaskValue = MakeShared<FJsonValueNull>();
		const TSharedPtr<FJsonValue>* SingleTaskField = InputObject->Values.Find(TEXT("single_task"));
		if (SingleTaskField == nullptr)
		{
			OutReason = TEXT("StateTree state is missing single_task.");
			return false;
		}

		if ((*SingleTaskField).IsValid() && (*SingleTaskField)->Type == EJson::Object)
		{
			TSharedPtr<FJsonObject> CanonicalSingleTaskObject;
			if (!TryCanonicalizeStateTreeEditorNodeObject(
				(*SingleTaskField)->AsObject(),
				EStateTreeEditorNodeSchemaKind::TaskOnly,
				TEXT("SingleTask"),
				0,
				CanonicalSingleTaskObject,
				OutReason))
			{
				return false;
			}

			CanonicalSingleTaskValue = MakeShared<FJsonValueObject>(CanonicalSingleTaskObject);
		}
		else if ((*SingleTaskField).IsValid() && (*SingleTaskField)->Type != EJson::Null)
		{
			OutReason = TEXT("StateTree single_task must be an object or null.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* TransitionArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("transitions"), TransitionArray, OutReason))
		{
			return false;
		}

		TArray<TSharedPtr<FJsonValue>> CanonicalTransitions;
		CanonicalTransitions.Reserve(TransitionArray->Num());
		for (int32 TransitionIndex = 0; TransitionIndex < TransitionArray->Num(); ++TransitionIndex)
		{
			TSharedPtr<FJsonObject> TransitionObject;
			if (!TryGetJsonObjectValue((*TransitionArray)[TransitionIndex], TransitionObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree transition entry %d is invalid: %s"), TransitionIndex, *OutReason);
				return false;
			}

			TSharedPtr<FJsonObject> CanonicalTransitionObject;
			if (!TryCanonicalizeStateTreeTransitionObject(TransitionObject, TransitionIndex, CanonicalTransitionObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree transition entry %d is invalid: %s"), TransitionIndex, *OutReason);
				return false;
			}

			CanonicalTransitions.Add(MakeShared<FJsonValueObject>(CanonicalTransitionObject));
		}

		const TArray<TSharedPtr<FJsonValue>>* ChildArray = nullptr;
		if (!TryReadArrayField(InputObject, TEXT("children"), ChildArray, OutReason))
		{
			return false;
		}

		TArray<TSharedPtr<FJsonValue>> CanonicalChildren;
		CanonicalChildren.Reserve(ChildArray->Num());
		for (int32 ChildIndex = 0; ChildIndex < ChildArray->Num(); ++ChildIndex)
		{
			TSharedPtr<FJsonObject> ChildObject;
			if (!TryGetJsonObjectValue((*ChildArray)[ChildIndex], ChildObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree child state %d is invalid: %s"), ChildIndex, *OutReason);
				return false;
			}

			TSharedPtr<FJsonObject> CanonicalChildObject;
			if (!TryCanonicalizeStateTreeStateObject(ChildObject, CurrentPath, Depth + 1, SeenStateIds, CanonicalChildObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree child state %d is invalid: %s"), ChildIndex, *OutReason);
				return false;
			}

			CanonicalChildren.Add(MakeShared<FJsonValueObject>(CanonicalChildObject));
		}

		TSharedPtr<FJsonObject> CountsObject = MakeShared<FJsonObject>();
		CountsObject->SetNumberField(TEXT("enter_condition_count"), CanonicalEnterConditionsValue.IsValid() ? CanonicalEnterConditionsValue->AsArray().Num() : 0);
		CountsObject->SetNumberField(TEXT("task_count"), CanonicalTasksValue.IsValid() ? CanonicalTasksValue->AsArray().Num() : 0);
		CountsObject->SetNumberField(TEXT("consideration_count"), CanonicalConsiderationsValue.IsValid() ? CanonicalConsiderationsValue->AsArray().Num() : 0);
		CountsObject->SetNumberField(TEXT("transition_count"), CanonicalTransitions.Num());
		CountsObject->SetNumberField(TEXT("child_count"), CanonicalChildren.Num());

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetStringField(TEXT("id"), StateId.ToString(EGuidFormats::DigitsWithHyphensLower));
		OutObject->SetStringField(TEXT("path"), CurrentPath);
		OutObject->SetStringField(TEXT("name"), StateName);
		OutObject->SetStringField(TEXT("description"), Description);
		OutObject->SetStringField(TEXT("tag"), ParsedTag.IsValid() ? ParsedTag.ToString() : FString(TEXT("None")));
		OutObject->SetStringField(TEXT("type"), CanonicalTypeName);
		OutObject->SetStringField(TEXT("selection_behavior"), CanonicalSelectionBehaviorName);
		OutObject->SetStringField(TEXT("tasks_completion"), CanonicalTasksCompletionName);
		OutObject->SetBoolField(TEXT("enabled"), bEnabled);
		OutObject->SetNumberField(TEXT("depth"), Depth);
		OutObject->SetNumberField(TEXT("weight"), Weight);
		OutObject->SetBoolField(TEXT("has_custom_tick_rate"), bHasCustomTickRate);
		OutObject->SetNumberField(TEXT("custom_tick_rate"), CustomTickRate);
		OutObject->SetBoolField(TEXT("check_prerequisites_when_activating_child_directly"), bCheckPrerequisitesWhenActivatingChildDirectly);
		OutObject->SetBoolField(TEXT("has_required_event_to_enter"), bHasRequiredEventToEnter);
		OutObject->SetStringField(TEXT("linked_asset"), LinkedAssetPath);
		OutObject->SetObjectField(TEXT("counts"), CountsObject);
		OutObject->SetObjectField(TEXT("color"), CanonicalColorObject);
		OutObject->SetObjectField(TEXT("linked_subtree"), CanonicalLinkedSubtreeObject);
		OutObject->SetObjectField(TEXT("required_event_to_enter"), CanonicalRequiredEventObject);
		OutObject->SetObjectField(TEXT("parameters"), CanonicalParametersObject);
		OutObject->SetArrayField(TEXT("enter_conditions"), CanonicalEnterConditionsValue.IsValid() ? CanonicalEnterConditionsValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
		OutObject->SetArrayField(TEXT("tasks"), CanonicalTasksValue.IsValid() ? CanonicalTasksValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
		OutObject->SetArrayField(TEXT("considerations"), CanonicalConsiderationsValue.IsValid() ? CanonicalConsiderationsValue->AsArray() : TArray<TSharedPtr<FJsonValue>>());
		OutObject->SetField(TEXT("single_task"), CanonicalSingleTaskValue);
		OutObject->SetArrayField(TEXT("transitions"), CanonicalTransitions);
		OutObject->SetArrayField(TEXT("children"), CanonicalChildren);
		return true;
	}

	bool TryCanonicalizeStateTreeStateArray(
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutCanonicalValue.Reset();

		const TArray<TSharedPtr<FJsonValue>>* StateArray = nullptr;
		if (!TryGetJsonArrayValue(InputValue, StateArray, OutReason))
		{
			return false;
		}

		TSet<FGuid> SeenStateIds;
		TArray<TSharedPtr<FJsonValue>> CanonicalStates;
		CanonicalStates.Reserve(StateArray->Num());

		for (int32 StateIndex = 0; StateIndex < StateArray->Num(); ++StateIndex)
		{
			TSharedPtr<FJsonObject> StateObject;
			if (!TryGetJsonObjectValue((*StateArray)[StateIndex], StateObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree state entry %d is invalid: %s"), StateIndex, *OutReason);
				return false;
			}

			TSharedPtr<FJsonObject> CanonicalStateObject;
			if (!TryCanonicalizeStateTreeStateObject(StateObject, FString(), 0, SeenStateIds, CanonicalStateObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree state entry %d is invalid: %s"), StateIndex, *OutReason);
				return false;
			}

			CanonicalStates.Add(MakeShared<FJsonValueObject>(CanonicalStateObject));
		}

		OutCanonicalValue = MakeShared<FJsonValueArray>(CanonicalStates);
		return true;
	}

	bool TryApplyStateTreeParametersFromCanonical(
		const TSharedPtr<FJsonObject>& ParametersObject,
		FStateTreeStateParameters& OutParameters,
		FString& OutReason)
	{
		OutParameters = {};

		bool bIsFixedLayout = false;
		if (!TryReadBoolFieldStrict(ParametersObject, TEXT("is_fixed_layout"), bIsFixedLayout, OutReason))
		{
			return false;
		}

		FString IdString;
		if (!TryReadStringFieldStrict(ParametersObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		if (!TryParseGuidString(IdString, OutParameters.ID, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree parameters id is invalid: %s"), *OutReason);
			return false;
		}

		TSharedPtr<FJsonObject> BagObject;
		if (!TryReadObjectField(ParametersObject, TEXT("bag"), BagObject, OutReason))
		{
			return false;
		}

		if (!TryApplyPropertyBagFromCanonical(BagObject, OutParameters.Parameters, OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* OverrideArray = nullptr;
		if (!TryReadArrayField(ParametersObject, TEXT("property_overrides"), OverrideArray, OutReason))
		{
			return false;
		}

		TSet<FGuid> AvailablePropertyIds;
		if (const UPropertyBag* PropertyBagStruct = OutParameters.Parameters.GetPropertyBagStruct())
		{
			for (const FPropertyBagPropertyDesc& PropertyDesc : PropertyBagStruct->GetPropertyDescs())
			{
				AvailablePropertyIds.Add(PropertyDesc.ID);
			}
		}

		TSet<FGuid> SeenOverrides;
		for (int32 OverrideIndex = 0; OverrideIndex < OverrideArray->Num(); ++OverrideIndex)
		{
			const TSharedPtr<FJsonValue>& OverrideValue = (*OverrideArray)[OverrideIndex];
			if (!OverrideValue.IsValid() || OverrideValue->Type != EJson::String)
			{
				OutReason = FString::Printf(TEXT("StateTree property_overrides entry %d must be a GUID string."), OverrideIndex);
				return false;
			}

			FGuid OverrideId;
			if (!TryParseGuidString(OverrideValue->AsString(), OverrideId, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree property_overrides entry %d is invalid: %s"), OverrideIndex, *OutReason);
				return false;
			}

			if (SeenOverrides.Contains(OverrideId))
			{
				OutReason = FString::Printf(TEXT("StateTree property_overrides entry %d duplicates GUID '%s'."), OverrideIndex, *OverrideId.ToString(EGuidFormats::DigitsWithHyphensLower));
				return false;
			}

			if (!AvailablePropertyIds.Contains(OverrideId))
			{
				OutReason = FString::Printf(TEXT("StateTree property_overrides entry %d references unknown property id '%s'."), OverrideIndex, *OverrideId.ToString(EGuidFormats::DigitsWithHyphensLower));
				return false;
			}

			SeenOverrides.Add(OverrideId);
			OutParameters.PropertyOverrides.Add(OverrideId);
		}

		OutParameters.bFixedLayout = bIsFixedLayout;
		OutParameters.RemoveUnusedOverrides();
		return true;
	}

	bool TryInstantiateStateTreeTransitionFromCanonical(
		const TSharedPtr<FJsonObject>& TransitionObject,
		UObject* Outer,
		FStateTreeTransition& OutTransition,
		FString& OutReason)
	{
		OutTransition = {};
		if (Outer == nullptr)
		{
			OutReason = TEXT("StateTree transition outer is null.");
			return false;
		}

		FString IdString;
		if (!TryReadStringFieldStrict(TransitionObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		if (!TryParseGuidString(IdString, OutTransition.ID, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree transition id is invalid: %s"), *OutReason);
			return false;
		}

		FString TriggerName;
		if (!TryReadStringFieldStrict(TransitionObject, TEXT("trigger"), TriggerName, OutReason))
		{
			return false;
		}

		FString CanonicalTriggerName;
		if (!TryParseEnumString<EStateTreeTransitionTrigger>(TriggerName, OutTransition.Trigger, CanonicalTriggerName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree transition trigger is invalid: %s"), *OutReason);
			return false;
		}

		FString PriorityName;
		if (!TryReadStringFieldStrict(TransitionObject, TEXT("priority"), PriorityName, OutReason))
		{
			return false;
		}

		FString CanonicalPriorityName;
		if (!TryParseEnumString<EStateTreeTransitionPriority>(PriorityName, OutTransition.Priority, CanonicalPriorityName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree transition priority is invalid: %s"), *OutReason);
			return false;
		}

		if (!TryReadBoolFieldStrict(TransitionObject, TEXT("transition_enabled"), OutTransition.bTransitionEnabled, OutReason))
		{
			return false;
		}

		if (!TryReadBoolFieldStrict(TransitionObject, TEXT("delay_enabled"), OutTransition.bDelayTransition, OutReason))
		{
			return false;
		}

		double DelayDuration = 0.0;
		if (!TryReadNumberFieldStrict(TransitionObject, TEXT("delay_duration"), DelayDuration, OutReason))
		{
			return false;
		}
		OutTransition.DelayDuration = static_cast<float>(DelayDuration);

		double DelayRandomVariance = 0.0;
		if (!TryReadNumberFieldStrict(TransitionObject, TEXT("delay_random_variance"), DelayRandomVariance, OutReason))
		{
			return false;
		}
		OutTransition.DelayRandomVariance = static_cast<float>(DelayRandomVariance);

		TSharedPtr<FJsonObject> RequiredEventObject;
		if (!TryReadObjectField(TransitionObject, TEXT("required_event"), RequiredEventObject, OutReason))
		{
			return false;
		}

		if (!TryInstantiateStateTreeEventFromCanonical(RequiredEventObject, OutTransition.RequiredEvent, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> StateLinkObject;
		if (!TryReadObjectField(TransitionObject, TEXT("state"), StateLinkObject, OutReason))
		{
			return false;
		}

		if (!TryInstantiateStateTreeStateLinkFromCanonical(StateLinkObject, OutTransition.State, OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* ConditionArray = nullptr;
		if (!TryReadArrayField(TransitionObject, TEXT("conditions"), ConditionArray, OutReason))
		{
			return false;
		}

		if (!TryApplyStateTreeEditorNodeArrayFromCanonical(
			MakeShared<FJsonValueArray>(*ConditionArray),
			EStateTreeEditorNodeSchemaKind::ConditionOnly,
			TEXT("TransitionCondition"),
			Outer,
			OutTransition.Conditions,
			OutReason))
		{
			return false;
		}

		return true;
	}

	bool TryInstantiateStateTreeStateFromCanonical(
		const TSharedPtr<FJsonObject>& StateObject,
		UObject* Outer,
		UStateTreeState* ParentState,
		UStateTreeState*& OutState,
		FString& OutReason)
	{
		OutState = nullptr;
		if (Outer == nullptr)
		{
			OutReason = TEXT("StateTree state outer is null.");
			return false;
		}

		UStateTreeState* NewState = NewObject<UStateTreeState>(Outer, FName(), RF_Transactional);
		if (NewState == nullptr)
		{
			OutReason = TEXT("Unable to allocate the requested StateTree state.");
			return false;
		}

		FString IdString;
		if (!TryReadStringFieldStrict(StateObject, TEXT("id"), IdString, OutReason))
		{
			return false;
		}

		if (!TryParseGuidString(IdString, NewState->ID, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state id is invalid: %s"), *OutReason);
			return false;
		}

		FString StateName;
		if (!TryReadStringFieldStrict(StateObject, TEXT("name"), StateName, OutReason))
		{
			return false;
		}
		NewState->Name = FName(*StateName);

		if (!TryReadStringFieldStrict(StateObject, TEXT("description"), NewState->Description, OutReason))
		{
			return false;
		}

		FString TagString;
		if (!TryReadStringFieldStrict(StateObject, TEXT("tag"), TagString, OutReason))
		{
			return false;
		}

		if (!TryResolveGameplayTagFromString(TagString, NewState->Tag, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state tag is invalid: %s"), *OutReason);
			return false;
		}

		FString TypeName;
		if (!TryReadStringFieldStrict(StateObject, TEXT("type"), TypeName, OutReason))
		{
			return false;
		}

		FString CanonicalTypeName;
		if (!TryParseEnumString<EStateTreeStateType>(TypeName, NewState->Type, CanonicalTypeName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state type is invalid: %s"), *OutReason);
			return false;
		}

		FString SelectionBehaviorName;
		if (!TryReadStringFieldStrict(StateObject, TEXT("selection_behavior"), SelectionBehaviorName, OutReason))
		{
			return false;
		}

		FString CanonicalSelectionBehaviorName;
		if (!TryParseEnumString<EStateTreeStateSelectionBehavior>(SelectionBehaviorName, NewState->SelectionBehavior, CanonicalSelectionBehaviorName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state selection_behavior is invalid: %s"), *OutReason);
			return false;
		}

		FString TasksCompletionName;
		if (!TryReadStringFieldStrict(StateObject, TEXT("tasks_completion"), TasksCompletionName, OutReason))
		{
			return false;
		}

		FString CanonicalTasksCompletionName;
		if (!TryParseEnumString<EStateTreeTaskCompletionType>(TasksCompletionName, NewState->TasksCompletion, CanonicalTasksCompletionName, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree state tasks_completion is invalid: %s"), *OutReason);
			return false;
		}

		if (!TryReadBoolFieldStrict(StateObject, TEXT("enabled"), NewState->bEnabled, OutReason))
		{
			return false;
		}

		double Weight = 0.0;
		if (!TryReadNumberFieldStrict(StateObject, TEXT("weight"), Weight, OutReason))
		{
			return false;
		}
		NewState->Weight = static_cast<float>(Weight);

		if (!TryReadBoolFieldStrict(StateObject, TEXT("has_custom_tick_rate"), NewState->bHasCustomTickRate, OutReason))
		{
			return false;
		}

		double CustomTickRate = 0.0;
		if (!TryReadNumberFieldStrict(StateObject, TEXT("custom_tick_rate"), CustomTickRate, OutReason))
		{
			return false;
		}
		NewState->CustomTickRate = static_cast<float>(CustomTickRate);

		if (!TryReadBoolFieldStrict(StateObject, TEXT("check_prerequisites_when_activating_child_directly"), NewState->bCheckPrerequisitesWhenActivatingChildDirectly, OutReason))
		{
			return false;
		}

		if (!TryReadBoolFieldStrict(StateObject, TEXT("has_required_event_to_enter"), NewState->bHasRequiredEventToEnter, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> ColorObject;
		if (!TryReadObjectField(StateObject, TEXT("color"), ColorObject, OutReason))
		{
			return false;
		}

		FString ColorIdString;
		if (!TryReadStringFieldStrict(ColorObject, TEXT("id"), ColorIdString, OutReason))
		{
			return false;
		}

		FGuid ColorId;
		if (!TryParseGuidString(ColorIdString, ColorId, OutReason, true))
		{
			OutReason = FString::Printf(TEXT("StateTree color id is invalid: %s"), *OutReason);
			return false;
		}
		NewState->ColorRef = FStateTreeEditorColorRef(ColorId);

		FString LinkedAssetPath;
		if (!TryReadStringFieldStrict(StateObject, TEXT("linked_asset"), LinkedAssetPath, OutReason))
		{
			return false;
		}

		NewState->LinkedAsset = nullptr;
		if (!LinkedAssetPath.TrimStartAndEnd().IsEmpty())
		{
			UObject* LoadedLinkedAsset = nullptr;
			if (!TryLoadReferencedObject(LinkedAssetPath, UStateTree::StaticClass(), LoadedLinkedAsset, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree linked_asset is invalid: %s"), *OutReason);
				return false;
			}

			NewState->LinkedAsset = Cast<UStateTree>(LoadedLinkedAsset);
		}

		TSharedPtr<FJsonObject> LinkedSubtreeObject;
		if (!TryReadObjectField(StateObject, TEXT("linked_subtree"), LinkedSubtreeObject, OutReason))
		{
			return false;
		}

		if (!TryInstantiateStateTreeStateLinkFromCanonical(LinkedSubtreeObject, NewState->LinkedSubtree, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> RequiredEventObject;
		if (!TryReadObjectField(StateObject, TEXT("required_event_to_enter"), RequiredEventObject, OutReason))
		{
			return false;
		}

		if (!TryInstantiateStateTreeEventFromCanonical(RequiredEventObject, NewState->RequiredEventToEnter, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> ParametersObject;
		if (!TryReadObjectField(StateObject, TEXT("parameters"), ParametersObject, OutReason))
		{
			return false;
		}

		if (!TryApplyStateTreeParametersFromCanonical(ParametersObject, NewState->Parameters, OutReason))
		{
			return false;
		}

		if (!TryApplyStateTreeEditorNodeArrayFromCanonical(
			MakeShared<FJsonValueArray>(StateObject->GetArrayField(TEXT("enter_conditions"))),
			EStateTreeEditorNodeSchemaKind::ConditionOnly,
			TEXT("EnterCondition"),
			NewState,
			NewState->EnterConditions,
			OutReason))
		{
			return false;
		}

		if (!TryApplyStateTreeEditorNodeArrayFromCanonical(
			MakeShared<FJsonValueArray>(StateObject->GetArrayField(TEXT("tasks"))),
			EStateTreeEditorNodeSchemaKind::TaskOnly,
			TEXT("Task"),
			NewState,
			NewState->Tasks,
			OutReason))
		{
			return false;
		}

		if (!TryApplyStateTreeEditorNodeArrayFromCanonical(
			MakeShared<FJsonValueArray>(StateObject->GetArrayField(TEXT("considerations"))),
			EStateTreeEditorNodeSchemaKind::ConsiderationOnly,
			TEXT("Consideration"),
			NewState,
			NewState->Considerations,
			OutReason))
		{
			return false;
		}

		NewState->SingleTask.Reset();
		const TSharedPtr<FJsonValue>* SingleTaskField = StateObject->Values.Find(TEXT("single_task"));
		if (SingleTaskField == nullptr)
		{
			OutReason = TEXT("StateTree state is missing single_task.");
			return false;
		}

		if ((*SingleTaskField).IsValid() && (*SingleTaskField)->Type == EJson::Object)
		{
			if (!TryInstantiateStateTreeEditorNodeFromCanonical(
				(*SingleTaskField)->AsObject(),
				EStateTreeEditorNodeSchemaKind::TaskOnly,
				NewState,
				NewState->SingleTask,
				OutReason))
			{
				return false;
			}
		}
		else if ((*SingleTaskField).IsValid() && (*SingleTaskField)->Type != EJson::Null)
		{
			OutReason = TEXT("StateTree single_task must be an object or null.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* TransitionArray = nullptr;
		if (!TryReadArrayField(StateObject, TEXT("transitions"), TransitionArray, OutReason))
		{
			return false;
		}

		NewState->Transitions.Reset();
		NewState->Transitions.Reserve(TransitionArray->Num());
		for (int32 TransitionIndex = 0; TransitionIndex < TransitionArray->Num(); ++TransitionIndex)
		{
			TSharedPtr<FJsonObject> TransitionObject;
			if (!TryGetJsonObjectValue((*TransitionArray)[TransitionIndex], TransitionObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree transition entry %d is invalid: %s"), TransitionIndex, *OutReason);
				return false;
			}

			FStateTreeTransition NewTransition;
			if (!TryInstantiateStateTreeTransitionFromCanonical(TransitionObject, NewState, NewTransition, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree transition entry %d could not be instantiated: %s"), TransitionIndex, *OutReason);
				return false;
			}

			NewState->Transitions.Add(MoveTemp(NewTransition));
		}

		const TArray<TSharedPtr<FJsonValue>>* ChildArray = nullptr;
		if (!TryReadArrayField(StateObject, TEXT("children"), ChildArray, OutReason))
		{
			return false;
		}

		NewState->Children.Reset();
		NewState->Children.Reserve(ChildArray->Num());
		for (int32 ChildIndex = 0; ChildIndex < ChildArray->Num(); ++ChildIndex)
		{
			TSharedPtr<FJsonObject> ChildObject;
			if (!TryGetJsonObjectValue((*ChildArray)[ChildIndex], ChildObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree child state %d is invalid: %s"), ChildIndex, *OutReason);
				return false;
			}

			UStateTreeState* ChildState = nullptr;
			if (!TryInstantiateStateTreeStateFromCanonical(ChildObject, NewState, NewState, ChildState, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree child state %d could not be instantiated: %s"), ChildIndex, *OutReason);
				return false;
			}

			NewState->Children.Add(ChildState);
		}

		NewState->Parent = ParentState;
		OutState = NewState;
		return true;
	}

	bool TryApplyStateTreeStateArrayFromCanonical(
		UStateTreeEditorData* EditorData,
		const TSharedPtr<FJsonValue>& CanonicalValue,
		FString& OutReason)
	{
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* StateArray = nullptr;
		if (!TryGetJsonArrayValue(CanonicalValue, StateArray, OutReason))
		{
			return false;
		}

		TArray<TObjectPtr<UStateTreeState>> NewRootStates;
		NewRootStates.Reserve(StateArray->Num());

		for (int32 StateIndex = 0; StateIndex < StateArray->Num(); ++StateIndex)
		{
			TSharedPtr<FJsonObject> StateObject;
			if (!TryGetJsonObjectValue((*StateArray)[StateIndex], StateObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree state entry %d is invalid: %s"), StateIndex, *OutReason);
				return false;
			}

			UStateTreeState* NewState = nullptr;
			if (!TryInstantiateStateTreeStateFromCanonical(StateObject, EditorData, nullptr, NewState, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree state entry %d could not be instantiated: %s"), StateIndex, *OutReason);
				return false;
			}

			NewRootStates.Add(NewState);
		}

		EditorData->SubTrees = MoveTemp(NewRootStates);
		EditorData->ReparentStates();
		return true;
	}

	TSharedPtr<FJsonObject> MakeCanonicalInvalidStateTreeDataHandleObject()
	{
		TSharedPtr<FJsonObject> StateHandleObject = MakeShared<FJsonObject>();
		StateHandleObject->SetNumberField(TEXT("index"), INDEX_NONE);
		StateHandleObject->SetBoolField(TEXT("is_valid"), false);
		StateHandleObject->SetStringField(TEXT("description"), TEXT("Invalid"));

		TSharedPtr<FJsonObject> HandleObject = MakeShared<FJsonObject>();
		HandleObject->SetStringField(TEXT("source"), TEXT("None"));
		HandleObject->SetNumberField(TEXT("index"), INDEX_NONE);
		HandleObject->SetObjectField(TEXT("state_handle"), StateHandleObject);
		return HandleObject;
	}

	FString MakePropertyBindingPathKey(const FPropertyBindingPath& Path)
	{
		return FString::Printf(
			TEXT("%s|%s"),
			*Path.GetStructID().ToString(EGuidFormats::DigitsWithHyphensLower),
			*Path.ToString());
	}

	bool TryCanonicalizeStateTreeBindingObject(
		const TSharedPtr<FJsonObject>& InputObject,
		const int32 BindingIndex,
		TSharedPtr<FJsonObject>& OutObject,
		FString& OutReason)
	{
		OutObject.Reset();

		TSharedPtr<FJsonObject> SourcePathObject;
		if (!TryReadObjectField(InputObject, TEXT("source_path"), SourcePathObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalSourcePathObject;
		if (!TryCanonicalizePropertyPathObject(SourcePathObject, CanonicalSourcePathObject, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree binding source_path is invalid: %s"), *OutReason);
			return false;
		}

		TSharedPtr<FJsonObject> TargetPathObject;
		if (!TryReadObjectField(InputObject, TEXT("target_path"), TargetPathObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalTargetPathObject;
		if (!TryCanonicalizePropertyPathObject(TargetPathObject, CanonicalTargetPathObject, OutReason))
		{
			OutReason = FString::Printf(TEXT("StateTree binding target_path is invalid: %s"), *OutReason);
			return false;
		}

		TSharedPtr<FJsonObject> CanonicalHandleObject = MakeCanonicalInvalidStateTreeDataHandleObject();
		if (const TSharedPtr<FJsonValue>* SourceHandleField = InputObject->Values.Find(TEXT("source_data_handle")))
		{
			if (!(*SourceHandleField).IsValid() || (*SourceHandleField)->Type != EJson::Object)
			{
				OutReason = TEXT("StateTree binding source_data_handle must be an object.");
				return false;
			}

			if (!TryCanonicalizeStateTreeDataHandleObject((*SourceHandleField)->AsObject(), CanonicalHandleObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree binding source_data_handle is invalid: %s"), *OutReason);
				return false;
			}
		}

		OutObject = MakeShared<FJsonObject>();
		OutObject->SetNumberField(TEXT("index"), BindingIndex);
		OutObject->SetObjectField(TEXT("source_path"), CanonicalSourcePathObject);
		OutObject->SetObjectField(TEXT("target_path"), CanonicalTargetPathObject);
		OutObject->SetObjectField(TEXT("source_data_handle"), CanonicalHandleObject);
		return true;
	}

	bool TryCanonicalizeStateTreeBindingArray(
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutCanonicalValue.Reset();

		const TArray<TSharedPtr<FJsonValue>>* BindingArray = nullptr;
		if (!TryGetJsonArrayValue(InputValue, BindingArray, OutReason))
		{
			return false;
		}

		TArray<TSharedPtr<FJsonValue>> CanonicalBindings;
		CanonicalBindings.Reserve(BindingArray->Num());

		TSet<FString> SeenTargetPaths;
		for (int32 BindingIndex = 0; BindingIndex < BindingArray->Num(); ++BindingIndex)
		{
			TSharedPtr<FJsonObject> BindingObject;
			if (!TryGetJsonObjectValue((*BindingArray)[BindingIndex], BindingObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d is invalid: %s"), BindingIndex, *OutReason);
				return false;
			}

			TSharedPtr<FJsonObject> CanonicalBindingObject;
			if (!TryCanonicalizeStateTreeBindingObject(BindingObject, BindingIndex, CanonicalBindingObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d is invalid: %s"), BindingIndex, *OutReason);
				return false;
			}

			FPropertyBindingPath TargetPath;
			if (!TryResolvePropertyBindingPathObject(CanonicalBindingObject->GetObjectField(TEXT("target_path")), TargetPath, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d target_path is invalid: %s"), BindingIndex, *OutReason);
				return false;
			}

			const FString TargetKey = MakePropertyBindingPathKey(TargetPath);
			if (SeenTargetPaths.Contains(TargetKey))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d duplicates target path '%s'."), BindingIndex, *TargetPath.ToString());
				return false;
			}

			SeenTargetPaths.Add(TargetKey);
			CanonicalBindings.Add(MakeShared<FJsonValueObject>(CanonicalBindingObject));
		}

		OutCanonicalValue = MakeShared<FJsonValueArray>(CanonicalBindings);
		return true;
	}

	bool HasUnsupportedStateTreePropertyFunctionBindings(const UStateTreeEditorData* EditorData, FString& OutReason)
	{
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return true;
		}

		const TConstArrayView<FStateTreePropertyPathBinding> ExistingBindings = EditorData->EditorBindings.GetBindings();
		for (const FStateTreePropertyPathBinding& Binding : ExistingBindings)
		{
			if (Binding.GetPropertyFunctionNode().IsValid())
			{
				OutReason = FString::Printf(
					TEXT("Exact /bindings does not support StateTree property-function bindings yet. Existing binding target '%s' uses a property-function source that is not fully represented in export_asset_json."),
					*Binding.GetTargetPath().ToString());
				return true;
			}
		}

		return false;
	}

	bool TryApplyStateTreeBindingArrayFromCanonical(
		UStateTreeEditorData* EditorData,
		const TSharedPtr<FJsonValue>& CanonicalValue,
		FString& OutReason)
	{
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		if (HasUnsupportedStateTreePropertyFunctionBindings(EditorData, OutReason))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* BindingArray = nullptr;
		if (!TryGetJsonArrayValue(CanonicalValue, BindingArray, OutReason))
		{
			return false;
		}

		TArray<FStateTreePropertyPathBinding> NewBindings;
		NewBindings.Reserve(BindingArray->Num());

		TSet<FString> SeenTargetPaths;
		for (int32 BindingIndex = 0; BindingIndex < BindingArray->Num(); ++BindingIndex)
		{
			TSharedPtr<FJsonObject> BindingObject;
			if (!TryGetJsonObjectValue((*BindingArray)[BindingIndex], BindingObject, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d is invalid: %s"), BindingIndex, *OutReason);
				return false;
			}

			FPropertyBindingPath SourcePath;
			if (!TryResolvePropertyBindingPathObject(BindingObject->GetObjectField(TEXT("source_path")), SourcePath, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d source_path is invalid: %s"), BindingIndex, *OutReason);
				return false;
			}

			FPropertyBindingPath TargetPath;
			if (!TryResolvePropertyBindingPathObject(BindingObject->GetObjectField(TEXT("target_path")), TargetPath, OutReason))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d target_path is invalid: %s"), BindingIndex, *OutReason);
				return false;
			}

			const auto ValidateStructId = [EditorData, BindingIndex, &OutReason](const FPropertyBindingPath& Path, const TCHAR* Label) -> bool
			{
				TInstancedStruct<FPropertyBindingBindableStructDescriptor> StructDescriptor;
				if (!EditorData->GetBindableStructByID(Path.GetStructID(), StructDescriptor))
				{
					OutReason = FString::Printf(
						TEXT("StateTree binding entry %d references unknown %s struct_id '%s'."),
						BindingIndex,
						Label,
						*Path.GetStructID().ToString(EGuidFormats::DigitsWithHyphensLower));
					return false;
				}

				if (const FStateTreeBindableStructDesc* StateTreeDescriptor = StructDescriptor.GetPtr<FStateTreeBindableStructDesc>())
				{
					if (StateTreeDescriptor->DataSource == EStateTreeBindableStructSource::PropertyFunction)
					{
						OutReason = FString::Printf(
							TEXT("StateTree binding entry %d references a %s property-function source/target that exact /bindings does not support yet."),
							BindingIndex,
							Label);
						return false;
					}
				}

				FPropertyBindingDataView DataView;
				if (EditorData->GetBindingDataViewByID(Path.GetStructID(), DataView))
				{
					FPropertyBindingPath ValidationPath = Path;
					if (!ValidationPath.UpdateSegmentsFromValue(DataView))
					{
						OutReason = FString::Printf(
							TEXT("StateTree binding entry %d %s path '%s' is not valid for struct_id '%s'."),
							BindingIndex,
							Label,
							*Path.ToString(),
							*Path.GetStructID().ToString(EGuidFormats::DigitsWithHyphensLower));
						return false;
					}
				}

				return true;
			};

			if (!ValidateStructId(SourcePath, TEXT("source")) || !ValidateStructId(TargetPath, TEXT("target")))
			{
				return false;
			}

			const FString TargetKey = MakePropertyBindingPathKey(TargetPath);
			if (SeenTargetPaths.Contains(TargetKey))
			{
				OutReason = FString::Printf(TEXT("StateTree binding entry %d duplicates target path '%s'."), BindingIndex, *TargetPath.ToString());
				return false;
			}

			SeenTargetPaths.Add(TargetKey);
			NewBindings.Emplace(SourcePath, TargetPath);
		}

		FStateTreeEditorPropertyBindings* PropertyBindings = EditorData->GetPropertyEditorBindings();
		if (PropertyBindings == nullptr)
		{
			OutReason = TEXT("StateTree property binding collection is unavailable.");
			return false;
		}

		PropertyBindings->RemoveBindings([](FPropertyBindingBinding&)
		{
			return true;
		});
		PropertyBindings->Reset();

		for (FStateTreePropertyPathBinding& NewBinding : NewBindings)
		{
			PropertyBindings->AddStateTreeBinding(MoveTemp(NewBinding));
		}

		return true;
	}

	bool TryCanonicalizeStateTreeStructureValue(
		const FResolvedStateTreeBinding& Binding,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		switch (Binding.TargetKind)
		{
		case EStateTreeResolvedTargetKind::EvaluatorStructure:
			return TryCanonicalizeStateTreeEditorNodeArray(InputValue, EStateTreeEditorNodeSchemaKind::EvaluatorOnly, TEXT("Evaluator"), OutCanonicalValue, OutReason);

		case EStateTreeResolvedTargetKind::GlobalTaskStructure:
			return TryCanonicalizeStateTreeEditorNodeArray(InputValue, EStateTreeEditorNodeSchemaKind::TaskOnly, TEXT("GlobalTask"), OutCanonicalValue, OutReason);

		case EStateTreeResolvedTargetKind::BindingStructure:
			return TryCanonicalizeStateTreeBindingArray(InputValue, OutCanonicalValue, OutReason);

		case EStateTreeResolvedTargetKind::StateStructure:
			return TryCanonicalizeStateTreeStateArray(InputValue, OutCanonicalValue, OutReason);

		default:
			OutReason = TEXT("StateTree structure helper received a non-structure route.");
			return false;
		}
	}

	bool TryApplyStateTreeStructureValue(
		UStateTreeEditorData* EditorData,
		const FResolvedStateTreeBinding& Binding,
		const TSharedPtr<FJsonValue>& CanonicalValue,
		FString& OutReason)
	{
		if (EditorData == nullptr)
		{
			OutReason = TEXT("StateTree editor data is unavailable.");
			return false;
		}

		switch (Binding.TargetKind)
		{
		case EStateTreeResolvedTargetKind::EvaluatorStructure:
			return TryApplyStateTreeEditorNodeArrayFromCanonical(
				CanonicalValue,
				EStateTreeEditorNodeSchemaKind::EvaluatorOnly,
				TEXT("Evaluator"),
				EditorData,
				EditorData->Evaluators,
				OutReason);

		case EStateTreeResolvedTargetKind::GlobalTaskStructure:
			return TryApplyStateTreeEditorNodeArrayFromCanonical(
				CanonicalValue,
				EStateTreeEditorNodeSchemaKind::TaskOnly,
				TEXT("GlobalTask"),
				EditorData,
				EditorData->GlobalTasks,
				OutReason);

		case EStateTreeResolvedTargetKind::BindingStructure:
			return TryApplyStateTreeBindingArrayFromCanonical(EditorData, CanonicalValue, OutReason);

		case EStateTreeResolvedTargetKind::StateStructure:
			return TryApplyStateTreeStateArrayFromCanonical(EditorData, CanonicalValue, OutReason);

		default:
			OutReason = TEXT("StateTree structure apply helper received a non-structure route.");
			return false;
		}
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UStateTree* StateTree,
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
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, StateTree, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantStateTreePatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, StateTree, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantStateTreePatchStep& Step : PatchSteps)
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

		if (bDryRun)
		{
			OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not compile StateTree assets."));
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save StateTree assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective StateTree changes were planned."));
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective StateTree changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(StateTree, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoCompile)
		{
			FUnrealAssistantCommandError CompileError;
			if (!TryCompileStateTree(AssetData, StateTree, OutResult.CompileResult, CompileError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(CompileError));
				return false;
			}
		}
		else
		{
			OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("StateTree auto-compile is disabled in settings."));
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(StateTree, TEXT("StateTree"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("StateTree auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, StateTree, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live StateTree result differs from the dry-run preview snapshot after compile/save."));
		}

		return true;
	}
}

bool FUnrealAssistantStateTreeWriter::ExecutePatch(
	const FAssetData& AssetData,
	UStateTree* StateTree,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecutePatchInternal(AssetData, StateTree, PatchOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
}
