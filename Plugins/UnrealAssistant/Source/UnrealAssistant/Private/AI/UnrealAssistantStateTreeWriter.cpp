#include "AI/UnrealAssistantStateTreeWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "JsonObjectConverter.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "StateTree.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeEditingSubsystem.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeState.h"
#include "StructUtils/PropertyBag.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* StateTreePatchHint = TEXT("Use export_asset_json first and patch existing /parameters, /evaluators, /global_tasks, or /states routes. State hierarchy, binding collection, and link-topology edits remain layer 2.");

	enum class EStateTreeResolvedTargetKind : uint8
	{
		RootParameter,
		StateParameter,
		StateProperty,
		TransitionProperty,
		EditorNodeProperty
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
			if (!TryCanonicalizePropertyValue(Step.Binding.Property, Operation.Value, CanonicalValue, CanonicalReason))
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

		for (const FUnrealAssistantStateTreePatchStep& Step : Steps)
		{
			switch (Step.Binding.TargetKind)
			{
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

		StateTree->MarkPackageDirty();
		return true;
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
