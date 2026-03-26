#include "HAL/IConsoleManager.h"

#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimTypes.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTAuxiliaryNode.h"
#include "BehaviorTree/Composites/BTComposite_Sequence.h"
#include "BehaviorTree/Decorators/BTDecorator_Cooldown.h"
#include "BehaviorTree/Tasks/BTTask_Wait.h"
#include "ControlRigBlueprint.h"
#include "Curves/CurveFloat.h"
#include "Curves/CurveLinearColor.h"
#include "EditorLevelUtils.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "LevelSequence.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialInterface.h"
#include "MovieScene.h"
#include "NiagaraEmitter.h"
#include "NiagaraTypes.h"
#include "NiagaraSystem.h"
#include "NiagaraUserRedirectionParameterStore.h"
#include "NiagaraParameterCollection.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/BoxElem.h"
#include "PhysicsEngine/ConvexElem.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/SphereElem.h"
#include "PhysicsEngine/SphylElem.h"
#include "Protocol/UnrealAssistantProtocolModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rigs/RigHierarchyController.h"
#include "UnrealAssistantLog.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Components/OverlaySlot.h"
#include "Components/SizeBox.h"

namespace
{
	constexpr const TCHAR* BehaviorTreePackagePath = TEXT("/Game/UnrealAssistantSmoke/BT_UnrealAssistantSmokeNode");
	constexpr const TCHAR* BehaviorTreeObjectPath = TEXT("/Game/UnrealAssistantSmoke/BT_UnrealAssistantSmokeNode.BT_UnrealAssistantSmokeNode");
	constexpr const TCHAR* BlackboardObjectPath = TEXT("/Game/UnrealAssistantSmoke/BB_UnrealAssistantSmoke.BB_UnrealAssistantSmoke");
	constexpr const TCHAR* CurveFloatPackagePath = TEXT("/Game/UnrealAssistantSmoke/CF_UnrealAssistantSmoke");
	constexpr const TCHAR* CurveFloatObjectPath = TEXT("/Game/UnrealAssistantSmoke/CF_UnrealAssistantSmoke.CF_UnrealAssistantSmoke");
	constexpr const TCHAR* CurveLinearColorPackagePath = TEXT("/Game/UnrealAssistantSmoke/CLC_UnrealAssistantSmoke");
	constexpr const TCHAR* CurveLinearColorObjectPath = TEXT("/Game/UnrealAssistantSmoke/CLC_UnrealAssistantSmoke.CLC_UnrealAssistantSmoke");
	constexpr const TCHAR* ControlRigPackagePath = TEXT("/Game/UnrealAssistantSmoke/CR_UnrealAssistantSmoke");
	constexpr const TCHAR* ControlRigObjectPath = TEXT("/Game/UnrealAssistantSmoke/CR_UnrealAssistantSmoke.CR_UnrealAssistantSmoke");
	constexpr const TCHAR* ControlRigSourceObjectPath = TEXT("/Game/Characters/Mannequins/Rigs/CR_Mannequin_FootIK.CR_Mannequin_FootIK");
	constexpr const TCHAR* ControlRigPreviewMeshObjectPath = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");
	constexpr const TCHAR* LevelSequencePackagePath = TEXT("/Game/UnrealAssistantSmoke/LS_UnrealAssistantSmoke");
	constexpr const TCHAR* LevelSequenceObjectPath = TEXT("/Game/UnrealAssistantSmoke/LS_UnrealAssistantSmoke.LS_UnrealAssistantSmoke");
	constexpr const TCHAR* AnimSequencePackagePath = TEXT("/Game/UnrealAssistantSmoke/AS_UnrealAssistantSmoke");
	constexpr const TCHAR* AnimSequenceObjectPath = TEXT("/Game/UnrealAssistantSmoke/AS_UnrealAssistantSmoke.AS_UnrealAssistantSmoke");
	constexpr const TCHAR* AnimSequencePrimarySourceObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Death/MM_Death_Back_01.MM_Death_Back_01");
	constexpr const TCHAR* AnimSequenceFallbackSourceObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle");
	constexpr const TCHAR* AnimMontagePackagePath = TEXT("/Game/UnrealAssistantSmoke/AM_UnrealAssistantSmoke");
	constexpr const TCHAR* AnimMontageObjectPath = TEXT("/Game/UnrealAssistantSmoke/AM_UnrealAssistantSmoke.AM_UnrealAssistantSmoke");
	constexpr const TCHAR* AnimMontagePrimarySourceObjectPath = TEXT("/Game/Variant_Platforming/Anims/AM_Dash.AM_Dash");
	constexpr const TCHAR* AnimMontageFallbackSourceObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Pistol/MM_Pistol_Fire_Montage.MM_Pistol_Fire_Montage");
	constexpr const TCHAR* BlendSpacePackagePath = TEXT("/Game/UnrealAssistantSmoke/BS_UnrealAssistantSmoke");
	constexpr const TCHAR* BlendSpaceObjectPath = TEXT("/Game/UnrealAssistantSmoke/BS_UnrealAssistantSmoke.BS_UnrealAssistantSmoke");
	constexpr const TCHAR* BlendSpaceSourceObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/BS_Idle_Walk_Run.BS_Idle_Walk_Run");
	constexpr const TCHAR* BlendSpaceIdleSampleObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle");
	constexpr const TCHAR* BlendSpaceForwardSampleObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Walk/MF_Unarmed_Walk_Fwd.MF_Unarmed_Walk_Fwd");
	constexpr const TCHAR* BlendSpaceBackwardSampleObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Walk/MF_Unarmed_Walk_Bwd.MF_Unarmed_Walk_Bwd");
	constexpr const TCHAR* MaterialPackagePath = TEXT("/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke");
	constexpr const TCHAR* MaterialObjectPath = TEXT("/Game/UnrealAssistantSmoke/M_UnrealAssistantSmoke.M_UnrealAssistantSmoke");
	constexpr const TCHAR* MaterialPrimarySourceObjectPath = TEXT("/Game/LevelPrototyping/Materials/M_PrototypeGrid.M_PrototypeGrid");
	constexpr const TCHAR* MaterialFallbackSourceObjectPath = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");
	const FGuid MaterialSmokeBaselineCommentGuid(0x59f6c4c8, 0x6c7d4d5c, 0x8de70fbe, 0x9a6c2f41);
	constexpr const TCHAR* MaterialFunctionPackagePath = TEXT("/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke");
	constexpr const TCHAR* MaterialFunctionObjectPath = TEXT("/Game/UnrealAssistantSmoke/MF_UnrealAssistantSmoke.MF_UnrealAssistantSmoke");
	constexpr const TCHAR* MaterialFunctionPrimarySourceObjectPath = TEXT("/Engine/Functions/Engine_MaterialFunctions02/Utility/MakeFloat2.MakeFloat2");
	constexpr const TCHAR* MaterialFunctionFallbackSourceObjectPath = TEXT("/Engine/Functions/Engine_MaterialFunctions01/Vectors/MF_RotateVector_90.MF_RotateVector_90");
	const FGuid MaterialFunctionSmokeBaselineCommentGuid(0x1f0a4b90, 0x4b444cf9, 0xa6c2f09b, 0x7d1e5ab3);
	constexpr const TCHAR* MaterialParameterCollectionPackagePath = TEXT("/Game/UnrealAssistantSmoke/MPC_UnrealAssistantSmoke");
	constexpr const TCHAR* MaterialParameterCollectionObjectPath = TEXT("/Game/UnrealAssistantSmoke/MPC_UnrealAssistantSmoke.MPC_UnrealAssistantSmoke");
	constexpr const TCHAR* NiagaraEmitterPackagePath = TEXT("/Game/UnrealAssistantSmoke/NE_UnrealAssistantSmoke");
	constexpr const TCHAR* NiagaraEmitterObjectPath = TEXT("/Game/UnrealAssistantSmoke/NE_UnrealAssistantSmoke.NE_UnrealAssistantSmoke");
	constexpr const TCHAR* NiagaraEmitterSourceObjectPath = TEXT("/Niagara/DefaultAssets/Templates/Emitters/SimpleSpriteBurst.SimpleSpriteBurst");
	constexpr const TCHAR* NiagaraSystemPackagePath = TEXT("/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke");
	constexpr const TCHAR* NiagaraSystemObjectPath = TEXT("/Game/UnrealAssistantSmoke/NS_UnrealAssistantSmoke.NS_UnrealAssistantSmoke");
	constexpr const TCHAR* NiagaraSystemSourceObjectPath = TEXT("/Niagara/DefaultAssets/DefaultSystem.DefaultSystem");
	constexpr const TCHAR* NiagaraParameterCollectionPackagePath = TEXT("/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke");
	constexpr const TCHAR* NiagaraParameterCollectionObjectPath = TEXT("/Game/UnrealAssistantSmoke/NPC_UnrealAssistantSmoke.NPC_UnrealAssistantSmoke");
	constexpr const TCHAR* StaticMeshPackagePath = TEXT("/Game/UnrealAssistantSmoke/SM_UnrealAssistantSmoke");
	constexpr const TCHAR* StaticMeshObjectPath = TEXT("/Game/UnrealAssistantSmoke/SM_UnrealAssistantSmoke.SM_UnrealAssistantSmoke");
	constexpr const TCHAR* StaticMeshSourceObjectPath = TEXT("/Engine/BasicShapes/Cube.Cube");
	constexpr const TCHAR* StaticMeshBaseMaterialObjectPath = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");
	constexpr const TCHAR* StaticMeshAltMaterialObjectPath = TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial");
	constexpr const TCHAR* SkeletalMeshPackagePath = TEXT("/Game/UnrealAssistantSmoke/SKM_UnrealAssistantSmoke");
	constexpr const TCHAR* SkeletalMeshObjectPath = TEXT("/Game/UnrealAssistantSmoke/SKM_UnrealAssistantSmoke.SKM_UnrealAssistantSmoke");
	constexpr const TCHAR* SkeletalMeshSourceObjectPath = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");
	constexpr const TCHAR* SkeletalMeshBaseMaterialObjectPath = TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial");
	constexpr const TCHAR* SkeletalMeshAltMaterialObjectPath = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");
	constexpr const TCHAR* SkeletalMeshPhysicsAssetObjectPath = TEXT("/Game/Characters/Mannequins/Rigs/PA_Mannequin.PA_Mannequin");
	constexpr const TCHAR* PhysicsAssetPackagePath = TEXT("/Game/UnrealAssistantSmoke/PA_UnrealAssistantSmoke");
	constexpr const TCHAR* PhysicsAssetObjectPath = TEXT("/Game/UnrealAssistantSmoke/PA_UnrealAssistantSmoke.PA_UnrealAssistantSmoke");
	constexpr const TCHAR* PhysicsAssetSourceObjectPath = TEXT("/Game/Characters/Mannequins/Rigs/PA_Mannequin.PA_Mannequin");
	constexpr const TCHAR* WorldSmokePackagePath = TEXT("/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke");
	constexpr const TCHAR* WorldSmokeObjectPath = TEXT("/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke.W_UnrealAssistantSmoke");
	constexpr const TCHAR* WorldSmokeSubLevelAPackagePath = TEXT("/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke_SubA");
	constexpr const TCHAR* WorldSmokeSubLevelAObjectPath = TEXT("/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke_SubA.W_UnrealAssistantSmoke_SubA");
	constexpr const TCHAR* WorldSmokeSubLevelBPackagePath = TEXT("/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke_SubB");
	constexpr const TCHAR* WorldSmokeSubLevelBObjectPath = TEXT("/Game/UnrealAssistantSmoke/W_UnrealAssistantSmoke_SubB.W_UnrealAssistantSmoke_SubB");
	constexpr const TCHAR* SkeletonPackagePath = TEXT("/Game/UnrealAssistantSmoke/SKEL_UnrealAssistantSmoke");
	constexpr const TCHAR* SkeletonObjectPath = TEXT("/Game/UnrealAssistantSmoke/SKEL_UnrealAssistantSmoke.SKEL_UnrealAssistantSmoke");
	constexpr const TCHAR* SkeletonSourceObjectPath = TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin");
	constexpr const TCHAR* SkeletonCompatiblePrimaryObjectPath = TEXT("/Engine/EditorMeshes/SkeletalMesh/DefaultSkeletalMesh_Skeleton.DefaultSkeletalMesh_Skeleton");
	constexpr const TCHAR* SkeletonCompatibleSecondaryObjectPath = TEXT("/Engine/EngineMeshes/SkeletalCube_Skeleton.SkeletalCube_Skeleton");
	constexpr const TCHAR* WidgetBlueprintPackagePath = TEXT("/Game/UnrealAssistantSmoke/WBP_UnrealAssistantSmoke");
	constexpr const TCHAR* WidgetBlueprintObjectPath = TEXT("/Game/UnrealAssistantSmoke/WBP_UnrealAssistantSmoke.WBP_UnrealAssistantSmoke");
	constexpr const TCHAR* WidgetBlueprintSourceObjectPath = TEXT("/Game/Input/Touch/UI_Thumbstick.UI_Thumbstick");

