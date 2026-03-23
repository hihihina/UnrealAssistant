#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"

#include "UnrealAssistantSettings.generated.h"

UCLASS(Config=EditorPerProjectUserSettings, DefaultConfig, meta=(DisplayName="UnrealAssistant"))
class UNREALASSISTANT_API UUnrealAssistantSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Config, Category="HTTP")
	bool bAutoStartHttpServer = true;

	UPROPERTY(EditAnywhere, Config, Category="HTTP", meta=(ClampMin="1024", ClampMax="65535"))
	int32 HttpPort = 31337;

	UPROPERTY(EditAnywhere, Config, Category="HTTP")
	FString HttpBindAddress = TEXT("127.0.0.1");

	UPROPERTY(EditAnywhere, Config, Category="HTTP")
	bool bRequireAuthToken = false;

	UPROPERTY(EditAnywhere, Config, Category="HTTP", meta=(EditCondition="bRequireAuthToken", EditConditionHides))
	FString AuthToken;

	UPROPERTY(EditAnywhere, Config, Category="Editor")
	bool bEnableDebugTab = true;

	UPROPERTY(EditAnywhere, Config, Category="Editor", meta=(ClampMin="5", ClampMax="100"))
	int32 RecentRequestLimit = 20;

	UPROPERTY(EditAnywhere, Config, Category="Write")
	bool bAutoCompileBlueprints = true;

	UPROPERTY(EditAnywhere, Config, Category="Write")
	bool bAutoSaveOnApply = false;

	UPROPERTY(EditAnywhere, Config, Category="Write")
	TArray<FString> AllowedWritePackageRoots = { TEXT("/Game") };

	UPROPERTY(EditAnywhere, Config, Category="Audit")
	FString AuditRelativeDirectory = TEXT("UnrealAIAudit");

	UPROPERTY(EditAnywhere, Config, Category="Audit", meta=(ClampMin="1", ClampMax="200"))
	int32 AuditQueryLimit = 20;

	virtual FName GetCategoryName() const override;

#if WITH_EDITOR
	virtual FText GetSectionText() const override;
	virtual FText GetSectionDescription() const override;
#endif
};
