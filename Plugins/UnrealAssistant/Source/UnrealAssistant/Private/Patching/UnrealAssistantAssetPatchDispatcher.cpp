#include "Patching/UnrealAssistantAssetPatchDispatcher.h"

#include "Animation/UnrealAssistantAnimMontageWriter.h"
#include "Animation/UnrealAssistantAnimSequenceWriter.h"
#include "Animation/UnrealAssistantBlendSpaceWriter.h"
#include "Animation/UnrealAssistantSkeletonWriter.h"
#include "AI/UnrealAssistantBehaviorTreeWriter.h"
#include "AI/UnrealAssistantBlackboardDataWriter.h"
#include "AI/UnrealAssistantStateTreeWriter.h"
#include "AssetRegistry/AssetData.h"
#include "Blueprint/UnrealAssistantBlueprintWriter.h"
#include "Curve/UnrealAssistantCurveLinearColorWriter.h"
#include "Curve/UnrealAssistantCurveFloatWriter.h"
#include "ControlRig/UnrealAssistantControlRigBlueprintWriter.h"
#include "Data/UnrealAssistantDataAssetWriter.h"
#include "Export/UnrealAssistantAssetExporter.h"
#include "Input/UnrealAssistantInputActionWriter.h"
#include "Input/UnrealAssistantInputMappingContextWriter.h"
#include "Material/UnrealAssistantMaterialWriter.h"
#include "Material/UnrealAssistantMaterialFunctionWriter.h"
#include "Material/UnrealAssistantMaterialParameterCollectionWriter.h"
#include "Material/UnrealAssistantMaterialInstanceWriter.h"
#include "Mesh/UnrealAssistantSkeletalMeshWriter.h"
#include "Mesh/UnrealAssistantStaticMeshWriter.h"
#include "Niagara/UnrealAssistantNiagaraEmitterWriter.h"
#include "Niagara/UnrealAssistantNiagaraSystemWriter.h"
#include "Niagara/UnrealAssistantNiagaraParameterCollectionWriter.h"
#include "Physics/UnrealAssistantPhysicsAssetWriter.h"
#include "Sequence/UnrealAssistantLevelSequenceWriter.h"
#include "Texture/UnrealAssistantTexture2DWriter.h"
#include "Texture/UnrealAssistantTextureRenderTarget2DWriter.h"
#include "Widget/UnrealAssistantWidgetBlueprintWriter.h"
#include "World/UnrealAssistantWorldWriter.h"
#include "WidgetBlueprint.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "Curves/CurveLinearColor.h"
#include "Curves/CurveFloat.h"
#include "ControlRigBlueprint.h"
#include "Engine/DataAsset.h"
#include "Engine/Blueprint.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Materials/Material.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialInstanceConstant.h"
#include "LevelSequence.h"
#include "NiagaraEmitter.h"
#include "NiagaraSystem.h"
#include "NiagaraParameterCollection.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BehaviorTree.h"
#include "StateTree.h"

