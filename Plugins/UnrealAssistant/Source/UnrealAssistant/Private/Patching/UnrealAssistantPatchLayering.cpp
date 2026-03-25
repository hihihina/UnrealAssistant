#include "Patching/UnrealAssistantPatchLayering.h"

#include "Dom/JsonValue.h"
#include "Export/UnrealAssistantAssetExporter.h"

namespace
{
	FString NormalizePatchPath(const FString& InPath)
	{
		FString Normalized = InPath;
		Normalized.TrimStartAndEndInline();
		if (!Normalized.StartsWith(TEXT("/"), ESearchCase::CaseSensitive))
		{
			Normalized = TEXT("/") + Normalized;
		}
		return Normalized;
	}

	void TokenizePath(const FString& InPath, TArray<FString>& OutTokens)
	{
		OutTokens.Reset();
		const FString Normalized = NormalizePatchPath(InPath);
		Normalized.ParseIntoArray(OutTokens, TEXT("/"), true);
	}

	bool IsPlaceholderToken(const FString& Token)
	{
		return Token.Len() >= 2 && Token.StartsWith(TEXT("<"), ESearchCase::CaseSensitive) && Token.EndsWith(TEXT(">"), ESearchCase::CaseSensitive);
	}

	int32 CountStaticPatternTokens(const FString& Pattern)
	{
		TArray<FString> PatternTokens;
		TokenizePath(Pattern, PatternTokens);

		int32 Count = 0;
		for (const FString& Token : PatternTokens)
		{
			if (!Token.Equals(TEXT("..."), ESearchCase::CaseSensitive) && !IsPlaceholderToken(Token))
			{
				++Count;
			}
		}

		return Count;
	}

	bool DoesPathMatchPattern(const FString& Path, const FString& Pattern)
	{
		TArray<FString> PathTokens;
		TArray<FString> PatternTokens;
		TokenizePath(Path, PathTokens);
		TokenizePath(Pattern, PatternTokens);

		TFunctionRef<bool(int32, int32)> MatchTokens = [&PathTokens, &PatternTokens, &MatchTokens](const int32 PathIndex, const int32 PatternIndex) -> bool
		{
			if (PatternIndex >= PatternTokens.Num())
			{
				return PathIndex == PathTokens.Num();
			}

			const FString& PatternToken = PatternTokens[PatternIndex];
			if (PatternToken.Equals(TEXT("..."), ESearchCase::CaseSensitive))
			{
				if (PatternIndex + 1 >= PatternTokens.Num())
				{
					return true;
				}

				for (int32 CandidatePathIndex = PathIndex; CandidatePathIndex <= PathTokens.Num(); ++CandidatePathIndex)
				{
					if (MatchTokens(CandidatePathIndex, PatternIndex + 1))
					{
						return true;
					}
				}

				return false;
			}

			if (!PathTokens.IsValidIndex(PathIndex))
			{
				return false;
			}

			if (IsPlaceholderToken(PatternToken))
			{
				return MatchTokens(PathIndex + 1, PatternIndex + 1);
			}

			if (!PatternToken.Equals(PathTokens[PathIndex], ESearchCase::CaseSensitive))
			{
				return false;
			}

			return MatchTokens(PathIndex + 1, PatternIndex + 1);
		};

		return MatchTokens(0, 0);
	}

	const FUnrealAssistantWriteLayerDescriptor* FindLayerDescriptorByIndex(
		const FUnrealAssistantAssetSupport& Support,
		const int32 LayerIndex)
	{
		for (const FUnrealAssistantWriteLayerDescriptor& Layer : Support.ThreeLayerModel.Layers)
		{
			if (Layer.LayerIndex == LayerIndex)
			{
				return &Layer;
			}
		}

		return nullptr;
	}

	bool IsLikelyLayerThreePath(const FString& Path)
	{
		TArray<FString> Tokens;
		TokenizePath(Path, Tokens);
		if (Tokens.IsEmpty())
		{
			return false;
		}

		const FString FirstToken = Tokens[0].ToLower();
		static const TSet<FString> HardBlockedRoots = {
			TEXT("generated_class"),
			TEXT("generatedclass"),
			TEXT("compiled"),
			TEXT("compile"),
			TEXT("bytecode"),
			TEXT("vm_bytecode"),
			TEXT("bulkdata"),
			TEXT("bulk_data"),
			TEXT("renderdata"),
			TEXT("render_data"),
			TEXT("platform_data"),
			TEXT("source"),
			TEXT("source_art"),
			TEXT("shader_map"),
			TEXT("runtime_cache"),
			TEXT("runtime_caches"),
			TEXT("instance_memory"),
			TEXT("package_identity"),
			TEXT("object_identity")
		};

		return HardBlockedRoots.Contains(FirstToken);
	}