	UBehaviorTree* LoadOrCreateBehaviorTreeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UBehaviorTree* ExistingAsset = LoadObject<UBehaviorTree>(nullptr, BehaviorTreeObjectPath))
		{
			return ExistingAsset;
		}

		UPackage* Package = CreatePackage(BehaviorTreePackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for BehaviorTree smoke asset."), BehaviorTreePackagePath);
			return nullptr;
		}

		UBehaviorTree* NewAsset = NewObject<UBehaviorTree>(
			Package,
			UBehaviorTree::StaticClass(),
			FName(TEXT("BT_UnrealAssistantSmokeNode")),
			RF_Public | RF_Standalone | RF_Transactional);
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate BehaviorTree smoke asset in package '%s'."), BehaviorTreePackagePath);
			return nullptr;
		}

		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	template <typename TObjectType>
	TObjectType* FindOrCreateNode(UBehaviorTree* BehaviorTreeAsset, const TCHAR* ObjectName)
	{
		if (BehaviorTreeAsset == nullptr)
		{
			return nullptr;
		}

		if (TObjectType* ExistingNode = FindObject<TObjectType>(BehaviorTreeAsset, ObjectName))
		{
			return ExistingNode;
		}

		return NewObject<TObjectType>(BehaviorTreeAsset, FName(ObjectName), RF_Transactional);
	}

	void ConfigureBehaviorTreeSmokeAsset()
	{
		UBlackboardData* BlackboardAsset = LoadObject<UBlackboardData>(nullptr, BlackboardObjectPath);
		if (BlackboardAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("BehaviorTree smoke asset requires blackboard '%s'."), BlackboardObjectPath);
			return;
		}

		bool bCreatedAsset = false;
		UBehaviorTree* BehaviorTreeAsset = LoadOrCreateBehaviorTreeAsset(bCreatedAsset);
		if (BehaviorTreeAsset == nullptr)
		{
			return;
		}

		UBTComposite_Sequence* RootSequence = FindOrCreateNode<UBTComposite_Sequence>(BehaviorTreeAsset, TEXT("UA_RootSequence"));
		UBTTask_Wait* WaitTask = FindOrCreateNode<UBTTask_Wait>(BehaviorTreeAsset, TEXT("UA_WaitTask"));
		UBTDecorator_Cooldown* RootCooldown = FindOrCreateNode<UBTDecorator_Cooldown>(BehaviorTreeAsset, TEXT("UA_RootCooldown"));
		if (RootSequence == nullptr || WaitTask == nullptr || RootCooldown == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate one or more BehaviorTree smoke nodes."));
			return;
		}

		BehaviorTreeAsset->Modify();
		BehaviorTreeAsset->PreEditChange(nullptr);

		BehaviorTreeAsset->BlackboardAsset = BlackboardAsset;

		RootSequence->Modify();
		RootSequence->InitializeFromAsset(*BehaviorTreeAsset);
		RootSequence->InitializeNode(nullptr, 0, 0, 0);
		RootSequence->Children.Reset();
		RootSequence->Services.Reset();
		RootSequence->Children.AddDefaulted();

		WaitTask->Modify();
		WaitTask->InitializeFromAsset(*BehaviorTreeAsset);
		WaitTask->InitializeNode(RootSequence, 1, 0, 1);
		WaitTask->WaitTime = FValueOrBBKey_Float(0.25f);
		WaitTask->RandomDeviation = FValueOrBBKey_Float(0.0f);

		RootSequence->Children[0].ChildComposite = nullptr;
		RootSequence->Children[0].ChildTask = WaitTask;
		RootSequence->Children[0].Decorators.Reset();
		RootSequence->Children[0].DecoratorOps.Reset();
		RootSequence->InitializeComposite(1);

		RootCooldown->Modify();
		RootCooldown->InitializeFromAsset(*BehaviorTreeAsset);
		RootCooldown->InitializeNode(nullptr, MAX_uint16, 0, 0);
		RootCooldown->InitializeParentLink(0);
		RootCooldown->CoolDownTime = FValueOrBBKey_Float(2.0f);

		BehaviorTreeAsset->RootDecorators.Reset();
		BehaviorTreeAsset->RootDecorators.Add(RootCooldown);
		BehaviorTreeAsset->RootDecoratorOps.Reset();
		BehaviorTreeAsset->RootNode = RootSequence;

		BehaviorTreeAsset->PostEditChange();
		BehaviorTreeAsset->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(BehaviorTreeAsset, TEXT("BehaviorTree smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save BehaviorTree smoke asset '%s': %s"), BehaviorTreeObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("BehaviorTree smoke asset ready: %s (%s)"),
			BehaviorTreeObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UCurveFloat* LoadOrCreateCurveFloatAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UCurveFloat* ExistingAsset = LoadObject<UCurveFloat>(nullptr, CurveFloatObjectPath))
		{
			return ExistingAsset;
		}

		UPackage* Package = CreatePackage(CurveFloatPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for CurveFloat smoke asset."), CurveFloatPackagePath);
			return nullptr;
		}

		UCurveFloat* NewAsset = NewObject<UCurveFloat>(
			Package,
			UCurveFloat::StaticClass(),
			FName(TEXT("CF_UnrealAssistantSmoke")),
			RF_Public | RF_Standalone | RF_Transactional);
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate CurveFloat smoke asset in package '%s'."), CurveFloatPackagePath);
			return nullptr;
		}

		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureCurveFloatSmokeAsset()
	{
		bool bCreatedAsset = false;
		UCurveFloat* CurveAsset = LoadOrCreateCurveFloatAsset(bCreatedAsset);
		if (CurveAsset == nullptr)
		{
			return;
		}

		CurveAsset->Modify();
		CurveAsset->PreEditChange(nullptr);
		CurveAsset->bIsEventCurve = false;

		FRichCurve& Curve = CurveAsset->FloatCurve;
		Curve.SetDefaultValue(0.15f);
		Curve.PreInfinityExtrap = RCCE_Constant;
		Curve.PostInfinityExtrap = RCCE_Linear;

		TArray<FRichCurveKey> Keys;
		Keys.Reserve(3);
		{
			FRichCurveKey& Key = Keys.AddDefaulted_GetRef();
			Key.Time = 0.0f;
			Key.Value = 0.0f;
			Key.InterpMode = RCIM_Linear;
			Key.TangentMode = RCTM_Auto;
			Key.TangentWeightMode = RCTWM_WeightedNone;
		}
		{
			FRichCurveKey& Key = Keys.AddDefaulted_GetRef();
			Key.Time = 0.5f;
			Key.Value = 1.0f;
			Key.InterpMode = RCIM_Cubic;
			Key.TangentMode = RCTM_User;
			Key.TangentWeightMode = RCTWM_WeightedNone;
			Key.ArriveTangent = 0.5f;
			Key.LeaveTangent = -0.5f;
		}
		{
			FRichCurveKey& Key = Keys.AddDefaulted_GetRef();
			Key.Time = 1.0f;
			Key.Value = 0.25f;
			Key.InterpMode = RCIM_Constant;
			Key.TangentMode = RCTM_Auto;
			Key.TangentWeightMode = RCTWM_WeightedNone;
		}

		Curve.SetKeys(Keys);
		CurveAsset->PostEditChange();
		CurveAsset->OnCurveChanged(CurveAsset->GetCurves());
		CurveAsset->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(CurveAsset, TEXT("CurveFloat smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save CurveFloat smoke asset '%s': %s"), CurveFloatObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("CurveFloat smoke asset ready: %s (%s)"),
			CurveFloatObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UCurveLinearColor* LoadOrCreateCurveLinearColorAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UCurveLinearColor* ExistingAsset = LoadObject<UCurveLinearColor>(nullptr, CurveLinearColorObjectPath))
		{
			return ExistingAsset;
		}

		UPackage* Package = CreatePackage(CurveLinearColorPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for CurveLinearColor smoke asset."), CurveLinearColorPackagePath);
			return nullptr;
		}

		UCurveLinearColor* NewAsset = NewObject<UCurveLinearColor>(
			Package,
			UCurveLinearColor::StaticClass(),
			FName(TEXT("CLC_UnrealAssistantSmoke")),
			RF_Public | RF_Standalone | RF_Transactional);
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate CurveLinearColor smoke asset in package '%s'."), CurveLinearColorPackagePath);
			return nullptr;
		}

		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureCurveLinearColorSmokeAsset()
	{
		bool bCreatedAsset = false;
		UCurveLinearColor* CurveAsset = LoadOrCreateCurveLinearColorAsset(bCreatedAsset);
		if (CurveAsset == nullptr)
		{
			return;
		}

		CurveAsset->Modify();
		CurveAsset->PreEditChange(nullptr);
		CurveAsset->AdjustHue = 24.0f;
		CurveAsset->AdjustSaturation = 0.85f;
		CurveAsset->AdjustBrightness = 0.70f;
		CurveAsset->AdjustBrightnessCurve = 0.90f;
		CurveAsset->AdjustVibrance = 0.30f;
		CurveAsset->AdjustMinAlpha = 0.15f;
		CurveAsset->AdjustMaxAlpha = 0.95f;

		auto ResetChannelCurve = [](FRichCurve& Curve)
		{
			Curve.ClearDefaultValue();
			Curve.PreInfinityExtrap = RCCE_Constant;
			Curve.PostInfinityExtrap = RCCE_Constant;
		};

		auto AddLinearKey = [](TArray<FRichCurveKey>& Keys, float Time, float Value)
		{
			FRichCurveKey& Key = Keys.AddDefaulted_GetRef();
			Key.Time = Time;
			Key.Value = Value;
			Key.InterpMode = RCIM_Linear;
			Key.TangentMode = RCTM_Auto;
			Key.TangentWeightMode = RCTWM_WeightedNone;
		};

		{
			FRichCurve& ChannelCurve = CurveAsset->FloatCurves[0];
			ResetChannelCurve(ChannelCurve);

			TArray<FRichCurveKey> Keys;
			Keys.Reserve(3);
			AddLinearKey(Keys, 0.0f, 0.10f);

			FRichCurveKey& MidKey = Keys.AddDefaulted_GetRef();
			MidKey.Time = 0.5f;
			MidKey.Value = 0.80f;
			MidKey.InterpMode = RCIM_Cubic;
			MidKey.TangentMode = RCTM_User;
			MidKey.TangentWeightMode = RCTWM_WeightedNone;
			MidKey.ArriveTangent = 0.30f;
			MidKey.LeaveTangent = -0.20f;

			FRichCurveKey& EndKey = Keys.AddDefaulted_GetRef();
			EndKey.Time = 1.0f;
			EndKey.Value = 0.40f;
			EndKey.InterpMode = RCIM_Constant;
			EndKey.TangentMode = RCTM_Auto;
			EndKey.TangentWeightMode = RCTWM_WeightedNone;

			ChannelCurve.SetKeys(Keys);
		}

		{
			FRichCurve& ChannelCurve = CurveAsset->FloatCurves[1];
			ResetChannelCurve(ChannelCurve);

			TArray<FRichCurveKey> Keys;
			Keys.Reserve(2);
			AddLinearKey(Keys, 0.0f, 0.05f);
			AddLinearKey(Keys, 1.0f, 0.60f);
			ChannelCurve.SetKeys(Keys);
		}

		{
			FRichCurve& ChannelCurve = CurveAsset->FloatCurves[2];
			ResetChannelCurve(ChannelCurve);

			TArray<FRichCurveKey> Keys;
			Keys.Reserve(2);
			AddLinearKey(Keys, 0.0f, 0.20f);
			AddLinearKey(Keys, 1.0f, 1.00f);
			ChannelCurve.SetKeys(Keys);
		}

		{
			FRichCurve& ChannelCurve = CurveAsset->FloatCurves[3];
			ResetChannelCurve(ChannelCurve);

			TArray<FRichCurveKey> Keys;
			Keys.Reserve(2);
			AddLinearKey(Keys, 0.0f, 1.00f);
			AddLinearKey(Keys, 1.0f, 0.90f);
			ChannelCurve.SetKeys(Keys);
		}

		CurveAsset->PostEditChange();
		CurveAsset->OnCurveChanged(CurveAsset->GetCurves());
		CurveAsset->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(CurveAsset, TEXT("CurveLinearColor smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save CurveLinearColor smoke asset '%s': %s"), CurveLinearColorObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("CurveLinearColor smoke asset ready: %s (%s)"),
			CurveLinearColorObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	ULevelSequence* LoadOrCreateLevelSequenceSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (ULevelSequence* ExistingAsset = LoadObject<ULevelSequence>(nullptr, LevelSequenceObjectPath))
		{
			return ExistingAsset;
		}

		UPackage* Package = CreatePackage(LevelSequencePackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for LevelSequence smoke asset."), LevelSequencePackagePath);
			return nullptr;
		}

		ULevelSequence* NewAsset = NewObject<ULevelSequence>(
			Package,
			ULevelSequence::StaticClass(),
			FName(TEXT("LS_UnrealAssistantSmoke")),
			RF_Public | RF_Standalone | RF_Transactional);
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate LevelSequence smoke asset in package '%s'."), LevelSequencePackagePath);
			return nullptr;
		}

		NewAsset->Initialize();
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureLevelSequenceSmokeAsset()
	{
		bool bCreatedAsset = false;
		ULevelSequence* LevelSequence = LoadOrCreateLevelSequenceSmokeAsset(bCreatedAsset);
		if (LevelSequence == nullptr)
		{
			return;
		}

		if (LevelSequence->GetMovieScene() == nullptr)
		{
			LevelSequence->Initialize();
		}

		UMovieScene* MovieScene = LevelSequence->GetMovieScene();
		if (MovieScene == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("LevelSequence smoke asset '%s' does not have a MovieScene."), LevelSequenceObjectPath);
			return;
		}

		LevelSequence->Modify();
		MovieScene->Modify();
		LevelSequence->PreEditChange(nullptr);
		MovieScene->PreEditChange(nullptr);

		MovieScene->SetTickResolutionDirectly(FFrameRate(24000, 1));
		MovieScene->SetDisplayRate(FFrameRate(24, 1));
		MovieScene->SetEvaluationType(EMovieSceneEvaluationType::WithSubFrames);
		MovieScene->SetClockSource(EUpdateClockSource::Tick);
		MovieScene->SetPlaybackRange(TRange<FFrameNumber>(FFrameNumber(100), FFrameNumber(400)));
		MovieScene->SetViewRange(3.0, 18.0);
		MovieScene->SetWorkingRange(2.0, 20.0);
		MovieScene->SetPlaybackRangeLocked(false);
		MovieScene->SetMarkedFramesLocked(false);
		MovieScene->DeleteMarkedFrames();
		while (MovieScene->GetRootFolders().Num() > 0)
		{
			MovieScene->RemoveRootFolder(0);
		}

		MovieScene->PostEditChange();
		MovieScene->MarkPackageDirty();
		LevelSequence->PostEditChange();
		LevelSequence->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(LevelSequence, TEXT("LevelSequence smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save LevelSequence smoke asset '%s': %s"), LevelSequenceObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("LevelSequence smoke asset ready: %s (%s)"),
			LevelSequenceObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UAnimSequence* LoadOrCreateAnimSequenceSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UAnimSequence* ExistingAsset = LoadObject<UAnimSequence>(nullptr, AnimSequenceObjectPath))
		{
			return ExistingAsset;
		}

		UAnimSequence* SourceSequence = LoadObject<UAnimSequence>(nullptr, AnimSequencePrimarySourceObjectPath);
		if (SourceSequence == nullptr)
		{
			SourceSequence = LoadObject<UAnimSequence>(nullptr, AnimSequenceFallbackSourceObjectPath);
		}

		if (SourceSequence == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load AnimSequence smoke source assets '%s' or '%s'."), AnimSequencePrimarySourceObjectPath, AnimSequenceFallbackSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(AnimSequencePackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for AnimSequence smoke asset."), AnimSequencePackagePath);
			return nullptr;
		}

		UAnimSequence* NewAsset = DuplicateObject<UAnimSequence>(SourceSequence, Package, FName(TEXT("AS_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate AnimSequence smoke asset from '%s'."), *SourceSequence->GetPathName());
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureAnimSequenceSmokeAsset()
	{
		bool bCreatedAsset = false;
		UAnimSequence* AnimSequence = LoadOrCreateAnimSequenceSmokeAsset(bCreatedAsset);
		if (AnimSequence == nullptr)
		{
			return;
		}

		AnimSequence->Modify();
		AnimSequence->PreEditChange(nullptr);
		AnimSequence->Notifies.Reset();

#if WITH_EDITORONLY_DATA
		AnimSequence->AnimNotifyTracks.Reset();
		AnimSequence->AnimNotifyTracks.Add(FAnimNotifyTrack(FName(TEXT("UA_SmokeTrack")), FLinearColor::White));
#endif

		auto AddNamedNotify = [AnimSequence](const TCHAR* NotifyName, float TimeSeconds)
		{
			FAnimNotifyEvent& NotifyEvent = AnimSequence->Notifies.AddDefaulted_GetRef();
			NotifyEvent.NotifyName = FName(NotifyName);
			NotifyEvent.Notify = nullptr;
			NotifyEvent.NotifyStateClass = nullptr;
			NotifyEvent.Link(AnimSequence, TimeSeconds);
			NotifyEvent.TriggerTimeOffset = GetTriggerTimeOffsetForType(AnimSequence->CalculateOffsetForNotify(TimeSeconds));
			NotifyEvent.TrackIndex = 0;
#if WITH_EDITORONLY_DATA
			NotifyEvent.Guid = FGuid::NewGuid();
#endif
		};

		AddNamedNotify(TEXT("UA_SmokeNotifyStart"), 0.10f);
		AddNamedNotify(TEXT("UA_SmokeNotifyEnd"), 0.30f);

#if WITH_EDITOR
		AnimSequence->ClampNotifiesAtEndOfSequence();
#endif
		AnimSequence->RefreshCacheData();
		AnimSequence->PostEditChange();
		AnimSequence->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(AnimSequence, TEXT("AnimSequence smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save AnimSequence smoke asset '%s': %s"), AnimSequenceObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("AnimSequence smoke asset ready: %s (%s)"),
			AnimSequenceObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UAnimMontage* LoadOrCreateAnimMontageSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UAnimMontage* ExistingAsset = LoadObject<UAnimMontage>(nullptr, AnimMontageObjectPath))
		{
			return ExistingAsset;
		}

		UAnimMontage* SourceMontage = LoadObject<UAnimMontage>(nullptr, AnimMontagePrimarySourceObjectPath);
		if (SourceMontage == nullptr)
		{
			SourceMontage = LoadObject<UAnimMontage>(nullptr, AnimMontageFallbackSourceObjectPath);
		}

		if (SourceMontage == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load AnimMontage smoke source assets '%s' or '%s'."), AnimMontagePrimarySourceObjectPath, AnimMontageFallbackSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(AnimMontagePackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for AnimMontage smoke asset."), AnimMontagePackagePath);
			return nullptr;
		}

		UAnimMontage* NewAsset = DuplicateObject<UAnimMontage>(SourceMontage, Package, FName(TEXT("AM_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate AnimMontage smoke asset from '%s'."), *SourceMontage->GetPathName());
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureAnimMontageSmokeAsset()
	{
		bool bCreatedAsset = false;
		UAnimMontage* AnimMontage = LoadOrCreateAnimMontageSmokeAsset(bCreatedAsset);
		if (AnimMontage == nullptr)
		{
			return;
		}

		AnimMontage->Modify();
		AnimMontage->PreEditChange(nullptr);
		AnimMontage->RateScale = 1.0f;
		AnimMontage->bEnableAutoBlendOut = true;
		AnimMontage->BlendIn.SetBlendTime(0.1f);
		AnimMontage->BlendOut.SetBlendTime(0.15f);
		AnimMontage->CompositeSections.Reset();

		FCompositeSection& StartSection = AnimMontage->CompositeSections.AddDefaulted_GetRef();
		StartSection.SectionName = FName(TEXT("UA_SmokeStart"));
		StartSection.Link(AnimMontage, 0.0f);
		StartSection.NextSectionName = FName(TEXT("UA_SmokeLoop"));

		FCompositeSection& LoopSection = AnimMontage->CompositeSections.AddDefaulted_GetRef();
		LoopSection.SectionName = FName(TEXT("UA_SmokeLoop"));
		LoopSection.Link(AnimMontage, 0.05f);
		LoopSection.NextSectionName = NAME_None;

#if WITH_EDITOR
		AnimMontage->UpdateLinkableElements();
#endif
		AnimMontage->RefreshCacheData();
		AnimMontage->PostEditChange();
		AnimMontage->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(AnimMontage, TEXT("AnimMontage smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save AnimMontage smoke asset '%s': %s"), AnimMontageObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("AnimMontage smoke asset ready: %s (%s)"),
			AnimMontageObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UBlendSpace* LoadOrCreateBlendSpaceSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UBlendSpace* ExistingAsset = LoadObject<UBlendSpace>(nullptr, BlendSpaceObjectPath))
		{
			return ExistingAsset;
		}

		UBlendSpace* SourceBlendSpace = LoadObject<UBlendSpace>(nullptr, BlendSpaceSourceObjectPath);
		if (SourceBlendSpace == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load BlendSpace smoke source asset '%s'."), BlendSpaceSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(BlendSpacePackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for BlendSpace smoke asset."), BlendSpacePackagePath);
			return nullptr;
		}

		UBlendSpace* NewAsset = DuplicateObject<UBlendSpace>(SourceBlendSpace, Package, FName(TEXT("BS_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate BlendSpace smoke asset from '%s'."), BlendSpaceSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureBlendSpaceSmokeAsset()
	{
		bool bCreatedAsset = false;
		UBlendSpace* BlendSpace = LoadOrCreateBlendSpaceSmokeAsset(bCreatedAsset);
		if (BlendSpace == nullptr)
		{
			return;
		}

		UAnimSequence* IdleSequence = LoadObject<UAnimSequence>(nullptr, BlendSpaceIdleSampleObjectPath);
		UAnimSequence* ForwardSequence = LoadObject<UAnimSequence>(nullptr, BlendSpaceForwardSampleObjectPath);
		UAnimSequence* BackwardSequence = LoadObject<UAnimSequence>(nullptr, BlendSpaceBackwardSampleObjectPath);
		if (IdleSequence == nullptr || ForwardSequence == nullptr || BackwardSequence == nullptr)
		{
			UE_LOG(
				LogUnrealAssistant,
				Error,
				TEXT("BlendSpace smoke asset requires sample sequences '%s', '%s', and '%s'."),
				BlendSpaceIdleSampleObjectPath,
				BlendSpaceForwardSampleObjectPath,
				BlendSpaceBackwardSampleObjectPath);
			return;
		}

		const FBlendParameter& AxisX = BlendSpace->GetBlendParameter(0);
		const FBlendParameter& AxisY = BlendSpace->GetBlendParameter(1);
		if (!(AxisX.Min < AxisX.Max) || !(AxisY.Min < AxisY.Max))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("BlendSpace smoke asset '%s' does not expose valid axis bounds."), BlendSpaceObjectPath);
			return;
		}

		const float MidX = (AxisX.Min + AxisX.Max) * 0.5f;

		BlendSpace->Modify();
		BlendSpace->PreEditChange(nullptr);

		FArrayProperty* SampleDataProperty = FindFProperty<FArrayProperty>(UBlendSpace::StaticClass(), TEXT("SampleData"));
		TArray<FBlendSample>* MutableSamples = SampleDataProperty != nullptr
			? SampleDataProperty->ContainerPtrToValuePtr<TArray<FBlendSample>>(BlendSpace)
			: nullptr;
		if (MutableSamples == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("BlendSpace smoke asset '%s' does not expose mutable SampleData reflection."), BlendSpaceObjectPath);
			return;
		}

		while (BlendSpace->GetBlendSamples().Num() > 0)
		{
			BlendSpace->DeleteSample(BlendSpace->GetBlendSamples().Num() - 1);
		}

		auto AddSmokeSample = [BlendSpace, MutableSamples](UAnimSequence* Sequence, const FVector& SampleValue, float RateScale) -> bool
		{
			const int32 NewSampleIndex = BlendSpace->AddSample(Sequence, SampleValue);
			if (NewSampleIndex == INDEX_NONE || !MutableSamples->IsValidIndex(NewSampleIndex))
			{
				return false;
			}

			(*MutableSamples)[NewSampleIndex].RateScale = RateScale;
			return true;
		};

		if (!AddSmokeSample(IdleSequence, FVector(AxisX.Min, AxisY.Min, 0.0f), 1.0f) ||
			!AddSmokeSample(ForwardSequence, FVector(AxisX.Max, AxisY.Min, 0.0f), 1.15f) ||
			!AddSmokeSample(BackwardSequence, FVector(MidX, AxisY.Max, 0.0f), 0.85f))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to configure BlendSpace smoke samples for '%s'."), BlendSpaceObjectPath);
			return;
		}