namespace
{
	constexpr const TCHAR* BlueprintAssetClass = TEXT("/Script/Engine.Blueprint");
	constexpr const TCHAR* AnimBlueprintAssetClass = TEXT("/Script/Engine.AnimBlueprint");
	constexpr const TCHAR* AnimMontageAssetClass = TEXT("/Script/Engine.AnimMontage");
	constexpr const TCHAR* AnimSequenceAssetClass = TEXT("/Script/Engine.AnimSequence");
	constexpr const TCHAR* BlendSpaceAssetClass = TEXT("/Script/Engine.BlendSpace");
	constexpr const TCHAR* CurveLinearColorAssetClass = TEXT("/Script/Engine.CurveLinearColor");
	constexpr const TCHAR* CurveFloatAssetClass = TEXT("/Script/Engine.CurveFloat");
	constexpr const TCHAR* ControlRigBlueprintAssetClass = TEXT("/Script/ControlRigDeveloper.ControlRigBlueprint");
	constexpr const TCHAR* BehaviorTreeAssetClass = TEXT("/Script/AIModule.BehaviorTree");
	constexpr const TCHAR* BlackboardDataAssetClass = TEXT("/Script/AIModule.BlackboardData");
	constexpr const TCHAR* InputActionAssetClass = TEXT("/Script/EnhancedInput.InputAction");
	constexpr const TCHAR* InputMappingContextAssetClass = TEXT("/Script/EnhancedInput.InputMappingContext");
	constexpr const TCHAR* LevelSequenceAssetClass = TEXT("/Script/LevelSequence.LevelSequence");
	constexpr const TCHAR* MaterialAssetClass = TEXT("/Script/Engine.Material");
	constexpr const TCHAR* MaterialParameterCollectionAssetClass = TEXT("/Script/Engine.MaterialParameterCollection");
	constexpr const TCHAR* MaterialInstanceAssetClass = TEXT("/Script/Engine.MaterialInstanceConstant");
	constexpr const TCHAR* NiagaraEmitterAssetClass = TEXT("/Script/Niagara.NiagaraEmitter");
	constexpr const TCHAR* NiagaraSystemAssetClass = TEXT("/Script/Niagara.NiagaraSystem");
	constexpr const TCHAR* NiagaraParameterCollectionAssetClass = TEXT("/Script/Niagara.NiagaraParameterCollection");
	constexpr const TCHAR* PhysicsAssetClass = TEXT("/Script/Engine.PhysicsAsset");
	constexpr const TCHAR* StateTreeAssetClass = TEXT("/Script/StateTreeModule.StateTree");
	constexpr const TCHAR* SkeletonAssetClass = TEXT("/Script/Engine.Skeleton");
	constexpr const TCHAR* SkeletalMeshAssetClass = TEXT("/Script/Engine.SkeletalMesh");
	constexpr const TCHAR* StaticMeshAssetClass = TEXT("/Script/Engine.StaticMesh");
	constexpr const TCHAR* Texture2DAssetClass = TEXT("/Script/Engine.Texture2D");
	constexpr const TCHAR* TextureRenderTarget2DAssetClass = TEXT("/Script/Engine.TextureRenderTarget2D");
	constexpr const TCHAR* WidgetBlueprintAssetClass = TEXT("/Script/UMGEditor.WidgetBlueprint");
	constexpr const TCHAR* WorldAssetClass = TEXT("/Script/Engine.World");

	bool HasExporterAssetType(const FAssetData& AssetData, const TCHAR* AssetType)
	{
		return FUnrealAssistantAssetExporter::DescribeSupport(AssetData).AssetType == AssetType;
	}

	bool IsBlueprintPatchAssetClass(const FString& AssetClass)
	{
		return AssetClass == BlueprintAssetClass || AssetClass == AnimBlueprintAssetClass;
	}

	bool IsPatchableDataAsset(const FAssetData& AssetData)
	{
		return HasExporterAssetType(AssetData, TEXT("DataAsset"));
	}

	bool IsPatchablePrimaryDataAsset(const FAssetData& AssetData)
	{
		return HasExporterAssetType(AssetData, TEXT("PrimaryDataAsset"));
	}

	bool IsPatchableBlackboardData(const FAssetData& AssetData)
	{
		return HasExporterAssetType(AssetData, TEXT("BlackboardData"));
	}

	bool IsPatchableMaterialFunction(const FAssetData& AssetData)
	{
		return HasExporterAssetType(AssetData, TEXT("MaterialFunction"));
	}

	FString GetBlueprintPatchAssetLabel(const FString& AssetClass)
	{
		if (AssetClass == AnimBlueprintAssetClass)
		{
			return TEXT("AnimBlueprint");
		}

		return TEXT("Blueprint");
	}
}

bool FUnrealAssistantAssetPatchDispatcher::CanPatchAsset(const FAssetData& AssetData)
{
	const FString AssetClass = AssetData.AssetClassPath.ToString();
	return IsBlueprintPatchAssetClass(AssetClass) || AssetClass == WidgetBlueprintAssetClass || AssetClass == AnimMontageAssetClass || AssetClass == AnimSequenceAssetClass || AssetClass == BlendSpaceAssetClass || AssetClass == CurveFloatAssetClass || AssetClass == CurveLinearColorAssetClass || AssetClass == ControlRigBlueprintAssetClass || AssetClass == LevelSequenceAssetClass || AssetClass == MaterialAssetClass || AssetClass == MaterialParameterCollectionAssetClass || AssetClass == MaterialInstanceAssetClass || AssetClass == NiagaraEmitterAssetClass || AssetClass == NiagaraSystemAssetClass || AssetClass == NiagaraParameterCollectionAssetClass || AssetClass == PhysicsAssetClass || AssetClass == SkeletonAssetClass || AssetClass == SkeletalMeshAssetClass || AssetClass == StaticMeshAssetClass || AssetClass == Texture2DAssetClass || AssetClass == TextureRenderTarget2DAssetClass || AssetClass == WorldAssetClass || AssetClass == InputActionAssetClass || AssetClass == InputMappingContextAssetClass || AssetClass == BehaviorTreeAssetClass || AssetClass == StateTreeAssetClass || IsPatchableMaterialFunction(AssetData) || IsPatchableBlackboardData(AssetData) || IsPatchablePrimaryDataAsset(AssetData) || IsPatchableDataAsset(AssetData);
}

