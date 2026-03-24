#include "AI/UnrealAssistantBehaviorTreeWriter.h"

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
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* BehaviorTreePatchHint = TEXT("Use export_asset_json first and patch /blackboard/asset_path.");

	struct FUnrealAssistantBehaviorTreePatchStep
	{
		FString Path;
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

	TSharedPtr<FJsonValue> GetCurrentBlackboardAssetPathValue(const TSharedPtr<FJsonObject>& Snapshot)
	{
		const TSharedPtr<FJsonObject> BlackboardObject = GetBlackboardObject(Snapshot);
		if (!BlackboardObject.IsValid())
		{
			return MakeShared<FJsonValueString>(FString());
		}

		FString AssetPath;
		if (BlackboardObject->TryGetStringField(TEXT("asset_path"), AssetPath))
		{
			return MakeShared<FJsonValueString>(AssetPath);
		}

		return MakeShared<FJsonValueString>(FString());
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantBehaviorTreePatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		TSharedPtr<FJsonObject> BlackboardObject = GetBlackboardObject(OutPreviewSnapshot);
		if (!BlackboardObject.IsValid())
		{
			BlackboardObject = MakeShared<FJsonObject>();
			OutPreviewSnapshot->SetObjectField(TEXT("blackboard"), BlackboardObject);
		}

		for (const FUnrealAssistantBehaviorTreePatchStep& Step : Steps)
		{
			if (!Step.Path.Equals(TEXT("/blackboard/asset_path"), ESearchCase::CaseSensitive))
			{
				OutReason = FString::Printf(TEXT("Preview does not support route '%s'."), *Step.Path);
				return false;
			}

			const FString CanonicalPath = Step.NewValue.IsValid() ? Step.NewValue->AsString() : FString();
			BlackboardObject->SetStringField(TEXT("asset_path"), CanonicalPath);
			BlackboardObject->SetStringField(TEXT("class"), Step.BlackboardClassPath);
			BlackboardObject->SetNumberField(TEXT("local_key_count"), Step.LocalKeyCount);
			BlackboardObject->SetNumberField(TEXT("total_key_count"), Step.TotalKeyCount);
			BlackboardObject->SetNumberField(TEXT("first_local_key_id"), Step.FirstLocalKeyId);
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
		Change.Path = Step.Path;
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
			if (!Step.Path.Equals(TEXT("/blackboard/asset_path"), ESearchCase::CaseSensitive))
			{
				return false;
			}

			const TSharedPtr<FJsonValue> ExpectedValue = GetCurrentBlackboardAssetPathValue(ExpectedSnapshot);
			const TSharedPtr<FJsonValue> ActualValue = GetCurrentBlackboardAssetPathValue(ActualSnapshot);
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(ExpectedValue, ActualValue))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantBehaviorTreePatchStep>& OutSteps,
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
					FString::Printf(TEXT("BehaviorTree route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (!NormalizedPath.Equals(TEXT("/blackboard/asset_path"), ESearchCase::CaseSensitive))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					TEXT("BehaviorTree currently only supports /blackboard/asset_path."),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			UBlackboardData* BlackboardData = nullptr;
			FString CanonicalReason;
			if (!TryResolveBlackboardValue(Operation.Value, CanonicalValue, BlackboardData, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentBlackboardAssetPathValue(BeforeSnapshot);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current BehaviorTree value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantBehaviorTreePatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Path = TEXT("/blackboard/asset_path");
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
			if (!Step.Path.Equals(TEXT("/blackboard/asset_path"), ESearchCase::CaseSensitive))
			{
				OutReason = FString::Printf(TEXT("Unsupported BehaviorTree route '%s'."), *Step.Path);
				return false;
			}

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
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