#if WITH_EDITOR
		BlendSpace->ValidateSampleData();
		BlendSpace->ResampleData();
#endif
		BlendSpace->PostEditChange();
		BlendSpace->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(BlendSpace, TEXT("BlendSpace smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save BlendSpace smoke asset '%s': %s"), BlendSpaceObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("BlendSpace smoke asset ready: %s (%s)"),
			BlendSpaceObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UMaterial* LoadOrCreateMaterialSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UMaterial* ExistingAsset = LoadObject<UMaterial>(nullptr, MaterialObjectPath))
		{
			return ExistingAsset;
		}

		UMaterial* SourceMaterial = LoadObject<UMaterial>(nullptr, MaterialPrimarySourceObjectPath);
		if (SourceMaterial == nullptr)
		{
			SourceMaterial = LoadObject<UMaterial>(nullptr, MaterialFallbackSourceObjectPath);
		}

		if (SourceMaterial == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load Material smoke source assets '%s' or '%s'."), MaterialPrimarySourceObjectPath, MaterialFallbackSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(MaterialPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for Material smoke asset."), MaterialPackagePath);
			return nullptr;
		}

		UMaterial* NewAsset = DuplicateObject<UMaterial>(SourceMaterial, Package, FName(TEXT("M_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate Material smoke asset from '%s'."), *SourceMaterial->GetPathName());
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureMaterialSmokeAsset()
	{
		bool bCreatedAsset = false;
		UMaterial* Material = LoadOrCreateMaterialSmokeAsset(bCreatedAsset);
		if (Material == nullptr)
		{
			return;
		}

		UMaterialEditorOnlyData* MaterialEditorData = Material->GetEditorOnlyData();
		if (MaterialEditorData == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Material smoke asset '%s' is missing editor-only data."), MaterialObjectPath);
			return;
		}

		Material->Modify();
		MaterialEditorData->Modify();
		Material->PreEditChange(nullptr);
		Material->BlendMode = BLEND_Opaque;
		Material->MaterialDomain = MD_Surface;
		Material->TwoSided = 0;
		Material->bUsedWithNanite = 0u;
		Material->bUsedWithStaticMesh = 0u;
		MaterialEditorData->Metallic.UseConstant = 1u;
		MaterialEditorData->Metallic.Constant = 0.15f;

		FMaterialExpressionCollection& ExpressionCollection = Material->GetExpressionCollection();
		UMaterialExpressionComment* BaselineComment = nullptr;
		for (const TObjectPtr<UMaterialExpressionComment>& ExistingComment : ExpressionCollection.EditorComments)
		{
			if (ExistingComment != nullptr)
			{
				BaselineComment = ExistingComment;
				break;
			}
		}

		if (BaselineComment == nullptr)
		{
			BaselineComment = NewObject<UMaterialExpressionComment>(Material, NAME_None, RF_Transactional);
		}

		if (BaselineComment == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate baseline Material comment for smoke asset '%s'."), MaterialObjectPath);
			return;
		}

		BaselineComment->Modify();
		BaselineComment->Material = Material;
		BaselineComment->Function = nullptr;
		BaselineComment->SubgraphExpression = nullptr;
		BaselineComment->MaterialExpressionGuid = MaterialSmokeBaselineCommentGuid;
		BaselineComment->Text = TEXT("UA Material Comment Baseline");
		BaselineComment->MaterialExpressionEditorX = -960;
		BaselineComment->MaterialExpressionEditorY = -640;
		BaselineComment->SizeX = 960;
		BaselineComment->SizeY = 384;
		BaselineComment->CommentColor = FLinearColor(0.85f, 0.2f, 0.1f, 1.0f);
		BaselineComment->FontSize = 18;
		BaselineComment->bCommentBubbleVisible_InDetailsPanel = false;
		BaselineComment->bColorCommentBubble = false;
		BaselineComment->bGroupMode = true;

		TArray<TObjectPtr<UMaterialExpressionComment>> ResetComments;
		ResetComments.Add(BaselineComment);
		ExpressionCollection.EditorComments = MoveTemp(ResetComments);

		Material->PostEditChange();
		Material->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(Material, TEXT("Material smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save Material smoke asset '%s': %s"), MaterialObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("Material smoke asset ready: %s (%s)"),
			MaterialObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UMaterialFunction* LoadOrCreateMaterialFunctionSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UMaterialFunction* ExistingAsset = LoadObject<UMaterialFunction>(nullptr, MaterialFunctionObjectPath))
		{
			return ExistingAsset;
		}

		UMaterialFunction* SourceFunction = LoadObject<UMaterialFunction>(nullptr, MaterialFunctionPrimarySourceObjectPath);
		if (SourceFunction == nullptr)
		{
			SourceFunction = LoadObject<UMaterialFunction>(nullptr, MaterialFunctionFallbackSourceObjectPath);
		}

		if (SourceFunction == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load MaterialFunction smoke source assets '%s' or '%s'."), MaterialFunctionPrimarySourceObjectPath, MaterialFunctionFallbackSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(MaterialFunctionPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for MaterialFunction smoke asset."), MaterialFunctionPackagePath);
			return nullptr;
		}

		UMaterialFunction* NewAsset = DuplicateObject<UMaterialFunction>(SourceFunction, Package, FName(TEXT("MF_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate MaterialFunction smoke asset from '%s'."), *SourceFunction->GetPathName());
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureMaterialFunctionSmokeAsset()
	{
		bool bCreatedAsset = false;
		UMaterialFunction* MaterialFunction = LoadOrCreateMaterialFunctionSmokeAsset(bCreatedAsset);
		if (MaterialFunction == nullptr)
		{
			return;
		}

		UMaterialFunctionEditorOnlyData* EditorOnlyData = MaterialFunction->GetEditorOnlyData();
		if (EditorOnlyData == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("MaterialFunction smoke asset '%s' is missing editor-only data."), MaterialFunctionObjectPath);
			return;
		}

		UMaterialExpressionFunctionInput* FirstInput = nullptr;
		UMaterialExpressionFunctionOutput* FirstOutput = nullptr;
		for (const TObjectPtr<UMaterialExpression>& Expression : MaterialFunction->GetExpressions())
		{
			if (Expression == nullptr)
			{
				continue;
			}

			if (FirstInput == nullptr)
			{
				FirstInput = Cast<UMaterialExpressionFunctionInput>(Expression.Get());
			}

			if (FirstOutput == nullptr)
			{
				FirstOutput = Cast<UMaterialExpressionFunctionOutput>(Expression.Get());
			}

			if (FirstInput != nullptr && FirstOutput != nullptr)
			{
				break;
			}
		}

		if (FirstInput == nullptr || FirstOutput == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("MaterialFunction smoke asset '%s' does not contain a valid input/output pair."), MaterialFunctionObjectPath);
			return;
		}

		MaterialFunction->Modify();
		EditorOnlyData->Modify();
		MaterialFunction->PreEditChange(nullptr);
		MaterialFunction->Description = TEXT("UnrealAssistant smoke baseline");
		MaterialFunction->UserExposedCaption = TEXT("UA Smoke Function");
		MaterialFunction->bExposeToLibrary = false;
		MaterialFunction->bEnableNewHLSLGenerator = false;
		MaterialFunction->PreviewBlendMode = BLEND_Opaque;
		MaterialFunction->PreviewMaterialDomain = MD_Surface;
		MaterialFunction->LibraryCategoriesText.Reset();
		MaterialFunction->LibraryCategoriesText.Add(FText::FromString(TEXT("UnrealAssistantSmoke")));

		FirstInput->Modify();
		FirstInput->SortPriority = 10;
		FirstInput->Description = TEXT("SmokeInput");
		FirstInput->bUsePreviewValueAsDefault = true;
		FirstInput->Desc = TEXT("SmokeGraphDesc");

		FirstOutput->Modify();
		FirstOutput->SortPriority = 20;
		FirstOutput->Description = TEXT("SmokeOutput");

		UMaterialExpressionComment* BaselineComment = nullptr;
		for (const TObjectPtr<UMaterialExpressionComment>& ExistingComment : EditorOnlyData->ExpressionCollection.EditorComments)
		{
			if (ExistingComment != nullptr)
			{
				BaselineComment = ExistingComment;
				break;
			}
		}

		if (BaselineComment == nullptr)
		{
			BaselineComment = NewObject<UMaterialExpressionComment>(MaterialFunction, NAME_None, RF_Transactional);
		}

		if (BaselineComment == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate baseline MaterialFunction comment for smoke asset '%s'."), MaterialFunctionObjectPath);
			return;
		}

		BaselineComment->Modify();
		BaselineComment->Material = nullptr;
		BaselineComment->Function = MaterialFunction;
		BaselineComment->SubgraphExpression = nullptr;
		BaselineComment->MaterialExpressionGuid = MaterialFunctionSmokeBaselineCommentGuid;
		BaselineComment->Text = TEXT("UA MaterialFunction Comment Baseline");
		BaselineComment->MaterialExpressionEditorX = -640;
		BaselineComment->MaterialExpressionEditorY = -480;
		BaselineComment->SizeX = 768;
		BaselineComment->SizeY = 256;
		BaselineComment->CommentColor = FLinearColor(0.15f, 0.45f, 0.85f, 1.0f);
		BaselineComment->FontSize = 18;
		BaselineComment->bCommentBubbleVisible_InDetailsPanel = false;
		BaselineComment->bColorCommentBubble = false;
		BaselineComment->bGroupMode = true;

		TArray<TObjectPtr<UMaterialExpressionComment>> ResetComments;
		ResetComments.Add(BaselineComment);
		EditorOnlyData->ExpressionCollection.EditorComments = MoveTemp(ResetComments);

		MaterialFunction->PostEditChange();
		MaterialFunction->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(MaterialFunction, TEXT("MaterialFunction smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save MaterialFunction smoke asset '%s': %s"), MaterialFunctionObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("MaterialFunction smoke asset ready: %s (%s)"),
			MaterialFunctionObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UNiagaraEmitter* LoadOrCreateNiagaraEmitterSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UNiagaraEmitter* ExistingAsset = LoadObject<UNiagaraEmitter>(nullptr, NiagaraEmitterObjectPath))
		{
			return ExistingAsset;
		}

		UNiagaraEmitter* SourceEmitter = LoadObject<UNiagaraEmitter>(nullptr, NiagaraEmitterSourceObjectPath);
		if (SourceEmitter == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load NiagaraEmitter smoke source asset '%s'."), NiagaraEmitterSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(NiagaraEmitterPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for NiagaraEmitter smoke asset."), NiagaraEmitterPackagePath);
			return nullptr;
		}

		UNiagaraEmitter* NewAsset = DuplicateObject<UNiagaraEmitter>(SourceEmitter, Package, FName(TEXT("NE_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate NiagaraEmitter smoke asset from '%s'."), NiagaraEmitterSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureNiagaraEmitterSmokeAsset()
	{
		bool bCreatedAsset = false;
		UNiagaraEmitter* NiagaraEmitter = LoadOrCreateNiagaraEmitterSmokeAsset(bCreatedAsset);
		if (NiagaraEmitter == nullptr)
		{
			return;
		}

		FVersionedNiagaraEmitterData* EmitterData = NiagaraEmitter->GetLatestEmitterData();
		if (EmitterData == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("NiagaraEmitter smoke asset '%s' is missing latest emitter data."), NiagaraEmitterObjectPath);
			return;
		}

		NiagaraEmitter->Modify();
		NiagaraEmitter->PreEditChange(nullptr);
		EmitterData->bLocalSpace = false;
		EmitterData->bDeterminism = false;
		EmitterData->RandomSeed = 7;
		EmitterData->CalculateBoundsMode = ENiagaraEmitterCalculateBoundMode::Dynamic;
		EmitterData->bRequiresPersistentIDs = 0u;
		EmitterData->AllocationMode = EParticleAllocationMode::AutomaticEstimate;
		EmitterData->PreAllocationCount = 0;
		EmitterData->EmitterDependencies.Reset();
		EmitterData->FixedBounds = FBox(FVector(-10.0f, -20.0f, -30.0f), FVector(40.0f, 50.0f, 60.0f));
		NiagaraEmitter->PostEditChange();
		NiagaraEmitter->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(NiagaraEmitter, TEXT("NiagaraEmitter smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save NiagaraEmitter smoke asset '%s': %s"), NiagaraEmitterObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("NiagaraEmitter smoke asset ready: %s (%s)"),
			NiagaraEmitterObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UNiagaraSystem* LoadOrCreateNiagaraSystemSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UNiagaraSystem* ExistingAsset = LoadObject<UNiagaraSystem>(nullptr, NiagaraSystemObjectPath))
		{
			return ExistingAsset;
		}

		UNiagaraSystem* SourceSystem = LoadObject<UNiagaraSystem>(nullptr, NiagaraSystemSourceObjectPath);
		if (SourceSystem == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load NiagaraSystem smoke source asset '%s'."), NiagaraSystemSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(NiagaraSystemPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for NiagaraSystem smoke asset."), NiagaraSystemPackagePath);
			return nullptr;
		}

		UNiagaraSystem* NewAsset = DuplicateObject<UNiagaraSystem>(SourceSystem, Package, FName(TEXT("NS_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate NiagaraSystem smoke asset from '%s'."), NiagaraSystemSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureNiagaraSystemSmokeAsset()
	{
		bool bCreatedAsset = false;
		UNiagaraSystem* NiagaraSystem = LoadOrCreateNiagaraSystemSmokeAsset(bCreatedAsset);
		if (NiagaraSystem == nullptr)
		{
			return;
		}

		auto SetBoolProperty = [&](const TCHAR* PropertyName, bool bValue) -> bool
		{
			const FBoolProperty* Property = FindFProperty<FBoolProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to resolve NiagaraSystem bool property '%s' for smoke setup."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, bValue);
			return true;
		};

		auto SetIntProperty = [&](const TCHAR* PropertyName, int32 IntValue) -> bool
		{
			const FIntProperty* Property = FindFProperty<FIntProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to resolve NiagaraSystem int property '%s' for smoke setup."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, IntValue);
			return true;
		};

		auto SetFloatProperty = [&](const TCHAR* PropertyName, float FloatValue) -> bool
		{
			const FFloatProperty* Property = FindFProperty<FFloatProperty>(UNiagaraSystem::StaticClass(), PropertyName);
			if (Property == nullptr)
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to resolve NiagaraSystem float property '%s' for smoke setup."), PropertyName);
				return false;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(NiagaraSystem);
			Property->SetPropertyValue(ValuePtr, FloatValue);
			return true;
		};

		NiagaraSystem->Modify();
		NiagaraSystem->PreEditChange(nullptr);
		if (!SetBoolProperty(TEXT("bDeterminism"), false) ||
			!SetIntProperty(TEXT("RandomSeed"), 7))
		{
			return;
		}

		NiagaraSystem->SetWarmupTickDelta(0.1f);
		NiagaraSystem->SetWarmupTime(2.5f);
		if (!SetBoolProperty(TEXT("bFixedTickDelta"), false) ||
			!SetFloatProperty(TEXT("FixedTickDeltaTime"), 0.01667f))
		{
			return;
		}

		TArray<FNiagaraVariable> CurrentUserParameters;
		NiagaraSystem->GetExposedParameters().GetUserParameters(CurrentUserParameters);
		for (FNiagaraVariable CurrentUserParameter : CurrentUserParameters)
		{
			NiagaraSystem->GetExposedParameters().RedirectUserVariable(CurrentUserParameter);
			NiagaraSystem->HandleVariableRemoved(CurrentUserParameter, false);
		}

		FNiagaraVariable SmokeFloatParameter(FNiagaraTypeDefinition::GetFloatDef(), FName(TEXT("User.SmokeFloat")));
		FNiagaraUserRedirectionParameterStore::MakeUserVariable(SmokeFloatParameter);
		SmokeFloatParameter.SetValue<float>(0.25f);
		NiagaraSystem->GetExposedParameters().AddParameter(SmokeFloatParameter);
		NiagaraSystem->GetExposedParameters().SetParameterData(SmokeFloatParameter.GetData(), SmokeFloatParameter, true);

		NiagaraSystem->bFixedBounds = false;
		NiagaraSystem->SetFixedBounds(FBox(FVector(-10.0f, -20.0f, -30.0f), FVector(40.0f, 50.0f, 60.0f)));
		NiagaraSystem->RequestCompile(false);
		NiagaraSystem->PostEditChange();
		NiagaraSystem->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(NiagaraSystem, TEXT("NiagaraSystem smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save NiagaraSystem smoke asset '%s': %s"), NiagaraSystemObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("NiagaraSystem smoke asset ready: %s (%s)"),
			NiagaraSystemObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UMaterialParameterCollection* LoadOrCreateMaterialParameterCollectionAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UMaterialParameterCollection* ExistingAsset = LoadObject<UMaterialParameterCollection>(nullptr, MaterialParameterCollectionObjectPath))
		{
			return ExistingAsset;
		}

		UPackage* Package = CreatePackage(MaterialParameterCollectionPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for MaterialParameterCollection smoke asset."), MaterialParameterCollectionPackagePath);
			return nullptr;
		}

		UMaterialParameterCollection* NewAsset = NewObject<UMaterialParameterCollection>(
			Package,
			UMaterialParameterCollection::StaticClass(),
			FName(TEXT("MPC_UnrealAssistantSmoke")),
			RF_Public | RF_Standalone | RF_Transactional);
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate MaterialParameterCollection smoke asset in package '%s'."), MaterialParameterCollectionPackagePath);
			return nullptr;
		}

		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureMaterialParameterCollectionSmokeAsset()
	{
		bool bCreatedAsset = false;
		UMaterialParameterCollection* Collection = LoadOrCreateMaterialParameterCollectionAsset(bCreatedAsset);
		if (Collection == nullptr)
		{
			return;
		}

		FCollectionScalarParameter ScalarParameter;
		ScalarParameter.ParameterName = TEXT("SmokeScalar");
		ScalarParameter.Id = FGuid::NewGuid();
		ScalarParameter.DefaultValue = 0.25f;

		FCollectionVectorParameter VectorParameter;
		VectorParameter.ParameterName = TEXT("SmokeColor");
		VectorParameter.Id = FGuid::NewGuid();
		VectorParameter.DefaultValue = FLinearColor(0.1f, 0.2f, 0.3f, 1.0f);

		Collection->Modify();
		Collection->PreEditChange(nullptr);
		Collection->StateId = FGuid::NewGuid();
		Collection->ScalarParameters.Reset();
		Collection->ScalarParameters.Add(ScalarParameter);
		Collection->VectorParameters.Reset();
		Collection->VectorParameters.Add(VectorParameter);
		Collection->PostEditChange();
		Collection->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(Collection, TEXT("MaterialParameterCollection smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save MaterialParameterCollection smoke asset '%s': %s"), MaterialParameterCollectionObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("MaterialParameterCollection smoke asset ready: %s (%s)"),
			MaterialParameterCollectionObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UNiagaraParameterCollection* LoadOrCreateNiagaraParameterCollectionAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UNiagaraParameterCollection* ExistingAsset = LoadObject<UNiagaraParameterCollection>(nullptr, NiagaraParameterCollectionObjectPath))
		{
			return ExistingAsset;
		}

		UPackage* Package = CreatePackage(NiagaraParameterCollectionPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for NiagaraParameterCollection smoke asset."), NiagaraParameterCollectionPackagePath);
			return nullptr;
		}

		UNiagaraParameterCollection* NewAsset = NewObject<UNiagaraParameterCollection>(
			Package,
			UNiagaraParameterCollection::StaticClass(),
			FName(TEXT("NPC_UnrealAssistantSmoke")),
			RF_Public | RF_Standalone | RF_Transactional);
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate NiagaraParameterCollection smoke asset in package '%s'."), NiagaraParameterCollectionPackagePath);
			return nullptr;
		}

		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureNiagaraParameterCollectionSmokeAsset()
	{
		bool bCreatedAsset = false;
		UNiagaraParameterCollection* ParameterCollection = LoadOrCreateNiagaraParameterCollectionAsset(bCreatedAsset);
		if (ParameterCollection == nullptr)
		{
			return;
		}

		ParameterCollection->Modify();
		ParameterCollection->PreEditChange(nullptr);

		TArray<FNiagaraVariable> ExistingParameters = ParameterCollection->GetParameters();
		for (const FNiagaraVariable& ExistingParameter : ExistingParameters)
		{
			ParameterCollection->RemoveParameter(ExistingParameter);
		}

		const FName SmokeFloatName = ParameterCollection->ParameterNameFromFriendlyString(TEXT("SmokeFloat"));
		const FName SmokeColorName = ParameterCollection->ParameterNameFromFriendlyString(TEXT("SmokeColor"));
		ParameterCollection->AddParameter(SmokeFloatName, FNiagaraTypeDefinition::GetFloatDef());
		ParameterCollection->AddParameter(SmokeColorName, FNiagaraTypeDefinition::GetColorDef());

		UNiagaraParameterCollectionInstance* DefaultInstance = ParameterCollection->GetDefaultInstance();
		if (DefaultInstance == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("NiagaraParameterCollection smoke asset '%s' is missing its default instance."), NiagaraParameterCollectionObjectPath);
			return;
		}

		DefaultInstance->Modify();
		DefaultInstance->SetFloatParameter(TEXT("SmokeFloat"), 0.25f);
		DefaultInstance->SetColorParameter(TEXT("SmokeColor"), FLinearColor(0.1f, 0.2f, 0.3f, 1.0f));

		ParameterCollection->PostEditChange();
		ParameterCollection->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(ParameterCollection, TEXT("NiagaraParameterCollection smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save NiagaraParameterCollection smoke asset '%s': %s"), NiagaraParameterCollectionObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("NiagaraParameterCollection smoke asset ready: %s (%s)"),
			NiagaraParameterCollectionObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UStaticMesh* LoadOrCreateStaticMeshSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UStaticMesh* ExistingAsset = LoadObject<UStaticMesh>(nullptr, StaticMeshObjectPath))
		{
			return ExistingAsset;
		}

		UStaticMesh* SourceMesh = LoadObject<UStaticMesh>(nullptr, StaticMeshSourceObjectPath);
		if (SourceMesh == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load StaticMesh smoke source asset '%s'."), StaticMeshSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(StaticMeshPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for StaticMesh smoke asset."), StaticMeshPackagePath);
			return nullptr;
		}

		UStaticMesh* NewAsset = DuplicateObject<UStaticMesh>(SourceMesh, Package, FName(TEXT("SM_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate StaticMesh smoke asset from '%s'."), StaticMeshSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureStaticMeshSmokeAsset()
	{
		bool bCreatedAsset = false;
		UStaticMesh* StaticMesh = LoadOrCreateStaticMeshSmokeAsset(bCreatedAsset);
		if (StaticMesh == nullptr)
		{
			return;
		}

		UMaterialInterface* BaseMaterial = LoadObject<UMaterialInterface>(nullptr, StaticMeshBaseMaterialObjectPath);
		if (BaseMaterial == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load StaticMesh smoke base material '%s'."), StaticMeshBaseMaterialObjectPath);
			return;
		}

		UMaterialInterface* AltMaterial = LoadObject<UMaterialInterface>(nullptr, StaticMeshAltMaterialObjectPath);
		if (AltMaterial == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load StaticMesh smoke alt material '%s'."), StaticMeshAltMaterialObjectPath);
			return;
		}

		StaticMesh->Modify();
		StaticMesh->PreEditChange(nullptr);
		StaticMesh->SetLightMapResolution(64);
		StaticMesh->SetLightMapCoordinateIndex(0);

		TArray<FStaticMaterial> StaticMaterials;
		{
			FStaticMaterial& SlotA = StaticMaterials.AddDefaulted_GetRef();
			SlotA.MaterialInterface = BaseMaterial;
			SlotA.MaterialSlotName = FName(TEXT("SmokeSlotA"));
#if WITH_EDITORONLY_DATA
			SlotA.ImportedMaterialSlotName = FName(TEXT("SmokeSlotA"));
#endif

			FStaticMaterial& SlotB = StaticMaterials.AddDefaulted_GetRef();
			SlotB.MaterialInterface = AltMaterial;
			SlotB.MaterialSlotName = FName(TEXT("SmokeSlotB"));
#if WITH_EDITORONLY_DATA
			SlotB.ImportedMaterialSlotName = FName(TEXT("SmokeSlotB"));
#endif
		}
		StaticMesh->SetStaticMaterials(StaticMaterials);

		FMeshSectionInfoMap& SectionInfoMap = StaticMesh->GetSectionInfoMap();
		SectionInfoMap.Clear();
		FMeshSectionInfoMap& OriginalSectionInfoMap = StaticMesh->GetOriginalSectionInfoMap();
		OriginalSectionInfoMap.Clear();
		for (int32 LodIndex = 0; LodIndex < StaticMesh->GetNumLODs(); ++LodIndex)
		{
			for (int32 SectionIndex = 0; SectionIndex < StaticMesh->GetNumSections(LodIndex); ++SectionIndex)
			{
				FMeshSectionInfo SectionInfo = SectionInfoMap.Get(LodIndex, SectionIndex);
				SectionInfo.MaterialIndex = 0;
				SectionInfoMap.Set(LodIndex, SectionIndex, SectionInfo);
				OriginalSectionInfoMap.Set(LodIndex, SectionIndex, SectionInfo);
			}
		}

		StaticMesh->Sockets.Reset();
		auto AddSmokeSocket = [StaticMesh](const TCHAR* SocketName, const TCHAR* Tag, const FVector& Location, const FRotator& Rotation, const FVector& Scale) -> bool
		{
			UStaticMeshSocket* Socket = NewObject<UStaticMeshSocket>(StaticMesh, NAME_None, RF_Transactional);
			if (Socket == nullptr)
			{
				return false;
			}

			Socket->SocketName = FName(SocketName);
			Socket->Tag = Tag;
			Socket->RelativeLocation = Location;
			Socket->RelativeRotation = Rotation;
			Socket->RelativeScale = Scale;
			StaticMesh->Sockets.Add(Socket);
			return true;
		};

		if (!AddSmokeSocket(TEXT("SmokeSocketBase"), TEXT("BaseSmokeTag"), FVector(10.0f, 20.0f, 30.0f), FRotator(5.0f, 35.0f, 10.0f), FVector(1.0f, 1.0f, 1.0f)))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate first StaticMesh smoke socket."));
			return;
		}

		if (!AddSmokeSocket(TEXT("SmokeSocketAlt"), TEXT("AltSmokeTag"), FVector(-15.0f, 5.0f, 12.0f), FRotator(0.0f, -45.0f, 20.0f), FVector(1.2f, 0.8f, 1.0f)))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate second StaticMesh smoke socket."));
			return;
		}

		if (StaticMesh->GetBodySetup() == nullptr)
		{
			StaticMesh->CreateBodySetup();
		}

		UBodySetup* BodySetup = StaticMesh->GetBodySetup();
		if (BodySetup == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("StaticMesh smoke asset '%s' does not have a BodySetup."), StaticMeshObjectPath);
			return;
		}

		BodySetup->Modify();
		BodySetup->PhysMaterial = nullptr;
		BodySetup->bDoubleSidedGeometry = false;

		BodySetup->AggGeom.SphereElems.Reset();
		{
			FKSphereElem& SphereElem = BodySetup->AggGeom.SphereElems.AddDefaulted_GetRef();
			SphereElem.Center = FVector(12.0f, 0.0f, 0.0f);
			SphereElem.Radius = 18.0f;
		}

		BodySetup->AggGeom.BoxElems.Reset();
		{
			FKBoxElem& BoxElem = BodySetup->AggGeom.BoxElems.AddDefaulted_GetRef();
			BoxElem.Center = FVector::ZeroVector;
			BoxElem.Rotation = FRotator::ZeroRotator;
			BoxElem.X = 30.0f;
			BoxElem.Y = 20.0f;
			BoxElem.Z = 15.0f;
		}

		BodySetup->AggGeom.SphylElems.Reset();
		{
			FKSphylElem& CapsuleElem = BodySetup->AggGeom.SphylElems.AddDefaulted_GetRef();
			CapsuleElem.Center = FVector(-10.0f, 0.0f, 0.0f);
			CapsuleElem.Rotation = FRotator(0.0f, 0.0f, 90.0f);
			CapsuleElem.Radius = 8.0f;
			CapsuleElem.Length = 24.0f;
		}

		BodySetup->AggGeom.ConvexElems.Reset();
		{
			FKConvexElem& ConvexElem = BodySetup->AggGeom.ConvexElems.AddDefaulted_GetRef();
			ConvexElem.VertexData = {
				FVector(-8.0f, -8.0f, -8.0f),
				FVector(8.0f, -8.0f, -8.0f),
				FVector(8.0f, 8.0f, -8.0f),
				FVector(-8.0f, 8.0f, -8.0f),
				FVector(-8.0f, -8.0f, 8.0f),
				FVector(8.0f, -8.0f, 8.0f),
				FVector(8.0f, 8.0f, 8.0f),
				FVector(-8.0f, 8.0f, 8.0f)
			};
			ConvexElem.IndexData = {
				0, 1, 2, 0, 2, 3,
				4, 5, 6, 4, 6, 7,
				0, 1, 5, 0, 5, 4,
				1, 2, 6, 1, 6, 5,
				2, 3, 7, 2, 7, 6,
				3, 0, 4, 3, 4, 7
			};
			ConvexElem.SetTransform(FTransform(FRotator::ZeroRotator, FVector(0.0f, 22.0f, 0.0f), FVector(1.0f, 1.0f, 1.0f)));
			ConvexElem.UpdateElemBox();
		}

		BodySetup->InvalidatePhysicsData();
		BodySetup->CreatePhysicsMeshes();
		for (FKConvexElem& ConvexElem : BodySetup->AggGeom.ConvexElems)
		{
			ConvexElem.UpdateElemBox();
			ConvexElem.ComputeChaosConvexIndices(true);
		}

		StaticMesh->PostEditChange();
		StaticMesh->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(StaticMesh, TEXT("StaticMesh smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save StaticMesh smoke asset '%s': %s"), StaticMeshObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("StaticMesh smoke asset ready: %s (%s)"),
			StaticMeshObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	USkeletalMesh* LoadOrCreateSkeletalMeshSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (USkeletalMesh* ExistingAsset = LoadObject<USkeletalMesh>(nullptr, SkeletalMeshObjectPath))
		{
			return ExistingAsset;
		}

		USkeletalMesh* SourceMesh = LoadObject<USkeletalMesh>(nullptr, SkeletalMeshSourceObjectPath);
		if (SourceMesh == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load SkeletalMesh smoke source asset '%s'."), SkeletalMeshSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(SkeletalMeshPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for SkeletalMesh smoke asset."), SkeletalMeshPackagePath);
			return nullptr;
		}

		USkeletalMesh* NewAsset = DuplicateObject<USkeletalMesh>(SourceMesh, Package, FName(TEXT("SKM_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate SkeletalMesh smoke asset from '%s'."), SkeletalMeshSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureSkeletalMeshSmokeAsset()
	{
		bool bCreatedAsset = false;
		USkeletalMesh* SkeletalMesh = LoadOrCreateSkeletalMeshSmokeAsset(bCreatedAsset);
		if (SkeletalMesh == nullptr)
		{
			return;
		}

		UMaterialInterface* BaseMaterial = LoadObject<UMaterialInterface>(nullptr, SkeletalMeshBaseMaterialObjectPath);
		if (BaseMaterial == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load SkeletalMesh smoke base material '%s'."), SkeletalMeshBaseMaterialObjectPath);
			return;
		}

		UMaterialInterface* AltMaterial = LoadObject<UMaterialInterface>(nullptr, SkeletalMeshAltMaterialObjectPath);
		if (AltMaterial == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load SkeletalMesh smoke alt material '%s'."), SkeletalMeshAltMaterialObjectPath);
			return;
		}

		UPhysicsAsset* PhysicsAsset = LoadObject<UPhysicsAsset>(nullptr, SkeletalMeshPhysicsAssetObjectPath);
		if (PhysicsAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load SkeletalMesh smoke physics asset '%s'."), SkeletalMeshPhysicsAssetObjectPath);
			return;
		}

		const FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
		if (ImportedModel == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("SkeletalMesh smoke asset '%s' does not expose an imported model."), SkeletalMeshObjectPath);
			return;
		}

		auto EnsureBoneExists = [SkeletalMesh](const TCHAR* BoneName) -> bool
		{
			return SkeletalMesh->GetRefSkeleton().FindBoneIndex(FName(BoneName)) != INDEX_NONE;
		};

		if (!EnsureBoneExists(TEXT("root")) || !EnsureBoneExists(TEXT("pelvis")) || !EnsureBoneExists(TEXT("spine_01")))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("SkeletalMesh smoke asset '%s' is missing one of the required bones: root / pelvis / spine_01."), SkeletalMeshObjectPath);
			return;
		}

		SkeletalMesh->Modify();
		SkeletalMesh->PreEditChange(nullptr);
		SkeletalMesh->SetPositiveBoundsExtension(FVector(1.0f, 2.0f, 3.0f));
		SkeletalMesh->SetNegativeBoundsExtension(FVector(4.0f, 5.0f, 6.0f));
		SkeletalMesh->SetPhysicsAsset(PhysicsAsset);

		TArray<FSkeletalMaterial> Materials;
		Materials.Add(FSkeletalMaterial(BaseMaterial, true, false, FName(TEXT("SmokeSlotA")), FName(TEXT("SmokeSlotA"))));
		Materials.Add(FSkeletalMaterial(AltMaterial, true, false, FName(TEXT("SmokeSlotB")), FName(TEXT("SmokeSlotB"))));
		SkeletalMesh->SetMaterials(Materials);

		for (int32 LodIndex = 0; LodIndex < SkeletalMesh->GetLODNum(); ++LodIndex)
		{
			if (!ImportedModel->LODModels.IsValidIndex(LodIndex))
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("SkeletalMesh smoke asset '%s' imported model is missing LOD %d."), SkeletalMeshObjectPath, LodIndex);
				return;
			}

			FSkeletalMeshLODInfo* LODInfo = SkeletalMesh->GetLODInfo(LodIndex);
			if (LODInfo == nullptr)
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("SkeletalMesh smoke asset '%s' is missing editable LOD info for LOD %d."), SkeletalMeshObjectPath, LodIndex);
				return;
			}

			LODInfo->ScreenSize.Default = LodIndex == 0 ? 1.0f : FMath::Max(0.05f, 1.0f - (0.15f * LodIndex));
			const int32 SectionCount = ImportedModel->LODModels[LodIndex].Sections.Num();
			LODInfo->LODMaterialMap.Init(INDEX_NONE, SectionCount);
			for (int32 SectionIndex = 0; SectionIndex < SectionCount; ++SectionIndex)
			{
				const int32 ImportedMaterialIndex = ImportedModel->LODModels[LodIndex].Sections[SectionIndex].MaterialIndex;
				if (ImportedMaterialIndex != 0)
				{
					LODInfo->LODMaterialMap[SectionIndex] = 0;
				}
			}
		}
		SkeletalMesh->ValidateAllLodMaterialIndexes();

		TArray<TObjectPtr<USkeletalMeshSocket>>& MeshSockets = SkeletalMesh->GetMeshOnlySocketList();
		MeshSockets.Reset();

		auto AddSmokeSocket = [SkeletalMesh, &MeshSockets](const TCHAR* SocketName, const TCHAR* BoneName, bool bForceAlwaysAnimated, const FVector& Location, const FRotator& Rotation, const FVector& Scale) -> bool
		{
			USkeletalMeshSocket* Socket = NewObject<USkeletalMeshSocket>(SkeletalMesh, FName(SocketName), RF_Transactional);
			if (Socket == nullptr)
			{
				return false;
			}

			Socket->SocketName = FName(SocketName);
			Socket->BoneName = FName(BoneName);
			Socket->bForceAlwaysAnimated = bForceAlwaysAnimated;
			Socket->RelativeLocation = Location;
			Socket->RelativeRotation = Rotation;
			Socket->RelativeScale = Scale;
			MeshSockets.Add(Socket);
			return true;
		};

		if (!AddSmokeSocket(TEXT("SmokeSocketAlt"), TEXT("pelvis"), true, FVector(-5.0f, 15.0f, 25.0f), FRotator(0.0f, 35.0f, -10.0f), FVector(0.9f, 0.9f, 0.9f))
			|| !AddSmokeSocket(TEXT("SmokeSocketBase"), TEXT("root"), false, FVector(10.0f, 20.0f, 30.0f), FRotator(5.0f, 10.0f, 15.0f), FVector(1.0f, 1.0f, 1.0f)))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate one or more SkeletalMesh smoke sockets."));
			return;
		}

		SkeletalMesh->PostEditChange();
		SkeletalMesh->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(SkeletalMesh, TEXT("SkeletalMesh smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save SkeletalMesh smoke asset '%s': %s"), SkeletalMeshObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("SkeletalMesh smoke asset ready: %s (%s)"),
			SkeletalMeshObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UPhysicsAsset* LoadOrCreatePhysicsAssetSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UPhysicsAsset* ExistingAsset = LoadObject<UPhysicsAsset>(nullptr, PhysicsAssetObjectPath))
		{
			return ExistingAsset;
		}

		UPhysicsAsset* SourceAsset = LoadObject<UPhysicsAsset>(nullptr, PhysicsAssetSourceObjectPath);
		if (SourceAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load PhysicsAsset smoke source asset '%s'."), PhysicsAssetSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(PhysicsAssetPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for PhysicsAsset smoke asset."), PhysicsAssetPackagePath);
			return nullptr;
		}

		UPhysicsAsset* NewAsset = DuplicateObject<UPhysicsAsset>(SourceAsset, Package, FName(TEXT("PA_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate PhysicsAsset smoke asset from '%s'."), PhysicsAssetSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigurePhysicsAssetSmokeAsset()
	{
		bool bCreatedAsset = false;
		UPhysicsAsset* PhysicsAsset = LoadOrCreatePhysicsAssetSmokeAsset(bCreatedAsset);
		if (PhysicsAsset == nullptr)
		{
			return;
		}

		PhysicsAsset->Modify();
		PhysicsAsset->PreEditChange(nullptr);
		PhysicsAsset->UpdateBodySetupIndexMap();

		USkeletalBodySetup* BodySetup = nullptr;
		if (const int32* BodyIndex = PhysicsAsset->BodySetupIndexMap.Find(FName(TEXT("calf_l"))))
		{
			if (PhysicsAsset->SkeletalBodySetups.IsValidIndex(*BodyIndex))
			{
				BodySetup = PhysicsAsset->SkeletalBodySetups[*BodyIndex];
			}
		}

		if (BodySetup == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to locate body 'calf_l' in PhysicsAsset smoke asset '%s'."), PhysicsAssetObjectPath);
			return;
		}

		BodySetup->Modify();
		BodySetup->bConsiderForBounds = true;
		BodySetup->bDoubleSidedGeometry = false;
		BodySetup->PhysMaterial = nullptr;
		BodySetup->InvalidatePhysicsData();
		BodySetup->CreatePhysicsMeshes();

		UPhysicsConstraintTemplate* ConstraintTemplate = nullptr;
		for (UPhysicsConstraintTemplate* Candidate : PhysicsAsset->ConstraintSetup)
		{
			if (Candidate == nullptr)
			{
				continue;
			}

			const FConstraintInstance& Constraint = Candidate->DefaultInstance;
			if (Constraint.JointName == FName(TEXT("calf_l"))
				&& Constraint.GetChildBoneName() == FName(TEXT("calf_l"))
				&& Constraint.GetParentBoneName() == FName(TEXT("thigh_l")))
			{
				ConstraintTemplate = Candidate;
				break;
			}
		}

		if (ConstraintTemplate == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to locate constraint 'calf_l' in PhysicsAsset smoke asset '%s'."), PhysicsAssetObjectPath);
			return;
		}

		ConstraintTemplate->Modify();
		FConstraintInstance& ConstraintInstance = ConstraintTemplate->DefaultInstance;
		ConstraintInstance.SetDisableCollision(true);
		ConstraintInstance.SetLinearXMotion(ELinearConstraintMotion::LCM_Locked);
		ConstraintInstance.SetLinearYMotion(ELinearConstraintMotion::LCM_Locked);
		ConstraintInstance.SetLinearZMotion(ELinearConstraintMotion::LCM_Locked);
		ConstraintInstance.SetAngularSwing1Motion(EAngularConstraintMotion::ACM_Limited);
		ConstraintInstance.SetAngularSwing2Motion(EAngularConstraintMotion::ACM_Limited);
		ConstraintInstance.SetAngularTwistMotion(EAngularConstraintMotion::ACM_Limited);

#if WITH_EDITOR
		ConstraintTemplate->UpdateProfileInstance();
#endif

		PhysicsAsset->UpdateBodySetupIndexMap();
		PhysicsAsset->UpdateBoundsBodiesArray();
		PhysicsAsset->PostEditChange();
		PhysicsAsset->RefreshPhysicsAssetChange();
		PhysicsAsset->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(PhysicsAsset, TEXT("PhysicsAsset smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save PhysicsAsset smoke asset '%s': %s"), PhysicsAssetObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("PhysicsAsset smoke asset ready: %s (%s)"),
			PhysicsAssetObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UWorld* LoadOrCreateWorldSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		UWorld* World = LoadObject<UWorld>(nullptr, WorldSmokeObjectPath);
		if (World == nullptr)
		{
			UWorld* NewWorld = UEditorLoadingAndSavingUtils::NewBlankMap(false);
			if (NewWorld == nullptr)
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate a blank World smoke map."));
				return nullptr;
			}

			if (!UEditorLoadingAndSavingUtils::SaveMap(NewWorld, WorldSmokePackagePath))
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save World smoke map '%s'."), WorldSmokePackagePath);
				return nullptr;
			}

			bOutCreated = true;
		}

		World = UEditorLoadingAndSavingUtils::LoadMap(WorldSmokePackagePath);
		if (World == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load World smoke asset '%s'."), WorldSmokeObjectPath);
			return nullptr;
		}

		return World;
	}

	bool EnsureWorldSmokeSubLevelAssetExists(const TCHAR* LevelObjectPath, const TCHAR* LevelPackagePath)
	{
		if (LoadObject<UWorld>(nullptr, LevelObjectPath) != nullptr)
		{
			return true;
		}

		UWorld* NewLevelWorld = UEditorLoadingAndSavingUtils::NewBlankMap(false);
		if (NewLevelWorld == nullptr)
		{
			return false;
		}

		return UEditorLoadingAndSavingUtils::SaveMap(NewLevelWorld, LevelPackagePath);
	}

	ULevelStreaming* AddWorldSmokeSubLevel(
		UWorld* World,
		const TCHAR* LevelPackagePath,
		const FTransform& Transform)
	{
		if (World == nullptr)
		{
			return nullptr;
		}

		return UEditorLevelUtils::AddLevelToWorld(World, LevelPackagePath, ULevelStreamingDynamic::StaticClass(), Transform);
	}

	void ConfigureWorldSmokeAsset()
	{
		bool bCreatedAsset = false;
		if (LoadOrCreateWorldSmokeAsset(bCreatedAsset) == nullptr)
		{
			return;
		}

		if (!EnsureWorldSmokeSubLevelAssetExists(WorldSmokeSubLevelAObjectPath, WorldSmokeSubLevelAPackagePath)
			|| !EnsureWorldSmokeSubLevelAssetExists(WorldSmokeSubLevelBObjectPath, WorldSmokeSubLevelBPackagePath))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to materialize one or more World smoke sublevel assets."));
			return;
		}

		UWorld* World = UEditorLoadingAndSavingUtils::LoadMap(WorldSmokePackagePath);
		if (World == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to reload World smoke asset '%s' after preparing sublevels."), WorldSmokeObjectPath);
			return;
		}

		TArray<ULevelStreaming*> ExistingStreamingLevels;
		for (ULevelStreaming* StreamingLevel : World->GetStreamingLevels())
		{
			if (StreamingLevel != nullptr)
			{
				ExistingStreamingLevels.Add(StreamingLevel);
			}
		}

		for (ULevelStreaming* StreamingLevel : ExistingStreamingLevels)
		{
			if (StreamingLevel == nullptr)
			{
				continue;
			}

			if (ULevel* LoadedLevel = StreamingLevel->GetLoadedLevel())
			{
				if (!UEditorLevelUtils::RemoveLevelFromWorld(LoadedLevel, false, false))
				{
					UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to remove existing World smoke streaming level '%s'."), *StreamingLevel->GetWorldAssetPackageName());
					return;
				}
			}
			else
			{
				StreamingLevel->MarkAsGarbage();
				World->RemoveStreamingLevel(StreamingLevel);
			}
		}

		World->RefreshStreamingLevels();

		const FTransform LevelATransform(FRotator(0.0f, 15.0f, 0.0f), FVector(100.0f, 0.0f, 0.0f), FVector(1.0f, 1.0f, 1.0f));
		const FTransform LevelBTransform(FRotator(0.0f, -30.0f, 0.0f), FVector(-240.0f, 20.0f, 0.0f), FVector(1.2f, 1.0f, 1.0f));

		ULevelStreaming* StreamingLevelA = AddWorldSmokeSubLevel(World, WorldSmokeSubLevelAPackagePath, LevelATransform);
		ULevelStreaming* StreamingLevelB = AddWorldSmokeSubLevel(World, WorldSmokeSubLevelBPackagePath, LevelBTransform);
		if (StreamingLevelA == nullptr || StreamingLevelB == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to add one or more World smoke streaming levels to the persistent world."));
			return;
		}

		auto ConfigureStreamingLevel = [](ULevelStreaming* StreamingLevel, bool bShouldBeLoaded, bool bShouldBeVisible, bool bShouldBeVisibleInEditor, const FTransform& Transform)
		{
			if (StreamingLevel == nullptr)
			{
				return;
			}

			StreamingLevel->Modify();
			StreamingLevel->SetShouldBeLoaded(bShouldBeLoaded);
			StreamingLevel->SetShouldBeVisible(bShouldBeVisible);
#if WITH_EDITOR
			StreamingLevel->SetShouldBeVisibleInEditor(bShouldBeVisibleInEditor);
#endif
			StreamingLevel->LevelTransform = Transform;
			StreamingLevel->MarkPackageDirty();
		};

		World->Modify();
		ConfigureStreamingLevel(StreamingLevelA, true, true, true, LevelATransform);
		ConfigureStreamingLevel(StreamingLevelB, false, false, false, LevelBTransform);
		World->MarkPackageDirty();

		if (!UEditorLoadingAndSavingUtils::SaveMap(World, WorldSmokePackagePath))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save World smoke asset '%s'."), WorldSmokePackagePath);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("World smoke asset ready: %s (%s)"),
			WorldSmokeObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	USkeleton* LoadOrCreateSkeletonSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (USkeleton* ExistingAsset = LoadObject<USkeleton>(nullptr, SkeletonObjectPath))
		{
			return ExistingAsset;
		}

		USkeleton* SourceSkeleton = LoadObject<USkeleton>(nullptr, SkeletonSourceObjectPath);
		if (SourceSkeleton == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load Skeleton smoke source asset '%s'."), SkeletonSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(SkeletonPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for Skeleton smoke asset."), SkeletonPackagePath);
			return nullptr;
		}

		USkeleton* NewAsset = DuplicateObject<USkeleton>(SourceSkeleton, Package, FName(TEXT("SKEL_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate Skeleton smoke asset from '%s'."), SkeletonSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	UControlRigBlueprint* LoadOrCreateControlRigSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UControlRigBlueprint* ExistingAsset = LoadObject<UControlRigBlueprint>(nullptr, ControlRigObjectPath))
		{
			return ExistingAsset;
		}

		UControlRigBlueprint* SourceControlRig = LoadObject<UControlRigBlueprint>(nullptr, ControlRigSourceObjectPath);
		if (SourceControlRig == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load ControlRig smoke source asset '%s'."), ControlRigSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(ControlRigPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for ControlRig smoke asset."), ControlRigPackagePath);
			return nullptr;
		}

		UControlRigBlueprint* NewAsset = DuplicateObject<UControlRigBlueprint>(SourceControlRig, Package, FName(TEXT("CR_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate ControlRig smoke asset from '%s'."), ControlRigSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureControlRigSmokeAsset()
	{
		bool bCreatedAsset = false;
		UControlRigBlueprint* ControlRigBlueprint = LoadOrCreateControlRigSmokeAsset(bCreatedAsset);
		if (ControlRigBlueprint == nullptr)
		{
			return;
		}

		USkeletalMesh* PreviewMesh = LoadObject<USkeletalMesh>(nullptr, ControlRigPreviewMeshObjectPath);
		if (PreviewMesh == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load ControlRig smoke preview mesh '%s'."), ControlRigPreviewMeshObjectPath);
			return;
		}

		ControlRigBlueprint->InitializeModelIfRequired(false);
		if (ControlRigBlueprint->Hierarchy == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("ControlRig smoke asset '%s' does not have a hierarchy."), ControlRigObjectPath);
			return;
		}

		ControlRigBlueprint->Modify();
		ControlRigBlueprint->Hierarchy->Modify();
		ControlRigBlueprint->PreEditChange(nullptr);

		ControlRigBlueprint->SetPreviewMesh(PreviewMesh, false);
		ControlRigBlueprint->ItemTypeDisplayName = TEXT("UA Smoke Rig");
		ControlRigBlueprint->CustomThumbnail = TEXT("UA_ControlRig_Smoke");
		ControlRigBlueprint->VMRuntimeSettings.MaximumArraySize = 64;
		ControlRigBlueprint->VMRuntimeSettings.bEnableProfiling = false;
		ControlRigBlueprint->VMCompileSettings.SurpressInfoMessages = false;
		ControlRigBlueprint->VMCompileSettings.SurpressWarnings = false;
		ControlRigBlueprint->VMCompileSettings.SurpressErrors = false;
		ControlRigBlueprint->VMCompileSettings.EnablePinWatches = false;
		ControlRigBlueprint->VMCompileSettings.bWarnAboutDeprecatedNodes = true;
		ControlRigBlueprint->VMCompileSettings.bWarnAboutDuplicateEvents = true;
		ControlRigBlueprint->RigGraphDisplaySettings.bShowNodeInstructionIndex = false;
		ControlRigBlueprint->RigGraphDisplaySettings.bShowNodeRunCounts = false;
		ControlRigBlueprint->RigGraphDisplaySettings.NodeRunLowerBound = 0;
		ControlRigBlueprint->RigGraphDisplaySettings.NodeRunLimit = 50;
		ControlRigBlueprint->RigGraphDisplaySettings.bAutoDetermineRange = true;
		ControlRigBlueprint->RigGraphDisplaySettings.TagDisplayMode = ERigVMTagDisplayMode::All;

		FRigControlElement* FirstControl = nullptr;
		FRigCurveElement* FirstCurve = nullptr;
		FRigElementKey FirstBoneKey;
		for (int32 ElementIndex = 0; ElementIndex < ControlRigBlueprint->Hierarchy->Num(); ++ElementIndex)
		{
			FRigBaseElement* Element = ControlRigBlueprint->Hierarchy->Get(ElementIndex);
			if (Element == nullptr)
			{
				continue;
			}

			if (!FirstBoneKey.IsValid() && Cast<FRigBoneElement>(Element) != nullptr)
			{
				FirstBoneKey = Element->GetKey();
			}

			if (FirstControl == nullptr)
			{
				FirstControl = Cast<FRigControlElement>(Element);
			}

			if (FirstCurve == nullptr)
			{
				FirstCurve = Cast<FRigCurveElement>(Element);
			}

			if (FirstControl != nullptr && FirstCurve != nullptr)
			{
				break;
			}
		}

		if (FirstControl == nullptr)
		{
			URigHierarchyController* HierarchyController = ControlRigBlueprint->Hierarchy->GetController(true);
			if (HierarchyController == nullptr)
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("ControlRig smoke asset '%s' does not have a hierarchy controller."), ControlRigObjectPath);
				return;
			}

			FRigControlSettings SmokeControlSettings;
			SmokeControlSettings.AnimationType = ERigControlAnimationType::AnimationControl;
			SmokeControlSettings.ControlType = ERigControlType::Float;
			SmokeControlSettings.DisplayName = TEXT("SmokeControl");
			SmokeControlSettings.PrimaryAxis = ERigControlAxis::X;
			SmokeControlSettings.ShapeName = TEXT("Gizmo");
			SmokeControlSettings.bShapeVisible = true;
			SmokeControlSettings.ShapeColor = FLinearColor(0.85f, 0.35f, 0.15f, 1.0f);
			SmokeControlSettings.bIsTransientControl = false;
			SmokeControlSettings.bGroupWithParentControl = false;
			SmokeControlSettings.bRestrictSpaceSwitching = false;
			SmokeControlSettings.SetupLimitArrayForType();

			const FRigElementKey SmokeControlKey = HierarchyController->AddControl(
				TEXT("SmokeControl"),
				FirstBoneKey,
				SmokeControlSettings,
				FRigControlValue::Make<float>(0.0f),
				FTransform::Identity,
				FTransform::Identity,
				false,
				false);

			FirstControl = ControlRigBlueprint->Hierarchy->Find<FRigControlElement>(SmokeControlKey);
			if (FirstControl == nullptr)
			{
				UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to add SmokeControl to ControlRig smoke asset '%s'."), ControlRigObjectPath);
				return;
			}

			ControlRigBlueprint->Hierarchy->SetControlValue(SmokeControlKey, FRigControlValue::Make<float>(0.0f), ERigControlValueType::Current, false, false);
			ControlRigBlueprint->Hierarchy->SetInitialControlValue(ControlRigBlueprint->Hierarchy->GetIndex(SmokeControlKey), FRigControlValue::Make<float>(0.0f), false);
		}

		if (FirstControl != nullptr)
		{
			FRigControlSettings Settings = FirstControl->Settings;
			Settings.ShapeName = TEXT("Gizmo");
			Settings.bShapeVisible = true;
			Settings.ShapeColor = FLinearColor(0.2f, 0.7f, 1.0f, 1.0f);
			Settings.bIsTransientControl = false;
			Settings.bGroupWithParentControl = false;
			Settings.bRestrictSpaceSwitching = false;
			ControlRigBlueprint->Hierarchy->SetControlSettings(FirstControl, Settings, false, true);
		}

		if (FirstCurve != nullptr)
		{
			ControlRigBlueprint->Hierarchy->SetCurveValue(FirstCurve, 0.0f, false, true);
		}

		ControlRigBlueprint->PostEditChange();
		ControlRigBlueprint->PropagateHierarchyFromBPToInstances();
		ControlRigBlueprint->RequestAutoVMRecompilation();
		ControlRigBlueprint->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(ControlRigBlueprint, TEXT("ControlRig smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save ControlRig smoke asset '%s': %s"), ControlRigObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("ControlRig smoke asset ready: %s (%s)"),
			ControlRigObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	UWidgetBlueprint* LoadOrCreateWidgetBlueprintSmokeAsset(bool& bOutCreated)
	{
		bOutCreated = false;

		if (UWidgetBlueprint* ExistingAsset = LoadObject<UWidgetBlueprint>(nullptr, WidgetBlueprintObjectPath))
		{
			return ExistingAsset;
		}

		UWidgetBlueprint* SourceWidgetBlueprint = LoadObject<UWidgetBlueprint>(nullptr, WidgetBlueprintSourceObjectPath);
		if (SourceWidgetBlueprint == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to load WidgetBlueprint smoke source asset '%s'."), WidgetBlueprintSourceObjectPath);
			return nullptr;
		}

		UPackage* Package = CreatePackage(WidgetBlueprintPackagePath);
		if (Package == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create package '%s' for WidgetBlueprint smoke asset."), WidgetBlueprintPackagePath);
			return nullptr;
		}

		UWidgetBlueprint* NewAsset = DuplicateObject<UWidgetBlueprint>(SourceWidgetBlueprint, Package, FName(TEXT("WBP_UnrealAssistantSmoke")));
		if (NewAsset == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to duplicate WidgetBlueprint smoke asset from '%s'."), WidgetBlueprintSourceObjectPath);
			return nullptr;
		}

		NewAsset->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(NewAsset);
		bOutCreated = true;
		return NewAsset;
	}

	void ConfigureWidgetBlueprintSmokeAsset()
	{
		bool bCreatedAsset = false;
		UWidgetBlueprint* WidgetBlueprint = LoadOrCreateWidgetBlueprintSmokeAsset(bCreatedAsset);
		if (WidgetBlueprint == nullptr)
		{
			return;
		}

		if (WidgetBlueprint->WidgetTree == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("WidgetBlueprint smoke asset '%s' is missing a WidgetTree."), WidgetBlueprintObjectPath);
			return;
		}

		USizeBox* Container = Cast<USizeBox>(WidgetBlueprint->WidgetTree->FindWidget(TEXT("Container")));
		if (Container == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("WidgetBlueprint smoke asset '%s' is missing the expected SizeBox widget 'Container'."), WidgetBlueprintObjectPath);
			return;
		}

		UOverlaySlot* ContainerSlot = Cast<UOverlaySlot>(Container->Slot);
		if (ContainerSlot == nullptr)
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("WidgetBlueprint smoke asset '%s' expected 'Container' to use an OverlaySlot."), WidgetBlueprintObjectPath);
			return;
		}

		WidgetBlueprint->Modify();
		WidgetBlueprint->WidgetTree->Modify();
		Container->Modify();
		ContainerSlot->Modify();
		WidgetBlueprint->PreEditChange(nullptr);

		WidgetBlueprint->PaletteCategory = TEXT("");
		WidgetBlueprint->bCanCallInitializedWithoutPlayerContext = false;

		Container->SetWidthOverride(200.0f);
		Container->SetHeightOverride(200.0f);
		Container->SetRenderOpacity(1.0f);
		Container->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));

		ContainerSlot->SetHorizontalAlignment(HAlign_Left);
		ContainerSlot->SetVerticalAlignment(VAlign_Top);
		ContainerSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 0.0f));

		WidgetBlueprint->PostEditChange();
		FBlueprintEditorUtils::MarkBlueprintAsModified(WidgetBlueprint);
		FKismetEditorUtilities::CompileBlueprint(WidgetBlueprint);
		WidgetBlueprint->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(WidgetBlueprint, TEXT("WidgetBlueprint smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save WidgetBlueprint smoke asset '%s': %s"), WidgetBlueprintObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("WidgetBlueprint smoke asset ready: %s (%s)"),
			WidgetBlueprintObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	void ConfigureSkeletonSmokeAsset()
	{
		bool bCreatedAsset = false;
		USkeleton* Skeleton = LoadOrCreateSkeletonSmokeAsset(bCreatedAsset);
		if (Skeleton == nullptr)
		{
			return;
		}

		USkeleton* CompatiblePrimary = LoadObject<USkeleton>(nullptr, SkeletonCompatiblePrimaryObjectPath);
		USkeleton* CompatibleSecondary = LoadObject<USkeleton>(nullptr, SkeletonCompatibleSecondaryObjectPath);
		if (CompatiblePrimary == nullptr || CompatibleSecondary == nullptr)
		{
			UE_LOG(
				LogUnrealAssistant,
				Error,
				TEXT("Skeleton smoke asset requires compatible skeleton sources '%s' and '%s'."),
				SkeletonCompatiblePrimaryObjectPath,
				SkeletonCompatibleSecondaryObjectPath);
			return;
		}

		auto EnsureBoneExists = [Skeleton](const TCHAR* BoneName) -> bool
		{
			return Skeleton->GetReferenceSkeleton().FindBoneIndex(FName(BoneName)) != INDEX_NONE;
		};

		if (!EnsureBoneExists(TEXT("root")) || !EnsureBoneExists(TEXT("pelvis")) || !EnsureBoneExists(TEXT("spine_01")))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Skeleton smoke asset '%s' is missing one of the required bones: root / pelvis / spine_01."), SkeletonObjectPath);
			return;
		}

		Skeleton->Modify();
		Skeleton->PreEditChange(nullptr);
		Skeleton->Sockets.Reset();

		auto AddSmokeSocket = [Skeleton](const TCHAR* SocketName, const TCHAR* BoneName, bool bForceAlwaysAnimated, const FVector& Location, const FRotator& Rotation, const FVector& Scale) -> bool
		{
			USkeletalMeshSocket* Socket = NewObject<USkeletalMeshSocket>(Skeleton, FName(SocketName), RF_Transactional);
			if (Socket == nullptr)
			{
				return false;
			}

			Socket->SocketName = FName(SocketName);
			Socket->BoneName = FName(BoneName);
			Socket->bForceAlwaysAnimated = bForceAlwaysAnimated;
			Socket->RelativeLocation = Location;
			Socket->RelativeRotation = Rotation;
			Socket->RelativeScale = Scale;
			Skeleton->Sockets.Add(Socket);
			return true;
		};

		if (!AddSmokeSocket(TEXT("SmokeSocketRoot"), TEXT("root"), false, FVector(10.0f, 20.0f, 30.0f), FRotator(5.0f, 10.0f, 15.0f), FVector(1.0f, 1.0f, 1.0f)))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to allocate Skeleton smoke socket."));
			return;
		}

		TArray<FName> ExistingVirtualBones;
		ExistingVirtualBones.Reserve(Skeleton->GetVirtualBones().Num());
		for (const FVirtualBone& ExistingVirtualBone : Skeleton->GetVirtualBones())
		{
			ExistingVirtualBones.Add(ExistingVirtualBone.VirtualBoneName);
		}
		if (!ExistingVirtualBones.IsEmpty())
		{
			Skeleton->RemoveVirtualBones(ExistingVirtualBones);
		}

		if (!Skeleton->AddNewNamedVirtualBone(TEXT("root"), TEXT("pelvis"), TEXT("VB SmokeRootPelvis")))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to create Skeleton smoke virtual bone 'VB SmokeRootPelvis'."));
			return;
		}

