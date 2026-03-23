#include "Material/UnrealAssistantMaterialInstanceWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonValue.h"
#include "Engine/Texture.h"
#include "Materials/MaterialInstanceBasePropertyOverrides.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* MaterialInstancePatchHint = TEXT("Use export_asset_json first to inspect writable MaterialInstance routes.");

	enum class EMaterialBaseValueKind : uint8
	{
		BlendMode,
		ShadingModel,
		Bool,
		Float,
		DisplacementScalingMagnitude,
		DisplacementScalingCenter,
		DisplacementFadeRangeStartSizePixels,
		DisplacementFadeRangeEndSizePixels
	};

	enum class EMaterialParameterOverrideKind : uint8
	{
		Scalar,
		Vector,
		Texture
	};

	enum class EMaterialPatchTargetKind : uint8
	{
		ParentAssetPath,
		BaseOverrideFlag,
		BaseOverrideValue,
		ParameterValue
	};

	struct FMaterialBaseOverrideSpec
	{
		const TCHAR* ValuePath;
		const TCHAR* OverridePath;
		EMaterialBaseValueKind ValueKind;
	};

	struct FMaterialParameterPatchSpec
	{
		EMaterialParameterOverrideKind Kind = EMaterialParameterOverrideKind::Scalar;
		FString Name;
	};

	struct FUnrealAssistantMaterialPatchStep
	{
		FString Op;
		FString Path;
		EMaterialPatchTargetKind TargetKind = EMaterialPatchTargetKind::ParentAssetPath;
		const FMaterialBaseOverrideSpec* BaseOverrideSpec = nullptr;
		FMaterialParameterPatchSpec ParameterSpec;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredMaterialInstanceState
	{
		FString ParentAssetPath;
		FMaterialInstanceBasePropertyOverrides BasePropertyOverrides;
		TMap<FString, float> ScalarParameters;
		TMap<FString, FLinearColor> VectorParameters;
		TMap<FString, FString> TextureParameters;
	};

	const FMaterialBaseOverrideSpec BaseOverrideSpecs[] = {
		{ TEXT("/base_property_overrides/blend_mode"), TEXT("/base_property_overrides/override_blend_mode"), EMaterialBaseValueKind::BlendMode },
		{ TEXT("/base_property_overrides/shading_model"), TEXT("/base_property_overrides/override_shading_model"), EMaterialBaseValueKind::ShadingModel },
		{ TEXT("/base_property_overrides/opacity_mask_clip_value"), TEXT("/base_property_overrides/override_opacity_mask_clip_value"), EMaterialBaseValueKind::Float },
		{ TEXT("/base_property_overrides/two_sided"), TEXT("/base_property_overrides/override_two_sided"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/dithered_lod_transition"), TEXT("/base_property_overrides/override_dithered_lod_transition"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/cast_dynamic_shadow_as_masked"), TEXT("/base_property_overrides/override_cast_dynamic_shadow_as_masked"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/is_thin_surface"), TEXT("/base_property_overrides/override_is_thin_surface"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/output_translucent_velocity"), TEXT("/base_property_overrides/override_output_translucent_velocity"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/has_pixel_animation"), TEXT("/base_property_overrides/override_has_pixel_animation"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/enable_tessellation"), TEXT("/base_property_overrides/override_enable_tessellation"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/displacement_scaling/magnitude"), TEXT("/base_property_overrides/override_displacement_scaling"), EMaterialBaseValueKind::DisplacementScalingMagnitude },
		{ TEXT("/base_property_overrides/displacement_scaling/center"), TEXT("/base_property_overrides/override_displacement_scaling"), EMaterialBaseValueKind::DisplacementScalingCenter },
		{ TEXT("/base_property_overrides/enable_displacement_fade"), TEXT("/base_property_overrides/override_enable_displacement_fade"), EMaterialBaseValueKind::Bool },
		{ TEXT("/base_property_overrides/displacement_fade_range/start_size_pixels"), TEXT("/base_property_overrides/override_displacement_fade_range"), EMaterialBaseValueKind::DisplacementFadeRangeStartSizePixels },
		{ TEXT("/base_property_overrides/displacement_fade_range/end_size_pixels"), TEXT("/base_property_overrides/override_displacement_fade_range"), EMaterialBaseValueKind::DisplacementFadeRangeEndSizePixels },
		{ TEXT("/base_property_overrides/max_world_position_offset_displacement"), TEXT("/base_property_overrides/override_max_world_position_offset_displacement"), EMaterialBaseValueKind::Float },
		{ TEXT("/base_property_overrides/compatible_with_lumen_card_sharing"), TEXT("/base_property_overrides/override_compatible_with_lumen_card_sharing"), EMaterialBaseValueKind::Bool }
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

	TArray<FString> TokenizePatchPath(const FString& Path)
	{
		TArray<FString> Tokens;
		const FString Normalized = NormalizePatchPath(Path);
		Normalized.ParseIntoArray(Tokens, TEXT("/"), true);
		return Tokens;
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

	TSharedPtr<FJsonObject> FindOrAddObjectField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName)
	{
		if (!Object.IsValid())
		{
			return MakeShared<FJsonObject>();
		}

		TSharedPtr<FJsonObject> Child;
		if (TryGetObjectFieldChecked(Object, FieldName, Child))
		{
			return Child;
		}

		Child = MakeShared<FJsonObject>();
		Object->SetObjectField(FieldName, Child);
		return Child;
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

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = MaterialInstancePatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryResolveObjectReference(
		const FString& InputPath,
		UObject*& OutObject,
		FString& OutObjectPath,
		FString& OutStableReference,
		FString& OutReason)
	{
		OutObject = nullptr;
		OutObjectPath.Reset();
		OutStableReference.Reset();

		FString Candidate = InputPath;
		Candidate.TrimStartAndEndInline();
		if (Candidate.IsEmpty())
		{
			return true;
		}

		auto TryNormalizeToObjectPath = [](const FString& InPath, FString& OutPath) -> bool
		{
			if (InPath.IsEmpty())
			{
				return false;
			}

			if (InPath.Contains(TEXT(".")))
			{
				OutPath = InPath;
				return true;
			}

			if (FPackageName::IsValidLongPackageName(InPath))
			{
				const FString AssetName = FPackageName::GetLongPackageAssetName(InPath);
				if (!AssetName.IsEmpty())
				{
					OutPath = FString::Printf(TEXT("%s.%s"), *InPath, *AssetName);
					return true;
				}
			}

			return false;
		};

		const bool bPreferNormalizedObjectPath =
			!Candidate.Contains(TEXT(".")) &&
			FPackageName::IsValidLongPackageName(Candidate);

		FString ObjectPath = Candidate;
		if (bPreferNormalizedObjectPath)
		{
			TryNormalizeToObjectPath(Candidate, ObjectPath);
		}

		UObject* ResolvedObject = nullptr;
		if (!bPreferNormalizedObjectPath)
		{
			ResolvedObject = FindObject<UObject>(nullptr, *Candidate);
		}

		if (ResolvedObject == nullptr)
		{
			ResolvedObject = FindObject<UObject>(nullptr, *ObjectPath);
		}

		if (ResolvedObject == nullptr)
		{
			FString LoadPath = ObjectPath;
			if (!bPreferNormalizedObjectPath)
			{
				TryNormalizeToObjectPath(Candidate, LoadPath);
			}

			const FSoftObjectPath SoftObjectPath(LoadPath);
			if (!SoftObjectPath.IsValid())
			{
				OutReason = FString::Printf(TEXT("Object reference '%s' is not a valid Unreal object path."), *InputPath);
				return false;
			}

			ResolvedObject = SoftObjectPath.TryLoad();
			ObjectPath = LoadPath;
		}

		if (ResolvedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Object reference '%s' could not be loaded."), *InputPath);
			return false;
		}

		OutObject = ResolvedObject;
		OutObjectPath = OutObject->GetPathName();
		OutStableReference = OutObject->IsAsset() ? OutObject->GetOutermost()->GetName() : OutObjectPath;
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

	FString GetBlendModeExportName(EBlendMode BlendMode)
	{
		switch (BlendMode)
		{
		case BLEND_Opaque:
			return TEXT("Opaque");
		case BLEND_Masked:
			return TEXT("Masked");
		case BLEND_Translucent:
			return TEXT("Translucent");
		case BLEND_Additive:
			return TEXT("Additive");
		case BLEND_Modulate:
			return TEXT("Modulate");
		case BLEND_AlphaComposite:
			return TEXT("AlphaComposite");
		case BLEND_AlphaHoldout:
			return TEXT("AlphaHoldout");
		default:
			return FString::FromInt(static_cast<int32>(BlendMode));
		}
	}

	const FMaterialBaseOverrideSpec* FindBaseOverrideValueSpec(const FString& NormalizedPath)
	{
		for (const FMaterialBaseOverrideSpec& Spec : BaseOverrideSpecs)
		{
			if (NormalizedPath.Equals(Spec.ValuePath, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}
		return nullptr;
	}

	const FMaterialBaseOverrideSpec* FindBaseOverrideFlagSpec(const FString& NormalizedPath)
	{
		for (const FMaterialBaseOverrideSpec& Spec : BaseOverrideSpecs)
		{
			if (NormalizedPath.Equals(Spec.OverridePath, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}
		return nullptr;
	}

	bool TryParseParameterOverridePath(const FString& NormalizedPath, FMaterialParameterPatchSpec& OutSpec)
	{
		const TArray<FString> Tokens = TokenizePatchPath(NormalizedPath);
		if (Tokens.Num() != 4 || Tokens[0] != TEXT("parameter_overrides") || Tokens[3] != TEXT("value"))
		{
			return false;
		}

		if (Tokens[2].IsEmpty())
		{
			return false;
		}

		if (Tokens[1] == TEXT("scalar"))
		{
			OutSpec.Kind = EMaterialParameterOverrideKind::Scalar;
		}
		else if (Tokens[1] == TEXT("vector"))
		{
			OutSpec.Kind = EMaterialParameterOverrideKind::Vector;
		}
		else if (Tokens[1] == TEXT("texture"))
		{
			OutSpec.Kind = EMaterialParameterOverrideKind::Texture;
		}
		else
		{
			return false;
		}

		OutSpec.Name = Tokens[2];
		return true;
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
		if (!Value.IsValid() || !Value->TryGetString(OutString))
		{
			return false;
		}

		return true;
	}

	bool TryReadLinearColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutColor)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			return false;
		}

		const TSharedPtr<FJsonObject> ColorObject = Value->AsObject();
		if (!ColorObject.IsValid())
		{
			return false;
		}

		double R = 0.0;
		double G = 0.0;
		double B = 0.0;
		double A = 1.0;
		if (!ColorObject->TryGetNumberField(TEXT("r"), R) ||
			!ColorObject->TryGetNumberField(TEXT("g"), G) ||
			!ColorObject->TryGetNumberField(TEXT("b"), B))
		{
			return false;
		}

		ColorObject->TryGetNumberField(TEXT("a"), A);
		OutColor = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
		return true;
	}

	TSharedPtr<FJsonValue> MakeLinearColorJsonValue(const FLinearColor& Color)
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetNumberField(TEXT("r"), Color.R);
		Object->SetNumberField(TEXT("g"), Color.G);
		Object->SetNumberField(TEXT("b"), Color.B);
		Object->SetNumberField(TEXT("a"), Color.A);
		return MakeShared<FJsonValueObject>(Object);
	}

	bool TryCanonicalizeBlendMode(const TSharedPtr<FJsonValue>& InputValue, TSharedPtr<FJsonValue>& OutValue, FString& OutReason)
	{
		FString EnumName;
		if (!TryReadString(InputValue, EnumName))
		{
			OutReason = TEXT("Expected a blend mode name string.");
			return false;
		}

		int64 EnumValue = 0;
		FString CanonicalName;
		if (!TryResolveEnumValueByName(StaticEnum<EBlendMode>(), EnumName, EnumValue, CanonicalName))
		{
			OutReason = FString::Printf(TEXT("Blend mode '%s' is not valid."), *EnumName);
			return false;
		}

		OutValue = MakeShared<FJsonValueString>(GetBlendModeExportName(static_cast<EBlendMode>(EnumValue)));
		return true;
	}

	bool TryCanonicalizeShadingModel(const TSharedPtr<FJsonValue>& InputValue, TSharedPtr<FJsonValue>& OutValue, FString& OutReason)
	{
		FString EnumName;
		if (!TryReadString(InputValue, EnumName))
		{
			OutReason = TEXT("Expected a shading model name string.");
			return false;
		}

		int64 EnumValue = 0;
		FString CanonicalName;
		if (!TryResolveEnumValueByName(StaticEnum<EMaterialShadingModel>(), EnumName, EnumValue, CanonicalName))
		{
			OutReason = FString::Printf(TEXT("Shading model '%s' is not valid."), *EnumName);
			return false;
		}

		OutValue = MakeShared<FJsonValueString>(CanonicalName);
		return true;
	}

	bool TryCanonicalizeBaseOverrideValue(
		const FMaterialBaseOverrideSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.ValueKind)
		{
		case EMaterialBaseValueKind::BlendMode:
			return TryCanonicalizeBlendMode(InputValue, OutValue, OutReason);
		case EMaterialBaseValueKind::ShadingModel:
			return TryCanonicalizeShadingModel(InputValue, OutValue, OutReason);
		case EMaterialBaseValueKind::Bool:
		{
			bool BoolValue = false;
			if (!TryReadBool(InputValue, BoolValue))
			{
				OutReason = TEXT("Expected a boolean value.");
				return false;
			}
			OutValue = MakeShared<FJsonValueBoolean>(BoolValue);
			return true;
		}
		case EMaterialBaseValueKind::Float:
		case EMaterialBaseValueKind::DisplacementScalingMagnitude:
		case EMaterialBaseValueKind::DisplacementScalingCenter:
		case EMaterialBaseValueKind::DisplacementFadeRangeStartSizePixels:
		case EMaterialBaseValueKind::DisplacementFadeRangeEndSizePixels:
		{
			double Number = 0.0;
			if (!TryReadNumber(InputValue, Number))
			{
				OutReason = TEXT("Expected a number value.");
				return false;
			}
			OutValue = MakeShared<FJsonValueNumber>(Number);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported base property override value type.");
			return false;
		}
	}

	bool TryCanonicalizeParentReference(
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		FString ObjectReference;
		if (!TryReadString(InputValue, ObjectReference) || ObjectReference.TrimStartAndEnd().IsEmpty())
		{
			OutReason = TEXT("Expected a non-empty parent material reference string.");
			return false;
		}

		UObject* ResolvedObject = nullptr;
		FString ResolvedObjectPath;
		FString StableReference;
		if (!TryResolveObjectReference(ObjectReference, ResolvedObject, ResolvedObjectPath, StableReference, OutReason))
		{
			return false;
		}

		if (Cast<UMaterialInterface>(ResolvedObject) == nullptr)
		{
			OutReason = FString::Printf(TEXT("Object '%s' is not a MaterialInterface asset."), *ResolvedObjectPath);
			return false;
		}

		OutValue = MakeShared<FJsonValueString>(StableReference);
		return true;
	}

	bool TryCanonicalizeParameterValue(
		const FMaterialParameterPatchSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		if (Spec.Kind == EMaterialParameterOverrideKind::Scalar)
		{
			double Number = 0.0;
			if (!TryReadNumber(InputValue, Number))
			{
				OutReason = TEXT("Expected a numeric scalar parameter value.");
				return false;
			}
			OutValue = MakeShared<FJsonValueNumber>(Number);
			return true;
		}

		if (Spec.Kind == EMaterialParameterOverrideKind::Vector)
		{
			FLinearColor Color;
			if (!TryReadLinearColorValue(InputValue, Color))
			{
				OutReason = TEXT("Expected a linear color object with r, g, b, a fields.");
				return false;
			}
			OutValue = MakeLinearColorJsonValue(Color);
			return true;
		}

		if (!InputValue.IsValid() || InputValue->Type == EJson::Null)
		{
			OutValue = MakeShared<FJsonValueNull>();
			return true;
		}

		FString ObjectReference;
		if (!TryReadString(InputValue, ObjectReference))
		{
			OutReason = TEXT("Expected a texture asset reference string or null.");
			return false;
		}

		UObject* ResolvedObject = nullptr;
		FString ResolvedObjectPath;
		FString StableReference;
		if (!TryResolveObjectReference(ObjectReference, ResolvedObject, ResolvedObjectPath, StableReference, OutReason))
		{
			return false;
		}

		if (Cast<UTexture>(ResolvedObject) == nullptr)
		{
			OutReason = FString::Printf(TEXT("Object '%s' is not a Texture asset."), *ResolvedObjectPath);
			return false;
		}

		OutValue = MakeShared<FJsonValueString>(StableReference);
		return true;
	}

	TSharedPtr<FJsonValue> MakeBaseOverrideStoredValueJson(const UMaterialInstanceConstant* MaterialInstance, const FMaterialBaseOverrideSpec& Spec)
	{
		if (MaterialInstance == nullptr)
		{
			return MakeShared<FJsonValueNull>();
		}

		const FMaterialInstanceBasePropertyOverrides& BaseOverrides = MaterialInstance->BasePropertyOverrides;
		switch (Spec.ValueKind)
		{
		case EMaterialBaseValueKind::BlendMode:
			return MakeShared<FJsonValueString>(GetBlendModeExportName(BaseOverrides.BlendMode));
		case EMaterialBaseValueKind::ShadingModel:
			return MakeShared<FJsonValueString>(StaticEnum<EMaterialShadingModel>()->GetNameStringByValue(static_cast<int64>(BaseOverrides.ShadingModel)));
		case EMaterialBaseValueKind::Bool:
		{
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/two_sided")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.TwoSided != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/dithered_lod_transition")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.DitheredLODTransition != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/cast_dynamic_shadow_as_masked")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.bCastDynamicShadowAsMasked != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/is_thin_surface")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.bIsThinSurface != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/output_translucent_velocity")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.bOutputTranslucentVelocity != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/has_pixel_animation")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.bHasPixelAnimation != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/enable_tessellation")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.bEnableTessellation != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/enable_displacement_fade")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.bEnableDisplacementFade != 0);
			}
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/compatible_with_lumen_card_sharing")) == 0)
			{
				return MakeShared<FJsonValueBoolean>(BaseOverrides.bCompatibleWithLumenCardSharing != 0);
			}
			return MakeShared<FJsonValueNull>();
		}
		case EMaterialBaseValueKind::Float:
			if (FCString::Strcmp(Spec.ValuePath, TEXT("/base_property_overrides/opacity_mask_clip_value")) == 0)
			{
				return MakeShared<FJsonValueNumber>(BaseOverrides.OpacityMaskClipValue);
			}
			return MakeShared<FJsonValueNumber>(BaseOverrides.MaxWorldPositionOffsetDisplacement);
		case EMaterialBaseValueKind::DisplacementScalingMagnitude:
			return MakeShared<FJsonValueNumber>(BaseOverrides.DisplacementScaling.Magnitude);
		case EMaterialBaseValueKind::DisplacementScalingCenter:
			return MakeShared<FJsonValueNumber>(BaseOverrides.DisplacementScaling.Center);
		case EMaterialBaseValueKind::DisplacementFadeRangeStartSizePixels:
			return MakeShared<FJsonValueNumber>(BaseOverrides.DisplacementFadeRange.StartSizePixels);
		case EMaterialBaseValueKind::DisplacementFadeRangeEndSizePixels:
			return MakeShared<FJsonValueNumber>(BaseOverrides.DisplacementFadeRange.EndSizePixels);
		default:
			return MakeShared<FJsonValueNull>();
		}
	}

	TSharedPtr<FJsonValue> GetCurrentParentAssetPathValue(const TSharedPtr<FJsonObject>& Snapshot)
	{
		TSharedPtr<FJsonObject> ParentObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("parent"), ParentObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		return GetObjectFieldOrNull(ParentObject, TEXT("asset_path"));
	}

	TSharedPtr<FJsonValue> GetCurrentBaseOverrideFlagValue(const TSharedPtr<FJsonObject>& Snapshot, const FMaterialBaseOverrideSpec& Spec)
	{
		TSharedPtr<FJsonObject> BaseOverridesObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("base_property_overrides"), BaseOverridesObject))
		{
			return MakeShared<FJsonValueBoolean>(false);
		}

		const TArray<FString> Tokens = TokenizePatchPath(Spec.OverridePath);
		return GetObjectFieldOrNull(BaseOverridesObject, Tokens.Last());
	}

	TSharedPtr<FJsonValue> GetCurrentBaseOverrideValue(const TSharedPtr<FJsonObject>& Snapshot, const FMaterialBaseOverrideSpec& Spec)
	{
		TSharedPtr<FJsonObject> BaseOverridesObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("base_property_overrides"), BaseOverridesObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TArray<FString> Tokens = TokenizePatchPath(Spec.ValuePath);
		if (Tokens.Num() == 2)
		{
			return GetObjectFieldOrNull(BaseOverridesObject, Tokens[1]);
		}

		if (Tokens.Num() == 3)
		{
			TSharedPtr<FJsonObject> GroupObject;
			if (!TryGetObjectFieldChecked(BaseOverridesObject, Tokens[1], GroupObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			return GetObjectFieldOrNull(GroupObject, Tokens[2]);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetCurrentParameterValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FMaterialParameterPatchSpec& Spec)
	{
		TSharedPtr<FJsonObject> ParameterOverrides;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("parameter_overrides"), ParameterOverrides))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TCHAR* BucketName = Spec.Kind == EMaterialParameterOverrideKind::Scalar
			? TEXT("scalar")
			: (Spec.Kind == EMaterialParameterOverrideKind::Vector ? TEXT("vector") : TEXT("texture"));

		TSharedPtr<FJsonObject> BucketObject;
		if (!TryGetObjectFieldChecked(ParameterOverrides, BucketName, BucketObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ParameterObject;
		if (!TryGetObjectFieldChecked(BucketObject, Spec.Name, ParameterObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		return GetObjectFieldOrNull(ParameterObject, TEXT("value"));
	}

	void AddStepIfChanged(
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges,
		const FString& Op,
		const FString& Path,
		const TSharedPtr<FJsonValue>& OldValue,
		const TSharedPtr<FJsonValue>& NewValue)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange Change;
		Change.Op = Op;
		Change.Path = Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(NewValue);
		OutChanges.Add(MoveTemp(Change));
	}

	void ApplyBaseOverrideFlagToSnapshot(
		const FMaterialBaseOverrideSpec& Spec,
		const TSharedPtr<FJsonValue>& NewValue,
		const TSharedPtr<FJsonObject>& Snapshot)
	{
		TSharedPtr<FJsonObject> BaseOverrides = FindOrAddObjectField(Snapshot, TEXT("base_property_overrides"));
		const TArray<FString> FlagTokens = TokenizePatchPath(Spec.OverridePath);
		BaseOverrides->SetField(FlagTokens.Last(), UnrealAssistant::Patching::CloneJsonValue(NewValue));

		bool bOverrideEnabled = false;
		if (TryReadBool(NewValue, bOverrideEnabled) && !bOverrideEnabled)
		{
			const TArray<FString> ValueTokens = TokenizePatchPath(Spec.ValuePath);
			if (ValueTokens.Num() == 2)
			{
				BaseOverrides->RemoveField(ValueTokens[1]);
			}
			else if (ValueTokens.Num() == 3)
			{
				TSharedPtr<FJsonObject> GroupObject;
				if (TryGetObjectFieldChecked(BaseOverrides, ValueTokens[1], GroupObject))
				{
					GroupObject->RemoveField(ValueTokens[2]);
					if (GroupObject->Values.Num() == 0)
					{
						BaseOverrides->RemoveField(ValueTokens[1]);
					}
				}
			}
		}
	}

	void ApplyBaseOverrideValueToSnapshot(
		const FMaterialBaseOverrideSpec& Spec,
		const TSharedPtr<FJsonValue>& NewValue,
		const TSharedPtr<FJsonObject>& Snapshot)
	{
		TSharedPtr<FJsonObject> BaseOverrides = FindOrAddObjectField(Snapshot, TEXT("base_property_overrides"));
		const TArray<FString> Tokens = TokenizePatchPath(Spec.ValuePath);
		if (Tokens.Num() == 2)
		{
			if (NewValue.IsValid() && NewValue->Type != EJson::Null)
			{
				BaseOverrides->SetField(Tokens[1], UnrealAssistant::Patching::CloneJsonValue(NewValue));
			}
			else
			{
				BaseOverrides->RemoveField(Tokens[1]);
			}
			return;
		}

		TSharedPtr<FJsonObject> GroupObject = FindOrAddObjectField(BaseOverrides, Tokens[1]);
		if (NewValue.IsValid() && NewValue->Type != EJson::Null)
		{
			GroupObject->SetField(Tokens[2], UnrealAssistant::Patching::CloneJsonValue(NewValue));
		}
		else
		{
			GroupObject->RemoveField(Tokens[2]);
			if (GroupObject->Values.Num() == 0)
			{
				BaseOverrides->RemoveField(Tokens[1]);
			}
		}
	}

	void ApplyParameterValueToSnapshot(
		const FMaterialParameterPatchSpec& Spec,
		const TSharedPtr<FJsonValue>& NewValue,
		const TSharedPtr<FJsonObject>& Snapshot)
	{
		TSharedPtr<FJsonObject> ParameterOverrides = FindOrAddObjectField(Snapshot, TEXT("parameter_overrides"));
		const TCHAR* BucketName = Spec.Kind == EMaterialParameterOverrideKind::Scalar
			? TEXT("scalar")
			: (Spec.Kind == EMaterialParameterOverrideKind::Vector ? TEXT("vector") : TEXT("texture"));
		TSharedPtr<FJsonObject> BucketObject = FindOrAddObjectField(ParameterOverrides, BucketName);

		if (NewValue.IsValid() && NewValue->Type != EJson::Null)
		{
			TSharedPtr<FJsonObject> ParameterObject = FindOrAddObjectField(BucketObject, Spec.Name);
			ParameterObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(NewValue));
		}
		else
		{
			BucketObject->RemoveField(Spec.Name);
		}
	}

	bool TryResolveParentForDefaults(const TSharedPtr<FJsonObject>& Snapshot, UMaterialInterface*& OutParent, FString& OutReason)
	{
		OutParent = nullptr;
		const TSharedPtr<FJsonValue> ParentValue = GetCurrentParentAssetPathValue(Snapshot);
		FString ParentReference;
		if (!TryReadString(ParentValue, ParentReference) || ParentReference.TrimStartAndEnd().IsEmpty())
		{
			OutReason = TEXT("MaterialInstance snapshot is missing a parent asset reference.");
			return false;
		}

		UObject* ParentObject = nullptr;
		FString ParentObjectPath;
		FString StableReference;
		if (!TryResolveObjectReference(ParentReference, ParentObject, ParentObjectPath, StableReference, OutReason))
		{
			return false;
		}

		OutParent = Cast<UMaterialInterface>(ParentObject);
		if (OutParent == nullptr)
		{
			OutReason = FString::Printf(TEXT("MaterialInstance parent '%s' is not a MaterialInterface."), *ParentObjectPath);
			return false;
		}

		return true;
	}

	bool TryRefreshDerivedDefaults(const TSharedPtr<FJsonObject>& Snapshot, FString& OutReason)
	{
		UMaterialInterface* Parent = nullptr;
		if (!TryResolveParentForDefaults(Snapshot, Parent, OutReason))
		{
			return false;
		}

		TSharedPtr<FJsonObject> DefaultsObject = FindOrAddObjectField(Snapshot, TEXT("defaults"));
		TSharedPtr<FJsonObject> BaseOverrides = FindOrAddObjectField(Snapshot, TEXT("base_property_overrides"));

		bool bOverrideBlendMode = false;
		BaseOverrides->TryGetBoolField(TEXT("override_blend_mode"), bOverrideBlendMode);

		FString BlendMode = Parent != nullptr
			? GetBlendModeExportName(Parent->GetBlendMode())
			: FString();
		if (bOverrideBlendMode)
		{
			BaseOverrides->TryGetStringField(TEXT("blend_mode"), BlendMode);
		}

		bool bOverrideTwoSided = false;
		BaseOverrides->TryGetBoolField(TEXT("override_two_sided"), bOverrideTwoSided);

		bool bTwoSided = Parent != nullptr && Parent->IsTwoSided();
		if (bOverrideTwoSided)
		{
			BaseOverrides->TryGetBoolField(TEXT("two_sided"), bTwoSided);
		}

		DefaultsObject->SetStringField(TEXT("blend_mode"), BlendMode);
		DefaultsObject->SetBoolField(TEXT("two_sided"), bTwoSided);
		return true;
	}

	bool ApplyChangeToPreviewSnapshot(
		const FUnrealAssistantMaterialPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		switch (Step.TargetKind)
		{
		case EMaterialPatchTargetKind::ParentAssetPath:
		{
			TSharedPtr<FJsonObject> ParentObject = FindOrAddObjectField(Snapshot, TEXT("parent"));
			ParentObject->SetField(TEXT("asset_path"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			return true;
		}
		case EMaterialPatchTargetKind::BaseOverrideFlag:
			ApplyBaseOverrideFlagToSnapshot(*Step.BaseOverrideSpec, Step.NewValue, Snapshot);
			return true;
		case EMaterialPatchTargetKind::BaseOverrideValue:
			ApplyBaseOverrideValueToSnapshot(*Step.BaseOverrideSpec, Step.NewValue, Snapshot);
			return true;
		case EMaterialPatchTargetKind::ParameterValue:
			ApplyParameterValueToSnapshot(Step.ParameterSpec, Step.NewValue, Snapshot);
			return true;
		default:
			OutReason = TEXT("Unsupported preview patch target.");
			return false;
		}
	}

	bool TryPlanBaseOverrideFlagOperation(
		const FAssetData& AssetData,
		const FUnrealAssistantPatchOperation& Operation,
		UMaterialInstanceConstant* MaterialInstance,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FMaterialBaseOverrideSpec& Spec,
		TArray<FUnrealAssistantMaterialPatchStep>& OutSteps,
		FString& OutWarning,
		FUnrealAssistantCommandError& OutError)
	{
		OutSteps.Reset();
		OutWarning.Reset();

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("MaterialInstance route '%s' only supports the replace operation."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		bool bNewValue = false;
		if (!TryReadBool(Operation.Value, bNewValue))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_VALUE"),
				TEXT("MaterialInstance override flags expect a boolean value."),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		const TSharedPtr<FJsonValue> OldFlagValue = GetCurrentBaseOverrideFlagValue(BeforeSnapshot, Spec);
		const TSharedPtr<FJsonValue> NewFlagValue = MakeShared<FJsonValueBoolean>(bNewValue);

		FUnrealAssistantMaterialPatchStep FlagStep;
		FlagStep.Op = Operation.Op;
		FlagStep.Path = Spec.OverridePath;
		FlagStep.TargetKind = EMaterialPatchTargetKind::BaseOverrideFlag;
		FlagStep.BaseOverrideSpec = &Spec;
		FlagStep.OldValue = OldFlagValue;
		FlagStep.NewValue = NewFlagValue;
		OutSteps.Add(MoveTemp(FlagStep));

		bool bOldFlagValue = false;
		TryReadBool(OldFlagValue, bOldFlagValue);
		if (!bNewValue)
		{
			const TSharedPtr<FJsonValue> OldValue = GetCurrentBaseOverrideValue(BeforeSnapshot, Spec);
			if (OldValue.IsValid() && OldValue->Type != EJson::Null)
			{
				FUnrealAssistantMaterialPatchStep ValueStep;
				ValueStep.Op = TEXT("remove");
				ValueStep.Path = Spec.ValuePath;
				ValueStep.TargetKind = EMaterialPatchTargetKind::BaseOverrideValue;
				ValueStep.BaseOverrideSpec = &Spec;
				ValueStep.OldValue = OldValue;
				ValueStep.NewValue = MakeShared<FJsonValueNull>();
				OutSteps.Add(MoveTemp(ValueStep));
			}
		}
		else if (!bOldFlagValue)
		{
			const TSharedPtr<FJsonValue> OldValue = GetCurrentBaseOverrideValue(BeforeSnapshot, Spec);
			if (!OldValue.IsValid() || OldValue->Type == EJson::Null)
			{
				FUnrealAssistantMaterialPatchStep ValueStep;
				ValueStep.Op = TEXT("replace");
				ValueStep.Path = Spec.ValuePath;
				ValueStep.TargetKind = EMaterialPatchTargetKind::BaseOverrideValue;
				ValueStep.BaseOverrideSpec = &Spec;
				ValueStep.OldValue = MakeShared<FJsonValueNull>();
				ValueStep.NewValue = MakeBaseOverrideStoredValueJson(MaterialInstance, Spec);
				OutSteps.Add(MoveTemp(ValueStep));
			}
		}

		return true;
	}

	bool TryPlanBaseOverrideValueOperation(
		const FAssetData& AssetData,
		const FUnrealAssistantPatchOperation& Operation,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FMaterialBaseOverrideSpec& Spec,
		TArray<FUnrealAssistantMaterialPatchStep>& OutSteps,
		FString& OutWarning,
		FUnrealAssistantCommandError& OutError)
	{
		OutSteps.Reset();
		OutWarning.Reset();

		const bool bIsRemove = Operation.Op.Equals(TEXT("remove"), ESearchCase::IgnoreCase);
		if (!bIsRemove && !Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase) && !Operation.Op.Equals(TEXT("add"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("MaterialInstance route '%s' only supports add, replace, or remove."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		const TSharedPtr<FJsonValue> OldValue = GetCurrentBaseOverrideValue(BeforeSnapshot, Spec);
		TSharedPtr<FJsonValue> NewValue = MakeShared<FJsonValueNull>();
		if (!bIsRemove)
		{
			FString CanonicalizeReason;
			if (!TryCanonicalizeBaseOverrideValue(Spec, Operation.Value, NewValue, CanonicalizeReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalizeReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}
		}

		FUnrealAssistantMaterialPatchStep ValueStep;
		ValueStep.Op = bIsRemove ? TEXT("remove") : TEXT("replace");
		ValueStep.Path = Spec.ValuePath;
		ValueStep.TargetKind = EMaterialPatchTargetKind::BaseOverrideValue;
		ValueStep.BaseOverrideSpec = &Spec;
		ValueStep.OldValue = OldValue;
		ValueStep.NewValue = NewValue;
		OutSteps.Add(MoveTemp(ValueStep));

		const TSharedPtr<FJsonValue> OldFlagValue = GetCurrentBaseOverrideFlagValue(BeforeSnapshot, Spec);
		FUnrealAssistantMaterialPatchStep FlagStep;
		FlagStep.Op = TEXT("replace");
		FlagStep.Path = Spec.OverridePath;
		FlagStep.TargetKind = EMaterialPatchTargetKind::BaseOverrideFlag;
		FlagStep.BaseOverrideSpec = &Spec;
		FlagStep.OldValue = OldFlagValue;
		FlagStep.NewValue = MakeShared<FJsonValueBoolean>(!bIsRemove);
		OutSteps.Add(MoveTemp(FlagStep));
		return true;
	}

	bool TryPlanParameterValueOperation(
		const FAssetData& AssetData,
		const FUnrealAssistantPatchOperation& Operation,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FMaterialParameterPatchSpec& Spec,
		TArray<FUnrealAssistantMaterialPatchStep>& OutSteps,
		FString& OutWarning,
		FUnrealAssistantCommandError& OutError)
	{
		OutSteps.Reset();
		OutWarning.Reset();

		const bool bIsRemove = Operation.Op.Equals(TEXT("remove"), ESearchCase::IgnoreCase);
		if (!bIsRemove && !Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase) && !Operation.Op.Equals(TEXT("add"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("MaterialInstance parameter route '%s' only supports add, replace, or remove."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		const TSharedPtr<FJsonValue> OldValue = GetCurrentParameterValue(BeforeSnapshot, Spec);
		TSharedPtr<FJsonValue> NewValue = MakeShared<FJsonValueNull>();
		if (!bIsRemove)
		{
			FString CanonicalizeReason;
			if (!TryCanonicalizeParameterValue(Spec, Operation.Value, NewValue, CanonicalizeReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalizeReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}
		}

		if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, NewValue))
		{
			OutWarning = FString::Printf(TEXT("Patch '%s' does not change the current MaterialInstance parameter value and was skipped."), *Operation.Path);
		}

		FUnrealAssistantMaterialPatchStep Step;
		Step.Op = bIsRemove ? TEXT("remove") : TEXT("replace");
		Step.Path = NormalizePatchPath(Operation.Path);
		Step.TargetKind = EMaterialPatchTargetKind::ParameterValue;
		Step.ParameterSpec = Spec;
		Step.OldValue = OldValue;
		Step.NewValue = NewValue;
		OutSteps.Add(MoveTemp(Step));
		return true;
	}

	bool TryPlanOperation(
		const FAssetData& AssetData,
		UMaterialInstanceConstant* MaterialInstance,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		TArray<FUnrealAssistantMaterialPatchStep>& OutSteps,
		FString& OutWarning,
		FUnrealAssistantCommandError& OutError)
	{
		OutSteps.Reset();
		OutWarning.Reset();

		const FString NormalizedPath = NormalizePatchPath(Operation.Path);
		if (NormalizedPath.Equals(TEXT("/parent/asset_path"), ESearchCase::CaseSensitive))
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_OPERATION"), TEXT("MaterialInstance parent routing only supports replace."), AssetData.PackageName.ToString(), Operation.Path);
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalizeReason;
			if (!TryCanonicalizeParentReference(Operation.Value, CanonicalValue, CanonicalizeReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalizeReason, AssetData.PackageName.ToString(), Operation.Path);
				return false;
			}

			FUnrealAssistantMaterialPatchStep Step;
			Step.Op = TEXT("replace");
			Step.Path = NormalizedPath;
			Step.TargetKind = EMaterialPatchTargetKind::ParentAssetPath;
			Step.OldValue = GetCurrentParentAssetPathValue(BeforeSnapshot);
			Step.NewValue = CanonicalValue;
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarning = FString::Printf(TEXT("Patch '%s' does not change the current MaterialInstance parent and was skipped."), *Operation.Path);
			}
			OutSteps.Add(MoveTemp(Step));
			return true;
		}

		if (const FMaterialBaseOverrideSpec* FlagSpec = FindBaseOverrideFlagSpec(NormalizedPath))
		{
			return TryPlanBaseOverrideFlagOperation(AssetData, Operation, MaterialInstance, BeforeSnapshot, *FlagSpec, OutSteps, OutWarning, OutError);
		}

		if (const FMaterialBaseOverrideSpec* ValueSpec = FindBaseOverrideValueSpec(NormalizedPath))
		{
			return TryPlanBaseOverrideValueOperation(AssetData, Operation, BeforeSnapshot, *ValueSpec, OutSteps, OutWarning, OutError);
		}

		FMaterialParameterPatchSpec ParameterSpec;
		if (TryParseParameterOverridePath(NormalizedPath, ParameterSpec))
		{
			return TryPlanParameterValueOperation(AssetData, Operation, BeforeSnapshot, ParameterSpec, OutSteps, OutWarning, OutError);
		}

		OutError = MakePatchError(
			TEXT("UNSUPPORTED_PATCH_PATH"),
			FString::Printf(TEXT("MaterialInstance route '%s' is not currently writable."), *Operation.Path),
			AssetData.PackageName.ToString(),
			Operation.Path,
			TEXT("Use /parent/asset_path, /base_property_overrides/..., or /parameter_overrides/<type>/<name>/value."));
		return false;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UMaterialInstanceConstant* MaterialInstance,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantMaterialPatchStep>& OutPatchSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutPatchSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			TArray<FUnrealAssistantMaterialPatchStep> OperationSteps;
			FString Warning;
			FUnrealAssistantCommandError Error;
			if (!TryPlanOperation(AssetData, MaterialInstance, BeforeSnapshot, Operation, OperationSteps, Warning, Error))
			{
				OutErrors.Add(MoveTemp(Error));
				continue;
			}

			if (!Warning.IsEmpty())
			{
				OutWarnings.Add(MoveTemp(Warning));
			}

			OutPatchSteps.Append(MoveTemp(OperationSteps));
		}

		return OutErrors.IsEmpty();
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantMaterialPatchStep>& PatchSteps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantMaterialPatchStep& Step : PatchSteps)
		{
			if (!ApplyChangeToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return TryRefreshDerivedDefaults(OutPreviewSnapshot, OutReason);
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredMaterialInstanceState& OutState,
		FString& OutReason)
	{
		OutState = {};

		TSharedPtr<FJsonObject> ParentObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("parent"), ParentObject) ||
			!ParentObject->TryGetStringField(TEXT("asset_path"), OutState.ParentAssetPath) ||
			OutState.ParentAssetPath.TrimStartAndEnd().IsEmpty())
		{
			OutReason = TEXT("Preview snapshot is missing parent.asset_path.");
			return false;
		}

		TSharedPtr<FJsonObject> BaseOverrides;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("base_property_overrides"), BaseOverrides))
		{
			OutReason = TEXT("Preview snapshot is missing base_property_overrides.");
			return false;
		}

		bool bOverride = false;
		if (BaseOverrides->TryGetBoolField(TEXT("override_blend_mode"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_BlendMode = bOverride;
			if (bOverride)
			{
				FString BlendModeName;
				int64 BlendModeValue = 0;
				FString CanonicalName;
				if (!BaseOverrides->TryGetStringField(TEXT("blend_mode"), BlendModeName) ||
					!TryResolveEnumValueByName(StaticEnum<EBlendMode>(), BlendModeName, BlendModeValue, CanonicalName))
				{
					OutReason = TEXT("Preview snapshot contains an invalid base_property_overrides.blend_mode value.");
					return false;
				}
				OutState.BasePropertyOverrides.BlendMode = static_cast<EBlendMode>(BlendModeValue);
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_shading_model"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_ShadingModel = bOverride;
			if (bOverride)
			{
				FString ShadingModelName;
				int64 ShadingModelValue = 0;
				FString CanonicalName;
				if (!BaseOverrides->TryGetStringField(TEXT("shading_model"), ShadingModelName) ||
					!TryResolveEnumValueByName(StaticEnum<EMaterialShadingModel>(), ShadingModelName, ShadingModelValue, CanonicalName))
				{
					OutReason = TEXT("Preview snapshot contains an invalid base_property_overrides.shading_model value.");
					return false;
				}
				OutState.BasePropertyOverrides.ShadingModel = static_cast<EMaterialShadingModel>(ShadingModelValue);
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_opacity_mask_clip_value"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_OpacityMaskClipValue = bOverride;
			if (bOverride && !BaseOverrides->TryGetNumberField(TEXT("opacity_mask_clip_value"), OutState.BasePropertyOverrides.OpacityMaskClipValue))
			{
				OutReason = TEXT("Preview snapshot is missing base_property_overrides.opacity_mask_clip_value.");
				return false;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_two_sided"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_TwoSided = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("two_sided"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.two_sided.");
					return false;
				}

				OutState.BasePropertyOverrides.TwoSided = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_dithered_lod_transition"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_DitheredLODTransition = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("dithered_lod_transition"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.dithered_lod_transition.");
					return false;
				}

				OutState.BasePropertyOverrides.DitheredLODTransition = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_cast_dynamic_shadow_as_masked"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_CastDynamicShadowAsMasked = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("cast_dynamic_shadow_as_masked"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.cast_dynamic_shadow_as_masked.");
					return false;
				}

				OutState.BasePropertyOverrides.bCastDynamicShadowAsMasked = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_is_thin_surface"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_bIsThinSurface = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("is_thin_surface"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.is_thin_surface.");
					return false;
				}

				OutState.BasePropertyOverrides.bIsThinSurface = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_output_translucent_velocity"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_OutputTranslucentVelocity = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("output_translucent_velocity"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.output_translucent_velocity.");
					return false;
				}

				OutState.BasePropertyOverrides.bOutputTranslucentVelocity = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_has_pixel_animation"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_bHasPixelAnimation = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("has_pixel_animation"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.has_pixel_animation.");
					return false;
				}

				OutState.BasePropertyOverrides.bHasPixelAnimation = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_enable_tessellation"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_bEnableTessellation = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("enable_tessellation"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.enable_tessellation.");
					return false;
				}

				OutState.BasePropertyOverrides.bEnableTessellation = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_displacement_scaling"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_DisplacementScaling = bOverride;
			if (bOverride)
			{
				TSharedPtr<FJsonObject> ScalingObject;
				if (!TryGetObjectFieldChecked(BaseOverrides, TEXT("displacement_scaling"), ScalingObject) ||
					!ScalingObject->TryGetNumberField(TEXT("magnitude"), OutState.BasePropertyOverrides.DisplacementScaling.Magnitude) ||
					!ScalingObject->TryGetNumberField(TEXT("center"), OutState.BasePropertyOverrides.DisplacementScaling.Center))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.displacement_scaling fields.");
					return false;
				}
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_enable_displacement_fade"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_bEnableDisplacementFade = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("enable_displacement_fade"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.enable_displacement_fade.");
					return false;
				}

				OutState.BasePropertyOverrides.bEnableDisplacementFade = bValue;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_displacement_fade_range"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_DisplacementFadeRange = bOverride;
			if (bOverride)
			{
				TSharedPtr<FJsonObject> FadeRangeObject;
				if (!TryGetObjectFieldChecked(BaseOverrides, TEXT("displacement_fade_range"), FadeRangeObject) ||
					!FadeRangeObject->TryGetNumberField(TEXT("start_size_pixels"), OutState.BasePropertyOverrides.DisplacementFadeRange.StartSizePixels) ||
					!FadeRangeObject->TryGetNumberField(TEXT("end_size_pixels"), OutState.BasePropertyOverrides.DisplacementFadeRange.EndSizePixels))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.displacement_fade_range fields.");
					return false;
				}
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_max_world_position_offset_displacement"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_MaxWorldPositionOffsetDisplacement = bOverride;
			if (bOverride && !BaseOverrides->TryGetNumberField(TEXT("max_world_position_offset_displacement"), OutState.BasePropertyOverrides.MaxWorldPositionOffsetDisplacement))
			{
				OutReason = TEXT("Preview snapshot is missing base_property_overrides.max_world_position_offset_displacement.");
				return false;
			}
		}

		if (BaseOverrides->TryGetBoolField(TEXT("override_compatible_with_lumen_card_sharing"), bOverride))
		{
			OutState.BasePropertyOverrides.bOverride_CompatibleWithLumenCardSharing = bOverride;
			if (bOverride)
			{
				bool bValue = false;
				if (!BaseOverrides->TryGetBoolField(TEXT("compatible_with_lumen_card_sharing"), bValue))
				{
					OutReason = TEXT("Preview snapshot is missing base_property_overrides.compatible_with_lumen_card_sharing.");
					return false;
				}

				OutState.BasePropertyOverrides.bCompatibleWithLumenCardSharing = bValue;
			}
		}

		TSharedPtr<FJsonObject> ParameterOverrides;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("parameter_overrides"), ParameterOverrides))
		{
			OutReason = TEXT("Preview snapshot is missing parameter_overrides.");
			return false;
		}

		TSharedPtr<FJsonObject> ScalarObject;
		if (TryGetObjectFieldChecked(ParameterOverrides, TEXT("scalar"), ScalarObject))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : ScalarObject->Values)
			{
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::Object)
				{
					OutReason = TEXT("Preview snapshot contains an invalid scalar parameter entry.");
					return false;
				}

				const TSharedPtr<FJsonObject> ParameterObject = Pair.Value->AsObject();
				double ParameterValue = 0.0;
				if (!ParameterObject.IsValid() || !ParameterObject->TryGetNumberField(TEXT("value"), ParameterValue))
				{
					OutReason = TEXT("Preview snapshot contains an invalid scalar parameter value.");
					return false;
				}

				OutState.ScalarParameters.Add(Pair.Key, static_cast<float>(ParameterValue));
			}
		}

		TSharedPtr<FJsonObject> VectorObject;
		if (TryGetObjectFieldChecked(ParameterOverrides, TEXT("vector"), VectorObject))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : VectorObject->Values)
			{
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::Object)
				{
					OutReason = TEXT("Preview snapshot contains an invalid vector parameter entry.");
					return false;
				}

				const TSharedPtr<FJsonObject> ParameterObject = Pair.Value->AsObject();
				const TSharedPtr<FJsonValue>* ValueField = ParameterObject.IsValid() ? ParameterObject->Values.Find(TEXT("value")) : nullptr;
				FLinearColor Color;
				if (ValueField == nullptr || !TryReadLinearColorValue(*ValueField, Color))
				{
					OutReason = TEXT("Preview snapshot contains an invalid vector parameter value.");
					return false;
				}

				OutState.VectorParameters.Add(Pair.Key, Color);
			}
		}

		TSharedPtr<FJsonObject> TextureObject;
		if (TryGetObjectFieldChecked(ParameterOverrides, TEXT("texture"), TextureObject))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : TextureObject->Values)
			{
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::Object)
				{
					OutReason = TEXT("Preview snapshot contains an invalid texture parameter entry.");
					return false;
				}

				const TSharedPtr<FJsonObject> ParameterObject = Pair.Value->AsObject();
				FString TexturePath;
				if (!ParameterObject.IsValid() || !ParameterObject->TryGetStringField(TEXT("value"), TexturePath) || TexturePath.TrimStartAndEnd().IsEmpty())
				{
					OutReason = TEXT("Preview snapshot contains an invalid texture parameter value.");
					return false;
				}

				OutState.TextureParameters.Add(Pair.Key, TexturePath);
			}
		}

		return true;
	}

	bool TryApplyDesiredState(
		UMaterialInstanceConstant* MaterialInstance,
		const FDesiredMaterialInstanceState& DesiredState,
		FString& OutReason)
	{
		if (MaterialInstance == nullptr)
		{
			OutReason = TEXT("MaterialInstance is null.");
			return false;
		}

		UObject* ParentObject = nullptr;
		FString ParentObjectPath;
		FString StableReference;
		if (!TryResolveObjectReference(DesiredState.ParentAssetPath, ParentObject, ParentObjectPath, StableReference, OutReason))
		{
			return false;
		}

		UMaterialInterface* DesiredParent = Cast<UMaterialInterface>(ParentObject);
		if (DesiredParent == nullptr)
		{
			OutReason = FString::Printf(TEXT("Parent asset '%s' is not a MaterialInterface."), *ParentObjectPath);
			return false;
		}

		MaterialInstance->Modify();
		MaterialInstance->PreEditChange(nullptr);
		MaterialInstance->SetParentEditorOnly(DesiredParent);

		{
			FMaterialInstanceParameterUpdateContext UpdateContext(MaterialInstance, EMaterialInstanceClearParameterFlag::AllNonStatic);
			UpdateContext.SetBasePropertyOverrides(DesiredState.BasePropertyOverrides);

			TArray<FString> ScalarNames;
			DesiredState.ScalarParameters.GetKeys(ScalarNames);
			Algo::Sort(ScalarNames);
			for (const FString& ParameterName : ScalarNames)
			{
				MaterialInstance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(FName(*ParameterName)), DesiredState.ScalarParameters[ParameterName]);
			}

			TArray<FString> VectorNames;
			DesiredState.VectorParameters.GetKeys(VectorNames);
			Algo::Sort(VectorNames);
			for (const FString& ParameterName : VectorNames)
			{
				MaterialInstance->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(FName(*ParameterName)), DesiredState.VectorParameters[ParameterName]);
			}

			TArray<FString> TextureNames;
			DesiredState.TextureParameters.GetKeys(TextureNames);
			Algo::Sort(TextureNames);
			for (const FString& ParameterName : TextureNames)
			{
				UObject* TextureObjectRef = nullptr;
				FString TextureObjectPath;
				FString TextureStableReference;
				if (!TryResolveObjectReference(DesiredState.TextureParameters[ParameterName], TextureObjectRef, TextureObjectPath, TextureStableReference, OutReason))
				{
					return false;
				}

				UTexture* Texture = Cast<UTexture>(TextureObjectRef);
				if (Texture == nullptr)
				{
					OutReason = FString::Printf(TEXT("Texture parameter '%s' target '%s' is not a UTexture asset."), *ParameterName, *TextureObjectPath);
					return false;
				}

				MaterialInstance->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(FName(*ParameterName)), Texture);
			}
		}

		MaterialInstance->PostEditChange();
		MaterialInstance->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UMaterialInstanceConstant* MaterialInstance,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, MaterialInstance, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantMaterialPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, MaterialInstance, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		for (const FUnrealAssistantMaterialPatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, Step.Op, Step.Path, Step.OldValue, Step.NewValue);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialInstance assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save MaterialInstance assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective MaterialInstance changes were planned."));
			return true;
		}

		FDesiredMaterialInstanceState DesiredState;
		FString DesiredStateReason;
		if (!TryExtractDesiredState(OutResult.AfterPreviewSnapshot, DesiredState, DesiredStateReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), DesiredStateReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(MaterialInstance, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(MaterialInstance, TEXT("MaterialInstance"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialInstance auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, MaterialInstance, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live MaterialInstance result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantMaterialInstanceWriter::ExecutePatch(
	const FAssetData& AssetData,
	UMaterialInstanceConstant* MaterialInstance,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, MaterialInstance, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