	void FillLayerMatchFromDescriptor(
		const FUnrealAssistantWriteLayerDescriptor& Layer,
		const FString& MatchingPattern,
		const UnrealAssistant::Patching::EPatchRouteState RouteState,
		UnrealAssistant::Patching::FPatchPathLayerMatch& OutMatch)
	{
		OutMatch.RouteState = RouteState;
		OutMatch.LayerIndex = Layer.LayerIndex;
		OutMatch.LayerId = Layer.LayerId;
		OutMatch.DisplayName = Layer.DisplayName;
		OutMatch.LayerStatus = Layer.Status;
		OutMatch.RoutingMode = Layer.RoutingMode;
		OutMatch.AuditMode = Layer.AuditMode;
		OutMatch.RollbackMode = Layer.RollbackMode;
		OutMatch.MatchingPattern = MatchingPattern;
		OutMatch.Notes = Layer.Notes;
	}

	FString JoinRouteList(const TArray<FString>& Routes)
	{
		return Routes.IsEmpty() ? TEXT("<none>") : FString::Join(Routes, TEXT(", "));
	}

	FString GetRouteStateString(const UnrealAssistant::Patching::EPatchRouteState RouteState)
	{
		switch (RouteState)
		{
		case UnrealAssistant::Patching::EPatchRouteState::Active:
			return TEXT("active");
		case UnrealAssistant::Patching::EPatchRouteState::DeclaredOnly:
			return TEXT("declared_only");
		case UnrealAssistant::Patching::EPatchRouteState::HardBlocked:
			return TEXT("hard_blocked");
		default:
			return TEXT("undeclared");
		}
	}
}

bool UnrealAssistant::Patching::TryResolvePatchPathLayer(
	const FUnrealAssistantAssetSupport& Support,
	const FString& Path,
	FPatchPathLayerMatch& OutMatch)
{
	OutMatch = {};
	if (!Support.bSupportsThreeLayerModel || !Support.ThreeLayerModel.bIsInitialized)
	{
		return false;
	}

	const FString NormalizedPath = NormalizePatchPath(Path);
	if (IsLikelyLayerThreePath(NormalizedPath))
	{
		TArray<FString> Tokens;
		TokenizePath(NormalizedPath, Tokens);
		const FString MatchingRoot = Tokens.IsEmpty() ? NormalizedPath : FString(TEXT("/")) + Tokens[0];
		if (const FUnrealAssistantWriteLayerDescriptor* Layer = FindLayerDescriptorByIndex(Support, 3))
		{
			FillLayerMatchFromDescriptor(*Layer, MatchingRoot, EPatchRouteState::HardBlocked, OutMatch);
		}
		else
		{
			OutMatch.RouteState = EPatchRouteState::HardBlocked;
			OutMatch.LayerIndex = 3;
			OutMatch.LayerId = TEXT("layer_3");
			OutMatch.DisplayName = TEXT("Derived And Runtime Layer");
			OutMatch.LayerStatus = TEXT("blocked");
			OutMatch.RoutingMode = TEXT("hard_blocked");
			OutMatch.AuditMode = TEXT("not_writable");
			OutMatch.RollbackMode = TEXT("not_writable");
			OutMatch.MatchingPattern = MatchingRoot;
		}
		return true;
	}

	struct FPatternCandidate
	{
		const FUnrealAssistantWriteLayerDescriptor* Layer = nullptr;
		FString Pattern;
		int32 Specificity = -1;
	};

	auto FindBestMatch = [&NormalizedPath](const TArray<FUnrealAssistantWriteLayerDescriptor>& Layers, const bool bActivePatterns) -> FPatternCandidate
	{
		FPatternCandidate BestCandidate;
		for (const FUnrealAssistantWriteLayerDescriptor& Layer : Layers)
		{
			const TArray<FString>& Patterns = bActivePatterns ? Layer.ActiveRoutePatterns : Layer.DeclaredRoutePatterns;
			for (const FString& Pattern : Patterns)
			{
				if (!DoesPathMatchPattern(NormalizedPath, Pattern))
				{
					continue;
				}

				const int32 Specificity = CountStaticPatternTokens(Pattern);
				if (BestCandidate.Layer == nullptr || Specificity > BestCandidate.Specificity)
				{
					BestCandidate.Layer = &Layer;
					BestCandidate.Pattern = Pattern;
					BestCandidate.Specificity = Specificity;
				}
			}
		}

		return BestCandidate;
	};

	const FPatternCandidate ActiveCandidate = FindBestMatch(Support.ThreeLayerModel.Layers, true);
	if (ActiveCandidate.Layer != nullptr)
	{
		FillLayerMatchFromDescriptor(*ActiveCandidate.Layer, ActiveCandidate.Pattern, EPatchRouteState::Active, OutMatch);
		return true;
	}

	const FPatternCandidate DeclaredCandidate = FindBestMatch(Support.ThreeLayerModel.Layers, false);
	if (DeclaredCandidate.Layer != nullptr)
	{
		FillLayerMatchFromDescriptor(*DeclaredCandidate.Layer, DeclaredCandidate.Pattern, EPatchRouteState::DeclaredOnly, OutMatch);
		return true;
	}

	return false;
}

