#include "Texture/UnrealAssistantTexture2DWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonValue.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "RenderingThread.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* Texture2DPatchHint = TEXT("Use export_asset_json first to inspect writable Texture2D routes.");

	enum class ETexture2DFieldKind : uint8
	{
		Srgb,
		LodGroup,
		LodBias,
		VirtualTextureStreaming,
		CompressionSettings,
		CompressionNoAlpha,
		CompressionYCoCg,
		LossyCompressionAmount,
		Filter,
		MipGenSettings,
		AddressX,
		AddressY
	};

	struct FTexture2DRouteSpec
	{
		const TCHAR* Path;
		ETexture2DFieldKind FieldKind;
	};

	struct FUnrealAssistantTexture2DPatchStep
	{
		FString Op;
		const FTexture2DRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredTexture2DState
	{
		bool bSrgb = false;
		TextureGroup LodGroup = TEXTUREGROUP_World;
		int32 LodBias = 0;
		bool bVirtualTextureStreaming = false;
		TextureCompressionSettings CompressionSettings = TC_Default;
		bool bCompressionNoAlpha = false;
		bool bCompressionYCoCg = false;
		ETextureLossyCompressionAmount LossyCompressionAmount = TLCA_Default;
		TextureFilter Filter = TF_Default;
		TextureMipGenSettings MipGenSettings = TMGS_FromTextureGroup;
		TextureAddress AddressX = TA_Wrap;
		TextureAddress AddressY = TA_Wrap;
	};

	const FTexture2DRouteSpec Texture2DRouteSpecs[] = {
		{ TEXT("/defaults/srgb"), ETexture2DFieldKind::Srgb },
		{ TEXT("/defaults/lod_group"), ETexture2DFieldKind::LodGroup },
		{ TEXT("/defaults/lod_bias"), ETexture2DFieldKind::LodBias },
		{ TEXT("/defaults/virtual_texture_streaming"), ETexture2DFieldKind::VirtualTextureStreaming },
		{ TEXT("/compression/settings"), ETexture2DFieldKind::CompressionSettings },
		{ TEXT("/compression/no_alpha"), ETexture2DFieldKind::CompressionNoAlpha },
		{ TEXT("/compression/y_co_cg"), ETexture2DFieldKind::CompressionYCoCg },
		{ TEXT("/compression/lossy_compression_amount"), ETexture2DFieldKind::LossyCompressionAmount },
		{ TEXT("/sampling/filter"), ETexture2DFieldKind::Filter },
		{ TEXT("/sampling/mip_gen_settings"), ETexture2DFieldKind::MipGenSettings },
		{ TEXT("/sampling/address_x"), ETexture2DFieldKind::AddressX },
		{ TEXT("/sampling/address_y"), ETexture2DFieldKind::AddressY }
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

	const FTexture2DRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FTexture2DRouteSpec& Spec : Texture2DRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = Texture2DPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetObjectFieldChecked(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Object.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
		if (Value == nullptr || !Value->IsValid() || (*Value)->Type != EJson::Object)
		{
			return false;
		}

		OutObject = (*Value)->AsObject();
		return OutObject.IsValid();
	}

	TSharedPtr<FJsonValue> GetObjectFieldOrNull(const TSharedPtr<FJsonObject>& Object, const FString& FieldName)
	{
		if (!Object.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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

	bool TryReadNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return true;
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

	template <typename EnumType>
	bool TryResolveEnumValueByName(
		const FString& InputName,
		EnumType& OutValue,
		FString& OutCanonicalName)
	{
		OutCanonicalName.Reset();

		const UEnum* Enum = StaticEnum<EnumType>();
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
			const int64 CandidateValue = Enum->GetValueByIndex(Index);
			if (CandidateValue == INDEX_NONE)
			{
				continue;
			}

			const FString CanonicalName = Enum->GetNameStringByIndex(Index);
			const FString FullyQualifiedName = Enum->GetNameByIndex(Index).ToString();
			const FString DisplayName = Enum->GetDisplayNameTextByIndex(Index).ToString();
			if (CanonicalName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				FullyQualifiedName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				DisplayName.Equals(TrimmedInput, ESearchCase::IgnoreCase))
			{
				OutValue = static_cast<EnumType>(CandidateValue);
				OutCanonicalName = CanonicalName;
				return true;
			}
		}

		return false;
	}

	bool TryCanonicalizeValue(
		const FTexture2DRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case ETexture2DFieldKind::Srgb:
		case ETexture2DFieldKind::VirtualTextureStreaming:
		case ETexture2DFieldKind::CompressionNoAlpha:
		case ETexture2DFieldKind::CompressionYCoCg:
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
		case ETexture2DFieldKind::LodBias:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a numeric value.");
				return false;
			}

			const double RoundedValue = FMath::RoundToDouble(NumberValue);
			if (!FMath::IsNearlyEqual(NumberValue, RoundedValue))
			{
				OutReason = TEXT("LOD bias must be an integer.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(RoundedValue);
			return true;
		}
		case ETexture2DFieldKind::LodGroup:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a texture group name string.");
				return false;
			}

			TextureGroup EnumValue = TEXTUREGROUP_World;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture group '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(UTexture::GetTextureGroupString(EnumValue));
			return true;
		}
		case ETexture2DFieldKind::CompressionSettings:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a compression settings name string.");
				return false;
			}

			TextureCompressionSettings EnumValue = TC_Default;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture compression setting '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case ETexture2DFieldKind::LossyCompressionAmount:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a lossy compression amount name string.");
				return false;
			}

			ETextureLossyCompressionAmount EnumValue = TLCA_Default;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture lossy compression amount '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case ETexture2DFieldKind::Filter:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a filter name string.");
				return false;
			}

			TextureFilter EnumValue = TF_Default;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture filter '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case ETexture2DFieldKind::MipGenSettings:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a mip generation settings name string.");
				return false;
			}

			TextureMipGenSettings EnumValue = TMGS_FromTextureGroup;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture mip generation setting '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(UTexture::GetMipGenSettingsString(EnumValue));
			return true;
		}
		case ETexture2DFieldKind::AddressX:
		case ETexture2DFieldKind::AddressY:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a texture address mode name string.");
				return false;
			}

			TextureAddress EnumValue = TA_Wrap;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture address mode '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported Texture2D patch field.");
			return false;
		}
	}

	bool TryGetRouteContainer(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTexture2DRouteSpec& Spec,
		TSharedPtr<FJsonObject>& OutContainer)
	{
		switch (Spec.FieldKind)
		{
		case ETexture2DFieldKind::Srgb:
		case ETexture2DFieldKind::LodGroup:
		case ETexture2DFieldKind::LodBias:
		case ETexture2DFieldKind::VirtualTextureStreaming:
			return TryGetObjectFieldChecked(Snapshot, TEXT("defaults"), OutContainer);
		case ETexture2DFieldKind::CompressionSettings:
		case ETexture2DFieldKind::CompressionNoAlpha:
		case ETexture2DFieldKind::CompressionYCoCg:
		case ETexture2DFieldKind::LossyCompressionAmount:
			return TryGetObjectFieldChecked(Snapshot, TEXT("compression"), OutContainer);
		case ETexture2DFieldKind::Filter:
		case ETexture2DFieldKind::MipGenSettings:
		case ETexture2DFieldKind::AddressX:
		case ETexture2DFieldKind::AddressY:
			return TryGetObjectFieldChecked(Snapshot, TEXT("sampling"), OutContainer);
		default:
			return false;
		}
	}

	FString GetRouteFieldName(const FTexture2DRouteSpec& Spec)
	{
		const FString NormalizedPath = NormalizePatchPath(Spec.Path);
		FString Left;
		FString Right;
		if (NormalizedPath.Split(TEXT("/"), &Left, &Right, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
		{
			return Right;
		}

		return NormalizedPath;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FTexture2DRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Container;
		if (!TryGetRouteContainer(Snapshot, Spec, Container))
		{
			return MakeShared<FJsonValueNull>();
		}

		return GetObjectFieldOrNull(Container, GetRouteFieldName(Spec));
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantTexture2DPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Container;
		if (!TryGetRouteContainer(Snapshot, *Step.RouteSpec, Container))
		{
			OutReason = TEXT("Texture2D preview snapshot is missing the expected container block.");
			return false;
		}

		Container->SetField(GetRouteFieldName(*Step.RouteSpec), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantTexture2DPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantTexture2DPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	bool TryReadRouteBool(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTexture2DRouteSpec& Spec,
		bool& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		if (!TryReadBool(Value, OutValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid boolean at '%s'."), Spec.Path);
			return false;
		}

		return true;
	}

	bool TryReadRouteInteger(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTexture2DRouteSpec& Spec,
		int32& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		double NumberValue = 0.0;
		if (!TryReadNumber(Value, NumberValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid number at '%s'."), Spec.Path);
			return false;
		}

		OutValue = static_cast<int32>(FMath::RoundToDouble(NumberValue));
		return true;
	}

	bool TryReadRouteString(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTexture2DRouteSpec& Spec,
		FString& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		if (!TryReadString(Value, OutValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid string at '%s'."), Spec.Path);
			return false;
		}

		return true;
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredTexture2DState& OutState,
		FString& OutReason)
	{
		if (!TryReadRouteBool(Snapshot, Texture2DRouteSpecs[0], OutState.bSrgb, OutReason))
		{
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, Texture2DRouteSpecs[1], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.LodGroup, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid defaults.lod_group value.");
				return false;
			}
		}

		if (!TryReadRouteInteger(Snapshot, Texture2DRouteSpecs[2], OutState.LodBias, OutReason))
		{
			return false;
		}

		if (!TryReadRouteBool(Snapshot, Texture2DRouteSpecs[3], OutState.bVirtualTextureStreaming, OutReason))
		{
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, Texture2DRouteSpecs[4], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.CompressionSettings, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid compression.settings value.");
				return false;
			}
		}

		if (!TryReadRouteBool(Snapshot, Texture2DRouteSpecs[5], OutState.bCompressionNoAlpha, OutReason))
		{
			return false;
		}

		if (!TryReadRouteBool(Snapshot, Texture2DRouteSpecs[6], OutState.bCompressionYCoCg, OutReason))
		{
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, Texture2DRouteSpecs[7], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.LossyCompressionAmount, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid compression.lossy_compression_amount value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, Texture2DRouteSpecs[8], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.Filter, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.filter value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, Texture2DRouteSpecs[9], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.MipGenSettings, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.mip_gen_settings value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, Texture2DRouteSpecs[10], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.AddressX, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.address_x value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, Texture2DRouteSpecs[11], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.AddressY, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.address_y value.");
				return false;
			}
		}

		return true;
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FTexture2DRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& OldValue,
		const TSharedPtr<FJsonValue>& NewValue)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Spec.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(NewValue);
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantTexture2DPatchStep>& OutSteps,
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
					FString::Printf(TEXT("Texture2D route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FTexture2DRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("Texture2D route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active Texture2D property-layer routes under /defaults, /compression, or /sampling.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeValue(*RouteSpec, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalReason,
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentValue(BeforeSnapshot, *RouteSpec);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current Texture2D value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantTexture2DPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Op = TEXT("replace");
			Step.RouteSpec = RouteSpec;
			Step.OldValue = OldValue;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UTexture2D* Texture, const FDesiredTexture2DState& DesiredState, FString& OutReason)
	{
		if (Texture == nullptr)
		{
			OutReason = TEXT("Texture2D is null.");
			return false;
		}

		Texture->Modify();
		Texture->PreEditChange(nullptr);

		Texture->SRGB = DesiredState.bSrgb;
		Texture->LODGroup = DesiredState.LodGroup;
		Texture->LODBias = DesiredState.LodBias;
		Texture->VirtualTextureStreaming = DesiredState.bVirtualTextureStreaming;
		Texture->CompressionSettings = DesiredState.CompressionSettings;
		Texture->CompressionNoAlpha = DesiredState.bCompressionNoAlpha;
		Texture->CompressionYCoCg = DesiredState.bCompressionYCoCg;
		Texture->LossyCompressionAmount = DesiredState.LossyCompressionAmount;
		Texture->Filter = DesiredState.Filter;
		Texture->MipGenSettings = DesiredState.MipGenSettings;
		Texture->AddressX = DesiredState.AddressX;
		Texture->AddressY = DesiredState.AddressY;

		Texture->PostEditChange();
		Texture->BlockOnAnyAsyncBuild();
		FlushRenderingCommands();
		Texture->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UTexture2D* Texture,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Texture, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantTexture2DPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantTexture2DPatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, *Step.RouteSpec, Step.OldValue, Step.NewValue);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Texture2D assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save Texture2D assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective Texture2D changes were planned."));
			return true;
		}

		FDesiredTexture2DState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(Texture, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(Texture, TEXT("Texture2D"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Texture2D auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Texture, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live Texture2D result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantTexture2DWriter::ExecutePatch(
	const FAssetData& AssetData,
	UTexture2D* Texture,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, Texture, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
