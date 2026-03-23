#pragma once

#include "CoreMinimal.h"

namespace UnrealAssistant::Protocol
{
	inline constexpr const TCHAR* PingCommand = TEXT("ping");
	inline constexpr const TCHAR* ListAssetsCommand = TEXT("list_assets");
	inline constexpr const TCHAR* InspectAssetCommand = TEXT("inspect_asset");
	inline constexpr const TCHAR* ExportAssetJsonCommand = TEXT("export_asset_json");
	inline constexpr const TCHAR* ApplyPatchCommand = TEXT("apply_patch");
	inline constexpr const TCHAR* GetAuditCommand = TEXT("get_audit");
	inline constexpr const TCHAR* RevertAuditCommand = TEXT("revert_audit");
	inline constexpr const TCHAR* MetadataOnlyExportMode = TEXT("metadata_only");
	inline constexpr const TCHAR* EditableViewExportMode = TEXT("editable_view");
	inline constexpr const TCHAR* BridgeFullExportMode = TEXT("bridge_full");
	inline constexpr const TCHAR* PingRoute = TEXT("/api/v1/ping");
	inline constexpr const TCHAR* CommandRoute = TEXT("/api/v1/command");
	inline constexpr const TCHAR* JsonContentType = TEXT("application/json");
	inline const FName ConsoleTabName(TEXT("UnrealAssistantConsole"));
}
