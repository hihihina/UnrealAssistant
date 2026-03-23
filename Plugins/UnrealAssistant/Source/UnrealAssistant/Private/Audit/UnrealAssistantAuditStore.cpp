#include "Audit/UnrealAssistantAuditStore.h"

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Settings/UnrealAssistantSettings.h"

namespace
{
	bool TrySerializeJsonObject(const TSharedRef<FJsonObject>& JsonObject, FString& OutJson)
	{
		OutJson.Reset();
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutJson);
		return FJsonSerializer::Serialize(JsonObject, Writer);
	}

	bool TryDeserializeJsonObject(const FString& JsonText, TSharedPtr<FJsonObject>& OutJsonObject)
	{
		OutJsonObject.Reset();
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		return FJsonSerializer::Deserialize(Reader, OutJsonObject) && OutJsonObject.IsValid();
	}

	TSharedPtr<FJsonObject> CloneJsonObject(const TSharedRef<FJsonObject>& Source)
	{
		FString Serialized;
		if (!TrySerializeJsonObject(Source, Serialized))
		{
			return MakeShared<FJsonObject>();
		}

		TSharedPtr<FJsonObject> Clone;
		if (!TryDeserializeJsonObject(Serialized, Clone))
		{
			return MakeShared<FJsonObject>();
		}

		return Clone;
	}

	bool TryLoadJsonFile(const FString& FilePath, TSharedPtr<FJsonObject>& OutJsonObject)
	{
		FString JsonText;
		if (!FFileHelper::LoadFileToString(JsonText, *FilePath))
		{
			return false;
		}

		return TryDeserializeJsonObject(JsonText, OutJsonObject);
	}

	FString GetIsoTimestampField(const TSharedPtr<FJsonObject>& JsonObject)
	{
		FString Timestamp;
		if (JsonObject.IsValid())
		{
			JsonObject->TryGetStringField(TEXT("timestamp_utc"), Timestamp);
		}
		return Timestamp;
	}

	TSharedPtr<FJsonObject> MakePublicAuditRecord(const TSharedRef<FJsonObject>& SourceRecord, bool bIncludeSnapshots, const FString& FilePath)
	{
		TSharedPtr<FJsonObject> PublicRecord = CloneJsonObject(SourceRecord);
		if (!bIncludeSnapshots && PublicRecord.IsValid())
		{
			PublicRecord->RemoveField(TEXT("before_snapshot"));
			PublicRecord->RemoveField(TEXT("after_snapshot"));
		}

		if (PublicRecord.IsValid())
		{
			PublicRecord->SetStringField(TEXT("file_path"), FilePath);
		}

		return PublicRecord;
	}
}

FUnrealAssistantAuditStore::FUnrealAssistantAuditStore(const UUnrealAssistantSettings& InSettings)
{
	AuditRootDirectory = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / InSettings.AuditRelativeDirectory);
}

bool FUnrealAssistantAuditStore::WriteRecord(
	const TSharedRef<FJsonObject>& Record,
	FString& OutFilePath,
	FUnrealAssistantCommandError& OutError) const
{
	FString TimestampUtc;
	Record->TryGetStringField(TEXT("timestamp_utc"), TimestampUtc);
	if (TimestampUtc.IsEmpty())
	{
		TimestampUtc = FDateTime::UtcNow().ToIso8601();
		Record->SetStringField(TEXT("timestamp_utc"), TimestampUtc);
	}

	FDateTime ParsedTimestamp = FDateTime::UtcNow();
	FDateTime::ParseIso8601(*TimestampUtc, ParsedTimestamp);

	const FString DateDirectory = ParsedTimestamp.ToString(TEXT("%Y-%m-%d"));
	const FString FullDirectory = AuditRootDirectory / DateDirectory;
	IFileManager& FileManager = IFileManager::Get();
	if (!FileManager.DirectoryExists(*FullDirectory) && !FileManager.MakeDirectory(*FullDirectory, true))
	{
		OutError.Code = TEXT("INTERNAL_ERROR");
		OutError.Message = FString::Printf(TEXT("Failed to create audit directory '%s'."), *FullDirectory);
		OutError.Hint = TEXT("Check write permissions for the project's Saved directory.");
		return false;
	}

	FString RequestId;
	FString AuditId;
	Record->TryGetStringField(TEXT("request_id"), RequestId);
	Record->TryGetStringField(TEXT("audit_id"), AuditId);

	const FString FileName = FString::Printf(
		TEXT("%s_%s_%s.json"),
		*ParsedTimestamp.ToString(TEXT("%Y%m%dT%H%M%SZ")),
		RequestId.IsEmpty() ? TEXT("request") : *RequestId,
		AuditId.IsEmpty() ? TEXT("audit") : *AuditId);

	OutFilePath = FullDirectory / FileName;

	FString JsonText;
	if (!TrySerializeJsonObject(Record, JsonText) || !FFileHelper::SaveStringToFile(JsonText, *OutFilePath))
	{
		OutError.Code = TEXT("INTERNAL_ERROR");
		OutError.Message = FString::Printf(TEXT("Failed to write audit record '%s'."), *OutFilePath);
		OutError.Hint = TEXT("Check disk space and write permissions for the project's Saved directory.");
		return false;
	}

	return true;
}