bool UnrealAssistant::Patching::TryValidatePatchOperationsAgainstThreeLayerModel(
	const FUnrealAssistantAssetSupport& Support,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	TArray<FUnrealAssistantCommandError>& OutErrors)
{
	OutErrors.Reset();
	if (!Support.bSupportsThreeLayerModel || PatchOperations.IsEmpty())
	{
		return true;
	}

	for (int32 Index = 0; Index < PatchOperations.Num(); ++Index)
	{
		const FUnrealAssistantPatchOperation& Operation = PatchOperations[Index];
		FPatchPathLayerMatch Match;
		if (!TryResolvePatchPathLayer(Support, Operation.Path, Match))
		{
			OutErrors.Add({
				TEXT("PATCH_ROUTE_NOT_DECLARED"),
				FString::Printf(TEXT("Path '%s' is not declared by the %s three-layer model."), *Operation.Path, *Support.AssetType),
				Support.AssetType,
				FString::Printf(TEXT("patch[%d].path"), Index),
				BuildPatchSupportHint(Support)
			});
			continue;
		}

		if (Match.RouteState == EPatchRouteState::Active)
		{
			continue;
		}

		if (Match.RouteState == EPatchRouteState::HardBlocked)
		{
			OutErrors.Add({
				TEXT("LAYER_3_BLOCKED"),
				FString::Printf(TEXT("Path '%s' targets the %s of %s and is hard blocked."), *Operation.Path, *Match.DisplayName, *Support.AssetType),
				Support.AssetType,
				FString::Printf(TEXT("patch[%d].path"), Index),
				FString::Printf(TEXT("Layer 3 scopes are never writable. %s"), *BuildPatchSupportHint(Support))
			});
			continue;
		}

		const FString NotesPrefix = Match.Notes.IsEmpty() ? FString() : Match.Notes + TEXT(" ");
		OutErrors.Add({
			TEXT("LAYER_NOT_EXECUTABLE"),
			FString::Printf(TEXT("Path '%s' belongs to %s (%s) on %s, but that route is declared only and not executable yet."), *Operation.Path, *Match.DisplayName, *Match.LayerId, *Support.AssetType),
			Support.AssetType,
			FString::Printf(TEXT("patch[%d].path"), Index),
			NotesPrefix + BuildPatchSupportHint(Support)
		});
	}

	return OutErrors.IsEmpty();
}

