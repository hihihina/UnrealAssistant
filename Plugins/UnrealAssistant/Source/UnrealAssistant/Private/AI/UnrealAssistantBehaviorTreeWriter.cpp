#include "AI/UnrealAssistantBehaviorTreeWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTreeGraph.h"
#include "BehaviorTreeGraphNode_Root.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "JsonObjectConverter.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* BehaviorTreePatchHint = TEXT("Use export_asset_json first and patch /blackboard/asset_path or existing /tree/.../properties/<field> and /root_decorators/<decorator>/properties/<field> routes.");

	enum class EBehaviorTreeResolvedTargetKind : uint8
	{
		BlackboardAsset,
		NodeProperty
	};

	struct FResolvedBehaviorTreeBinding
	{
		EBehaviorTreeResolvedTargetKind TargetKind = EBehaviorTreeResolvedTargetKind::BlackboardAsset;
		FString RoutePath;
		TArray<FString> SnapshotContainerTokens;
		FString NodeObjectPath;
		FString PropertyName;
		FProperty* Property = nullptr;
		UBTNode* Node = nullptr;
	};

	struct FUnrealAssistantBehaviorTreePatchStep
	{
		FResolvedBehaviorTreeBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TObjectPtr<UBlackboardData> NewBlackboard = nullptr;
		FString BlackboardClassPath;
		int32 LocalKeyCount = 0;
		int32 TotalKeyCount = 0;
		int32 FirstLocalKeyId = INDEX_NONE;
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
		const FString& Hint = BehaviorTreePatchHint)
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

	FString GetStableObjectReference(UObject* Object)
	{
		if (Object == nullptr)
		{
			return FString();
		}

		return Object->IsAsset() ? Object->GetOutermost()->GetName() : Object->GetPathName();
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

	bool TryResolveAssetData(const FString& AssetPath, FAssetData& OutAssetData, FString& OutReason)
	{
		OutAssetData = {};
		if (AssetPath.IsEmpty())
		{
			OutReason = TEXT("Asset path is empty.");
			return false;
		}

		FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

		auto TryResolveObjectPath = [&AssetRegistry, &OutAssetData](const FString& ObjectPath) -> bool
		{
			const FSoftObjectPath SoftObjectPath(ObjectPath);
			if (!SoftObjectPath.IsValid())
			{
				return false;
			}

			OutAssetData = AssetRegistry.GetAssetByObjectPath(SoftObjectPath);
			return OutAssetData.IsValid();
		};

		if (AssetPath.Contains(TEXT(".")) && TryResolveObjectPath(AssetPath))
		{
			return true;
		}

		if (FPackageName::IsValidLongPackageName(AssetPath))
		{
			TArray<FAssetData> PackageAssets;
			if (AssetRegistry.GetAssetsByPackageName(*AssetPath, PackageAssets) && !PackageAssets.IsEmpty())
			{
				Algo::Sort(PackageAssets, [](const FAssetData& Left, const FAssetData& Right)
				{
					return Left.GetObjectPathString() < Right.GetObjectPathString();
				});
				OutAssetData = PackageAssets[0];
				return true;
			}

			const FString AssetName = FPackageName::GetLongPackageAssetName(AssetPath);
			if (!AssetName.IsEmpty())
			{
				const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *AssetPath, *AssetName);
				if (TryResolveObjectPath(ObjectPath))
				{
					return true;
				}
			}
		}

		OutReason = FString::Printf(TEXT("Unable to resolve asset '%s' from the Asset Registry."), *AssetPath);
		return false;
	}

	bool TryResolveBlackboardValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		UBlackboardData*& OutBlackboardData,
		FString& OutReason)
	{
		OutCanonicalValue = MakeShared<FJsonValueString>(FString());
		OutBlackboardData = nullptr;

		FString ReferencePath;
		bool bExplicitNull = false;
		if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
		{
			return false;
		}

		if (bExplicitNull || ReferencePath.IsEmpty())
		{
			return true;
		}

		FAssetData BlackboardAssetData;
		if (!TryResolveAssetData(ReferencePath, BlackboardAssetData, OutReason))
		{
			return false;
		}

		OutBlackboardData = Cast<UBlackboardData>(BlackboardAssetData.GetAsset());
		if (OutBlackboardData == nullptr)
		{
			OutReason = FString::Printf(TEXT("Asset '%s' is not a BlackboardData asset."), *ReferencePath);
			return false;
		}

		OutCanonicalValue = MakeShared<FJsonValueString>(BlackboardAssetData.PackageName.ToString());
		return true;
	}

	void AddBehaviorTreeNodeToMap(UBTNode* Node, TMap<FString, UBTNode*>& OutNodeMap)
	{
		if (Node == nullptr)
		{
			return;
		}

		OutNodeMap.FindOrAdd(Node->GetPathName(), Node);

		if (UBTCompositeNode* CompositeNode = Cast<UBTCompositeNode>(Node))
		{
			for (const TObjectPtr<UBTService>& Service : CompositeNode->Services)
			{
				AddBehaviorTreeNodeToMap(Service, OutNodeMap);
			}

			for (const FBTCompositeChild& Child : CompositeNode->Children)
			{
				for (const TObjectPtr<UBTDecorator>& Decorator : Child.Decorators)
				{
					AddBehaviorTreeNodeToMap(Decorator, OutNodeMap);
				}

				if (Child.ChildComposite != nullptr)
				{
					AddBehaviorTreeNodeToMap(Child.ChildComposite, OutNodeMap);
				}
				else if (Child.ChildTask != nullptr)
				{
					AddBehaviorTreeNodeToMap(Child.ChildTask, OutNodeMap);
				}
			}
		}
		else if (UBTTaskNode* TaskNode = Cast<UBTTaskNode>(Node))
		{
			for (const TObjectPtr<UBTService>& Service : TaskNode->Services)
			{
				AddBehaviorTreeNodeToMap(Service, OutNodeMap);
			}
		}
	}

	void BuildBehaviorTreeNodeMap(UBehaviorTree* BehaviorTree, TMap<FString, UBTNode*>& OutNodeMap)
	{
		OutNodeMap.Reset();
		if (BehaviorTree == nullptr)
		{
			return;
		}

		for (const TObjectPtr<UBTDecorator>& RootDecorator : BehaviorTree->RootDecorators)
		{
			AddBehaviorTreeNodeToMap(RootDecorator, OutNodeMap);
		}

		AddBehaviorTreeNodeToMap(BehaviorTree->RootNode, OutNodeMap);
	}

	bool TryGetObjectField(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& FieldName,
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

	bool TryResolveArrayEntry(
		const TArray<TSharedPtr<FJsonValue>>& ArrayValue,
		const FString& SelectorToken,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		const FString Selector = DecodeJsonPointerToken(SelectorToken);
		if (Selector.IsNumeric())
		{
			const int32 Index = FCString::Atoi(*Selector);
			if (!ArrayValue.IsValidIndex(Index))
			{
				OutReason = FString::Printf(TEXT("Array index '%s' is out of range."), *Selector);
				return false;
			}

			OutValue = ArrayValue[Index];
			return true;
		}

		for (const TSharedPtr<FJsonValue>& EntryValue : ArrayValue)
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

			FString StringFieldValue;
			if ((EntryObject->TryGetStringField(TEXT("name"), StringFieldValue) && StringFieldValue.Equals(Selector, ESearchCase::CaseSensitive)) ||
				(EntryObject->TryGetStringField(TEXT("node_name"), StringFieldValue) && StringFieldValue.Equals(Selector, ESearchCase::CaseSensitive)) ||
				(EntryObject->TryGetStringField(TEXT("object_path"), StringFieldValue) && StringFieldValue.Equals(Selector, ESearchCase::CaseSensitive)))
			{
				OutValue = EntryValue;
				return true;
			}

			int32 IntegerFieldValue = INDEX_NONE;
			if ((EntryObject->TryGetNumberField(TEXT("execution_index"), IntegerFieldValue) && FString::FromInt(IntegerFieldValue).Equals(Selector, ESearchCase::CaseSensitive)) ||
				(EntryObject->TryGetNumberField(TEXT("child_index"), IntegerFieldValue) && FString::FromInt(IntegerFieldValue).Equals(Selector, ESearchCase::CaseSensitive)))
			{
				OutValue = EntryValue;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Array selector '%s' did not match any exported entry."), *Selector);
		return false;
	}

	bool TryTraverseSnapshotValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FString>& Tokens,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue = MakeShared<FJsonValueObject>(Snapshot);
		for (const FString& RawToken : Tokens)
		{
			if (!OutValue.IsValid())
			{
				OutReason = TEXT("Encountered an invalid JSON value while resolving the route.");
				return false;
			}

			const FString Token = DecodeJsonPointerToken(RawToken);
			if (OutValue->Type == EJson::Object)
			{
				const TSharedPtr<FJsonObject> ObjectValue = OutValue->AsObject();
				const TSharedPtr<FJsonValue>* NextValue = ObjectValue.IsValid() ? ObjectValue->Values.Find(Token) : nullptr;
				if (NextValue == nullptr || !NextValue->IsValid())
				{
					OutReason = FString::Printf(TEXT("Snapshot field '%s' was not found while resolving the route."), *Token);
					return false;
				}

				OutValue = *NextValue;
				continue;
			}

			if (OutValue->Type == EJson::Array)
			{
				TSharedPtr<FJsonValue> NextValue;
				if (!TryResolveArrayEntry(OutValue->AsArray(), Token, NextValue, OutReason))
				{
					return false;
				}

				OutValue = NextValue;
				continue;
			}

			OutReason = FString::Printf(TEXT("Route token '%s' entered a non-container JSON value."), *Token);
			return false;
		}

		return true;
	}

	bool TryResolveNodeObjectFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FString>& ContainerTokens,
		TSharedPtr<FJsonObject>& OutNodeObject,
		FString& OutReason)
	{
		TSharedPtr<FJsonValue> NodeValue;
		if (!TryTraverseSnapshotValue(Snapshot, ContainerTokens, NodeValue, OutReason))
		{
			return false;
		}

		if (!NodeValue.IsValid() || NodeValue->Type != EJson::Object)
		{
			OutReason = TEXT("The resolved BehaviorTree route does not point to an exported node object.");
			return false;
		}

		OutNodeObject = NodeValue->AsObject();
		if (!OutNodeObject.IsValid())
		{
			OutReason = TEXT("The resolved BehaviorTree node object is invalid.");
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonObject> GetBlackboardObject(const TSharedPtr<FJsonObject>& Snapshot)
	{
		if (!Snapshot.IsValid())
		{
			return nullptr;
		}

		const TSharedPtr<FJsonObject>* BlackboardObject = nullptr;
		if (Snapshot->TryGetObjectField(TEXT("blackboard"), BlackboardObject) && BlackboardObject != nullptr)
		{
			return *BlackboardObject;
		}

		return nullptr;
	}

	TSharedPtr<FJsonValue> GetCurrentRouteValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedBehaviorTreeBinding& Binding)
	{
		if (Binding.TargetKind == EBehaviorTreeResolvedTargetKind::BlackboardAsset)
		{
			const TSharedPtr<FJsonObject> BlackboardObject = GetBlackboardObject(Snapshot);
			if (!BlackboardObject.IsValid())
			{
				return MakeShared<FJsonValueString>(FString());
			}

			FString AssetPath;
			return BlackboardObject->TryGetStringField(TEXT("asset_path"), AssetPath)
				? MakeShared<FJsonValueString>(AssetPath)
				: MakeShared<FJsonValueString>(FString());
		}

		FString ResolveReason;
		TSharedPtr<FJsonObject> NodeObject;
		if (!TryResolveNodeObjectFromSnapshot(Snapshot, Binding.SnapshotContainerTokens, NodeObject, ResolveReason))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> PropertiesObject;
		if (!TryGetObjectField(NodeObject, TEXT("properties"), PropertiesObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* FieldValue = PropertiesObject->Values.Find(Binding.PropertyName);
		return FieldValue != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*FieldValue) : MakeShared<FJsonValueNull>();
	}

	bool TryCanonicalizePropertyValue(
		FProperty* Property,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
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

			double NumericValue = 0.0;
			if (!TryReadNumber(InputValue, NumericValue))
			{
				OutReason = TEXT("Expected a numeric uint8-compatible value.");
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
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UClass* LoadedClass = nullptr;
			if (!TryLoadReferencedClass(ReferencePath, ClassProperty->MetaClass, LoadedClass, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(LoadedClass != nullptr ? LoadedClass->GetPathName() : FString());
			return true;
		}

		if (const FSoftClassProperty* SoftClassProperty = CastField<FSoftClassProperty>(Property))
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
			{
				return false;
			}

			if (bExplicitNull || ReferencePath.IsEmpty())
			{
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UClass* LoadedClass = nullptr;
			if (!TryLoadReferencedClass(ReferencePath, SoftClassProperty->MetaClass, LoadedClass, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(LoadedClass != nullptr ? LoadedClass->GetPathName() : FString());
			return true;
		}

		if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
			{
				return false;
			}

			if (bExplicitNull || ReferencePath.IsEmpty())
			{
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UObject* LoadedObject = nullptr;
			if (!TryLoadReferencedObject(ReferencePath, SoftObjectProperty->PropertyClass, LoadedObject, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(GetStableObjectReference(LoadedObject));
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
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UObject* LoadedObject = nullptr;
			if (!TryLoadReferencedObject(ReferencePath, ObjectProperty->PropertyClass, LoadedObject, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(GetStableObjectReference(LoadedObject));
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

		OutValue = FJsonObjectConverter::UPropertyToJsonValue(Property, Buffer.GetData(), 0, 0);
		Property->DestroyValue(Buffer.GetData());
		if (!OutValue.IsValid())
		{
			OutReason = FString::Printf(TEXT("Unable to canonicalize property '%s' to JSON."), *Property->GetName());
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

			ByteProperty->SetPropertyValue(ValuePtr, static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(CanonicalValue->AsNumber()), 0, 255)));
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

		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			UClass* LoadedClass = nullptr;
			if (!CanonicalValue->AsString().IsEmpty())
			{
				if (!TryLoadReferencedClass(CanonicalValue->AsString(), ClassProperty->MetaClass, LoadedClass, OutReason))
				{
					return false;
				}
			}

			ClassProperty->SetPropertyValue(ValuePtr, LoadedClass);
			return true;
		}

		if (const FSoftClassProperty* SoftClassProperty = CastField<FSoftClassProperty>(Property))
		{
			FText FailReason;
			const bool bSuccess = FJsonObjectConverter::JsonValueToUProperty(
				CanonicalValue,
				const_cast<FSoftClassProperty*>(SoftClassProperty),
				ValuePtr,
				0,
				0,
				false,
				&FailReason);
			if (!bSuccess)
			{
				OutReason = FailReason.IsEmpty() ? FString::Printf(TEXT("Unable to apply soft class property '%s'."), *Property->GetName()) : FailReason.ToString();
				return false;
			}

			return true;
		}

		if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			FText FailReason;
			const bool bSuccess = FJsonObjectConverter::JsonValueToUProperty(
				CanonicalValue,
				const_cast<FSoftObjectProperty*>(SoftObjectProperty),
				ValuePtr,
				0,
				0,
				false,
				&FailReason);
			if (!bSuccess)
			{
				OutReason = FailReason.IsEmpty() ? FString::Printf(TEXT("Unable to apply soft object property '%s'."), *Property->GetName()) : FailReason.ToString();
				return false;
			}

			return true;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			UObject* LoadedObject = nullptr;
			if (!CanonicalValue->AsString().IsEmpty())
			{
				if (!TryLoadReferencedObject(CanonicalValue->AsString(), ObjectProperty->PropertyClass, LoadedObject, OutReason))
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

	bool TryParseBehaviorTreeRoute(
		const FAssetData& AssetData,
		UBehaviorTree* BehaviorTree,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TMap<FString, UBTNode*>& NodeMap,
		const FString& Path,
		FResolvedBehaviorTreeBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);

		if (NormalizedPath.Equals(TEXT("/blackboard/asset_path"), ESearchCase::CaseSensitive))
		{
			OutBinding.TargetKind = EBehaviorTreeResolvedTargetKind::BlackboardAsset;
			OutBinding.RoutePath = NormalizedPath;
			return true;
		}

		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() < 3)
		{
			OutReason = TEXT("BehaviorTree writable routes must be /blackboard/asset_path or end with /properties/<field>.");
			return false;
		}

		if (!Tokens[0].Equals(TEXT("tree"), ESearchCase::CaseSensitive) && !Tokens[0].Equals(TEXT("root_decorators"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("BehaviorTree currently supports /blackboard/asset_path plus existing /tree/.../properties/<field> and /root_decorators/<decorator>/properties/<field> routes.");
			return false;
		}

		if (!Tokens[Tokens.Num() - 2].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("BehaviorTree writable node routes must end with /properties/<field>; topology routes remain layer 2.");
			return false;
		}

		OutBinding.SnapshotContainerTokens = Tokens;
		OutBinding.SnapshotContainerTokens.SetNum(Tokens.Num() - 2);
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = DecodeJsonPointerToken(Tokens.Last());

		TSharedPtr<FJsonObject> NodeObject;
		if (!TryResolveNodeObjectFromSnapshot(BeforeSnapshot, OutBinding.SnapshotContainerTokens, NodeObject, OutReason))
		{
			return false;
		}

		if (!NodeObject->TryGetStringField(TEXT("object_path"), OutBinding.NodeObjectPath) || OutBinding.NodeObjectPath.IsEmpty())
		{
			OutReason = TEXT("Resolved BehaviorTree node snapshot does not contain object_path.");
			return false;
		}

		UBTNode* const* FoundNode = NodeMap.Find(OutBinding.NodeObjectPath);
		if (FoundNode == nullptr || *FoundNode == nullptr)
		{
			OutReason = FString::Printf(TEXT("BehaviorTree node '%s' could not be resolved from the live asset."), *OutBinding.NodeObjectPath);
			return false;
		}

		OutBinding.Node = *FoundNode;
		if (!TryResolveObjectPropertyBinding(OutBinding.Node, OutBinding.PropertyName, OutBinding.Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EBehaviorTreeResolvedTargetKind::NodeProperty;
		return true;
	}

	bool TryApplyPreviewStep(
		const TSharedPtr<FJsonObject>& PreviewSnapshot,
		const FUnrealAssistantBehaviorTreePatchStep& Step,
		FString& OutReason)
	{
		if (Step.Binding.TargetKind == EBehaviorTreeResolvedTargetKind::BlackboardAsset)
		{
			TSharedPtr<FJsonObject> BlackboardObject = GetBlackboardObject(PreviewSnapshot);
			if (!BlackboardObject.IsValid())
			{
				BlackboardObject = MakeShared<FJsonObject>();
				PreviewSnapshot->SetObjectField(TEXT("blackboard"), BlackboardObject);
			}

			const FString CanonicalPath = Step.NewValue.IsValid() ? Step.NewValue->AsString() : FString();
			BlackboardObject->SetStringField(TEXT("asset_path"), CanonicalPath);
			BlackboardObject->SetStringField(TEXT("class"), Step.BlackboardClassPath);
			BlackboardObject->SetNumberField(TEXT("local_key_count"), Step.LocalKeyCount);
			BlackboardObject->SetNumberField(TEXT("total_key_count"), Step.TotalKeyCount);
			BlackboardObject->SetNumberField(TEXT("first_local_key_id"), Step.FirstLocalKeyId);
			return true;
		}

		TSharedPtr<FJsonObject> NodeObject;
		if (!TryResolveNodeObjectFromSnapshot(PreviewSnapshot, Step.Binding.SnapshotContainerTokens, NodeObject, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> PropertiesObject;
		if (!TryGetObjectField(NodeObject, TEXT("properties"), PropertiesObject))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing properties for node route '%s'."), *Step.Binding.RoutePath);
			return false;
		}

		PropertiesObject->SetField(Step.Binding.PropertyName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantBehaviorTreePatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantBehaviorTreePatchStep& Step : Steps)
		{
			if (!TryApplyPreviewStep(OutPreviewSnapshot, Step, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void AddStepIfChanged(TArray<FUnrealAssistantJsonPatchChange>& OutChanges, const FUnrealAssistantBehaviorTreePatchStep& Step)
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
		const TArray<FUnrealAssistantBehaviorTreePatchStep>& Steps,
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot)
	{
		for (const FUnrealAssistantBehaviorTreePatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentRouteValue(ExpectedSnapshot, Step.Binding),
				GetCurrentRouteValue(ActualSnapshot, Step.Binding)))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UBehaviorTree* BehaviorTree,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBehaviorTreePatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TMap<FString, UBTNode*> NodeMap;
		BuildBehaviorTreeNodeMap(BehaviorTree, NodeMap);

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("BehaviorTree route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			FResolvedBehaviorTreeBinding Binding;
			FString ResolveReason;
			if (!TryParseBehaviorTreeRoute(AssetData, BehaviorTree, BeforeSnapshot, NodeMap, Operation.Path, Binding, ResolveReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			UBlackboardData* BlackboardData = nullptr;
			FString CanonicalReason;
			if (Binding.TargetKind == EBehaviorTreeResolvedTargetKind::BlackboardAsset)
			{
				if (!TryResolveBlackboardValue(Operation.Value, CanonicalValue, BlackboardData, CanonicalReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
			}
			else
			{
				if (!TryCanonicalizePropertyValue(Binding.Property, Operation.Value, CanonicalValue, CanonicalReason))
				{
					OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path));
					return false;
				}
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentRouteValue(BeforeSnapshot, Binding);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current BehaviorTree value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantBehaviorTreePatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Binding = Binding;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
			Step.NewBlackboard = BlackboardData;
			Step.BlackboardClassPath = BlackboardData != nullptr ? BlackboardData->GetClass()->GetPathName() : FString();
			Step.LocalKeyCount = BlackboardData != nullptr ? BlackboardData->Keys.Num() : 0;
			Step.TotalKeyCount = BlackboardData != nullptr ? BlackboardData->GetNumKeys() : 0;
			Step.FirstLocalKeyId = BlackboardData != nullptr ? static_cast<int32>(BlackboardData->GetFirstKeyID()) : INDEX_NONE;
		}

		return true;
	}

	void InitializeBehaviorTreeNodeFromAsset(UBTNode* Node, UBehaviorTree* BehaviorTree)
	{
		if (Node == nullptr || BehaviorTree == nullptr)
		{
			return;
		}

		FScopedBTLoggingContext LogContext(Node);
		Node->InitializeFromAsset(*BehaviorTree);

		if (const UBTCompositeNode* CompositeNode = Cast<UBTCompositeNode>(Node))
		{
			for (const TObjectPtr<UBTService>& Service : CompositeNode->Services)
			{
				InitializeBehaviorTreeNodeFromAsset(Service, BehaviorTree);
			}

			for (const FBTCompositeChild& Child : CompositeNode->Children)
			{
				for (const TObjectPtr<UBTDecorator>& Decorator : Child.Decorators)
				{
					InitializeBehaviorTreeNodeFromAsset(Decorator, BehaviorTree);
				}

				if (Child.ChildComposite != nullptr)
				{
					InitializeBehaviorTreeNodeFromAsset(Child.ChildComposite, BehaviorTree);
				}
				else if (Child.ChildTask != nullptr)
				{
					InitializeBehaviorTreeNodeFromAsset(Child.ChildTask, BehaviorTree);
				}
			}
		}
		else if (const UBTTaskNode* TaskNode = Cast<UBTTaskNode>(Node))
		{
			for (const TObjectPtr<UBTService>& Service : TaskNode->Services)
			{
				InitializeBehaviorTreeNodeFromAsset(Service, BehaviorTree);
			}
		}
	}

	bool TrySyncBehaviorTreeGraph(UBehaviorTree* BehaviorTree, UBlackboardData* BlackboardData)
	{
#if WITH_EDITORONLY_DATA
		if (BehaviorTree == nullptr || BehaviorTree->BTGraph == nullptr)
		{
			return false;
		}

		UBehaviorTreeGraph* BehaviorTreeGraph = Cast<UBehaviorTreeGraph>(BehaviorTree->BTGraph);
		if (BehaviorTreeGraph == nullptr)
		{
			return false;
		}

		BehaviorTreeGraph->Modify();
		for (UEdGraphNode* GraphNode : BehaviorTreeGraph->Nodes)
		{
			if (UBehaviorTreeGraphNode_Root* RootNode = Cast<UBehaviorTreeGraphNode_Root>(GraphNode))
			{
				RootNode->Modify();
				RootNode->BlackboardAsset = BlackboardData;
				break;
			}
		}

		BehaviorTreeGraph->UpdateBlackboardChange();
		return true;
#else
		return false;
#endif
	}

	bool TryApplyPatchSteps(UBehaviorTree* BehaviorTree, const TArray<FUnrealAssistantBehaviorTreePatchStep>& Steps, FString& OutReason)
	{
		if (BehaviorTree == nullptr)
		{
			OutReason = TEXT("BehaviorTree is null.");
			return false;
		}

		BehaviorTree->Modify();
		BehaviorTree->PreEditChange(nullptr);

		for (const FUnrealAssistantBehaviorTreePatchStep& Step : Steps)
		{
			if (Step.Binding.TargetKind == EBehaviorTreeResolvedTargetKind::BlackboardAsset)
			{
				BehaviorTree->BlackboardAsset = Step.NewBlackboard;
				const bool bUpdatedGraph = TrySyncBehaviorTreeGraph(BehaviorTree, Step.NewBlackboard);
				if (!bUpdatedGraph)
				{
					for (const TObjectPtr<UBTDecorator>& RootDecorator : BehaviorTree->RootDecorators)
					{
						InitializeBehaviorTreeNodeFromAsset(RootDecorator, BehaviorTree);
					}

					InitializeBehaviorTreeNodeFromAsset(BehaviorTree->RootNode, BehaviorTree);
				}

				continue;
			}

			if (Step.Binding.Node == nullptr)
			{
				OutReason = FString::Printf(TEXT("BehaviorTree node for route '%s' is no longer valid."), *Step.Binding.RoutePath);
				return false;
			}

			FProperty* LiveProperty = nullptr;
			if (!TryResolveObjectPropertyBinding(Step.Binding.Node, Step.Binding.PropertyName, LiveProperty, OutReason))
			{
				return false;
			}

			Step.Binding.Node->Modify();
			FPropertyChangedEvent PropertyChangedEvent(LiveProperty, EPropertyChangeType::ValueSet);
			Step.Binding.Node->PreEditChange(LiveProperty);

			void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(Step.Binding.Node);
			if (!TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
			{
				return false;
			}

			Step.Binding.Node->PostEditChangeProperty(PropertyChangedEvent);
			InitializeBehaviorTreeNodeFromAsset(Step.Binding.Node, BehaviorTree);
		}

		BehaviorTree->PostEditChange();
		BehaviorTree->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UBehaviorTree* BehaviorTree,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BehaviorTree, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBehaviorTreePatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, BehaviorTree, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantBehaviorTreePatchStep& Step : PatchSteps)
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BehaviorTree assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save BehaviorTree assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective BehaviorTree changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(BehaviorTree, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(BehaviorTree, TEXT("BehaviorTree"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("BehaviorTree auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, BehaviorTree, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live BehaviorTree result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantBehaviorTreeWriter::ExecutePatch(
	const FAssetData& AssetData,
	UBehaviorTree* BehaviorTree,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, BehaviorTree, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
