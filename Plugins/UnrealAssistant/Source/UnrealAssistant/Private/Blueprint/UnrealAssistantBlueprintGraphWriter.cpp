#include "Blueprint/UnrealAssistantBlueprintGraphWriter.h"

#include "AssetRegistry/AssetData.h"
#include "BlueprintFunctionNodeSpawner.h"
#include "BlueprintNodeSpawner.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Export/UnrealAssistantAssetExporter.h"
#include "FileHelpers.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Knot.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UnrealType.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"

namespace
{
	constexpr const TCHAR* BlueprintGraphPatchHint = TEXT("Use export_asset_json first and patch supported Blueprint graph routes under /graphs/<graph_family>/<graph_name_or_guid>/...; nested subgraphs are best targeted by graph_guid.");
	constexpr const TCHAR* LinkSeparator = TEXT("->");

	enum class EUnrealAssistantBlueprintGraphTargetKind : uint8
	{
		NodeObject,
		NodePositionX,
		NodePositionY,
		NodeProperty,
		PinDefaultValue,
		PinDefaultObject,
		PinDefaultText,
		Link
	};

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

	enum class EUnrealAssistantBlueprintGraphNodeKind : uint8
	{
		Unknown,
		Comment,
		Knot,
		CustomEvent,
		CallFunction
	};

	struct FUnrealAssistantBlueprintGraphNodeSpec
	{
		FString NodeId;
		EUnrealAssistantBlueprintGraphNodeKind NodeKind = EUnrealAssistantBlueprintGraphNodeKind::Unknown;
		int32 PositionX = 0;
		int32 PositionY = 0;
		int32 Width = 400;
		int32 Height = 160;
		FString Comment;
		FString CustomEventName;
		FString FunctionMemberName;
		FString FunctionMemberParentClass;
	};

	struct FUnrealAssistantBlueprintGraphLinkSpec
	{
		FString SourcePinId;
		FString TargetPinId;
		FString SourceNodeId;
		FString TargetNodeId;
	};

	struct FUnrealAssistantResolvedNodePropertyBinding
	{
		UEdGraphNode* TargetNode = nullptr;
		FProperty* Property = nullptr;
		EUnrealAssistantResolvedValueKind ValueKind = EUnrealAssistantResolvedValueKind::String;
		const UEnum* Enum = nullptr;
	};

	struct FUnrealAssistantBlueprintGraphPatchStep
	{
		FString Op;
		FString Path;
		FString GraphFamily;
		FString GraphKey;
		EUnrealAssistantBlueprintGraphTargetKind TargetKind = EUnrealAssistantBlueprintGraphTargetKind::NodeObject;
		FString NodeId;
		FString PinId;
		FString PropertyName;
		UEdGraph* Graph = nullptr;
		UEdGraphNode* Node = nullptr;
		UEdGraphPin* Pin = nullptr;
		FUnrealAssistantResolvedNodePropertyBinding PropertyBinding;
		FUnrealAssistantBlueprintGraphNodeSpec NodeSpec;
		FUnrealAssistantBlueprintGraphLinkSpec LinkSpec;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		bool bStructuralChange = false;
	};

	bool TryDeserializeJsonObject(const FString& JsonText, TSharedPtr<FJsonObject>& OutJsonObject)
	{
		OutJsonObject.Reset();
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		return FJsonSerializer::Deserialize(Reader, OutJsonObject) && OutJsonObject.IsValid();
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

	bool IsJsonNullValue(const TSharedPtr<FJsonValue>& Value)
	{
		return !Value.IsValid() || Value->Type == EJson::Null || Value->Type == EJson::None;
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

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& Path,
		const FString& Hint = BlueprintGraphPatchHint)
	{
		FUnrealAssistantCommandError Error;
		Error.Code = Code;
		Error.Message = Message;
		Error.AssetPath = AssetPath;
		Error.Path = Path;
		Error.Hint = Hint;
		return Error;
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
			OutError.Message = TEXT("Failed to parse the exported Blueprint graph snapshot JSON.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Check the export_asset_json implementation for invalid JSON output.");
			return false;
		}

		return true;
	}

	TArray<FString> TokenizePatchPath(const FString& Path)
	{
		TArray<FString> Tokens;
		FString NormalizedPath = Path;
		NormalizedPath.TrimStartAndEndInline();
		NormalizedPath.RemoveFromStart(TEXT("/"));
		NormalizedPath.ParseIntoArray(Tokens, TEXT("/"), true);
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

	bool IsSupportedGraphFamily(const FString& GraphFamily)
	{
		return GraphFamily == TEXT("ubergraph_pages") ||
			GraphFamily == TEXT("function_graphs") ||
			GraphFamily == TEXT("delegate_signature_graphs") ||
			GraphFamily == TEXT("macro_graphs");
	}

	bool MatchesGraphKey(const TSharedPtr<FJsonObject>& GraphObject, const FString& GraphKey)
	{
		if (!GraphObject.IsValid())
		{
			return false;
		}

		FString Value;
		return (GraphObject->TryGetStringField(TEXT("name"), Value) && Value == GraphKey) ||
			(GraphObject->TryGetStringField(TEXT("graph_guid"), Value) && Value == GraphKey) ||
			(GraphObject->TryGetStringField(TEXT("object_path"), Value) && Value == GraphKey);
	}

	bool TryFindGraphSnapshotObjectRecursive(
		const TSharedPtr<FJsonObject>& GraphObject,
		const FString& GraphKey,
		TSharedPtr<FJsonObject>& OutGraphObject)
	{
		OutGraphObject.Reset();
		if (!GraphObject.IsValid())
		{
			return false;
		}

		if (MatchesGraphKey(GraphObject, GraphKey))
		{
			OutGraphObject = GraphObject;
			return true;
		}

		const TArray<TSharedPtr<FJsonValue>>* SubgraphsArray = nullptr;
		if (!GraphObject->TryGetArrayField(TEXT("subgraphs"), SubgraphsArray) || SubgraphsArray == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& SubgraphValue : *SubgraphsArray)
		{
			if (!SubgraphValue.IsValid() || SubgraphValue->Type != EJson::Object)
			{
				continue;
			}

			if (TryFindGraphSnapshotObjectRecursive(SubgraphValue->AsObject(), GraphKey, OutGraphObject))
			{
				return true;
			}
		}

		return false;
	}

	bool TryFindGraphSnapshotObject(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& GraphFamily,
		const FString& GraphKey,
		TSharedPtr<FJsonObject>& OutGraphObject)
	{
		OutGraphObject.Reset();

		TSharedPtr<FJsonObject> GraphsObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("graphs"), GraphsObject))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* GraphArray = nullptr;
		if (!GraphsObject->TryGetArrayField(GraphFamily, GraphArray) || GraphArray == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& GraphValue : *GraphArray)
		{
			if (!GraphValue.IsValid() || GraphValue->Type != EJson::Object)
			{
				continue;
			}

			if (TryFindGraphSnapshotObjectRecursive(GraphValue->AsObject(), GraphKey, OutGraphObject))
			{
				return true;
			}
		}