void UnrealAssistant::Patching::DecorateDiffWithLayerMetadata(
	const FUnrealAssistantAssetSupport& Support,
	const TSharedPtr<FJsonObject>& DiffObject)
{
	if (!DiffObject.IsValid())
	{
		return;
	}

	const TArray<TSharedPtr<FJsonValue>>* ChangeArray = nullptr;
	if (!DiffObject->TryGetArrayField(TEXT("changes"), ChangeArray) || ChangeArray == nullptr)
	{
		return;
	}

	for (const TSharedPtr<FJsonValue>& ChangeValue : *ChangeArray)
	{
		if (!ChangeValue.IsValid() || ChangeValue->Type != EJson::Object)
		{
			continue;
		}

		const TSharedPtr<FJsonObject> ChangeObject = ChangeValue->AsObject();
		if (!ChangeObject.IsValid())
		{
			continue;
		}

		FString Path;
		if (!ChangeObject->TryGetStringField(TEXT("path"), Path) || Path.IsEmpty())
		{
			continue;
		}

		FPatchPathLayerMatch Match;
		if (TryResolvePatchPathLayer(Support, Path, Match))
		{
			ChangeObject->SetNumberField(TEXT("layer_index"), Match.LayerIndex);
			ChangeObject->SetStringField(TEXT("layer_id"), Match.LayerId);
			ChangeObject->SetStringField(TEXT("layer_display_name"), Match.DisplayName);
			ChangeObject->SetStringField(TEXT("layer_status"), Match.LayerStatus);
			ChangeObject->SetStringField(TEXT("route_state"), GetRouteStateString(Match.RouteState));
			if (!Match.MatchingPattern.IsEmpty())
			{
				ChangeObject->SetStringField(TEXT("matching_pattern"), Match.MatchingPattern);
			}
		}
		else
		{
			ChangeObject->SetStringField(TEXT("route_state"), GetRouteStateString(EPatchRouteState::Undeclared));
		}
	}
}