#if WITH_EDITORONLY_DATA
		Skeleton->AnimationNotifies.Reset();
		Skeleton->AnimationNotifies.Add(TEXT("UA_SkeletonSmokeNotifyBaseline"));
#endif
		const TArray<TSoftObjectPtr<USkeleton>> ExistingCompatibleSkeletons = Skeleton->GetCompatibleSkeletons();
		for (const TSoftObjectPtr<USkeleton>& ExistingCompatibleSkeleton : ExistingCompatibleSkeletons)
		{
			Skeleton->RemoveCompatibleSkeleton(ExistingCompatibleSkeleton);
		}
		Skeleton->AddCompatibleSkeleton(CompatiblePrimary);

		Skeleton->PostEditChange();
		Skeleton->MarkPackageDirty();

		TSharedPtr<FJsonObject> SaveResult;
		FUnrealAssistantCommandError SaveError;
		if (!UnrealAssistant::Patching::TrySaveAssetPackage(Skeleton, TEXT("Skeleton smoke asset"), SaveResult, SaveError))
		{
			UE_LOG(LogUnrealAssistant, Error, TEXT("Failed to save Skeleton smoke asset '%s': %s"), SkeletonObjectPath, *SaveError.Message);
			return;
		}

		UE_LOG(
			LogUnrealAssistant,
			Display,
			TEXT("Skeleton smoke asset ready: %s (%s)"),
			SkeletonObjectPath,
			bCreatedAsset ? TEXT("created") : TEXT("updated"));
	}

	FAutoConsoleCommand CreateBehaviorTreeSmokeCommand(
		TEXT("UnrealAssistant.CreateBehaviorTreeSmoke"),
		TEXT("Create or refresh a non-empty BehaviorTree smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureBehaviorTreeSmokeAsset));

	FAutoConsoleCommand CreateCurveLinearColorSmokeCommand(
		TEXT("UnrealAssistant.CreateCurveLinearColorSmoke"),
		TEXT("Create or refresh a CurveLinearColor smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureCurveLinearColorSmokeAsset));

	FAutoConsoleCommand CreateCurveFloatSmokeCommand(
		TEXT("UnrealAssistant.CreateCurveFloatSmoke"),
		TEXT("Create or refresh a CurveFloat smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureCurveFloatSmokeAsset));

	FAutoConsoleCommand CreateControlRigSmokeCommand(
		TEXT("UnrealAssistant.CreateControlRigSmoke"),
		TEXT("Create or refresh a ControlRigBlueprint smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureControlRigSmokeAsset));

	FAutoConsoleCommand CreateWidgetBlueprintSmokeCommand(
		TEXT("UnrealAssistant.CreateWidgetBlueprintSmoke"),
		TEXT("Create or refresh a WidgetBlueprint smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureWidgetBlueprintSmokeAsset));

	FAutoConsoleCommand CreateLevelSequenceSmokeCommand(
		TEXT("UnrealAssistant.CreateLevelSequenceSmoke"),
		TEXT("Create or refresh a LevelSequence smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureLevelSequenceSmokeAsset));

	FAutoConsoleCommand CreateAnimSequenceSmokeCommand(
		TEXT("UnrealAssistant.CreateAnimSequenceSmoke"),
		TEXT("Create or refresh an AnimSequence smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureAnimSequenceSmokeAsset));

	FAutoConsoleCommand CreateAnimMontageSmokeCommand(
		TEXT("UnrealAssistant.CreateAnimMontageSmoke"),
		TEXT("Create or refresh an AnimMontage smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureAnimMontageSmokeAsset));

	FAutoConsoleCommand CreateBlendSpaceSmokeCommand(
		TEXT("UnrealAssistant.CreateBlendSpaceSmoke"),
		TEXT("Create or refresh a BlendSpace smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureBlendSpaceSmokeAsset));

	FAutoConsoleCommand CreateMaterialSmokeCommand(
		TEXT("UnrealAssistant.CreateMaterialSmoke"),
		TEXT("Create or refresh a Material smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureMaterialSmokeAsset));

	FAutoConsoleCommand CreateMaterialFunctionSmokeCommand(
		TEXT("UnrealAssistant.CreateMaterialFunctionSmoke"),
		TEXT("Create or refresh a MaterialFunction smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureMaterialFunctionSmokeAsset));

	FAutoConsoleCommand CreateNiagaraEmitterSmokeCommand(
		TEXT("UnrealAssistant.CreateNiagaraEmitterSmoke"),
		TEXT("Create or refresh a NiagaraEmitter smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureNiagaraEmitterSmokeAsset));

	FAutoConsoleCommand CreateNiagaraSystemSmokeCommand(
		TEXT("UnrealAssistant.CreateNiagaraSystemSmoke"),
		TEXT("Create or refresh a NiagaraSystem smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureNiagaraSystemSmokeAsset));

	FAutoConsoleCommand CreateMaterialParameterCollectionSmokeCommand(
		TEXT("UnrealAssistant.CreateMaterialParameterCollectionSmoke"),
		TEXT("Create or refresh a MaterialParameterCollection smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureMaterialParameterCollectionSmokeAsset));

	FAutoConsoleCommand CreateNiagaraParameterCollectionSmokeCommand(
		TEXT("UnrealAssistant.CreateNiagaraParameterCollectionSmoke"),
		TEXT("Create or refresh a NiagaraParameterCollection smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureNiagaraParameterCollectionSmokeAsset));

	FAutoConsoleCommand CreateStaticMeshSmokeCommand(
		TEXT("UnrealAssistant.CreateStaticMeshSmoke"),
		TEXT("Create or refresh a StaticMesh smoke asset for Layer 1 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureStaticMeshSmokeAsset));

	FAutoConsoleCommand CreateSkeletalMeshSmokeCommand(
		TEXT("UnrealAssistant.CreateSkeletalMeshSmoke"),
		TEXT("Create or refresh a SkeletalMesh smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureSkeletalMeshSmokeAsset));

	FAutoConsoleCommand CreatePhysicsAssetSmokeCommand(
		TEXT("UnrealAssistant.CreatePhysicsAssetSmoke"),
		TEXT("Create or refresh a PhysicsAsset smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigurePhysicsAssetSmokeAsset));

	FAutoConsoleCommand CreateWorldSmokeCommand(
		TEXT("UnrealAssistant.CreateWorldSmoke"),
		TEXT("Create or refresh a World smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureWorldSmokeAsset));

	FAutoConsoleCommand CreateSkeletonSmokeCommand(
		TEXT("UnrealAssistant.CreateSkeletonSmoke"),
		TEXT("Create or refresh a Skeleton smoke asset for Layer 2 validation."),
		FConsoleCommandDelegate::CreateStatic(&ConfigureSkeletonSmokeAsset));
}