bool FUnrealAssistantAuditStore::LoadRecordById(
	const FString& AuditId,
	TSharedPtr<FJsonObject>& OutRecord,
	FUnrealAssistantCommandError& OutError) const
{
	TArray<TSharedPtr<FJsonObject>> Records;
	if (!QueryRecords(AuditId, FString(), 1, true, Records, OutError))
	{
		return false;
	}

	if (Records.IsEmpty())
	{
		OutError.Code = TEXT("AUDIT_NOT_FOUND");
		OutError.Message = FString::Printf(TEXT("Audit record '%s' was not found."), *AuditId);
		OutError.Path = TEXT("audit_id");
		OutError.Hint = TEXT("Use get_audit to inspect available audit ids for the target asset.");
		return false;
	}

	OutRecord = Records[0];
	return true;
}

bool FUnrealAssistantAuditStore::QueryRecords(
	const FString& AuditId,
	const FString& AssetPath,
	int32 Limit,
	bool bIncludeSnapshots,
	TArray<TSharedPtr<FJsonObject>>& OutRecords,
	FUnrealAssistantCommandError& OutError) const
{
	OutRecords.Reset();

	IFileManager& FileManager = IFileManager::Get();
	if (!FileManager.DirectoryExists(*AuditRootDirectory))
	{
		return true;
	}

	TArray<FString> AuditFiles;
	FileManager.FindFilesRecursive(AuditFiles, *AuditRootDirectory, TEXT("*.json"), true, false);

	struct FAuditEntry
	{
		FString TimestampUtc;
		FString FilePath;
		TSharedPtr<FJsonObject> Record;
	};

	TArray<FAuditEntry> Entries;
	for (const FString& FilePath : AuditFiles)
	{
		TSharedPtr<FJsonObject> Record;
		if (!TryLoadJsonFile(FilePath, Record) || !Record.IsValid())
		{
			continue;
		}

		FString RecordAuditId;
		FString RecordAssetPath;
		Record->TryGetStringField(TEXT("audit_id"), RecordAuditId);
		Record->TryGetStringField(TEXT("asset_path"), RecordAssetPath);

		if (!AuditId.IsEmpty() && !RecordAuditId.Equals(AuditId, ESearchCase::CaseSensitive))
		{
			continue;
		}

		if (!AssetPath.IsEmpty() && !RecordAssetPath.Equals(AssetPath, ESearchCase::CaseSensitive))
		{
			continue;
		}

		Entries.Add({
			GetIsoTimestampField(Record),
			FilePath,
			Record
		});
	}

	Entries.Sort([](const FAuditEntry& Left, const FAuditEntry& Right)
	{
		if (Left.TimestampUtc == Right.TimestampUtc)
		{
			return Left.FilePath > Right.FilePath;
		}

		return Left.TimestampUtc > Right.TimestampUtc;
	});

	const int32 ClampedLimit = FMath::Clamp(Limit, 1, 200);
	for (const FAuditEntry& Entry : Entries)
	{
		OutRecords.Add(MakePublicAuditRecord(Entry.Record.ToSharedRef(), bIncludeSnapshots, Entry.FilePath));
		if (OutRecords.Num() >= ClampedLimit)
		{
			break;
		}
	}

	return true;
}