		return false;
	}

	bool TryFindNodeSnapshotObject(
		const TSharedPtr<FJsonObject>& GraphObject,
		const FString& NodeId,
		TSharedPtr<FJsonObject>& OutNodeObject,
		int32* OutNodeIndex = nullptr)
	{
		OutNodeObject.Reset();
		if (OutNodeIndex != nullptr)
		{
			*OutNodeIndex = INDEX_NONE;
		}

		const TArray<TSharedPtr<FJsonValue>>* NodesArray = nullptr;
		if (!GraphObject.IsValid() || !GraphObject->TryGetArrayField(TEXT("nodes"), NodesArray) || NodesArray == nullptr)
		{
			return false;
		}

		for (int32 Index = 0; Index < NodesArray->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& NodeValue = (*NodesArray)[Index];
			if (!NodeValue.IsValid() || NodeValue->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> NodeObject = NodeValue->AsObject();
			FString CandidateId;
			if (NodeObject.IsValid() && NodeObject->TryGetStringField(TEXT("id"), CandidateId) && CandidateId == NodeId)
			{
				OutNodeObject = NodeObject;
				if (OutNodeIndex != nullptr)
				{
					*OutNodeIndex = Index;
				}
				return true;
			}
		}

		return false;
	}

	bool TryFindPinSnapshotObject(
		const TSharedPtr<FJsonObject>& NodeObject,
		const FString& PinId,
		TSharedPtr<FJsonObject>& OutPinObject)
	{
		OutPinObject.Reset();
		const TArray<TSharedPtr<FJsonValue>>* PinsArray = nullptr;
		if (!NodeObject.IsValid() || !NodeObject->TryGetArrayField(TEXT("pins"), PinsArray) || PinsArray == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& PinValue : *PinsArray)
		{
			if (!PinValue.IsValid() || PinValue->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> PinObject = PinValue->AsObject();
			FString CandidateId;
			if (PinObject.IsValid() && PinObject->TryGetStringField(TEXT("id"), CandidateId) && CandidateId == PinId)
			{
				OutPinObject = PinObject;
				return true;
			}
		}

		return false;
	}

	bool TryFindLinkSnapshotObject(
		const TSharedPtr<FJsonObject>& GraphObject,
		const FString& SourcePinId,
		const FString& TargetPinId,
		TSharedPtr<FJsonObject>& OutLinkObject,
		int32* OutLinkIndex = nullptr)
	{
		OutLinkObject.Reset();
		if (OutLinkIndex != nullptr)
		{
			*OutLinkIndex = INDEX_NONE;
		}

		const TArray<TSharedPtr<FJsonValue>>* LinksArray = nullptr;
		if (!GraphObject.IsValid() || !GraphObject->TryGetArrayField(TEXT("links"), LinksArray) || LinksArray == nullptr)
		{
			return false;
		}

		for (int32 Index = 0; Index < LinksArray->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& LinkValue = (*LinksArray)[Index];
			if (!LinkValue.IsValid() || LinkValue->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> LinkObject = LinkValue->AsObject();
			FString CandidateSource;
			FString CandidateTarget;
			if (LinkObject.IsValid() &&
				LinkObject->TryGetStringField(TEXT("source_pin_id"), CandidateSource) &&
				LinkObject->TryGetStringField(TEXT("target_pin_id"), CandidateTarget) &&
				CandidateSource == SourcePinId &&
				CandidateTarget == TargetPinId)
			{
				OutLinkObject = LinkObject;
				if (OutLinkIndex != nullptr)
				{
					*OutLinkIndex = Index;
				}
				return true;
			}
		}

		return false;
	}

	FString GetBlueprintPinDirectionName(EEdGraphPinDirection Direction)
	{
		switch (Direction)
		{
		case EGPD_Input:
			return TEXT("Input");
		case EGPD_Output:
			return TEXT("Output");
		default:
			return LexToString(static_cast<int32>(Direction));
		}
	}

	FString GetBlueprintPinDisplayName(const UEdGraphPin* Pin)
	{
		if (Pin == nullptr)
		{
			return FString();
		}

		const FString FriendlyName = Pin->PinFriendlyName.ToString();
		return FriendlyName.IsEmpty() ? Pin->PinName.ToString() : FriendlyName;
	}

	FString GetBlueprintNodeId(const UEdGraphNode* Node)
	{
		if (Node == nullptr)
		{
			return FString();
		}

		return Node->NodeGuid.IsValid() ? Node->NodeGuid.ToString(EGuidFormats::DigitsWithHyphensLower) : Node->GetPathName();
	}

	FString GetBlueprintPinId(const UEdGraphNode* Node, const UEdGraphPin* Pin, int32 PinIndex)
	{
		if (Pin == nullptr)
		{
			return FString();
		}

		if (Pin->PersistentGuid.IsValid())
		{
			return Pin->PersistentGuid.ToString(EGuidFormats::DigitsWithHyphensLower);
		}

		return FString::Printf(
			TEXT("%s:%s:%s:%d"),
			*GetBlueprintNodeId(Node),
			*GetBlueprintPinDirectionName(Pin->Direction),
			*GetBlueprintPinDisplayName(Pin),
			PinIndex);
	}

	FString ExtractNodeIdFromPinId(const FString& PinId)
	{
		FString LeftPart;
		if (PinId.Split(TEXT(":"), &LeftPart, nullptr))
		{
			return LeftPart;
		}

		return FString();
	}

	FString BuildGraphNodePath(const FString& GraphFamily, const FString& GraphKey, const FString& NodeId)
	{
		return FString::Printf(TEXT("/graphs/%s/%s/nodes/%s"), *GraphFamily, *GraphKey, *NodeId);
	}

	FString BuildGraphLinkPath(const FString& GraphFamily, const FString& GraphKey, const FString& SourcePinId, const FString& TargetPinId)
	{
		return FString::Printf(TEXT("/graphs/%s/%s/links/%s%s%s"), *GraphFamily, *GraphKey, *SourcePinId, LinkSeparator, *TargetPinId);
	}

	bool TrySplitLinkPathToken(const FString& LinkToken, FString& OutSourcePinId, FString& OutTargetPinId)
	{
		OutSourcePinId.Reset();
		OutTargetPinId.Reset();
		return LinkToken.Split(LinkSeparator, &OutSourcePinId, &OutTargetPinId) && !OutSourcePinId.IsEmpty() && !OutTargetPinId.IsEmpty();
	}

	bool TryGetLiveGraphsForFamily(UBlueprint* Blueprint, const FString& GraphFamily, TArray<UEdGraph*>& OutGraphs)
	{
		OutGraphs.Reset();
		if (Blueprint == nullptr)
		{
			return false;
		}

		auto AppendGraphs = [&OutGraphs](const TArray<TObjectPtr<UEdGraph>>& InGraphs)
		{
			for (const TObjectPtr<UEdGraph>& Graph : InGraphs)
			{
				if (Graph != nullptr)
				{
					OutGraphs.Add(Graph.Get());
				}
			}
		};

		if (GraphFamily == TEXT("ubergraph_pages"))
		{
			AppendGraphs(Blueprint->UbergraphPages);
			return true;
		}
		if (GraphFamily == TEXT("function_graphs"))
		{
			AppendGraphs(Blueprint->FunctionGraphs);
			return true;
		}
		if (GraphFamily == TEXT("delegate_signature_graphs"))
		{
			AppendGraphs(Blueprint->DelegateSignatureGraphs);
			return true;
		}
		if (GraphFamily == TEXT("macro_graphs"))
		{
			AppendGraphs(Blueprint->MacroGraphs);
			return true;
		}

		return false;
	}

	bool TryResolveGraph(UBlueprint* Blueprint, const FString& GraphFamily, const FString& GraphKey, UEdGraph*& OutGraph, FString& OutReason)
	{
		OutGraph = nullptr;

		TArray<UEdGraph*> Graphs;
		if (!TryGetLiveGraphsForFamily(Blueprint, GraphFamily, Graphs))
		{
			OutReason = FString::Printf(TEXT("Graph family '%s' is not supported."), *GraphFamily);
			return false;
		}

		TFunction<bool(UEdGraph*)> TryResolveGraphRecursive;
		TryResolveGraphRecursive = [&TryResolveGraphRecursive, &GraphKey, &OutGraph](UEdGraph* Graph) -> bool
		{
			if (Graph == nullptr)
			{
				return false;
			}

			const FString GraphGuid = Graph->GraphGuid.ToString(EGuidFormats::DigitsWithHyphensLower);
			if (Graph->GetName() == GraphKey || GraphGuid == GraphKey || Graph->GetPathName() == GraphKey)
			{
				OutGraph = Graph;
				return true;
			}

			for (UEdGraph* Subgraph : Graph->SubGraphs)
			{
				if (TryResolveGraphRecursive(Subgraph))
				{
					return true;
				}
			}

			return false;
		};

		for (UEdGraph* Graph : Graphs)
		{
			if (TryResolveGraphRecursive(Graph))
			{
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Graph '%s' was not found under '%s'. Use the exported graph_guid for nested subgraphs."), *GraphKey, *GraphFamily);
		return false;
	}

	bool TryResolveNode(UEdGraph* Graph, const FString& NodeId, UEdGraphNode*& OutNode, FString& OutReason)
	{
		OutNode = nullptr;
		if (Graph == nullptr)
		{
			OutReason = TEXT("Graph is null.");
			return false;
		}

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node != nullptr && GetBlueprintNodeId(Node) == NodeId)
			{
				OutNode = Node;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Node '%s' was not found in graph '%s'."), *NodeId, *Graph->GetName());
		return false;
	}

	bool TryResolvePin(UEdGraphNode* Node, const FString& PinId, UEdGraphPin*& OutPin, FString& OutReason)
	{
		OutPin = nullptr;
		if (Node == nullptr)
		{
			OutReason = TEXT("Node is null.");
			return false;
		}

		for (int32 Index = 0; Index < Node->Pins.Num(); ++Index)
		{
			UEdGraphPin* Pin = Node->Pins[Index];
			if (Pin != nullptr && GetBlueprintPinId(Node, Pin, Index) == PinId)
			{
				OutPin = Pin;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Pin '%s' was not found on node '%s'."), *PinId, *GetBlueprintNodeId(Node));
		return false;
	}

	bool TryResolveGraphPin(UEdGraph* Graph, const FString& PinId, UEdGraphNode*& OutNode, UEdGraphPin*& OutPin, FString& OutReason)
	{
		OutNode = nullptr;
		OutPin = nullptr;

		const FString NodeId = ExtractNodeIdFromPinId(PinId);
		if (NodeId.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("Pin id '%s' does not encode a node id."), *PinId);
			return false;
		}

		if (!TryResolveNode(Graph, NodeId, OutNode, OutReason))
		{
			return false;
		}

		return TryResolvePin(OutNode, PinId, OutPin, OutReason);
	}

	bool TryGetJsonNumberField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, int32& OutValue)
	{
		double Number = 0.0;
		if (!Object.IsValid() || !Object->TryGetNumberField(FieldName, Number))
		{
			return false;
		}

		OutValue = FMath::RoundToInt(Number);
		return true;
	}

	EUnrealAssistantBlueprintGraphNodeKind ResolveNodeKindFromStrings(
		const FString& NodeType,
		const FString& SemanticType,
		const FString& ClassPath)
	{
		if (NodeType.Equals(TEXT("Comment"), ESearchCase::IgnoreCase) ||
			SemanticType.Equals(TEXT("EdGraphNode_Comment"), ESearchCase::IgnoreCase) ||
			ClassPath.Equals(TEXT("/Script/UnrealEd.EdGraphNode_Comment"), ESearchCase::IgnoreCase))
		{
			return EUnrealAssistantBlueprintGraphNodeKind::Comment;
		}

		if (NodeType.Equals(TEXT("Knot"), ESearchCase::IgnoreCase) ||
			SemanticType.Equals(TEXT("Knot"), ESearchCase::IgnoreCase) ||
			ClassPath.Equals(TEXT("/Script/BlueprintGraph.K2Node_Knot"), ESearchCase::IgnoreCase))
		{
			return EUnrealAssistantBlueprintGraphNodeKind::Knot;
		}

		if (NodeType.Equals(TEXT("CustomEvent"), ESearchCase::IgnoreCase) ||
			SemanticType.Equals(TEXT("CustomEvent"), ESearchCase::IgnoreCase) ||
			ClassPath.Equals(TEXT("/Script/BlueprintGraph.K2Node_CustomEvent"), ESearchCase::IgnoreCase))
		{
			return EUnrealAssistantBlueprintGraphNodeKind::CustomEvent;
		}

		if (NodeType.Equals(TEXT("CallFunction"), ESearchCase::IgnoreCase) ||
			SemanticType.Equals(TEXT("CallFunction"), ESearchCase::IgnoreCase) ||
			ClassPath.Equals(TEXT("/Script/BlueprintGraph.K2Node_CallFunction"), ESearchCase::IgnoreCase))
		{
			return EUnrealAssistantBlueprintGraphNodeKind::CallFunction;
		}

		return EUnrealAssistantBlueprintGraphNodeKind::Unknown;
	}

	FString GetNodeKindName(EUnrealAssistantBlueprintGraphNodeKind NodeKind)
	{
		switch (NodeKind)
		{
		case EUnrealAssistantBlueprintGraphNodeKind::Comment:
			return TEXT("Comment");
		case EUnrealAssistantBlueprintGraphNodeKind::Knot:
			return TEXT("Knot");
		case EUnrealAssistantBlueprintGraphNodeKind::CustomEvent:
			return TEXT("CustomEvent");
		case EUnrealAssistantBlueprintGraphNodeKind::CallFunction:
			return TEXT("CallFunction");
		default:
			return TEXT("Unknown");
		}
	}

	FString GetNodeClassPath(EUnrealAssistantBlueprintGraphNodeKind NodeKind)
	{
		switch (NodeKind)
		{
		case EUnrealAssistantBlueprintGraphNodeKind::Comment:
			return TEXT("/Script/UnrealEd.EdGraphNode_Comment");
		case EUnrealAssistantBlueprintGraphNodeKind::Knot:
			return TEXT("/Script/BlueprintGraph.K2Node_Knot");
		case EUnrealAssistantBlueprintGraphNodeKind::CustomEvent:
			return TEXT("/Script/BlueprintGraph.K2Node_CustomEvent");
		case EUnrealAssistantBlueprintGraphNodeKind::CallFunction:
			return TEXT("/Script/BlueprintGraph.K2Node_CallFunction");
		default:
			return FString();
		}
	}

	TSharedPtr<FJsonObject> BuildNodePreviewObject(const FUnrealAssistantBlueprintGraphNodeSpec& Spec)
	{
		TSharedPtr<FJsonObject> NodeObject = MakeShared<FJsonObject>();
		NodeObject->SetStringField(TEXT("id"), Spec.NodeId);
		NodeObject->SetStringField(TEXT("semantic_type"), GetNodeKindName(Spec.NodeKind));
		NodeObject->SetStringField(TEXT("class"), GetNodeClassPath(Spec.NodeKind));

		TSharedPtr<FJsonObject> PositionObject = MakeShared<FJsonObject>();
		PositionObject->SetNumberField(TEXT("x"), Spec.PositionX);
		PositionObject->SetNumberField(TEXT("y"), Spec.PositionY);
		NodeObject->SetObjectField(TEXT("position"), PositionObject);

		TSharedPtr<FJsonObject> SizeObject = MakeShared<FJsonObject>();
		SizeObject->SetNumberField(TEXT("width"), Spec.Width);
		SizeObject->SetNumberField(TEXT("height"), Spec.Height);
		NodeObject->SetObjectField(TEXT("size"), SizeObject);

		NodeObject->SetObjectField(TEXT("properties"), MakeShared<FJsonObject>());
		NodeObject->SetArrayField(TEXT("pins"), TArray<TSharedPtr<FJsonValue>>());

		if (Spec.NodeKind == EUnrealAssistantBlueprintGraphNodeKind::Comment)
		{
			NodeObject->SetStringField(TEXT("title"), Spec.Comment);
			NodeObject->SetStringField(TEXT("comment"), Spec.Comment);
		}
		else if (Spec.NodeKind == EUnrealAssistantBlueprintGraphNodeKind::CustomEvent)
		{
			NodeObject->SetStringField(TEXT("title"), Spec.CustomEventName);
		}
		else if (Spec.NodeKind == EUnrealAssistantBlueprintGraphNodeKind::CallFunction)
		{
			NodeObject->SetStringField(TEXT("title"), Spec.FunctionMemberName);
			TSharedPtr<FJsonObject> DetailsObject = MakeShared<FJsonObject>();
			DetailsObject->SetStringField(TEXT("function_member_name"), Spec.FunctionMemberName);
			if (!Spec.FunctionMemberParentClass.IsEmpty())
			{
				DetailsObject->SetStringField(TEXT("function_member_parent_class"), Spec.FunctionMemberParentClass);
			}
			NodeObject->SetObjectField(TEXT("details"), DetailsObject);
		}

		return NodeObject;
	}

	TSharedPtr<FJsonObject> BuildLinkPreviewObject(const FUnrealAssistantBlueprintGraphLinkSpec& Spec)
	{
		TSharedPtr<FJsonObject> LinkObject = MakeShared<FJsonObject>();
		LinkObject->SetStringField(TEXT("source_node_id"), Spec.SourceNodeId);
		LinkObject->SetStringField(TEXT("source_pin_id"), Spec.SourcePinId);
		LinkObject->SetStringField(TEXT("target_node_id"), Spec.TargetNodeId);
		LinkObject->SetStringField(TEXT("target_pin_id"), Spec.TargetPinId);
		return LinkObject;
	}

	bool TryParseNodeSpec(
		const TSharedPtr<FJsonValue>& Value,
		const FString& ExpectedNodeId,
		FUnrealAssistantBlueprintGraphNodeSpec& OutSpec,
		FString& OutReason)
	{
		OutSpec = {};
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Node operations require an object value.");
			return false;
		}

		const TSharedPtr<FJsonObject> Object = Value->AsObject();
		FString NodeId = ExpectedNodeId;
		if (NodeId.IsEmpty())
		{
			Object->TryGetStringField(TEXT("node_id"), NodeId);
			if (NodeId.IsEmpty())
			{
				Object->TryGetStringField(TEXT("id"), NodeId);
			}
			if (NodeId.IsEmpty())
			{
				NodeId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
			}
		}

		FString NodeType;
		FString SemanticType;
		FString ClassPath;
		Object->TryGetStringField(TEXT("node_type"), NodeType);
		Object->TryGetStringField(TEXT("semantic_type"), SemanticType);
		Object->TryGetStringField(TEXT("class"), ClassPath);

		OutSpec.NodeId = NodeId;
		OutSpec.NodeKind = ResolveNodeKindFromStrings(NodeType, SemanticType, ClassPath);
		if (OutSpec.NodeKind == EUnrealAssistantBlueprintGraphNodeKind::Unknown)
		{
			OutReason = TEXT("Only Comment, Knot, CustomEvent, and CallFunction nodes are currently supported.");
			return false;
		}

		TSharedPtr<FJsonObject> PositionObject;
		if (TryGetObjectFieldChecked(Object, TEXT("position"), PositionObject))
		{
			TryGetJsonNumberField(PositionObject, TEXT("x"), OutSpec.PositionX);
			TryGetJsonNumberField(PositionObject, TEXT("y"), OutSpec.PositionY);
		}

		TSharedPtr<FJsonObject> SizeObject;
		if (TryGetObjectFieldChecked(Object, TEXT("size"), SizeObject))
		{
			TryGetJsonNumberField(SizeObject, TEXT("width"), OutSpec.Width);
			TryGetJsonNumberField(SizeObject, TEXT("height"), OutSpec.Height);
		}

		if (OutSpec.NodeKind == EUnrealAssistantBlueprintGraphNodeKind::Comment)
		{
			Object->TryGetStringField(TEXT("comment"), OutSpec.Comment);
			if (OutSpec.Comment.IsEmpty())
			{
				Object->TryGetStringField(TEXT("title"), OutSpec.Comment);
			}
			if (OutSpec.Comment.IsEmpty())
			{
				OutSpec.Comment = TEXT("Comment");
			}
		}
		else if (OutSpec.NodeKind == EUnrealAssistantBlueprintGraphNodeKind::CustomEvent)
		{
			Object->TryGetStringField(TEXT("custom_function_name"), OutSpec.CustomEventName);
			if (OutSpec.CustomEventName.IsEmpty())
			{
				Object->TryGetStringField(TEXT("title"), OutSpec.CustomEventName);
			}
			if (OutSpec.CustomEventName.IsEmpty())
			{
				OutSpec.CustomEventName = TEXT("CustomEvent");
			}
		}
		else if (OutSpec.NodeKind == EUnrealAssistantBlueprintGraphNodeKind::CallFunction)
		{
			Object->TryGetStringField(TEXT("function_member_name"), OutSpec.FunctionMemberName);
			Object->TryGetStringField(TEXT("function_member_parent_class"), OutSpec.FunctionMemberParentClass);

			TSharedPtr<FJsonObject> DetailsObject;
			if (TryGetObjectFieldChecked(Object, TEXT("details"), DetailsObject))
			{
				if (OutSpec.FunctionMemberName.IsEmpty())
				{
					DetailsObject->TryGetStringField(TEXT("function_member_name"), OutSpec.FunctionMemberName);
				}
				if (OutSpec.FunctionMemberParentClass.IsEmpty())
				{
					DetailsObject->TryGetStringField(TEXT("function_member_parent_class"), OutSpec.FunctionMemberParentClass);
				}
			}

			if (OutSpec.FunctionMemberName.IsEmpty())
			{
				OutReason = TEXT("CallFunction nodes require function_member_name or details.function_member_name.");
				return false;
			}
		}

		return true;
	}

	bool TryParseLinkSpec(
		const TSharedPtr<FJsonValue>& Value,
		const FString& EncodedLinkToken,
		FUnrealAssistantBlueprintGraphLinkSpec& OutSpec,
		FString& OutReason)
	{
		OutSpec = {};

		if (!EncodedLinkToken.IsEmpty())
		{
			if (!TrySplitLinkPathToken(EncodedLinkToken, OutSpec.SourcePinId, OutSpec.TargetPinId))
			{
				OutReason = TEXT("Link path token must be '<source_pin_id>-><target_pin_id>'.");
				return false;
			}
		}
		else
		{
			if (!Value.IsValid() || Value->Type != EJson::Object)
			{
				OutReason = TEXT("Link operations require an object value with source_pin_id and target_pin_id.");
				return false;
			}

			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			Object->TryGetStringField(TEXT("source_pin_id"), OutSpec.SourcePinId);
			Object->TryGetStringField(TEXT("target_pin_id"), OutSpec.TargetPinId);
			if (OutSpec.SourcePinId.IsEmpty() || OutSpec.TargetPinId.IsEmpty())
			{
				OutReason = TEXT("Link operations require source_pin_id and target_pin_id.");
				return false;
			}
		}

		OutSpec.SourceNodeId = ExtractNodeIdFromPinId(OutSpec.SourcePinId);
		OutSpec.TargetNodeId = ExtractNodeIdFromPinId(OutSpec.TargetPinId);
		if (OutSpec.SourceNodeId.IsEmpty() || OutSpec.TargetNodeId.IsEmpty())
		{
			OutReason = TEXT("Could not resolve source/target node ids from the provided pin ids.");
			return false;
		}

		return true;
	}

	bool TryResolveFunction(
		UBlueprint* Blueprint,
		const FString& FunctionMemberName,
		const FString& FunctionMemberParentClass,
		UFunction*& OutFunction,
		FString& OutReason)
	{
		OutFunction = nullptr;
		if (FunctionMemberName.IsEmpty())
		{
			OutReason = TEXT("Function member name is empty.");
			return false;
		}

		auto TryFindFunctionOnClass = [&FunctionMemberName](UClass* Class) -> UFunction*
		{
			for (UClass* CurrentClass = Class; CurrentClass != nullptr; CurrentClass = CurrentClass->GetSuperClass())
			{
				if (UFunction* Function = CurrentClass->FindFunctionByName(FName(*FunctionMemberName)))
				{
					return Function;
				}
			}
			return nullptr;
		};

		if (!FunctionMemberParentClass.IsEmpty())
		{
			UClass* OwnerClass = FindObject<UClass>(nullptr, *FunctionMemberParentClass);
			if (OwnerClass == nullptr)
			{
				OwnerClass = LoadObject<UClass>(nullptr, *FunctionMemberParentClass);
			}

			if (OwnerClass == nullptr)
			{
				OutReason = FString::Printf(TEXT("Function owner class '%s' could not be loaded."), *FunctionMemberParentClass);
				return false;
			}

			OutFunction = TryFindFunctionOnClass(OwnerClass);
			if (OutFunction != nullptr)
			{
				return true;
			}

			OutReason = FString::Printf(TEXT("Function '%s' was not found on class '%s'."), *FunctionMemberName, *FunctionMemberParentClass);
			return false;
		}

		if (Blueprint != nullptr)
		{
			OutFunction = TryFindFunctionOnClass(Blueprint->SkeletonGeneratedClass);
			if (OutFunction == nullptr)
			{
				OutFunction = TryFindFunctionOnClass(Blueprint->GeneratedClass);
			}
			if (OutFunction == nullptr)
			{
				OutFunction = TryFindFunctionOnClass(Blueprint->ParentClass);
			}
		}

		if (OutFunction != nullptr)
		{
			return true;
		}

		OutReason = FString::Printf(TEXT("Function '%s' could not be resolved from the Blueprint class hierarchy."), *FunctionMemberName);
		return false;
	}

	bool TryResolveObjectReference(
		const FString& InputPath,
		UObject*& OutObject,
		FString& OutStableReference,
		FString& OutReason)
	{
		OutObject = nullptr;
		OutStableReference.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			return true;
		}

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
		}

		if (ResolvedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Object reference '%s' could not be loaded."), *InputPath);
			return false;
		}

		OutObject = ResolvedObject;
		OutStableReference = OutObject->IsAsset() ? OutObject->GetOutermost()->GetName() : OutObject->GetPathName();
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

	bool IsSafeBlueprintNodeObjectPropertyClass(const UClass* PropertyClass)
	{
		if (PropertyClass == nullptr)
		{
			return false;
		}

		return !PropertyClass->IsChildOf(UEdGraph::StaticClass()) &&
			!PropertyClass->IsChildOf(UBlueprint::StaticClass());
	}

	bool TryResolveNodePropertyBinding(
		UEdGraphNode* Node,
		const FString& PropertyName,
		FUnrealAssistantResolvedNodePropertyBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (Node == nullptr || PropertyName.IsEmpty())
		{
			OutReason = TEXT("Missing node or property name.");
			return false;
		}

		FProperty* Property = Node->GetClass()->FindPropertyByName(FName(*PropertyName));
		if (Property == nullptr)
		{
			OutReason = FString::Printf(TEXT("Property '%s' was not found on node class '%s'."), *PropertyName, *Node->GetClass()->GetName());
			return false;
		}

		if (!Property->HasAnyPropertyFlags(CPF_Edit) ||
			Property->HasAnyPropertyFlags(CPF_EditConst | CPF_Deprecated | CPF_Transient | CPF_Parm | CPF_ReturnParm))
		{
			OutReason = FString::Printf(TEXT("Node property '%s' is not writable through the Layer 1 graph-property route."), *PropertyName);
			return false;
		}

		OutBinding.TargetNode = Node;
		OutBinding.Property = Property;
		OutBinding.Enum = nullptr;

		if (CastField<FBoolProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Bool;
			return true;
		}

		if (CastField<FIntProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Int32;
			return true;
		}

		if (CastField<FInt64Property>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Int64;
			return true;
		}

		if (CastField<FFloatProperty>(Property) || CastField<FDoubleProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Double;
			return true;
		}

		if (CastField<FNameProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Name;
			return true;
		}

		if (CastField<FStrProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::String;
			return true;
		}

		if (CastField<FTextProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Text;
			return true;
		}

		if (FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Enum;
			OutBinding.Enum = EnumProperty->GetEnum();
			return true;
		}

		if (FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Byte;
			OutBinding.Enum = ByteProperty->Enum;
			return true;
		}

		if (FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			if (!IsSafeBlueprintNodeObjectPropertyClass(SoftObjectProperty->PropertyClass))
			{
				OutReason = FString::Printf(TEXT("Node property '%s' references editor graph objects and stays outside Layer 1."), *PropertyName);
				return false;
			}

			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::SoftObject;
			return true;
		}

		if (FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			if (!IsSafeBlueprintNodeObjectPropertyClass(ObjectProperty->PropertyClass))
			{
				OutReason = FString::Printf(TEXT("Node property '%s' references editor graph objects and stays outside Layer 1."), *PropertyName);
				return false;
			}

			OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::Object;
			return true;
		}

		if (FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (CastField<FNameProperty>(ArrayProperty->Inner))
			{
				OutBinding.ValueKind = EUnrealAssistantResolvedValueKind::NameArray;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Node property '%s' is not part of the supported Blueprint graph Layer 1 property types."), *PropertyName);
		return false;
	}

	bool TryCanonicalizeNodePropertyValue(
		const FUnrealAssistantResolvedNodePropertyBinding& Binding,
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
			FString StableReference;
			if (!TryResolveObjectReference(ObjectReference, ResolvedObject, StableReference, OutReason))
			{
				return false;
			}

			if (ResolvedObject != nullptr && !ResolvedObject->IsAsset() && !ResolvedObject->IsA<UClass>())
			{
				OutReason = TEXT("Graph node Layer 1 object properties only accept asset or class references.");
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
			OutReason = TEXT("Unsupported property type for Blueprint graph node patching.");
			return false;
		}
	}

	bool TryApplyCanonicalNodePropertyValue(
		const FUnrealAssistantResolvedNodePropertyBinding& Binding,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		if (Binding.TargetNode == nullptr || Binding.Property == nullptr)
		{
			OutReason = TEXT("Binding is incomplete.");
			return false;
		}

		void* ValuePtr = Binding.Property->ContainerPtrToValuePtr<void>(Binding.TargetNode);
		if (ValuePtr == nullptr)
		{
			OutReason = TEXT("Failed to resolve the target node property value pointer.");
			return false;
		}

		switch (Binding.ValueKind)
		{
		case EUnrealAssistantResolvedValueKind::Bool:
			CastFieldChecked<FBoolProperty>(Binding.Property)->SetPropertyValue(ValuePtr, NewValue->AsBool());
			return true;

		case EUnrealAssistantResolvedValueKind::Int32:
			CastFieldChecked<FIntProperty>(Binding.Property)->SetPropertyValue(ValuePtr, static_cast<int32>(FMath::RoundToInt(NewValue->AsNumber())));
			return true;

		case EUnrealAssistantResolvedValueKind::Int64:
			CastFieldChecked<FInt64Property>(Binding.Property)->SetPropertyValue(ValuePtr, static_cast<int64>(FMath::RoundToDouble(NewValue->AsNumber())));
			return true;

		case EUnrealAssistantResolvedValueKind::Double:
			if (FFloatProperty* FloatProperty = CastField<FFloatProperty>(Binding.Property))
			{
				FloatProperty->SetPropertyValue(ValuePtr, static_cast<float>(NewValue->AsNumber()));
				return true;
			}

			CastFieldChecked<FDoubleProperty>(Binding.Property)->SetPropertyValue(ValuePtr, NewValue->AsNumber());
			return true;

		case EUnrealAssistantResolvedValueKind::Name:
			CastFieldChecked<FNameProperty>(Binding.Property)->SetPropertyValue(ValuePtr, FName(*NewValue->AsString()));
			return true;

		case EUnrealAssistantResolvedValueKind::String:
			CastFieldChecked<FStrProperty>(Binding.Property)->SetPropertyValue(ValuePtr, NewValue->AsString());
			return true;

		case EUnrealAssistantResolvedValueKind::Text:
			CastFieldChecked<FTextProperty>(Binding.Property)->SetPropertyValue(ValuePtr, FText::FromString(NewValue->AsString()));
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
					FString StableOutput;
					if (!TryResolveObjectReference(StableReference, ResolvedObject, StableOutput, OutReason))
					{
						return false;
					}
					ImportText = ResolvedObject != nullptr ? ResolvedObject->GetPathName() : TEXT("None");
				}
			}

			if (!Binding.Property->ImportText_Direct(*ImportText, ValuePtr, Binding.TargetNode, PPF_None, GWarn))
			{
				OutReason = FString::Printf(TEXT("Property '%s' rejected value '%s'."), *Binding.Property->GetName(), *ImportText);
				return false;
			}
			return true;
		}

		case EUnrealAssistantResolvedValueKind::NameArray:
		{
			const TArray<TSharedPtr<FJsonValue>>& ArrayValues = NewValue->AsArray();
			FArrayProperty* ArrayProperty = CastFieldChecked<FArrayProperty>(Binding.Property);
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
			OutReason = TEXT("Unsupported property type for Blueprint graph node patching.");
			return false;
		}
	}

	bool TryCreateNodeFromSpec(
		UBlueprint* Blueprint,
		UEdGraph* Graph,
		const FUnrealAssistantBlueprintGraphNodeSpec& Spec,
		UEdGraphNode*& OutNode,
		FString& OutReason)
	{
		OutNode = nullptr;
		if (Blueprint == nullptr || Graph == nullptr)
		{
			OutReason = TEXT("Blueprint or graph is null.");
			return false;
		}

		const UBlueprintNodeSpawner::FBindingSet Bindings;
		const FVector2D Location(Spec.PositionX, Spec.PositionY);
		UEdGraphNode* NewNode = nullptr;

		switch (Spec.NodeKind)
		{
		case EUnrealAssistantBlueprintGraphNodeKind::Comment:
		{
			if (UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(UEdGraphNode_Comment::StaticClass()))
			{
				NewNode = NodeSpawner->Invoke(Graph, Bindings, Location);
				if (UEdGraphNode_Comment* CommentNode = Cast<UEdGraphNode_Comment>(NewNode))
				{
					CommentNode->NodeComment = Spec.Comment;
					CommentNode->ResizeNode(FVector2f(static_cast<float>(Spec.Width), static_cast<float>(Spec.Height)));
				}
			}
			break;
		}

		case EUnrealAssistantBlueprintGraphNodeKind::Knot:
		{
			if (UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(UK2Node_Knot::StaticClass()))
			{
				NewNode = NodeSpawner->Invoke(Graph, Bindings, Location);
			}
			break;
		}

		case EUnrealAssistantBlueprintGraphNodeKind::CustomEvent:
		{
			if (UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(UK2Node_CustomEvent::StaticClass()))
			{
				NewNode = NodeSpawner->Invoke(Graph, Bindings, Location);
				if (UK2Node_CustomEvent* CustomEventNode = Cast<UK2Node_CustomEvent>(NewNode))
				{
					CustomEventNode->CustomFunctionName = FName(*Spec.CustomEventName);
					CustomEventNode->RenameCustomEventCloseToName();
					CustomEventNode->ReconstructNode();
				}
			}
			break;
		}

		case EUnrealAssistantBlueprintGraphNodeKind::CallFunction:
		{
			UFunction* Function = nullptr;
			if (!TryResolveFunction(Blueprint, Spec.FunctionMemberName, Spec.FunctionMemberParentClass, Function, OutReason))
			{
				return false;
			}

			if (UBlueprintFunctionNodeSpawner* NodeSpawner = UBlueprintFunctionNodeSpawner::Create(Function))
			{
				NewNode = NodeSpawner->Invoke(Graph, Bindings, Location);
			}
			break;
		}

		default:
			OutReason = TEXT("Unsupported Blueprint node type.");
			return false;
		}

		if (NewNode == nullptr)
		{
			OutReason = TEXT("Failed to create the requested Blueprint node.");
			return false;
		}

		NewNode->Modify();
		FGuid ParsedGuid;
		if (FGuid::Parse(Spec.NodeId, ParsedGuid))
		{
			NewNode->NodeGuid = ParsedGuid;
		}
		else if (!NewNode->NodeGuid.IsValid())
		{
			NewNode->CreateNewGuid();
		}

		NewNode->NodePosX = Spec.PositionX;
		NewNode->NodePosY = Spec.PositionY;
		OutNode = NewNode;
		return true;
	}

	bool TryGetSnapshotValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FUnrealAssistantBlueprintGraphPatchStep& Step,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();

		TSharedPtr<FJsonObject> GraphObject;
		if (!TryFindGraphSnapshotObject(Snapshot, Step.GraphFamily, Step.GraphKey, GraphObject))
		{
			OutReason = FString::Printf(TEXT("Graph '%s' was not found in snapshot family '%s'."), *Step.GraphKey, *Step.GraphFamily);
			return false;
		}

		switch (Step.TargetKind)
		{
		case EUnrealAssistantBlueprintGraphTargetKind::NodeObject:
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (TryFindNodeSnapshotObject(GraphObject, Step.NodeId, NodeObject))
			{
				OutValue = MakeShared<FJsonValueObject>(CloneJsonObject(NodeObject));
			}
			else
			{
				OutValue = MakeShared<FJsonValueNull>();
			}
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::NodePositionX:
		case EUnrealAssistantBlueprintGraphTargetKind::NodePositionY:
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryFindNodeSnapshotObject(GraphObject, Step.NodeId, NodeObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' was not found in the snapshot."), *Step.NodeId);
				return false;
			}

			TSharedPtr<FJsonObject> PositionObject;
			if (!TryGetObjectFieldChecked(NodeObject, TEXT("position"), PositionObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' is missing the position object."), *Step.NodeId);
				return false;
			}

			double Number = 0.0;
			const FString FieldName = Step.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::NodePositionX ? TEXT("x") : TEXT("y");
			if (!PositionObject->TryGetNumberField(FieldName, Number))
			{
				OutReason = FString::Printf(TEXT("Node '%s' position field '%s' was not found."), *Step.NodeId, *FieldName);
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(Number);
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::NodeProperty:
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryFindNodeSnapshotObject(GraphObject, Step.NodeId, NodeObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' was not found in the snapshot."), *Step.NodeId);
				return false;
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			if (!TryGetObjectFieldChecked(NodeObject, TEXT("properties"), PropertiesObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' is missing the properties object."), *Step.NodeId);
				return false;
			}

			const TSharedPtr<FJsonValue>* ExistingValue = PropertiesObject->Values.Find(Step.PropertyName);
			if (ExistingValue == nullptr)
			{
				OutReason = FString::Printf(TEXT("Node property '%s' was not found in the snapshot for node '%s'."), *Step.PropertyName, *Step.NodeId);
				return false;
			}

			OutValue = CloneJsonValue(*ExistingValue);
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultValue:
		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultObject:
		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultText:
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryFindNodeSnapshotObject(GraphObject, Step.NodeId, NodeObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' was not found in the snapshot."), *Step.NodeId);
				return false;
			}

			TSharedPtr<FJsonObject> PinObject;
			if (!TryFindPinSnapshotObject(NodeObject, Step.PinId, PinObject))
			{
				OutReason = FString::Printf(TEXT("Pin '%s' was not found in the snapshot."), *Step.PinId);
				return false;
			}

			const FString FieldName =
				Step.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::PinDefaultObject ? TEXT("default_object") :
				(Step.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::PinDefaultText ? TEXT("default_text_value") : TEXT("default_value"));

			const TSharedPtr<FJsonValue>* ExistingValue = PinObject->Values.Find(FieldName);
			OutValue = ExistingValue != nullptr ? CloneJsonValue(*ExistingValue) : MakeShared<FJsonValueNull>();
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::Link:
		{
			TSharedPtr<FJsonObject> LinkObject;
			if (TryFindLinkSnapshotObject(GraphObject, Step.LinkSpec.SourcePinId, Step.LinkSpec.TargetPinId, LinkObject))
			{
				OutValue = MakeShared<FJsonValueObject>(CloneJsonObject(LinkObject));
			}
			else
			{
				OutValue = MakeShared<FJsonValueNull>();
			}
			return true;
		}
		}

		OutReason = TEXT("Unsupported Blueprint graph patch target.");
		return false;
	}

	bool TrySetNodeSnapshotValue(
		const TSharedPtr<FJsonObject>& GraphObject,
		const FString& NodeId,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* ExistingNodes = nullptr;
		TArray<TSharedPtr<FJsonValue>> Nodes = GraphObject.IsValid() && GraphObject->TryGetArrayField(TEXT("nodes"), ExistingNodes) && ExistingNodes != nullptr
			? *ExistingNodes
			: TArray<TSharedPtr<FJsonValue>>();

		int32 ExistingIndex = INDEX_NONE;
		TSharedPtr<FJsonObject> ExistingNodeObject;
		TryFindNodeSnapshotObject(GraphObject, NodeId, ExistingNodeObject, &ExistingIndex);

		if (IsJsonNullValue(NewValue))
		{
			if (ExistingIndex != INDEX_NONE)
			{
				Nodes.RemoveAt(ExistingIndex);
				GraphObject->SetArrayField(TEXT("nodes"), Nodes);
			}
			return true;
		}

		if (!NewValue.IsValid() || NewValue->Type != EJson::Object)
		{
			OutReason = TEXT("Node snapshot value must be an object or null.");
			return false;
		}

		const TSharedPtr<FJsonValue> StoredValue = MakeShared<FJsonValueObject>(CloneJsonObject(NewValue->AsObject()));
		if (ExistingIndex == INDEX_NONE)
		{
			Nodes.Add(StoredValue);
		}
		else
		{
			Nodes[ExistingIndex] = StoredValue;
		}

		GraphObject->SetArrayField(TEXT("nodes"), Nodes);
		return true;
	}

	bool TrySetLinkSnapshotValue(
		const TSharedPtr<FJsonObject>& GraphObject,
		const FUnrealAssistantBlueprintGraphLinkSpec& LinkSpec,
		const TSharedPtr<FJsonValue>& NewValue,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* ExistingLinks = nullptr;
		TArray<TSharedPtr<FJsonValue>> Links = GraphObject.IsValid() && GraphObject->TryGetArrayField(TEXT("links"), ExistingLinks) && ExistingLinks != nullptr
			? *ExistingLinks
			: TArray<TSharedPtr<FJsonValue>>();

		int32 ExistingIndex = INDEX_NONE;
		TSharedPtr<FJsonObject> ExistingLinkObject;
		TryFindLinkSnapshotObject(GraphObject, LinkSpec.SourcePinId, LinkSpec.TargetPinId, ExistingLinkObject, &ExistingIndex);

		if (IsJsonNullValue(NewValue))
		{
			if (ExistingIndex != INDEX_NONE)
			{
				Links.RemoveAt(ExistingIndex);
				GraphObject->SetArrayField(TEXT("links"), Links);
			}
			return true;
		}

		if (!NewValue.IsValid() || NewValue->Type != EJson::Object)
		{
			OutReason = TEXT("Link snapshot value must be an object or null.");
			return false;
		}

		const TSharedPtr<FJsonValue> StoredValue = MakeShared<FJsonValueObject>(CloneJsonObject(NewValue->AsObject()));
		if (ExistingIndex == INDEX_NONE)
		{
			Links.Add(StoredValue);
		}
		else
		{
			Links[ExistingIndex] = StoredValue;
		}

		GraphObject->SetArrayField(TEXT("links"), Links);
		return true;
	}

	bool ApplyStepToSnapshot(
		const FUnrealAssistantBlueprintGraphPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> GraphObject;
		if (!TryFindGraphSnapshotObject(Snapshot, Step.GraphFamily, Step.GraphKey, GraphObject))
		{
			OutReason = FString::Printf(TEXT("Graph '%s' was not found in snapshot family '%s'."), *Step.GraphKey, *Step.GraphFamily);
			return false;
		}

		switch (Step.TargetKind)
		{
		case EUnrealAssistantBlueprintGraphTargetKind::NodeObject:
			return TrySetNodeSnapshotValue(GraphObject, Step.NodeId, Step.NewValue, OutReason);

		case EUnrealAssistantBlueprintGraphTargetKind::NodePositionX:
		case EUnrealAssistantBlueprintGraphTargetKind::NodePositionY:
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryFindNodeSnapshotObject(GraphObject, Step.NodeId, NodeObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' was not found in the snapshot."), *Step.NodeId);
				return false;
			}

			TSharedPtr<FJsonObject> PositionObject;
			if (!TryGetObjectFieldChecked(NodeObject, TEXT("position"), PositionObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' is missing the position object."), *Step.NodeId);
				return false;
			}

			const FString FieldName = Step.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::NodePositionX ? TEXT("x") : TEXT("y");
			PositionObject->SetField(FieldName, CloneJsonValue(Step.NewValue));
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::NodeProperty:
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryFindNodeSnapshotObject(GraphObject, Step.NodeId, NodeObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' was not found in the snapshot."), *Step.NodeId);
				return false;
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			if (!TryGetObjectFieldChecked(NodeObject, TEXT("properties"), PropertiesObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' is missing the properties object."), *Step.NodeId);
				return false;
			}

			PropertiesObject->SetField(Step.PropertyName, CloneJsonValue(Step.NewValue));
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultValue:
		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultObject:
		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultText:
		{
			TSharedPtr<FJsonObject> NodeObject;
			if (!TryFindNodeSnapshotObject(GraphObject, Step.NodeId, NodeObject))
			{
				OutReason = FString::Printf(TEXT("Node '%s' was not found in the snapshot."), *Step.NodeId);
				return false;
			}

			TSharedPtr<FJsonObject> PinObject;
			if (!TryFindPinSnapshotObject(NodeObject, Step.PinId, PinObject))
			{
				OutReason = FString::Printf(TEXT("Pin '%s' was not found in the snapshot."), *Step.PinId);
				return false;
			}

			const FString FieldName =
				Step.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::PinDefaultObject ? TEXT("default_object") :
				(Step.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::PinDefaultText ? TEXT("default_text_value") : TEXT("default_value"));
			PinObject->SetField(FieldName, CloneJsonValue(Step.NewValue));
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::Link:
			return TrySetLinkSnapshotValue(GraphObject, Step.LinkSpec, Step.NewValue, OutReason);
		}

		OutReason = TEXT("Unsupported Blueprint graph patch target.");
		return false;
	}

	bool TryCompileBlueprint(
		UBlueprint* Blueprint,
		TSharedPtr<FJsonObject>& OutCompileResult,
		FUnrealAssistantCommandError& OutError)
	{
		FCompilerResultsLog CompilerLog;
		FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::None, &CompilerLog);

		const bool bSuccess = Blueprint != nullptr && CompilerLog.NumErrors == 0 && Blueprint->Status != BS_Error;
		OutCompileResult = MakeCompileResult(Blueprint, true, bSuccess, CompilerLog.NumErrors, CompilerLog.NumWarnings);
		if (bSuccess)
		{
			return true;
		}

		OutError = {
			TEXT("COMPILE_FAILED"),
			FString::Printf(TEXT("Blueprint '%s' failed to compile after applying the graph patch."), Blueprint != nullptr ? *Blueprint->GetPathName() : TEXT("<null>")),
			Blueprint != nullptr ? Blueprint->GetPathName() : FString(),
			FString(),
			TEXT("Review compile_result for the compiler status and retry with a safer graph patch.")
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

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantBlueprintGraphPatchStep& OutStep,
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
			OutError = MakePatchError(TEXT("UNSUPPORTED_OPERATION"), FString::Printf(TEXT("Blueprint graph patch operation '%s' is not supported."), *Operation.Op), AssetPath, Operation.Path);
			return false;
		}

		const TArray<FString> Tokens = TokenizePatchPath(Operation.Path);
		if (Tokens.Num() < 4 || Tokens[0] != TEXT("graphs"))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), TEXT("Blueprint graph patch paths must start with /graphs/<graph_family>/<graph_name_or_guid>/..."), AssetPath, Operation.Path);
			return false;
		}

		const FString GraphFamily = Tokens[1];
		const FString GraphKey = Tokens[2];
		if (!IsSupportedGraphFamily(GraphFamily))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), FString::Printf(TEXT("Graph family '%s' is not supported."), *GraphFamily), AssetPath, Operation.Path);
			return false;
		}

		FString ResolveReason;
		UEdGraph* Graph = nullptr;
		if (!TryResolveGraph(Blueprint, GraphFamily, GraphKey, Graph, ResolveReason))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
			return false;
		}

		OutStep.Op = NormalizedOp;
		OutStep.GraphFamily = GraphFamily;
		OutStep.GraphKey = GraphKey;
		OutStep.Graph = Graph;

		if (Tokens[3] == TEXT("nodes"))
		{
			if (Tokens.Num() == 4)
			{
				if (NormalizedOp != TEXT("add"))
				{
					OutError = MakePatchError(TEXT("UNSUPPORTED_OPERATION"), TEXT("The /graphs/.../nodes route currently supports add only."), AssetPath, Operation.Path);
					return false;
				}

				if (!TryParseNodeSpec(Operation.Value, FString(), OutStep.NodeSpec, ResolveReason))
				{
					OutError = MakePatchError(TEXT("TYPE_MISMATCH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}

				OutStep.TargetKind = EUnrealAssistantBlueprintGraphTargetKind::NodeObject;
				OutStep.NodeId = OutStep.NodeSpec.NodeId;
				OutStep.Path = BuildGraphNodePath(GraphFamily, GraphKey, OutStep.NodeId);
				OutStep.NewValue = MakeShared<FJsonValueObject>(BuildNodePreviewObject(OutStep.NodeSpec));
				OutStep.bStructuralChange = true;
			}
			else if (Tokens.Num() == 5)
			{
				OutStep.TargetKind = EUnrealAssistantBlueprintGraphTargetKind::NodeObject;
				OutStep.NodeId = Tokens[4];
				OutStep.Path = BuildGraphNodePath(GraphFamily, GraphKey, OutStep.NodeId);
				OutStep.bStructuralChange = true;

				if (NormalizedOp == TEXT("remove"))
				{
					if (!TryResolveNode(Graph, OutStep.NodeId, OutStep.Node, ResolveReason))
					{
						OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
						return false;
					}
					OutStep.NewValue = MakeShared<FJsonValueNull>();
				}
				else if (NormalizedOp == TEXT("replace"))
				{
					if (!Operation.Value.IsValid())
					{
						OutError = MakePatchError(TEXT("INVALID_REQUEST"), TEXT("replace patch op requires a value for node routes."), AssetPath, Operation.Path);
						return false;
					}

					if (IsJsonNullValue(Operation.Value))
					{
						if (!TryResolveNode(Graph, OutStep.NodeId, OutStep.Node, ResolveReason))
						{
							OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
							return false;
						}
						OutStep.NewValue = MakeShared<FJsonValueNull>();
					}
					else
					{
						if (!TryParseNodeSpec(Operation.Value, OutStep.NodeId, OutStep.NodeSpec, ResolveReason))
						{
							OutError = MakePatchError(TEXT("TYPE_MISMATCH"), ResolveReason, AssetPath, Operation.Path);
							return false;
						}
						OutStep.NewValue = MakeShared<FJsonValueObject>(BuildNodePreviewObject(OutStep.NodeSpec));
					}
				}
				else
				{
					OutError = MakePatchError(TEXT("UNSUPPORTED_OPERATION"), TEXT("Node routes currently support add/remove/replace only."), AssetPath, Operation.Path);
					return false;
				}
			}
			else if (Tokens.Num() == 7 && Tokens[5] == TEXT("position") && (Tokens[6] == TEXT("x") || Tokens[6] == TEXT("y")))
			{
				if (NormalizedOp != TEXT("replace") || !Operation.Value.IsValid() || Operation.Value->Type != EJson::Number)
				{
					OutError = MakePatchError(TEXT("TYPE_MISMATCH"), TEXT("Node position routes require a numeric replace value."), AssetPath, Operation.Path);
					return false;
				}

				OutStep.NodeId = Tokens[4];
				OutStep.Path = Operation.Path;
				OutStep.TargetKind = Tokens[6] == TEXT("x")
					? EUnrealAssistantBlueprintGraphTargetKind::NodePositionX
					: EUnrealAssistantBlueprintGraphTargetKind::NodePositionY;

				if (!TryResolveNode(Graph, OutStep.NodeId, OutStep.Node, ResolveReason))
				{
					OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}

				OutStep.NewValue = MakeShared<FJsonValueNumber>(Operation.Value->AsNumber());
			}
			else if (Tokens.Num() == 7 && Tokens[5] == TEXT("properties"))
			{
				if (NormalizedOp != TEXT("replace") || !Operation.Value.IsValid())
				{
					OutError = MakePatchError(TEXT("TYPE_MISMATCH"), TEXT("Node property routes require a replace value."), AssetPath, Operation.Path);
					return false;
				}

				OutStep.NodeId = Tokens[4];
				OutStep.PropertyName = Tokens[6];
				OutStep.Path = Operation.Path;
				OutStep.TargetKind = EUnrealAssistantBlueprintGraphTargetKind::NodeProperty;

				if (!TryResolveNode(Graph, OutStep.NodeId, OutStep.Node, ResolveReason))
				{
					OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}

				if (!TryResolveNodePropertyBinding(OutStep.Node, OutStep.PropertyName, OutStep.PropertyBinding, ResolveReason))
				{
					OutError = MakePatchError(TEXT("UNSUPPORTED_OPERATION"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}

				if (!TryCanonicalizeNodePropertyValue(OutStep.PropertyBinding, Operation.Value, OutStep.NewValue, ResolveReason))
				{
					OutError = MakePatchError(TEXT("TYPE_MISMATCH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}
			}
			else if (Tokens.Num() == 8 && Tokens[5] == TEXT("pins"))
			{
				if (NormalizedOp != TEXT("replace") || !Operation.Value.IsValid())
				{
					OutError = MakePatchError(TEXT("TYPE_MISMATCH"), TEXT("Pin default routes require a replace value."), AssetPath, Operation.Path);
					return false;
				}

				OutStep.NodeId = Tokens[4];
				OutStep.PinId = Tokens[6];
				OutStep.Path = Operation.Path;

				if (!TryResolveNode(Graph, OutStep.NodeId, OutStep.Node, ResolveReason))
				{
					OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}
				if (!TryResolvePin(OutStep.Node, OutStep.PinId, OutStep.Pin, ResolveReason))
				{
					OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetPath, Operation.Path);
					return false;
				}

				if (OutStep.Pin->bDefaultValueIsReadOnly || OutStep.Pin->bDefaultValueIsIgnored)
				{
					OutError = MakePatchError(TEXT("UNSUPPORTED_OPERATION"), TEXT("The selected pin does not allow direct default-value edits."), AssetPath, Operation.Path);
					return false;
				}

				if (Tokens[7] == TEXT("default_value"))
				{
					if (Operation.Value->Type != EJson::String)
					{
						OutError = MakePatchError(TEXT("TYPE_MISMATCH"), TEXT("default_value patches require a string value."), AssetPath, Operation.Path);
						return false;
					}
					OutStep.TargetKind = EUnrealAssistantBlueprintGraphTargetKind::PinDefaultValue;
					OutStep.NewValue = MakeShared<FJsonValueString>(Operation.Value->AsString());
				}
				else if (Tokens[7] == TEXT("default_text_value"))
				{
					if (Operation.Value->Type != EJson::String)
					{
						OutError = MakePatchError(TEXT("TYPE_MISMATCH"), TEXT("default_text_value patches require a string value."), AssetPath, Operation.Path);
						return false;
					}
					OutStep.TargetKind = EUnrealAssistantBlueprintGraphTargetKind::PinDefaultText;
					OutStep.NewValue = MakeShared<FJsonValueString>(Operation.Value->AsString());
				}
				else if (Tokens[7] == TEXT("default_object"))
				{
					if (Operation.Value->Type != EJson::String)
					{
						OutError = MakePatchError(TEXT("TYPE_MISMATCH"), TEXT("default_object patches require a string object reference."), AssetPath, Operation.Path);
						return false;
					}

					UObject* ResolvedObject = nullptr;
					FString StableReference;
					if (!TryResolveObjectReference(Operation.Value->AsString(), ResolvedObject, StableReference, ResolveReason))
					{
						OutError = MakePatchError(TEXT("TYPE_MISMATCH"), ResolveReason, AssetPath, Operation.Path);
						return false;
					}

					OutStep.TargetKind = EUnrealAssistantBlueprintGraphTargetKind::PinDefaultObject;
					OutStep.NewValue = MakeShared<FJsonValueString>(StableReference);
				}
				else
				{
					OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), TEXT("Supported pin default routes are default_value, default_text_value, and default_object."), AssetPath, Operation.Path);
					return false;
				}
			}
			else
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), FString::Printf(TEXT("Path '%s' is not a supported Blueprint graph node route."), *Operation.Path), AssetPath, Operation.Path);
				return false;
			}
		}
		else if (Tokens[3] == TEXT("links"))
		{
			FString EncodedLinkToken;
			if (Tokens.Num() == 5)
			{
				EncodedLinkToken = Tokens[4];
			}
			else if (Tokens.Num() != 4)
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), FString::Printf(TEXT("Path '%s' is not a supported Blueprint graph link route."), *Operation.Path), AssetPath, Operation.Path);
				return false;
			}

			if (!TryParseLinkSpec(Operation.Value, EncodedLinkToken, OutStep.LinkSpec, ResolveReason))
			{
				OutError = MakePatchError(TEXT("TYPE_MISMATCH"), ResolveReason, AssetPath, Operation.Path);
				return false;
			}

			OutStep.TargetKind = EUnrealAssistantBlueprintGraphTargetKind::Link;
			OutStep.Path = BuildGraphLinkPath(GraphFamily, GraphKey, OutStep.LinkSpec.SourcePinId, OutStep.LinkSpec.TargetPinId);
			OutStep.bStructuralChange = true;

			if (NormalizedOp == TEXT("replace"))
			{
				if (!Operation.Value.IsValid())
				{
					OutError = MakePatchError(TEXT("INVALID_REQUEST"), TEXT("replace patch op requires a value for link routes."), AssetPath, Operation.Path);
					return false;
				}
				if (IsJsonNullValue(Operation.Value))
				{
					OutStep.NewValue = MakeShared<FJsonValueNull>();
				}
				else
				{
					OutStep.NewValue = MakeShared<FJsonValueObject>(BuildLinkPreviewObject(OutStep.LinkSpec));
				}
			}
			else if (NormalizedOp == TEXT("add"))
			{
				OutStep.NewValue = MakeShared<FJsonValueObject>(BuildLinkPreviewObject(OutStep.LinkSpec));
			}
			else
			{
				OutStep.NewValue = MakeShared<FJsonValueNull>();
			}
		}
		else
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), FString::Printf(TEXT("Path '%s' is not a supported Blueprint graph route."), *Operation.Path), AssetPath, Operation.Path);
			return false;
		}

		FString SnapshotReason;
		if (!TryGetSnapshotValue(BeforeSnapshot, OutStep, OutStep.OldValue, SnapshotReason))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), SnapshotReason, AssetPath, Operation.Path);
			return false;
		}

		if (OutStep.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::NodeObject &&
			!IsJsonNullValue(OutStep.NewValue) &&
			!IsJsonNullValue(OutStep.OldValue) &&
			NormalizedOp == TEXT("replace"))
		{
			OutError = MakePatchError(TEXT("UNSUPPORTED_OPERATION"), TEXT("Replacing an existing node object in-place is not supported yet. Remove the node first or patch its supported child fields."), AssetPath, Operation.Path);
			return false;
		}

		if (AreJsonValuesEqual(OutStep.OldValue, OutStep.NewValue))
		{
			OutWarning = FString::Printf(TEXT("Patch '%s' does not change the current Blueprint graph state and was skipped."), *OutStep.Path);
		}

		return true;
	}

	TSharedPtr<FJsonObject> BuildDiffObject(const TArray<FUnrealAssistantBlueprintGraphPatchStep>& PatchSteps)
	{
		TSharedPtr<FJsonObject> DiffObject = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Changes;
		Changes.Reserve(PatchSteps.Num());

		for (const FUnrealAssistantBlueprintGraphPatchStep& Step : PatchSteps)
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

	bool TryApplyStepToLiveBlueprint(
		UBlueprint* Blueprint,
		const FUnrealAssistantBlueprintGraphPatchStep& Step,
		FString& OutReason)
	{
		if (Blueprint == nullptr || Step.Graph == nullptr)
		{
			OutReason = TEXT("Blueprint or graph is null.");
			return false;
		}

		const UEdGraphSchema* GraphSchema = Step.Graph->GetSchema();
		if (GraphSchema == nullptr)
		{
			OutReason = TEXT("Graph schema is null.");
			return false;
		}

		switch (Step.TargetKind)
		{
		case EUnrealAssistantBlueprintGraphTargetKind::NodePositionX:
		case EUnrealAssistantBlueprintGraphTargetKind::NodePositionY:
		{
			if (Step.Node == nullptr)
			{
				OutReason = TEXT("Node is null.");
				return false;
			}

			Step.Node->Modify();
			if (Step.TargetKind == EUnrealAssistantBlueprintGraphTargetKind::NodePositionX)
			{
				Step.Node->NodePosX = FMath::RoundToInt(Step.NewValue->AsNumber());
			}
			else
			{
				Step.Node->NodePosY = FMath::RoundToInt(Step.NewValue->AsNumber());
			}

			Step.Node->GetGraph()->NotifyGraphChanged();
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::NodeProperty:
		{
			if (Step.Node == nullptr)
			{
				OutReason = TEXT("Node is null.");
				return false;
			}

			FUnrealAssistantResolvedNodePropertyBinding LiveBinding;
			if (!TryResolveNodePropertyBinding(Step.Node, Step.PropertyName, LiveBinding, OutReason))
			{
				return false;
			}

			Step.Node->PreEditChange(LiveBinding.Property);
			Step.Node->Modify();
			if (!TryApplyCanonicalNodePropertyValue(LiveBinding, Step.NewValue, OutReason))
			{
				return false;
			}

			FPropertyChangedEvent PropertyChangedEvent(LiveBinding.Property, EPropertyChangeType::ValueSet);
			Step.Node->PostEditChangeProperty(PropertyChangedEvent);
			Step.Graph->NotifyGraphChanged();
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultValue:
		{
			if (Step.Pin == nullptr)
			{
				OutReason = TEXT("Pin is null.");
				return false;
			}

			GraphSchema->TrySetDefaultValue(*Step.Pin, Step.NewValue->AsString(), true);
			Step.Graph->NotifyGraphChanged();
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultObject:
		{
			if (Step.Pin == nullptr)
			{
				OutReason = TEXT("Pin is null.");
				return false;
			}

			UObject* ResolvedObject = nullptr;
			FString StableReference;
			if (!TryResolveObjectReference(Step.NewValue->AsString(), ResolvedObject, StableReference, OutReason))
			{
				return false;
			}

			GraphSchema->TrySetDefaultObject(*Step.Pin, ResolvedObject, true);
			Step.Graph->NotifyGraphChanged();
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::PinDefaultText:
		{
			if (Step.Pin == nullptr)
			{
				OutReason = TEXT("Pin is null.");
				return false;
			}

			GraphSchema->TrySetDefaultText(*Step.Pin, FText::FromString(Step.NewValue->AsString()), true);
			Step.Graph->NotifyGraphChanged();
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::Link:
		{
			UEdGraphNode* SourceNode = nullptr;
			UEdGraphNode* TargetNode = nullptr;
			UEdGraphPin* SourcePin = nullptr;
			UEdGraphPin* TargetPin = nullptr;
			if (!TryResolveGraphPin(Step.Graph, Step.LinkSpec.SourcePinId, SourceNode, SourcePin, OutReason) ||
				!TryResolveGraphPin(Step.Graph, Step.LinkSpec.TargetPinId, TargetNode, TargetPin, OutReason))
			{
				return false;
			}

			if (IsJsonNullValue(Step.NewValue))
			{
				if (SourcePin->LinkedTo.Contains(TargetPin))
				{
					GraphSchema->BreakSinglePinLink(SourcePin, TargetPin);
				}
				Step.Graph->NotifyGraphChanged();
				return true;
			}

			if (!SourcePin->LinkedTo.Contains(TargetPin) && !GraphSchema->TryCreateConnection(SourcePin, TargetPin))
			{
				OutReason = FString::Printf(TEXT("Could not connect '%s' to '%s'."), *Step.LinkSpec.SourcePinId, *Step.LinkSpec.TargetPinId);
				return false;
			}

			Step.Graph->NotifyGraphChanged();
			return true;
		}

		case EUnrealAssistantBlueprintGraphTargetKind::NodeObject:
		{
			if (IsJsonNullValue(Step.NewValue))
			{
				UEdGraphNode* LiveNode = Step.Node;
				if (LiveNode == nullptr && !TryResolveNode(Step.Graph, Step.NodeId, LiveNode, OutReason))
				{
					return false;
				}

				if (!LiveNode->CanUserDeleteNode())
				{
					OutReason = FString::Printf(TEXT("Node '%s' cannot be deleted by the user."), *Step.NodeId);
					return false;
				}

				FBlueprintEditorUtils::RemoveNode(Blueprint, LiveNode, true);
				Step.Graph->NotifyGraphChanged();
				return true;
			}

			UEdGraphNode* ExistingNode = nullptr;
			FString DummyReason;
			if (TryResolveNode(Step.Graph, Step.NodeSpec.NodeId, ExistingNode, DummyReason))
			{
				OutReason = FString::Printf(TEXT("Node '%s' already exists in graph '%s'."), *Step.NodeSpec.NodeId, *Step.Graph->GetName());
				return false;
			}

			UEdGraphNode* NewNode = nullptr;
			if (!TryCreateNodeFromSpec(Blueprint, Step.Graph, Step.NodeSpec, NewNode, OutReason))
			{
				return false;
			}

			Step.Graph->NotifyGraphChanged();
			return true;
		}
		}

		OutReason = TEXT("Unsupported Blueprint graph patch target.");
		return false;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBlueprintGraphPatchStep>& OutPatchSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutPatchSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantBlueprintGraphPatchStep Step;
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
		const TArray<FUnrealAssistantBlueprintGraphPatchStep>& PatchSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FUnrealAssistantCommandError& OutError)
	{
		OutPreviewSnapshot = CloneJsonObject(BeforeSnapshot);

		for (const FUnrealAssistantBlueprintGraphPatchStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!ApplyStepToSnapshot(Step, OutPreviewSnapshot, ApplyReason))
			{
				OutError = {
					TEXT("INTERNAL_ERROR"),
					ApplyReason,
					FString(),
					Step.Path,
					TEXT("Check the exported Blueprint graph snapshot shape for unsupported differences.")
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
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!TryExportSnapshotJsonObject(AssetData, Blueprint, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantBlueprintGraphPatchStep> PatchSteps;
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
			OutResult.CompileResult = MakeSkippedResult(TEXT("Dry-run does not compile Blueprint graph patches."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("Dry-run does not save Blueprint graph patches."));
			return true;
		}

		if (PatchSteps.IsEmpty())
		{
			OutResult.AfterSnapshot = CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.CompileResult = MakeSkippedResult(TEXT("No effective Blueprint graph changes were planned."));
			OutResult.SaveResult = MakeSkippedResult(TEXT("No effective Blueprint graph changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		bool bAnyStructuralChange = false;
		for (const FUnrealAssistantBlueprintGraphPatchStep& Step : PatchSteps)
		{
			FString ApplyReason;
			if (!TryApplyStepToLiveBlueprint(Blueprint, Step, ApplyReason))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), Step.Path));
				return false;
			}

			bAnyStructuralChange |= Step.bStructuralChange;
		}

		if (bAnyStructuralChange)
		{
			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		}
		else
		{
			FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
		}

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
			OutResult.Warnings.Add(TEXT("Live Blueprint graph result differs from the dry-run preview snapshot after compile/save."));
		}

		return true;
	}
}

bool FUnrealAssistantBlueprintGraphWriter::ExecutePatch(
	const FAssetData& AssetData,
	UBlueprint* Blueprint,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecutePatchInternal(AssetData, Blueprint, PatchOperations, bDryRun, RequestId, bAutoCompile, bAutoSave, OutResult);
}