FString FUnrealAssistantAssetPatchDispatcher::GetAssetType(const FAssetData& AssetData)
{
	return FUnrealAssistantAssetExporter::DescribeSupport(AssetData).AssetType;
}

bool FUnrealAssistantAssetPatchDispatcher::ExecutePatch(
	const FAssetData& AssetData,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult,
	FUnrealAssistantCommandError& OutError)
{
	const FString AssetClass = AssetData.AssetClassPath.ToString();

	if (IsBlueprintPatchAssetClass(AssetClass))
	{
		UBlueprint* Blueprint = Cast<UBlueprint>(AssetData.GetAsset());
		if (Blueprint == nullptr)
		{
			const FString AssetLabel = GetBlueprintPatchAssetLabel(AssetClass);
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("%s asset '%s' could not be loaded."), *AssetLabel, *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				FString::Printf(TEXT("Open the %s once in the editor or ensure it compiles cleanly, then retry."), *AssetLabel)
			};
			return false;
		}

		return FUnrealAssistantBlueprintWriter::ExecutePatch(
			AssetData,
			Blueprint,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == WidgetBlueprintAssetClass)
	{
		UWidgetBlueprint* WidgetBlueprint = Cast<UWidgetBlueprint>(AssetData.GetAsset());
		if (WidgetBlueprint == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("WidgetBlueprint asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the WidgetBlueprint once in the editor or ensure it compiles cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantWidgetBlueprintWriter::ExecutePatch(
			AssetData,
			WidgetBlueprint,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == AnimMontageAssetClass)
	{
		UAnimMontage* AnimMontage = Cast<UAnimMontage>(AssetData.GetAsset());
		if (AnimMontage == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("AnimMontage asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the AnimMontage once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantAnimMontageWriter::ExecutePatch(
			AssetData,
			AnimMontage,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == AnimSequenceAssetClass)
	{
		UAnimSequence* AnimSequence = Cast<UAnimSequence>(AssetData.GetAsset());
		if (AnimSequence == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("AnimSequence asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the AnimSequence once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantAnimSequenceWriter::ExecutePatch(
			AssetData,
			AnimSequence,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == BlendSpaceAssetClass)
	{
		UBlendSpace* BlendSpace = Cast<UBlendSpace>(AssetData.GetAsset());
		if (BlendSpace == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("BlendSpace asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the BlendSpace once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantBlendSpaceWriter::ExecutePatch(
			AssetData,
			BlendSpace,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == CurveFloatAssetClass)
	{
		UCurveFloat* CurveFloat = Cast<UCurveFloat>(AssetData.GetAsset());
		if (CurveFloat == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("CurveFloat asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the CurveFloat once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantCurveFloatWriter::ExecutePatch(
			AssetData,
			CurveFloat,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == CurveLinearColorAssetClass)
	{
		UCurveLinearColor* CurveLinearColor = Cast<UCurveLinearColor>(AssetData.GetAsset());
		if (CurveLinearColor == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("CurveLinearColor asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the CurveLinearColor once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantCurveLinearColorWriter::ExecutePatch(
			AssetData,
			CurveLinearColor,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == ControlRigBlueprintAssetClass)
	{
		UControlRigBlueprint* ControlRigBlueprint = Cast<UControlRigBlueprint>(AssetData.GetAsset());
		if (ControlRigBlueprint == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("ControlRigBlueprint asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the ControlRigBlueprint once in the editor or ensure it compiles cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantControlRigBlueprintWriter::ExecutePatch(
			AssetData,
			ControlRigBlueprint,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == LevelSequenceAssetClass)
	{
		ULevelSequence* LevelSequence = Cast<ULevelSequence>(AssetData.GetAsset());
		if (LevelSequence == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("LevelSequence asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the LevelSequence once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantLevelSequenceWriter::ExecutePatch(
			AssetData,
			LevelSequence,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == MaterialAssetClass)
	{
		UMaterial* Material = Cast<UMaterial>(AssetData.GetAsset());
		if (Material == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("Material asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the Material once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantMaterialWriter::ExecutePatch(
			AssetData,
			Material,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (IsPatchableMaterialFunction(AssetData))
	{
		UMaterialFunction* MaterialFunction = Cast<UMaterialFunction>(AssetData.GetAsset());
		if (MaterialFunction == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("MaterialFunction asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the MaterialFunction once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantMaterialFunctionWriter::ExecutePatch(
			AssetData,
			MaterialFunction,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == NiagaraSystemAssetClass)
	{
		UNiagaraSystem* NiagaraSystem = Cast<UNiagaraSystem>(AssetData.GetAsset());
		if (NiagaraSystem == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("NiagaraSystem asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the NiagaraSystem once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantNiagaraSystemWriter::ExecutePatch(
			AssetData,
			NiagaraSystem,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == NiagaraEmitterAssetClass)
	{
		UNiagaraEmitter* NiagaraEmitter = Cast<UNiagaraEmitter>(AssetData.GetAsset());
		if (NiagaraEmitter == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("NiagaraEmitter asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the NiagaraEmitter once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantNiagaraEmitterWriter::ExecutePatch(
			AssetData,
			NiagaraEmitter,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == MaterialParameterCollectionAssetClass)
	{
		UMaterialParameterCollection* Collection = Cast<UMaterialParameterCollection>(AssetData.GetAsset());
		if (Collection == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("MaterialParameterCollection asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the MaterialParameterCollection once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantMaterialParameterCollectionWriter::ExecutePatch(
			AssetData,
			Collection,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == MaterialInstanceAssetClass)
	{
		UMaterialInstanceConstant* MaterialInstance = Cast<UMaterialInstanceConstant>(AssetData.GetAsset());
		if (MaterialInstance == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("MaterialInstance asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the MaterialInstance once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantMaterialInstanceWriter::ExecutePatch(
			AssetData,
			MaterialInstance,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == NiagaraParameterCollectionAssetClass)
	{
		UNiagaraParameterCollection* ParameterCollection = Cast<UNiagaraParameterCollection>(AssetData.GetAsset());
		if (ParameterCollection == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("NiagaraParameterCollection asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the NiagaraParameterCollection once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantNiagaraParameterCollectionWriter::ExecutePatch(
			AssetData,
			ParameterCollection,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == StaticMeshAssetClass)
	{
		UStaticMesh* StaticMesh = Cast<UStaticMesh>(AssetData.GetAsset());
		if (StaticMesh == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("StaticMesh asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the StaticMesh once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantStaticMeshWriter::ExecutePatch(
			AssetData,
			StaticMesh,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == SkeletalMeshAssetClass)
	{
		USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(AssetData.GetAsset());
		if (SkeletalMesh == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("SkeletalMesh asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the SkeletalMesh once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantSkeletalMeshWriter::ExecutePatch(
			AssetData,
			SkeletalMesh,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == SkeletonAssetClass)
	{
		USkeleton* Skeleton = Cast<USkeleton>(AssetData.GetAsset());
		if (Skeleton == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("Skeleton asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the Skeleton once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantSkeletonWriter::ExecutePatch(
			AssetData,
			Skeleton,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == PhysicsAssetClass)
	{
		UPhysicsAsset* PhysicsAsset = Cast<UPhysicsAsset>(AssetData.GetAsset());
		if (PhysicsAsset == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("PhysicsAsset asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the PhysicsAsset once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantPhysicsAssetWriter::ExecutePatch(
			AssetData,
			PhysicsAsset,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == Texture2DAssetClass)
	{
		UTexture2D* Texture = Cast<UTexture2D>(AssetData.GetAsset());
		if (Texture == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("Texture2D asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the Texture2D once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantTexture2DWriter::ExecutePatch(
			AssetData,
			Texture,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == TextureRenderTarget2DAssetClass)
	{
		UTextureRenderTarget2D* RenderTarget = Cast<UTextureRenderTarget2D>(AssetData.GetAsset());
		if (RenderTarget == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("TextureRenderTarget2D asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the TextureRenderTarget2D once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantTextureRenderTarget2DWriter::ExecutePatch(
			AssetData,
			RenderTarget,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == WorldAssetClass)
	{
		UWorld* World = Cast<UWorld>(AssetData.GetAsset());
		if (World == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("World asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the World once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantWorldWriter::ExecutePatch(
			AssetData,
			World,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == InputActionAssetClass)
	{
		UInputAction* InputAction = Cast<UInputAction>(AssetData.GetAsset());
		if (InputAction == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("InputAction asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the InputAction once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantInputActionWriter::ExecutePatch(
			AssetData,
			InputAction,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == InputMappingContextAssetClass)
	{
		UInputMappingContext* InputMappingContext = Cast<UInputMappingContext>(AssetData.GetAsset());
		if (InputMappingContext == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("InputMappingContext asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the InputMappingContext once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantInputMappingContextWriter::ExecutePatch(
			AssetData,
			InputMappingContext,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == BehaviorTreeAssetClass)
	{
		UBehaviorTree* BehaviorTree = Cast<UBehaviorTree>(AssetData.GetAsset());
		if (BehaviorTree == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("BehaviorTree asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the BehaviorTree once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantBehaviorTreeWriter::ExecutePatch(
			AssetData,
			BehaviorTree,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (AssetClass == StateTreeAssetClass)
	{
		UStateTree* StateTree = Cast<UStateTree>(AssetData.GetAsset());
		if (StateTree == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("StateTree asset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the StateTree once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantStateTreeWriter::ExecutePatch(
			AssetData,
			StateTree,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (IsPatchableBlackboardData(AssetData))
	{
		UBlackboardData* BlackboardData = Cast<UBlackboardData>(AssetData.GetAsset());
		if (BlackboardData == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("BlackboardData '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the BlackboardData once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantBlackboardDataWriter::ExecutePatch(
			AssetData,
			BlackboardData,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (IsPatchablePrimaryDataAsset(AssetData))
	{
		UPrimaryDataAsset* PrimaryDataAsset = Cast<UPrimaryDataAsset>(AssetData.GetAsset());
		if (PrimaryDataAsset == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("PrimaryDataAsset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the PrimaryDataAsset once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantDataAssetWriter::ExecutePatch(
			AssetData,
			PrimaryDataAsset,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	if (IsPatchableDataAsset(AssetData))
	{
		UDataAsset* DataAsset = Cast<UDataAsset>(AssetData.GetAsset());
		if (DataAsset == nullptr)
		{
			OutError = {
				TEXT("ASSET_LOAD_FAILED"),
				FString::Printf(TEXT("DataAsset '%s' could not be loaded."), *AssetData.PackageName.ToString()),
				AssetData.PackageName.ToString(),
				TEXT("asset_path"),
				TEXT("Open the DataAsset once in the editor or ensure it loads cleanly, then retry.")
			};
			return false;
		}

		return FUnrealAssistantDataAssetWriter::ExecutePatch(
			AssetData,
			DataAsset,
			PatchOperations,
			bDryRun,
			RequestId,
			bAutoCompile,
			bAutoSave,
			OutResult);
	}

	OutError = {
		TEXT("UNSUPPORTED_ASSET_TYPE"),
		FString::Printf(TEXT("Asset '%s' is not supported by the current patch dispatcher."), *AssetData.PackageName.ToString()),
		AssetData.PackageName.ToString(),
		TEXT("asset_path"),
		TEXT("Patch support is currently enabled for Blueprint, AnimBlueprint, WidgetBlueprint, AnimMontage, AnimSequence, BlendSpace, CurveFloat, CurveLinearColor, ControlRigBlueprint, LevelSequence, MaterialParameterCollection, MaterialInstance, NiagaraEmitter, NiagaraSystem, NiagaraParameterCollection, PhysicsAsset, Skeleton, SkeletalMesh, StaticMesh, Texture2D, TextureRenderTarget2D, World, InputAction, InputMappingContext, BehaviorTree, StateTree, BlackboardData, DataAsset, and PrimaryDataAsset assets.")
	};
	return false;
}
