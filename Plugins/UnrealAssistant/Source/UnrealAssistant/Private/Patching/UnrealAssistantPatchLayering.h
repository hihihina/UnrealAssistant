#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

#include "Patching/UnrealAssistantAssetPatchTypes.h"
#include "Protocol/UnrealAssistantProtocolModel.h"

struct FUnrealAssistantAssetSupport;

namespace UnrealAssistant::Patching
{
	enum class EPatchRouteState : uint8
	{
		Active,
		DeclaredOnly,
		HardBlocked,
		Undeclared
	};

	struct FPatchPathLayerMatch
	{
		EPatchRouteState RouteState = EPatchRouteState::Undeclared;
		int32 LayerIndex = 0;
		FString LayerId;
		FString DisplayName;
		FString LayerStatus;
		FString RoutingMode;
		FString AuditMode;
		FString RollbackMode;
		FString MatchingPattern;
		FString Notes;
	};

	bool TryResolvePatchPathLayer(
		const FUnrealAssistantAssetSupport& Support,
		const FString& Path,
		FPatchPathLayerMatch& OutMatch);

	bool TryValidatePatchOperationsAgainstThreeLayerModel(
		const FUnrealAssistantAssetSupport& Support,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantCommandError>& OutErrors);

	void DecorateDiffWithLayerMetadata(
		const FUnrealAssistantAssetSupport& Support,
		const TSharedPtr<FJsonObject>& DiffObject);

	TSharedPtr<FJsonObject> BuildLayerAuditSummary(
		const FUnrealAssistantAssetSupport& Support,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		const TSharedPtr<FJsonObject>& DiffObject);

	FString BuildPatchSupportHint(const FUnrealAssistantAssetSupport& Support);
}