TSharedPtr<FJsonObject> UnrealAssistant::Patching::BuildLayerAuditSummary(
	const FUnrealAssistantAssetSupport& Support,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	const TSharedPtr<FJsonObject>& DiffObject)
{
	if (!Support.bSupportsThreeLayerModel)
	{
		return nullptr;
	}

	TSharedPtr<FJsonObject> Summary = MakeShared<FJsonObject>();
	Summary->SetStringField(TEXT("asset_type"), Support.AssetType);
	Summary->SetStringField(TEXT("model_status"), Support.ThreeLayerModel.Status);
	Summary->SetBoolField(TEXT("has_independent_structure_layer"), Support.ThreeLayerModel.bHasIndependentStructureLayer);
	Summary->SetBoolField(TEXT("can_patch"), Support.bCanPatch);
	Summary->SetStringField(TEXT("source"), DiffObject.IsValid() ? TEXT("preview_diff") : TEXT("requested_operations"));

	TArray<TSharedPtr<FJsonValue>> SupportedRoots;
	for (const FString& Root : Support.SupportedPatchRoots)
	{
		SupportedRoots.Add(MakeShared<FJsonValueString>(Root));
	}
	Summary->SetArrayField(TEXT("supported_patch_roots"), SupportedRoots);

	TArray<TSharedPtr<FJsonValue>> DeclaredRoots;
	for (const FString& Root : Support.DeclaredPatchRoots)
	{
		DeclaredRoots.Add(MakeShared<FJsonValueString>(Root));
	}
	Summary->SetArrayField(TEXT("declared_patch_roots"), DeclaredRoots);

	TArray<TSharedPtr<FJsonValue>> GlobalLayerThreeScopes;
	for (const FString& Scope : Support.ThreeLayerModel.GlobalHardBlockedScopes)
	{
		GlobalLayerThreeScopes.Add(MakeShared<FJsonValueString>(Scope));
	}
	Summary->SetArrayField(TEXT("global_layer_3_hard_blocked_scopes"), GlobalLayerThreeScopes);

	TMap<FString, TArray<FString>> ChangedPathsByLayer;
	TSet<FString> ActiveLayerIds;

	auto RegisterPath = [&Support, &ChangedPathsByLayer, &ActiveLayerIds](const FString& Path)
	{
		FPatchPathLayerMatch Match;
		if (!TryResolvePatchPathLayer(Support, Path, Match))
		{
			ChangedPathsByLayer.FindOrAdd(TEXT("undeclared")).Add(Path);
			return;
		}

		const FString Bucket = Match.LayerId.IsEmpty() ? TEXT("undeclared") : Match.LayerId;
		ChangedPathsByLayer.FindOrAdd(Bucket).Add(Path);
		if (Match.RouteState == EPatchRouteState::Active && !Match.LayerId.IsEmpty())
		{
			ActiveLayerIds.Add(Match.LayerId);
		}
	};

	if (DiffObject.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* ChangeArray = nullptr;
		if (DiffObject->TryGetArrayField(TEXT("changes"), ChangeArray) && ChangeArray != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& ChangeValue : *ChangeArray)
			{
				if (!ChangeValue.IsValid() || ChangeValue->Type != EJson::Object)
				{
					continue;
				}

				const TSharedPtr<FJsonObject> ChangeObject = ChangeValue->AsObject();
				FString Path;
				if (ChangeObject.IsValid() && ChangeObject->TryGetStringField(TEXT("path"), Path) && !Path.IsEmpty())
				{
					RegisterPath(Path);
				}
			}
		}
	}
	else
	{
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Path.IsEmpty())
			{
				RegisterPath(Operation.Path);
			}
		}
	}

	TArray<TSharedPtr<FJsonValue>> ChangedLayerArray;
	for (const FString& LayerId : ActiveLayerIds)
	{
		ChangedLayerArray.Add(MakeShared<FJsonValueString>(LayerId));
	}
	Summary->SetArrayField(TEXT("active_changed_layers"), ChangedLayerArray);
	Summary->SetNumberField(TEXT("active_changed_layer_count"), ActiveLayerIds.Num());

	TArray<TSharedPtr<FJsonValue>> LayerObjects;
	for (const FUnrealAssistantWriteLayerDescriptor& Layer : Support.ThreeLayerModel.Layers)
	{
		TSharedPtr<FJsonObject> LayerObject = MakeShared<FJsonObject>();
		LayerObject->SetNumberField(TEXT("layer_index"), Layer.LayerIndex);
		LayerObject->SetStringField(TEXT("layer_id"), Layer.LayerId);
		LayerObject->SetStringField(TEXT("display_name"), Layer.DisplayName);
		LayerObject->SetStringField(TEXT("status"), Layer.Status);
		LayerObject->SetStringField(TEXT("routing_mode"), Layer.RoutingMode);
		LayerObject->SetStringField(TEXT("audit_mode"), Layer.AuditMode);
		LayerObject->SetStringField(TEXT("rollback_mode"), Layer.RollbackMode);
		LayerObject->SetBoolField(TEXT("has_active_routes"), Layer.ActiveRoutePatterns.Num() > 0);

		TArray<TSharedPtr<FJsonValue>> DeclaredPatternArray;
		for (const FString& Pattern : Layer.DeclaredRoutePatterns)
		{
			DeclaredPatternArray.Add(MakeShared<FJsonValueString>(Pattern));
		}
		LayerObject->SetArrayField(TEXT("declared_route_patterns"), DeclaredPatternArray);

		TArray<TSharedPtr<FJsonValue>> ActivePatternArray;
		for (const FString& Pattern : Layer.ActiveRoutePatterns)
		{
			ActivePatternArray.Add(MakeShared<FJsonValueString>(Pattern));
		}
		LayerObject->SetArrayField(TEXT("active_route_patterns"), ActivePatternArray);

		const TArray<FString>* ChangedPaths = ChangedPathsByLayer.Find(Layer.LayerId);
		const int32 ChangeCount = ChangedPaths != nullptr ? ChangedPaths->Num() : 0;
		LayerObject->SetNumberField(TEXT("change_count"), ChangeCount);

		TArray<TSharedPtr<FJsonValue>> ChangedPathArray;
		if (ChangedPaths != nullptr)
		{
			for (const FString& ChangedPath : *ChangedPaths)
			{
				ChangedPathArray.Add(MakeShared<FJsonValueString>(ChangedPath));
			}
		}
		LayerObject->SetArrayField(TEXT("changed_paths"), ChangedPathArray);

		LayerObjects.Add(MakeShared<FJsonValueObject>(LayerObject));
	}
	Summary->SetArrayField(TEXT("layers"), LayerObjects);

	if (const TArray<FString>* UndeclaredPaths = ChangedPathsByLayer.Find(TEXT("undeclared")))
	{
		TArray<TSharedPtr<FJsonValue>> UndeclaredArray;
		for (const FString& Path : *UndeclaredPaths)
		{
			UndeclaredArray.Add(MakeShared<FJsonValueString>(Path));
		}
		Summary->SetArrayField(TEXT("undeclared_paths"), UndeclaredArray);
	}

	return Summary;
}

FString UnrealAssistant::Patching::BuildPatchSupportHint(const FUnrealAssistantAssetSupport& Support)
{
	if (!Support.bSupportsThreeLayerModel)
	{
		return FString::Printf(TEXT("Patch support is not initialized for asset type '%s'."), *Support.AssetType);
	}

	return FString::Printf(
		TEXT("Three-layer model status: %s. Active patch roots: %s. Declared patch roots: %s."),
		*Support.ThreeLayerModel.Status,
		*JoinRouteList(Support.SupportedPatchRoots),
		*JoinRouteList(Support.DeclaredPatchRoots));
}
