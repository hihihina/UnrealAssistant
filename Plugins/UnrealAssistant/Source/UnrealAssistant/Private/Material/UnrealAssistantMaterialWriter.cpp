#include "Material/UnrealAssistantMaterialWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "JsonObjectConverter.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionComment.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* MaterialPatchHint = TEXT("Use export_asset_json first and patch active Material routes under /defaults, /usage, /graph/root_inputs/*/constant, /graph/expressions/*/properties/*, or exact /graph/comments.");
	constexpr const TCHAR* MaterialStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /graph/comments block. Do not mix this exact Layer 2 structure route with Material Layer 1 routes.");

	enum class EMaterialTargetKind : uint8
	{
		MaterialProperty,
		RootInputConstant,
		ExpressionProperty
	};

	enum class EMaterialRootInputKind : uint8
	{
		Scalar,
		Color,
		Vector,
		Vector2
	};

	enum class EMaterialStructureKind : uint8
	{
		GraphComments
	};

	struct FMaterialPropertyRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* SnapshotObjectPath;
		const TCHAR* SnapshotFieldName;
		const TCHAR* PropertyName;
	};

	struct FMaterialStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* SnapshotObjectPath;
		const TCHAR* SnapshotFieldName;
		EMaterialStructureKind Kind;
	};

	struct FMaterialRootInputSpec
	{
		const TCHAR* ExportName;
		const TCHAR* EditorPropertyName;
		EMaterialRootInputKind Kind;
		int32 ArrayIndex;
	};

	struct FResolvedMaterialBinding
	{
		EMaterialTargetKind TargetKind = EMaterialTargetKind::MaterialProperty;
		FString RoutePath;
		const FMaterialPropertyRouteSpec* PropertyRouteSpec = nullptr;
		const FMaterialRootInputSpec* RootInputSpec = nullptr;
		int32 SnapshotArrayIndex = INDEX_NONE;
		FString PropertyName;
		FProperty* Property = nullptr;
		UMaterialExpression* Expression = nullptr;
	};

	struct FMaterialPatchStep
	{
		FResolvedMaterialBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FUnrealAssistantMaterialCommentSpec
	{
		FString StableId;
		FGuid Guid;
		FString ObjectName;
		FString ObjectPath;
		FString Text;
		int32 EditorX = 0;
		int32 EditorY = 0;
		int32 SizeX = 400;
		int32 SizeY = 100;
		FLinearColor Color = FLinearColor::White;
		int32 FontSize = 18;
		bool bShowBubbleWhenZoomed = false;
		bool bColorBubble = false;
		bool bGroupMode = true;
		UMaterialExpressionComment* ExistingComment = nullptr;
	};

	struct FMaterialStructurePatchStep
	{
		const FMaterialStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantMaterialCommentSpec> Comments;
	};

	const FMaterialPropertyRouteSpec MaterialPropertyRouteSpecs[] = {
		{ TEXT("/defaults/blend_mode"), TEXT("defaults"), TEXT("blend_mode"), TEXT("BlendMode") },
		{ TEXT("/defaults/material_domain"), TEXT("defaults"), TEXT("material_domain"), TEXT("MaterialDomain") },
		{ TEXT("/defaults/material_decal_response"), TEXT("defaults"), TEXT("material_decal_response"), TEXT("MaterialDecalResponse") },
		{ TEXT("/defaults/translucency_pass"), TEXT("defaults"), TEXT("translucency_pass"), TEXT("TranslucencyPass") },
		{ TEXT("/defaults/translucency_lighting_mode"), TEXT("defaults"), TEXT("translucency_lighting_mode"), TEXT("TranslucencyLightingMode") },
		{ TEXT("/defaults/two_sided"), TEXT("defaults"), TEXT("two_sided"), TEXT("TwoSided") },
		{ TEXT("/defaults/is_thin_surface"), TEXT("defaults"), TEXT("is_thin_surface"), TEXT("bIsThinSurface") },
		{ TEXT("/defaults/uses_material_attributes"), TEXT("defaults"), TEXT("uses_material_attributes"), TEXT("bUseMaterialAttributes") },
		{ TEXT("/defaults/cast_dynamic_shadow_as_masked"), TEXT("defaults"), TEXT("cast_dynamic_shadow_as_masked"), TEXT("bCastDynamicShadowAsMasked") },
		{ TEXT("/defaults/dithered_lod_transition"), TEXT("defaults"), TEXT("dithered_lod_transition"), TEXT("DitheredLODTransition") },
		{ TEXT("/defaults/dither_opacity_mask"), TEXT("defaults"), TEXT("dither_opacity_mask"), TEXT("DitherOpacityMask") },
		{ TEXT("/defaults/allow_negative_emissive_color"), TEXT("defaults"), TEXT("allow_negative_emissive_color"), TEXT("bAllowNegativeEmissiveColor") },
		{ TEXT("/defaults/has_pixel_animation"), TEXT("defaults"), TEXT("has_pixel_animation"), TEXT("bHasPixelAnimation") },
		{ TEXT("/defaults/enable_tessellation"), TEXT("defaults"), TEXT("enable_tessellation"), TEXT("bEnableTessellation") },
		{ TEXT("/defaults/enable_displacement_fade"), TEXT("defaults"), TEXT("enable_displacement_fade"), TEXT("bEnableDisplacementFade") },
		{ TEXT("/defaults/num_customized_uvs"), TEXT("defaults"), TEXT("num_customized_uvs"), TEXT("NumCustomizedUVs") },
		{ TEXT("/defaults/tangent_space_normal"), TEXT("defaults"), TEXT("tangent_space_normal"), TEXT("bTangentSpaceNormal") },
		{ TEXT("/defaults/responsive_aa"), TEXT("defaults"), TEXT("responsive_aa"), TEXT("bEnableResponsiveAA") },
		{ TEXT("/defaults/screen_space_reflections"), TEXT("defaults"), TEXT("screen_space_reflections"), TEXT("bScreenSpaceReflections") },
		{ TEXT("/defaults/contact_shadows"), TEXT("defaults"), TEXT("contact_shadows"), TEXT("bContactShadows") },
		{ TEXT("/defaults/disable_depth_test"), TEXT("defaults"), TEXT("disable_depth_test"), TEXT("bDisableDepthTest") },
		{ TEXT("/defaults/write_only_alpha"), TEXT("defaults"), TEXT("write_only_alpha"), TEXT("bWriteOnlyAlpha") },
		{ TEXT("/defaults/generate_spherical_particle_normals"), TEXT("defaults"), TEXT("generate_spherical_particle_normals"), TEXT("bGenerateSphericalParticleNormals") },
		{ TEXT("/defaults/opacity_mask_clip_value"), TEXT("defaults"), TEXT("opacity_mask_clip_value"), TEXT("OpacityMaskClipValue") },
		{ TEXT("/usage/used_as_special_engine_material"), TEXT("usage"), TEXT("used_as_special_engine_material"), TEXT("bUsedAsSpecialEngineMaterial") },
		{ TEXT("/usage/used_with_static_mesh"), TEXT("usage"), TEXT("used_with_static_mesh"), TEXT("bUsedWithStaticMesh") },
		{ TEXT("/usage/used_with_skeletal_mesh"), TEXT("usage"), TEXT("used_with_skeletal_mesh"), TEXT("bUsedWithSkeletalMesh") },
		{ TEXT("/usage/used_with_editor_compositing"), TEXT("usage"), TEXT("used_with_editor_compositing"), TEXT("bUsedWithEditorCompositing") },
		{ TEXT("/usage/used_with_particle_sprites"), TEXT("usage"), TEXT("used_with_particle_sprites"), TEXT("bUsedWithParticleSprites") },
		{ TEXT("/usage/used_with_beam_trails"), TEXT("usage"), TEXT("used_with_beam_trails"), TEXT("bUsedWithBeamTrails") },
		{ TEXT("/usage/used_with_mesh_particles"), TEXT("usage"), TEXT("used_with_mesh_particles"), TEXT("bUsedWithMeshParticles") },
		{ TEXT("/usage/used_with_niagara_sprites"), TEXT("usage"), TEXT("used_with_niagara_sprites"), TEXT("bUsedWithNiagaraSprites") },
		{ TEXT("/usage/used_with_niagara_ribbons"), TEXT("usage"), TEXT("used_with_niagara_ribbons"), TEXT("bUsedWithNiagaraRibbons") },
		{ TEXT("/usage/used_with_niagara_mesh_particles"), TEXT("usage"), TEXT("used_with_niagara_mesh_particles"), TEXT("bUsedWithNiagaraMeshParticles") },
		{ TEXT("/usage/used_with_geometry_cache"), TEXT("usage"), TEXT("used_with_geometry_cache"), TEXT("bUsedWithGeometryCache") },
		{ TEXT("/usage/used_with_material_cache"), TEXT("usage"), TEXT("used_with_material_cache"), TEXT("bUsedWithMaterialCache") },
		{ TEXT("/usage/used_with_static_lighting"), TEXT("usage"), TEXT("used_with_static_lighting"), TEXT("bUsedWithStaticLighting") },
		{ TEXT("/usage/used_with_morph_targets"), TEXT("usage"), TEXT("used_with_morph_targets"), TEXT("bUsedWithMorphTargets") },
		{ TEXT("/usage/used_with_spline_meshes"), TEXT("usage"), TEXT("used_with_spline_meshes"), TEXT("bUsedWithSplineMeshes") },
		{ TEXT("/usage/used_with_instanced_static_meshes"), TEXT("usage"), TEXT("used_with_instanced_static_meshes"), TEXT("bUsedWithInstancedStaticMeshes") },
		{ TEXT("/usage/used_with_geometry_collections"), TEXT("usage"), TEXT("used_with_geometry_collections"), TEXT("bUsedWithGeometryCollections") },
		{ TEXT("/usage/used_with_clothing"), TEXT("usage"), TEXT("used_with_clothing"), TEXT("bUsedWithClothing") },
		{ TEXT("/usage/used_with_water"), TEXT("usage"), TEXT("used_with_water"), TEXT("bUsedWithWater") },
		{ TEXT("/usage/used_with_hair_strands"), TEXT("usage"), TEXT("used_with_hair_strands"), TEXT("bUsedWithHairStrands") },
		{ TEXT("/usage/used_with_lidar_point_cloud"), TEXT("usage"), TEXT("used_with_lidar_point_cloud"), TEXT("bUsedWithLidarPointCloud") },
		{ TEXT("/usage/used_with_virtual_heightfield_mesh"), TEXT("usage"), TEXT("used_with_virtual_heightfield_mesh"), TEXT("bUsedWithVirtualHeightfieldMesh") },
		{ TEXT("/usage/used_with_nanite"), TEXT("usage"), TEXT("used_with_nanite"), TEXT("bUsedWithNanite") },
		{ TEXT("/usage/used_with_volumetric_cloud"), TEXT("usage"), TEXT("used_with_volumetric_cloud"), TEXT("bUsedWithVolumetricCloud") },
		{ TEXT("/usage/used_with_heterogeneous_volumes"), TEXT("usage"), TEXT("used_with_heterogeneous_volumes"), TEXT("bUsedWithHeterogeneousVolumes") },
		{ TEXT("/usage/used_with_neural_networks"), TEXT("usage"), TEXT("used_with_neural_networks"), TEXT("bUsedWithNeuralNetworks") }
	};

	const FMaterialStructureRouteSpec MaterialStructureRouteSpecs[] = {
		{ TEXT("/graph/comments"), TEXT("graph"), TEXT("comments"), EMaterialStructureKind::GraphComments }
	};

	const FMaterialRootInputSpec MaterialRootInputSpecs[] = {
		{ TEXT("base_color"), TEXT("BaseColor"), EMaterialRootInputKind::Color, INDEX_NONE },
		{ TEXT("metallic"), TEXT("Metallic"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("specular"), TEXT("Specular"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("roughness"), TEXT("Roughness"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("anisotropy"), TEXT("Anisotropy"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("normal"), TEXT("Normal"), EMaterialRootInputKind::Vector, INDEX_NONE },
		{ TEXT("tangent"), TEXT("Tangent"), EMaterialRootInputKind::Vector, INDEX_NONE },
		{ TEXT("emissive_color"), TEXT("EmissiveColor"), EMaterialRootInputKind::Color, INDEX_NONE },
		{ TEXT("opacity"), TEXT("Opacity"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("opacity_mask"), TEXT("OpacityMask"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("world_position_offset"), TEXT("WorldPositionOffset"), EMaterialRootInputKind::Vector, INDEX_NONE },
		{ TEXT("displacement"), TEXT("Displacement"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("subsurface_color"), TEXT("SubsurfaceColor"), EMaterialRootInputKind::Color, INDEX_NONE },
		{ TEXT("clear_coat"), TEXT("ClearCoat"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("clear_coat_roughness"), TEXT("ClearCoatRoughness"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("ambient_occlusion"), TEXT("AmbientOcclusion"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("refraction"), TEXT("Refraction"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("customized_uv_0"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 0 },
		{ TEXT("customized_uv_1"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 1 },
		{ TEXT("customized_uv_2"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 2 },
		{ TEXT("customized_uv_3"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 3 },
		{ TEXT("customized_uv_4"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 4 },
		{ TEXT("customized_uv_5"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 5 },
		{ TEXT("customized_uv_6"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 6 },
		{ TEXT("customized_uv_7"), TEXT("CustomizedUVs"), EMaterialRootInputKind::Vector2, 7 },
		{ TEXT("pixel_depth_offset"), TEXT("PixelDepthOffset"), EMaterialRootInputKind::Scalar, INDEX_NONE },
		{ TEXT("surface_thickness"), TEXT("SurfaceThickness"), EMaterialRootInputKind::Scalar, INDEX_NONE }
	};

	FString NormalizePatchPath(const FString& Path)
	{
		FString Result = Path;
		Result.TrimStartAndEndInline();
		if (!Result.StartsWith(TEXT("/"), ESearchCase::CaseSensitive))
		{
			Result = TEXT("/") + Result;
		}
		return Result;
	}

	FString DecodeJsonPointerToken(const FString& Token)
	{
		FString Result = Token;
		Result.ReplaceInline(TEXT("~1"), TEXT("/"), ESearchCase::CaseSensitive);
		Result.ReplaceInline(TEXT("~0"), TEXT("~"), ESearchCase::CaseSensitive);
		return Result;
	}

	bool IsExplicitNullJsonValue(const TSharedPtr<FJsonValue>& Value)
	{
		return !Value.IsValid() || Value->Type == EJson::Null || Value->Type == EJson::None;
	}

	FUnrealAssistantCommandError MakePatchError(const FString& Code, const FString& Message, const FString& AssetPath, const FString& PatchPath, const FString& Hint = MaterialPatchHint)
	{
		return { Code, Message, AssetPath, PatchPath, Hint };
	}

	const FMaterialStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FMaterialStructureRouteSpec& Spec : MaterialStructureRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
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

	bool TryReadNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return FMath::IsFinite(OutNumber);
	}

	bool TryReadBool(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
	{
		if (!Value.IsValid())
		{
			return false;
		}

		if (Value->Type == EJson::Boolean)
		{
			OutBool = Value->AsBool();
			return true;
		}

		if (Value->Type == EJson::Number)
		{
			const double Number = Value->AsNumber();
			if (!FMath::IsFinite(Number))
			{
				return false;
			}

			const double Rounded = FMath::RoundToDouble(Number);
			if (!FMath::IsNearlyEqual(Number, Rounded))
			{
				return false;
			}

			OutBool = !FMath::IsNearlyZero(Rounded);
			return true;
		}

		return false;
	}

	bool TryReadInt32Value(const TSharedPtr<FJsonValue>& Value, int32& OutInt32)
	{
		double Number = 0.0;
		if (!TryReadNumber(Value, Number))
		{
			return false;
		}

		const double Rounded = FMath::RoundToDouble(Number);
		if (!FMath::IsNearlyEqual(Number, Rounded) || Rounded < static_cast<double>(MIN_int32) || Rounded > static_cast<double>(MAX_int32))
		{
			return false;
		}

		OutInt32 = static_cast<int32>(Rounded);
		return true;
	}

	bool TryReadLinearColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutColor, FString& OutReason);

	bool TryExtractReferencePath(const TSharedPtr<FJsonValue>& Value, FString& OutPath, bool& bExplicitNull, FString& OutReason)
	{
		OutPath.Reset();
		bExplicitNull = false;
		if (IsExplicitNullJsonValue(Value))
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

		return (Object->TryGetStringField(TEXT("asset_path"), OutPath) && !OutPath.IsEmpty())
			|| (Object->TryGetStringField(TEXT("object_path"), OutPath) && !OutPath.IsEmpty())
			|| (Object->TryGetStringField(TEXT("reference"), OutPath) && !OutPath.IsEmpty());
	}

	FString GetStableObjectReference(UObject* Object)
	{
		if (Object == nullptr)
		{
			return FString();
		}

		return Object->IsAsset() ? Object->GetOutermost()->GetName() : Object->GetPathName();
	}

	bool TryLoadReferencedObject(const FString& ReferencePath, const UClass* ExpectedClass, UObject*& OutObject, FString& OutReason)
	{
		OutObject = nullptr;
		if (ReferencePath.IsEmpty())
		{
			return true;
		}

		OutObject = FSoftObjectPath(ReferencePath).TryLoad();
		if (OutObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced object '%s' could not be loaded."), *ReferencePath);
			return false;
		}

		if (ExpectedClass != nullptr && !OutObject->IsA(ExpectedClass))
		{
			OutReason = FString::Printf(TEXT("Referenced object '%s' is not compatible with expected class '%s'."), *ReferencePath, *ExpectedClass->GetPathName());
			return false;
		}

		return true;
	}

	bool TryLoadReferencedClass(const FString& ReferencePath, const UClass* MetaClass, UClass*& OutClass, FString& OutReason)
	{
		OutClass = nullptr;
		if (ReferencePath.IsEmpty())
		{
			return true;
		}

		UObject* LoadedObject = nullptr;
		if (!TryLoadReferencedObject(ReferencePath, UClass::StaticClass(), LoadedObject, OutReason))
		{
			return false;
		}

		OutClass = Cast<UClass>(LoadedObject);
		if (OutClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced class '%s' could not be resolved as UClass."), *ReferencePath);
			return false;
		}

		if (MetaClass != nullptr && !OutClass->IsChildOf(MetaClass))
		{
			OutReason = FString::Printf(TEXT("Referenced class '%s' is not compatible with expected base class '%s'."), *ReferencePath, *MetaClass->GetPathName());
			return false;
		}

		return true;
	}

	bool TryResolveEnumValueByName(const UEnum* Enum, const FString& RequestedName, int64& OutValue, FString& OutCanonicalName)
	{
		OutValue = 0;
		OutCanonicalName.Reset();
		if (Enum == nullptr)
		{
			return false;
		}

		const auto TryValue = [&](const FString& Candidate) -> bool
		{
			if (Candidate.IsEmpty())
			{
				return false;
			}

			const int64 FoundValue = Enum->GetValueByNameString(Candidate, EGetByNameFlags::CaseSensitive);
			if (FoundValue == INDEX_NONE)
			{
				return false;
			}

			OutValue = FoundValue;
			OutCanonicalName = Enum->GetNameStringByValue(FoundValue);
			return true;
		};

		if (TryValue(RequestedName))
		{
			return true;
		}

		FString ShortName = RequestedName;
		const int32 ScopeSeparator = RequestedName.Find(TEXT("::"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (ScopeSeparator != INDEX_NONE)
		{
			ShortName = RequestedName.Mid(ScopeSeparator + 2);
			if (TryValue(ShortName))
			{
				return true;
			}
		}

		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const int64 CandidateValue = Enum->GetValueByIndex(Index);
			if (CandidateValue == INDEX_NONE)
			{
				continue;
			}

			const FString FullName = Enum->GetNameStringByIndex(Index);
			FString CandidateShortName = FullName;
			const int32 CandidateScopeSeparator = FullName.Find(TEXT("::"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			if (CandidateScopeSeparator != INDEX_NONE)
			{
				CandidateShortName = FullName.Mid(CandidateScopeSeparator + 2);
			}

			if (CandidateShortName.Equals(ShortName, ESearchCase::IgnoreCase))
			{
				OutValue = CandidateValue;
				OutCanonicalName = FullName;
				return true;
			}
		}

		return false;
	}

	bool ShouldPatchProperty(const FProperty* Property)
	{
		return Property != nullptr
			&& Property->HasAnyPropertyFlags(CPF_Edit)
			&& !Property->HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient | CPF_SkipSerialization)
			&& CastField<FDelegateProperty>(Property) == nullptr
			&& CastField<FMulticastDelegateProperty>(Property) == nullptr;
	}

	bool TryResolveObjectPropertyBinding(UObject* TargetObject, const FString& PropertyName, FProperty*& OutProperty, FString& OutReason)
	{
		OutProperty = nullptr;
		if (TargetObject == nullptr)
		{
			OutReason = TEXT("Target object is null.");
			return false;
		}

		OutProperty = TargetObject->GetClass()->FindPropertyByName(FName(*PropertyName));
		if (OutProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("Property '%s' does not exist on '%s'."), *PropertyName, *TargetObject->GetClass()->GetPathName());
			return false;
		}

		if (!ShouldPatchProperty(OutProperty))
		{
			OutReason = FString::Printf(TEXT("Property '%s' is not an editable reflected property."), *PropertyName);
			return false;
		}

		return true;
	}

	bool TryCanonicalizePropertyValue(FProperty* Property, const TSharedPtr<FJsonValue>& InputValue, TSharedPtr<FJsonValue>& OutValue, FString& OutReason)
	{
		OutValue.Reset();
		if (Property == nullptr)
		{
			OutReason = TEXT("Target property is null.");
			return false;
		}

		if (CastField<FBoolProperty>(Property) != nullptr)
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

		if (CastField<FIntProperty>(Property) != nullptr || CastField<FInt64Property>(Property) != nullptr || CastField<FFloatProperty>(Property) != nullptr || CastField<FDoubleProperty>(Property) != nullptr)
		{
			double NumericValue = 0.0;
			if (!TryReadNumber(InputValue, NumericValue))
			{
				OutReason = TEXT("Expected a numeric value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumericValue);
			return true;
		}

		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected an enum name string.");
				return false;
			}

			int64 EnumValue = 0;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumProperty->GetEnum(), EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *EnumName, *Property->GetName());
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}

		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			if (ByteProperty->Enum != nullptr)
			{
				FString EnumName;
				if (!TryReadString(InputValue, EnumName))
				{
					OutReason = TEXT("Expected an enum name string.");
					return false;
				}

				int64 EnumValue = 0;
				FString CanonicalName;
				if (!TryResolveEnumValueByName(ByteProperty->Enum, EnumName, EnumValue, CanonicalName))
				{
					OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *EnumName, *Property->GetName());
					return false;
				}

				OutValue = MakeShared<FJsonValueString>(CanonicalName);
				return true;
			}

			double NumericValue = 0.0;
			if (!TryReadNumber(InputValue, NumericValue))
			{
				OutReason = TEXT("Expected a numeric uint8-compatible value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(static_cast<double>(FMath::Clamp(FMath::RoundToInt(NumericValue), 0, 255)));
			return true;
		}

		if (CastField<FNameProperty>(Property) != nullptr || CastField<FStrProperty>(Property) != nullptr || CastField<FTextProperty>(Property) != nullptr)
		{
			FString StringValue;
			if (!TryReadString(InputValue, StringValue))
			{
				OutReason = TEXT("Expected a string value.");
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(StringValue);
			return true;
		}

		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
			{
				return false;
			}

			if (bExplicitNull || ReferencePath.IsEmpty())
			{
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UClass* LoadedClass = nullptr;
			if (!TryLoadReferencedClass(ReferencePath, ClassProperty->MetaClass, LoadedClass, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(LoadedClass != nullptr ? LoadedClass->GetPathName() : FString());
			return true;
		}

		if (const FSoftClassProperty* SoftClassProperty = CastField<FSoftClassProperty>(Property))
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
			{
				return false;
			}

			if (bExplicitNull || ReferencePath.IsEmpty())
			{
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UClass* LoadedClass = nullptr;
			if (!TryLoadReferencedClass(ReferencePath, SoftClassProperty->MetaClass, LoadedClass, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(LoadedClass != nullptr ? LoadedClass->GetPathName() : FString());
			return true;
		}

		if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
			{
				return false;
			}

			if (bExplicitNull || ReferencePath.IsEmpty())
			{
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UObject* LoadedObject = nullptr;
			if (!TryLoadReferencedObject(ReferencePath, SoftObjectProperty->PropertyClass, LoadedObject, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(GetStableObjectReference(LoadedObject));
			return true;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(InputValue, ReferencePath, bExplicitNull, OutReason))
			{
				return false;
			}

			if (bExplicitNull || ReferencePath.IsEmpty())
			{
				OutValue = MakeShared<FJsonValueString>(FString());
				return true;
			}

			UObject* LoadedObject = nullptr;
			if (!TryLoadReferencedObject(ReferencePath, ObjectProperty->PropertyClass, LoadedObject, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(GetStableObjectReference(LoadedObject));
			return true;
		}

		TArray<uint8> Buffer;
		Buffer.SetNumUninitialized(Property->GetSize());
		Property->InitializeValue(Buffer.GetData());

		FText FailReason;
		const bool bSuccess = FJsonObjectConverter::JsonValueToUProperty(InputValue, Property, Buffer.GetData(), 0, 0, false, &FailReason);
		if (!bSuccess)
		{
			Property->DestroyValue(Buffer.GetData());
			OutReason = FailReason.IsEmpty() ? FString::Printf(TEXT("Unable to convert JSON value for property '%s'."), *Property->GetName()) : FailReason.ToString();
			return false;
		}

		OutValue = FJsonObjectConverter::UPropertyToJsonValue(Property, Buffer.GetData(), 0, 0);
		Property->DestroyValue(Buffer.GetData());
		if (!OutValue.IsValid())
		{
			OutReason = FString::Printf(TEXT("Unable to canonicalize property '%s' to JSON."), *Property->GetName());
			return false;
		}

		return true;
	}

	bool TryApplyPropertyValue(FProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& CanonicalValue, FString& OutReason)
	{
		if (Property == nullptr || ValuePtr == nullptr)
		{
			OutReason = TEXT("Target property storage is invalid.");
			return false;
		}

		if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(Property))
		{
			BoolProperty->SetPropertyValue(ValuePtr, CanonicalValue->AsBool());
			return true;
		}

		if (const FIntProperty* IntProperty = CastField<FIntProperty>(Property))
		{
			IntProperty->SetPropertyValue(ValuePtr, static_cast<int32>(FMath::RoundToInt(CanonicalValue->AsNumber())));
			return true;
		}

		if (const FInt64Property* Int64Property = CastField<FInt64Property>(Property))
		{
			Int64Property->SetPropertyValue(ValuePtr, static_cast<int64>(FMath::RoundToDouble(CanonicalValue->AsNumber())));
			return true;
		}

		if (const FFloatProperty* FloatProperty = CastField<FFloatProperty>(Property))
		{
			FloatProperty->SetPropertyValue(ValuePtr, static_cast<float>(CanonicalValue->AsNumber()));
			return true;
		}

		if (const FDoubleProperty* DoubleProperty = CastField<FDoubleProperty>(Property))
		{
			DoubleProperty->SetPropertyValue(ValuePtr, CanonicalValue->AsNumber());
			return true;
		}

		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			int64 EnumValue = 0;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumProperty->GetEnum(), CanonicalValue->AsString(), EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *CanonicalValue->AsString(), *Property->GetName());
				return false;
			}

			EnumProperty->GetUnderlyingProperty()->SetIntPropertyValue(ValuePtr, EnumValue);
			return true;
		}

		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			if (ByteProperty->Enum != nullptr)
			{
				int64 EnumValue = 0;
				FString CanonicalName;
				if (!TryResolveEnumValueByName(ByteProperty->Enum, CanonicalValue->AsString(), EnumValue, CanonicalName))
				{
					OutReason = FString::Printf(TEXT("Enum value '%s' is not valid for property '%s'."), *CanonicalValue->AsString(), *Property->GetName());
					return false;
				}

				ByteProperty->SetPropertyValue(ValuePtr, static_cast<uint8>(EnumValue));
				return true;
			}

			ByteProperty->SetPropertyValue(ValuePtr, static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(CanonicalValue->AsNumber()), 0, 255)));
			return true;
		}

		if (const FNameProperty* NameProperty = CastField<FNameProperty>(Property))
		{
			NameProperty->SetPropertyValue(ValuePtr, FName(*CanonicalValue->AsString()));
			return true;
		}

		if (const FStrProperty* StringProperty = CastField<FStrProperty>(Property))
		{
			StringProperty->SetPropertyValue(ValuePtr, CanonicalValue->AsString());
			return true;
		}

		if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
		{
			TextProperty->SetPropertyValue(ValuePtr, FText::FromString(CanonicalValue->AsString()));
			return true;
		}

		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			UClass* LoadedClass = nullptr;
			if (!CanonicalValue->AsString().IsEmpty() && !TryLoadReferencedClass(CanonicalValue->AsString(), ClassProperty->MetaClass, LoadedClass, OutReason))
			{
				return false;
			}

			ClassProperty->SetPropertyValue(ValuePtr, LoadedClass);
			return true;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			UObject* LoadedObject = nullptr;
			if (!CanonicalValue->AsString().IsEmpty() && !TryLoadReferencedObject(CanonicalValue->AsString(), ObjectProperty->PropertyClass, LoadedObject, OutReason))
			{
				return false;
			}

			ObjectProperty->SetObjectPropertyValue(ValuePtr, LoadedObject);
			return true;
		}

		FText FailReason;
		const bool bSuccess = FJsonObjectConverter::JsonValueToUProperty(CanonicalValue, Property, ValuePtr, 0, 0, false, &FailReason);
		if (!bSuccess)
		{
			OutReason = FailReason.IsEmpty() ? FString::Printf(TEXT("Unable to apply JSON value to property '%s'."), *Property->GetName()) : FailReason.ToString();
			return false;
		}

		return true;
	}

	TSharedPtr<FJsonObject> MakeLinearColorJsonObject(const FLinearColor& Color)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("r"), Color.R);
		Result->SetNumberField(TEXT("g"), Color.G);
		Result->SetNumberField(TEXT("b"), Color.B);
		Result->SetNumberField(TEXT("a"), Color.A);
		return Result;
	}

	TSharedPtr<FJsonObject> MakeVectorJsonObject(const FVector& Vector)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("x"), Vector.X);
		Result->SetNumberField(TEXT("y"), Vector.Y);
		Result->SetNumberField(TEXT("z"), Vector.Z);
		return Result;
	}

	TSharedPtr<FJsonObject> MakeVector2JsonObject(const FVector2D& Vector)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetNumberField(TEXT("x"), Vector.X);
		Result->SetNumberField(TEXT("y"), Vector.Y);
		return Result;
	}

	bool TryReadLinearColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutColor, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a linear color object with r/g/b/a fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> Object = Value->AsObject();
		double R = 0.0;
		double G = 0.0;
		double B = 0.0;
		double A = 0.0;
		if (!Object.IsValid() || !Object->TryGetNumberField(TEXT("r"), R) || !Object->TryGetNumberField(TEXT("g"), G) || !Object->TryGetNumberField(TEXT("b"), B) || !Object->TryGetNumberField(TEXT("a"), A) || !FMath::IsFinite(R) || !FMath::IsFinite(G) || !FMath::IsFinite(B) || !FMath::IsFinite(A))
		{
			OutReason = TEXT("Linear color values must provide finite r/g/b/a numbers.");
			return false;
		}

		OutColor = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
		return true;
	}

	bool TryReadVectorValue(const TSharedPtr<FJsonValue>& Value, FVector& OutVector, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a vector object with x/y/z fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> Object = Value->AsObject();
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		if (!Object.IsValid() || !Object->TryGetNumberField(TEXT("x"), X) || !Object->TryGetNumberField(TEXT("y"), Y) || !Object->TryGetNumberField(TEXT("z"), Z) || !FMath::IsFinite(X) || !FMath::IsFinite(Y) || !FMath::IsFinite(Z))
		{
			OutReason = TEXT("Vector values must provide finite x/y/z numbers.");
			return false;
		}

		OutVector = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
		return true;
	}

	bool TryReadVector2Value(const TSharedPtr<FJsonValue>& Value, FVector2D& OutVector, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a vector2 object with x/y fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> Object = Value->AsObject();
		double X = 0.0;
		double Y = 0.0;
		if (!Object.IsValid() || !Object->TryGetNumberField(TEXT("x"), X) || !Object->TryGetNumberField(TEXT("y"), Y) || !FMath::IsFinite(X) || !FMath::IsFinite(Y))
		{
			OutReason = TEXT("Vector2 values must provide finite x/y numbers.");
			return false;
		}

		OutVector = FVector2D(static_cast<float>(X), static_cast<float>(Y));
		return true;
	}

	bool TryCanonicalizeRootInputConstant(const FMaterialRootInputSpec& Spec, const TSharedPtr<FJsonValue>& InputValue, TSharedPtr<FJsonValue>& OutValue, FString& OutReason)
	{
		if (IsExplicitNullJsonValue(InputValue))
		{
			OutValue = MakeShared<FJsonValueNull>();
			return true;
		}

		switch (Spec.Kind)
		{
		case EMaterialRootInputKind::Scalar:
		{
			double NumericValue = 0.0;
			if (!TryReadNumber(InputValue, NumericValue))
			{
				OutReason = TEXT("Material root input constant expects a finite number.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumericValue);
			return true;
		}

		case EMaterialRootInputKind::Color:
		{
			FLinearColor Color = FLinearColor::Black;
			if (!TryReadLinearColorValue(InputValue, Color, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueObject>(MakeLinearColorJsonObject(Color));
			return true;
		}

		case EMaterialRootInputKind::Vector:
		{
			FVector Vector = FVector::ZeroVector;
			if (!TryReadVectorValue(InputValue, Vector, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueObject>(MakeVectorJsonObject(Vector));
			return true;
		}

		case EMaterialRootInputKind::Vector2:
		{
			FVector2D Vector = FVector2D::ZeroVector;
			if (!TryReadVector2Value(InputValue, Vector, OutReason))
			{
				return false;
			}

			OutValue = MakeShared<FJsonValueObject>(MakeVector2JsonObject(Vector));
			return true;
		}
		}

		OutReason = TEXT("Unsupported Material root input kind.");
		return false;
	}

	const FMaterialPropertyRouteSpec* FindPropertyRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FMaterialPropertyRouteSpec& Spec : MaterialPropertyRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	const FMaterialRootInputSpec* FindRootInputSpecByExportName(const FString& ExportName)
	{
		for (const FMaterialRootInputSpec& Spec : MaterialRootInputSpecs)
		{
			if (ExportName.Equals(Spec.ExportName, ESearchCase::IgnoreCase))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	bool TryGetTargetObject(const TSharedPtr<FJsonObject>& RootObject, const FString& ObjectPath, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!RootObject.IsValid())
		{
			return false;
		}

		TArray<FString> Segments;
		ObjectPath.ParseIntoArray(Segments, TEXT("/"), true);
		if (Segments.IsEmpty())
		{
			return false;
		}

		TSharedPtr<FJsonObject> CurrentObject = RootObject;
		for (const FString& Segment : Segments)
		{
			const TSharedPtr<FJsonValue>* Value = CurrentObject->Values.Find(Segment);
			if (Value == nullptr || !Value->IsValid() || (*Value)->Type != EJson::Object)
			{
				return false;
			}

			CurrentObject = (*Value)->AsObject();
			if (!CurrentObject.IsValid())
			{
				return false;
			}
		}

		OutObject = CurrentObject;
		return true;
	}

	bool TryGetSnapshotArray(const TSharedPtr<FJsonObject>& Snapshot, const TCHAR* ContainerField, const TCHAR* ArrayField, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		TSharedPtr<FJsonObject> ContainerObject;
		if (!TryGetTargetObject(Snapshot, ContainerField, ContainerObject))
		{
			return false;
		}

		return ContainerObject->TryGetArrayField(ArrayField, OutArray) && OutArray != nullptr;
	}

	bool TryGetRootInputsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		return TryGetSnapshotArray(Snapshot, TEXT("graph"), TEXT("root_inputs"), OutArray);
	}

	bool TryGetExpressionsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		return TryGetSnapshotArray(Snapshot, TEXT("graph"), TEXT("expressions"), OutArray);
	}

	bool TryGetCommentsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		return TryGetSnapshotArray(Snapshot, TEXT("graph"), TEXT("comments"), OutArray);
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FMaterialStructureRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ContainerObject;
		if (!TryGetTargetObject(Snapshot, Spec.SnapshotObjectPath, ContainerObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = ContainerObject->Values.Find(Spec.SnapshotFieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	bool TryGetArrayObjectAt(const TArray<TSharedPtr<FJsonValue>>* Array, const int32 ArrayIndex, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (Array == nullptr || !Array->IsValidIndex(ArrayIndex))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>& Value = (*Array)[ArrayIndex];
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			return false;
		}

		OutObject = Value->AsObject();
		return OutObject.IsValid();
	}

	TSharedPtr<FJsonValue> GetCurrentRouteValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedMaterialBinding& Binding)
	{
		switch (Binding.TargetKind)
		{
		case EMaterialTargetKind::MaterialProperty:
		{
			if (Binding.PropertyRouteSpec == nullptr)
			{
				return MakeShared<FJsonValueNull>();
			}

			TSharedPtr<FJsonObject> TargetObject;
			if (!TryGetTargetObject(Snapshot, Binding.PropertyRouteSpec->SnapshotObjectPath, TargetObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			if (const TSharedPtr<FJsonValue>* Value = TargetObject->Values.Find(Binding.PropertyRouteSpec->SnapshotFieldName))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		case EMaterialTargetKind::RootInputConstant:
		{
			const TArray<TSharedPtr<FJsonValue>>* RootInputs = nullptr;
			if (!TryGetRootInputsArray(Snapshot, RootInputs))
			{
				return MakeShared<FJsonValueNull>();
			}

			TSharedPtr<FJsonObject> EntryObject;
			if (!TryGetArrayObjectAt(RootInputs, Binding.SnapshotArrayIndex, EntryObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			bool bUsesConstant = false;
			if (!EntryObject->TryGetBoolField(TEXT("uses_constant"), bUsesConstant) || !bUsesConstant)
			{
				return MakeShared<FJsonValueNull>();
			}

			if (const TSharedPtr<FJsonValue>* Value = EntryObject->Values.Find(TEXT("constant")))
			{
				return UnrealAssistant::Patching::CloneJsonValue(*Value);
			}

			return MakeShared<FJsonValueNull>();
		}

		default:
		{
			const TArray<TSharedPtr<FJsonValue>>* Expressions = nullptr;
			if (!TryGetExpressionsArray(Snapshot, Expressions))
			{
				return MakeShared<FJsonValueNull>();
			}

			TSharedPtr<FJsonObject> ExpressionObject;
			if (!TryGetArrayObjectAt(Expressions, Binding.SnapshotArrayIndex, ExpressionObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			const TSharedPtr<FJsonValue>* PropertiesValue = ExpressionObject->Values.Find(TEXT("properties"));
			if (PropertiesValue == nullptr || !PropertiesValue->IsValid() || (*PropertiesValue)->Type != EJson::Object)
			{
				return MakeShared<FJsonValueNull>();
			}

			const TSharedPtr<FJsonObject> PropertiesObject = (*PropertiesValue)->AsObject();
			const TSharedPtr<FJsonValue>* FieldValue = PropertiesObject->Values.Find(Binding.PropertyName);
			return FieldValue != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*FieldValue) : MakeShared<FJsonValueNull>();
		}
		}
	}

	void CollectMaterialExpressions(UMaterial* Material, TArray<UMaterialExpression*>& OutExpressions, TMap<FString, UMaterialExpression*>& OutExpressionMap)
	{
		OutExpressions.Reset();
		OutExpressionMap.Reset();

		const UMaterialEditorOnlyData* MaterialEditorData = Material != nullptr ? Material->GetEditorOnlyData() : nullptr;
		if (MaterialEditorData == nullptr)
		{
			return;
		}

		for (const TObjectPtr<UMaterialExpression>& Expression : MaterialEditorData->ExpressionCollection.Expressions)
		{
			if (Expression == nullptr)
			{
				continue;
			}

			const FString ExpressionId = Expression->MaterialExpressionGuid.IsValid() ? Expression->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphensLower) : Expression->GetPathName();
			OutExpressions.Add(Expression);
			OutExpressionMap.Add(ExpressionId, Expression);
		}

		Algo::Sort(OutExpressions, [](const UMaterialExpression* Left, const UMaterialExpression* Right)
		{
			const FString LeftId = Left != nullptr && Left->MaterialExpressionGuid.IsValid() ? Left->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphensLower) : (Left != nullptr ? Left->GetPathName() : FString());
			const FString RightId = Right != nullptr && Right->MaterialExpressionGuid.IsValid() ? Right->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphensLower) : (Right != nullptr ? Right->GetPathName() : FString());
			return LeftId < RightId;
		});
	}

	FString GetMaterialCommentStableId(const UMaterialExpressionComment* Comment)
	{
		if (Comment == nullptr)
		{
			return FString();
		}

		return Comment->MaterialExpressionGuid.IsValid()
			? Comment->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphensLower)
			: Comment->GetPathName();
	}

	void CollectMaterialComments(UMaterial* Material, TArray<UMaterialExpressionComment*>& OutComments, TMap<FString, UMaterialExpressionComment*>& OutCommentMap)
	{
		OutComments.Reset();
		OutCommentMap.Reset();

		const UMaterialEditorOnlyData* MaterialEditorData = Material != nullptr ? Material->GetEditorOnlyData() : nullptr;
		if (MaterialEditorData == nullptr)
		{
			return;
		}

		for (const TObjectPtr<UMaterialExpressionComment>& Comment : MaterialEditorData->ExpressionCollection.EditorComments)
		{
			if (Comment == nullptr)
			{
				continue;
			}

			const FString StableId = GetMaterialCommentStableId(Comment);
			OutComments.Add(Comment);
			OutCommentMap.Add(StableId, Comment);
		}

		Algo::Sort(OutComments, [](const UMaterialExpressionComment* Left, const UMaterialExpressionComment* Right)
		{
			return GetMaterialCommentStableId(Left) < GetMaterialCommentStableId(Right);
		});
	}

	bool TryGetStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		if (!Object.IsValid())
		{
			return false;
		}

		return Object->TryGetStringField(FieldName, OutValue);
	}

	bool TryGetInt32Field(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, int32& OutValue)
	{
		OutValue = 0;
		if (!Object.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
		return Value != nullptr && TryReadInt32Value(*Value, OutValue);
	}

	bool TryGetBoolField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, bool& OutValue)
	{
		OutValue = false;
		if (!Object.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
		return Value != nullptr && TryReadBool(*Value, OutValue);
	}

	bool TryParseMaterialCommentGuid(const FString& Input, FGuid& OutGuid)
	{
		OutGuid.Invalidate();
		const FString Trimmed = Input.TrimStartAndEnd();
		return !Trimmed.IsEmpty() && FGuid::Parse(Trimmed, OutGuid);
	}

	TSharedPtr<FJsonValue> MakeMaterialCommentJsonValue(const FUnrealAssistantMaterialCommentSpec& Comment)
	{
		TSharedPtr<FJsonObject> CommentObject = MakeShared<FJsonObject>();
		CommentObject->SetStringField(TEXT("id"), Comment.StableId);
		CommentObject->SetStringField(TEXT("object_name"), Comment.ObjectName);
		CommentObject->SetStringField(TEXT("object_path"), Comment.ObjectPath);
		CommentObject->SetStringField(TEXT("guid"), Comment.Guid.IsValid() ? Comment.Guid.ToString(EGuidFormats::DigitsWithHyphensLower) : FString());
		CommentObject->SetStringField(TEXT("text"), Comment.Text);
		CommentObject->SetNumberField(TEXT("editor_x"), Comment.EditorX);
		CommentObject->SetNumberField(TEXT("editor_y"), Comment.EditorY);
		CommentObject->SetNumberField(TEXT("size_x"), Comment.SizeX);
		CommentObject->SetNumberField(TEXT("size_y"), Comment.SizeY);
		TSharedPtr<FJsonObject> ColorObject = MakeShared<FJsonObject>();
		ColorObject->SetNumberField(TEXT("r"), Comment.Color.R);
		ColorObject->SetNumberField(TEXT("g"), Comment.Color.G);
		ColorObject->SetNumberField(TEXT("b"), Comment.Color.B);
		ColorObject->SetNumberField(TEXT("a"), Comment.Color.A);
		CommentObject->SetObjectField(TEXT("color"), ColorObject);
		CommentObject->SetNumberField(TEXT("font_size"), Comment.FontSize);
		CommentObject->SetBoolField(TEXT("show_bubble_when_zoomed"), Comment.bShowBubbleWhenZoomed);
		CommentObject->SetBoolField(TEXT("color_bubble"), Comment.bColorBubble);
		CommentObject->SetBoolField(TEXT("group_mode"), Comment.bGroupMode);
		return MakeShared<FJsonValueObject>(CommentObject);
	}

	TSharedPtr<FJsonValue> MakeMaterialCommentsJsonValue(const TArray<FUnrealAssistantMaterialCommentSpec>& Comments)
	{
		TArray<FUnrealAssistantMaterialCommentSpec> SortedComments = Comments;
		Algo::Sort(SortedComments, [](const FUnrealAssistantMaterialCommentSpec& Left, const FUnrealAssistantMaterialCommentSpec& Right)
		{
			return Left.StableId < Right.StableId;
		});

		TArray<TSharedPtr<FJsonValue>> JsonComments;
		JsonComments.Reserve(SortedComments.Num());
		for (const FUnrealAssistantMaterialCommentSpec& Comment : SortedComments)
		{
			JsonComments.Add(MakeMaterialCommentJsonValue(Comment));
		}

		return MakeShared<FJsonValueArray>(JsonComments);
	}

	bool TryBuildMaterialCommentSpec(
		UMaterial* Material,
		const TSharedPtr<FJsonObject>& CommentObject,
		const TMap<FString, UMaterialExpressionComment*>& ExistingCommentsById,
		TSet<FString>& SeenStableIds,
		FUnrealAssistantMaterialCommentSpec& OutSpec,
		FString& OutReason)
	{
		OutSpec = {};
		OutReason.Reset();

		if (Material == nullptr)
		{
			OutReason = TEXT("Material is null.");
			return false;
		}

		if (!CommentObject.IsValid())
		{
			OutReason = TEXT("Material exact /graph/comments requires each array entry to be an object.");
			return false;
		}

		FString RequestedGuidString;
		FString RequestedIdString;
		const bool bHasGuid = TryGetStringField(CommentObject, TEXT("guid"), RequestedGuidString) && !RequestedGuidString.TrimStartAndEnd().IsEmpty();
		const bool bHasId = TryGetStringField(CommentObject, TEXT("id"), RequestedIdString) && !RequestedIdString.TrimStartAndEnd().IsEmpty();

		FGuid RequestedGuid;
		const bool bGuidParsed = bHasGuid && TryParseMaterialCommentGuid(RequestedGuidString, RequestedGuid);
		if (bHasGuid && !bGuidParsed)
		{
			OutReason = TEXT("Material exact /graph/comments entries must provide a valid GUID string when the optional 'guid' field is present.");
			return false;
		}

		FGuid RequestedIdGuid;
		const bool bIdParsedAsGuid = bHasId && TryParseMaterialCommentGuid(RequestedIdString, RequestedIdGuid);
		if (bGuidParsed && bIdParsedAsGuid && RequestedGuid != RequestedIdGuid)
		{
			OutReason = TEXT("Material exact /graph/comments entry provided conflicting 'id' and 'guid' values.");
			return false;
		}

		FString ExistingLookupKey;
		if (bGuidParsed)
		{
			ExistingLookupKey = RequestedGuid.ToString(EGuidFormats::DigitsWithHyphensLower);
		}
		else if (bHasId)
		{
			ExistingLookupKey = RequestedIdString.TrimStartAndEnd();
		}

		if (!TryGetStringField(CommentObject, TEXT("text"), OutSpec.Text))
		{
			OutReason = TEXT("Material exact /graph/comments requires each entry to provide a string 'text'.");
			return false;
		}

		if (!TryGetInt32Field(CommentObject, TEXT("editor_x"), OutSpec.EditorX) ||
			!TryGetInt32Field(CommentObject, TEXT("editor_y"), OutSpec.EditorY) ||
			!TryGetInt32Field(CommentObject, TEXT("size_x"), OutSpec.SizeX) ||
			!TryGetInt32Field(CommentObject, TEXT("size_y"), OutSpec.SizeY))
		{
			OutReason = TEXT("Material exact /graph/comments requires integer editor_x, editor_y, size_x, and size_y fields.");
			return false;
		}

		const TSharedPtr<FJsonValue>* ColorValue = CommentObject->Values.Find(TEXT("color"));
		if (ColorValue == nullptr || !TryReadLinearColorValue(*ColorValue, OutSpec.Color, OutReason))
		{
			OutReason = TEXT("Material exact /graph/comments requires a valid 'color' object with numeric r/g/b/a fields.");
			return false;
		}

		if (!TryGetInt32Field(CommentObject, TEXT("font_size"), OutSpec.FontSize))
		{
			OutReason = TEXT("Material exact /graph/comments requires an integer 'font_size' field.");
			return false;
		}

		if (!TryGetBoolField(CommentObject, TEXT("show_bubble_when_zoomed"), OutSpec.bShowBubbleWhenZoomed) ||
			!TryGetBoolField(CommentObject, TEXT("color_bubble"), OutSpec.bColorBubble) ||
			!TryGetBoolField(CommentObject, TEXT("group_mode"), OutSpec.bGroupMode))
		{
			OutReason = TEXT("Material exact /graph/comments requires boolean show_bubble_when_zoomed, color_bubble, and group_mode fields.");
			return false;
		}

		if (!ExistingLookupKey.IsEmpty())
		{
			if (UMaterialExpressionComment* const* ExistingComment = ExistingCommentsById.Find(ExistingLookupKey))
			{
				OutSpec.ExistingComment = *ExistingComment;
				OutSpec.Guid = OutSpec.ExistingComment->MaterialExpressionGuid;
				OutSpec.StableId = GetMaterialCommentStableId(OutSpec.ExistingComment);
				OutSpec.ObjectName = OutSpec.ExistingComment->GetName();
				OutSpec.ObjectPath = OutSpec.ExistingComment->GetPathName();
			}
		}

		if (!OutSpec.ExistingComment)
		{
			OutSpec.Guid = bGuidParsed ? RequestedGuid : (bIdParsedAsGuid ? RequestedIdGuid : FGuid::NewGuid());
			OutSpec.StableId = OutSpec.Guid.ToString(EGuidFormats::DigitsWithHyphensLower);
			const FString BaseName = FString::Printf(TEXT("MaterialExpressionComment_UA_%s"), *OutSpec.Guid.ToString(EGuidFormats::Digits).Left(8));
			const FName UniqueName = MakeUniqueObjectName(Material, UMaterialExpressionComment::StaticClass(), FName(*BaseName));
			OutSpec.ObjectName = UniqueName.ToString();
			OutSpec.ObjectPath = FString::Printf(TEXT("%s:%s"), *Material->GetPathName(), *OutSpec.ObjectName);
		}

		if (SeenStableIds.Contains(OutSpec.StableId))
		{
			OutReason = FString::Printf(TEXT("Material exact /graph/comments cannot contain duplicate comment identities. '%s' appears more than once."), *OutSpec.StableId);
			return false;
		}

		SeenStableIds.Add(OutSpec.StableId);
		return true;
	}

	bool TryParseMaterialCommentsValue(
		UMaterial* Material,
		const TSharedPtr<FJsonValue>& InputValue,
		const TMap<FString, UMaterialExpressionComment*>& ExistingCommentsById,
		TArray<FUnrealAssistantMaterialCommentSpec>& OutComments,
		FString& OutReason)
	{
		OutComments.Reset();
		OutReason.Reset();

		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("Material exact /graph/comments expects an array value.");
			return false;
		}

		TSet<FString> SeenStableIds;
		for (const TSharedPtr<FJsonValue>& EntryValue : InputValue->AsArray())
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = TEXT("Material exact /graph/comments requires each array entry to be an object.");
				return false;
			}

			FUnrealAssistantMaterialCommentSpec Spec;
			if (!TryBuildMaterialCommentSpec(Material, EntryValue->AsObject(), ExistingCommentsById, SeenStableIds, Spec, OutReason))
			{
				return false;
			}

			OutComments.Add(MoveTemp(Spec));
		}

		Algo::Sort(OutComments, [](const FUnrealAssistantMaterialCommentSpec& Left, const FUnrealAssistantMaterialCommentSpec& Right)
		{
			return Left.StableId < Right.StableId;
		});
		return true;
	}

	bool AreMaterialCommentValuesEquivalent(const TSharedPtr<FJsonValue>& LeftValue, const TSharedPtr<FJsonValue>& RightValue)
	{
		if (!LeftValue.IsValid() || !RightValue.IsValid() || LeftValue->Type != EJson::Array || RightValue->Type != EJson::Array)
		{
			return UnrealAssistant::Patching::AreJsonValuesEqual(LeftValue, RightValue);
		}

		const TArray<TSharedPtr<FJsonValue>>& LeftComments = LeftValue->AsArray();
		const TArray<TSharedPtr<FJsonValue>>& RightComments = RightValue->AsArray();
		if (LeftComments.Num() != RightComments.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < LeftComments.Num(); ++Index)
		{
			if (!LeftComments[Index].IsValid() || !RightComments[Index].IsValid() || LeftComments[Index]->Type != EJson::Object || RightComments[Index]->Type != EJson::Object)
			{
				return false;
			}

			const TSharedPtr<FJsonObject> LeftObject = LeftComments[Index]->AsObject();
			const TSharedPtr<FJsonObject> RightObject = RightComments[Index]->AsObject();
			if (!LeftObject.IsValid() || !RightObject.IsValid())
			{
				return false;
			}

			FString LeftId;
			FString RightId;
			FString LeftGuid;
			FString RightGuid;
			FString LeftText;
			FString RightText;
			int32 LeftEditorX = 0;
			int32 RightEditorX = 0;
			int32 LeftEditorY = 0;
			int32 RightEditorY = 0;
			int32 LeftSizeX = 0;
			int32 RightSizeX = 0;
			int32 LeftSizeY = 0;
			int32 RightSizeY = 0;
			int32 LeftFontSize = 0;
			int32 RightFontSize = 0;
			bool bLeftShowBubble = false;
			bool bRightShowBubble = false;
			bool bLeftColorBubble = false;
			bool bRightColorBubble = false;
			bool bLeftGroupMode = false;
			bool bRightGroupMode = false;
			FLinearColor LeftColor = FLinearColor::White;
			FLinearColor RightColor = FLinearColor::White;
			FString UnusedReason;

			if (!TryGetStringField(LeftObject, TEXT("id"), LeftId) ||
				!TryGetStringField(RightObject, TEXT("id"), RightId) ||
				!TryGetStringField(LeftObject, TEXT("guid"), LeftGuid) ||
				!TryGetStringField(RightObject, TEXT("guid"), RightGuid) ||
				!TryGetStringField(LeftObject, TEXT("text"), LeftText) ||
				!TryGetStringField(RightObject, TEXT("text"), RightText) ||
				!TryGetInt32Field(LeftObject, TEXT("editor_x"), LeftEditorX) ||
				!TryGetInt32Field(RightObject, TEXT("editor_x"), RightEditorX) ||
				!TryGetInt32Field(LeftObject, TEXT("editor_y"), LeftEditorY) ||
				!TryGetInt32Field(RightObject, TEXT("editor_y"), RightEditorY) ||
				!TryGetInt32Field(LeftObject, TEXT("size_x"), LeftSizeX) ||
				!TryGetInt32Field(RightObject, TEXT("size_x"), RightSizeX) ||
				!TryGetInt32Field(LeftObject, TEXT("size_y"), LeftSizeY) ||
				!TryGetInt32Field(RightObject, TEXT("size_y"), RightSizeY) ||
				!TryGetInt32Field(LeftObject, TEXT("font_size"), LeftFontSize) ||
				!TryGetInt32Field(RightObject, TEXT("font_size"), RightFontSize) ||
				!TryGetBoolField(LeftObject, TEXT("show_bubble_when_zoomed"), bLeftShowBubble) ||
				!TryGetBoolField(RightObject, TEXT("show_bubble_when_zoomed"), bRightShowBubble) ||
				!TryGetBoolField(LeftObject, TEXT("color_bubble"), bLeftColorBubble) ||
				!TryGetBoolField(RightObject, TEXT("color_bubble"), bRightColorBubble) ||
				!TryGetBoolField(LeftObject, TEXT("group_mode"), bLeftGroupMode) ||
				!TryGetBoolField(RightObject, TEXT("group_mode"), bRightGroupMode))
			{
				return false;
			}

			const TSharedPtr<FJsonValue>* LeftColorValue = LeftObject->Values.Find(TEXT("color"));
			const TSharedPtr<FJsonValue>* RightColorValue = RightObject->Values.Find(TEXT("color"));
			if (LeftColorValue == nullptr || RightColorValue == nullptr ||
				!TryReadLinearColorValue(*LeftColorValue, LeftColor, UnusedReason) ||
				!TryReadLinearColorValue(*RightColorValue, RightColor, UnusedReason))
			{
				return false;
			}

			if (LeftId != RightId ||
				LeftGuid != RightGuid ||
				LeftText != RightText ||
				LeftEditorX != RightEditorX ||
				LeftEditorY != RightEditorY ||
				LeftSizeX != RightSizeX ||
				LeftSizeY != RightSizeY ||
				LeftFontSize != RightFontSize ||
				bLeftShowBubble != bRightShowBubble ||
				bLeftColorBubble != bRightColorBubble ||
				bLeftGroupMode != bRightGroupMode ||
				!FMath::IsNearlyEqual(LeftColor.R, RightColor.R) ||
				!FMath::IsNearlyEqual(LeftColor.G, RightColor.G) ||
				!FMath::IsNearlyEqual(LeftColor.B, RightColor.B) ||
				!FMath::IsNearlyEqual(LeftColor.A, RightColor.A))
			{
				return false;
			}
		}

		return true;
	}

	bool TryResolveRootInputBinding(const TSharedPtr<FJsonObject>& BeforeSnapshot, const FString& Path, FResolvedMaterialBinding& OutBinding, FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 4 || !Tokens[0].Equals(TEXT("graph"), ESearchCase::CaseSensitive) || !Tokens[1].Equals(TEXT("root_inputs"), ESearchCase::CaseSensitive) || !Tokens[3].Equals(TEXT("constant"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Material root input routes must use /graph/root_inputs/<input>/constant.");
			return false;
		}

		const FString Selector = DecodeJsonPointerToken(Tokens[2]);
		const TArray<TSharedPtr<FJsonValue>>* RootInputs = nullptr;
		if (!TryGetRootInputsArray(BeforeSnapshot, RootInputs))
		{
			OutReason = TEXT("Preview snapshot is missing graph.root_inputs.");
			return false;
		}

		const FMaterialRootInputSpec* ResolvedSpec = nullptr;
		int32 ResolvedIndex = INDEX_NONE;
		if (LexTryParseString(ResolvedIndex, *Selector))
		{
			if (!RootInputs->IsValidIndex(ResolvedIndex) || ResolvedIndex < 0 || ResolvedIndex >= UE_ARRAY_COUNT(MaterialRootInputSpecs))
			{
				OutReason = FString::Printf(TEXT("Material root input index '%s' is out of range."), *Selector);
				return false;
			}

			ResolvedSpec = &MaterialRootInputSpecs[ResolvedIndex];
		}
		else
		{
			ResolvedSpec = FindRootInputSpecByExportName(Selector);
			if (ResolvedSpec == nullptr)
			{
				OutReason = FString::Printf(TEXT("Material root input '%s' does not support constant patching."), *Selector);
				return false;
			}

			for (int32 Index = 0; Index < UE_ARRAY_COUNT(MaterialRootInputSpecs); ++Index)
			{
				if (ResolvedSpec == &MaterialRootInputSpecs[Index])
				{
					ResolvedIndex = Index;
					break;
				}
			}
		}

		TSharedPtr<FJsonObject> EntryObject;
		if (!TryGetArrayObjectAt(RootInputs, ResolvedIndex, EntryObject))
		{
			OutReason = TEXT("Preview snapshot root input entry could not be resolved.");
			return false;
		}

		FString PropertyName;
		if (!EntryObject->TryGetStringField(TEXT("property"), PropertyName) || !PropertyName.Equals(ResolvedSpec->ExportName, ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Preview snapshot root input order does not match the expected export layout.");
			return false;
		}

		OutBinding.TargetKind = EMaterialTargetKind::RootInputConstant;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.RootInputSpec = ResolvedSpec;
		OutBinding.SnapshotArrayIndex = ResolvedIndex;
		return true;
	}

	bool TryResolveExpressionBinding(UMaterial* Material, const TSharedPtr<FJsonObject>& BeforeSnapshot, const TArray<UMaterialExpression*>& SortedExpressions, const TMap<FString, UMaterialExpression*>& ExpressionMap, const FString& Path, FResolvedMaterialBinding& OutBinding, FString& OutReason)
	{
		OutBinding = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		TArray<FString> Tokens;
		NormalizedPath.Mid(1).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 5 || !Tokens[0].Equals(TEXT("graph"), ESearchCase::CaseSensitive) || !Tokens[1].Equals(TEXT("expressions"), ESearchCase::CaseSensitive) || !Tokens[3].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Material expression routes must use /graph/expressions/<expression>/properties/<field>.");
			return false;
		}

		const FString Selector = DecodeJsonPointerToken(Tokens[2]);
		const FString PropertyName = DecodeJsonPointerToken(Tokens[4]);
		const TArray<TSharedPtr<FJsonValue>>* Expressions = nullptr;
		if (!TryGetExpressionsArray(BeforeSnapshot, Expressions))
		{
			OutReason = TEXT("Preview snapshot is missing graph.expressions.");
			return false;
		}

		UMaterialExpression* Expression = nullptr;
		int32 SnapshotArrayIndex = INDEX_NONE;
		if (LexTryParseString(SnapshotArrayIndex, *Selector))
		{
			if (!SortedExpressions.IsValidIndex(SnapshotArrayIndex))
			{
				OutReason = FString::Printf(TEXT("Material expression index '%s' is out of range."), *Selector);
				return false;
			}

			Expression = SortedExpressions[SnapshotArrayIndex];
		}
		else
		{
			if (UMaterialExpression* const* FoundExpression = ExpressionMap.Find(Selector))
			{
				Expression = *FoundExpression;
			}
			else
			{
				OutReason = FString::Printf(TEXT("Material expression '%s' was not found in the current graph."), *Selector);
				return false;
			}

			for (int32 Index = 0; Index < SortedExpressions.Num(); ++Index)
			{
				if (SortedExpressions[Index] == Expression)
				{
					SnapshotArrayIndex = Index;
					break;
				}
			}
		}

		TSharedPtr<FJsonObject> ExpressionObject;
		if (!TryGetArrayObjectAt(Expressions, SnapshotArrayIndex, ExpressionObject))
		{
			OutReason = TEXT("Preview snapshot expression entry could not be resolved.");
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolveObjectPropertyBinding(Expression, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EMaterialTargetKind::ExpressionProperty;
		OutBinding.RoutePath = NormalizedPath;
		OutBinding.PropertyName = PropertyName;
		OutBinding.Property = Property;
		OutBinding.Expression = Expression;
		OutBinding.SnapshotArrayIndex = SnapshotArrayIndex;
		return true;
	}

	bool TryBuildPatchStep(const FAssetData& AssetData, UMaterial* Material, const TSharedPtr<FJsonObject>& BeforeSnapshot, const TArray<UMaterialExpression*>& SortedExpressions, const TMap<FString, UMaterialExpression*>& ExpressionMap, const FUnrealAssistantPatchOperation& Operation, FMaterialPatchStep& OutStep, FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};
		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_OPERATION"), FString::Printf(TEXT("Material route '%s' only supports replace."), *Operation.Path), AssetData.PackageName.ToString(), Operation.Path);
			return false;
		}

		const FString NormalizedPath = NormalizePatchPath(Operation.Path);
		if (const FMaterialPropertyRouteSpec* PropertyRouteSpec = FindPropertyRouteSpec(NormalizedPath))
		{
			OutStep.Binding.TargetKind = EMaterialTargetKind::MaterialProperty;
			OutStep.Binding.RoutePath = NormalizedPath;
			OutStep.Binding.PropertyRouteSpec = PropertyRouteSpec;

			FString ResolveReason;
			if (!TryResolveObjectPropertyBinding(Material, PropertyRouteSpec->PropertyName, OutStep.Binding.Property, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path);
				return false;
			}
		}
		else
		{
			FString ResolveReason;
			if (!TryResolveRootInputBinding(BeforeSnapshot, NormalizedPath, OutStep.Binding, ResolveReason) && !TryResolveExpressionBinding(Material, BeforeSnapshot, SortedExpressions, ExpressionMap, NormalizedPath, OutStep.Binding, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path);
				return false;
			}
		}

		OutStep.OldValue = GetCurrentRouteValue(BeforeSnapshot, OutStep.Binding);
		FString CanonicalReason;
		if (OutStep.Binding.TargetKind == EMaterialTargetKind::RootInputConstant)
		{
			if (OutStep.Binding.RootInputSpec == nullptr || !TryCanonicalizeRootInputConstant(*OutStep.Binding.RootInputSpec, Operation.Value, OutStep.NewValue, CanonicalReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason.IsEmpty() ? TEXT("The requested Material root input constant is invalid.") : CanonicalReason, AssetData.PackageName.ToString(), Operation.Path);
				return false;
			}
		}
		else if (!TryCanonicalizePropertyValue(OutStep.Binding.Property, Operation.Value, OutStep.NewValue, CanonicalReason))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), Operation.Path);
			return false;
		}

		return true;
	}

	bool TryGeneratePreviewSnapshot(const TSharedPtr<FJsonObject>& BeforeSnapshot, const TArray<FMaterialPatchStep>& Steps, TSharedPtr<FJsonObject>& OutPreviewSnapshot, FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FMaterialPatchStep& Step : Steps)
		{
			if (Step.Binding.TargetKind == EMaterialTargetKind::MaterialProperty)
			{
				TSharedPtr<FJsonObject> TargetObject;
				if (Step.Binding.PropertyRouteSpec == nullptr || !TryGetTargetObject(OutPreviewSnapshot, Step.Binding.PropertyRouteSpec->SnapshotObjectPath, TargetObject))
				{
					OutReason = TEXT("Material preview snapshot is missing the expected defaults or usage object.");
					return false;
				}

				TargetObject->SetField(Step.Binding.PropertyRouteSpec->SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				continue;
			}

			if (Step.Binding.TargetKind == EMaterialTargetKind::RootInputConstant)
			{
				const TArray<TSharedPtr<FJsonValue>>* RootInputs = nullptr;
				if (!TryGetRootInputsArray(OutPreviewSnapshot, RootInputs))
				{
					OutReason = TEXT("Material preview snapshot is missing graph.root_inputs.");
					return false;
				}

				TSharedPtr<FJsonObject> EntryObject;
				if (!TryGetArrayObjectAt(RootInputs, Step.Binding.SnapshotArrayIndex, EntryObject))
				{
					OutReason = TEXT("Material preview snapshot root input entry could not be resolved.");
					return false;
				}

				const bool bUsesConstant = !IsExplicitNullJsonValue(Step.NewValue);
				EntryObject->SetBoolField(TEXT("uses_constant"), bUsesConstant);
				if (bUsesConstant)
				{
					EntryObject->SetField(TEXT("constant"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}
				else
				{
					EntryObject->RemoveField(TEXT("constant"));
				}
				continue;
			}

			const TArray<TSharedPtr<FJsonValue>>* Expressions = nullptr;
			if (!TryGetExpressionsArray(OutPreviewSnapshot, Expressions))
			{
				OutReason = TEXT("Material preview snapshot is missing graph.expressions.");
				return false;
			}

			TSharedPtr<FJsonObject> ExpressionObject;
			if (!TryGetArrayObjectAt(Expressions, Step.Binding.SnapshotArrayIndex, ExpressionObject))
			{
				OutReason = TEXT("Material preview snapshot expression entry could not be resolved.");
				return false;
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			const TSharedPtr<FJsonValue>* PropertiesValue = ExpressionObject->Values.Find(TEXT("properties"));
			if (PropertiesValue != nullptr && (*PropertiesValue).IsValid() && (*PropertiesValue)->Type == EJson::Object)
			{
				PropertiesObject = (*PropertiesValue)->AsObject();
			}
			if (!PropertiesObject.IsValid())
			{
				PropertiesObject = MakeShared<FJsonObject>();
				ExpressionObject->SetObjectField(TEXT("properties"), PropertiesObject);
			}

			PropertiesObject->SetField(Step.Binding.PropertyName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			if (Step.Binding.PropertyName.Equals(TEXT("MaterialExpressionEditorX"), ESearchCase::CaseSensitive) && Step.NewValue.IsValid() && Step.NewValue->Type == EJson::Number)
			{
				ExpressionObject->SetNumberField(TEXT("editor_x"), Step.NewValue->AsNumber());
			}
			else if (Step.Binding.PropertyName.Equals(TEXT("MaterialExpressionEditorY"), ESearchCase::CaseSensitive) && Step.NewValue.IsValid() && Step.NewValue->Type == EJson::Number)
			{
				ExpressionObject->SetNumberField(TEXT("editor_y"), Step.NewValue->AsNumber());
			}
			else if (Step.Binding.PropertyName.Equals(TEXT("bRealtimePreview"), ESearchCase::CaseSensitive) && Step.NewValue.IsValid() && Step.NewValue->Type == EJson::Boolean)
			{
				ExpressionObject->SetBoolField(TEXT("realtime_preview"), Step.NewValue->AsBool());
			}
			else if (Step.Binding.PropertyName.Equals(TEXT("Desc"), ESearchCase::CaseSensitive) && Step.NewValue.IsValid() && Step.NewValue->Type == EJson::String)
			{
				ExpressionObject->SetStringField(TEXT("comment"), Step.NewValue->AsString());
			}
		}

		return true;
	}

	void BuildDiffFromPatchSteps(const TArray<FMaterialPatchStep>& Steps, TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FMaterialPatchStep& Step : Steps)
		{
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				continue;
			}

			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.Binding.RoutePath;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool DoWritableRouteValuesMatch(const TArray<FMaterialPatchStep>& Steps, const TSharedPtr<FJsonObject>& LeftSnapshot, const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FMaterialPatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(GetCurrentRouteValue(LeftSnapshot, Step.Binding), GetCurrentRouteValue(RightSnapshot, Step.Binding)))
			{
				return false;
			}
		}

		return true;
	}

	bool TryResolveRootInputStorage(UMaterial* Material, const FMaterialRootInputSpec& Spec, void*& OutValuePtr, FString& OutReason)
	{
		OutValuePtr = nullptr;
		UMaterialEditorOnlyData* MaterialEditorData = Material != nullptr ? Material->GetEditorOnlyData() : nullptr;
		if (MaterialEditorData == nullptr)
		{
			OutReason = TEXT("Material is missing editor-only root input data.");
			return false;
		}

		FProperty* Property = MaterialEditorData->GetClass()->FindPropertyByName(FName(Spec.EditorPropertyName));
		if (Property == nullptr)
		{
			OutReason = FString::Printf(TEXT("Material root input property '%s' does not exist."), Spec.EditorPropertyName);
			return false;
		}

		if (Spec.ArrayIndex != INDEX_NONE && Property->ArrayDim <= Spec.ArrayIndex)
		{
			OutReason = FString::Printf(TEXT("Material root input property '%s' does not contain index %d."), Spec.EditorPropertyName, Spec.ArrayIndex);
			return false;
		}

		OutValuePtr = Property->ContainerPtrToValuePtr<void>(MaterialEditorData, Spec.ArrayIndex == INDEX_NONE ? 0 : Spec.ArrayIndex);
		return OutValuePtr != nullptr;
	}

	bool TryApplyRootInputConstant(UMaterial* Material, const FMaterialRootInputSpec& Spec, const TSharedPtr<FJsonValue>& CanonicalValue, FString& OutReason)
	{
		void* ValuePtr = nullptr;
		if (!TryResolveRootInputStorage(Material, Spec, ValuePtr, OutReason))
		{
			return false;
		}

		const bool bUseConstant = !IsExplicitNullJsonValue(CanonicalValue);
		switch (Spec.Kind)
		{
		case EMaterialRootInputKind::Scalar:
		{
			FScalarMaterialInput* Input = static_cast<FScalarMaterialInput*>(ValuePtr);
			Input->UseConstant = bUseConstant ? 1u : 0u;
			if (bUseConstant)
			{
				Input->Constant = static_cast<float>(CanonicalValue->AsNumber());
			}
			return true;
		}

		case EMaterialRootInputKind::Color:
		{
			FColorMaterialInput* Input = static_cast<FColorMaterialInput*>(ValuePtr);
			Input->UseConstant = bUseConstant ? 1u : 0u;
			if (bUseConstant)
			{
				FLinearColor Color = FLinearColor::Black;
				if (!TryReadLinearColorValue(CanonicalValue, Color, OutReason))
				{
					return false;
				}

				Input->Constant = Color;
			}
			return true;
		}

		case EMaterialRootInputKind::Vector:
		{
			FVectorMaterialInput* Input = static_cast<FVectorMaterialInput*>(ValuePtr);
			Input->UseConstant = bUseConstant ? 1u : 0u;
			if (bUseConstant)
			{
				FVector Vector = FVector::ZeroVector;
				if (!TryReadVectorValue(CanonicalValue, Vector, OutReason))
				{
					return false;
				}

				Input->Constant = FVector3f(static_cast<float>(Vector.X), static_cast<float>(Vector.Y), static_cast<float>(Vector.Z));
			}
			return true;
		}

		default:
		{
			FVector2MaterialInput* Input = static_cast<FVector2MaterialInput*>(ValuePtr);
			Input->UseConstant = bUseConstant ? 1u : 0u;
			if (bUseConstant)
			{
				FVector2D Vector = FVector2D::ZeroVector;
				if (!TryReadVector2Value(CanonicalValue, Vector, OutReason))
				{
					return false;
				}

				Input->Constant = FVector2f(static_cast<float>(Vector.X), static_cast<float>(Vector.Y));
			}
			return true;
		}
		}
	}

	bool BuildPatchPlan(const FAssetData& AssetData, UMaterial* Material, const TSharedPtr<FJsonObject>& BeforeSnapshot, const TArray<FUnrealAssistantPatchOperation>& PatchOperations, TArray<FMaterialPatchStep>& OutSteps, TArray<FString>& OutWarnings, TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TArray<UMaterialExpression*> SortedExpressions;
		TMap<FString, UMaterialExpression*> ExpressionMap;
		CollectMaterialExpressions(Material, SortedExpressions, ExpressionMap);

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FMaterialPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, Material, BeforeSnapshot, SortedExpressions, ExpressionMap, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current Material value and was skipped."), *Step.Binding.RoutePath));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyPatchSteps(UMaterial* Material, const TArray<FMaterialPatchStep>& Steps, FString& OutReason)
	{
		if (Material == nullptr)
		{
			OutReason = TEXT("Material is null.");
			return false;
		}

		Material->Modify();
		if (UMaterialEditorOnlyData* MaterialEditorData = Material->GetEditorOnlyData())
		{
			MaterialEditorData->Modify();
		}
		Material->PreEditChange(nullptr);

		for (const FMaterialPatchStep& Step : Steps)
		{
			if (Step.Binding.TargetKind == EMaterialTargetKind::MaterialProperty)
			{
				FProperty* LiveProperty = nullptr;
				if (Step.Binding.PropertyRouteSpec == nullptr || !TryResolveObjectPropertyBinding(Material, Step.Binding.PropertyRouteSpec->PropertyName, LiveProperty, OutReason))
				{
					return false;
				}

				void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(Material);
				if (ValuePtr == nullptr || !TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
				{
					return false;
				}
				continue;
			}

			if (Step.Binding.TargetKind == EMaterialTargetKind::RootInputConstant)
			{
				if (Step.Binding.RootInputSpec == nullptr || !TryApplyRootInputConstant(Material, *Step.Binding.RootInputSpec, Step.NewValue, OutReason))
				{
					return false;
				}
				continue;
			}

			if (Step.Binding.Expression == nullptr)
			{
				OutReason = TEXT("Material expression binding is missing the target expression.");
				return false;
			}

			Step.Binding.Expression->Modify();
			FProperty* LiveProperty = nullptr;
			if (!TryResolveObjectPropertyBinding(Step.Binding.Expression, Step.Binding.PropertyName, LiveProperty, OutReason))
			{
				return false;
			}

			void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(Step.Binding.Expression);
			if (ValuePtr == nullptr || !TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
			{
				return false;
			}
		}

		Material->PostEditChange();
		Material->MarkPackageDirty();
		return true;
	}

	void ApplyStructurePreviewSnapshot(const TSharedPtr<FJsonObject>& Snapshot, const TArray<FMaterialStructurePatchStep>& Steps)
	{
		if (!Snapshot.IsValid())
		{
			return;
		}

		for (const FMaterialStructurePatchStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			TSharedPtr<FJsonObject> ContainerObject;
			if (TryGetTargetObject(Snapshot, Step.RouteSpec->SnapshotObjectPath, ContainerObject))
			{
				ContainerObject->SetField(Step.RouteSpec->SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			}

			TSharedPtr<FJsonObject> MetadataObject;
			if (TryGetTargetObject(Snapshot, TEXT("metadata"), MetadataObject))
			{
				MetadataObject->SetNumberField(TEXT("comment_count"), Step.Comments.Num());
			}
		}
	}

	void BuildStructureDiffFromPatchSteps(const TArray<FMaterialStructurePatchStep>& Steps, TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FMaterialStructurePatchStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr || UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				continue;
			}

			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.RouteSpec->Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool DoStructureRouteValuesMatch(const TArray<FMaterialStructurePatchStep>& Steps, const TSharedPtr<FJsonObject>& LeftSnapshot, const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FMaterialStructurePatchStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			const TSharedPtr<FJsonValue> LeftValue = GetCurrentStructureValue(LeftSnapshot, *Step.RouteSpec);
			const TSharedPtr<FJsonValue> RightValue = GetCurrentStructureValue(RightSnapshot, *Step.RouteSpec);
			if (Step.RouteSpec->Kind == EMaterialStructureKind::GraphComments)
			{
				if (!AreMaterialCommentValuesEquivalent(LeftValue, RightValue))
				{
					return false;
				}
			}
			else if (!UnrealAssistant::Patching::AreJsonValuesEqual(LeftValue, RightValue))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		UMaterial* Material,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FMaterialStructurePatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TArray<UMaterialExpressionComment*> ExistingComments;
		TMap<FString, UMaterialExpressionComment*> ExistingCommentsById;
		CollectMaterialComments(Material, ExistingComments, ExistingCommentsById);

		TSet<FString> SeenPaths;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_OPERATION"), FString::Printf(TEXT("Material structure route '%s' only supports replace."), *Operation.Path), AssetData.PackageName.ToString(), Operation.Path, MaterialStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_REQUEST"), FString::Printf(TEXT("Material exact route '%s' appears more than once in the same request."), *NormalizedPath), AssetData.PackageName.ToString(), Operation.Path, MaterialStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FMaterialStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), TEXT("Material structure routes currently support only exact /graph/comments."), AssetData.PackageName.ToString(), Operation.Path, MaterialStructurePatchHint));
				return false;
			}

			FMaterialStructurePatchStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryParseMaterialCommentsValue(Material, Operation.Value, ExistingCommentsById, Step.Comments, ParseReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path, MaterialStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeMaterialCommentsJsonValue(Step.Comments);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(TEXT("Patch '/graph/comments' does not change the current Material comment block and was skipped."));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyStructureSteps(UMaterial* Material, const TArray<FMaterialStructurePatchStep>& Steps, FString& OutReason)
	{
		if (Material == nullptr)
		{
			OutReason = TEXT("Material is null.");
			return false;
		}

		UMaterialEditorOnlyData* MaterialEditorData = Material->GetEditorOnlyData();
		if (MaterialEditorData == nullptr)
		{
			OutReason = TEXT("Material is missing editor-only data.");
			return false;
		}

		Material->Modify();
		MaterialEditorData->Modify();
		Material->PreEditChange(nullptr);

		for (const FMaterialStructurePatchStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind != EMaterialStructureKind::GraphComments)
			{
				OutReason = TEXT("Unsupported Material structure route kind.");
				return false;
			}

			TArray<UMaterialExpressionComment*> LiveComments;
			TMap<FString, UMaterialExpressionComment*> LiveCommentsById;
			CollectMaterialComments(Material, LiveComments, LiveCommentsById);

			TArray<TObjectPtr<UMaterialExpressionComment>> FinalComments;
			FinalComments.Reserve(Step.Comments.Num());
			for (const FUnrealAssistantMaterialCommentSpec& PlannedComment : Step.Comments)
			{
				UMaterialExpressionComment* Comment = PlannedComment.ExistingComment;
				if (Comment == nullptr)
				{
					if (UMaterialExpressionComment* const* ExistingComment = LiveCommentsById.Find(PlannedComment.StableId))
					{
						Comment = *ExistingComment;
					}
				}

				if (Comment == nullptr)
				{
					Comment = NewObject<UMaterialExpressionComment>(Material, FName(*PlannedComment.ObjectName), RF_Transactional);
				}

				if (Comment == nullptr)
				{
					OutReason = TEXT("Failed to allocate a Material comment expression.");
					return false;
				}

				Comment->Modify();
				Comment->Material = Material;
				Comment->Function = nullptr;
				Comment->SubgraphExpression = nullptr;
				Comment->MaterialExpressionGuid = PlannedComment.Guid;
				Comment->Text = PlannedComment.Text;
				Comment->MaterialExpressionEditorX = PlannedComment.EditorX;
				Comment->MaterialExpressionEditorY = PlannedComment.EditorY;
				Comment->SizeX = PlannedComment.SizeX;
				Comment->SizeY = PlannedComment.SizeY;
				Comment->CommentColor = PlannedComment.Color;
				Comment->FontSize = PlannedComment.FontSize;
				Comment->bCommentBubbleVisible_InDetailsPanel = PlannedComment.bShowBubbleWhenZoomed;
				Comment->bColorCommentBubble = PlannedComment.bColorBubble;
				Comment->bGroupMode = PlannedComment.bGroupMode;
				FinalComments.Add(Comment);
			}

			Material->GetExpressionCollection().EditorComments = MoveTemp(FinalComments);
		}

		Material->PostEditChange();
		Material->MarkPackageDirty();
		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UMaterial* Material,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Material, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FMaterialStructurePatchStep> PatchSteps;
		if (!BuildStructurePatchPlan(AssetData, Material, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.AfterPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
		ApplyStructurePreviewSnapshot(OutResult.AfterPreviewSnapshot, PatchSteps);

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromPatchSteps(PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Material assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save Material assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective Material structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(Material, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), MaterialStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(Material, TEXT("Material"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Material auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Material, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live Material structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecutePatchInternal(const FAssetData& AssetData, UMaterial* Material, const TArray<FUnrealAssistantPatchOperation>& PatchOperations, bool bDryRun, const FString& RequestId, bool bAutoSave, FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Material, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FMaterialPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, Material, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildDiffFromPatchSteps(PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Material assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save Material assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective Material changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(Material, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(Material, TEXT("Material"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Material auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Material, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live Material result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantMaterialWriter::ExecutePatch(const FAssetData& AssetData, UMaterial* Material, const TArray<FUnrealAssistantPatchOperation>& PatchOperations, bool bDryRun, const FString& RequestId, bool bAutoCompile, bool bAutoSave, FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;

	bool bHasStructureOperations = false;
	bool bHasNonStructureOperations = false;
	for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
	{
		if (FindStructureRouteSpec(Operation.Path) != nullptr)
		{
			bHasStructureOperations = true;
		}
		else
		{
			bHasNonStructureOperations = true;
		}
	}

	if (bHasStructureOperations && bHasNonStructureOperations)
	{
		OutResult = {};
		OutResult.Errors.Add({
			TEXT("INVALID_REQUEST"),
			TEXT("Material Layer 2 exact /graph/comments requests must currently be sent separately from Material Layer 1 /defaults, /usage, /graph/root_inputs/<input>/constant, and /graph/expressions/<expression>/properties/<field> routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			MaterialStructurePatchHint
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, Material, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, Material, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
