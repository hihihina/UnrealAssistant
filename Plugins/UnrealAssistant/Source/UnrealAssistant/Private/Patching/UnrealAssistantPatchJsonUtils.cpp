#include "Patching/UnrealAssistantPatchJsonUtils.h"

#include "AssetRegistry/AssetData.h"
#include "Editor.h"
#include "Export/UnrealAssistantAssetExporter.h"
#include "FileHelpers.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "Protocol/UnrealAssistantProtocolTypes.h"

namespace UnrealAssistant::Patching
{
	bool TryDeserializeJsonObject(const FString& JsonText, TSharedPtr<FJsonObject>& OutJsonObject)
	{
		OutJsonObject.Reset();
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		return FJsonSerializer::Deserialize(Reader, OutJsonObject) && OutJsonObject.IsValid();
	}

	bool TryExportSnapshotJsonObject(
		const FAssetData& AssetData,
		UObject* Asset,
		TSharedPtr<FJsonObject>& OutSnapshot,
		FUnrealAssistantCommandError& OutError)
	{
		FUnrealAssistantAssetExportResult ExportResult;
		if (!FUnrealAssistantAssetExporter::Export(
			AssetData,
			Asset,
			UnrealAssistant::Protocol::BridgeFullExportMode,
			ExportResult,
			OutError))
		{
			return false;
		}

		if (!TryDeserializeJsonObject(ExportResult.Json, OutSnapshot))
		{
			OutError = {
				TEXT("INTERNAL_ERROR"),
				TEXT("Failed to parse the exported asset snapshot JSON."),
				AssetData.PackageName.ToString(),
				FString(),
				TEXT("Check the export_asset_json implementation for invalid JSON output.")
			};
			return false;
		}

		return true;
	}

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

	TSharedPtr<FJsonObject> BuildDiffObject(const TArray<FUnrealAssistantJsonPatchChange>& Changes)
	{
		TSharedPtr<FJsonObject> DiffObject = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> JsonChanges;
		JsonChanges.Reserve(Changes.Num());

		for (const FUnrealAssistantJsonPatchChange& Change : Changes)
		{
			TSharedPtr<FJsonObject> ChangeObject = MakeShared<FJsonObject>();
			ChangeObject->SetStringField(TEXT("op"), Change.Op);
			ChangeObject->SetStringField(TEXT("path"), Change.Path);
			ChangeObject->SetField(TEXT("before"), CloneJsonValue(Change.Before));
			ChangeObject->SetField(TEXT("after"), CloneJsonValue(Change.After));
			JsonChanges.Add(MakeShared<FJsonValueObject>(ChangeObject));
		}

		DiffObject->SetNumberField(TEXT("count"), Changes.Num());
		DiffObject->SetArrayField(TEXT("changes"), JsonChanges);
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

	TSharedPtr<FJsonObject> MakeSaveResult(UPackage* Package, bool bAttempted, bool bSuccess, const FString& Reason)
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

	bool TrySaveAssetPackage(
		UObject* Asset,
		const FString& AssetLabel,
		TSharedPtr<FJsonObject>& OutSaveResult,
		FUnrealAssistantCommandError& OutError)
	{
		if (Asset == nullptr)
		{
			OutError = {
				TEXT("SAVE_FAILED"),
				FString::Printf(TEXT("%s is null and cannot be saved."), *AssetLabel),
				FString(),
				FString(),
				FString()
			};
			return false;
		}

		UPackage* Package = Asset->GetPackage();
		TArray<UPackage*> PackagesToSave = { Package };
		const bool bSaveSuccess = Package != nullptr && UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, false);
		OutSaveResult = MakeSaveResult(Package, true, bSaveSuccess);

		if (bSaveSuccess)
		{
			return true;
		}

		OutError = {
			TEXT("SAVE_FAILED"),
			FString::Printf(TEXT("%s package '%s' failed to save."), *AssetLabel, Package != nullptr ? *Package->GetName() : TEXT("<null>")),
			Asset->GetPathName(),
			FString(),
			TEXT("Check whether the package is writable or currently locked by source control.")
		};
		return false;
	}
}
