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
#include "StructUtils/PropertyBag.h"

namespace
{
	constexpr const TCHAR* StateTreePatchHint = TEXT("Use export_asset_json first and patch root parameter values via /parameters/properties/<ParameterName>/value.");

	struct FResolvedStateTreeParameterBinding
	{
		FString PropertyName;
		const FProperty* Property = nullptr;
	};

	struct FUnrealAssistantStateTreePatchStep
	{
		FResolvedStateTreeParameterBinding Binding;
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

	bool TryGetRootParameterBag(
		UStateTree* StateTree,
		UStateTreeEditorData*& OutEditorData,
		FInstancedPropertyBag*& OutPropertyBag,
		FString& OutReason)
	{
		OutEditorData = nullptr;
		OutPropertyBag = nullptr;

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

		OutPropertyBag = const_cast<FInstancedPropertyBag*>(&OutEditorData->GetRootParametersPropertyBag());
		if (OutPropertyBag == nullptr || !OutPropertyBag->IsValid() || OutPropertyBag->GetPropertyBagStruct() == nullptr)
		{
			OutReason = TEXT("StateTree root parameter bag is unavailable.");
			return false;
		}

		return true;
	}

	bool TryParseParameterPath(const FString& Path, FString& OutPropertyName, FString& OutReason)
	{
		OutPropertyName.Reset();

		TArray<FString> Tokens;
		NormalizePatchPath(Path).Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 4 ||
			!Tokens[0].Equals(TEXT("parameters"), ESearchCase::CaseSensitive) ||
			!Tokens[1].Equals(TEXT("properties"), ESearchCase::CaseSensitive) ||
			!Tokens[3].Equals(TEXT("value"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("StateTree writable routes must be shaped like /parameters/properties/<ParameterName>/value.");
			return false;
		}

		OutPropertyName = Tokens[2];
		if (OutPropertyName.IsEmpty())
		{
			OutReason = TEXT("StateTree parameter patch paths must include a parameter name.");
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonObject> FindParameterEntry(const TSharedPtr<FJsonObject>& Snapshot, const FString& PropertyName)
	{
		if (!Snapshot.IsValid())
		{
			return nullptr;
		}

		const TSharedPtr<FJsonObject>* ParametersObject = nullptr;
		if (!Snapshot->TryGetObjectField(TEXT("parameters"), ParametersObject) || ParametersObject == nullptr || !ParametersObject->IsValid())
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* Properties = nullptr;
		if (!(*ParametersObject)->TryGetArrayField(TEXT("properties"), Properties) || Properties == nullptr)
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

	TSharedPtr<FJsonValue> GetCurrentParameterValue(const TSharedPtr<FJsonObject>& Snapshot, const FString& PropertyName)
	{
		const TSharedPtr<FJsonObject> EntryObject = FindParameterEntry(Snapshot, PropertyName);
		if (!EntryObject.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* Value = EntryObject->Values.Find(TEXT("value"));
		return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
	}

	bool TryResolveParameterBinding(
		FInstancedPropertyBag* PropertyBag,
		const FString& PropertyName,
		FResolvedStateTreeParameterBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		if (PropertyBag == nullptr || PropertyBag->GetPropertyBagStruct() == nullptr)
		{
			OutReason = TEXT("StateTree root parameter bag is unavailable.");
			return false;
		}

		const FPropertyBagPropertyDesc* PropertyDesc = PropertyBag->FindPropertyDescByName(FName(*PropertyName));
		if (PropertyDesc == nullptr)
		{
			OutReason = FString::Printf(TEXT("StateTree root parameter '%s' does not exist."), *PropertyName);
			return false;
		}

		if (PropertyDesc->CachedProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("StateTree root parameter '%s' does not have a reflected cached property."), *PropertyName);
			return false;
		}

		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = PropertyDesc->CachedProperty;
		return true;
	}

	bool TryCanonicalizePropertyValue(
		const FProperty* Property,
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

	bool TryApplyPropertyValue(
		const FProperty* Property,
		void* ValuePtr,
		const TSharedPtr<FJsonValue>& CanonicalValue,
		FString& OutReason)
	{
		if (Property == nullptr || ValuePtr == nullptr)
		{
			OutReason = TEXT("Target property storage is invalid.");
			return false;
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

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantStateTreePatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantStateTreePatchStep& Step : Steps)
		{
			const TSharedPtr<FJsonObject> EntryObject = FindParameterEntry(OutPreviewSnapshot, Step.Binding.PropertyName);
			if (!EntryObject.IsValid())
			{
				OutReason = FString::Printf(TEXT("Preview snapshot is missing StateTree parameter '%s'."), *Step.Binding.PropertyName);
				return false;
			}

			EntryObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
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
		Change.Path = FString::Printf(TEXT("/parameters/properties/%s/value"), *Step.Binding.PropertyName);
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
			const TSharedPtr<FJsonValue> ExpectedValue = GetCurrentParameterValue(ExpectedSnapshot, Step.Binding.PropertyName);
			const TSharedPtr<FJsonValue> ActualValue = GetCurrentParameterValue(ActualSnapshot, Step.Binding.PropertyName);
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

		UStateTreeEditorData* EditorData = nullptr;
		FInstancedPropertyBag* PropertyBag = nullptr;
		FString ResolveReason;
		if (!TryGetRootParameterBag(StateTree, EditorData, PropertyBag, ResolveReason))
		{
			OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_TARGET"), ResolveReason, AssetData.PackageName.ToString(), TEXT("/parameters")));
			return false;
		}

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

			FString PropertyName;
			if (!TryParseParameterPath(Operation.Path, PropertyName, ResolveReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path));
				return false;
			}

			FResolvedStateTreeParameterBinding Binding;
			if (!TryResolveParameterBinding(PropertyBag, PropertyName, Binding, ResolveReason))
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

			const TSharedPtr<FJsonValue> OldValue = GetCurrentParameterValue(BeforeSnapshot, Binding.PropertyName);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current StateTree parameter and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantStateTreePatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Binding = Binding;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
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
		FInstancedPropertyBag* PropertyBag = nullptr;
		if (!TryGetRootParameterBag(StateTree, EditorData, PropertyBag, OutReason))
		{
			return false;
		}

		StateTree->Modify();
		EditorData->Modify();

		for (const FUnrealAssistantStateTreePatchStep& Step : Steps)
		{
			const FPropertyBagPropertyDesc* PropertyDesc = PropertyBag->FindPropertyDescByName(FName(*Step.Binding.PropertyName));
			if (PropertyDesc == nullptr || PropertyDesc->CachedProperty == nullptr)
			{
				OutReason = FString::Printf(TEXT("StateTree root parameter '%s' is no longer available."), *Step.Binding.PropertyName);
				return false;
			}

			FStructView MutableBagValue = PropertyBag->GetMutableValue();
			void* BagMemory = MutableBagValue.GetMemory();
			void* ValuePtr = BagMemory != nullptr
				? PropertyDesc->CachedProperty->ContainerPtrToValuePtr<void>(BagMemory)
				: nullptr;
			if (ValuePtr == nullptr)
			{
				OutReason = FString::Printf(TEXT("StateTree root parameter '%s' does not have writable storage."), *Step.Binding.PropertyName);
				return false;
			}

			if (!TryApplyPropertyValue(PropertyDesc->CachedProperty, ValuePtr, Step.NewValue, OutReason))
			{
				return false;
			}
		}

		EditorData->OnParametersChanged(*StateTree);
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
