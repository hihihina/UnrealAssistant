#include "Export/UnrealAssistantAssetExporter.h"

#include "Algo/Sort.h"
#include "Algo/Unique.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimCurveTypes.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "Animation/WidgetAnimation.h"
#include "AnimationStateMachineGraph.h"
#include "AnimGraphNode_StateMachineBase.h"
#include "AnimStateAliasNode.h"
#include "AnimStateConduitNode.h"
#include "AnimStateEntryNode.h"
#include "AnimStateNode.h"
#include "AnimStateNodeBase.h"
#include "AnimStateTransitionNode.h"
#include "AssetRegistry/AssetData.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/ActorComponent.h"
#include "Components/BorderSlot.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/GridSlot.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/NamedSlotInterface.h"
#include "Components/OverlaySlot.h"
#include "Components/PanelSlot.h"
#include "Components/PanelWidget.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/ScaleBoxSlot.h"
#include "Components/ScrollBoxSlot.h"
#include "Components/SizeBoxSlot.h"
#include "Components/SlateWrapperTypes.h"
#include "Components/UniformGridSlot.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/Widget.h"
#include "Components/WrapBoxSlot.h"
#include "ControlRigBlueprint.h"
#include "Curves/CurveFloat.h"
#include "Curves/CurveLinearColor.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/DataAsset.h"
#include "Engine/Blueprint.h"
#include "Engine/Font.h"
#include "Engine/Level.h"
#include "Engine/MemberReference.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCollection.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EnhancedActionKeyMapping.h"
#include "GameFramework/Actor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "UObject/UnrealType.h"
#include "InputTriggers.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Event.h"
#include "K2Node_Knot.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_Timeline.h"
#include "K2Node_Variable.h"
#include "LevelSequence.h"
#include "MaterialShaderType.h"
#include "MaterialTypes.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialFunctionMaterialLayer.h"
#include "Materials/MaterialFunctionMaterialLayerBlend.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "MovieScene.h"
#include "MovieSceneFolder.h"
#include "MovieSceneMarkedFrame.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieScenePossessable.h"
#include "MovieSceneSection.h"
#include "MovieSceneSpawnable.h"
#include "MovieSceneTrack.h"
#include "PropertyBag.h"
#include "PropertyBindingPath.h"
#include "Tracks/MovieScenePropertyTrack.h"
#include "Channels/MovieSceneBoolChannel.h"
#include "Channels/MovieSceneByteChannel.h"
#include "Channels/MovieSceneChannelEditorData.h"
#include "Channels/MovieSceneChannelProxy.h"
#include "Channels/MovieSceneDoubleChannel.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "Channels/MovieSceneIntegerChannel.h"
#include "Channels/MovieSceneObjectPathChannel.h"
#include "NiagaraEmitter.h"
#include "NiagaraParameterBinding.h"
#include "NiagaraParameterCollection.h"
#include "NiagaraParameterStore.h"
#include "NiagaraRendererProperties.h"
#include "NiagaraScratchPadContainer.h"
#include "NiagaraScriptSourceBase.h"
#include "NiagaraSimulationStageBase.h"
#include "NiagaraSystem.h"
#include "NiagaraEditorModule.h"
#include "INiagaraEditorTypeUtilities.h"
#include "NiagaraUserRedirectionParameterStore.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/BoxElem.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "PhysicsEngine/ConvexElem.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/SphereElem.h"
#include "PhysicsEngine/SphylElem.h"
#include "PhysicalMaterials/PhysicalMaterialMask.h"
#include "PixelFormat.h"
#include "PlayerMappableKeySettings.h"
#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "RigVMModel/RigVMGraph.h"
#include "RigVMModel/RigVMLink.h"
#include "RigVMModel/RigVMVariableDescription.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rigs/RigHierarchy.h"
#include "Serialization/JsonWriter.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeExecutionTypes.h"
#include "StateTreeState.h"
#include "StructUtils/InstancedStruct.h"
#include "SubobjectData.h"
#include "SubobjectDataHandle.h"
#include "SubobjectDataSubsystem.h"
#include "UObject/PrimaryAssetId.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"
#include "SparseVolumeTexture/SparseVolumeTexture.h"
#include "VT/RuntimeVirtualTexture.h"
#include "WidgetBlueprint.h"

namespace
{
	constexpr const TCHAR* BlueprintAssetClass = TEXT("/Script/Engine.Blueprint");
	constexpr const TCHAR* AnimBlueprintAssetClass = TEXT("/Script/Engine.AnimBlueprint");
	constexpr const TCHAR* AnimMontageAssetClass = TEXT("/Script/Engine.AnimMontage");
	constexpr const TCHAR* ControlRigBlueprintAssetClass = TEXT("/Script/ControlRigDeveloper.ControlRigBlueprint");
	constexpr const TCHAR* AnimSequenceAssetClass = TEXT("/Script/Engine.AnimSequence");
	constexpr const TCHAR* BlendSpaceAssetClass = TEXT("/Script/Engine.BlendSpace");
	constexpr const TCHAR* CurveFloatAssetClass = TEXT("/Script/Engine.CurveFloat");
	constexpr const TCHAR* CurveLinearColorAssetClass = TEXT("/Script/Engine.CurveLinearColor");
	constexpr const TCHAR* BehaviorTreeAssetClass = TEXT("/Script/AIModule.BehaviorTree");
	constexpr const TCHAR* BlackboardDataAssetClass = TEXT("/Script/AIModule.BlackboardData");
	constexpr const TCHAR* StateTreeAssetClass = TEXT("/Script/StateTreeModule.StateTree");
	constexpr const TCHAR* InputActionAssetClass = TEXT("/Script/EnhancedInput.InputAction");
	constexpr const TCHAR* InputMappingContextAssetClass = TEXT("/Script/EnhancedInput.InputMappingContext");
	constexpr const TCHAR* DataAssetAssetClass = TEXT("/Script/Engine.DataAsset");
	constexpr const TCHAR* PrimaryDataAssetAssetClass = TEXT("/Script/Engine.PrimaryDataAsset");
	constexpr const TCHAR* Texture2DAssetClass = TEXT("/Script/Engine.Texture2D");
	constexpr const TCHAR* TextureRenderTarget2DAssetClass = TEXT("/Script/Engine.TextureRenderTarget2D");
	constexpr const TCHAR* MaterialAssetClass = TEXT("/Script/Engine.Material");
	constexpr const TCHAR* MaterialFunctionAssetClass = TEXT("/Script/Engine.MaterialFunction");
	constexpr const TCHAR* MaterialFunctionLayerAssetClass = TEXT("/Script/Engine.MaterialFunctionMaterialLayer");
	constexpr const TCHAR* MaterialFunctionLayerBlendAssetClass = TEXT("/Script/Engine.MaterialFunctionMaterialLayerBlend");
	constexpr const TCHAR* MaterialParameterCollectionAssetClass = TEXT("/Script/Engine.MaterialParameterCollection");
	constexpr const TCHAR* MaterialInstanceAssetClass = TEXT("/Script/Engine.MaterialInstanceConstant");
	constexpr const TCHAR* StaticMeshAssetClass = TEXT("/Script/Engine.StaticMesh");
	constexpr const TCHAR* SkeletalMeshAssetClass = TEXT("/Script/Engine.SkeletalMesh");
	constexpr const TCHAR* SkeletonAssetClass = TEXT("/Script/Engine.Skeleton");
	constexpr const TCHAR* LevelSequenceAssetClass = TEXT("/Script/LevelSequence.LevelSequence");
	constexpr const TCHAR* WorldAssetClass = TEXT("/Script/Engine.World");
	constexpr const TCHAR* PhysicsAssetClass = TEXT("/Script/Engine.PhysicsAsset");
	constexpr const TCHAR* WidgetBlueprintAssetClass = TEXT("/Script/UMGEditor.WidgetBlueprint");
	constexpr const TCHAR* NiagaraEmitterAssetClass = TEXT("/Script/Niagara.NiagaraEmitter");
	constexpr const TCHAR* NiagaraParameterCollectionAssetClass = TEXT("/Script/Niagara.NiagaraParameterCollection");
	constexpr const TCHAR* NiagaraSystemAssetClass = TEXT("/Script/Niagara.NiagaraSystem");

	enum class EUnrealAssistantExportValueType : uint8
	{
		Null,
		Bool,
		Int64,
		Number,
		String,
		StringArray
	};

	struct FUnrealAssistantExportValue
	{
		EUnrealAssistantExportValueType Type = EUnrealAssistantExportValueType::Null;
		bool BoolValue = false;
		int64 Int64Value = 0;
		double NumberValue = 0.0;
		FString StringValue;
		TArray<FString> StringArrayValue;

		static FUnrealAssistantExportValue MakeNull()
		{
			return {};
		}

		static FUnrealAssistantExportValue MakeBool(bool bValue)
		{
			FUnrealAssistantExportValue Value;
			Value.Type = EUnrealAssistantExportValueType::Bool;
			Value.BoolValue = bValue;
			return Value;
		}

		static FUnrealAssistantExportValue MakeInt64(int64 Value)
		{
			FUnrealAssistantExportValue Result;
			Result.Type = EUnrealAssistantExportValueType::Int64;
			Result.Int64Value = Value;
			return Result;
		}

		static FUnrealAssistantExportValue MakeNumber(double Value)
		{
			FUnrealAssistantExportValue Result;
			Result.Type = EUnrealAssistantExportValueType::Number;
			Result.NumberValue = Value;
			return Result;
		}

		static FUnrealAssistantExportValue MakeString(const FString& Value)
		{
			FUnrealAssistantExportValue Result;
			Result.Type = EUnrealAssistantExportValueType::String;
			Result.StringValue = Value;
			return Result;
		}

		static FUnrealAssistantExportValue MakeStringArray(TArray<FString> Values)
		{
			FUnrealAssistantExportValue Result;
			Result.Type = EUnrealAssistantExportValueType::StringArray;
			Result.StringArrayValue = MoveTemp(Values);
			return Result;
		}
	};

	struct FUnrealAssistantBlueprintVariableExport
	{
		FString Name;
		FString Type;
		FUnrealAssistantExportValue DefaultValue;
	};

	struct FUnrealAssistantBlueprintComponentPropertyExport
	{
		FString Name;
		FUnrealAssistantExportValue Value;
	};

	struct FUnrealAssistantBlueprintComponentExport
	{
		FString Id;
		FString DisplayName;
		FString ClassPath;
		FString Origin;
		FString ParentId;
		FString AttachSocket;
		TArray<FString> ChildIds;
		bool bIsSceneComponent = false;
		bool bIsRoot = false;
		bool bCanDelete = false;
		bool bCanReparent = false;
		TArray<FUnrealAssistantBlueprintComponentPropertyExport> Properties;
	};

	struct FUnrealAssistantBlueprintNodeDetailExport
	{
		FString Name;
		FUnrealAssistantExportValue Value;
	};

	struct FUnrealAssistantBlueprintPinLinkExport
	{
		FString NodeId;
		FString PinId;
		FString PinName;
	};

	struct FUnrealAssistantBlueprintPinExport
	{
		FString PinId;
		FString Name;
		FString FriendlyName;
		FString Direction;
		FString TypeCategory;
		FString TypeSubCategory;
		FString TypeSubCategoryObject;
		FString TypeSubCategoryMemberName;
		FString TypeSubCategoryMemberParentClass;
		FString TypeContainer;
		FString ValueCategory;
		FString ValueSubCategory;
		FString ValueSubCategoryObject;
		FString DefaultValue;
		FString DefaultTextValue;
		FString DefaultObject;
		FString AutogeneratedDefaultValue;
		FString Tooltip;
		int32 Index = INDEX_NONE;
		bool bConnected = false;
		bool bHidden = false;
		bool bNotConnectable = false;
		bool bDefaultValueIsReadOnly = false;
		bool bDefaultValueIsIgnored = false;
		bool bAdvancedView = false;
		bool bOrphanedPin = false;
		bool bReference = false;
		bool bConst = false;
		bool bContainer = false;
		bool bExec = false;
		TArray<FUnrealAssistantBlueprintPinLinkExport> LinkedTo;
	};

	struct FUnrealAssistantBlueprintNodeExport
	{
		FString NodeId;
		FString Name;
		FString Title;
		FString ClassPath;
		FString ObjectPath;
		FString NodeGuid;
		FString Tooltip;
		FString Comment;
		FString EnabledState;
		FString AdvancedPinDisplay;
		FString SemanticType;
		FString ErrorMessage;
		FLinearColor CommentColor = FLinearColor::White;
		int32 PositionX = 0;
		int32 PositionY = 0;
		int32 Width = 0;
		int32 Height = 0;
		int32 ErrorType = 0;
		bool bEnabled = false;
		bool bCommentBubbleVisible = false;
		bool bCommentBubblePinned = false;
		bool bCanDuplicateNode = false;
		bool bCanUserDeleteNode = false;
		bool bCanRenameNode = false;
		bool bHasCompilerMessage = false;
		bool bPure = false;
		TArray<FString> SubgraphPaths;
		TArray<FUnrealAssistantBlueprintComponentPropertyExport> Properties;
		TArray<FUnrealAssistantBlueprintNodeDetailExport> Details;
		TArray<FUnrealAssistantBlueprintPinExport> Pins;
	};

	struct FUnrealAssistantBlueprintLinkExport
	{
		FString SourceNodeId;
		FString SourcePinId;
		FString SourcePinName;
		FString TargetNodeId;
		FString TargetPinId;
		FString TargetPinName;
	};

	struct FUnrealAssistantBlueprintGraphExport
	{
		FString Name;
		FString ObjectPath;
		FString GraphClass;
		FString SchemaClass;
		FString GraphGuid;
		FString ParentGraphPath;
		FString OwnerNodeId;
		int32 NodeCount = 0;
		int32 LinkCount = 0;
		int32 SubgraphCount = 0;
		int32 Depth = 0;
		bool bEditable = false;
		bool bAllowDeletion = false;
		bool bAllowRenaming = false;
		TArray<FString> SubgraphPaths;
		TArray<FUnrealAssistantBlueprintNodeExport> Nodes;
		TArray<FUnrealAssistantBlueprintLinkExport> Links;
		TArray<FUnrealAssistantBlueprintGraphExport> Subgraphs;
	};

	struct FUnrealAssistantAnimBlueprintGroupExport
	{
		FString Name;
		FLinearColor Color = FLinearColor::White;
	};

	struct FUnrealAssistantAnimBlueprintAssetOverrideExport
	{
		FString ParentNodeGuid;
		FString AnimationAsset;
		FString AnimationAssetClass;
	};

	struct FUnrealAssistantStringPairExport
	{
		FString Key;
		FString Value;
	};

	struct FUnrealAssistantRigVMVariableExport
	{
		FString Name;
		FString CppType;
		FString CppTypeObject;
		FString DefaultValue;
		FString Category;
	};

	struct FUnrealAssistantRigVMNodeExport
	{
		FString Name;
		FString NodePath;
		FString Title;
		FString ClassPath;
		FString EventName;
		FVector2D Position = FVector2D::ZeroVector;
		FVector2D Size = FVector2D::ZeroVector;
		FLinearColor Color = FLinearColor::White;
		int32 PinCount = 0;
		int32 OrphanedPinCount = 0;
		bool bSelected = false;
		bool bVisibleInUi = false;
		bool bPure = false;
		bool bMutable = false;
	};

	struct FUnrealAssistantRigVMGraphExport
	{
		FString GraphName;
		FString NodePath;
		FString SchemaClass;
		int32 GraphDepth = 0;
		int32 ContainedGraphCount = 0;
		int32 NodeCount = 0;
		int32 LinkCount = 0;
		bool bTopLevel = false;
		bool bRootGraph = false;
		TArray<FString> EventNames;
		TArray<FUnrealAssistantRigVMVariableExport> LocalVariables;
		TArray<FUnrealAssistantRigVMVariableExport> InputArguments;
		TArray<FUnrealAssistantRigVMVariableExport> OutputArguments;
		TArray<FUnrealAssistantRigVMNodeExport> Nodes;
		TArray<FString> Links;
	};

	struct FUnrealAssistantControlRigHierarchyElementExport
	{
		FString Key;
		FString Name;
		FString DisplayName;
		FString Type;
		TArray<FString> ParentKeys;
		TArray<FString> ChildKeys;
		bool bSelected = false;
		bool bProcedural = false;
		bool bHasTransforms = false;
		FTransform LocalTransform = FTransform::Identity;
		FTransform GlobalTransform = FTransform::Identity;
		FTransform InitialLocalTransform = FTransform::Identity;
		FTransform InitialGlobalTransform = FTransform::Identity;
		bool bHasControlData = false;
		FString ControlType;
		FString AnimationType;
		FString ShapeName;
		FString ControlEnum;
		FString PreferredRotationOrder;
		TArray<FString> DrivenControls;
		FString CurrentValue;
		FString InitialValue;
		bool bShapeVisible = false;
		bool bIsTransientControl = false;
		bool bGroupWithParentControl = false;
		bool bRestrictSpaceSwitching = false;
		bool bIsAnimationChannel = false;
		bool bCanDriveControls = false;
		FLinearColor ShapeColor = FLinearColor::White;
		bool bHasCurveValue = false;
		double CurveValue = 0.0;
	};

	struct FUnrealAssistantControlRigModuleExport
	{
		FString Name;
		FString ModulePath;
		FString ParentModule;
		FString ReferencedClass;
		TArray<FUnrealAssistantStringPairExport> Bindings;
	};

	struct FUnrealAssistantControlRigModuleReferenceExport
	{
		FString ModulePath;
		FString ReferencedModuleClass;
	};

	struct FUnrealAssistantControlRigConnectionExport
	{
		FString Connector;
		TArray<FString> Targets;
	};

	struct FUnrealAssistantMontageSectionExport
	{
		FString Name;
		double StartTime = 0.0;
		FString NextSection;
	};

	struct FUnrealAssistantAnimNotifyExport
	{
		FString Name;
		double Time = 0.0;
		double Duration = 0.0;
		bool bHasDuration = false;
		int32 TrackIndex = 0;
		FString TrackName;
		FString Kind = TEXT("named");
		bool bWriteSupported = false;
	};

	struct FUnrealAssistantMeshMaterialSlotExport
	{
		struct FSectionReference
		{
			int32 LodIndex = 0;
			int32 SectionIndex = 0;
		};

		FString SlotName;
		FString ImportedSlotName;
		FString MaterialReference;
		TArray<FSectionReference> Sections;
	};

	struct FUnrealAssistantScalarParameterExport
	{
		FString Name;
		double Value = 0.0;
	};

	struct FUnrealAssistantVectorParameterExport
	{
		FString Name;
		FLinearColor Value = FLinearColor::Transparent;
	};

	struct FUnrealAssistantTextureParameterExport
	{
		FString Name;
		FString Value;
	};

	struct FUnrealAssistantCollectionScalarParameterExport
	{
		int32 ArrayIndex = INDEX_NONE;
		int32 VectorIndex = INDEX_NONE;
		int32 ComponentIndex = INDEX_NONE;
		FString Name;
		FString Id;
		double DefaultValue = 0.0;
	};

	struct FUnrealAssistantCollectionVectorParameterExport
	{
		int32 ArrayIndex = INDEX_NONE;
		int32 VectorIndex = INDEX_NONE;
		int32 ComponentIndex = INDEX_NONE;
		FString Name;
		FString Id;
		FLinearColor DefaultValue = FLinearColor::Transparent;
	};

	struct FUnrealAssistantPhysicsConstraintExport
	{
		FString Name;
		FString ChildBone;
		FString ParentBone;
		bool bDisableCollision = false;
		FString LinearXMotion;
		FString LinearYMotion;
		FString LinearZMotion;
		FString AngularSwing1Motion;
		FString AngularSwing2Motion;
		FString AngularTwistMotion;
	};

	struct FUnrealAssistantStaticMeshSocketExport
	{
		FString Name;
		FVector RelativeLocation = FVector::ZeroVector;
		FRotator RelativeRotation = FRotator::ZeroRotator;
		FVector RelativeScale = FVector::OneVector;
		FString Tag;
	};

	struct FUnrealAssistantSkeletalSocketExport
	{
		FString Name;
		FString BoneName;
		FVector RelativeLocation = FVector::ZeroVector;
		FRotator RelativeRotation = FRotator::ZeroRotator;
		FVector RelativeScale = FVector::OneVector;
		bool bForceAlwaysAnimated = false;
	};

	struct FUnrealAssistantSkeletonBoneExport
	{
		FString Name;
		FString ParentName;
	};

	struct FUnrealAssistantVirtualBoneExport
	{
		FString Name;
		FString SourceBone;
		FString TargetBone;
	};

	struct FUnrealAssistantStaticMeshLodExport
	{
		int32 Index = 0;
		int32 SectionCount = 0;
		int32 VertexCount = 0;
		int32 TriangleCount = 0;
		int32 TexCoordCount = 0;
	};

	struct FUnrealAssistantStaticMeshCollisionSphereExport
	{
		FVector Center = FVector::ZeroVector;
		double Radius = 0.0;
	};

	struct FUnrealAssistantStaticMeshCollisionBoxExport
	{
		FVector Center = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
	};

	struct FUnrealAssistantStaticMeshCollisionCapsuleExport
	{
		FVector Center = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		double Radius = 0.0;
		double Length = 0.0;
	};

	struct FUnrealAssistantStaticMeshCollisionConvexExport
	{
		FTransform Transform = FTransform::Identity;
		TArray<FVector> VertexData;
		TArray<int32> IndexData;
	};

	struct FUnrealAssistantStaticMeshCollisionExport
	{
		bool bHasBodySetup = false;
		FString SimplePhysicalMaterial;
		bool bDoubleSidedGeometry = false;
		TArray<FUnrealAssistantStaticMeshCollisionSphereExport> Spheres;
		TArray<FUnrealAssistantStaticMeshCollisionBoxExport> Boxes;
		TArray<FUnrealAssistantStaticMeshCollisionCapsuleExport> Capsules;
		TArray<FUnrealAssistantStaticMeshCollisionConvexExport> Convexes;
	};

	struct FUnrealAssistantSkeletalMeshLodExport
	{
		int32 Index = 0;
		int32 SectionCount = 0;
		double ScreenSize = 0.0;
	};

	struct FUnrealAssistantCurveExport
	{
		FString Name;
		FString Type;
	};

	struct FUnrealAssistantAnimAttributeExport
	{
		FString Identifier;
		FString BoneName;
		FString Type;
	};

	struct FUnrealAssistantPhysicsBodyExport
	{
		FString Name;
		bool bConsiderForBounds = false;
		bool bDoubleSidedGeometry = false;
		FString SimplePhysicalMaterial;
		int32 SphereCount = 0;
		int32 BoxCount = 0;
		int32 CapsuleCount = 0;
		int32 ConvexCount = 0;
	};

	struct FUnrealAssistantWorldStreamingLevelExport
	{
		FString PackageName;
		bool bShouldBeLoaded = false;
		bool bShouldBeVisible = false;
		bool bShouldBeVisibleInEditor = false;
		FTransform Transform = FTransform::Identity;
	};

	struct FUnrealAssistantNiagaraParameterExport
	{
		FString Name;
		FString Type;
		FString TypeName;
		FString ValueFormat;
		bool bWriteSupported = false;
		FString Value;
	};

	struct FUnrealAssistantMaterialParameterExport
	{
		FString ParameterInfo;
		FString Name;
		FString Association;
		int32 AssociationIndex = INDEX_NONE;
		FMaterialParameterMetadata Metadata;
	};

	struct FUnrealAssistantMaterialParameterGroupExport
	{
		FString Name;
		int32 SortPriority = 0;
	};

	struct FUnrealAssistantMaterialFunctionParameterExport
	{
		FString ExpressionId;
		FString ObjectName;
		FString ObjectPath;
		FString Class;
		FString Caption;
		FString Name;
		bool bHasMetadata = false;
		FMaterialParameterMetadata Metadata;
	};

	template <typename EnumType>
	FString GetEnumValueName(EnumType Value)
	{
		if (const UEnum* Enum = StaticEnum<EnumType>())
		{
			return Enum->GetNameStringByValue(static_cast<int64>(Value));
		}

		return LexToString(static_cast<int64>(Value));
	}

	TArray<FString> MakeStandardExportModes()
	{
		return {
			UnrealAssistant::Protocol::MetadataOnlyExportMode,
			UnrealAssistant::Protocol::EditableViewExportMode,
			UnrealAssistant::Protocol::BridgeFullExportMode
		};
	}

	FString GetClassShortNameFromPathString(const FString& ClassPath)
	{
		FString Left;
		FString Right;
		if (ClassPath.Split(TEXT("."), &Left, &Right, ESearchCase::CaseSensitive, ESearchDir::FromEnd) && !Right.IsEmpty())
		{
			return Right;
		}

		return ClassPath.IsEmpty() ? TEXT("Asset") : ClassPath;
	}

	TArray<FString> MakeStringArray(std::initializer_list<const TCHAR*> Values)
	{
		TArray<FString> Result;
		Result.Reserve(static_cast<int32>(Values.size()));
		for (const TCHAR* Value : Values)
		{
			if (Value != nullptr && *Value != TEXT('\0'))
			{
				Result.Add(Value);
			}
		}

		return Result;
	}

	FUnrealAssistantWriteLayerDescriptor MakeLayerDescriptor(
		const int32 LayerIndex,
		const TCHAR* LayerId,
		const TCHAR* DisplayName,
		const TCHAR* Status,
		const TCHAR* RoutingMode,
		const TCHAR* AuditMode,
		const TCHAR* RollbackMode,
		std::initializer_list<const TCHAR*> ScopeItems,
		std::initializer_list<const TCHAR*> DeclaredRoutePatterns,
		std::initializer_list<const TCHAR*> ActiveRoutePatterns,
		const TCHAR* Notes = TEXT(""))
	{
		FUnrealAssistantWriteLayerDescriptor Descriptor;
		Descriptor.LayerIndex = LayerIndex;
		Descriptor.LayerId = LayerId;
		Descriptor.DisplayName = DisplayName;
		Descriptor.Status = Status;
		Descriptor.RoutingMode = RoutingMode;
		Descriptor.AuditMode = AuditMode;
		Descriptor.RollbackMode = RollbackMode;
		Descriptor.ScopeItems = MakeStringArray(ScopeItems);
		Descriptor.DeclaredRoutePatterns = MakeStringArray(DeclaredRoutePatterns);
		Descriptor.ActiveRoutePatterns = MakeStringArray(ActiveRoutePatterns);
		Descriptor.Notes = Notes;
		return Descriptor;
	}

	FUnrealAssistantWriteLayerDescriptor MakeLayerOneDescriptor(
		const TCHAR* Status,
		std::initializer_list<const TCHAR*> ScopeItems,
		std::initializer_list<const TCHAR*> DeclaredRoutePatterns,
		std::initializer_list<const TCHAR*> ActiveRoutePatterns,
		const TCHAR* Notes = TEXT(""))
	{
		return MakeLayerDescriptor(
			1,
			TEXT("layer_1"),
			TEXT("Editable Property Layer"),
			Status,
			TEXT("generic_property"),
			TEXT("field_snapshot"),
			TEXT("field_inverse_patch"),
			ScopeItems,
			DeclaredRoutePatterns,
			ActiveRoutePatterns,
			Notes);
	}

	FUnrealAssistantWriteLayerDescriptor MakeLayerTwoDescriptor(
		const TCHAR* Status,
		std::initializer_list<const TCHAR*> ScopeItems,
		std::initializer_list<const TCHAR*> DeclaredRoutePatterns,
		std::initializer_list<const TCHAR*> ActiveRoutePatterns,
		const TCHAR* Notes = TEXT(""))
	{
		return MakeLayerDescriptor(
			2,
			TEXT("layer_2"),
			TEXT("Structural Topology Layer"),
			Status,
			TEXT("structural_writer"),
			TEXT("structural_snapshot"),
			TEXT("structural_snapshot_restore"),
			ScopeItems,
			DeclaredRoutePatterns,
			ActiveRoutePatterns,
			Notes);
	}

	FUnrealAssistantWriteLayerDescriptor MakeLayerTwoNotApplicableDescriptor(const TCHAR* Notes = TEXT(""))
	{
		return MakeLayerDescriptor(
			2,
			TEXT("layer_2"),
			TEXT("Structural Topology Layer"),
			TEXT("not_applicable"),
			TEXT("not_applicable"),
			TEXT("not_applicable"),
			TEXT("not_applicable"),
			{},
			{},
			{},
			Notes);
	}

	FUnrealAssistantWriteLayerDescriptor MakeLayerThreeDescriptor(
		std::initializer_list<const TCHAR*> ScopeItems,
		const TCHAR* Notes = TEXT(""))
	{
		return MakeLayerDescriptor(
			3,
			TEXT("layer_3"),
			TEXT("Derived And Runtime Layer"),
			TEXT("blocked"),
			TEXT("hard_blocked"),
			TEXT("not_writable"),
			TEXT("not_writable"),
			ScopeItems,
			{},
			{},
			Notes);
	}

	TArray<FString> MakeGlobalLayerThreeHardBlockedScopes()
	{
		return MakeStringArray({
			TEXT("import source files and rebuild chains"),
			TEXT("BulkData"),
			TEXT("cook and platform-derived caches"),
			TEXT("compiled artifacts"),
			TEXT("GeneratedClass"),
			TEXT("ShaderMap / VM bytecode / compressed animation data"),
			TEXT("GPU resources / RenderData / platform texture data"),
			TEXT("raw geometry / skin weights / source skeleton rebuild zones"),
			TEXT("runtime caches / instance memory / transient editor caches"),
			TEXT("package identity / object identity / class generation chain internals")
		});
	}

	FUnrealAssistantThreeLayerModel MakeThreeLayerModel(
		const TCHAR* Status,
		const bool bHasIndependentStructureLayer,
		std::initializer_list<FUnrealAssistantWriteLayerDescriptor> Layers,
		const TCHAR* Notes = TEXT(""))
	{
		FUnrealAssistantThreeLayerModel Model;
		Model.bIsInitialized = true;
		Model.bHasIndependentStructureLayer = bHasIndependentStructureLayer;
		Model.Status = Status;
		Model.Notes = Notes;
		Model.GlobalHardBlockedScopes = MakeGlobalLayerThreeHardBlockedScopes();
		Model.Layers.Reserve(static_cast<int32>(Layers.size()));
		for (const FUnrealAssistantWriteLayerDescriptor& Layer : Layers)
		{
			Model.Layers.Add(Layer);
		}
		return Model;
	}

	FUnrealAssistantThreeLayerModel MakeBlueprintThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("partial"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("partial"),
					{
						TEXT("/defaults reflected class defaults"),
						TEXT("variable default values"),
						TEXT("existing component instance properties"),
						TEXT("class configuration metadata")
					},
					{
						TEXT("/defaults/<field>"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/components/<component>/properties/<field>"),
						TEXT("/graphs/.../nodes/<node>/properties/<field>")
					},
					{
						TEXT("/defaults/<field>"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/components/<component>/properties/<field>"),
						TEXT("/graphs/.../nodes/<node>/properties/<field>")
					},
					TEXT("Blueprint Layer 1 now has live routes for defaults, variable defaults, existing component properties, and existing graph-node reflected properties.")
				),
				MakeLayerTwoDescriptor(
					TEXT("partial"),
					{
						TEXT("variable declaration add/remove/update"),
						TEXT("component add/remove/attach structure"),
						TEXT("function/event/macro graph nodes and links"),
						TEXT("interface declaration collections"),
						TEXT("component tree topology")
					},
					{
						TEXT("/variables"),
						TEXT("/components"),
						TEXT("/graphs/<graph_family>/<graph_name_or_guid>/...")
					},
					{
						TEXT("/variables/<variable>"),
						TEXT("/components/<component>"),
						TEXT("/components/<component>/attachment"),
						TEXT("/graphs/<graph_family>/<graph_name_or_guid>/...")
					},
					TEXT("Graph topology patches, Blueprint variable-declaration routes, and Blueprint component add/remove/attachment routes are live. Interface declaration structure remains declared-only.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("GeneratedClass"),
						TEXT("compiled bytecode"),
						TEXT("node reconstruction caches"),
						TEXT("member reference repair caches"),
						TEXT("package and object identity internals")
					})
			},
			TEXT("Blueprint now has executable Layer 1 routes for defaults, variables, components, and existing graph-node reflected properties. Layer 2 currently has live graph topology patches, Blueprint variable-declaration add/remove routes, and Blueprint component add/remove/attachment routes.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeAnimBlueprintThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("partial"),
					{
						TEXT("reflected default values"),
						TEXT("variable default values"),
						TEXT("existing animation node exposed parameters"),
						TEXT("existing animation group and asset override values"),
						TEXT("safe values on existing states or transitions")
					},
					{
						TEXT("/defaults/<field>"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/animation/groups/<group>/color"),
						TEXT("/animation/asset_overrides/<entry>/animation_asset"),
						TEXT("/graphs/.../nodes/<node>/properties/<field>")
					},
					{
						TEXT("/defaults/preview_mesh"),
						TEXT("/defaults/preview_animation_blueprint"),
						TEXT("/defaults/preview_animation_blueprint_application_method"),
						TEXT("/defaults/preview_animation_blueprint_tag"),
						TEXT("/defaults/use_multi_threaded_animation_update"),
						TEXT("/defaults/warn_about_blueprint_usage"),
						TEXT("/defaults/enable_linked_anim_layer_instance_sharing"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/animation/groups/<group>/color"),
						TEXT("/animation/asset_overrides/<entry>/animation_asset"),
						TEXT("/graphs/.../nodes/<node>/properties/<field>")
					},
					TEXT("AnimBlueprint Layer 1 now has live routes for selected safe defaults, variable defaults, existing animation-group color and asset-override asset fields, and existing graph-node reflected properties. target_skeleton/is_template still remain declaration-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("AnimGraph topology"),
						TEXT("state machines, states, transitions, and entry routing"),
						TEXT("animation node link structure"),
						TEXT("slot routing"),
						TEXT("nested animation subgraphs"),
						TEXT("animation group and asset override structure")
					},
					{
						TEXT("/graphs/<graph_family>/<graph_name_or_guid>/..."),
						TEXT("/animation/groups/<group>"),
						TEXT("/animation/asset_overrides/<entry>")
					},
					{
						TEXT("/graphs/<graph_family>/<graph_name_or_guid>/..."),
						TEXT("/animation/groups/<group>"),
						TEXT("/animation/asset_overrides/<entry>")
					},
					TEXT("AnimGraph structural patches are live through the shared Blueprint graph writer. Animation-group and asset-override structure writers are now live for item-level add, replace, and remove operations.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("compiled animation class layout"),
						TEXT("runtime animation node caches"),
						TEXT("generated class and compile artifacts")
					})
			},
			TEXT("AnimBlueprint now has executable Layer 1 routes for selected safe defaults, variables, group-color and asset-override asset fields, plus existing graph-node reflected properties. Layer 2 is live for AnimGraph topology and animation-group/asset-override item structure, while target_skeleton/is_template remain declaration-only.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeWidgetBlueprintThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("existing widget properties"),
						TEXT("existing slot layout properties"),
						TEXT("selected safe widget blueprint defaults"),
						TEXT("widget variable default values"),
						TEXT("safe editor-facing widget settings")
					},
					{
						TEXT("/defaults/palette_category"),
						TEXT("/defaults/can_call_initialized_without_player_context"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/widget_tree/widgets/<widget>/properties/..."),
						TEXT("/widget_tree/widgets/<widget>/slot/properties/...")
					},
					{
						TEXT("/defaults/palette_category"),
						TEXT("/defaults/can_call_initialized_without_player_context"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/widget_tree/widgets/<widget>/properties/..."),
						TEXT("/widget_tree/widgets/<widget>/slot/properties/...")
					},
					TEXT("WidgetBlueprint now has executable Layer 1 routes for the selected safe defaults palette_category/can_call_initialized_without_player_context, widget variable default values, existing widget property chains, and existing slot layout property chains. Leaf fields inside exported struct properties remain writable through their reflected child paths.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("widget tree add/remove/reparent/reorder"),
						TEXT("widget blueprint graph structure")
					},
					{
						TEXT("/widget_tree"),
						TEXT("/graphs"),
						TEXT("/graphs/<graph_family>/<graph_name_or_guid>/...")
					},
					{
						TEXT("/widget_tree"),
						TEXT("/graphs/<graph_family>/<graph_name_or_guid>/...")
					},
					TEXT("WidgetBlueprint now has a live exact /widget_tree structure writer plus live graph topology patches through the shared Blueprint graph writer. bindings and animations remain deep export-only summaries outside the current patch contract because their reconstruction rules are not canonical enough yet.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("generated class template tree caches"),
						TEXT("binding compilation caches"),
						TEXT("runtime Slate data")
					})
			},
			TEXT("WidgetBlueprint keeps Layer 1 fully active, and Layer 2 now executes exact /widget_tree plus /graphs/... routes. bindings and animations remain export-only summaries outside the current patch contract.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeControlRigBlueprintThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("preview mesh and editor defaults"),
						TEXT("member variable default values"),
						TEXT("existing hierarchy transform values"),
						TEXT("existing control display settings"),
						TEXT("existing control value strings"),
						TEXT("existing curve values")
					},
					{
						TEXT("/defaults/preview_mesh"),
						TEXT("/defaults/item_type_display_name"),
						TEXT("/defaults/custom_thumbnail"),
						TEXT("/defaults/runtime_settings/<field>"),
						TEXT("/defaults/compile_settings/<field>"),
						TEXT("/defaults/graph_display_settings/<field>"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/hierarchy/elements/<element>/local_transform"),
						TEXT("/hierarchy/elements/<element>/global_transform"),
						TEXT("/hierarchy/elements/<element>/initial_local_transform"),
						TEXT("/hierarchy/elements/<element>/initial_global_transform"),
						TEXT("/hierarchy/elements/<element>/control/<field>"),
						TEXT("/hierarchy/elements/<element>/curve_value")
					},
					{
						TEXT("/defaults/preview_mesh"),
						TEXT("/defaults/item_type_display_name"),
						TEXT("/defaults/custom_thumbnail"),
						TEXT("/defaults/runtime_settings/<field>"),
						TEXT("/defaults/compile_settings/<field>"),
						TEXT("/defaults/graph_display_settings/<field>"),
						TEXT("/variables/<variable>/default_value"),
						TEXT("/hierarchy/elements/<element>/local_transform"),
						TEXT("/hierarchy/elements/<element>/global_transform"),
						TEXT("/hierarchy/elements/<element>/initial_local_transform"),
						TEXT("/hierarchy/elements/<element>/initial_global_transform"),
						TEXT("/hierarchy/elements/<element>/control/<field>"),
						TEXT("/hierarchy/elements/<element>/curve_value")
					},
					TEXT("ControlRigBlueprint now has a live Layer 1 writer for safe defaults, member-variable default values, and existing hierarchy element value routes. Structural hierarchy replacement and module references execute in Layer 2.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("hierarchy element add/remove/update"),
						TEXT("control, space, and null relationships"),
						TEXT("module reference trees")
					},
					{
						TEXT("/hierarchy/elements"),
						TEXT("/modules/references")
					},
					{
						TEXT("/hierarchy/elements"),
						TEXT("/modules/references")
					},
					TEXT("ControlRig Layer 2 now executes exact /hierarchy/elements and exact /modules/references structure replacements. RigVM graph summaries remain export-only because the current graph export is not canonical enough for safe reconstruction.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("RigVM compiled bytecode"),
						TEXT("execution cache"),
						TEXT("runtime VM memory layout"),
						TEXT("generated class internals")
					})
			},
			TEXT("ControlRigBlueprint now has executable Layer 1 defaults, variable, and hierarchy-value routes plus Layer 2 exact /hierarchy/elements and /modules/references structure writers. RigVM graph summaries remain read-only export data outside the current patch contract.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeAnimMontageThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("play rate"),
						TEXT("blend in and blend out settings"),
						TEXT("auto blend out toggle")
					},
					{
						TEXT("/defaults/rate_scale"),
						TEXT("/defaults/enable_auto_blend_out"),
						TEXT("/defaults/blend_in/blend_time"),
						TEXT("/defaults/blend_out/blend_time"),
						TEXT("/defaults/<field>")
					},
					{
						TEXT("/defaults/rate_scale"),
						TEXT("/defaults/enable_auto_blend_out"),
						TEXT("/defaults/blend_in/blend_time"),
						TEXT("/defaults/blend_out/blend_time")
					},
					TEXT("AnimMontage now has a live layer-1 writer for safe playback and blend defaults. exact /sections now executes in Layer 2, while notify arrangement remains export-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("partial"),
					{
						TEXT("sections"),
						TEXT("section jump relations"),
						TEXT("section ordering"),
						TEXT("notify and notify-state arrangement summaries")
					},
					{
						TEXT("/sections")
					},
					{
						TEXT("/sections")
					},
					TEXT("AnimMontage now has an exact Layer 2 writer for /sections. notify arrangement remains export-only because notify identity and notify-state reconstruction are not canonical enough yet.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("compressed animation data"),
						TEXT("raw track BulkData"),
						TEXT("imported source animation data")
					})
			},
			TEXT("AnimMontage now has executable layer-1 defaults routes plus an exact Layer 2 /sections writer. notify arrangement remains export-only.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeAnimSequenceThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("play rate"),
						TEXT("interpolation mode"),
						TEXT("retarget source"),
						TEXT("additive configuration"),
						TEXT("root motion configuration"),
						TEXT("general sequence settings")
					},
					{
						TEXT("/defaults/rate_scale"),
						TEXT("/defaults/interpolation"),
						TEXT("/defaults/retarget_source"),
						TEXT("/additive/type"),
						TEXT("/additive/ref_pose_type"),
						TEXT("/additive/ref_frame_index"),
						TEXT("/additive/ref_pose_sequence"),
						TEXT("/root_motion/enable_root_motion"),
						TEXT("/root_motion/root_motion_root_lock"),
						TEXT("/root_motion/force_root_lock"),
						TEXT("/root_motion/use_normalized_root_motion_scale"),
						TEXT("/defaults/<field>"),
						TEXT("/additive/<field>"),
						TEXT("/root_motion/<field>")
					},
					{
						TEXT("/defaults/rate_scale"),
						TEXT("/defaults/interpolation"),
						TEXT("/defaults/retarget_source"),
						TEXT("/additive/type"),
						TEXT("/additive/ref_pose_type"),
						TEXT("/additive/ref_frame_index"),
						TEXT("/additive/ref_pose_sequence"),
						TEXT("/root_motion/enable_root_motion"),
						TEXT("/root_motion/root_motion_root_lock"),
						TEXT("/root_motion/force_root_lock"),
						TEXT("/root_motion/use_normalized_root_motion_scale")
					},
					TEXT("AnimSequence now has a live layer-1 writer for defaults, additive configuration, and root motion configuration. exact /notifies now executes in Layer 2 for named point notifies, while sync markers, curves, and attribute tracks remain declaration-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("partial"),
					{
						TEXT("notify and notify-state collections"),
						TEXT("sync marker collections"),
						TEXT("attribute tracks"),
						TEXT("curve keys"),
						TEXT("property-entry arrangement")
					},
					{
						TEXT("/notifies"),
						TEXT("/sync_markers"),
						TEXT("/curves"),
						TEXT("/attribute_tracks")
					},
					{
						TEXT("/notifies")
					},
					TEXT("AnimSequence now has an exact Layer 2 writer for /notifies on named point notifies. notify object/state payloads, sync markers, curves, and attribute tracks remain declaration-only.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("raw bone tracks"),
						TEXT("compressed tracks"),
						TEXT("imported source data"),
						TEXT("platform-derived animation caches")
					})
			},
			TEXT("AnimSequence now has executable layer-1 defaults/additive/root-motion routes plus an exact Layer 2 /notifies writer for named point notifies. sync markers, curves, and attribute tracks remain declaration-only.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeBlendSpaceThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("axis settings"),
						TEXT("interpolation speed"),
						TEXT("loop configuration"),
						TEXT("marker sync configuration"),
						TEXT("general descriptive fields")
					},
					{
						TEXT("/defaults/loop"),
						TEXT("/defaults/allow_marker_based_sync"),
						TEXT("/defaults/target_weight_interpolation_speed_per_sec"),
						TEXT("/axis_settings/axis_x/name"),
						TEXT("/axis_settings/axis_x/min"),
						TEXT("/axis_settings/axis_x/max"),
						TEXT("/axis_settings/axis_x/grid_num"),
						TEXT("/axis_settings/axis_x/wrap_input"),
						TEXT("/axis_settings/axis_y/name"),
						TEXT("/axis_settings/axis_y/min"),
						TEXT("/axis_settings/axis_y/max"),
						TEXT("/axis_settings/axis_y/grid_num"),
						TEXT("/axis_settings/axis_y/wrap_input"),
						TEXT("/defaults/<field>"),
						TEXT("/axis_settings/<axis>/<field>")
					},
					{
						TEXT("/defaults/loop"),
						TEXT("/defaults/allow_marker_based_sync"),
						TEXT("/defaults/target_weight_interpolation_speed_per_sec"),
						TEXT("/axis_settings/axis_x/name"),
						TEXT("/axis_settings/axis_x/min"),
						TEXT("/axis_settings/axis_x/max"),
						TEXT("/axis_settings/axis_x/grid_num"),
						TEXT("/axis_settings/axis_x/wrap_input"),
						TEXT("/axis_settings/axis_y/name"),
						TEXT("/axis_settings/axis_y/min"),
						TEXT("/axis_settings/axis_y/max"),
						TEXT("/axis_settings/axis_y/grid_num"),
						TEXT("/axis_settings/axis_y/wrap_input")
					},
					TEXT("BlendSpace now has a live layer-1 writer for defaults and axis settings. Exact /samples is the active Layer 2 structural route.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("sample collections"),
						TEXT("sample coordinates"),
						TEXT("sample animation references"),
						TEXT("sample add/remove/update"),
						TEXT("sample layout structure")
					},
					{
						TEXT("/samples")
					},
					{
						TEXT("/samples")
					},
					TEXT("BlendSpace now supports exact /samples full-array replacement for sample animation references, coordinates, and rate scales. Send it separately from Layer 1 defaults/axis routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("triangulation cache"),
						TEXT("derived analysis cache"),
						TEXT("import source data")
					})
			},
			TEXT("BlendSpace now has executable Layer 1 defaults/axis routes plus an exact Layer 2 /samples writer.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeSkeletonThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("existing skeleton socket properties")
					},
					{
						TEXT("/sockets/<socket>/bone_name"),
						TEXT("/sockets/<socket>/force_always_animated"),
						TEXT("/sockets/<socket>/relative_transform/location"),
						TEXT("/sockets/<socket>/relative_transform/rotation"),
						TEXT("/sockets/<socket>/relative_transform/scale")
					},
					{
						TEXT("/sockets/<socket>/bone_name"),
						TEXT("/sockets/<socket>/force_always_animated"),
						TEXT("/sockets/<socket>/relative_transform/location"),
						TEXT("/sockets/<socket>/relative_transform/rotation"),
						TEXT("/sockets/<socket>/relative_transform/scale")
					},
					TEXT("Skeleton now has an executable Layer 1 writer for exported socket fields. Send exact collection replacements separately.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("socket collections"),
						TEXT("virtual bone collections"),
						TEXT("notify definition collections"),
						TEXT("compatible skeleton collections")
					},
					{
						TEXT("/sockets"),
						TEXT("/virtual_bones"),
						TEXT("/animation_notifies"),
						TEXT("/compatible_skeletons")
					},
					{
						TEXT("/sockets"),
						TEXT("/virtual_bones"),
						TEXT("/animation_notifies"),
						TEXT("/compatible_skeletons")
					},
					TEXT("Skeleton now supports exact /sockets, /virtual_bones, /animation_notifies, and /compatible_skeletons full-array replacement. Send them separately from Layer 1 /sockets/<socket>/... routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("reference skeleton raw topology"),
						TEXT("bone import source"),
						TEXT("irreversible skeleton rebuild regions")
					})
			},
			TEXT("Skeleton now has active Layer 1 socket routes plus exact Layer 2 collection writers.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeMaterialThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("material domain"),
						TEXT("blend mode"),
						TEXT("two-sided flag"),
						TEXT("usage flags"),
						TEXT("existing expression scalar properties"),
						TEXT("root input constant values")
					},
					{
						TEXT("/defaults/<field>"),
						TEXT("/usage/<flag>"),
						TEXT("/graph/root_inputs/<input>/constant"),
						TEXT("/graph/expressions/<expression>/properties/<field>")
					},
					{
						TEXT("/defaults/<field>"),
						TEXT("/usage/<flag>"),
						TEXT("/graph/root_inputs/<input>/constant"),
						TEXT("/graph/expressions/<expression>/properties/<field>")
					},
					TEXT("Material now has a live layer-1 writer for safe defaults, usage flags, constant-capable root inputs, and existing reflected expression properties. Parameter collections and graph topology remain outside layer 1.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("comment blocks")
					},
					{
						TEXT("/graph/comments")
					},
					{
						TEXT("/graph/comments")
					},
					TEXT("Material now has an exact Layer 2 /graph/comments writer that replaces the full exported comment block. Expression topology, graph links, function-call topology, and parameter-node collections remain export-only summaries and must not be treated as active patch routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("ShaderMap"),
						TEXT("compiled HLSL and bytecode"),
						TEXT("uniform expression cache"),
						TEXT("platform-derived resources")
					})
			},
			TEXT("Material now has executable layer-1 defaults, usage, root-input constant, and expression-property routes plus an exact Layer 2 /graph/comments writer.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeMaterialFunctionThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("selected safe function defaults"),
						TEXT("existing expression properties"),
						TEXT("existing input and output node reflected properties")
					},
					{
						TEXT("/defaults/<field>"),
						TEXT("/interface/inputs/<input>/properties/<field>"),
						TEXT("/interface/outputs/<output>/properties/<field>"),
						TEXT("/graph/expressions/<expression>/properties/<field>")
					},
					{
						TEXT("/defaults/<field>"),
						TEXT("/interface/inputs/<input>/properties/<field>"),
						TEXT("/interface/outputs/<output>/properties/<field>"),
						TEXT("/graph/expressions/<expression>/properties/<field>")
					},
					TEXT("MaterialFunction now has a live layer-1 writer for selected safe defaults, existing interface-node reflected properties, and existing graph-expression reflected properties. Parameter summaries and graph topology remain outside layer 1.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("comment blocks")
					},
					{
						TEXT("/graph/comments")
					},
					{
						TEXT("/graph/comments")
					},
					TEXT("MaterialFunction now has an exact Layer 2 /graph/comments writer that replaces the full exported comment block. Parameter summaries, interface definition collections, expression topology, and function-call topology remain export-only summaries and must not be treated as active patch routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("compile cache"),
						TEXT("shader derived cache")
					})
			},
			TEXT("MaterialFunction now has executable layer-1 defaults, interface-property, and graph-expression-property routes plus an exact Layer 2 /graph/comments writer.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeMaterialInstanceThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			false,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("parent material reference"),
						TEXT("scalar, vector, and texture parameter overrides"),
						TEXT("base property overrides")
					},
					{
						TEXT("/parent/asset_path"),
						TEXT("/base_property_overrides/<field>"),
						TEXT("/base_property_overrides/<group>/<field>"),
						TEXT("/parameter_overrides/<parameter_type>/<parameter>/value")
					},
					{
						TEXT("/parent/asset_path"),
						TEXT("/base_property_overrides/<field>"),
						TEXT("/base_property_overrides/<group>/<field>"),
						TEXT("/parameter_overrides/<parameter_type>/<parameter>/value")
					},
					TEXT("MaterialInstance now has a live property-layer writer for parent routing, base property overrides, and uniform parameter override values.")
				),
				MakeLayerTwoNotApplicableDescriptor(TEXT("MaterialInstance does not have an independent structural layer; parameter override collections are handled as safe layer-1 set operations.")),
				MakeLayerThreeDescriptor(
					{
						TEXT("compiled shader variants"),
						TEXT("static permutation cache"),
						TEXT("platform-derived rendering resources")
					})
			},
			TEXT("MaterialInstance now has an executable layer-1 writer and explicitly declares that it has no independent layer-2 structure.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeMaterialParameterCollectionThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("existing scalar parameter default values"),
						TEXT("existing vector parameter default values")
					},
					{
						TEXT("/parameters/scalar/<parameter>/default_value"),
						TEXT("/parameters/vector/<parameter>/default_value")
					},
					{
						TEXT("/parameters/scalar/<parameter>/default_value"),
						TEXT("/parameters/vector/<parameter>/default_value")
					},
					TEXT("MaterialParameterCollection now has a live layer-1 writer for existing scalar and vector parameter default values. defaults fields such as state_id, total_parameter_count, total_vector_storage, and has_valid_uniform_buffer_struct remain export-driven summaries, while parameter add/remove/rename/reorder operations stay in Layer 2.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("parameter definition add/remove/update"),
						TEXT("parameter rename"),
						TEXT("parameter ordering and namespace structure")
					},
					{
						TEXT("/parameters")
					},
					{
						TEXT("/parameters")
					},
					TEXT("MaterialParameterCollection now has an exact Layer 2 /parameters writer that replaces the full exported scalar/vector parameter-definition block. Do not mix exact /parameters with Layer 1 /parameters/scalar|vector/<parameter>/default_value routes in the same request.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("runtime instance buffers"),
						TEXT("compiled parameter layout cache")
					})
			},
			TEXT("MaterialParameterCollection now has executable layer-1 default_value routes plus an exact Layer 2 /parameters writer for scalar/vector parameter-definition structure edits.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeTexture2DThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			false,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("sRGB"),
						TEXT("compression settings"),
						TEXT("LOD group"),
						TEXT("filter"),
						TEXT("addressing"),
						TEXT("adjustment parameters"),
						TEXT("streaming-related editor configuration")
					},
					{
						TEXT("/defaults/srgb"),
						TEXT("/defaults/lod_group"),
						TEXT("/defaults/lod_bias"),
						TEXT("/defaults/virtual_texture_streaming"),
						TEXT("/compression/settings"),
						TEXT("/compression/no_alpha"),
						TEXT("/compression/y_co_cg"),
						TEXT("/compression/lossy_compression_amount"),
						TEXT("/sampling/filter"),
						TEXT("/sampling/mip_gen_settings"),
						TEXT("/sampling/address_x"),
						TEXT("/sampling/address_y")
					},
					{
						TEXT("/defaults/srgb"),
						TEXT("/defaults/lod_group"),
						TEXT("/defaults/lod_bias"),
						TEXT("/defaults/virtual_texture_streaming"),
						TEXT("/compression/settings"),
						TEXT("/compression/no_alpha"),
						TEXT("/compression/y_co_cg"),
						TEXT("/compression/lossy_compression_amount"),
						TEXT("/sampling/filter"),
						TEXT("/sampling/mip_gen_settings"),
						TEXT("/sampling/address_x"),
						TEXT("/sampling/address_y")
					},
					TEXT("Texture2D now has a live property-layer writer for safe editor-facing texture settings.")
				),
				MakeLayerTwoNotApplicableDescriptor(TEXT("Texture2D does not have an independent layer-2 topology; safe edits are property-only.")),
				MakeLayerThreeDescriptor(
					{
						TEXT("source art"),
						TEXT("pixel BulkData"),
						TEXT("mip data"),
						TEXT("platform-derived texture resources")
					})
			},
			TEXT("Texture2D now has an executable layer-1 writer and explicitly declares that it has no independent layer-2 structure.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeTextureRenderTarget2DThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			false,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("size"),
						TEXT("format"),
						TEXT("clear color"),
						TEXT("sampling settings"),
						TEXT("mip-related configuration"),
						TEXT("addressing mode")
					},
					{
						TEXT("/defaults/size_x"),
						TEXT("/defaults/size_y"),
						TEXT("/defaults/clear_color"),
						TEXT("/defaults/render_target_format"),
						TEXT("/defaults/target_gamma"),
						TEXT("/defaults/supports_uav"),
						TEXT("/defaults/gpu_shared"),
						TEXT("/defaults/auto_generate_mips"),
						TEXT("/sampling/address_x"),
						TEXT("/sampling/address_y"),
						TEXT("/sampling/mips_sampler_filter"),
						TEXT("/sampling/mips_address_u"),
						TEXT("/sampling/mips_address_v")
					},
					{
						TEXT("/defaults/size_x"),
						TEXT("/defaults/size_y"),
						TEXT("/defaults/clear_color"),
						TEXT("/defaults/render_target_format"),
						TEXT("/defaults/target_gamma"),
						TEXT("/defaults/supports_uav"),
						TEXT("/defaults/gpu_shared"),
						TEXT("/defaults/auto_generate_mips"),
						TEXT("/sampling/address_x"),
						TEXT("/sampling/address_y"),
						TEXT("/sampling/mips_sampler_filter"),
						TEXT("/sampling/mips_address_u"),
						TEXT("/sampling/mips_address_v")
					},
					TEXT("TextureRenderTarget2D Layer 1 now has live routes for size, clear color, format, target gamma, UAV/shared flags, mip generation, and sampling address/filter settings. Derived fields such as pixel_format, num_mips, display_gamma, sample_count, force_linear_gamma, and needs_two_copies remain read-only export data.")
				),
				MakeLayerTwoNotApplicableDescriptor(TEXT("TextureRenderTarget2D does not have an independent structural layer.")),
				MakeLayerThreeDescriptor(
					{
						TEXT("render target runtime content"),
						TEXT("GPU resources"),
						TEXT("transient render results")
					})
			},
			TEXT("TextureRenderTarget2D now has an executable layer-1 writer and explicitly declares that it has no independent layer-2 structure.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeStaticMeshThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("existing lightmap defaults"),
						TEXT("existing material slot references"),
						TEXT("existing socket tag and transform properties"),
						TEXT("existing BodySetup collision configuration")
					},
					{
						TEXT("/defaults/light_map_resolution"),
						TEXT("/defaults/light_map_coordinate_index"),
						TEXT("/material_slots/<slot>/material"),
						TEXT("/sockets/<socket>/tag"),
						TEXT("/sockets/<socket>/relative_transform/location"),
						TEXT("/sockets/<socket>/relative_transform/rotation"),
						TEXT("/sockets/<socket>/relative_transform/scale"),
						TEXT("/collision/simple_physical_material"),
						TEXT("/collision/double_sided_geometry")
					},
					{
						TEXT("/defaults/light_map_resolution"),
						TEXT("/defaults/light_map_coordinate_index"),
						TEXT("/material_slots/<slot>/material"),
						TEXT("/sockets/<socket>/tag"),
						TEXT("/sockets/<socket>/relative_transform/location"),
						TEXT("/sockets/<socket>/relative_transform/rotation"),
						TEXT("/sockets/<socket>/relative_transform/scale"),
						TEXT("/collision/simple_physical_material"),
						TEXT("/collision/double_sided_geometry")
					},
					TEXT("StaticMesh now has a live layer-1 writer for existing lightmap defaults, existing material slot references, existing socket tag/transform properties, and existing BodySetup collision settings. Summary-only fields such as lod_count, material_slot_count, socket_count, nanite_enabled, bounds, collision primitive counts, and LOD statistics remain read-only export data.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("socket collections"),
						TEXT("simple collision body collections"),
						TEXT("section material mapping collections")
					},
					{
						TEXT("/sockets"),
						TEXT("/collision"),
						TEXT("/material_slots")
					},
					{
						TEXT("/sockets"),
						TEXT("/collision"),
						TEXT("/material_slots")
					},
					TEXT("StaticMesh Layer 2 now executes exact /sockets, exact /collision, and exact /material_slots full-structure replacements. exact /sockets is canonicalized by socket name, exact /material_slots preserves slot order while carrying section-to-slot assignments, and exact /collision replaces stable simple collision collections plus shared BodySetup flags. These exact structure routes must be sent separately from Layer 1 property routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("raw geometry"),
						TEXT("LOD vertex data"),
						TEXT("RenderData"),
						TEXT("Nanite data"),
						TEXT("complex collision derived data"),
						TEXT("import source data")
					})
			},
			TEXT("StaticMesh now has executable Layer 1 property writers and executable Layer 2 exact structure writers for sockets, material slots, and simple collision collections.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeSkeletalMeshThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("material references"),
						TEXT("physics asset reference"),
						TEXT("LOD and bounds settings"),
						TEXT("existing mesh socket properties")
					},
					{
						TEXT("/bounds/positive_extension"),
						TEXT("/bounds/negative_extension"),
						TEXT("/bounds/physics_asset"),
						TEXT("/lods/<lod>/screen_size"),
						TEXT("/material_slots/<slot>/material"),
						TEXT("/sockets/<socket>/bone_name"),
						TEXT("/sockets/<socket>/force_always_animated"),
						TEXT("/sockets/<socket>/relative_transform/location"),
						TEXT("/sockets/<socket>/relative_transform/rotation"),
						TEXT("/sockets/<socket>/relative_transform/scale")
					},
					{
						TEXT("/bounds/positive_extension"),
						TEXT("/bounds/negative_extension"),
						TEXT("/bounds/physics_asset"),
						TEXT("/lods/<lod>/screen_size"),
						TEXT("/material_slots/<slot>/material"),
						TEXT("/sockets/<socket>/bone_name"),
						TEXT("/sockets/<socket>/force_always_animated"),
						TEXT("/sockets/<socket>/relative_transform/location"),
						TEXT("/sockets/<socket>/relative_transform/rotation"),
						TEXT("/sockets/<socket>/relative_transform/scale")
					},
					TEXT("SkeletalMesh now has an executable Layer 1 writer for exported bounds, LOD, material-slot, and mesh-owned socket fields.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("mesh socket collections"),
						TEXT("section material mapping collections")
					},
					{
						TEXT("/sockets"),
						TEXT("/material_slots")
					},
					{
						TEXT("/sockets"),
						TEXT("/material_slots")
					},
					TEXT("SkeletalMesh Layer 2 now executes exact /sockets and exact /material_slots full-structure replacements. exact /sockets is limited to mesh-owned sockets and is canonicalized by socket name, while exact /material_slots preserves slot order and carries full section-to-slot assignments.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("mesh geometry"),
						TEXT("skin weights"),
						TEXT("render data"),
						TEXT("cloth BulkData"),
						TEXT("import source model")
					})
			},
			TEXT("SkeletalMesh now has active Layer 1 routes plus executable Layer 2 exact structure writers for mesh-owned sockets and material slot collections.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeWorldThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("WorldSettings"),
						TEXT("GameMode references"),
						TEXT("gravity"),
						TEXT("WorldToMeters"),
						TEXT("existing streaming-level configuration fields")
					},
					{
						TEXT("/world_settings/world_to_meters"),
						TEXT("/world_settings/enable_world_bounds_checks"),
						TEXT("/world_settings/kill_z"),
						TEXT("/world_settings/global_gravity_set"),
						TEXT("/world_settings/world_gravity_z"),
						TEXT("/world_settings/default_game_mode"),
						TEXT("/streaming_levels/<level>/properties/should_be_loaded"),
						TEXT("/streaming_levels/<level>/properties/should_be_visible"),
						TEXT("/streaming_levels/<level>/properties/should_be_visible_in_editor"),
						TEXT("/streaming_levels/<level>/properties/level_transform")
					},
					{
						TEXT("/world_settings/world_to_meters"),
						TEXT("/world_settings/enable_world_bounds_checks"),
						TEXT("/world_settings/kill_z"),
						TEXT("/world_settings/global_gravity_set"),
						TEXT("/world_settings/world_gravity_z"),
						TEXT("/world_settings/default_game_mode"),
						TEXT("/streaming_levels/<level>/properties/should_be_loaded"),
						TEXT("/streaming_levels/<level>/properties/should_be_visible"),
						TEXT("/streaming_levels/<level>/properties/should_be_visible_in_editor"),
						TEXT("/streaming_levels/<level>/properties/level_transform")
					},
					TEXT("World now has a live layer-1 writer for persisted world_settings fields and existing streaming-level property routes.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("streaming level membership"),
						TEXT("streaming level load and visibility flags"),
						TEXT("streaming level transforms")
					},
					{
						TEXT("/streaming_levels")
					},
					{
						TEXT("/streaming_levels")
					},
					TEXT("World Layer 2 now executes exact /streaming_levels full-array replacement over the exported streaming-level collection. exact /streaming_levels is canonicalized by package_name, newly added references are materialized as ULevelStreamingDynamic, and this exact route must be sent separately from Layer 1 routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("map package serialized data"),
						TEXT("BSP and model data"),
						TEXT("World Partition derived data"),
						TEXT("build caches")
					})
			},
			TEXT("World now has executable Layer 1 property writers plus an exact Layer 2 /streaming_levels structure writer for the exported streaming-level collection.")
		);
	}

	FUnrealAssistantThreeLayerModel MakePhysicsAssetThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("existing body collision flags"),
						TEXT("existing body physical material references"),
						TEXT("existing constraint collision flags"),
						TEXT("existing constraint motion modes")
					},
					{
						TEXT("/bodies/<body>/consider_for_bounds"),
						TEXT("/bodies/<body>/double_sided_geometry"),
						TEXT("/bodies/<body>/simple_physical_material"),
						TEXT("/constraints/<constraint>/disable_collision"),
						TEXT("/constraints/<constraint>/linear_x_motion"),
						TEXT("/constraints/<constraint>/linear_y_motion"),
						TEXT("/constraints/<constraint>/linear_z_motion"),
						TEXT("/constraints/<constraint>/angular_swing1_motion"),
						TEXT("/constraints/<constraint>/angular_swing2_motion"),
						TEXT("/constraints/<constraint>/angular_twist_motion")
					},
					{
						TEXT("/bodies/<body>/consider_for_bounds"),
						TEXT("/bodies/<body>/double_sided_geometry"),
						TEXT("/bodies/<body>/simple_physical_material"),
						TEXT("/constraints/<constraint>/disable_collision"),
						TEXT("/constraints/<constraint>/linear_x_motion"),
						TEXT("/constraints/<constraint>/linear_y_motion"),
						TEXT("/constraints/<constraint>/linear_z_motion"),
						TEXT("/constraints/<constraint>/angular_swing1_motion"),
						TEXT("/constraints/<constraint>/angular_swing2_motion"),
						TEXT("/constraints/<constraint>/angular_twist_motion")
					},
					TEXT("PhysicsAsset now has an executable Layer 1 writer for exported body and constraint fields while collection edits remain declaration-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("body collections"),
						TEXT("constraint collections")
					},
					{
						TEXT("/bodies"),
						TEXT("/constraints")
					},
					{
						TEXT("/bodies"),
						TEXT("/constraints")
					},
					TEXT("PhysicsAsset Layer 2 now executes exact /bodies and exact /constraints full-structure replacements over materialized body/constraint objects. exact /bodies is canonicalized by body name, exact /constraints is canonicalized by name+child_bone+parent_bone, and these exact routes must be sent separately from Layer 1 property routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("physics derived caches"),
						TEXT("import collision rebuild regions"),
						TEXT("runtime solver caches")
					})
			},
			TEXT("PhysicsAsset now has active Layer 1 routes plus executable Layer 2 exact structure writers for body and constraint collections.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeBehaviorTreeThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("blackboard references"),
						TEXT("existing node parameters"),
						TEXT("existing decorator, service, and task scalar properties")
					},
					{
						TEXT("/blackboard/asset_path"),
						TEXT("/tree/root_node/.../properties/<field>"),
						TEXT("/root_decorators/<decorator>/properties/<field>")
					},
					{
						TEXT("/blackboard/asset_path"),
						TEXT("/tree/root_node/.../properties/<field>"),
						TEXT("/root_decorators/<decorator>/properties/<field>")
					},
					TEXT("BehaviorTree now has a live layer-1 writer for blackboard asset references and existing exported node property routes. tree topology and decorator logic remain layer 2.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("tree topology"),
						TEXT("child ordering"),
						TEXT("composite structure"),
						TEXT("decorator and service attachment relations"),
						TEXT("decorator logic")
					},
					{
						TEXT("/tree"),
						TEXT("/root_decorators"),
						TEXT("/root_decorator_logic")
					},
					{
						TEXT("/tree"),
						TEXT("/root_decorators"),
						TEXT("/root_decorator_logic")
					},
					TEXT("BehaviorTree now has a live layer-2 writer for root decorator collections, root decorator logic, and full tree topology snapshots.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("instance memory layout"),
						TEXT("runtime caches"),
						TEXT("graph-editor transient data")
					})
			},
			TEXT("BehaviorTree now has executable layer-1 property routes plus live layer-2 structure routes for root decorators, decorator logic, and tree topology.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeBlackboardDataThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("instance-synced flags"),
						TEXT("existing key metadata"),
						TEXT("existing key type parameters")
					},
					{
						TEXT("/keys/<key>/description"),
						TEXT("/keys/<key>/category"),
						TEXT("/keys/<key>/instance_synced"),
						TEXT("/keys/<key>/key_type/properties/<field>")
					},
					{
						TEXT("/keys/<key>/description"),
						TEXT("/keys/<key>/category"),
						TEXT("/keys/<key>/instance_synced"),
						TEXT("/keys/<key>/key_type/properties/<field>")
					},
					TEXT("BlackboardData now has a live layer-1 writer for existing key metadata and existing key_type reflected properties. exact /keys structure requests are handled in Layer 2.")
				),
				MakeLayerTwoDescriptor(
					TEXT("partial"),
					{
						TEXT("key add/remove/update"),
						TEXT("key rename"),
						TEXT("parent-table inheritance"),
						TEXT("synced-key structure")
					},
					{
						TEXT("/keys"),
						TEXT("/parent/asset_path")
					},
					{
						TEXT("/keys")
					},
					TEXT("BlackboardData now supports exact /keys full-array replacement. parent-table inheritance changes remain declaration-only.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("runtime key-index cache"),
						TEXT("resolved blackboard layout")
					})
			},
			TEXT("BlackboardData now has executable layer-1 key-field routes plus an exact Layer 2 /keys structure writer. parent-table inheritance changes remain declaration-only.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeStateTreeThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("root parameter values"),
						TEXT("state settings and transition settings"),
						TEXT("existing evaluator, task, and condition node-instance values"),
						TEXT("state parameter values")
					},
					{
						TEXT("/parameters/properties/<parameter>/value"),
						TEXT("/evaluators/<entry>/node/<field>"),
						TEXT("/evaluators/<entry>/instance/<field>"),
						TEXT("/global_tasks/<entry>/node/<field>"),
						TEXT("/global_tasks/<entry>/instance/<field>"),
						TEXT("/states/.../description"),
						TEXT("/states/.../selection_behavior"),
						TEXT("/states/.../tasks_completion"),
						TEXT("/states/.../enabled"),
						TEXT("/states/.../weight"),
						TEXT("/states/.../has_custom_tick_rate"),
						TEXT("/states/.../custom_tick_rate"),
						TEXT("/states/.../check_prerequisites_when_activating_child_directly"),
						TEXT("/states/.../has_required_event_to_enter"),
						TEXT("/states/.../parameters/bag/properties/<parameter>/value"),
						TEXT("/states/.../enter_conditions/<entry>/node/<field>"),
						TEXT("/states/.../enter_conditions/<entry>/instance/<field>"),
						TEXT("/states/.../tasks/<entry>/node/<field>"),
						TEXT("/states/.../tasks/<entry>/instance/<field>"),
						TEXT("/states/.../considerations/<entry>/node/<field>"),
						TEXT("/states/.../considerations/<entry>/instance/<field>"),
						TEXT("/states/.../single_task/node/<field>"),
						TEXT("/states/.../single_task/instance/<field>"),
						TEXT("/states/.../transitions/<transition>/trigger"),
						TEXT("/states/.../transitions/<transition>/priority"),
						TEXT("/states/.../transitions/<transition>/transition_enabled"),
						TEXT("/states/.../transitions/<transition>/delay_enabled"),
						TEXT("/states/.../transitions/<transition>/delay_duration"),
						TEXT("/states/.../transitions/<transition>/delay_random_variance"),
						TEXT("/states/.../transitions/<transition>/conditions/<entry>/node/<field>"),
						TEXT("/states/.../transitions/<transition>/conditions/<entry>/instance/<field>")
					},
					{
						TEXT("/parameters/properties/<parameter>/value"),
						TEXT("/evaluators/<entry>/node/<field>"),
						TEXT("/evaluators/<entry>/instance/<field>"),
						TEXT("/global_tasks/<entry>/node/<field>"),
						TEXT("/global_tasks/<entry>/instance/<field>"),
						TEXT("/states/.../description"),
						TEXT("/states/.../selection_behavior"),
						TEXT("/states/.../tasks_completion"),
						TEXT("/states/.../enabled"),
						TEXT("/states/.../weight"),
						TEXT("/states/.../has_custom_tick_rate"),
						TEXT("/states/.../custom_tick_rate"),
						TEXT("/states/.../check_prerequisites_when_activating_child_directly"),
						TEXT("/states/.../has_required_event_to_enter"),
						TEXT("/states/.../parameters/bag/properties/<parameter>/value"),
						TEXT("/states/.../enter_conditions/<entry>/node/<field>"),
						TEXT("/states/.../enter_conditions/<entry>/instance/<field>"),
						TEXT("/states/.../tasks/<entry>/node/<field>"),
						TEXT("/states/.../tasks/<entry>/instance/<field>"),
						TEXT("/states/.../considerations/<entry>/node/<field>"),
						TEXT("/states/.../considerations/<entry>/instance/<field>"),
						TEXT("/states/.../single_task/node/<field>"),
						TEXT("/states/.../single_task/instance/<field>"),
						TEXT("/states/.../transitions/<transition>/trigger"),
						TEXT("/states/.../transitions/<transition>/priority"),
						TEXT("/states/.../transitions/<transition>/transition_enabled"),
						TEXT("/states/.../transitions/<transition>/delay_enabled"),
						TEXT("/states/.../transitions/<transition>/delay_duration"),
						TEXT("/states/.../transitions/<transition>/delay_random_variance"),
						TEXT("/states/.../transitions/<transition>/conditions/<entry>/node/<field>"),
						TEXT("/states/.../transitions/<transition>/conditions/<entry>/instance/<field>")
					},
					TEXT("StateTree now has live layer-1 writers for root/state parameter values, executable state and transition settings, and existing evaluator/task/condition node-instance properties. exact /bindings and exact /states now execute at layer 2, while context/external declarations and deeper structural collections remain declaration-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("partial"),
					{
						TEXT("state hierarchy"),
						TEXT("transitions"),
						TEXT("task, evaluator, and condition collections"),
						TEXT("property-binding collections"),
						TEXT("subtree structure"),
						TEXT("context and external data declarations")
					},
					{
						TEXT("/context_data"),
						TEXT("/external_data"),
						TEXT("/states"),
						TEXT("/evaluators"),
						TEXT("/global_tasks"),
						TEXT("/bindings")
					},
					{
						TEXT("/evaluators"),
						TEXT("/global_tasks"),
						TEXT("/bindings"),
						TEXT("/states")
					},
					TEXT("StateTree Layer 2 now executes exact /evaluators, /global_tasks, /bindings, and /states structure replacements. context_data, external_data, and other structural collections remain declaration-only.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("compiled state table"),
						TEXT("compiled node table"),
						TEXT("hash caches"),
						TEXT("runtime layout")
					})
			},
			TEXT("StateTree now has executable layer-1 writers for parameters, state/transition settings, and existing node-instance properties, while exact /evaluators, /global_tasks, /bindings, and /states now execute at layer 2.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeInputActionThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("description"),
						TEXT("value type"),
						TEXT("trigger flags"),
						TEXT("consume rules"),
						TEXT("player mappable settings"),
						TEXT("existing trigger and modifier scalar parameters")
					},
					{
						TEXT("/defaults/action_description"),
						TEXT("/defaults/value_type"),
						TEXT("/defaults/accumulation_behavior"),
						TEXT("/defaults/trigger_when_paused"),
						TEXT("/defaults/consume_input"),
						TEXT("/defaults/consumes_action_and_axis_mappings"),
						TEXT("/defaults/reserve_all_mappings"),
						TEXT("/player_mappable_settings/<field>"),
						TEXT("/triggers/<trigger>/properties/<field>"),
						TEXT("/modifiers/<modifier>/properties/<field>")
					},
					{
						TEXT("/defaults/action_description"),
						TEXT("/defaults/value_type"),
						TEXT("/defaults/accumulation_behavior"),
						TEXT("/defaults/trigger_when_paused"),
						TEXT("/defaults/consume_input"),
						TEXT("/defaults/consumes_action_and_axis_mappings"),
						TEXT("/defaults/reserve_all_mappings"),
						TEXT("/player_mappable_settings/<field>"),
						TEXT("/triggers/<trigger>/properties/<field>"),
						TEXT("/modifiers/<modifier>/properties/<field>")
					},
					TEXT("InputAction now has live defaults, player-mappable settings, and existing trigger/modifier property layer-1 writers. Structural trigger/modifier array edits remain declaration-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("trigger collections"),
						TEXT("modifier collections"),
						TEXT("trigger and modifier ordering")
					},
					{
						TEXT("/triggers"),
						TEXT("/modifiers")
					},
					{
						TEXT("/triggers"),
						TEXT("/modifiers")
					},
					TEXT("InputAction Layer 2 now executes exact /triggers and exact /modifiers full-array replacements. These exact structure routes must be sent separately from Layer 1 /defaults, /player_mappable_settings, and /triggers|/modifiers property routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("runtime input parsing cache"),
						TEXT("temporary mapping state")
					})
			},
			TEXT("InputAction now has executable layer-1 writers for defaults, existing player-mappable settings fields, and existing trigger/modifier properties, plus executable exact /triggers and exact /modifiers layer-2 structure writers.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeInputMappingContextThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("description"),
						TEXT("registration settings"),
						TEXT("filter configuration"),
						TEXT("existing mapping setting behavior"),
						TEXT("existing local player mappable settings fields"),
						TEXT("existing mapping trigger and modifier properties")
					},
					{
						TEXT("/defaults/context_description"),
						TEXT("/defaults/registration_tracking_mode"),
						TEXT("/input_mode_filter/options"),
						TEXT("/input_mode_filter/query_override"),
						TEXT("/mappings/<mapping>/display_name"),
						TEXT("/mappings/<mapping>/display_category"),
						TEXT("/mappings/<mapping>/setting_behavior"),
						TEXT("/mappings/<mapping>/player_mappable_settings/<field>"),
						TEXT("/mappings/<mapping>/triggers/<trigger>/properties/<field>"),
						TEXT("/mappings/<mapping>/modifiers/<modifier>/properties/<field>")
					},
					{
						TEXT("/defaults/context_description"),
						TEXT("/defaults/registration_tracking_mode"),
						TEXT("/input_mode_filter/options"),
						TEXT("/mappings/<mapping>/display_name"),
						TEXT("/mappings/<mapping>/display_category"),
						TEXT("/mappings/<mapping>/setting_behavior"),
						TEXT("/mappings/<mapping>/player_mappable_settings/<field>"),
						TEXT("/mappings/<mapping>/triggers/<trigger>/properties/<field>"),
						TEXT("/mappings/<mapping>/modifiers/<modifier>/properties/<field>")
					},
					TEXT("InputMappingContext now has a live layer-1 writer for defaults, existing mapping setting_behavior, local player_mappable fields and direct display aliases, plus existing trigger/modifier properties. query_override remains declaration-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("mapping add/remove/update"),
						TEXT("key mapping relations"),
						TEXT("mapping ordering structure")
					},
					{
						TEXT("/mappings")
					},
					{
						TEXT("/mappings")
					},
					TEXT("InputMappingContext Layer 2 now executes exact /mappings full-array replacement. This exact structure route must be sent separately from Layer 1 /defaults, /input_mode_filter/options, and /mappings/<mapping>/... property routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("runtime resolved mapping cache"),
						TEXT("platform input derived data"),
						TEXT("transient mapping flags like should_be_ignored")
					})
			},
			TEXT("InputMappingContext now has executable Layer 1 routes plus an executable exact /mappings Layer 2 structure writer. query_override remains declaration-only.")
		);
	}

	FUnrealAssistantThreeLayerModel MakePrimaryDataAssetThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			false,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("all editable reflected properties"),
						TEXT("scalar and enum properties"),
						TEXT("text, string, and name properties"),
						TEXT("hard object reference properties"),
						TEXT("arrays of supported values")
					},
					{
						TEXT("/properties/<field>")
					},
					{
						TEXT("/properties/<field>")
					},
					TEXT("PrimaryDataAsset now has a live reflected layer-1 writer for top-level editable properties. primary_asset identity data remains derived and non-writable.")
				),
				MakeLayerTwoNotApplicableDescriptor(TEXT("PrimaryDataAsset has no independent layer-2 topology by default. Named item collections inside a specific asset class may later opt into a lightweight structural layer.")),
				MakeLayerThreeDescriptor(
					{
						TEXT("instanced subobject graph"),
						TEXT("unknown custom BulkData"),
						TEXT("package and class identity internals"),
						TEXT("primary asset id derivation")
					})
			},
			TEXT("PrimaryDataAsset now has an executable reflected layer-1 writer while primary asset identity remains non-writable derived metadata.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeDataAssetThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			false,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("all editable reflected properties"),
						TEXT("scalar and enum properties"),
						TEXT("text, string, and name properties"),
						TEXT("hard object reference properties"),
						TEXT("arrays of supported values")
					},
					{
						TEXT("/properties/<field>")
					},
					{
						TEXT("/properties/<field>")
					},
					TEXT("DataAsset now has a live reflected layer-1 writer for top-level editable properties. Unsupported nested structs and complex containers still return explicit errors.")
				),
				MakeLayerTwoNotApplicableDescriptor(TEXT("DataAsset has no independent layer-2 topology by default. Concrete subclasses with named collections may later opt into a lightweight structural layer.")),
				MakeLayerThreeDescriptor(
					{
						TEXT("instanced subobject graph"),
						TEXT("unknown custom BulkData"),
						TEXT("package and class identity internals")
					})
			},
			TEXT("DataAsset now has an executable reflected layer-1 writer and remains a layer-1-only asset unless a concrete subclass introduces a named structural collection.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeCurveFloatThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("event-curve flags"),
						TEXT("curve default value"),
						TEXT("infinity extrapolation modes")
					},
					{
						TEXT("/defaults/is_event_curve"),
						TEXT("/defaults/default_value"),
						TEXT("/defaults/pre_infinity_extrap"),
						TEXT("/defaults/post_infinity_extrap"),
						TEXT("/defaults/<field>")
					},
					{
						TEXT("/defaults/is_event_curve"),
						TEXT("/defaults/default_value"),
						TEXT("/defaults/pre_infinity_extrap"),
						TEXT("/defaults/post_infinity_extrap")
					},
					TEXT("CurveFloat now has a live layer-1 writer for event-curve flags, default value, and pre/post infinity extrapolation. key_count, has_any_data, is_constant, has_default_value, time_range, value_range, and keys remain export-driven or structural data.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("key collections"),
						TEXT("time/value/tangent/weight structures")
					},
					{
						TEXT("/keys")
					},
					{
						TEXT("/keys")
					},
					TEXT("CurveFloat now supports exact /keys full-array replacement. Send it separately from Layer 1 /defaults routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("cook lookup cache"),
						TEXT("derived curve cache")
					})
			},
			TEXT("CurveFloat now has an executable layer-1 writer plus an exact Layer 2 /keys structure writer.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeCurveLinearColorThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("color adjustment parameters")
					},
					{
						TEXT("/adjustments/adjust_hue"),
						TEXT("/adjustments/adjust_saturation"),
						TEXT("/adjustments/adjust_brightness"),
						TEXT("/adjustments/adjust_brightness_curve"),
						TEXT("/adjustments/adjust_vibrance"),
						TEXT("/adjustments/adjust_min_alpha"),
						TEXT("/adjustments/adjust_max_alpha"),
						TEXT("/adjustments/<field>")
					},
					{
						TEXT("/adjustments/adjust_hue"),
						TEXT("/adjustments/adjust_saturation"),
						TEXT("/adjustments/adjust_brightness"),
						TEXT("/adjustments/adjust_brightness_curve"),
						TEXT("/adjustments/adjust_vibrance"),
						TEXT("/adjustments/adjust_min_alpha"),
						TEXT("/adjustments/adjust_max_alpha")
					},
					TEXT("CurveLinearColor now has a live layer-1 writer for color adjustment parameters. defaults fields such as channel_count, total_key_count, has_any_data, has_alpha_keys, time_range, and key_counts remain export-driven summaries, while per-channel curve key collections stay in Layer 2.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("R curve key collections"),
						TEXT("G curve key collections"),
						TEXT("B curve key collections"),
						TEXT("A curve key collections")
					},
					{
						TEXT("/curves/r"),
						TEXT("/curves/g"),
						TEXT("/curves/b"),
						TEXT("/curves/a")
					},
					{
						TEXT("/curves/r"),
						TEXT("/curves/g"),
						TEXT("/curves/b"),
						TEXT("/curves/a")
					},
					TEXT("CurveLinearColor now supports exact /curves/r, /curves/g, /curves/b, and /curves/a full-array key replacement. Send exact /curves/* separately from Layer 1 /adjustments routes.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("cook lookup cache"),
						TEXT("derived curve cache")
					})
			},
			TEXT("CurveLinearColor now has an executable layer-1 writer plus exact Layer 2 /curves/* channel key writers.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeLevelSequenceThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("playback-range values"),
						TEXT("view and working ranges"),
						TEXT("tick resolution and display rate"),
						TEXT("evaluation mode and clock source"),
						TEXT("playback lock flag")
					},
					{
						TEXT("/defaults/playback/playback_range/lower/value"),
						TEXT("/defaults/playback/playback_range/upper/value"),
						TEXT("/defaults/playback/view_range/lower/value"),
						TEXT("/defaults/playback/view_range/upper/value"),
						TEXT("/defaults/playback/working_range/lower/value"),
						TEXT("/defaults/playback/working_range/upper/value"),
						TEXT("/defaults/playback/tick_resolution/numerator"),
						TEXT("/defaults/playback/tick_resolution/denominator"),
						TEXT("/defaults/playback/display_rate/numerator"),
						TEXT("/defaults/playback/display_rate/denominator"),
						TEXT("/defaults/playback/evaluation_type"),
						TEXT("/defaults/playback/clock_source"),
						TEXT("/defaults/playback/playback_range_locked")
					},
					{
						TEXT("/defaults/playback/playback_range/lower/value"),
						TEXT("/defaults/playback/playback_range/upper/value"),
						TEXT("/defaults/playback/view_range/lower/value"),
						TEXT("/defaults/playback/view_range/upper/value"),
						TEXT("/defaults/playback/working_range/lower/value"),
						TEXT("/defaults/playback/working_range/upper/value"),
						TEXT("/defaults/playback/tick_resolution/numerator"),
						TEXT("/defaults/playback/tick_resolution/denominator"),
						TEXT("/defaults/playback/display_rate/numerator"),
						TEXT("/defaults/playback/display_rate/denominator"),
						TEXT("/defaults/playback/evaluation_type"),
						TEXT("/defaults/playback/clock_source"),
						TEXT("/defaults/playback/playback_range_locked")
					},
					TEXT("LevelSequence now has a live layer-1 writer for playback defaults under /defaults/playback. Exact Layer 2 structure editing is currently active for /folders and /marked_frames, while bindings and tracks remain export-only.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("folders"),
						TEXT("marked frames")
					},
					{
						TEXT("/folders"),
						TEXT("/marked_frames")
					},
					{
						TEXT("/folders"),
						TEXT("/marked_frames")
					},
					TEXT("LevelSequence Layer 2 now executes exact /folders and exact /marked_frames structure replacements. bindings and tracks remain deep export data outside the current patch contract because their object-identity and reconstruction rules are not canonical enough yet.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("compiled evaluation field"),
						TEXT("runtime spawn and binding caches")
					})
			},
			TEXT("LevelSequence now has executable layer-1 playback routes plus exact Layer 2 /folders and /marked_frames structure writers. bindings and tracks remain read-only export data outside the current patch contract.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeNiagaraSystemThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("system parameters"),
						TEXT("warmup settings"),
						TEXT("fixed bounds"),
						TEXT("random seed")
					},
					{
						TEXT("/defaults/determinism"),
						TEXT("/defaults/random_seed"),
						TEXT("/defaults/warmup_time"),
						TEXT("/defaults/warmup_tick_delta"),
						TEXT("/defaults/has_fixed_tick_delta"),
						TEXT("/defaults/fixed_tick_delta_time"),
						TEXT("/fixed_bounds/enabled"),
						TEXT("/fixed_bounds/box/min/x"),
						TEXT("/fixed_bounds/box/min/y"),
						TEXT("/fixed_bounds/box/min/z"),
						TEXT("/fixed_bounds/box/max/x"),
						TEXT("/fixed_bounds/box/max/y"),
						TEXT("/fixed_bounds/box/max/z")
					},
					{
						TEXT("/defaults/determinism"),
						TEXT("/defaults/random_seed"),
						TEXT("/defaults/warmup_time"),
						TEXT("/defaults/warmup_tick_delta"),
						TEXT("/defaults/has_fixed_tick_delta"),
						TEXT("/defaults/fixed_tick_delta_time"),
						TEXT("/fixed_bounds/enabled"),
						TEXT("/fixed_bounds/box/min/x"),
						TEXT("/fixed_bounds/box/min/y"),
						TEXT("/fixed_bounds/box/min/z"),
						TEXT("/fixed_bounds/box/max/x"),
						TEXT("/fixed_bounds/box/max/y"),
						TEXT("/fixed_bounds/box/max/z")
					},
					TEXT("NiagaraSystem now has a live layer-1 writer for stable defaults and fixed_bounds routes. exact /emitters and exact /user_parameters now execute in Layer 2.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("emitter handle collections"),
						TEXT("existing exposed parameter collections"),
						TEXT("system script and structure relationships")
					},
					{
						TEXT("/emitters"),
						TEXT("/user_parameters")
					},
					{
						TEXT("/emitters"),
						TEXT("/user_parameters")
					},
					TEXT("NiagaraSystem now has exact Layer 2 writers for /emitters and /user_parameters. /emitters performs full-array emitter-handle replacement over the exported collection while /user_parameters keeps stable pin-default-capable exposed parameter types and treats rename-like replacements as remove+add without reference preservation.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("compiled VM bytecode"),
						TEXT("shader cache"),
						TEXT("runtime rapid-iteration cache")
					})
			},
			TEXT("NiagaraSystem now has executable layer-1 defaults and fixed_bounds routes plus exact Layer 2 writers for /emitters and /user_parameters.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeNiagaraEmitterThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("emitter defaults"),
						TEXT("determinism and allocation hints"),
						TEXT("fixed bounds")
					},
					{
						TEXT("/defaults/local_space"),
						TEXT("/defaults/determinism"),
						TEXT("/defaults/random_seed"),
						TEXT("/defaults/calculate_bounds_mode"),
						TEXT("/defaults/requires_persistent_ids"),
						TEXT("/defaults/allocation_mode"),
						TEXT("/defaults/pre_allocation_count"),
						TEXT("/fixed_bounds/box/min/x"),
						TEXT("/fixed_bounds/box/min/y"),
						TEXT("/fixed_bounds/box/min/z"),
						TEXT("/fixed_bounds/box/max/x"),
						TEXT("/fixed_bounds/box/max/y"),
						TEXT("/fixed_bounds/box/max/z")
					},
					{
						TEXT("/defaults/local_space"),
						TEXT("/defaults/determinism"),
						TEXT("/defaults/random_seed"),
						TEXT("/defaults/calculate_bounds_mode"),
						TEXT("/defaults/requires_persistent_ids"),
						TEXT("/defaults/allocation_mode"),
						TEXT("/defaults/pre_allocation_count"),
						TEXT("/fixed_bounds/box/min/x"),
						TEXT("/fixed_bounds/box/min/y"),
						TEXT("/fixed_bounds/box/min/z"),
						TEXT("/fixed_bounds/box/max/x"),
						TEXT("/fixed_bounds/box/max/y"),
						TEXT("/fixed_bounds/box/max/z")
					},
					TEXT("NiagaraEmitter now has a live layer-1 writer for stable defaults and fixed_bounds routes. exact /dependencies now executes in Layer 2, while scripts, renderers, event_handlers, and simulation_stages remain export-only summaries.")
				),
				MakeLayerTwoDescriptor(
					TEXT("partial"),
					{
						TEXT("dependency ordering hints"),
						TEXT("renderer collections"),
						TEXT("event handler collections"),
						TEXT("simulation stages"),
						TEXT("script graph structure")
					},
					{
						TEXT("/dependencies")
					},
					{
						TEXT("/dependencies")
					},
					TEXT("NiagaraEmitter now has an exact Layer 2 writer for /dependencies. scripts, renderers, event_handlers, simulation_stages, renderer_bindings, and versioning remain export-only summaries because they still depend on script/object identity and class-specific reconstruction.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("compiled VM bytecode"),
						TEXT("script caches"),
						TEXT("shader derived cache")
					})
			},
			TEXT("NiagaraEmitter now has executable layer-1 defaults and fixed_bounds routes plus an exact Layer 2 /dependencies writer. heavier structural blocks remain export-only summaries.")
		);
	}

	FUnrealAssistantThreeLayerModel MakeNiagaraParameterCollectionThreeLayerModel()
	{
		return MakeThreeLayerModel(
			TEXT("active"),
			true,
			{
				MakeLayerOneDescriptor(
					TEXT("active"),
					{
						TEXT("existing default-instance parameter values for supported Niagara primitive types")
					},
					{
						TEXT("/parameters/<parameter>/default_value")
					},
					{
						TEXT("/parameters/<parameter>/default_value")
					},
					TEXT("NiagaraParameterCollection now has a live layer-1 writer for existing default-instance parameter values on supported Niagara primitive types. defaults fields such as namespace, full_namespace, parameter_count, source_material_collection, and has_default_instance remain export-driven summaries, while parameter-definition add/remove/rename work stays in exact Layer 2 /parameters.")
				),
				MakeLayerTwoDescriptor(
					TEXT("active"),
					{
						TEXT("supported primitive parameter definition add/remove/reorder"),
						TEXT("parameter naming-structure adjustments")
					},
					{
						TEXT("/parameters")
					},
					{
						TEXT("/parameters")
					},
					TEXT("NiagaraParameterCollection now has an exact Layer 2 /parameters writer that replaces the full exported parameter-definition array for supported primitive types. Do not mix exact /parameters with Layer 1 /parameters/<parameter>/default_value routes, and patch linked source-material collections through the source MaterialParameterCollection instead.")
				),
				MakeLayerThreeDescriptor(
					{
						TEXT("default-instance runtime buffer"),
						TEXT("parameter layout cache")
					})
			},
			TEXT("NiagaraParameterCollection now has executable layer-1 default_value routes plus an exact Layer 2 /parameters writer for supported primitive parameter definitions.")
		);
	}

	FUnrealAssistantAssetSupport MakeSupport(
		const FString& AssetType,
		const TCHAR* ExportProfile,
		std::initializer_list<const TCHAR*> PatchRoots)
	{
		FUnrealAssistantAssetSupport Support;
		Support.bCanExport = true;
		Support.bCanPatch = PatchRoots.size() > 0;
		Support.AssetType = AssetType;
		Support.ExportProfile = ExportProfile;
		Support.SupportedExportModes = MakeStandardExportModes();
		for (const TCHAR* PatchRoot : PatchRoots)
		{
			Support.SupportedPatchRoots.Add(PatchRoot);
		}
		return Support;
	}

	FUnrealAssistantAssetSupport MakeSupportWithThreeLayerModel(
		const FString& AssetType,
		const TCHAR* ExportProfile,
		std::initializer_list<const TCHAR*> DeclaredPatchRoots,
		std::initializer_list<const TCHAR*> SupportedPatchRoots,
		const FUnrealAssistantThreeLayerModel& ThreeLayerModel)
	{
		FUnrealAssistantAssetSupport Support;
		Support.bCanExport = true;
		Support.bCanPatch = SupportedPatchRoots.size() > 0;
		Support.bSupportsThreeLayerModel = true;
		Support.AssetType = AssetType;
		Support.ExportProfile = ExportProfile;
		Support.SupportedExportModes = MakeStandardExportModes();
		Support.SupportedPatchRoots = MakeStringArray(SupportedPatchRoots);
		Support.DeclaredPatchRoots = MakeStringArray(DeclaredPatchRoots);
		Support.ThreeLayerModel = ThreeLayerModel;
		return Support;
	}

	bool IsMaterialFunctionAssetClass(const FString& AssetClass)
	{
		return AssetClass == MaterialFunctionAssetClass
			|| AssetClass == MaterialFunctionLayerAssetClass
			|| AssetClass == MaterialFunctionLayerBlendAssetClass;
	}

	FUnrealAssistantAssetSupport DescribeSupportFromAssetClass(const FString& AssetClass)
	{
		if (AssetClass.IsEmpty())
		{
			return {};
		}

		if (AssetClass == BlueprintAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("Blueprint"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/components"),
					TEXT("/graphs")
				},
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/components"),
					TEXT("/graphs")
				},
				MakeBlueprintThreeLayerModel());
		}

		if (AssetClass == AnimBlueprintAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("AnimBlueprint"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/animation/groups"),
					TEXT("/animation/asset_overrides"),
					TEXT("/graphs")
				},
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/animation/groups"),
					TEXT("/animation/asset_overrides"),
					TEXT("/graphs")
				},
				MakeAnimBlueprintThreeLayerModel());
		}

		if (AssetClass == ControlRigBlueprintAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("ControlRigBlueprint"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/hierarchy/elements"),
					TEXT("/modules/references")
				},
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/hierarchy/elements"),
					TEXT("/modules/references")
				},
				MakeControlRigBlueprintThreeLayerModel());
		}

		if (AssetClass == AnimMontageAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("AnimMontage"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/sections")
				},
				{
					TEXT("/defaults"),
					TEXT("/sections")
				},
				MakeAnimMontageThreeLayerModel());
		}

		if (AssetClass == Texture2DAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("Texture2D"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/compression"),
					TEXT("/sampling")
				},
				{
					TEXT("/defaults"),
					TEXT("/compression"),
					TEXT("/sampling")
				},
				MakeTexture2DThreeLayerModel());
		}

		if (AssetClass == TextureRenderTarget2DAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("TextureRenderTarget2D"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/sampling")
				},
				{
					TEXT("/defaults"),
					TEXT("/sampling")
				},
				MakeTextureRenderTarget2DThreeLayerModel());
		}

		if (AssetClass == MaterialAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("Material"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/usage"),
					TEXT("/graph")
				},
				{
					TEXT("/defaults"),
					TEXT("/usage"),
					TEXT("/graph")
				},
				MakeMaterialThreeLayerModel());
		}

		if (IsMaterialFunctionAssetClass(AssetClass))
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("MaterialFunction"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/interface"),
					TEXT("/graph")
				},
				{
					TEXT("/defaults"),
					TEXT("/interface"),
					TEXT("/graph")
				},
				MakeMaterialFunctionThreeLayerModel());
		}

		if (AssetClass == MaterialParameterCollectionAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("MaterialParameterCollection"),
				TEXT("deep_structured"),
				{
					TEXT("/parameters")
				},
				{
					TEXT("/parameters")
				},
				MakeMaterialParameterCollectionThreeLayerModel());
		}

		if (AssetClass == MaterialInstanceAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("MaterialInstance"),
				TEXT("deep_structured"),
				{
					TEXT("/parent"),
					TEXT("/base_property_overrides"),
					TEXT("/parameter_overrides")
				},
				{
					TEXT("/parent"),
					TEXT("/base_property_overrides"),
					TEXT("/parameter_overrides")
				},
				MakeMaterialInstanceThreeLayerModel());
		}

		if (AssetClass == StaticMeshAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("StaticMesh"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/material_slots"),
					TEXT("/sockets"),
					TEXT("/collision")
				},
				{
					TEXT("/defaults"),
					TEXT("/material_slots"),
					TEXT("/sockets"),
					TEXT("/collision")
				},
				MakeStaticMeshThreeLayerModel());
		}

		if (AssetClass == SkeletalMeshAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("SkeletalMesh"),
				TEXT("deep_structured"),
				{
					TEXT("/bounds"),
					TEXT("/lods"),
					TEXT("/material_slots"),
					TEXT("/sockets")
				},
				{
					TEXT("/bounds"),
					TEXT("/lods"),
					TEXT("/material_slots"),
					TEXT("/sockets")
				},
				MakeSkeletalMeshThreeLayerModel());
		}

		if (AssetClass == SkeletonAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("Skeleton"),
				TEXT("deep_structured"),
				{
					TEXT("/sockets"),
					TEXT("/virtual_bones"),
					TEXT("/animation_notifies"),
					TEXT("/compatible_skeletons")
				},
				{
					TEXT("/sockets"),
					TEXT("/virtual_bones"),
					TEXT("/animation_notifies"),
					TEXT("/compatible_skeletons")
				},
				MakeSkeletonThreeLayerModel());
		}

		if (AssetClass == AnimSequenceAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("AnimSequence"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/additive"),
					TEXT("/root_motion"),
					TEXT("/notifies"),
					TEXT("/sync_markers"),
					TEXT("/curves"),
					TEXT("/attribute_tracks")
				},
				{
					TEXT("/defaults"),
					TEXT("/additive"),
					TEXT("/root_motion"),
					TEXT("/notifies")
				},
				MakeAnimSequenceThreeLayerModel());
		}

		if (AssetClass == BlendSpaceAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("BlendSpace"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/axis_settings"),
					TEXT("/samples")
				},
				{
					TEXT("/defaults"),
					TEXT("/axis_settings"),
					TEXT("/samples")
				},
				MakeBlendSpaceThreeLayerModel());
		}

		if (AssetClass == CurveFloatAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("CurveFloat"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/keys")
				},
				{
					TEXT("/defaults"),
					TEXT("/keys")
				},
				MakeCurveFloatThreeLayerModel());
		}

		if (AssetClass == CurveLinearColorAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("CurveLinearColor"),
				TEXT("deep_structured"),
				{
					TEXT("/adjustments"),
					TEXT("/curves/r"),
					TEXT("/curves/g"),
					TEXT("/curves/b"),
					TEXT("/curves/a")
				},
				{
					TEXT("/adjustments"),
					TEXT("/curves/r"),
					TEXT("/curves/g"),
					TEXT("/curves/b"),
					TEXT("/curves/a")
				},
				MakeCurveLinearColorThreeLayerModel());
		}

		if (AssetClass == BehaviorTreeAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("BehaviorTree"),
				TEXT("deep_structured"),
				{
					TEXT("/blackboard"),
					TEXT("/root_decorators"),
					TEXT("/root_decorator_logic"),
					TEXT("/tree")
				},
				{
					TEXT("/blackboard"),
					TEXT("/root_decorators"),
					TEXT("/root_decorator_logic"),
					TEXT("/tree")
				},
				MakeBehaviorTreeThreeLayerModel());
		}

		if (AssetClass == BlackboardDataAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("BlackboardData"),
				TEXT("deep_structured"),
				{
					TEXT("/parent"),
					TEXT("/keys")
				},
				{
					TEXT("/keys")
				},
				MakeBlackboardDataThreeLayerModel());
		}

		if (AssetClass == StateTreeAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("StateTree"),
				TEXT("deep_structured"),
				{
					TEXT("/parameters"),
					TEXT("/context_data"),
					TEXT("/external_data"),
					TEXT("/evaluators"),
					TEXT("/global_tasks"),
					TEXT("/bindings"),
					TEXT("/states")
				},
				{
					TEXT("/parameters"),
					TEXT("/evaluators"),
					TEXT("/global_tasks"),
					TEXT("/bindings"),
					TEXT("/states")
				},
				MakeStateTreeThreeLayerModel());
		}

		if (AssetClass == InputActionAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("InputAction"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/player_mappable_settings"),
					TEXT("/triggers"),
					TEXT("/modifiers")
				},
				{
					TEXT("/defaults"),
					TEXT("/player_mappable_settings"),
					TEXT("/triggers"),
					TEXT("/modifiers")
				},
				MakeInputActionThreeLayerModel());
		}

		if (AssetClass == InputMappingContextAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("InputMappingContext"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/input_mode_filter"),
					TEXT("/mappings")
				},
				{
					TEXT("/defaults"),
					TEXT("/input_mode_filter"),
					TEXT("/mappings")
				},
				MakeInputMappingContextThreeLayerModel());
		}

		if (AssetClass == PrimaryDataAssetAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("PrimaryDataAsset"),
				TEXT("deep_structured"),
				{
					TEXT("/properties")
				},
				{
					TEXT("/properties")
				},
				MakePrimaryDataAssetThreeLayerModel());
		}

		if (AssetClass == DataAssetAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("DataAsset"),
				TEXT("deep_structured"),
				{
					TEXT("/properties")
				},
				{
					TEXT("/properties")
				},
				MakeDataAssetThreeLayerModel());
		}

		if (AssetClass == LevelSequenceAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("LevelSequence"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/folders"),
					TEXT("/marked_frames")
				},
				{
					TEXT("/defaults"),
					TEXT("/folders"),
					TEXT("/marked_frames")
				},
				MakeLevelSequenceThreeLayerModel());
		}

		if (AssetClass == WorldAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("World"),
				TEXT("deep_structured"),
				{
					TEXT("/world_settings"),
					TEXT("/streaming_levels")
				},
				{
					TEXT("/world_settings"),
					TEXT("/streaming_levels")
				},
				MakeWorldThreeLayerModel());
		}

		if (AssetClass == PhysicsAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("PhysicsAsset"),
				TEXT("deep_structured"),
				{
					TEXT("/bodies"),
					TEXT("/constraints")
				},
				{
					TEXT("/bodies"),
					TEXT("/constraints")
				},
				MakePhysicsAssetThreeLayerModel());
		}

		if (AssetClass == WidgetBlueprintAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("WidgetBlueprint"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/widget_tree"),
					TEXT("/graphs")
				},
				{
					TEXT("/defaults"),
					TEXT("/variables"),
					TEXT("/widget_tree"),
					TEXT("/graphs")
				},
				MakeWidgetBlueprintThreeLayerModel());
		}

		if (AssetClass == NiagaraEmitterAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("NiagaraEmitter"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/fixed_bounds"),
					TEXT("/dependencies")
				},
				{
					TEXT("/defaults"),
					TEXT("/fixed_bounds"),
					TEXT("/dependencies")
				},
				MakeNiagaraEmitterThreeLayerModel());
		}

		if (AssetClass == NiagaraParameterCollectionAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("NiagaraParameterCollection"),
				TEXT("deep_structured"),
				{
					TEXT("/parameters")
				},
				{
					TEXT("/parameters")
				},
				MakeNiagaraParameterCollectionThreeLayerModel());
		}

		if (AssetClass == NiagaraSystemAssetClass)
		{
			return MakeSupportWithThreeLayerModel(
				TEXT("NiagaraSystem"),
				TEXT("deep_structured"),
				{
					TEXT("/defaults"),
					TEXT("/fixed_bounds"),
					TEXT("/emitters"),
					TEXT("/user_parameters")
				},
				{
					TEXT("/defaults"),
					TEXT("/fixed_bounds"),
					TEXT("/emitters"),
					TEXT("/user_parameters")
				},
				MakeNiagaraSystemThreeLayerModel());
		}

		return MakeSupport(GetClassShortNameFromPathString(AssetClass), TEXT("generic"), {});
	}

	bool IsSupportedExportMode(const FString& ExportMode)
	{
		return ExportMode == UnrealAssistant::Protocol::MetadataOnlyExportMode
			|| ExportMode == UnrealAssistant::Protocol::EditableViewExportMode
			|| ExportMode == UnrealAssistant::Protocol::BridgeFullExportMode;
	}

	bool IsMetadataOnlyMode(const FString& ExportMode)
	{
		return ExportMode == UnrealAssistant::Protocol::MetadataOnlyExportMode;
	}

	FString GetBlueprintCompileStatusString(const UBlueprint* Blueprint)
	{
		if (Blueprint == nullptr)
		{
			return TEXT("Unknown");
		}

		switch (Blueprint->Status)
		{
		case BS_Dirty:
			return TEXT("Dirty");
		case BS_Error:
			return TEXT("Error");
		case BS_UpToDate:
			return TEXT("UpToDate");
		case BS_UpToDateWithWarnings:
			return TEXT("UpToDateWithWarnings");
		case BS_Unknown:
		default:
			return TEXT("Unknown");
		}
	}

	FString GetStableAssetReference(const UObject* Object)
	{
		if (Object == nullptr)
		{
			return FString();
		}

		return Object->IsAsset() ? Object->GetOutermost()->GetName() : Object->GetPathName();
	}

	FString GetNotifyName(const FAnimNotifyEvent& NotifyEvent)
	{
		if (NotifyEvent.Notify != nullptr)
		{
			return NotifyEvent.Notify->GetNotifyName();
		}

		if (NotifyEvent.NotifyStateClass != nullptr)
		{
			return NotifyEvent.NotifyStateClass->GetNotifyName();
		}

		return NotifyEvent.NotifyName.ToString();
	}

	FString GetNotifyKind(const FAnimNotifyEvent& NotifyEvent)
	{
		if (NotifyEvent.Notify != nullptr)
		{
			return TEXT("notify_object");
		}

		if (NotifyEvent.NotifyStateClass != nullptr)
		{
			return TEXT("notify_state");
		}

		if (!NotifyEvent.NotifyName.IsNone())
		{
			return TEXT("named");
		}

		return TEXT("unknown");
	}

	FString GetBlendModeName(EBlendMode BlendMode)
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

	FString GetWorldTypeName(EWorldType::Type WorldType)
	{
		switch (WorldType)
		{
		case EWorldType::None:
			return TEXT("None");
		case EWorldType::Game:
			return TEXT("Game");
		case EWorldType::Editor:
			return TEXT("Editor");
		case EWorldType::PIE:
			return TEXT("PIE");
		case EWorldType::EditorPreview:
			return TEXT("EditorPreview");
		case EWorldType::GamePreview:
			return TEXT("GamePreview");
		case EWorldType::GameRPC:
			return TEXT("GameRPC");
		case EWorldType::Inactive:
			return TEXT("Inactive");
		default:
			return FString::FromInt(static_cast<int32>(WorldType));
		}
	}

	FString GetLinearConstraintMotionName(ELinearConstraintMotion Motion)
	{
		switch (Motion)
		{
		case LCM_Free:
			return TEXT("Free");
		case LCM_Limited:
			return TEXT("Limited");
		case LCM_Locked:
			return TEXT("Locked");
		default:
			return FString::FromInt(static_cast<int32>(Motion));
		}
	}

	FString GetAngularConstraintMotionName(EAngularConstraintMotion Motion)
	{
		switch (Motion)
		{
		case ACM_Free:
			return TEXT("Free");
		case ACM_Limited:
			return TEXT("Limited");
		case ACM_Locked:
			return TEXT("Locked");
		default:
			return FString::FromInt(static_cast<int32>(Motion));
		}
	}

	FString GetMaterialParameterAssociationName(EMaterialParameterAssociation Association)
	{
		switch (Association)
		{
		case LayerParameter:
			return TEXT("LayerParameter");
		case BlendParameter:
			return TEXT("BlendParameter");
		case GlobalParameter:
			return TEXT("GlobalParameter");
		default:
			return FString::FromInt(static_cast<int32>(Association));
		}
	}

	FString GetFunctionInputTypeName(EFunctionInputType InputType)
	{
		switch (InputType)
		{
		case FunctionInput_Scalar:
			return TEXT("Scalar");
		case FunctionInput_Vector2:
			return TEXT("Vector2");
		case FunctionInput_Vector3:
			return TEXT("Vector3");
		case FunctionInput_Vector4:
			return TEXT("Vector4");
		case FunctionInput_Texture2D:
			return TEXT("Texture2D");
		case FunctionInput_TextureCube:
			return TEXT("TextureCube");
		case FunctionInput_Texture2DArray:
			return TEXT("Texture2DArray");
		case FunctionInput_VolumeTexture:
			return TEXT("VolumeTexture");
		case FunctionInput_StaticBool:
			return TEXT("StaticBool");
		case FunctionInput_MaterialAttributes:
			return TEXT("MaterialAttributes");
		case FunctionInput_TextureExternal:
			return TEXT("TextureExternal");
		case FunctionInput_Bool:
			return TEXT("Bool");
		case FunctionInput_Substrate:
			return TEXT("Substrate");
		default:
			return FString::FromInt(static_cast<int32>(InputType));
		}
	}

	FString GetMaterialValueTypeName(EMaterialValueType ValueType)
	{
		switch (ValueType)
		{
		case MCT_Float:
			return TEXT("Float");
		case MCT_Float1:
			return TEXT("Float1");
		case MCT_Float2:
			return TEXT("Float2");
		case MCT_Float3:
			return TEXT("Float3");
		case MCT_Float4:
			return TEXT("Float4");
		case MCT_Texture2D:
			return TEXT("Texture2D");
		case MCT_TextureCube:
			return TEXT("TextureCube");
		case MCT_Texture2DArray:
			return TEXT("Texture2DArray");
		case MCT_TextureCubeArray:
			return TEXT("TextureCubeArray");
		case MCT_VolumeTexture:
			return TEXT("VolumeTexture");
		case MCT_StaticBool:
			return TEXT("StaticBool");
		case MCT_Unknown:
			return TEXT("Unknown");
		case MCT_MaterialAttributes:
			return TEXT("MaterialAttributes");
		case MCT_TextureExternal:
			return TEXT("TextureExternal");
		case MCT_TextureVirtual:
			return TEXT("TextureVirtual");
		case MCT_SparseVolumeTexture:
			return TEXT("SparseVolumeTexture");
		case MCT_ShadingModel:
			return TEXT("ShadingModel");
		case MCT_Substrate:
			return TEXT("Substrate");
		case MCT_LWCScalar:
			return TEXT("LWCScalar");
		case MCT_LWCVector2:
			return TEXT("LWCVector2");
		case MCT_LWCVector3:
			return TEXT("LWCVector3");
		case MCT_LWCVector4:
			return TEXT("LWCVector4");
		case MCT_Execution:
			return TEXT("Execution");
		case MCT_VoidStatement:
			return TEXT("VoidStatement");
		case MCT_Bool:
			return TEXT("Bool");
		case MCT_UInt1:
			return TEXT("UInt1");
		case MCT_UInt2:
			return TEXT("UInt2");
		case MCT_UInt3:
			return TEXT("UInt3");
		case MCT_UInt4:
			return TEXT("UInt4");
		case MCT_TextureCollection:
			return TEXT("TextureCollection");
		case MCT_TextureMeshPaint:
			return TEXT("TextureMeshPaint");
		case MCT_TextureMaterialCache:
			return TEXT("TextureMaterialCache");
		default:
			return FString::Printf(TEXT("0x%llx"), static_cast<uint64>(ValueType));
		}
	}

	FString GetMaterialExpressionId(const UMaterialExpression* Expression)
	{
		if (Expression == nullptr)
		{
			return FString();
		}

		return Expression->MaterialExpressionGuid.IsValid()
			? Expression->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphensLower)
			: Expression->GetPathName();
	}

	FString GetMaterialExpressionCaption(const UMaterialExpression* Expression)
	{
		if (Expression == nullptr)
		{
			return FString();
		}

		TArray<FString> Captions;
		Expression->GetCaption(Captions);
		return Captions.Num() > 0 ? FString::Join(Captions, TEXT(" | ")) : Expression->GetClass()->GetName();
	}

	FString GetMaterialExpressionOutputName(const UMaterialExpression* Expression, int32 OutputIndex)
	{
		if (Expression == nullptr)
		{
			return FString();
		}

		const TArray<FExpressionOutput>& Outputs = const_cast<UMaterialExpression*>(Expression)->GetOutputs();
		if (!Outputs.IsValidIndex(OutputIndex))
		{
			return FString::Printf(TEXT("Output%d"), OutputIndex);
		}

		const FString OutputName = Outputs[OutputIndex].OutputName.ToString();
		return OutputName.IsEmpty() ? FString::Printf(TEXT("Output%d"), OutputIndex) : OutputName;
	}

	void WriteExportValue(const FUnrealAssistantExportValue& Value, const TSharedRef<TJsonWriter<>>& Writer)
	{
		switch (Value.Type)
		{
		case EUnrealAssistantExportValueType::Bool:
			Writer->WriteValue(Value.BoolValue);
			break;

		case EUnrealAssistantExportValueType::Int64:
			Writer->WriteValue(Value.Int64Value);
			break;

		case EUnrealAssistantExportValueType::Number:
			Writer->WriteValue(Value.NumberValue);
			break;

		case EUnrealAssistantExportValueType::String:
			Writer->WriteValue(Value.StringValue);
			break;

		case EUnrealAssistantExportValueType::StringArray:
			Writer->WriteArrayStart();
			for (const FString& Entry : Value.StringArrayValue)
			{
				Writer->WriteValue(Entry);
			}
			Writer->WriteArrayEnd();
			break;

		case EUnrealAssistantExportValueType::Null:
		default:
			Writer->WriteNull();
			break;
		}
	}

	void WriteStringArrayField(const TCHAR* FieldName, const TArray<FString>& Values, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteArrayStart(FieldName);
		for (const FString& Value : Values)
		{
			Writer->WriteValue(Value);
		}
		Writer->WriteArrayEnd();
	}

	void WriteLinearColorObject(const FLinearColor& Color, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("r"), Color.R);
		Writer->WriteValue(TEXT("g"), Color.G);
		Writer->WriteValue(TEXT("b"), Color.B);
		Writer->WriteValue(TEXT("a"), Color.A);
		Writer->WriteObjectEnd();
	}

	void WriteBlueprintNodeDetailsObject(const TArray<FUnrealAssistantBlueprintNodeDetailExport>& Details, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		for (const FUnrealAssistantBlueprintNodeDetailExport& Detail : Details)
		{
			Writer->WriteIdentifierPrefix(*Detail.Name);
			WriteExportValue(Detail.Value, Writer);
		}
		Writer->WriteObjectEnd();
	}

	void WriteBlueprintPinObject(const FUnrealAssistantBlueprintPinExport& Pin, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("id"), Pin.PinId);
		Writer->WriteValue(TEXT("name"), Pin.Name);
		Writer->WriteValue(TEXT("friendly_name"), Pin.FriendlyName);
		Writer->WriteValue(TEXT("direction"), Pin.Direction);
		Writer->WriteValue(TEXT("index"), Pin.Index);
		Writer->WriteValue(TEXT("type_category"), Pin.TypeCategory);
		Writer->WriteValue(TEXT("type_subcategory"), Pin.TypeSubCategory);
		Writer->WriteValue(TEXT("type_subcategory_object"), Pin.TypeSubCategoryObject);
		Writer->WriteValue(TEXT("type_subcategory_member_name"), Pin.TypeSubCategoryMemberName);
		Writer->WriteValue(TEXT("type_subcategory_member_parent_class"), Pin.TypeSubCategoryMemberParentClass);
		Writer->WriteValue(TEXT("type_container"), Pin.TypeContainer);
		Writer->WriteValue(TEXT("value_category"), Pin.ValueCategory);
		Writer->WriteValue(TEXT("value_subcategory"), Pin.ValueSubCategory);
		Writer->WriteValue(TEXT("value_subcategory_object"), Pin.ValueSubCategoryObject);
		Writer->WriteValue(TEXT("default_value"), Pin.DefaultValue);
		Writer->WriteValue(TEXT("default_text_value"), Pin.DefaultTextValue);
		Writer->WriteValue(TEXT("default_object"), Pin.DefaultObject);
		Writer->WriteValue(TEXT("autogenerated_default_value"), Pin.AutogeneratedDefaultValue);
		Writer->WriteValue(TEXT("tooltip"), Pin.Tooltip);
		Writer->WriteValue(TEXT("connected"), Pin.bConnected);
		Writer->WriteValue(TEXT("hidden"), Pin.bHidden);
		Writer->WriteValue(TEXT("not_connectable"), Pin.bNotConnectable);
		Writer->WriteValue(TEXT("default_value_read_only"), Pin.bDefaultValueIsReadOnly);
		Writer->WriteValue(TEXT("default_value_ignored"), Pin.bDefaultValueIsIgnored);
		Writer->WriteValue(TEXT("advanced_view"), Pin.bAdvancedView);
		Writer->WriteValue(TEXT("orphaned"), Pin.bOrphanedPin);
		Writer->WriteValue(TEXT("reference"), Pin.bReference);
		Writer->WriteValue(TEXT("const"), Pin.bConst);
		Writer->WriteValue(TEXT("container"), Pin.bContainer);
		Writer->WriteValue(TEXT("exec"), Pin.bExec);

		Writer->WriteArrayStart(TEXT("linked_to"));
		for (const FUnrealAssistantBlueprintPinLinkExport& LinkedPin : Pin.LinkedTo)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("node_id"), LinkedPin.NodeId);
			Writer->WriteValue(TEXT("pin_id"), LinkedPin.PinId);
			Writer->WriteValue(TEXT("pin_name"), LinkedPin.PinName);
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteBlueprintNodeObject(const FUnrealAssistantBlueprintNodeExport& Node, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("id"), Node.NodeId);
		Writer->WriteValue(TEXT("name"), Node.Name);
		Writer->WriteValue(TEXT("title"), Node.Title);
		Writer->WriteValue(TEXT("class"), Node.ClassPath);
		Writer->WriteValue(TEXT("object_path"), Node.ObjectPath);
		Writer->WriteValue(TEXT("guid"), Node.NodeGuid);
		Writer->WriteValue(TEXT("tooltip"), Node.Tooltip);
		Writer->WriteValue(TEXT("comment"), Node.Comment);
		Writer->WriteValue(TEXT("enabled_state"), Node.EnabledState);
		Writer->WriteValue(TEXT("advanced_pin_display"), Node.AdvancedPinDisplay);
		Writer->WriteValue(TEXT("semantic_type"), Node.SemanticType);
		Writer->WriteValue(TEXT("error_message"), Node.ErrorMessage);
		Writer->WriteValue(TEXT("enabled"), Node.bEnabled);
		Writer->WriteValue(TEXT("comment_bubble_visible"), Node.bCommentBubbleVisible);
		Writer->WriteValue(TEXT("comment_bubble_pinned"), Node.bCommentBubblePinned);
		Writer->WriteValue(TEXT("can_duplicate_node"), Node.bCanDuplicateNode);
		Writer->WriteValue(TEXT("can_user_delete_node"), Node.bCanUserDeleteNode);
		Writer->WriteValue(TEXT("can_rename_node"), Node.bCanRenameNode);
		Writer->WriteValue(TEXT("has_compiler_message"), Node.bHasCompilerMessage);
		Writer->WriteValue(TEXT("pure"), Node.bPure);
		Writer->WriteValue(TEXT("error_type"), Node.ErrorType);

		Writer->WriteObjectStart(TEXT("position"));
		Writer->WriteValue(TEXT("x"), Node.PositionX);
		Writer->WriteValue(TEXT("y"), Node.PositionY);
		Writer->WriteObjectEnd();

		Writer->WriteObjectStart(TEXT("size"));
		Writer->WriteValue(TEXT("width"), Node.Width);
		Writer->WriteValue(TEXT("height"), Node.Height);
		Writer->WriteObjectEnd();

		Writer->WriteIdentifierPrefix(TEXT("comment_color"));
		WriteLinearColorObject(Node.CommentColor, Writer);
		WriteStringArrayField(TEXT("subgraph_paths"), Node.SubgraphPaths, Writer);

		Writer->WriteObjectStart(TEXT("properties"));
		for (const FUnrealAssistantBlueprintComponentPropertyExport& Property : Node.Properties)
		{
			Writer->WriteIdentifierPrefix(Property.Name);
			WriteExportValue(Property.Value, Writer);
		}
		Writer->WriteObjectEnd();

		Writer->WriteIdentifierPrefix(TEXT("details"));
		WriteBlueprintNodeDetailsObject(Node.Details, Writer);

		Writer->WriteArrayStart(TEXT("pins"));
		for (const FUnrealAssistantBlueprintPinExport& Pin : Node.Pins)
		{
			WriteBlueprintPinObject(Pin, Writer);
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteBlueprintGraphObject(const FUnrealAssistantBlueprintGraphExport& Graph, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), Graph.Name);
		Writer->WriteValue(TEXT("object_path"), Graph.ObjectPath);
		Writer->WriteValue(TEXT("graph_class"), Graph.GraphClass);
		Writer->WriteValue(TEXT("schema_class"), Graph.SchemaClass);
		Writer->WriteValue(TEXT("graph_guid"), Graph.GraphGuid);
		Writer->WriteValue(TEXT("parent_graph_path"), Graph.ParentGraphPath);
		Writer->WriteValue(TEXT("owner_node_id"), Graph.OwnerNodeId);
		Writer->WriteValue(TEXT("depth"), Graph.Depth);
		Writer->WriteValue(TEXT("node_count"), Graph.NodeCount);
		Writer->WriteValue(TEXT("link_count"), Graph.LinkCount);
		Writer->WriteValue(TEXT("subgraph_count"), Graph.SubgraphCount);
		Writer->WriteValue(TEXT("editable"), Graph.bEditable);
		Writer->WriteValue(TEXT("allow_deletion"), Graph.bAllowDeletion);
		Writer->WriteValue(TEXT("allow_renaming"), Graph.bAllowRenaming);
		WriteStringArrayField(TEXT("subgraph_paths"), Graph.SubgraphPaths, Writer);

		Writer->WriteArrayStart(TEXT("nodes"));
		for (const FUnrealAssistantBlueprintNodeExport& Node : Graph.Nodes)
		{
			WriteBlueprintNodeObject(Node, Writer);
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("links"));
		for (const FUnrealAssistantBlueprintLinkExport& Link : Graph.Links)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("source_node_id"), Link.SourceNodeId);
			Writer->WriteValue(TEXT("source_pin_id"), Link.SourcePinId);
			Writer->WriteValue(TEXT("source_pin_name"), Link.SourcePinName);
			Writer->WriteValue(TEXT("target_node_id"), Link.TargetNodeId);
			Writer->WriteValue(TEXT("target_pin_id"), Link.TargetPinId);
			Writer->WriteValue(TEXT("target_pin_name"), Link.TargetPinName);
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("subgraphs"));
		for (const FUnrealAssistantBlueprintGraphExport& Subgraph : Graph.Subgraphs)
		{
			WriteBlueprintGraphObject(Subgraph, Writer);
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteVector4dObject(const FVector4d& Vector, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("x"), Vector.X);
		Writer->WriteValue(TEXT("y"), Vector.Y);
		Writer->WriteValue(TEXT("z"), Vector.Z);
		Writer->WriteValue(TEXT("w"), Vector.W);
		Writer->WriteObjectEnd();
	}

	void WriteParameterChannelNamesObject(const FParameterChannelNames& ChannelNames, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("r"), ChannelNames.R.ToString());
		Writer->WriteValue(TEXT("g"), ChannelNames.G.ToString());
		Writer->WriteValue(TEXT("b"), ChannelNames.B.ToString());
		Writer->WriteValue(TEXT("a"), ChannelNames.A.ToString());
		Writer->WriteObjectEnd();
	}

	void WriteStaticComponentMaskObject(const FStaticComponentMaskValue& Mask, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("r"), Mask.R);
		Writer->WriteValue(TEXT("g"), Mask.G);
		Writer->WriteValue(TEXT("b"), Mask.B);
		Writer->WriteValue(TEXT("a"), Mask.A);
		Writer->WriteObjectEnd();
	}

	FString GetGuidString(const FGuid& Guid)
	{
		return Guid.IsValid() ? Guid.ToString(EGuidFormats::DigitsWithHyphensLower) : FString();
	}

	void WriteVectorObject(const FVector& Vector, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("x"), Vector.X);
		Writer->WriteValue(TEXT("y"), Vector.Y);
		Writer->WriteValue(TEXT("z"), Vector.Z);
		Writer->WriteObjectEnd();
	}

	void WriteVector2DObject(const FVector2D& Vector, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("x"), Vector.X);
		Writer->WriteValue(TEXT("y"), Vector.Y);
		Writer->WriteObjectEnd();
	}

	void WriteRotatorObject(const FRotator& Rotator, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("pitch"), Rotator.Pitch);
		Writer->WriteValue(TEXT("yaw"), Rotator.Yaw);
		Writer->WriteValue(TEXT("roll"), Rotator.Roll);
		Writer->WriteObjectEnd();
	}

	void WriteTransformObject(const FTransform& Transform, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("location"));
		WriteVectorObject(Transform.GetLocation(), Writer);
		Writer->WriteIdentifierPrefix(TEXT("rotation"));
		WriteRotatorObject(Transform.Rotator(), Writer);
		Writer->WriteIdentifierPrefix(TEXT("scale"));
		WriteVectorObject(Transform.GetScale3D(), Writer);
		Writer->WriteObjectEnd();
	}

	void WriteBoxObject(const FBox& Box, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("min"));
		WriteVectorObject(Box.Min, Writer);
		Writer->WriteIdentifierPrefix(TEXT("max"));
		WriteVectorObject(Box.Max, Writer);
		Writer->WriteObjectEnd();
	}

	void WriteBoundsObject(const FBoxSphereBounds& Bounds, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("origin"));
		WriteVectorObject(Bounds.Origin, Writer);
		Writer->WriteIdentifierPrefix(TEXT("box_extent"));
		WriteVectorObject(Bounds.BoxExtent, Writer);
		Writer->WriteValue(TEXT("sphere_radius"), Bounds.SphereRadius);
		Writer->WriteObjectEnd();
	}

	bool HasCurveDefaultValue(const FRealCurve& Curve)
	{
		return Curve.GetDefaultValue() != MAX_flt;
	}

	void WriteRichCurveRangeObject(const FRichCurve& Curve, bool bWriteTimeRange, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		if (Curve.GetNumKeys() > 0)
		{
			float MinValue = 0.0f;
			float MaxValue = 0.0f;
			if (bWriteTimeRange)
			{
				Curve.GetTimeRange(MinValue, MaxValue);
			}
			else
			{
				Curve.GetValueRange(MinValue, MaxValue);
			}

			Writer->WriteValue(TEXT("has_range"), true);
			Writer->WriteValue(TEXT("min"), MinValue);
			Writer->WriteValue(TEXT("max"), MaxValue);
		}
		else
		{
			Writer->WriteValue(TEXT("has_range"), false);
		}
		Writer->WriteObjectEnd();
	}

	void WriteRichCurveKeyObject(const FRichCurveKey& Key, int32 KeyIndex, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), KeyIndex);
		Writer->WriteValue(TEXT("time"), Key.Time);
		Writer->WriteValue(TEXT("value"), Key.Value);
		Writer->WriteValue(TEXT("interp_mode"), GetEnumValueName(Key.InterpMode.GetValue()));
		Writer->WriteValue(TEXT("tangent_mode"), GetEnumValueName(Key.TangentMode.GetValue()));
		Writer->WriteValue(TEXT("tangent_weight_mode"), GetEnumValueName(Key.TangentWeightMode.GetValue()));
		Writer->WriteValue(TEXT("arrive_tangent"), Key.ArriveTangent);
		Writer->WriteValue(TEXT("arrive_tangent_weight"), Key.ArriveTangentWeight);
		Writer->WriteValue(TEXT("leave_tangent"), Key.LeaveTangent);
		Writer->WriteValue(TEXT("leave_tangent_weight"), Key.LeaveTangentWeight);
		Writer->WriteObjectEnd();
	}

	void WriteRichCurveSummaryFields(const FRichCurve& Curve, const TSharedRef<TJsonWriter<>>& Writer)
	{
		const bool bHasDefaultValue = HasCurveDefaultValue(Curve);

		Writer->WriteValue(TEXT("key_count"), Curve.GetNumKeys());
		Writer->WriteValue(TEXT("has_any_data"), Curve.HasAnyData());
		Writer->WriteValue(TEXT("is_constant"), Curve.IsConstant());
		Writer->WriteValue(TEXT("has_default_value"), bHasDefaultValue);
		if (bHasDefaultValue)
		{
			Writer->WriteValue(TEXT("default_value"), Curve.GetDefaultValue());
		}

		Writer->WriteValue(TEXT("pre_infinity_extrap"), GetEnumValueName(Curve.PreInfinityExtrap.GetValue()));
		Writer->WriteValue(TEXT("post_infinity_extrap"), GetEnumValueName(Curve.PostInfinityExtrap.GetValue()));

		Writer->WriteIdentifierPrefix(TEXT("time_range"));
		WriteRichCurveRangeObject(Curve, true, Writer);

		Writer->WriteIdentifierPrefix(TEXT("value_range"));
		WriteRichCurveRangeObject(Curve, false, Writer);
	}

	void WriteRichCurveKeysArray(const FRichCurve& Curve, const TSharedRef<TJsonWriter<>>& Writer)
	{
		const TArray<FRichCurveKey>& Keys = Curve.GetConstRefOfKeys();
		for (int32 KeyIndex = 0; KeyIndex < Keys.Num(); ++KeyIndex)
		{
			WriteRichCurveKeyObject(Keys[KeyIndex], KeyIndex, Writer);
		}
	}

	void WriteRichCurveObject(const FRichCurve& Curve, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		WriteRichCurveSummaryFields(Curve, Writer);

		Writer->WriteArrayStart(TEXT("keys"));
		WriteRichCurveKeysArray(Curve, Writer);
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteColorObject(const FColor& Color, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("r"), static_cast<int32>(Color.R));
		Writer->WriteValue(TEXT("g"), static_cast<int32>(Color.G));
		Writer->WriteValue(TEXT("b"), static_cast<int32>(Color.B));
		Writer->WriteValue(TEXT("a"), static_cast<int32>(Color.A));
		Writer->WriteObjectEnd();
	}

	void WriteIntPointObject(const FIntPoint& Value, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("x"), Value.X);
		Writer->WriteValue(TEXT("y"), Value.Y);
		Writer->WriteObjectEnd();
	}

	void WriteIntVectorObject(const FIntVector& Value, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("x"), Value.X);
		Writer->WriteValue(TEXT("y"), Value.Y);
		Writer->WriteValue(TEXT("z"), Value.Z);
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraVariableBaseObject(const FNiagaraVariableBase& Variable, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), Variable.GetName().ToString());
		Writer->WriteValue(TEXT("type"), Variable.GetType().GetNameText().ToString());
		Writer->WriteValue(TEXT("size_bytes"), Variable.GetSizeInBytes());
		Writer->WriteValue(TEXT("is_data_interface"), Variable.IsDataInterface());
		Writer->WriteValue(TEXT("is_uobject"), Variable.IsUObject());
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraVariableObject(const FNiagaraVariable& Variable, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), Variable.GetName().ToString());
		Writer->WriteValue(TEXT("type"), Variable.GetType().GetNameText().ToString());
		Writer->WriteValue(TEXT("size_bytes"), Variable.GetSizeInBytes());
		Writer->WriteValue(TEXT("is_data_interface"), Variable.IsDataInterface());
		Writer->WriteValue(TEXT("is_uobject"), Variable.IsUObject());
		Writer->WriteValue(TEXT("has_allocated_data"), Variable.IsDataAllocated());
		if (Variable.IsDataAllocated())
		{
			Writer->WriteValue(TEXT("value"), Variable.GetType().ToString(Variable.GetData()));
		}
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraAssetVersionObject(const FNiagaraAssetVersion& Version, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("major"), Version.MajorVersion);
		Writer->WriteValue(TEXT("minor"), Version.MinorVersion);
		Writer->WriteValue(TEXT("guid"), GetGuidString(Version.VersionGuid));
		Writer->WriteValue(TEXT("visible_in_selector"), Version.bIsVisibleInVersionSelector);
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraParameterObject(const FNiagaraVariable& Parameter, const FNiagaraParameterStore* Store, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), Parameter.GetName().ToString());
		Writer->WriteValue(TEXT("type"), Parameter.GetType().GetNameText().ToString());
		Writer->WriteValue(TEXT("size_bytes"), Parameter.GetSizeInBytes());
		Writer->WriteValue(TEXT("is_data_interface"), Parameter.IsDataInterface());
		Writer->WriteValue(TEXT("is_uobject"), Parameter.IsUObject());

		if (Store != nullptr)
		{
			if (Parameter.IsDataInterface())
			{
				const UObject* DataInterface = Store->GetDataInterface(Parameter);
				Writer->WriteValue(TEXT("value"), GetStableAssetReference(DataInterface));
				Writer->WriteValue(TEXT("object_class"), DataInterface != nullptr ? DataInterface->GetClass()->GetPathName() : FString());
			}
			else if (Parameter.IsUObject())
			{
				const UObject* ObjectValue = Store->GetUObject(Parameter);
				Writer->WriteValue(TEXT("value"), GetStableAssetReference(ObjectValue));
				Writer->WriteValue(TEXT("object_class"), ObjectValue != nullptr ? ObjectValue->GetClass()->GetPathName() : FString());
			}
			else if (const uint8* ValuePtr = Store->GetParameterData(Parameter))
			{
				Writer->WriteValue(TEXT("value"), Parameter.GetType().ToString(ValuePtr));
			}
		}
		else if (Parameter.IsDataAllocated())
		{
			Writer->WriteValue(TEXT("value"), Parameter.GetType().ToString(Parameter.GetData()));
		}

		Writer->WriteObjectEnd();
	}

	bool IsSupportedNiagaraParameterCollectionDefinitionType(const FNiagaraVariable& Parameter)
	{
		const FNiagaraTypeDefinition& Type = Parameter.GetType();
		return Type == FNiagaraTypeDefinition::GetBoolDef()
			|| Type == FNiagaraTypeDefinition::GetFloatDef()
			|| Type == FNiagaraTypeDefinition::GetIntDef()
			|| Type == FNiagaraTypeDefinition::GetVec2Def()
			|| Type == FNiagaraTypeDefinition::GetVec3Def()
			|| Type == FNiagaraTypeDefinition::GetVec4Def()
			|| Type == FNiagaraTypeDefinition::GetColorDef()
			|| Type == FNiagaraTypeDefinition::GetQuatDef();
	}

	void WriteNiagaraParameterStoreArray(const FNiagaraParameterStore& Store, const TSharedRef<TJsonWriter<>>& Writer)
	{
		TArray<FNiagaraVariable> Parameters;
		Store.GetParameters(Parameters);
		Algo::Sort(Parameters, [](const FNiagaraVariable& Left, const FNiagaraVariable& Right)
		{
			return Left.GetName().LexicalLess(Right.GetName());
		});

		for (const FNiagaraVariable& Parameter : Parameters)
		{
			WriteNiagaraParameterObject(Parameter, &Store, Writer);
		}
	}

	void WriteNiagaraDataInterfaceEmitterBindingObject(const FNiagaraDataInterfaceEmitterBinding& Binding, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("binding_mode"), GetEnumValueName(Binding.BindingMode));
		Writer->WriteValue(TEXT("emitter_name"), Binding.EmitterName.ToString());
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraParameterBindingObject(const FNiagaraParameterBinding& Binding, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("resolved_parameter"));
		WriteNiagaraVariableBaseObject(Binding.ResolvedParameter, Writer);
#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("binding"), Binding.ToString());
#endif
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraParameterBindingWithValueObject(const FNiagaraParameterBindingWithValue& Binding, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("resolved_parameter"));
		WriteNiagaraVariableBaseObject(Binding.ResolvedParameter, Writer);
#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("binding"), Binding.ToString());
		Writer->WriteValue(TEXT("has_default_value"), Binding.HasDefaultValueEditorOnly());
		const TConstArrayView<uint8> DefaultValue = Binding.GetDefaultValueArray();
		if (Binding.ResolvedParameter.IsValid() && DefaultValue.Num() == Binding.ResolvedParameter.GetSizeInBytes() && DefaultValue.Num() > 0)
		{
			Writer->WriteValue(TEXT("default_value"), Binding.ResolvedParameter.GetType().ToString(DefaultValue.GetData()));
		}
#endif
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraVariableDataInterfaceBindingObject(const FNiagaraVariableDataInterfaceBinding& Binding, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("bound_variable"));
		WriteNiagaraVariableObject(Binding.BoundVariable, Writer);
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraVariableAttributeBindingObject(const FNiagaraVariableAttributeBinding& Binding, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("root_variable"));
		WriteNiagaraVariableObject(Binding.GetDefaultValueString().IsEmpty() ? FNiagaraVariable(Binding.GetType(), Binding.GetParamMapBindableVariable().GetName()) : FNiagaraVariable(Binding.GetType(), Binding.GetParamMapBindableVariable().GetName()), Writer);
		Writer->WriteIdentifierPrefix(TEXT("param_map_variable"));
		WriteNiagaraVariableBaseObject(Binding.GetParamMapBindableVariable(), Writer);
		const FNiagaraVariableBase DataSetBindableVariable = Binding.GetDataSetBindableVariable();
		Writer->WriteIdentifierPrefix(TEXT("data_set_variable"));
		WriteNiagaraVariableBaseObject(DataSetBindableVariable, Writer);
		Writer->WriteValue(TEXT("binding_source_mode"), GetEnumValueName(Binding.GetBindingSourceMode()));
		Writer->WriteValue(TEXT("binding_exists_on_source"), Binding.DoesBindingExistOnSource());
		Writer->WriteValue(TEXT("is_particle_binding"), Binding.IsParticleBinding());
#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("default_value"), Binding.GetDefaultValueString());
#endif
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraMaterialAttributeBindingObject(const FNiagaraMaterialAttributeBinding& Binding, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("material_parameter_name"), Binding.MaterialParameterName.ToString());
		Writer->WriteIdentifierPrefix(TEXT("niagara_variable"));
		WriteNiagaraVariableBaseObject(Binding.NiagaraVariable, Writer);
		Writer->WriteIdentifierPrefix(TEXT("resolved_niagara_variable"));
		WriteNiagaraVariableBaseObject(Binding.ResolvedNiagaraVariable, Writer);
		Writer->WriteIdentifierPrefix(TEXT("niagara_child_variable"));
		WriteNiagaraVariableBaseObject(Binding.NiagaraChildVariable, Writer);
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraScriptObject(const UNiagaraScript* Script, const TSharedRef<TJsonWriter<>>& Writer, const FGuid* VersionGuid = nullptr)
	{
		if (Script == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("asset_path"), GetStableAssetReference(Script));
		Writer->WriteValue(TEXT("object_path"), Script->GetPathName());
		Writer->WriteValue(TEXT("name"), Script->GetName());
		Writer->WriteValue(TEXT("usage"), GetEnumValueName(Script->GetUsage()));
		Writer->WriteValue(TEXT("usage_id"), GetGuidString(Script->GetUsageId()));

		TArray<FNiagaraVariable> RapidIterationParameters;
		Script->RapidIterationParameters.GetParameters(RapidIterationParameters);
		Writer->WriteValue(TEXT("rapid_iteration_parameter_count"), RapidIterationParameters.Num());

#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("versioning_enabled"), Script->IsVersioningEnabled());
		const FNiagaraAssetVersion ExposedVersion = Script->GetExposedVersion();
		Writer->WriteObjectStart(TEXT("exposed_version"));
		Writer->WriteValue(TEXT("major"), ExposedVersion.MajorVersion);
		Writer->WriteValue(TEXT("minor"), ExposedVersion.MinorVersion);
		Writer->WriteValue(TEXT("guid"), GetGuidString(ExposedVersion.VersionGuid));
		Writer->WriteValue(TEXT("visible_in_selector"), ExposedVersion.bIsVisibleInVersionSelector);
		Writer->WriteObjectEnd();

		const UNiagaraScriptSourceBase* Source = VersionGuid != nullptr && VersionGuid->IsValid()
			? Script->GetSource(*VersionGuid)
			: Script->GetLatestSource();
		Writer->WriteValue(TEXT("source"), GetStableAssetReference(Source));
#endif

		Writer->WriteObjectEnd();
	}

	void WriteNiagaraEventReceiverObject(const FNiagaraEventReceiverProperties& Receiver, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), Receiver.Name.ToString());
		Writer->WriteValue(TEXT("source_event_generator"), Receiver.SourceEventGenerator.ToString());
		Writer->WriteValue(TEXT("source_emitter"), Receiver.SourceEmitter.ToString());
		Writer->WriteObjectEnd();
	}

	void WriteNiagaraEventGeneratorObject(const FNiagaraEventGeneratorProperties& Generator, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("id"), Generator.ID.ToString());
		Writer->WriteValue(TEXT("max_events_per_frame"), Generator.MaxEventsPerFrame);
		Writer->WriteArrayStart(TEXT("variables"));
		for (const FNiagaraVariable& Variable : Generator.DataSetCompiledData.Variables)
		{
			WriteNiagaraVariableObject(Variable, Writer);
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	bool ShouldWriteReflectedProperty(const FProperty* Property)
	{
		return Property != nullptr
			&& Property->HasAnyPropertyFlags(CPF_Edit)
			&& !Property->HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient | CPF_Parm | CPF_ReturnParm);
	}

	bool WriteReflectedValue(const FProperty* Property, const void* ValuePtr, const TSharedRef<TJsonWriter<>>& Writer, int32 Depth, bool bWriteNamedField = true);

	bool WriteReflectedStructPropertiesObject(const UStruct* Struct, const void* Container, const TSharedRef<TJsonWriter<>>& Writer, int32 Depth)
	{
		if (Struct == nullptr || Container == nullptr || Depth < 0)
		{
			return false;
		}

		Writer->WriteObjectStart();
		bool bWroteAny = false;
		for (TFieldIterator<FProperty> PropertyIt(Struct, EFieldIterationFlags::IncludeSuper); PropertyIt; ++PropertyIt)
		{
			const FProperty* Property = *PropertyIt;
			if (!ShouldWriteReflectedProperty(Property))
			{
				continue;
			}

			const void* PropertyValue = Property->ContainerPtrToValuePtr<void>(const_cast<void*>(Container));
			if (!WriteReflectedValue(Property, PropertyValue, Writer, Depth - 1, true))
			{
				continue;
			}

			bWroteAny = true;
		}
		Writer->WriteObjectEnd();
		return bWroteAny;
	}

	bool WriteReflectedValue(const FProperty* Property, const void* ValuePtr, const TSharedRef<TJsonWriter<>>& Writer, int32 Depth, bool bWriteNamedField)
	{
		if (Property == nullptr || ValuePtr == nullptr)
		{
			return false;
		}

		const FString FieldName = Property->GetName();

		if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(Property))
		{
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, BoolProperty->GetPropertyValue(ValuePtr));
			}
			else
			{
				Writer->WriteValue(BoolProperty->GetPropertyValue(ValuePtr));
			}
			return true;
		}

		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			const UEnum* Enum = EnumProperty->GetEnum();
			const int64 EnumValue = EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(ValuePtr);
				if (bWriteNamedField)
				{
					Writer->WriteValue(FieldName, Enum != nullptr ? Enum->GetNameStringByValue(EnumValue) : LexToString(EnumValue));
				}
				else
				{
					Writer->WriteValue(Enum != nullptr ? Enum->GetNameStringByValue(EnumValue) : LexToString(EnumValue));
				}
			return true;
		}

		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			const uint8 ByteValue = ByteProperty->GetPropertyValue(ValuePtr);
			if (const UEnum* Enum = ByteProperty->Enum)
			{
				if (bWriteNamedField)
				{
					Writer->WriteValue(FieldName, Enum->GetNameStringByValue(ByteValue));
				}
				else
				{
					Writer->WriteValue(Enum->GetNameStringByValue(ByteValue));
				}
			}
			else
			{
				if (bWriteNamedField)
				{
					Writer->WriteValue(FieldName, static_cast<int32>(ByteValue));
				}
				else
				{
					Writer->WriteValue(static_cast<int32>(ByteValue));
				}
			}
			return true;
		}

		if (const FNumericProperty* NumericProperty = CastField<FNumericProperty>(Property))
		{
			if (NumericProperty->IsFloatingPoint())
			{
				if (bWriteNamedField)
				{
					Writer->WriteValue(FieldName, NumericProperty->GetFloatingPointPropertyValue(ValuePtr));
				}
				else
				{
					Writer->WriteValue(NumericProperty->GetFloatingPointPropertyValue(ValuePtr));
				}
			}
			else if (CastField<const FUInt16Property>(Property) != nullptr
				|| CastField<const FUInt32Property>(Property) != nullptr
				|| CastField<const FUInt64Property>(Property) != nullptr)
			{
				if (bWriteNamedField)
				{
					Writer->WriteValue(FieldName, static_cast<int64>(NumericProperty->GetUnsignedIntPropertyValue(ValuePtr)));
				}
				else
				{
					Writer->WriteValue(static_cast<int64>(NumericProperty->GetUnsignedIntPropertyValue(ValuePtr)));
				}
			}
			else
			{
				if (bWriteNamedField)
				{
					Writer->WriteValue(FieldName, NumericProperty->GetSignedIntPropertyValue(ValuePtr));
				}
				else
				{
					Writer->WriteValue(NumericProperty->GetSignedIntPropertyValue(ValuePtr));
				}
			}
			return true;
		}

		if (const FNameProperty* NameProperty = CastField<FNameProperty>(Property))
		{
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, NameProperty->GetPropertyValue(ValuePtr).ToString());
			}
			else
			{
				Writer->WriteValue(NameProperty->GetPropertyValue(ValuePtr).ToString());
			}
			return true;
		}

		if (const FStrProperty* StrProperty = CastField<FStrProperty>(Property))
		{
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, StrProperty->GetPropertyValue(ValuePtr));
			}
			else
			{
				Writer->WriteValue(StrProperty->GetPropertyValue(ValuePtr));
			}
			return true;
		}

		if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
		{
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, TextProperty->GetPropertyValue(ValuePtr).ToString());
			}
			else
			{
				Writer->WriteValue(TextProperty->GetPropertyValue(ValuePtr).ToString());
			}
			return true;
		}

		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			const UClass* ClassValue = Cast<UClass>(ClassProperty->GetObjectPropertyValue(ValuePtr));
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, ClassValue != nullptr ? ClassValue->GetPathName() : FString());
			}
			else
			{
				Writer->WriteValue(ClassValue != nullptr ? ClassValue->GetPathName() : FString());
			}
			return true;
		}

		if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			const FSoftObjectPath Path = SoftObjectProperty->GetPropertyValue(ValuePtr).ToSoftObjectPath();
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, Path.IsValid() ? Path.ToString() : FString());
			}
			else
			{
				Writer->WriteValue(Path.IsValid() ? Path.ToString() : FString());
			}
			return true;
		}

		if (const FSoftClassProperty* SoftClassProperty = CastField<FSoftClassProperty>(Property))
		{
			const FSoftObjectPath Path = SoftClassProperty->GetPropertyValue(ValuePtr).ToSoftObjectPath();
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, Path.IsValid() ? Path.ToString() : FString());
			}
			else
			{
				Writer->WriteValue(Path.IsValid() ? Path.ToString() : FString());
			}
			return true;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			const UObject* ObjectValue = ObjectProperty->GetObjectPropertyValue(ValuePtr);
			if (bWriteNamedField)
			{
				Writer->WriteValue(FieldName, GetStableAssetReference(ObjectValue));
			}
			else
			{
				Writer->WriteValue(GetStableAssetReference(ObjectValue));
			}
			return true;
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (Depth < 0)
			{
				return false;
			}

			FScriptArrayHelper ArrayHelper(ArrayProperty, ValuePtr);
			if (bWriteNamedField)
			{
				Writer->WriteArrayStart(FieldName);
			}
			else
			{
				Writer->WriteArrayStart();
			}
			for (int32 Index = 0; Index < ArrayHelper.Num(); ++Index)
			{
				if (!WriteReflectedValue(ArrayProperty->Inner, ArrayHelper.GetRawPtr(Index), Writer, Depth, false))
				{
					Writer->WriteNull();
				}
			}
			Writer->WriteArrayEnd();
			return true;
		}

		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			const UScriptStruct* Struct = StructProperty->Struct;
			const void* StructValuePtr = ValuePtr;
			if (Struct == TBaseStructure<FVector>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteVectorObject(*static_cast<const FVector*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FVector2D>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteVector2DObject(*static_cast<const FVector2D*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FRotator>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteRotatorObject(*static_cast<const FRotator*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FTransform>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteTransformObject(*static_cast<const FTransform*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FLinearColor>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteLinearColorObject(*static_cast<const FLinearColor*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FColor>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteColorObject(*static_cast<const FColor*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FIntPoint>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteIntPointObject(*static_cast<const FIntPoint*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FIntVector>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteIntVectorObject(*static_cast<const FIntVector*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == TBaseStructure<FGuid>::Get())
			{
				if (bWriteNamedField)
				{
					Writer->WriteValue(FieldName, GetGuidString(*static_cast<const FGuid*>(StructValuePtr)));
				}
				else
				{
					Writer->WriteValue(GetGuidString(*static_cast<const FGuid*>(StructValuePtr)));
				}
				return true;
			}
			if (Struct == FNiagaraVariableBase::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraVariableBaseObject(*static_cast<const FNiagaraVariableBase*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraVariable::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraVariableObject(*static_cast<const FNiagaraVariable*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraDataInterfaceEmitterBinding::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraDataInterfaceEmitterBindingObject(*static_cast<const FNiagaraDataInterfaceEmitterBinding*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraParameterBinding::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraParameterBindingObject(*static_cast<const FNiagaraParameterBinding*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraParameterBindingWithValue::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraParameterBindingWithValueObject(*static_cast<const FNiagaraParameterBindingWithValue*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraVariableAttributeBinding::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraVariableAttributeBindingObject(*static_cast<const FNiagaraVariableAttributeBinding*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraMaterialAttributeBinding::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraMaterialAttributeBindingObject(*static_cast<const FNiagaraMaterialAttributeBinding*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraVariableDataInterfaceBinding::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraVariableDataInterfaceBindingObject(*static_cast<const FNiagaraVariableDataInterfaceBinding*>(StructValuePtr), Writer);
				return true;
			}
			if (Struct == FNiagaraAssetVersion::StaticStruct())
			{
				if (bWriteNamedField)
				{
					Writer->WriteIdentifierPrefix(FieldName);
				}
				WriteNiagaraAssetVersionObject(*static_cast<const FNiagaraAssetVersion*>(StructValuePtr), Writer);
				return true;
			}

			if (Depth < 0)
			{
				return false;
			}

			if (bWriteNamedField)
			{
				Writer->WriteIdentifierPrefix(FieldName);
			}
			return WriteReflectedStructPropertiesObject(Struct, StructValuePtr, Writer, Depth);
		}

		return false;
	}

	void WriteReflectedEditableUObjectPropertiesObject(const UObject* Object, const TSharedRef<TJsonWriter<>>& Writer, int32 Depth)
	{
		if (Object == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		WriteReflectedStructPropertiesObject(Object->GetClass(), Object, Writer, Depth);
	}

	void WriteWidgetStructurePropertiesObject(const UWidget* Widget, const TSharedRef<TJsonWriter<>>& Writer, int32 Depth)
	{
		if (Widget == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Writer->WriteObjectStart();
		for (TFieldIterator<FProperty> PropertyIt(Widget->GetClass(), EFieldIterationFlags::IncludeSuper); PropertyIt; ++PropertyIt)
		{
			const FProperty* Property = *PropertyIt;
			if (!ShouldWriteReflectedProperty(Property) || Property->GetFName() == GET_MEMBER_NAME_CHECKED(UWidget, Slot))
			{
				continue;
			}

			const void* PropertyValue = Property->ContainerPtrToValuePtr<void>(const_cast<UWidget*>(Widget));
			WriteReflectedValue(Property, PropertyValue, Writer, Depth - 1, true);
		}
		Writer->WriteObjectEnd();
	}

	FString GetHorizontalAlignmentName(EHorizontalAlignment Alignment)
	{
		switch (Alignment)
		{
		case HAlign_Fill:
			return TEXT("Fill");
		case HAlign_Left:
			return TEXT("Left");
		case HAlign_Center:
			return TEXT("Center");
		case HAlign_Right:
			return TEXT("Right");
		default:
			return LexToString(static_cast<int32>(Alignment));
		}
	}

	FString GetVerticalAlignmentName(EVerticalAlignment Alignment)
	{
		switch (Alignment)
		{
		case VAlign_Fill:
			return TEXT("Fill");
		case VAlign_Top:
			return TEXT("Top");
		case VAlign_Center:
			return TEXT("Center");
		case VAlign_Bottom:
			return TEXT("Bottom");
		default:
			return LexToString(static_cast<int32>(Alignment));
		}
	}

	FString GetSlateSizeRuleName(ESlateSizeRule::Type SizeRule)
	{
		switch (SizeRule)
		{
		case ESlateSizeRule::Automatic:
			return TEXT("Automatic");
		case ESlateSizeRule::Fill:
			return TEXT("Fill");
		default:
			return LexToString(static_cast<int32>(SizeRule));
		}
	}

	void WriteMarginObject(const FMargin& Margin, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("left"), Margin.Left);
		Writer->WriteValue(TEXT("top"), Margin.Top);
		Writer->WriteValue(TEXT("right"), Margin.Right);
		Writer->WriteValue(TEXT("bottom"), Margin.Bottom);
		Writer->WriteObjectEnd();
	}

	void WriteAnchorsObject(const FAnchors& Anchors, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteIdentifierPrefix(TEXT("minimum"));
		WriteVector2DObject(Anchors.Minimum, Writer);
		Writer->WriteIdentifierPrefix(TEXT("maximum"));
		WriteVector2DObject(Anchors.Maximum, Writer);
		Writer->WriteValue(TEXT("is_stretched_horizontally"), Anchors.Minimum.X != Anchors.Maximum.X);
		Writer->WriteValue(TEXT("is_stretched_vertically"), Anchors.Minimum.Y != Anchors.Maximum.Y);
		Writer->WriteObjectEnd();
	}

	void WriteSlateChildSizeObject(const FSlateChildSize& Size, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("value"), Size.Value);
		Writer->WriteValue(TEXT("size_rule"), GetSlateSizeRuleName(Size.SizeRule.GetValue()));
		Writer->WriteObjectEnd();
	}

	void WriteWidgetSlotLayoutObject(const UPanelSlot* Slot, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		if (Slot == nullptr)
		{
			Writer->WriteValue(TEXT("kind"), TEXT("None"));
			Writer->WriteObjectEnd();
			return;
		}

		Writer->WriteValue(TEXT("kind"), GetClassShortNameFromPathString(Slot->GetClass()->GetPathName()));

		if (const UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("position"));
			WriteVector2DObject(CanvasSlot->GetPosition(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("size"));
			WriteVector2DObject(CanvasSlot->GetSize(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("offsets"));
			WriteMarginObject(CanvasSlot->GetOffsets(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("anchors"));
			WriteAnchorsObject(CanvasSlot->GetAnchors(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("alignment"));
			WriteVector2DObject(CanvasSlot->GetAlignment(), Writer);
			Writer->WriteValue(TEXT("auto_size"), CanvasSlot->GetAutoSize());
			Writer->WriteValue(TEXT("z_order"), CanvasSlot->GetZOrder());
		}
		else if (const UHorizontalBoxSlot* HorizontalBoxSlot = Cast<UHorizontalBoxSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(HorizontalBoxSlot->GetPadding(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("size"));
			WriteSlateChildSizeObject(HorizontalBoxSlot->GetSize(), Writer);
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(HorizontalBoxSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(HorizontalBoxSlot->GetVerticalAlignment()));
		}
		else if (const UVerticalBoxSlot* VerticalBoxSlot = Cast<UVerticalBoxSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(VerticalBoxSlot->GetPadding(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("size"));
			WriteSlateChildSizeObject(VerticalBoxSlot->GetSize(), Writer);
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(VerticalBoxSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(VerticalBoxSlot->GetVerticalAlignment()));
		}
		else if (const UOverlaySlot* OverlaySlot = Cast<UOverlaySlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(OverlaySlot->GetPadding(), Writer);
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(OverlaySlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(OverlaySlot->GetVerticalAlignment()));
		}
		else if (const UBorderSlot* BorderSlot = Cast<UBorderSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(BorderSlot->GetPadding(), Writer);
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(BorderSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(BorderSlot->GetVerticalAlignment()));
		}
		else if (const USizeBoxSlot* SizeBoxSlot = Cast<USizeBoxSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(SizeBoxSlot->GetPadding(), Writer);
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(SizeBoxSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(SizeBoxSlot->GetVerticalAlignment()));
		}
		else if (const UScaleBoxSlot* ScaleBoxSlot = Cast<UScaleBoxSlot>(Slot))
		{
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(ScaleBoxSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(ScaleBoxSlot->GetVerticalAlignment()));
		}
		else if (const UScrollBoxSlot* ScrollBoxSlot = Cast<UScrollBoxSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(ScrollBoxSlot->GetPadding(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("size"));
			WriteSlateChildSizeObject(ScrollBoxSlot->GetSize(), Writer);
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(ScrollBoxSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(ScrollBoxSlot->GetVerticalAlignment()));
		}
		else if (const UWrapBoxSlot* WrapBoxSlot = Cast<UWrapBoxSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(WrapBoxSlot->GetPadding(), Writer);
			Writer->WriteValue(TEXT("fill_span_when_less_than"), WrapBoxSlot->GetFillSpanWhenLessThan());
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(WrapBoxSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(WrapBoxSlot->GetVerticalAlignment()));
			Writer->WriteValue(TEXT("fill_empty_space"), WrapBoxSlot->DoesFillEmptySpace());
			Writer->WriteValue(TEXT("force_new_line"), WrapBoxSlot->DoesForceNewLine());
		}
		else if (const UGridSlot* GridSlot = Cast<UGridSlot>(Slot))
		{
			Writer->WriteIdentifierPrefix(TEXT("padding"));
			WriteMarginObject(GridSlot->GetPadding(), Writer);
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(GridSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(GridSlot->GetVerticalAlignment()));
			Writer->WriteValue(TEXT("row"), GridSlot->GetRow());
			Writer->WriteValue(TEXT("row_span"), GridSlot->GetRowSpan());
			Writer->WriteValue(TEXT("column"), GridSlot->GetColumn());
			Writer->WriteValue(TEXT("column_span"), GridSlot->GetColumnSpan());
			Writer->WriteValue(TEXT("layer"), GridSlot->GetLayer());
			Writer->WriteIdentifierPrefix(TEXT("nudge"));
			WriteVector2DObject(GridSlot->GetNudge(), Writer);
		}
		else if (const UUniformGridSlot* UniformGridSlot = Cast<UUniformGridSlot>(Slot))
		{
			Writer->WriteValue(TEXT("horizontal_alignment"), GetHorizontalAlignmentName(UniformGridSlot->GetHorizontalAlignment()));
			Writer->WriteValue(TEXT("vertical_alignment"), GetVerticalAlignmentName(UniformGridSlot->GetVerticalAlignment()));
			Writer->WriteValue(TEXT("row"), UniformGridSlot->GetRow());
			Writer->WriteValue(TEXT("column"), UniformGridSlot->GetColumn());
		}

		Writer->WriteObjectEnd();
	}

	void WriteWidgetSlotObject(const UPanelSlot* Slot, const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Slot == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("class"), Slot->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_path"), Slot->GetPathName());
		Writer->WriteValue(TEXT("parent_widget_name"), Slot->Parent != nullptr ? Slot->Parent->GetName() : FString());
		Writer->WriteValue(TEXT("parent_widget_path"), Slot->Parent != nullptr ? Slot->Parent->GetPathName() : FString());
		Writer->WriteValue(TEXT("content_widget_name"), Slot->Content != nullptr ? Slot->Content->GetName() : FString());
		Writer->WriteValue(TEXT("content_widget_path"), Slot->Content != nullptr ? Slot->Content->GetPathName() : FString());
		Writer->WriteValue(
			TEXT("index_in_parent"),
			Slot->Parent != nullptr && Slot->Content != nullptr ? Slot->Parent->GetChildIndex(Slot->Content) : INDEX_NONE);
		Writer->WriteIdentifierPrefix(TEXT("layout"));
		WriteWidgetSlotLayoutObject(Slot, Writer);
		Writer->WriteIdentifierPrefix(TEXT("properties"));
		WriteReflectedEditableUObjectPropertiesObject(Slot, Writer, 3);
		Writer->WriteObjectEnd();
	}

	void WriteWidgetNode(const UWidget* Widget, TSet<const UWidget*>& VisitedWidgets, const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Widget == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		if (VisitedWidgets.Contains(Widget))
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("name"), Widget->GetName());
			Writer->WriteValue(TEXT("reference_only"), true);
			Writer->WriteObjectEnd();
			return;
		}

		VisitedWidgets.Add(Widget);

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), Widget->GetName());
		Writer->WriteValue(TEXT("class"), Widget->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("label"), Widget->GetLabelText().ToString());
		Writer->WriteValue(TEXT("tooltip_text"), Widget->GetToolTipText().ToString());
		Writer->WriteValue(TEXT("accessible_text"), Widget->GetAccessibleText().ToString());
		Writer->WriteValue(TEXT("visibility"), GetEnumValueName(Widget->GetVisibility()));
		Writer->WriteValue(TEXT("render_opacity"), Widget->GetRenderOpacity());
		Writer->WriteValue(TEXT("is_variable"), Widget->bIsVariable != 0);
		Writer->WriteIdentifierPrefix(TEXT("slot"));
		WriteWidgetSlotObject(Widget->Slot, Writer);
		Writer->WriteIdentifierPrefix(TEXT("properties"));
		WriteWidgetStructurePropertiesObject(Widget, Writer, 3);

		Writer->WriteArrayStart(TEXT("children"));
		if (const UPanelWidget* PanelWidget = Cast<UPanelWidget>(Widget))
		{
			for (int32 ChildIndex = 0; ChildIndex < PanelWidget->GetChildrenCount(); ++ChildIndex)
			{
				WriteWidgetNode(PanelWidget->GetChildAt(ChildIndex), VisitedWidgets, Writer);
			}
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("named_slots"));
		if (Widget->GetClass()->ImplementsInterface(UNamedSlotInterface::StaticClass()))
		{
			if (const INamedSlotInterface* NamedSlotWidget = Cast<INamedSlotInterface>(const_cast<UWidget*>(Widget)))
			{
				TArray<FName> SlotNames;
				NamedSlotWidget->GetSlotNames(SlotNames);
				Algo::Sort(SlotNames, [](const FName& Left, const FName& Right)
				{
					return Left.LexicalLess(Right);
				});

				for (const FName SlotName : SlotNames)
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("slot_name"), SlotName.ToString());
					Writer->WriteIdentifierPrefix(TEXT("content"));
					WriteWidgetNode(NamedSlotWidget->GetContentForSlot(SlotName), VisitedWidgets, Writer);
					Writer->WriteObjectEnd();
				}
			}
		}
		Writer->WriteArrayEnd();

		Writer->WriteObjectEnd();
	}

	void WriteAnimNotifyArray(
		const TCHAR* FieldName,
		const TArray<FUnrealAssistantAnimNotifyExport>& Notifies,
		bool bIncludeDuration,
		bool bIncludeTrackInfo,
		bool bIncludeWriteSupport,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteArrayStart(FieldName);
		for (const FUnrealAssistantAnimNotifyExport& Notify : Notifies)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("name"), Notify.Name);
			Writer->WriteValue(TEXT("time"), Notify.Time);
			if (bIncludeDuration && Notify.bHasDuration)
			{
				Writer->WriteValue(TEXT("duration"), Notify.Duration);
			}
			if (bIncludeTrackInfo)
			{
				Writer->WriteValue(TEXT("track_index"), Notify.TrackIndex);
				Writer->WriteValue(TEXT("track_name"), Notify.TrackName);
			}
			if (bIncludeWriteSupport)
			{
				Writer->WriteValue(TEXT("kind"), Notify.Kind);
				Writer->WriteValue(TEXT("write_supported"), Notify.bWriteSupported);
			}
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();
	}

	void WriteAssetRegistryTagsField(
		const FAssetData& AssetData,
		const TCHAR* FieldName,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		TArray<TPair<FString, FString>> SortedTags;
		AssetData.EnumerateTags([&SortedTags](const TPair<FName, FAssetTagValueRef>& TagPair)
		{
			SortedTags.Emplace(TagPair.Key.ToString(), TagPair.Value.AsString());
		});

		Algo::Sort(SortedTags, [](const TPair<FString, FString>& Left, const TPair<FString, FString>& Right)
		{
			return Left.Key < Right.Key;
		});

		Writer->WriteObjectStart(FieldName);
		for (const TPair<FString, FString>& TagPair : SortedTags)
		{
			Writer->WriteValue(*TagPair.Key, TagPair.Value);
		}
		Writer->WriteObjectEnd();
	}

	FString GetBlackboardKeyOperationName(EBlackboardKeyOperation::Type Operation)
	{
		switch (Operation)
		{
		case EBlackboardKeyOperation::Basic:
			return TEXT("Basic");
		case EBlackboardKeyOperation::Arithmetic:
			return TEXT("Arithmetic");
		case EBlackboardKeyOperation::Text:
			return TEXT("Text");
		default:
			return FString::FromInt(static_cast<int32>(Operation));
		}
	}

	FString GetBehaviorTreeNodeRole(const UBTNode* Node)
	{
		if (Cast<UBTCompositeNode>(Node) != nullptr)
		{
			return TEXT("Composite");
		}

		if (Cast<UBTTaskNode>(Node) != nullptr)
		{
			return TEXT("Task");
		}

		if (Cast<UBTDecorator>(Node) != nullptr)
		{
			return TEXT("Decorator");
		}

		if (Cast<UBTService>(Node) != nullptr)
		{
			return TEXT("Service");
		}

		return TEXT("Node");
	}

	void WriteBehaviorTreeDecoratorLogicObject(const FBTDecoratorLogic& Logic, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("operation"), GetEnumValueName(Logic.Operation.GetValue()));
		Writer->WriteValue(TEXT("number"), static_cast<int32>(Logic.Number));
		Writer->WriteObjectEnd();
	}

	void WriteBlackboardKeyTypeObject(const UBlackboardKeyType* KeyType, const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (KeyType == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("class"), KeyType->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_path"), KeyType->GetPathName());
		Writer->WriteValue(TEXT("name"), KeyType->GetName());
		Writer->WriteValue(TEXT("description"), KeyType->DescribeSelf());
		Writer->WriteValue(TEXT("value_size"), static_cast<int32>(KeyType->GetValueSize()));
		Writer->WriteValue(TEXT("supported_operation"), GetBlackboardKeyOperationName(KeyType->GetTestOperation()));
		Writer->WriteValue(TEXT("has_instance"), KeyType->HasInstance());
		Writer->WriteValue(TEXT("is_instanced"), KeyType->IsInstanced());
		Writer->WriteIdentifierPrefix(TEXT("properties"));
		WriteReflectedEditableUObjectPropertiesObject(KeyType, Writer, 3);
		Writer->WriteObjectEnd();
	}

	void WriteBlackboardEntryObject(const FBlackboardEntry& Entry, int32 EntryIndex, int32 KeyId, bool bInherited, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), EntryIndex);
		Writer->WriteValue(TEXT("key_id"), KeyId);
		Writer->WriteValue(TEXT("name"), Entry.EntryName.ToString());
		Writer->WriteValue(TEXT("inherited"), bInherited);
		Writer->WriteValue(TEXT("instance_synced"), Entry.bInstanceSynced);
#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("description"), Entry.EntryDescription);
		Writer->WriteValue(TEXT("category"), Entry.EntryCategory.ToString());
#endif
		Writer->WriteIdentifierPrefix(TEXT("key_type"));
		WriteBlackboardKeyTypeObject(Entry.KeyType, Writer);
		Writer->WriteObjectEnd();
	}

	struct FUnrealAssistantBehaviorTreeStats
	{
		int32 TotalNodeCount = 0;
		int32 CompositeCount = 0;
		int32 TaskCount = 0;
		int32 DecoratorCount = 0;
		int32 ServiceCount = 0;
		int32 MaxTreeDepth = 0;
	};

	void AccumulateBehaviorTreeNodeStats(const UBTNode* Node, FUnrealAssistantBehaviorTreeStats& Stats);

	void AccumulateBehaviorTreeNodeStats(const UBTNode* Node, FUnrealAssistantBehaviorTreeStats& Stats)
	{
		if (Node == nullptr)
		{
			return;
		}

		++Stats.TotalNodeCount;
		Stats.MaxTreeDepth = FMath::Max(Stats.MaxTreeDepth, static_cast<int32>(Node->GetTreeDepth()));

		if (const UBTCompositeNode* CompositeNode = Cast<UBTCompositeNode>(Node))
		{
			++Stats.CompositeCount;

			for (const TObjectPtr<UBTService>& Service : CompositeNode->Services)
			{
				AccumulateBehaviorTreeNodeStats(Service, Stats);
			}

			for (const FBTCompositeChild& Child : CompositeNode->Children)
			{
				for (const TObjectPtr<UBTDecorator>& Decorator : Child.Decorators)
				{
					AccumulateBehaviorTreeNodeStats(Decorator, Stats);
				}

				const UBTNode* ChildNode = Child.ChildComposite != nullptr
					? static_cast<const UBTNode*>(Child.ChildComposite)
					: static_cast<const UBTNode*>(Child.ChildTask);
				AccumulateBehaviorTreeNodeStats(ChildNode, Stats);
			}

			return;
		}

		if (const UBTTaskNode* TaskNode = Cast<UBTTaskNode>(Node))
		{
			++Stats.TaskCount;
			for (const TObjectPtr<UBTService>& Service : TaskNode->Services)
			{
				AccumulateBehaviorTreeNodeStats(Service, Stats);
			}
			return;
		}

		if (Cast<UBTDecorator>(Node) != nullptr)
		{
			++Stats.DecoratorCount;
			return;
		}

		if (Cast<UBTService>(Node) != nullptr)
		{
			++Stats.ServiceCount;
		}
	}

	void WriteBehaviorTreeNodeObject(const UBTNode* Node, const TSharedRef<TJsonWriter<>>& Writer);

	void WriteBehaviorTreeNodeObject(const UBTNode* Node, const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Node == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("role"), GetBehaviorTreeNodeRole(Node));
		Writer->WriteValue(TEXT("class"), Node->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_path"), Node->GetPathName());
		Writer->WriteValue(TEXT("name"), Node->GetName());
		Writer->WriteValue(TEXT("node_name"), Node->GetNodeName());
		Writer->WriteValue(TEXT("static_description"), Node->GetStaticDescription());
		Writer->WriteValue(TEXT("execution_index"), static_cast<int32>(Node->GetExecutionIndex()));
		Writer->WriteValue(TEXT("memory_offset"), static_cast<int32>(Node->GetMemoryOffset()));
		Writer->WriteValue(TEXT("tree_depth"), static_cast<int32>(Node->GetTreeDepth()));
		Writer->WriteValue(TEXT("instance_memory_size"), static_cast<int32>(Node->GetInstanceMemorySize()));
		Writer->WriteValue(TEXT("special_memory_size"), static_cast<int32>(Node->GetSpecialMemorySize()));
		Writer->WriteValue(TEXT("has_instance"), Node->HasInstance());
		Writer->WriteValue(TEXT("is_instanced"), Node->IsInstanced());
		Writer->WriteValue(TEXT("is_injected"), Node->IsInjected());
		Writer->WriteValue(TEXT("blackboard_asset"), GetStableAssetReference(Node->GetBlackboardAsset()));
		Writer->WriteValue(TEXT("parent_execution_index"), Node->GetParentNode() != nullptr ? static_cast<int32>(Node->GetParentNode()->GetExecutionIndex()) : INDEX_NONE);
#if WITH_EDITOR
		Writer->WriteValue(TEXT("uses_blueprint"), Node->UsesBlueprint());
		Writer->WriteValue(TEXT("error_message"), Node->GetErrorMessage());
#endif
		if (const UBTAuxiliaryNode* AuxiliaryNode = Cast<UBTAuxiliaryNode>(Node))
		{
			const int32 ChildIndex = AuxiliaryNode->GetChildIndex() == MAX_uint8
				? INDEX_NONE
				: static_cast<int32>(AuxiliaryNode->GetChildIndex());
			Writer->WriteValue(TEXT("child_index"), ChildIndex);
		}
		if (const UBTDecorator* DecoratorNode = Cast<UBTDecorator>(Node))
		{
			Writer->WriteValue(TEXT("flow_abort_mode"), GetEnumValueName(DecoratorNode->GetFlowAbortMode()));
			Writer->WriteValue(TEXT("inverse_condition"), DecoratorNode->IsInversed());
		}
		if (const UBTCompositeNode* CompositeNode = Cast<UBTCompositeNode>(Node))
		{
			Writer->WriteValue(TEXT("apply_decorator_scope"), CompositeNode->IsApplyingDecoratorScope());
			Writer->WriteValue(TEXT("child_count"), CompositeNode->GetChildrenNum());
			Writer->WriteValue(TEXT("service_count"), CompositeNode->Services.Num());
			Writer->WriteValue(TEXT("last_execution_index"), static_cast<int32>(CompositeNode->GetLastExecutionIndex()));

			Writer->WriteArrayStart(TEXT("services"));
			for (const TObjectPtr<UBTService>& Service : CompositeNode->Services)
			{
				WriteBehaviorTreeNodeObject(Service, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("children"));
			for (int32 ChildIndex = 0; ChildIndex < CompositeNode->Children.Num(); ++ChildIndex)
			{
				const FBTCompositeChild& Child = CompositeNode->Children[ChildIndex];
				const UBTNode* ChildNode = Child.ChildComposite != nullptr
					? static_cast<const UBTNode*>(Child.ChildComposite)
					: static_cast<const UBTNode*>(Child.ChildTask);

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("child_index"), ChildIndex);
				Writer->WriteValue(TEXT("branch_type"), Child.ChildComposite != nullptr ? TEXT("Composite") : TEXT("Task"));
				Writer->WriteValue(TEXT("decorator_count"), Child.Decorators.Num());
				Writer->WriteValue(TEXT("decorator_logic_count"), Child.DecoratorOps.Num());

				Writer->WriteArrayStart(TEXT("decorators"));
				for (const TObjectPtr<UBTDecorator>& Decorator : Child.Decorators)
				{
					WriteBehaviorTreeNodeObject(Decorator, Writer);
				}
				Writer->WriteArrayEnd();

				Writer->WriteArrayStart(TEXT("decorator_logic"));
				for (const FBTDecoratorLogic& Logic : Child.DecoratorOps)
				{
					WriteBehaviorTreeDecoratorLogicObject(Logic, Writer);
				}
				Writer->WriteArrayEnd();

				Writer->WriteIdentifierPrefix(TEXT("node"));
				WriteBehaviorTreeNodeObject(ChildNode, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
		}
		else if (const UBTTaskNode* TaskNode = Cast<UBTTaskNode>(Node))
		{
			Writer->WriteValue(TEXT("ignore_restart_self"), TaskNode->ShouldIgnoreRestartSelf());
			Writer->WriteValue(TEXT("service_count"), TaskNode->Services.Num());

			Writer->WriteArrayStart(TEXT("services"));
			for (const TObjectPtr<UBTService>& Service : TaskNode->Services)
			{
				WriteBehaviorTreeNodeObject(Service, Writer);
			}
			Writer->WriteArrayEnd();
		}

		Writer->WriteIdentifierPrefix(TEXT("properties"));
		WriteReflectedEditableUObjectPropertiesObject(Node, Writer, 3);
		Writer->WriteObjectEnd();
	}

	struct FUnrealAssistantStateTreeEditorStats
	{
		int32 TopLevelStateCount = 0;
		int32 TotalStateCount = 0;
		int32 EnabledStateCount = 0;
		int32 DisabledStateCount = 0;
		int32 EnterConditionCount = 0;
		int32 TaskCount = 0;
		int32 ConsiderationCount = 0;
		int32 TransitionCount = 0;
		int32 LinkedSubtreeCount = 0;
		int32 LinkedAssetCount = 0;
		int32 MaxDepth = 0;
	};

	FString GetPropertyBagValueTypeName(const FPropertyBagPropertyDesc& PropertyDesc)
	{
		FString TypeName = GetEnumValueName(PropertyDesc.ValueType);
		if (TypeName.StartsWith(TEXT("EPropertyBagPropertyType::")))
		{
			TypeName.RightChopInline(25, EAllowShrinking::No);
		}
		return TypeName;
	}

	void WriteStateTreeStateHandleObject(const FStateTreeStateHandle& StateHandle, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), StateHandle.IsValid() ? static_cast<int32>(StateHandle.Index) : INDEX_NONE);
		Writer->WriteValue(TEXT("is_valid"), StateHandle.IsValid());
		Writer->WriteValue(TEXT("description"), StateHandle.Describe());
		Writer->WriteObjectEnd();
	}

	void WriteStateTreeDataHandleObject(const FStateTreeDataHandle& DataHandle, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("source"), GetEnumValueName(DataHandle.GetSource()));
		Writer->WriteValue(TEXT("index"), DataHandle.IsValid() ? DataHandle.GetIndex() : INDEX_NONE);
		Writer->WriteIdentifierPrefix(TEXT("state_handle"));
		WriteStateTreeStateHandleObject(DataHandle.GetState(), Writer);
		Writer->WriteObjectEnd();
	}

	void WriteStateTreePropertyPathObject(const FPropertyBindingPath& Path, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("struct_id"), GetGuidString(Path.GetStructID()));
		Writer->WriteValue(TEXT("path"), Path.ToString());
		Writer->WriteValue(TEXT("segment_count"), Path.GetSegments().Num());
		Writer->WriteArrayStart(TEXT("segments"));
		for (const FPropertyBindingPathSegment& Segment : Path.GetSegments())
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("name"), Segment.GetName().ToString());
			Writer->WriteValue(TEXT("array_index"), Segment.GetArrayIndex());
			Writer->WriteValue(TEXT("instance_struct"), Segment.GetInstanceStruct() != nullptr ? Segment.GetInstanceStruct()->GetPathName() : FString());
			Writer->WriteValue(TEXT("instanced_struct_access_type"), GetEnumValueName(Segment.GetInstancedStructAccessType()));
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteStateTreePropertyBindingObject(const FStateTreePropertyPathBinding& Binding, int32 BindingIndex, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), BindingIndex);
		Writer->WriteIdentifierPrefix(TEXT("source_path"));
		WriteStateTreePropertyPathObject(Binding.GetSourcePath(), Writer);
		Writer->WriteIdentifierPrefix(TEXT("target_path"));
		WriteStateTreePropertyPathObject(Binding.GetTargetPath(), Writer);
		Writer->WriteIdentifierPrefix(TEXT("source_data_handle"));
		WriteStateTreeDataHandleObject(Binding.GetSourceDataHandle(), Writer);
		Writer->WriteObjectEnd();
	}

	void WriteStateTreeEventDescObject(const FStateTreeEventDesc& EventDesc, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("tag"), EventDesc.Tag.ToString());
		Writer->WriteValue(TEXT("payload_struct"), EventDesc.PayloadStruct != nullptr ? EventDesc.PayloadStruct->GetPathName() : FString());
		Writer->WriteValue(TEXT("consume_event_on_select"), EventDesc.bConsumeEventOnSelect);
		Writer->WriteValue(TEXT("is_valid"), EventDesc.IsValid());
		Writer->WriteObjectEnd();
	}

	void WriteStateTreeStateLinkObject(const FStateTreeStateLink& StateLink, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("name"), StateLink.Name.ToString());
		Writer->WriteValue(TEXT("id"), GetGuidString(StateLink.ID));
		Writer->WriteValue(TEXT("link_type"), GetEnumValueName(StateLink.LinkType));
#endif
		Writer->WriteValue(TEXT("fallback"), GetEnumValueName(StateLink.Fallback));
		Writer->WriteIdentifierPrefix(TEXT("state_handle"));
		WriteStateTreeStateHandleObject(StateLink.StateHandle, Writer);
		Writer->WriteObjectEnd();
	}

	void WriteStateTreeExternalDataDescObject(const FStateTreeExternalDataDesc& ExternalDataDesc, int32 Index, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), Index);
		Writer->WriteValue(TEXT("struct"), ExternalDataDesc.Struct != nullptr ? ExternalDataDesc.Struct->GetPathName() : FString());
		Writer->WriteValue(TEXT("name"), ExternalDataDesc.Name.ToString());
		Writer->WriteValue(TEXT("requirement"), GetEnumValueName(ExternalDataDesc.Requirement));
#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("id"), GetGuidString(ExternalDataDesc.ID));
#endif
		Writer->WriteIdentifierPrefix(TEXT("handle"));
		WriteStateTreeDataHandleObject(ExternalDataDesc.Handle.DataHandle, Writer);
		Writer->WriteObjectEnd();
	}

	void WriteInstancedPropertyBagObject(const FInstancedPropertyBag& PropertyBag, const TSharedRef<TJsonWriter<>>& Writer, int32 Depth, const FGuid* BagId = nullptr)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("is_valid"), PropertyBag.IsValid());
		if (BagId != nullptr)
		{
			Writer->WriteValue(TEXT("id"), GetGuidString(*BagId));
		}

		const UPropertyBag* PropertyBagStruct = PropertyBag.GetPropertyBagStruct();
		const FConstStructView BagValue = PropertyBag.GetValue();
		const void* BagMemory = BagValue.GetMemory();
		const int32 PropertyCount = PropertyBagStruct != nullptr ? PropertyBagStruct->GetPropertyDescs().Num() : 0;

		Writer->WriteValue(TEXT("property_count"), PropertyCount);
		Writer->WriteValue(TEXT("bag_struct"), PropertyBagStruct != nullptr ? PropertyBagStruct->GetPathName() : FString());

		Writer->WriteArrayStart(TEXT("properties"));
		if (PropertyBagStruct != nullptr)
		{
			for (const FPropertyBagPropertyDesc& PropertyDesc : PropertyBagStruct->GetPropertyDescs())
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("id"), GetGuidString(PropertyDesc.ID));
				Writer->WriteValue(TEXT("name"), PropertyDesc.Name.ToString());
				Writer->WriteValue(TEXT("value_type"), GetPropertyBagValueTypeName(PropertyDesc));
				Writer->WriteValue(TEXT("value_type_object"), PropertyDesc.ValueTypeObject != nullptr ? PropertyDesc.ValueTypeObject->GetPathName() : FString());
				Writer->WriteValue(TEXT("property_flags"), static_cast<int64>(PropertyDesc.PropertyFlags));

				Writer->WriteArrayStart(TEXT("container_types"));
				for (const EPropertyBagContainerType ContainerType : PropertyDesc.ContainerTypes)
				{
					Writer->WriteValue(GetEnumValueName(ContainerType));
				}
				Writer->WriteArrayEnd();

#if WITH_EDITORONLY_DATA
				Writer->WriteObjectStart(TEXT("metadata"));
				for (const FPropertyBagPropertyDescMetaData& MetaData : PropertyDesc.MetaData)
				{
					Writer->WriteValue(MetaData.Key.ToString(), MetaData.Value);
				}
				Writer->WriteObjectEnd();
#endif

				bool bWroteValue = false;
				if (BagMemory != nullptr && PropertyDesc.CachedProperty != nullptr)
				{
					const void* PropertyValue = PropertyDesc.CachedProperty->ContainerPtrToValuePtr<void>(BagMemory);
					if (PropertyValue != nullptr)
					{
						Writer->WriteIdentifierPrefix(TEXT("value"));
						bWroteValue = WriteReflectedValue(PropertyDesc.CachedProperty, PropertyValue, Writer, Depth, false);
					}
				}

				if (!bWroteValue)
				{
					const TValueOrError<FString, EPropertyBagResult> SerializedValue = PropertyBag.GetValueSerializedString(PropertyDesc.Name);
					Writer->WriteValue(TEXT("serialized_value"), SerializedValue.IsValid() ? SerializedValue.GetValue() : FString());
				}

				Writer->WriteObjectEnd();
			}
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteStateTreeEditorNodeObject(const FStateTreeEditorNode& EditorNode, const UStateTreeEditorData* EditorData, const FString& Role, int32 NodeIndex, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), NodeIndex);
		Writer->WriteValue(TEXT("role"), Role);
		Writer->WriteValue(TEXT("id"), GetGuidString(EditorNode.ID));
		Writer->WriteValue(TEXT("name"), EditorNode.GetName().ToString());
		Writer->WriteValue(TEXT("description"), EditorData != nullptr ? EditorData->GetNodeDescription(EditorNode, EStateTreeNodeFormatting::Text).ToString() : FString());
		Writer->WriteValue(TEXT("node_struct"), EditorNode.Node.GetScriptStruct() != nullptr ? EditorNode.Node.GetScriptStruct()->GetPathName() : FString());
		Writer->WriteValue(TEXT("instance_struct"), EditorNode.Instance.GetScriptStruct() != nullptr ? EditorNode.Instance.GetScriptStruct()->GetPathName() : FString());
		Writer->WriteValue(TEXT("instance_object"), GetStableAssetReference(EditorNode.InstanceObject));
		Writer->WriteValue(TEXT("expression_indent"), static_cast<int32>(EditorNode.ExpressionIndent));
		Writer->WriteValue(TEXT("expression_operand"), GetEnumValueName(EditorNode.ExpressionOperand));

		if (EditorNode.Node.IsValid() && EditorNode.Node.GetScriptStruct() != nullptr && EditorNode.Node.GetMemory() != nullptr)
		{
			Writer->WriteIdentifierPrefix(TEXT("node"));
			WriteReflectedStructPropertiesObject(EditorNode.Node.GetScriptStruct(), EditorNode.Node.GetMemory(), Writer, 3);
		}
		else
		{
			Writer->WriteNull(TEXT("node"));
		}

		if (EditorNode.InstanceObject != nullptr)
		{
			Writer->WriteIdentifierPrefix(TEXT("instance"));
			WriteReflectedEditableUObjectPropertiesObject(EditorNode.InstanceObject, Writer, 3);
		}
		else if (EditorNode.Instance.IsValid() && EditorNode.Instance.GetScriptStruct() != nullptr && EditorNode.Instance.GetMemory() != nullptr)
		{
			Writer->WriteIdentifierPrefix(TEXT("instance"));
			WriteReflectedStructPropertiesObject(EditorNode.Instance.GetScriptStruct(), EditorNode.Instance.GetMemory(), Writer, 3);
		}
		else
		{
			Writer->WriteNull(TEXT("instance"));
		}

		Writer->WriteObjectEnd();
	}

	void WriteStateTreeTransitionObject(const FStateTreeTransition& Transition, const UStateTreeEditorData* EditorData, int32 TransitionIndex, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), TransitionIndex);
		Writer->WriteValue(TEXT("id"), GetGuidString(Transition.ID));
		Writer->WriteValue(TEXT("trigger"), GetEnumValueName(Transition.Trigger));
		Writer->WriteValue(TEXT("priority"), GetEnumValueName(Transition.Priority));
		Writer->WriteValue(TEXT("transition_enabled"), Transition.bTransitionEnabled);
		Writer->WriteValue(TEXT("delay_enabled"), Transition.bDelayTransition);
		Writer->WriteValue(TEXT("delay_duration"), Transition.DelayDuration);
		Writer->WriteValue(TEXT("delay_random_variance"), Transition.DelayRandomVariance);
		Writer->WriteValue(TEXT("condition_count"), Transition.Conditions.Num());
		Writer->WriteIdentifierPrefix(TEXT("required_event"));
		WriteStateTreeEventDescObject(Transition.RequiredEvent, Writer);
		Writer->WriteIdentifierPrefix(TEXT("state"));
		WriteStateTreeStateLinkObject(Transition.State, Writer);

		Writer->WriteArrayStart(TEXT("conditions"));
		for (int32 ConditionIndex = 0; ConditionIndex < Transition.Conditions.Num(); ++ConditionIndex)
		{
			WriteStateTreeEditorNodeObject(Transition.Conditions[ConditionIndex], EditorData, TEXT("TransitionCondition"), ConditionIndex, Writer);
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void AccumulateStateTreeStateStats(const UStateTreeState* State, int32 Depth, FUnrealAssistantStateTreeEditorStats& Stats)
	{
		if (State == nullptr)
		{
			return;
		}

		++Stats.TotalStateCount;
		Stats.MaxDepth = FMath::Max(Stats.MaxDepth, Depth);
		if (State->bEnabled)
		{
			++Stats.EnabledStateCount;
		}
		else
		{
			++Stats.DisabledStateCount;
		}

		Stats.EnterConditionCount += State->EnterConditions.Num();
		Stats.TaskCount += State->Tasks.Num();
		Stats.ConsiderationCount += State->Considerations.Num();
		Stats.TransitionCount += State->Transitions.Num();

		if (State->LinkedSubtree.StateHandle.IsValid())
		{
			++Stats.LinkedSubtreeCount;
		}
		if (State->LinkedAsset != nullptr)
		{
			++Stats.LinkedAssetCount;
		}

		for (const TObjectPtr<UStateTreeState>& ChildState : State->Children)
		{
			AccumulateStateTreeStateStats(ChildState, Depth + 1, Stats);
		}
	}

	void WriteStateTreeStateObject(const UStateTreeState* State, const UStateTreeEditorData* EditorData, int32 Depth, const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (State == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("id"), GetGuidString(State->ID));
		Writer->WriteValue(TEXT("path"), State->GetPath());
		Writer->WriteValue(TEXT("name"), State->Name.ToString());
		Writer->WriteValue(TEXT("description"), State->Description);
		Writer->WriteValue(TEXT("tag"), State->Tag.ToString());
		Writer->WriteValue(TEXT("type"), GetEnumValueName(State->Type));
		Writer->WriteValue(TEXT("selection_behavior"), GetEnumValueName(State->SelectionBehavior));
		Writer->WriteValue(TEXT("tasks_completion"), GetEnumValueName(State->TasksCompletion));
		Writer->WriteValue(TEXT("enabled"), State->bEnabled);
		Writer->WriteValue(TEXT("depth"), Depth);
		Writer->WriteValue(TEXT("weight"), State->Weight);
		Writer->WriteValue(TEXT("has_custom_tick_rate"), State->bHasCustomTickRate);
		Writer->WriteValue(TEXT("custom_tick_rate"), State->CustomTickRate);
		Writer->WriteValue(TEXT("check_prerequisites_when_activating_child_directly"), State->bCheckPrerequisitesWhenActivatingChildDirectly);
		Writer->WriteValue(TEXT("has_required_event_to_enter"), State->bHasRequiredEventToEnter);
		Writer->WriteValue(TEXT("linked_asset"), GetStableAssetReference(State->LinkedAsset));

		Writer->WriteObjectStart(TEXT("counts"));
		Writer->WriteValue(TEXT("enter_condition_count"), State->EnterConditions.Num());
		Writer->WriteValue(TEXT("task_count"), State->Tasks.Num());
		Writer->WriteValue(TEXT("consideration_count"), State->Considerations.Num());
		Writer->WriteValue(TEXT("transition_count"), State->Transitions.Num());
		Writer->WriteValue(TEXT("child_count"), State->Children.Num());
		Writer->WriteObjectEnd();

		Writer->WriteObjectStart(TEXT("color"));
		Writer->WriteValue(TEXT("id"), GetGuidString(State->ColorRef.ID));
		if (EditorData != nullptr)
		{
			if (const FStateTreeEditorColor* Color = EditorData->FindColor(State->ColorRef))
			{
				Writer->WriteValue(TEXT("display_name"), Color->DisplayName);
				Writer->WriteIdentifierPrefix(TEXT("value"));
				WriteLinearColorObject(Color->Color, Writer);
			}
			else
			{
				Writer->WriteValue(TEXT("display_name"), FString());
				Writer->WriteNull(TEXT("value"));
			}
		}
		else
		{
			Writer->WriteValue(TEXT("display_name"), FString());
			Writer->WriteNull(TEXT("value"));
		}
		Writer->WriteObjectEnd();

		Writer->WriteIdentifierPrefix(TEXT("linked_subtree"));
		WriteStateTreeStateLinkObject(State->LinkedSubtree, Writer);
		Writer->WriteIdentifierPrefix(TEXT("required_event_to_enter"));
		WriteStateTreeEventDescObject(State->RequiredEventToEnter, Writer);

		Writer->WriteObjectStart(TEXT("parameters"));
		Writer->WriteValue(TEXT("is_fixed_layout"), State->Parameters.bFixedLayout);
		Writer->WriteValue(TEXT("id"), GetGuidString(State->Parameters.ID));
		Writer->WriteArrayStart(TEXT("property_overrides"));
		for (const FGuid& OverrideId : State->Parameters.PropertyOverrides)
		{
			Writer->WriteValue(GetGuidString(OverrideId));
		}
		Writer->WriteArrayEnd();
		Writer->WriteIdentifierPrefix(TEXT("bag"));
		WriteInstancedPropertyBagObject(State->Parameters.Parameters, Writer, 2);
		Writer->WriteObjectEnd();

		Writer->WriteArrayStart(TEXT("enter_conditions"));
		for (int32 ConditionIndex = 0; ConditionIndex < State->EnterConditions.Num(); ++ConditionIndex)
		{
			WriteStateTreeEditorNodeObject(State->EnterConditions[ConditionIndex], EditorData, TEXT("EnterCondition"), ConditionIndex, Writer);
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("tasks"));
		for (int32 TaskIndex = 0; TaskIndex < State->Tasks.Num(); ++TaskIndex)
		{
			WriteStateTreeEditorNodeObject(State->Tasks[TaskIndex], EditorData, TEXT("Task"), TaskIndex, Writer);
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("considerations"));
		for (int32 ConsiderationIndex = 0; ConsiderationIndex < State->Considerations.Num(); ++ConsiderationIndex)
		{
			WriteStateTreeEditorNodeObject(State->Considerations[ConsiderationIndex], EditorData, TEXT("Consideration"), ConsiderationIndex, Writer);
		}
		Writer->WriteArrayEnd();

		if (State->SingleTask.Node.IsValid())
		{
			Writer->WriteIdentifierPrefix(TEXT("single_task"));
			WriteStateTreeEditorNodeObject(State->SingleTask, EditorData, TEXT("SingleTask"), 0, Writer);
		}
		else
		{
			Writer->WriteNull(TEXT("single_task"));
		}

		Writer->WriteArrayStart(TEXT("transitions"));
		for (int32 TransitionIndex = 0; TransitionIndex < State->Transitions.Num(); ++TransitionIndex)
		{
			WriteStateTreeTransitionObject(State->Transitions[TransitionIndex], EditorData, TransitionIndex, Writer);
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("children"));
		for (const TObjectPtr<UStateTreeState>& ChildState : State->Children)
		{
			WriteStateTreeStateObject(ChildState, EditorData, Depth + 1, Writer);
		}
		Writer->WriteArrayEnd();

		Writer->WriteObjectEnd();
	}

	TSharedRef<TJsonWriter<>> BeginExportDocument(
		const FAssetData& AssetData,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult)
	{
		OutResult.AssetType = Support.AssetType;
		OutResult.ExportMode = ExportMode;
		OutResult.Json.Reset();

		TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutResult.Json);
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("asset_path"), AssetData.PackageName.ToString());
		Writer->WriteValue(TEXT("asset_type"), OutResult.AssetType);
		Writer->WriteValue(TEXT("package_path"), AssetData.PackagePath.ToString());
		Writer->WriteValue(TEXT("asset_name"), AssetData.AssetName.ToString());
		return Writer;
	}

	bool TryBuildExportValue(const FProperty* Property, const void* ValuePtr, FString& OutType, FUnrealAssistantExportValue& OutValue)
	{
		if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(Property))
		{
			OutType = TEXT("bool");
			OutValue = FUnrealAssistantExportValue::MakeBool(BoolProperty->GetPropertyValue(ValuePtr));
			return true;
		}

		if (const FIntProperty* IntProperty = CastField<FIntProperty>(Property))
		{
			OutType = TEXT("int32");
			OutValue = FUnrealAssistantExportValue::MakeInt64(IntProperty->GetPropertyValue(ValuePtr));
			return true;
		}

		if (const FInt64Property* Int64Property = CastField<FInt64Property>(Property))
		{
			OutType = TEXT("int64");
			OutValue = FUnrealAssistantExportValue::MakeInt64(Int64Property->GetPropertyValue(ValuePtr));
			return true;
		}

		if (const FFloatProperty* FloatProperty = CastField<FFloatProperty>(Property))
		{
			OutType = TEXT("float");
			OutValue = FUnrealAssistantExportValue::MakeNumber(FloatProperty->GetPropertyValue(ValuePtr));
			return true;
		}

		if (const FDoubleProperty* DoubleProperty = CastField<FDoubleProperty>(Property))
		{
			OutType = TEXT("double");
			OutValue = FUnrealAssistantExportValue::MakeNumber(DoubleProperty->GetPropertyValue(ValuePtr));
			return true;
		}

		if (const FNameProperty* NameProperty = CastField<FNameProperty>(Property))
		{
			OutType = TEXT("name");
			OutValue = FUnrealAssistantExportValue::MakeString(NameProperty->GetPropertyValue(ValuePtr).ToString());
			return true;
		}

		if (const FStrProperty* StrProperty = CastField<FStrProperty>(Property))
		{
			OutType = TEXT("string");
			OutValue = FUnrealAssistantExportValue::MakeString(StrProperty->GetPropertyValue(ValuePtr));
			return true;
		}

		if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
		{
			OutType = TEXT("text");
			OutValue = FUnrealAssistantExportValue::MakeString(TextProperty->GetPropertyValue(ValuePtr).ToString());
			return true;
		}

		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			const UEnum* Enum = EnumProperty->GetEnum();
			const int64 EnumValue = EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(ValuePtr);
			OutType = Enum != nullptr ? FString::Printf(TEXT("enum:%s"), *Enum->GetPathName()) : TEXT("enum");
			OutValue = FUnrealAssistantExportValue::MakeString(Enum != nullptr ? Enum->GetNameStringByValue(EnumValue) : LexToString(EnumValue));
			return true;
		}

		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			const uint8 ByteValue = ByteProperty->GetPropertyValue(ValuePtr);
			if (const UEnum* Enum = ByteProperty->Enum)
			{
				OutType = FString::Printf(TEXT("enum:%s"), *Enum->GetPathName());
				OutValue = FUnrealAssistantExportValue::MakeString(Enum->GetNameStringByValue(ByteValue));
				return true;
			}

			OutType = TEXT("byte");
			OutValue = FUnrealAssistantExportValue::MakeInt64(ByteValue);
			return true;
		}

		if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			const FSoftObjectPtr SoftObjectValue = SoftObjectProperty->GetPropertyValue(ValuePtr);
			const FSoftObjectPath SoftObjectPath = SoftObjectValue.ToSoftObjectPath();
			OutType = TEXT("soft_object");
			OutValue = SoftObjectPath.IsValid()
				? FUnrealAssistantExportValue::MakeString(SoftObjectPath.ToString())
				: FUnrealAssistantExportValue::MakeNull();
			return true;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			const UObject* ObjectValue = ObjectProperty->GetObjectPropertyValue(ValuePtr);
			OutType = TEXT("object");
			if (ObjectValue == nullptr)
			{
				OutValue = FUnrealAssistantExportValue::MakeNull();
				return true;
			}

			if (!ObjectValue->IsAsset() && ObjectValue->GetOutermost() == GetTransientPackage())
			{
				return false;
			}

			OutValue = FUnrealAssistantExportValue::MakeString(GetStableAssetReference(ObjectValue));
			return true;
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (const FNameProperty* NameProperty = CastField<FNameProperty>(ArrayProperty->Inner))
			{
				FScriptArrayHelper ArrayHelper(ArrayProperty, ValuePtr);
				TArray<FString> Values;
				Values.Reserve(ArrayHelper.Num());
				for (int32 Index = 0; Index < ArrayHelper.Num(); ++Index)
				{
					Values.Add(NameProperty->GetPropertyValue(ArrayHelper.GetRawPtr(Index)).ToString());
				}

				Algo::Sort(Values);
				OutType = TEXT("name_array");
				OutValue = FUnrealAssistantExportValue::MakeStringArray(MoveTemp(Values));
				return true;
			}
		}

		return false;
	}

	void CollectBlueprintNodeProperties(const UEdGraphNode* Node, FUnrealAssistantBlueprintNodeExport& OutNode)
	{
		if (Node == nullptr)
		{
			return;
		}

		for (TFieldIterator<FProperty> It(Node->GetClass(), EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			const FProperty* Property = *It;
			if (Property == nullptr ||
				!Property->HasAnyPropertyFlags(CPF_Edit) ||
				Property->HasAnyPropertyFlags(CPF_EditConst | CPF_Deprecated | CPF_Transient | CPF_Parm | CPF_ReturnParm))
			{
				continue;
			}

			const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Node);
			if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
			{
				const UClass* PropertyClass = ObjectProperty->PropertyClass;
				if (PropertyClass == nullptr ||
					PropertyClass->IsChildOf(UEdGraph::StaticClass()) ||
					PropertyClass->IsChildOf(UBlueprint::StaticClass()))
				{
					continue;
				}

				const UObject* ObjectValue = ObjectProperty->GetObjectPropertyValue(ValuePtr);
				if (ObjectValue != nullptr && !ObjectValue->IsAsset() && !ObjectValue->IsA<UClass>())
				{
					continue;
				}
			}

			if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
			{
				const UClass* PropertyClass = SoftObjectProperty->PropertyClass;
				if (PropertyClass == nullptr ||
					PropertyClass->IsChildOf(UEdGraph::StaticClass()) ||
					PropertyClass->IsChildOf(UBlueprint::StaticClass()))
				{
					continue;
				}
			}

			FString Type;
			FUnrealAssistantExportValue ExportValue;
			if (!TryBuildExportValue(Property, ValuePtr, Type, ExportValue))
			{
				continue;
			}

			OutNode.Properties.Add({
				Property->GetName(),
				MoveTemp(ExportValue)
			});
		}

		Algo::Sort(OutNode.Properties, [](const FUnrealAssistantBlueprintComponentPropertyExport& Left, const FUnrealAssistantBlueprintComponentPropertyExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CollectBlueprintVariables(UBlueprint* Blueprint, TArray<FUnrealAssistantBlueprintVariableExport>& OutVariables)
	{
		if (Blueprint == nullptr || Blueprint->GeneratedClass == nullptr)
		{
			return;
		}

		const UObject* BlueprintCDO = Blueprint->GeneratedClass->GetDefaultObject();
		if (BlueprintCDO == nullptr)
		{
			return;
		}

		for (const FBPVariableDescription& VariableDescription : Blueprint->NewVariables)
		{
			const FProperty* Property = Blueprint->GeneratedClass->FindPropertyByName(VariableDescription.VarName);
			if (Property == nullptr)
			{
				continue;
			}

			const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(BlueprintCDO);
			FString Type;
			FUnrealAssistantExportValue DefaultValue;
			if (!TryBuildExportValue(Property, ValuePtr, Type, DefaultValue))
			{
				continue;
			}

			OutVariables.Add({
				VariableDescription.VarName.ToString(),
				MoveTemp(Type),
				MoveTemp(DefaultValue)
			});
		}

		Algo::Sort(OutVariables, [](const FUnrealAssistantBlueprintVariableExport& Left, const FUnrealAssistantBlueprintVariableExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	FString BuildBlueprintComponentId(const FSubobjectData& Data, const UActorComponent* ComponentTemplate)
	{
		FString ComponentId = Data.GetVariableName().ToString();
		if (ComponentId.IsEmpty() && ComponentTemplate != nullptr)
		{
			ComponentId = ComponentTemplate->GetName();
		}
		if (ComponentId.IsEmpty() && ComponentTemplate != nullptr)
		{
			ComponentId = FString::Printf(TEXT("%s_%08X"), *ComponentTemplate->GetClass()->GetName(), GetTypeHash(ComponentTemplate->GetPathName()));
		}
		return ComponentId;
	}

	void CollectBlueprintComponents(UBlueprint* Blueprint, TArray<FUnrealAssistantBlueprintComponentExport>& OutComponents)
	{
		USubobjectDataSubsystem* SubobjectDataSubsystem = USubobjectDataSubsystem::Get();
		if (Blueprint == nullptr || SubobjectDataSubsystem == nullptr)
		{
			return;
		}

		TSet<FString> SeenComponents;
		TArray<FSubobjectDataHandle> Handles;
		SubobjectDataSubsystem->K2_GatherSubobjectDataForBlueprint(Blueprint, Handles);

		for (const FSubobjectDataHandle& Handle : Handles)
		{
			FSubobjectData Data;
			if (!SubobjectDataSubsystem->K2_FindSubobjectDataFromHandle(Handle, Data) || !Data.IsValid() || !Data.IsComponent())
			{
				continue;
			}

			const UActorComponent* ComponentTemplate = Cast<UActorComponent>(Data.GetObjectForBlueprint(Blueprint));
			if (ComponentTemplate == nullptr)
			{
				continue;
			}

			const FString ComponentKey = ComponentTemplate->GetPathName();
			if (SeenComponents.Contains(ComponentKey))
			{
				continue;
			}
			SeenComponents.Add(ComponentKey);

			const FString ComponentId = BuildBlueprintComponentId(Data, ComponentTemplate);

			FString Origin = TEXT("blueprint_defined");
			if (Data.IsNativeComponent())
			{
				Origin = TEXT("native_inherited");
			}
			else if (Data.IsBlueprintInheritedComponent())
			{
				Origin = TEXT("blueprint_inherited");
			}

			FUnrealAssistantBlueprintComponentExport ComponentExport;
			ComponentExport.Id = ComponentId;
			ComponentExport.DisplayName = Data.GetDisplayString();
			ComponentExport.ClassPath = ComponentTemplate->GetClass()->GetPathName();
			ComponentExport.Origin = MoveTemp(Origin);
			ComponentExport.bIsSceneComponent = ComponentTemplate->IsA<USceneComponent>();
			ComponentExport.bCanDelete = Data.CanDelete();
			ComponentExport.bCanReparent = Data.CanReparent();
			ComponentExport.bIsRoot = !Data.HasParent() || !Data.GetParentData() || !Data.GetParentData()->IsComponent();

			if (const FSubobjectData* ParentData = Data.GetParentData())
			{
				const UActorComponent* ParentTemplate = Cast<UActorComponent>(ParentData->GetObjectForBlueprint(Blueprint));
				if (ParentTemplate != nullptr && ParentData->IsComponent())
				{
					ComponentExport.ParentId = BuildBlueprintComponentId(*ParentData, ParentTemplate);
				}
			}

			if (const USceneComponent* SceneComponentTemplate = Cast<USceneComponent>(ComponentTemplate))
			{
				ComponentExport.AttachSocket = SceneComponentTemplate->GetAttachSocketName().ToString();
			}

			for (const FSubobjectDataHandle& ChildHandle : Data.GetChildrenHandles())
			{
				FSubobjectData ChildData;
				if (!SubobjectDataSubsystem->K2_FindSubobjectDataFromHandle(ChildHandle, ChildData) || !ChildData.IsValid() || !ChildData.IsComponent())
				{
					continue;
				}

				const UActorComponent* ChildTemplate = Cast<UActorComponent>(ChildData.GetObjectForBlueprint(Blueprint));
				if (ChildTemplate == nullptr)
				{
					continue;
				}

				ComponentExport.ChildIds.Add(BuildBlueprintComponentId(ChildData, ChildTemplate));
			}

			TArray<FString> ComponentTags;
			ComponentTags.Reserve(ComponentTemplate->ComponentTags.Num());
			for (const FName& ComponentTag : ComponentTemplate->ComponentTags)
			{
				ComponentTags.Add(ComponentTag.ToString());
			}
			Algo::Sort(ComponentTags);
			ComponentExport.Properties.Add({
				TEXT("component_tags"),
				FUnrealAssistantExportValue::MakeStringArray(MoveTemp(ComponentTags))
			});

			if (const UPrimitiveComponent* PrimitiveComponent = Cast<UPrimitiveComponent>(ComponentTemplate))
			{
				ComponentExport.Properties.Add({
					TEXT("generate_overlap_events"),
					FUnrealAssistantExportValue::MakeBool(PrimitiveComponent->GetGenerateOverlapEvents())
				});
				ComponentExport.Properties.Add({
					TEXT("collision_enabled"),
					FUnrealAssistantExportValue::MakeString(GetEnumValueName(PrimitiveComponent->GetCollisionEnabled()))
				});
				ComponentExport.Properties.Add({
					TEXT("collision_profile_name"),
					FUnrealAssistantExportValue::MakeString(PrimitiveComponent->GetCollisionProfileName().ToString())
				});
				ComponentExport.Properties.Add({
					TEXT("can_character_step_up_on"),
					FUnrealAssistantExportValue::MakeString(GetEnumValueName(static_cast<ECanBeCharacterBase>(PrimitiveComponent->CanCharacterStepUpOn.GetValue())))
				});
			}

			if (const USpringArmComponent* SpringArmComponent = Cast<USpringArmComponent>(ComponentTemplate))
			{
				ComponentExport.Properties.Add({
					TEXT("target_arm_length"),
					FUnrealAssistantExportValue::MakeNumber(SpringArmComponent->TargetArmLength)
				});
			}

			if (const UCharacterMovementComponent* CharacterMovementComponent = Cast<UCharacterMovementComponent>(ComponentTemplate))
			{
				ComponentExport.Properties.Add({
					TEXT("max_walk_speed"),
					FUnrealAssistantExportValue::MakeNumber(CharacterMovementComponent->MaxWalkSpeed)
				});
			}

			Algo::Sort(ComponentExport.Properties, [](const FUnrealAssistantBlueprintComponentPropertyExport& Left, const FUnrealAssistantBlueprintComponentPropertyExport& Right)
			{
				return Left.Name < Right.Name;
			});

			OutComponents.Add(MoveTemp(ComponentExport));
		}

		Algo::Sort(OutComponents, [](const FUnrealAssistantBlueprintComponentExport& Left, const FUnrealAssistantBlueprintComponentExport& Right)
		{
			return Left.Id < Right.Id;
		});
	}

	FString GetBlueprintPinDirectionName(EEdGraphPinDirection Direction)
	{
		switch (Direction)
		{
		case EGPD_Input:
			return TEXT("Input");
		case EGPD_Output:
			return TEXT("Output");
		default:
			return LexToString(static_cast<int32>(Direction));
		}
	}

	FString GetBlueprintPinContainerTypeName(EPinContainerType ContainerType)
	{
		switch (ContainerType)
		{
		case EPinContainerType::None:
			return TEXT("None");
		case EPinContainerType::Array:
			return TEXT("Array");
		case EPinContainerType::Set:
			return TEXT("Set");
		case EPinContainerType::Map:
			return TEXT("Map");
		default:
			return LexToString(static_cast<int32>(ContainerType));
		}
	}

	FString GetBlueprintAdvancedPinDisplayName(ENodeAdvancedPins::Type AdvancedPinDisplay)
	{
		switch (AdvancedPinDisplay)
		{
		case ENodeAdvancedPins::NoPins:
			return TEXT("NoPins");
		case ENodeAdvancedPins::Hidden:
			return TEXT("Hidden");
		case ENodeAdvancedPins::Shown:
			return TEXT("Shown");
		default:
			return LexToString(static_cast<int32>(AdvancedPinDisplay));
		}
	}

	FString GetBlueprintPinDisplayName(const UEdGraphPin* Pin)
	{
		if (Pin == nullptr)
		{
			return FString();
		}

		const FString FriendlyName = Pin->PinFriendlyName.ToString();
		return FriendlyName.IsEmpty() ? Pin->PinName.ToString() : FriendlyName;
	}

	FString GetBlueprintNodeSemanticType(const UEdGraphNode* Node)
	{
		if (Node == nullptr)
		{
			return FString();
		}

		if (Cast<UAnimGraphNode_StateMachineBase>(Node) != nullptr)
		{
			return TEXT("AnimStateMachine");
		}
		if (Cast<UAnimStateTransitionNode>(Node) != nullptr)
		{
			return TEXT("AnimStateTransition");
		}
		if (Cast<UAnimStateEntryNode>(Node) != nullptr)
		{
			return TEXT("AnimStateEntry");
		}
		if (Cast<UAnimStateAliasNode>(Node) != nullptr)
		{
			return TEXT("AnimStateAlias");
		}
		if (Cast<UAnimStateConduitNode>(Node) != nullptr)
		{
			return TEXT("AnimStateConduit");
		}
		if (Cast<UAnimStateNode>(Node) != nullptr)
		{
			return TEXT("AnimState");
		}

		if (Cast<UK2Node_CallFunction>(Node) != nullptr)
		{
			return TEXT("CallFunction");
		}
		if (Cast<UK2Node_Variable>(Node) != nullptr)
		{
			return TEXT("Variable");
		}
		if (Cast<UK2Node_CustomEvent>(Node) != nullptr)
		{
			return TEXT("CustomEvent");
		}
		if (Cast<UK2Node_Event>(Node) != nullptr)
		{
			return TEXT("Event");
		}
		if (Cast<UK2Node_MacroInstance>(Node) != nullptr)
		{
			return TEXT("MacroInstance");
		}
		if (Cast<UK2Node_Timeline>(Node) != nullptr)
		{
			return TEXT("Timeline");
		}
		if (Cast<UK2Node_Knot>(Node) != nullptr)
		{
			return TEXT("Knot");
		}

		return Node->GetClass()->GetName();
	}

	void AddBlueprintNodeDetail(TArray<FUnrealAssistantBlueprintNodeDetailExport>& OutDetails, const TCHAR* Name, const FString& Value)
	{
		if (Name == nullptr || Value.IsEmpty())
		{
			return;
		}

		OutDetails.Add({ Name, FUnrealAssistantExportValue::MakeString(Value) });
	}

	void AddBlueprintNodeDetail(TArray<FUnrealAssistantBlueprintNodeDetailExport>& OutDetails, const TCHAR* Name, bool bValue)
	{
		if (Name == nullptr)
		{
			return;
		}

		OutDetails.Add({ Name, FUnrealAssistantExportValue::MakeBool(bValue) });
	}

	void AddBlueprintNodeDetail(TArray<FUnrealAssistantBlueprintNodeDetailExport>& OutDetails, const TCHAR* Name, int64 Value)
	{
		if (Name == nullptr)
		{
			return;
		}

		OutDetails.Add({ Name, FUnrealAssistantExportValue::MakeInt64(Value) });
	}

	void AddBlueprintNodeDetail(TArray<FUnrealAssistantBlueprintNodeDetailExport>& OutDetails, const TCHAR* Name, double Value)
	{
		if (Name == nullptr)
		{
			return;
		}

		OutDetails.Add({ Name, FUnrealAssistantExportValue::MakeNumber(Value) });
	}

	void AddBlueprintNodeDetail(TArray<FUnrealAssistantBlueprintNodeDetailExport>& OutDetails, const TCHAR* Name, TArray<FString> Values)
	{
		if (Name == nullptr || Values.Num() == 0)
		{
			return;
		}

		OutDetails.Add({ Name, FUnrealAssistantExportValue::MakeStringArray(MoveTemp(Values)) });
	}

	void AddBlueprintMemberReferenceDetails(
		const FMemberReference& MemberReference,
		const FString& Prefix,
		TArray<FUnrealAssistantBlueprintNodeDetailExport>& OutDetails)
	{
		const FString MemberNameKey = Prefix + TEXT("_member_name");
		const FString MemberParentKey = Prefix + TEXT("_member_parent_class");
		const FString MemberGuidKey = Prefix + TEXT("_member_guid");
		const FString MemberScopeKey = Prefix + TEXT("_member_scope");
		const FString SelfContextKey = Prefix + TEXT("_self_context");

		AddBlueprintNodeDetail(OutDetails, *MemberNameKey, MemberReference.GetMemberName().ToString());
		AddBlueprintNodeDetail(OutDetails, *MemberParentKey, MemberReference.GetMemberParentClass() != nullptr ? MemberReference.GetMemberParentClass()->GetPathName() : FString());
		AddBlueprintNodeDetail(OutDetails, *MemberGuidKey, GetGuidString(MemberReference.GetMemberGuid()));
		AddBlueprintNodeDetail(OutDetails, *MemberScopeKey, MemberReference.GetMemberScopeName());
		AddBlueprintNodeDetail(OutDetails, *SelfContextKey, MemberReference.IsSelfContext());
	}

	FString GetBlueprintNodeId(const UEdGraphNode* Node)
	{
		if (Node == nullptr)
		{
			return FString();
		}

		return Node->NodeGuid.IsValid()
			? GetGuidString(Node->NodeGuid)
			: Node->GetPathName();
	}

	FString GetBlueprintPinId(const UEdGraphNode* Node, const UEdGraphPin* Pin, int32 PinIndex)
	{
		if (Pin == nullptr)
		{
			return FString();
		}

		if (Pin->PersistentGuid.IsValid())
		{
			return GetGuidString(Pin->PersistentGuid);
		}

		return FString::Printf(
			TEXT("%s:%s:%s:%d"),
			*GetBlueprintNodeId(Node),
			*GetBlueprintPinDirectionName(Pin->Direction),
			*GetBlueprintPinDisplayName(Pin),
			PinIndex);
	}

	void CollectBlueprintNodeDetails(const UEdGraphNode* Node, FUnrealAssistantBlueprintNodeExport& OutNode)
	{
		if (const UAnimGraphNode_StateMachineBase* StateMachineNode = Cast<UAnimGraphNode_StateMachineBase>(Node))
		{
			AddBlueprintNodeDetail(
				OutNode.Details,
				TEXT("state_machine_name"),
				const_cast<UAnimGraphNode_StateMachineBase*>(StateMachineNode)->GetStateMachineName());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("editor_state_machine_graph"), GetStableAssetReference(StateMachineNode->EditorStateMachineGraph));

			if (const UAnimationStateMachineGraph* StateMachineGraph = StateMachineNode->EditorStateMachineGraph)
			{
				int64 StateCount = 0;
				int64 TransitionCount = 0;
				int64 ConduitCount = 0;
				int64 AliasCount = 0;
				for (UEdGraphNode* StateMachineGraphNode : StateMachineGraph->Nodes)
				{
					if (Cast<UAnimStateTransitionNode>(StateMachineGraphNode) != nullptr)
					{
						++TransitionCount;
					}
					else if (Cast<UAnimStateAliasNode>(StateMachineGraphNode) != nullptr)
					{
						++AliasCount;
					}
					else if (Cast<UAnimStateConduitNode>(StateMachineGraphNode) != nullptr)
					{
						++ConduitCount;
					}
					else if (Cast<UAnimStateNode>(StateMachineGraphNode) != nullptr)
					{
						++StateCount;
					}
				}

				AddBlueprintNodeDetail(OutNode.Details, TEXT("state_count"), StateCount);
				AddBlueprintNodeDetail(OutNode.Details, TEXT("transition_count"), TransitionCount);
				AddBlueprintNodeDetail(OutNode.Details, TEXT("conduit_count"), ConduitCount);
				AddBlueprintNodeDetail(OutNode.Details, TEXT("alias_count"), AliasCount);
				AddBlueprintNodeDetail(OutNode.Details, TEXT("entry_node_id"), GetBlueprintNodeId(StateMachineGraph->EntryNode));
			}
		}

		if (const UAnimStateEntryNode* EntryNode = Cast<UAnimStateEntryNode>(Node))
		{
			const UEdGraphNode* OutputNode = EntryNode->GetOutputNode();
			AddBlueprintNodeDetail(OutNode.Details, TEXT("entry_output_node_id"), GetBlueprintNodeId(OutputNode));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("entry_output_node_name"), OutputNode != nullptr ? OutputNode->GetName() : FString());
		}

		if (const UAnimStateNodeBase* StateNodeBase = Cast<UAnimStateNodeBase>(Node))
		{
			AddBlueprintNodeDetail(OutNode.Details, TEXT("state_name"), StateNodeBase->GetStateName());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("bound_graph"), GetStableAssetReference(StateNodeBase->GetBoundGraph()));

			TArray<UAnimStateTransitionNode*> Transitions;
			StateNodeBase->GetTransitionList(Transitions, true);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("outgoing_transition_count"), static_cast<int64>(Transitions.Num()));

			TArray<FString> OutgoingTransitionIds;
			TArray<FString> OutgoingTransitionNames;
			OutgoingTransitionIds.Reserve(Transitions.Num());
			OutgoingTransitionNames.Reserve(Transitions.Num());
			for (const UAnimStateTransitionNode* Transition : Transitions)
			{
				if (Transition == nullptr)
				{
					continue;
				}

				OutgoingTransitionIds.Add(GetBlueprintNodeId(Transition));
				OutgoingTransitionNames.Add(Transition->GetStateName());
			}
			Algo::Sort(OutgoingTransitionIds);
			Algo::Sort(OutgoingTransitionNames);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("outgoing_transition_ids"), MoveTemp(OutgoingTransitionIds));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("outgoing_transition_names"), MoveTemp(OutgoingTransitionNames));
		}

		if (const UAnimStateNode* StateNode = Cast<UAnimStateNode>(Node))
		{
			AddBlueprintNodeDetail(OutNode.Details, TEXT("state_type"), GetEnumValueName(static_cast<EAnimStateType>(StateNode->StateType)));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("always_reset_on_entry"), StateNode->bAlwaysResetOnEntry);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("state_entered_notify"), GetNotifyName(StateNode->StateEntered));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("state_left_notify"), GetNotifyName(StateNode->StateLeft));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("state_fully_blended_notify"), GetNotifyName(StateNode->StateFullyBlended));
		}

		if (const UAnimStateAliasNode* AliasNode = Cast<UAnimStateAliasNode>(Node))
		{
			TArray<FString> AliasedStateNames;
			for (const TWeakObjectPtr<UAnimStateNodeBase>& AliasedState : AliasNode->GetAliasedStates())
			{
				if (AliasedState.IsValid())
				{
					AliasedStateNames.Add(AliasedState->GetStateName());
				}
			}
			Algo::Sort(AliasedStateNames);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("aliased_state_count"), static_cast<int64>(AliasedStateNames.Num()));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("aliased_state_names"), MoveTemp(AliasedStateNames));
		}

		if (const UAnimStateTransitionNode* TransitionNode = Cast<UAnimStateTransitionNode>(Node))
		{
			const UAnimStateNodeBase* PreviousState = TransitionNode->GetPreviousState();
			const UAnimStateNodeBase* NextState = TransitionNode->GetNextState();

			AddBlueprintNodeDetail(OutNode.Details, TEXT("previous_state_id"), GetBlueprintNodeId(PreviousState));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("previous_state_name"), PreviousState != nullptr ? PreviousState->GetStateName() : FString());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("next_state_id"), GetBlueprintNodeId(NextState));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("next_state_name"), NextState != nullptr ? NextState->GetStateName() : FString());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("priority_order"), static_cast<int64>(TransitionNode->PriorityOrder));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("crossfade_duration"), static_cast<double>(TransitionNode->CrossfadeDuration));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("blend_mode"), GetEnumValueName(TransitionNode->BlendMode));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("automatic_rule_based_on_sequence_player_in_state"), TransitionNode->bAutomaticRuleBasedOnSequencePlayerInState);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("automatic_rule_trigger_time"), static_cast<double>(TransitionNode->AutomaticRuleTriggerTime));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("sync_group_name_to_require_valid_markers_rule"), TransitionNode->SyncGroupNameToRequireValidMarkersRule.ToString());
			AddBlueprintNodeDetail(
				OutNode.Details,
				TEXT("logic_type"),
				GetEnumValueName(static_cast<ETransitionLogicType::Type>(TransitionNode->LogicType.GetValue())));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("bidirectional"), TransitionNode->Bidirectional);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("disabled"), TransitionNode->bDisabled);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("shared_rules"), TransitionNode->bSharedRules);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("shared_rules_name"), TransitionNode->SharedRulesName);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("shared_crossfade"), TransitionNode->bSharedCrossfade);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("shared_crossfade_name"), TransitionNode->SharedCrossfadeName);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("shared_rules_guid"), GetGuidString(TransitionNode->SharedRulesGuid));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("shared_crossfade_guid"), GetGuidString(TransitionNode->SharedCrossfadeGuid));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("transition_rule_graph"), GetStableAssetReference(TransitionNode->GetBoundGraph()));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("custom_transition_graph"), GetStableAssetReference(TransitionNode->GetCustomTransitionGraph()));
		}

		const UK2Node* K2Node = Cast<UK2Node>(Node);
		if (K2Node != nullptr)
		{
			AddBlueprintNodeDetail(OutNode.Details, TEXT("menu_category"), K2Node->GetMenuCategory().ToString());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("is_pure"), K2Node->IsNodePure());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("causes_structural_blueprint_change"), K2Node->NodeCausesStructuralBlueprintChange());
		}

		if (const UK2Node_CallFunction* CallFunctionNode = Cast<UK2Node_CallFunction>(Node))
		{
			AddBlueprintMemberReferenceDetails(CallFunctionNode->FunctionReference, TEXT("function"), OutNode.Details);
		}

		if (const UK2Node_Variable* VariableNode = Cast<UK2Node_Variable>(Node))
		{
			AddBlueprintMemberReferenceDetails(VariableNode->VariableReference, TEXT("variable"), OutNode.Details);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("variable_name"), VariableNode->GetVarName().ToString());
		}

		if (const UK2Node_Event* EventNode = Cast<UK2Node_Event>(Node))
		{
			AddBlueprintMemberReferenceDetails(EventNode->EventReference, TEXT("event"), OutNode.Details);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("custom_function_name"), EventNode->CustomFunctionName.ToString());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("override_function"), EventNode->bOverrideFunction != 0);
		}

		if (Cast<UK2Node_CustomEvent>(Node) != nullptr)
		{
			AddBlueprintNodeDetail(OutNode.Details, TEXT("is_custom_event"), true);
		}

		if (const UK2Node_MacroInstance* MacroInstanceNode = Cast<UK2Node_MacroInstance>(Node))
		{
			AddBlueprintNodeDetail(OutNode.Details, TEXT("macro_graph"), GetStableAssetReference(MacroInstanceNode->GetMacroGraph()));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("source_blueprint"), GetStableAssetReference(MacroInstanceNode->GetSourceBlueprint()));
		}

		if (const UK2Node_Timeline* TimelineNode = Cast<UK2Node_Timeline>(Node))
		{
			AddBlueprintNodeDetail(OutNode.Details, TEXT("timeline_name"), TimelineNode->TimelineName.ToString());
			AddBlueprintNodeDetail(OutNode.Details, TEXT("timeline_guid"), GetGuidString(TimelineNode->TimelineGuid));
			AddBlueprintNodeDetail(OutNode.Details, TEXT("auto_play"), TimelineNode->bAutoPlay != 0);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("loop"), TimelineNode->bLoop != 0);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("replicated"), TimelineNode->bReplicated != 0);
			AddBlueprintNodeDetail(OutNode.Details, TEXT("ignore_time_dilation"), TimelineNode->bIgnoreTimeDilation != 0);
		}

		Algo::Sort(OutNode.Details, [](const FUnrealAssistantBlueprintNodeDetailExport& Left, const FUnrealAssistantBlueprintNodeDetailExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CollectBlueprintGraphRecursive(
		UEdGraph* Graph,
		FUnrealAssistantBlueprintGraphExport& OutGraph,
		int32 Depth,
		const FString& ParentGraphPath,
		const FString& OwnerNodeId,
		TSet<const UEdGraph*>& RecursionGuard)
	{
		if (Graph == nullptr || RecursionGuard.Contains(Graph))
		{
			return;
		}

		RecursionGuard.Add(Graph);

		OutGraph.Name = Graph->GetName();
		OutGraph.ObjectPath = Graph->GetPathName();
		OutGraph.GraphClass = Graph->GetClass()->GetPathName();
		OutGraph.SchemaClass = Graph->GetSchema() != nullptr ? Graph->GetSchema()->GetClass()->GetPathName() : FString();
		OutGraph.GraphGuid = GetGuidString(Graph->GraphGuid);
		OutGraph.ParentGraphPath = ParentGraphPath;
		OutGraph.OwnerNodeId = OwnerNodeId;
		OutGraph.Depth = Depth;
		OutGraph.bEditable = Graph->bEditable;
		OutGraph.bAllowDeletion = Graph->bAllowDeletion;
		OutGraph.bAllowRenaming = Graph->bAllowRenaming;

		OutGraph.Nodes.Reserve(Graph->Nodes.Num());
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}

			FUnrealAssistantBlueprintNodeExport NodeExport;
			NodeExport.NodeId = GetBlueprintNodeId(Node);
			NodeExport.Name = Node->GetName();
			NodeExport.Title = Node->GetNodeTitle(ENodeTitleType::FullTitle).ToString();
			NodeExport.ClassPath = Node->GetClass()->GetPathName();
			NodeExport.ObjectPath = Node->GetPathName();
			NodeExport.NodeGuid = GetGuidString(Node->NodeGuid);
			NodeExport.Tooltip = Node->GetTooltipText().ToString();
			NodeExport.Comment = Node->NodeComment;
			NodeExport.EnabledState = LexToString(Node->GetDesiredEnabledState());
			NodeExport.AdvancedPinDisplay = GetBlueprintAdvancedPinDisplayName(Node->AdvancedPinDisplay);
			NodeExport.SemanticType = GetBlueprintNodeSemanticType(Node);
			NodeExport.ErrorMessage = Node->ErrorMsg;
			NodeExport.CommentColor = Node->GetNodeCommentColor();
			NodeExport.PositionX = Node->NodePosX;
			NodeExport.PositionY = Node->NodePosY;
			NodeExport.Width = Node->NodeWidth;
			NodeExport.Height = Node->NodeHeight;
			NodeExport.ErrorType = Node->ErrorType;
			NodeExport.bEnabled = Node->IsNodeEnabled();
			NodeExport.bCommentBubbleVisible = Node->bCommentBubbleVisible;
			NodeExport.bCommentBubblePinned = Node->bCommentBubblePinned;
			NodeExport.bCanDuplicateNode = Node->CanDuplicateNode();
			NodeExport.bCanUserDeleteNode = Node->CanUserDeleteNode();
			NodeExport.bCanRenameNode = Node->bCanRenameNode;
			NodeExport.bHasCompilerMessage = Node->bHasCompilerMessage;
			if (const UK2Node* K2Node = Cast<UK2Node>(Node))
			{
				NodeExport.bPure = K2Node->IsNodePure();
			}

			NodeExport.Pins.Reserve(Node->Pins.Num());
			for (int32 PinIndex = 0; PinIndex < Node->Pins.Num(); ++PinIndex)
			{
				UEdGraphPin* Pin = Node->Pins[PinIndex];
				if (Pin == nullptr)
				{
					continue;
				}

				FUnrealAssistantBlueprintPinExport PinExport;
				PinExport.PinId = GetBlueprintPinId(Node, Pin, PinIndex);
				PinExport.Name = Pin->PinName.ToString();
				PinExport.FriendlyName = Pin->PinFriendlyName.ToString();
				PinExport.Direction = GetBlueprintPinDirectionName(Pin->Direction);
				PinExport.TypeCategory = Pin->PinType.PinCategory.ToString();
				PinExport.TypeSubCategory = Pin->PinType.PinSubCategory.ToString();
				PinExport.TypeSubCategoryObject = Pin->PinType.PinSubCategoryObject.IsValid() ? Pin->PinType.PinSubCategoryObject->GetPathName() : FString();
				PinExport.TypeSubCategoryMemberName = Pin->PinType.PinSubCategoryMemberReference.MemberName.ToString();
				PinExport.TypeSubCategoryMemberParentClass = Pin->PinType.PinSubCategoryMemberReference.GetMemberParentClass() != nullptr
					? Pin->PinType.PinSubCategoryMemberReference.GetMemberParentClass()->GetPathName()
					: FString();
				PinExport.TypeContainer = GetBlueprintPinContainerTypeName(Pin->PinType.ContainerType);
				PinExport.ValueCategory = Pin->PinType.PinValueType.TerminalCategory.ToString();
				PinExport.ValueSubCategory = Pin->PinType.PinValueType.TerminalSubCategory.ToString();
				PinExport.ValueSubCategoryObject = Pin->PinType.PinValueType.TerminalSubCategoryObject.IsValid()
					? Pin->PinType.PinValueType.TerminalSubCategoryObject->GetPathName()
					: FString();
				PinExport.DefaultValue = Pin->DefaultValue;
				PinExport.DefaultTextValue = Pin->DefaultTextValue.ToString();
				PinExport.DefaultObject = GetStableAssetReference(Pin->DefaultObject);
				PinExport.AutogeneratedDefaultValue = Pin->AutogeneratedDefaultValue;
				PinExport.Tooltip = Pin->PinToolTip;
				PinExport.Index = PinIndex;
				PinExport.bConnected = Pin->HasAnyConnections();
				PinExport.bHidden = Pin->bHidden;
				PinExport.bNotConnectable = Pin->bNotConnectable;
				PinExport.bDefaultValueIsReadOnly = Pin->bDefaultValueIsReadOnly;
				PinExport.bDefaultValueIsIgnored = Pin->bDefaultValueIsIgnored;
				PinExport.bAdvancedView = Pin->bAdvancedView;
				PinExport.bOrphanedPin = Pin->bOrphanedPin;
				PinExport.bReference = Pin->PinType.bIsReference;
				PinExport.bConst = Pin->PinType.bIsConst;
				PinExport.bContainer = Pin->PinType.IsContainer();
				PinExport.bExec = Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;

				PinExport.LinkedTo.Reserve(Pin->LinkedTo.Num());
				for (const UEdGraphPin* LinkedPin : Pin->LinkedTo)
				{
					if (LinkedPin == nullptr || LinkedPin->GetOwningNodeUnchecked() == nullptr)
					{
						continue;
					}

					const UEdGraphNode* LinkedNode = LinkedPin->GetOwningNodeUnchecked();
					const int32 LinkedPinIndex = LinkedNode->Pins.IndexOfByKey(const_cast<UEdGraphPin*>(LinkedPin));
					PinExport.LinkedTo.Add({
						GetBlueprintNodeId(LinkedNode),
						GetBlueprintPinId(LinkedNode, LinkedPin, LinkedPinIndex),
						GetBlueprintPinDisplayName(LinkedPin)
					});
				}

				Algo::Sort(PinExport.LinkedTo, [](const FUnrealAssistantBlueprintPinLinkExport& Left, const FUnrealAssistantBlueprintPinLinkExport& Right)
				{
					if (Left.NodeId == Right.NodeId)
					{
						return Left.PinId < Right.PinId;
					}
					return Left.NodeId < Right.NodeId;
				});

				NodeExport.Pins.Add(MoveTemp(PinExport));
			}

			TArray<UEdGraph*> NodeSubgraphs = Node->GetSubGraphs();
			for (UEdGraph* NodeSubgraph : NodeSubgraphs)
			{
				if (NodeSubgraph != nullptr)
				{
					NodeExport.SubgraphPaths.Add(NodeSubgraph->GetPathName());
				}
			}
			Algo::Sort(NodeExport.SubgraphPaths);
			NodeExport.SubgraphPaths.SetNum(Algo::Unique(NodeExport.SubgraphPaths));

			CollectBlueprintNodeProperties(Node, NodeExport);
			CollectBlueprintNodeDetails(Node, NodeExport);
			OutGraph.Nodes.Add(MoveTemp(NodeExport));
		}

		Algo::Sort(OutGraph.Nodes, [](const FUnrealAssistantBlueprintNodeExport& Left, const FUnrealAssistantBlueprintNodeExport& Right)
		{
			return Left.NodeId < Right.NodeId;
		});

		TSet<FString> SeenLinks;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}

			for (int32 PinIndex = 0; PinIndex < Node->Pins.Num(); ++PinIndex)
			{
				UEdGraphPin* Pin = Node->Pins[PinIndex];
				if (Pin == nullptr || Pin->Direction == EGPD_Input)
				{
					continue;
				}

				const FString SourceNodeId = GetBlueprintNodeId(Node);
				const FString SourcePinId = GetBlueprintPinId(Node, Pin, PinIndex);
				const FString SourcePinName = GetBlueprintPinDisplayName(Pin);

				for (const UEdGraphPin* LinkedPin : Pin->LinkedTo)
				{
					if (LinkedPin == nullptr || LinkedPin->GetOwningNodeUnchecked() == nullptr)
					{
						continue;
					}

					const UEdGraphNode* LinkedNode = LinkedPin->GetOwningNodeUnchecked();
					const int32 LinkedPinIndex = LinkedNode->Pins.IndexOfByKey(const_cast<UEdGraphPin*>(LinkedPin));
					const FString TargetNodeId = GetBlueprintNodeId(LinkedNode);
					const FString TargetPinId = GetBlueprintPinId(LinkedNode, LinkedPin, LinkedPinIndex);
					const FString LinkKey = SourcePinId + TEXT("->") + TargetPinId;
					if (SeenLinks.Contains(LinkKey))
					{
						continue;
					}
					SeenLinks.Add(LinkKey);

					OutGraph.Links.Add({
						SourceNodeId,
						SourcePinId,
						SourcePinName,
						TargetNodeId,
						TargetPinId,
						GetBlueprintPinDisplayName(LinkedPin)
					});
				}
			}
		}

		Algo::Sort(OutGraph.Links, [](const FUnrealAssistantBlueprintLinkExport& Left, const FUnrealAssistantBlueprintLinkExport& Right)
		{
			if (Left.SourceNodeId == Right.SourceNodeId)
			{
				if (Left.SourcePinId == Right.SourcePinId)
				{
					if (Left.TargetNodeId == Right.TargetNodeId)
					{
						return Left.TargetPinId < Right.TargetPinId;
					}
					return Left.TargetNodeId < Right.TargetNodeId;
				}
				return Left.SourcePinId < Right.SourcePinId;
			}
			return Left.SourceNodeId < Right.SourceNodeId;
		});

		TMap<UEdGraph*, FString> SubgraphOwners;
		for (const TObjectPtr<UEdGraph>& DirectSubgraph : Graph->SubGraphs)
		{
			if (DirectSubgraph != nullptr)
			{
				SubgraphOwners.FindOrAdd(DirectSubgraph.Get()) = FString();
			}
		}

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}

			const FString NodeId = GetBlueprintNodeId(Node);
			for (UEdGraph* NodeSubgraph : Node->GetSubGraphs())
			{
				if (NodeSubgraph == nullptr)
				{
					continue;
				}

				FString& OwnerId = SubgraphOwners.FindOrAdd(NodeSubgraph);
				if (OwnerId.IsEmpty())
				{
					OwnerId = NodeId;
				}
			}
		}

		TArray<UEdGraph*> SortedSubgraphs;
		SubgraphOwners.GenerateKeyArray(SortedSubgraphs);
		Algo::Sort(SortedSubgraphs, [](const UEdGraph* Left, const UEdGraph* Right)
		{
			if (Left == nullptr || Right == nullptr)
			{
				return Left != nullptr;
			}
			return Left->GetPathName() < Right->GetPathName();
		});

		OutGraph.SubgraphCount = SortedSubgraphs.Num();
		OutGraph.LinkCount = OutGraph.Links.Num();
		OutGraph.NodeCount = OutGraph.Nodes.Num();
		OutGraph.SubgraphPaths.Reserve(SortedSubgraphs.Num());
		OutGraph.Subgraphs.Reserve(SortedSubgraphs.Num());
		for (UEdGraph* Subgraph : SortedSubgraphs)
		{
			if (Subgraph == nullptr)
			{
				continue;
			}

			OutGraph.SubgraphPaths.Add(Subgraph->GetPathName());

			FUnrealAssistantBlueprintGraphExport SubgraphExport;
			CollectBlueprintGraphRecursive(
				Subgraph,
				SubgraphExport,
				Depth + 1,
				Graph->GetPathName(),
				SubgraphOwners.FindRef(Subgraph),
				RecursionGuard);
			if (!SubgraphExport.ObjectPath.IsEmpty())
			{
				OutGraph.Subgraphs.Add(MoveTemp(SubgraphExport));
			}
		}

		RecursionGuard.Remove(Graph);
	}

	void CollectBlueprintGraphs(const TArray<TObjectPtr<UEdGraph>>& SourceGraphs, TArray<FUnrealAssistantBlueprintGraphExport>& OutGraphs)
	{
		OutGraphs.Reserve(SourceGraphs.Num());
		for (const TObjectPtr<UEdGraph>& Graph : SourceGraphs)
		{
			if (Graph == nullptr)
			{
				continue;
			}

			FUnrealAssistantBlueprintGraphExport Export;
			TSet<const UEdGraph*> RecursionGuard;
			CollectBlueprintGraphRecursive(Graph.Get(), Export, 0, FString(), FString(), RecursionGuard);
			OutGraphs.Add(MoveTemp(Export));
		}

		Algo::Sort(OutGraphs, [](const FUnrealAssistantBlueprintGraphExport& Left, const FUnrealAssistantBlueprintGraphExport& Right)
		{
			if (Left.ObjectPath == Right.ObjectPath)
			{
				return Left.Name < Right.Name;
			}
			return Left.ObjectPath < Right.ObjectPath;
		});
	}

	void CollectBlueprintImplementedInterfaces(UBlueprint* Blueprint, TArray<FString>& OutInterfaces)
	{
		if (Blueprint == nullptr)
		{
			return;
		}

		OutInterfaces.Reserve(Blueprint->ImplementedInterfaces.Num());
		for (const FBPInterfaceDescription& InterfaceDescription : Blueprint->ImplementedInterfaces)
		{
			const UClass* InterfaceClass = InterfaceDescription.Interface.Get();
			if (InterfaceClass == nullptr)
			{
				continue;
			}

			OutInterfaces.Add(InterfaceClass->GetPathName());
		}

		Algo::Sort(OutInterfaces);
	}

	FString GetRigElementTypeName(ERigElementType ElementType)
	{
		return GetEnumValueName(ElementType);
	}

	FString GetEulerRotationOrderName(EEulerRotationOrder RotationOrder)
	{
		switch (RotationOrder)
		{
		case EEulerRotationOrder::XYZ:
			return TEXT("XYZ");
		case EEulerRotationOrder::XZY:
			return TEXT("XZY");
		case EEulerRotationOrder::YXZ:
			return TEXT("YXZ");
		case EEulerRotationOrder::YZX:
			return TEXT("YZX");
		case EEulerRotationOrder::ZXY:
			return TEXT("ZXY");
		case EEulerRotationOrder::ZYX:
			return TEXT("ZYX");
		default:
			return LexToString(static_cast<int32>(RotationOrder));
		}
	}

	TArray<FString> ConvertRigElementKeysToStrings(const TArray<FRigElementKey>& Keys)
	{
		TArray<FString> Result;
		Result.Reserve(Keys.Num());
		for (const FRigElementKey& Key : Keys)
		{
			Result.Add(Key.ToString());
		}
		Algo::Sort(Result);
		return Result;
	}

	FString GetSoftObjectPathString(const FSoftObjectPath& Path)
	{
		return Path.IsNull() ? FString() : Path.ToString();
	}

	FString GetSoftClassPathString(const FSoftClassPath& Path)
	{
		return Path.IsNull() ? FString() : Path.ToString();
	}

	void CollectRigVMVariables(const TArray<FRigVMGraphVariableDescription>& SourceVariables, TArray<FUnrealAssistantRigVMVariableExport>& OutVariables)
	{
		OutVariables.Reserve(SourceVariables.Num());
		for (const FRigVMGraphVariableDescription& Variable : SourceVariables)
		{
			FUnrealAssistantRigVMVariableExport Export;
			Export.Name = Variable.Name.ToString();
			Export.CppType = Variable.CPPType;
			Export.CppTypeObject = Variable.CPPTypeObject != nullptr
				? Variable.CPPTypeObject->GetPathName()
				: (Variable.CPPTypeObjectPath.IsNone() ? FString() : Variable.CPPTypeObjectPath.ToString());
			Export.DefaultValue = Variable.DefaultValue;
			Export.Category = Variable.Category.ToString();
			OutVariables.Add(MoveTemp(Export));
		}

		Algo::Sort(OutVariables, [](const FUnrealAssistantRigVMVariableExport& Left, const FUnrealAssistantRigVMVariableExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	FString ResolveRigVMVariableDefaultValue(const UClass* GeneratedClass, const FUnrealAssistantRigVMVariableExport& Variable)
	{
		if (!Variable.DefaultValue.IsEmpty() || GeneratedClass == nullptr)
		{
			return Variable.DefaultValue;
		}

		const UObject* DefaultObject = GeneratedClass->GetDefaultObject(false);
		if (DefaultObject == nullptr)
		{
			return Variable.DefaultValue;
		}

		const FProperty* Property = FindFProperty<FProperty>(GeneratedClass, FName(*Variable.Name));
		if (Property == nullptr)
		{
			return Variable.DefaultValue;
		}

		const void* ValuePtr = Property->ContainerPtrToValuePtr<const void>(DefaultObject);
		if (ValuePtr == nullptr)
		{
			return Variable.DefaultValue;
		}

		FString ValueText;
		Property->ExportTextItem_Direct(ValueText, ValuePtr, nullptr, nullptr, PPF_None);
		return ValueText;
	}

	void CollectRigVMGraphs(const TArray<URigVMGraph*>& SourceGraphs, TArray<FUnrealAssistantRigVMGraphExport>& OutGraphs)
	{
		OutGraphs.Reserve(SourceGraphs.Num());
		for (URigVMGraph* Graph : SourceGraphs)
		{
			if (Graph == nullptr)
			{
				continue;
			}

			FUnrealAssistantRigVMGraphExport Export;
			Export.GraphName = Graph->GetGraphName();
			Export.NodePath = Graph->GetNodePath();
			Export.SchemaClass = Graph->GetSchemaClass() != nullptr ? Graph->GetSchemaClass()->GetPathName() : FString();
			Export.GraphDepth = Graph->GetGraphDepth();
			Export.ContainedGraphCount = Graph->GetContainedGraphs(false).Num();
			Export.NodeCount = Graph->GetNodes().Num();
			Export.LinkCount = Graph->GetLinks().Num();
			Export.bTopLevel = Graph->IsTopLevelGraph();
			Export.bRootGraph = Graph->IsRootGraph();

			TArray<FName> EventNames = Graph->GetEventNames();
			Export.EventNames.Reserve(EventNames.Num());
			for (const FName EventName : EventNames)
			{
				Export.EventNames.Add(EventName.ToString());
			}
			Algo::Sort(Export.EventNames);

			CollectRigVMVariables(Graph->GetLocalVariables(false), Export.LocalVariables);
			CollectRigVMVariables(Graph->GetInputArguments(), Export.InputArguments);
			CollectRigVMVariables(Graph->GetOutputArguments(), Export.OutputArguments);

			Export.Nodes.Reserve(Graph->GetNodes().Num());
			for (URigVMNode* Node : Graph->GetNodes())
			{
				if (Node == nullptr)
				{
					continue;
				}

				FUnrealAssistantRigVMNodeExport NodeExport;
				NodeExport.Name = Node->GetName();
				NodeExport.NodePath = Node->GetNodePath();
				NodeExport.Title = Node->GetNodeTitle();
				NodeExport.ClassPath = Node->GetClass()->GetPathName();
				NodeExport.EventName = Node->IsEvent() ? Node->GetEventName().ToString() : FString();
				NodeExport.Position = Node->GetPosition();
				NodeExport.Size = Node->GetSize();
				NodeExport.Color = Node->GetNodeColor();
				NodeExport.PinCount = Node->GetPins().Num();
				NodeExport.OrphanedPinCount = Node->GetOrphanedPins().Num();
				NodeExport.bSelected = Node->IsSelected();
				NodeExport.bVisibleInUi = Node->IsVisibleInUI();
				NodeExport.bPure = Node->IsPure();
				NodeExport.bMutable = Node->IsMutable();
				Export.Nodes.Add(MoveTemp(NodeExport));
			}

			Algo::Sort(Export.Nodes, [](const FUnrealAssistantRigVMNodeExport& Left, const FUnrealAssistantRigVMNodeExport& Right)
			{
				return Left.NodePath < Right.NodePath;
			});

			Export.Links.Reserve(Graph->GetLinks().Num());
			for (URigVMLink* Link : Graph->GetLinks())
			{
				if (Link != nullptr)
				{
					Export.Links.Add(Link->GetPinPathRepresentation());
				}
			}
			Algo::Sort(Export.Links);

			OutGraphs.Add(MoveTemp(Export));
		}

		Algo::Sort(OutGraphs, [](const FUnrealAssistantRigVMGraphExport& Left, const FUnrealAssistantRigVMGraphExport& Right)
		{
			if (Left.NodePath == Right.NodePath)
			{
				return Left.GraphName < Right.GraphName;
			}
			return Left.NodePath < Right.NodePath;
		});
	}

	void CollectControlRigHierarchyElements(URigHierarchy* Hierarchy, TArray<FUnrealAssistantControlRigHierarchyElementExport>& OutElements)
	{
		if (Hierarchy == nullptr)
		{
			return;
		}

		OutElements.Reserve(Hierarchy->Num());
		for (int32 ElementIndex = 0; ElementIndex < Hierarchy->Num(); ++ElementIndex)
		{
			FRigBaseElement* Element = Hierarchy->Get(ElementIndex);
			if (Element == nullptr)
			{
				continue;
			}

			FUnrealAssistantControlRigHierarchyElementExport Export;
			Export.Key = Element->GetKey().ToString();
			Export.Name = Element->GetFName().ToString();
			Export.DisplayName = Element->GetDisplayName().ToString();
			Export.Type = GetRigElementTypeName(Element->GetType());
			Export.ParentKeys = ConvertRigElementKeysToStrings(Hierarchy->GetParents(Element->GetKey(), false));
			Export.ChildKeys = ConvertRigElementKeysToStrings(Hierarchy->GetChildren(Element->GetKey(), false));
			Export.bSelected = Element->IsSelected();
			Export.bProcedural = Element->IsProcedural();

			if (Element->GetNumTransforms() > 0)
			{
				Export.bHasTransforms = true;
				Export.LocalTransform = Hierarchy->GetLocalTransform(Element->GetKey(), false);
				Export.GlobalTransform = Hierarchy->GetGlobalTransform(Element->GetKey(), false);
				Export.InitialLocalTransform = Hierarchy->GetLocalTransform(Element->GetKey(), true);
				Export.InitialGlobalTransform = Hierarchy->GetGlobalTransform(Element->GetKey(), true);
			}

			if (FRigControlElement* ControlElement = Cast<FRigControlElement>(Element))
			{
				Export.bHasControlData = true;
				Export.ControlType = GetEnumValueName(ControlElement->Settings.ControlType);
				Export.AnimationType = GetEnumValueName(ControlElement->Settings.AnimationType);
				Export.ShapeName = ControlElement->Settings.ShapeName.ToString();
				Export.ControlEnum = ControlElement->Settings.ControlEnum != nullptr ? ControlElement->Settings.ControlEnum->GetPathName() : FString();
				Export.PreferredRotationOrder = GetEulerRotationOrderName(ControlElement->Settings.PreferredRotationOrder);
				Export.bShapeVisible = ControlElement->Settings.bShapeVisible;
				Export.bIsTransientControl = ControlElement->Settings.bIsTransientControl;
				Export.bGroupWithParentControl = ControlElement->Settings.bGroupWithParentControl;
				Export.bRestrictSpaceSwitching = ControlElement->Settings.bRestrictSpaceSwitching;
				Export.bIsAnimationChannel = ControlElement->IsAnimationChannel();
				Export.bCanDriveControls = ControlElement->CanDriveControls();
				Export.ShapeColor = ControlElement->Settings.ShapeColor;
				Export.DrivenControls = ConvertRigElementKeysToStrings(ControlElement->Settings.DrivenControls);
				Export.CurrentValue = Hierarchy->GetControlPinDefaultValue(ControlElement, false, ERigControlValueType::Current);
				Export.InitialValue = Hierarchy->GetControlPinDefaultValue(ControlElement, false, ERigControlValueType::Initial);
			}
			else if (FRigCurveElement* CurveElement = Cast<FRigCurveElement>(Element))
			{
				Export.bHasCurveValue = true;
				Export.CurveValue = Hierarchy->GetCurveValue(CurveElement);
			}

			OutElements.Add(MoveTemp(Export));
		}

		Algo::Sort(OutElements, [](const FUnrealAssistantControlRigHierarchyElementExport& Left, const FUnrealAssistantControlRigHierarchyElementExport& Right)
		{
			return Left.Key < Right.Key;
		});
	}

	void CollectControlRigModuleReferences(const TArray<FModuleReferenceData>& SourceReferences, TArray<FUnrealAssistantControlRigModuleReferenceExport>& OutReferences)
	{
		OutReferences.Reserve(SourceReferences.Num());
		for (const FModuleReferenceData& Reference : SourceReferences)
		{
			FUnrealAssistantControlRigModuleReferenceExport Export;
			Export.ModulePath = Reference.ModulePath;
			Export.ReferencedModuleClass = GetSoftClassPathString(Reference.ReferencedModule);
			OutReferences.Add(MoveTemp(Export));
		}

		Algo::Sort(OutReferences, [](const FUnrealAssistantControlRigModuleReferenceExport& Left, const FUnrealAssistantControlRigModuleReferenceExport& Right)
		{
			if (Left.ModulePath == Right.ModulePath)
			{
				return Left.ReferencedModuleClass < Right.ReferencedModuleClass;
			}
			return Left.ModulePath < Right.ModulePath;
		});
	}

	void CollectControlRigModules(const TArray<FRigModuleReference>& SourceModules, TArray<FUnrealAssistantControlRigModuleExport>& OutModules)
	{
		OutModules.Reserve(SourceModules.Num());
		for (const FRigModuleReference& Module : SourceModules)
		{
			FUnrealAssistantControlRigModuleExport Export;
			Export.Name = Module.Name.ToString();
			Export.ModulePath = Module.GetModulePath().GetPath();
			Export.ParentModule = Module.ParentModuleName.ToString();
			Export.ReferencedClass = Module.Class.ToSoftObjectPath().ToString();

			Export.Bindings.Reserve(Module.Bindings.Num());
			for (const TPair<FName, FString>& Pair : Module.Bindings)
			{
				Export.Bindings.Add({
					Pair.Key.ToString(),
					Pair.Value
				});
			}

			Algo::Sort(Export.Bindings, [](const FUnrealAssistantStringPairExport& Left, const FUnrealAssistantStringPairExport& Right)
			{
				return Left.Key < Right.Key;
			});

			OutModules.Add(MoveTemp(Export));
		}

		Algo::Sort(OutModules, [](const FUnrealAssistantControlRigModuleExport& Left, const FUnrealAssistantControlRigModuleExport& Right)
		{
			if (Left.ModulePath == Right.ModulePath)
			{
				return Left.Name < Right.Name;
			}
			return Left.ModulePath < Right.ModulePath;
		});
	}

	void CollectControlRigConnections(const FModularRigConnections& SourceConnections, TArray<FUnrealAssistantControlRigConnectionExport>& OutConnections)
	{
		OutConnections.Reserve(SourceConnections.Num());
		for (const FModularRigSingleConnection& Connection : SourceConnections.GetConnectionList())
		{
			FUnrealAssistantControlRigConnectionExport Export;
			Export.Connector = Connection.Connector.ToString();
			Export.Targets = ConvertRigElementKeysToStrings(Connection.Targets);
			OutConnections.Add(MoveTemp(Export));
		}

		Algo::Sort(OutConnections, [](const FUnrealAssistantControlRigConnectionExport& Left, const FUnrealAssistantControlRigConnectionExport& Right)
		{
			return Left.Connector < Right.Connector;
		});
	}

	void CollectAnimNotifyExports(
		const UAnimSequenceBase* AnimSequenceBase,
		const TArray<FAnimNotifyEvent>& SourceNotifies,
		TArray<FUnrealAssistantAnimNotifyExport>& OutNotifies,
		bool bIncludeDuration)
	{
		OutNotifies.Reserve(SourceNotifies.Num());
		for (const FAnimNotifyEvent& NotifyEvent : SourceNotifies)
		{
			FUnrealAssistantAnimNotifyExport NotifyExport;
			NotifyExport.Name = GetNotifyName(NotifyEvent);
			NotifyExport.Time = NotifyEvent.GetTime();
			if (bIncludeDuration)
			{
				NotifyExport.Duration = NotifyEvent.GetDuration();
				NotifyExport.bHasDuration = !FMath::IsNearlyZero(NotifyExport.Duration);
			}
			NotifyExport.TrackIndex = FMath::Max(NotifyEvent.TrackIndex, 0);
			if (AnimSequenceBase != nullptr && AnimSequenceBase->AnimNotifyTracks.IsValidIndex(NotifyExport.TrackIndex))
			{
				NotifyExport.TrackName = AnimSequenceBase->AnimNotifyTracks[NotifyExport.TrackIndex].TrackName.ToString();
			}
			if (NotifyExport.TrackName.IsEmpty())
			{
				NotifyExport.TrackName = FString::FromInt(NotifyExport.TrackIndex + 1);
			}
			NotifyExport.Kind = GetNotifyKind(NotifyEvent);
			NotifyExport.bWriteSupported = NotifyExport.Kind == TEXT("named");
			OutNotifies.Add(MoveTemp(NotifyExport));
		}

		Algo::Sort(OutNotifies, [](const FUnrealAssistantAnimNotifyExport& Left, const FUnrealAssistantAnimNotifyExport& Right)
		{
			if (!FMath::IsNearlyEqual(Left.Time, Right.Time))
			{
				return Left.Time < Right.Time;
			}

			if (Left.TrackIndex != Right.TrackIndex)
			{
				return Left.TrackIndex < Right.TrackIndex;
			}

			if (Left.Name == Right.Name)
			{
				return Left.Kind < Right.Kind;
			}

			return Left.Name < Right.Name;
		});
	}

	void CollectMaterialTextureReferences(const UMaterialInterface* MaterialInterface, TArray<FString>& OutReferences)
	{
		if (MaterialInterface == nullptr)
		{
			return;
		}

		TSet<FString> UniqueReferences;
		for (const TObjectPtr<UObject>& ReferencedObject : MaterialInterface->GetReferencedTextures())
		{
			const UObject* Object = ReferencedObject.Get();
			if (Object == nullptr)
			{
				continue;
			}

			UniqueReferences.Add(GetStableAssetReference(Object));
		}

		OutReferences.Reserve(UniqueReferences.Num());
		for (const FString& Reference : UniqueReferences)
		{
			OutReferences.Add(Reference);
		}
		Algo::Sort(OutReferences);
	}

	void CollectMaterialFunctionReferences(const UMaterial* Material, TArray<FString>& OutReferences)
	{
		if (Material == nullptr)
		{
			return;
		}

		TArray<UMaterialFunctionInterface*> DependentFunctions;
		Material->GetDependentFunctions(DependentFunctions);

		TSet<FString> UniqueReferences;
		for (UMaterialFunctionInterface* DependentFunction : DependentFunctions)
		{
			if (DependentFunction != nullptr)
			{
				UniqueReferences.Add(GetStableAssetReference(DependentFunction));
			}
		}

		OutReferences.Reserve(UniqueReferences.Num());
		for (const FString& Reference : UniqueReferences)
		{
			OutReferences.Add(Reference);
		}
		Algo::Sort(OutReferences);
	}

	void CollectMaterialFunctionReferences(const UMaterialFunctionInterface* MaterialFunction, TArray<FString>& OutReferences)
	{
		if (MaterialFunction == nullptr)
		{
			return;
		}

		TArray<UMaterialFunctionInterface*> DependentFunctions;
		MaterialFunction->GetDependentFunctions(DependentFunctions);

		TSet<FString> UniqueReferences;
		for (UMaterialFunctionInterface* DependentFunction : DependentFunctions)
		{
			if (DependentFunction != nullptr && DependentFunction != MaterialFunction)
			{
				UniqueReferences.Add(GetStableAssetReference(DependentFunction));
			}
		}

		OutReferences.Reserve(UniqueReferences.Num());
		for (const FString& Reference : UniqueReferences)
		{
			OutReferences.Add(Reference);
		}
		Algo::Sort(OutReferences);
	}

	void CollectMaterialExpressionTextureReferences(const TArray<const UMaterialExpression*>& Expressions, TArray<FString>& OutReferences)
	{
		TSet<FString> UniqueReferences;
		for (const UMaterialExpression* Expression : Expressions)
		{
			if (Expression == nullptr)
			{
				continue;
			}

			for (UObject* ReferencedObject : Expression->GetReferencedTextures())
			{
				if (ReferencedObject != nullptr)
				{
					UniqueReferences.Add(GetStableAssetReference(ReferencedObject));
				}
			}
		}

		OutReferences.Reserve(UniqueReferences.Num());
		for (const FString& Reference : UniqueReferences)
		{
			OutReferences.Add(Reference);
		}
		Algo::Sort(OutReferences);
	}

	void CollectMaterialParameters(
		const UMaterialInterface* MaterialInterface,
		EMaterialParameterType ParameterType,
		TArray<FUnrealAssistantMaterialParameterExport>& OutParameters)
	{
		if (MaterialInterface == nullptr)
		{
			return;
		}

		TMap<FMaterialParameterInfo, FMaterialParameterMetadata> RawParameters;
		MaterialInterface->GetAllParametersOfType(ParameterType, RawParameters);

		OutParameters.Reserve(RawParameters.Num());
		for (const TPair<FMaterialParameterInfo, FMaterialParameterMetadata>& Entry : RawParameters)
		{
			FUnrealAssistantMaterialParameterExport Export;
			Export.ParameterInfo = Entry.Key.ToString();
			Export.Name = Entry.Key.Name.ToString();
			Export.Association = GetMaterialParameterAssociationName(Entry.Key.Association);
			Export.AssociationIndex = Entry.Key.Index;
			Export.Metadata = Entry.Value;
			OutParameters.Add(MoveTemp(Export));
		}

		Algo::Sort(OutParameters, [](const FUnrealAssistantMaterialParameterExport& Left, const FUnrealAssistantMaterialParameterExport& Right)
		{
			return Left.ParameterInfo < Right.ParameterInfo;
		});
	}

	void CollectMaterialParameterGroups(
		const UMaterialEditorOnlyData* MaterialEditorData,
		TArray<FUnrealAssistantMaterialParameterGroupExport>& OutGroups)
	{
		if (MaterialEditorData == nullptr)
		{
			return;
		}

		OutGroups.Reserve(MaterialEditorData->ParameterGroupData.Num());
		for (const FParameterGroupData& GroupData : MaterialEditorData->ParameterGroupData)
		{
			FUnrealAssistantMaterialParameterGroupExport Export;
			Export.Name = GroupData.GroupName;
			Export.SortPriority = GroupData.GroupSortPriority;
			OutGroups.Add(MoveTemp(Export));
		}

		Algo::Sort(OutGroups, [](const FUnrealAssistantMaterialParameterGroupExport& Left, const FUnrealAssistantMaterialParameterGroupExport& Right)
		{
			if (Left.SortPriority == Right.SortPriority)
			{
				return Left.Name < Right.Name;
			}
			return Left.SortPriority < Right.SortPriority;
		});
	}

	void CollectMaterialFunctionParameters(
		const TArray<const UMaterialExpression*>& Expressions,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		EMaterialParameterType ParameterType,
		TArray<FUnrealAssistantMaterialFunctionParameterExport>& OutParameters)
	{
		for (const UMaterialExpression* Expression : Expressions)
		{
			if (Expression == nullptr
				|| !Expression->HasAParameterName()
				|| Expression->GetParameterType() != ParameterType)
			{
				continue;
			}

			FUnrealAssistantMaterialFunctionParameterExport Export;
			Export.ExpressionId = ExpressionIds.FindRef(Expression);
			Export.ObjectName = Expression->GetName();
			Export.ObjectPath = Expression->GetPathName();
			Export.Class = Expression->GetClass()->GetPathName();
			Export.Caption = GetMaterialExpressionCaption(Expression);
			Export.Name = Expression->GetParameterName().ToString();
			Export.bHasMetadata = Expression->GetParameterValue(Export.Metadata);
			OutParameters.Add(MoveTemp(Export));
		}

		Algo::Sort(OutParameters, [](const FUnrealAssistantMaterialFunctionParameterExport& Left, const FUnrealAssistantMaterialFunctionParameterExport& Right)
		{
			if (Left.Name == Right.Name)
			{
				return Left.ExpressionId < Right.ExpressionId;
			}
			return Left.Name < Right.Name;
		});
	}

	void CollectMaterialFunctionInterfaceNodes(
		const TArray<const UMaterialExpression*>& Expressions,
		TArray<const UMaterialExpressionFunctionInput*>& OutInputs,
		TArray<const UMaterialExpressionFunctionOutput*>& OutOutputs)
	{
		for (const UMaterialExpression* Expression : Expressions)
		{
			if (Expression == nullptr)
			{
				continue;
			}

			if (Expression->IsA<UMaterialExpressionFunctionInput>())
			{
				OutInputs.Add(static_cast<const UMaterialExpressionFunctionInput*>(Expression));
				continue;
			}

			if (Expression->IsA<UMaterialExpressionFunctionOutput>())
			{
				OutOutputs.Add(static_cast<const UMaterialExpressionFunctionOutput*>(Expression));
			}
		}

		Algo::Sort(OutInputs, [](const UMaterialExpressionFunctionInput* Left, const UMaterialExpressionFunctionInput* Right)
		{
			if (Left->SortPriority == Right->SortPriority)
			{
				const FString LeftName = Left->InputName.ToString();
				const FString RightName = Right->InputName.ToString();
				if (LeftName == RightName)
				{
					return GetGuidString(Left->Id) < GetGuidString(Right->Id);
				}
				return LeftName < RightName;
			}
			return Left->SortPriority < Right->SortPriority;
		});

		Algo::Sort(OutOutputs, [](const UMaterialExpressionFunctionOutput* Left, const UMaterialExpressionFunctionOutput* Right)
		{
			if (Left->SortPriority == Right->SortPriority)
			{
				const FString LeftName = Left->OutputName.ToString();
				const FString RightName = Right->OutputName.ToString();
				if (LeftName == RightName)
				{
					return GetGuidString(Left->Id) < GetGuidString(Right->Id);
				}
				return LeftName < RightName;
			}
			return Left->SortPriority < Right->SortPriority;
		});
	}

	void WriteMaterialInputMaskObject(const FExpressionInput& Input, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("mask"), Input.Mask);
		Writer->WriteValue(TEXT("mask_r"), Input.MaskR);
		Writer->WriteValue(TEXT("mask_g"), Input.MaskG);
		Writer->WriteValue(TEXT("mask_b"), Input.MaskB);
		Writer->WriteValue(TEXT("mask_a"), Input.MaskA);
		Writer->WriteObjectEnd();
	}

	void WriteMaterialConnectionFields(
		const FExpressionInput& Input,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		const bool bConnected = Input.Expression != nullptr;
		const bool bHasMask = Input.Mask != 0 || Input.MaskR != 0 || Input.MaskG != 0 || Input.MaskB != 0 || Input.MaskA != 0;

		Writer->WriteValue(TEXT("connected"), bConnected);
		Writer->WriteValue(TEXT("has_mask"), bHasMask);
		if (!Input.InputName.IsNone())
		{
			Writer->WriteValue(TEXT("input_name"), Input.InputName.ToString());
		}

		if (bConnected)
		{
			Writer->WriteValue(TEXT("expression_id"), ExpressionIds.FindRef(Input.Expression));
			Writer->WriteValue(TEXT("expression_class"), Input.Expression->GetClass()->GetPathName());
			Writer->WriteValue(TEXT("output_index"), Input.OutputIndex);
			Writer->WriteValue(TEXT("output_name"), GetMaterialExpressionOutputName(Input.Expression, Input.OutputIndex));
		}

		if (bHasMask)
		{
			Writer->WriteIdentifierPrefix(TEXT("mask"));
			WriteMaterialInputMaskObject(Input, Writer);
		}
	}

	void WriteMaterialRootInput(
		const TCHAR* PropertyName,
		const FString& ValueType,
		const FExpressionInput& Input,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("property"), PropertyName);
		Writer->WriteValue(TEXT("value_type"), ValueType);
		WriteMaterialConnectionFields(Input, ExpressionIds, Writer);
		Writer->WriteObjectEnd();
	}

	void WriteMaterialRootInput(
		const TCHAR* PropertyName,
		const FString& ValueType,
		const FScalarMaterialInput& Input,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("property"), PropertyName);
		Writer->WriteValue(TEXT("value_type"), ValueType);
		WriteMaterialConnectionFields(static_cast<const FExpressionInput&>(Input), ExpressionIds, Writer);
		Writer->WriteValue(TEXT("uses_constant"), Input.UseConstant != 0);
		if (Input.UseConstant != 0)
		{
			Writer->WriteValue(TEXT("constant"), Input.Constant);
		}
		Writer->WriteObjectEnd();
	}

	void WriteMaterialRootInput(
		const TCHAR* PropertyName,
		const FString& ValueType,
		const FColorMaterialInput& Input,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("property"), PropertyName);
		Writer->WriteValue(TEXT("value_type"), ValueType);
		WriteMaterialConnectionFields(static_cast<const FExpressionInput&>(Input), ExpressionIds, Writer);
		Writer->WriteValue(TEXT("uses_constant"), Input.UseConstant != 0);
		if (Input.UseConstant != 0)
		{
			Writer->WriteIdentifierPrefix(TEXT("constant"));
			WriteLinearColorObject(Input.Constant, Writer);
		}
		Writer->WriteObjectEnd();
	}

	void WriteMaterialRootInput(
		const TCHAR* PropertyName,
		const FString& ValueType,
		const FVectorMaterialInput& Input,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("property"), PropertyName);
		Writer->WriteValue(TEXT("value_type"), ValueType);
		WriteMaterialConnectionFields(static_cast<const FExpressionInput&>(Input), ExpressionIds, Writer);
		Writer->WriteValue(TEXT("uses_constant"), Input.UseConstant != 0);
		if (Input.UseConstant != 0)
		{
			Writer->WriteIdentifierPrefix(TEXT("constant"));
			WriteVectorObject(FVector(Input.Constant), Writer);
		}
		Writer->WriteObjectEnd();
	}

	void WriteMaterialRootInput(
		const TCHAR* PropertyName,
		const FString& ValueType,
		const FVector2MaterialInput& Input,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("property"), PropertyName);
		Writer->WriteValue(TEXT("value_type"), ValueType);
		WriteMaterialConnectionFields(static_cast<const FExpressionInput&>(Input), ExpressionIds, Writer);
		Writer->WriteValue(TEXT("uses_constant"), Input.UseConstant != 0);
		if (Input.UseConstant != 0)
		{
			Writer->WriteIdentifierPrefix(TEXT("constant"));
			WriteVector2DObject(FVector2D(Input.Constant.X, Input.Constant.Y), Writer);
		}
		Writer->WriteObjectEnd();
	}

	void WriteMaterialParameterDefaultValue(
		EMaterialParameterType ParameterType,
		const FMaterialParameterMetadata& Metadata,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		switch (ParameterType)
		{
		case EMaterialParameterType::Scalar:
			Writer->WriteValue(Metadata.Value.AsScalar());
			break;

		case EMaterialParameterType::Vector:
			WriteLinearColorObject(Metadata.Value.AsLinearColor(), Writer);
			break;

		case EMaterialParameterType::DoubleVector:
			WriteVector4dObject(Metadata.Value.AsVector4d(), Writer);
			break;

		case EMaterialParameterType::Texture:
			Writer->WriteValue(GetStableAssetReference(Metadata.Value.Texture));
			break;

		case EMaterialParameterType::TextureCollection:
			Writer->WriteValue(GetStableAssetReference(Metadata.Value.TextureCollection));
			break;

		case EMaterialParameterType::RuntimeVirtualTexture:
			Writer->WriteValue(GetStableAssetReference(Metadata.Value.RuntimeVirtualTexture));
			break;

		case EMaterialParameterType::SparseVolumeTexture:
			Writer->WriteValue(GetStableAssetReference(Metadata.Value.SparseVolumeTexture));
			break;

		case EMaterialParameterType::Font:
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("asset_path"), GetStableAssetReference(Metadata.Value.Font.Value));
			Writer->WriteValue(TEXT("page"), Metadata.Value.Font.Page);
			Writer->WriteObjectEnd();
			break;

		case EMaterialParameterType::StaticSwitch:
			Writer->WriteValue(Metadata.Value.AsStaticSwitch());
			break;

		case EMaterialParameterType::StaticComponentMask:
			WriteStaticComponentMaskObject(Metadata.Value.AsStaticComponentMask(), Writer);
			break;

		case EMaterialParameterType::None:
		case EMaterialParameterType::Num:
		default:
			Writer->WriteNull();
			break;
		}
	}

	void WriteMaterialParameterArrayField(
		const TCHAR* FieldName,
		EMaterialParameterType ParameterType,
		const TArray<FUnrealAssistantMaterialParameterExport>& Parameters,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteArrayStart(FieldName);
		for (const FUnrealAssistantMaterialParameterExport& Parameter : Parameters)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("parameter_info"), Parameter.ParameterInfo);
			Writer->WriteValue(TEXT("name"), Parameter.Name);
			Writer->WriteValue(TEXT("type"), MaterialParameterTypeToString(ParameterType));
			Writer->WriteValue(TEXT("association"), Parameter.Association);
			Writer->WriteValue(TEXT("association_index"), Parameter.AssociationIndex);
			Writer->WriteValue(TEXT("group"), Parameter.Metadata.Group.ToString());
			Writer->WriteValue(TEXT("sort_priority"), Parameter.Metadata.SortPriority);
			Writer->WriteValue(TEXT("description"), Parameter.Metadata.Description);
			Writer->WriteValue(TEXT("asset_path"), Parameter.Metadata.AssetPath);
			Writer->WriteValue(TEXT("expression_guid"), GetGuidString(Parameter.Metadata.ExpressionGuid));
			Writer->WriteValue(TEXT("override"), Parameter.Metadata.bOverride);

			if (ParameterType == EMaterialParameterType::Scalar)
			{
				Writer->WriteValue(TEXT("scalar_min"), Parameter.Metadata.ScalarMin);
				Writer->WriteValue(TEXT("scalar_max"), Parameter.Metadata.ScalarMax);
				Writer->WriteValue(TEXT("uses_curve_atlas"), Parameter.Metadata.bUsedAsAtlasPosition);
				Writer->WriteValue(TEXT("scalar_curve"), Parameter.Metadata.ScalarCurve.ToSoftObjectPath().GetAssetPathString());
				Writer->WriteValue(TEXT("scalar_atlas"), Parameter.Metadata.ScalarAtlas.ToSoftObjectPath().GetAssetPathString());
			}

			if (ParameterType == EMaterialParameterType::Vector
				|| ParameterType == EMaterialParameterType::DoubleVector
				|| ParameterType == EMaterialParameterType::Texture)
			{
				Writer->WriteIdentifierPrefix(TEXT("channel_names"));
				WriteParameterChannelNamesObject(Parameter.Metadata.ChannelNames, Writer);
			}

			if (ParameterType == EMaterialParameterType::Vector)
			{
				Writer->WriteValue(TEXT("used_as_channel_mask"), Parameter.Metadata.bUsedAsChannelMask);
			}

			if (ParameterType == EMaterialParameterType::StaticSwitch)
			{
				Writer->WriteValue(TEXT("dynamic_switch"), Parameter.Metadata.bDynamicSwitchParameter);
			}

			Writer->WriteIdentifierPrefix(TEXT("default_value"));
			WriteMaterialParameterDefaultValue(ParameterType, Parameter.Metadata, Writer);
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();
	}

	void CollectMaterialValueTypeMaskNames(uint64 Mask, TArray<FString>& OutTypes)
	{
		static const EMaterialValueType KnownTypes[] = {
			MCT_Float1,
			MCT_Float2,
			MCT_Float3,
			MCT_Float4,
			MCT_Texture2D,
			MCT_TextureCube,
			MCT_Texture2DArray,
			MCT_TextureCubeArray,
			MCT_VolumeTexture,
			MCT_StaticBool,
			MCT_Unknown,
			MCT_MaterialAttributes,
			MCT_TextureExternal,
			MCT_TextureVirtual,
			MCT_SparseVolumeTexture,
			MCT_VTPageTableResult,
			MCT_ShadingModel,
			MCT_Substrate,
			MCT_LWCScalar,
			MCT_LWCVector2,
			MCT_LWCVector3,
			MCT_LWCVector4,
			MCT_Execution,
			MCT_VoidStatement,
			MCT_Bool,
			MCT_UInt1,
			MCT_UInt2,
			MCT_UInt3,
			MCT_UInt4,
			MCT_TextureCollection,
			MCT_TextureMeshPaint,
			MCT_TextureMaterialCache
		};

		for (EMaterialValueType KnownType : KnownTypes)
		{
			const uint64 KnownTypeMask = static_cast<uint64>(KnownType);
			if ((Mask & KnownTypeMask) != 0)
			{
				OutTypes.Add(GetMaterialValueTypeName(KnownType));
			}
		}
	}

	void WriteMaterialValueTypeMaskObject(const TCHAR* FieldName, uint64 Mask, const TSharedRef<TJsonWriter<>>& Writer)
	{
		TArray<FString> TypeNames;
		CollectMaterialValueTypeMaskNames(Mask, TypeNames);

		Writer->WriteObjectStart(FieldName);
		Writer->WriteValue(TEXT("raw_mask"), static_cast<int64>(Mask));
		WriteStringArrayField(TEXT("types"), TypeNames, Writer);
		Writer->WriteObjectEnd();
	}

	void WriteMaterialFunctionParameterArrayField(
		const TCHAR* FieldName,
		EMaterialParameterType ParameterType,
		const TArray<FUnrealAssistantMaterialFunctionParameterExport>& Parameters,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteArrayStart(FieldName);
		for (const FUnrealAssistantMaterialFunctionParameterExport& Parameter : Parameters)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("expression_id"), Parameter.ExpressionId);
			Writer->WriteValue(TEXT("object_name"), Parameter.ObjectName);
			Writer->WriteValue(TEXT("object_path"), Parameter.ObjectPath);
			Writer->WriteValue(TEXT("class"), Parameter.Class);
			Writer->WriteValue(TEXT("caption"), Parameter.Caption);
			Writer->WriteValue(TEXT("name"), Parameter.Name);
			Writer->WriteValue(TEXT("type"), MaterialParameterTypeToString(ParameterType));
			Writer->WriteValue(TEXT("has_metadata"), Parameter.bHasMetadata);

			if (Parameter.bHasMetadata)
			{
				Writer->WriteValue(TEXT("group"), Parameter.Metadata.Group.ToString());
				Writer->WriteValue(TEXT("sort_priority"), Parameter.Metadata.SortPriority);
				Writer->WriteValue(TEXT("description"), Parameter.Metadata.Description);
				Writer->WriteValue(TEXT("asset_path"), Parameter.Metadata.AssetPath);
				Writer->WriteValue(TEXT("expression_guid"), GetGuidString(Parameter.Metadata.ExpressionGuid));
				Writer->WriteValue(TEXT("override"), Parameter.Metadata.bOverride);

				if (ParameterType == EMaterialParameterType::Scalar)
				{
					Writer->WriteValue(TEXT("scalar_min"), Parameter.Metadata.ScalarMin);
					Writer->WriteValue(TEXT("scalar_max"), Parameter.Metadata.ScalarMax);
					Writer->WriteValue(TEXT("uses_curve_atlas"), Parameter.Metadata.bUsedAsAtlasPosition);
					Writer->WriteValue(TEXT("scalar_curve"), Parameter.Metadata.ScalarCurve.ToSoftObjectPath().GetAssetPathString());
					Writer->WriteValue(TEXT("scalar_atlas"), Parameter.Metadata.ScalarAtlas.ToSoftObjectPath().GetAssetPathString());
				}

				if (ParameterType == EMaterialParameterType::Vector
					|| ParameterType == EMaterialParameterType::DoubleVector
					|| ParameterType == EMaterialParameterType::Texture)
				{
					Writer->WriteIdentifierPrefix(TEXT("channel_names"));
					WriteParameterChannelNamesObject(Parameter.Metadata.ChannelNames, Writer);
				}

				if (ParameterType == EMaterialParameterType::Vector)
				{
					Writer->WriteValue(TEXT("used_as_channel_mask"), Parameter.Metadata.bUsedAsChannelMask);
				}

				if (ParameterType == EMaterialParameterType::StaticSwitch)
				{
					Writer->WriteValue(TEXT("dynamic_switch"), Parameter.Metadata.bDynamicSwitchParameter);
				}

				Writer->WriteIdentifierPrefix(TEXT("default_value"));
				WriteMaterialParameterDefaultValue(ParameterType, Parameter.Metadata, Writer);
			}

			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();
	}

	void WriteMaterialFunctionCallDetails(
		const UMaterialExpressionMaterialFunctionCall* FunctionCall,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (FunctionCall == nullptr)
		{
			return;
		}

		Writer->WriteObjectStart(TEXT("function_call"));
		Writer->WriteValue(TEXT("function_asset"), GetStableAssetReference(FunctionCall->MaterialFunction));
		Writer->WriteValue(TEXT("function_parameter_info"), FunctionCall->FunctionParameterInfo.ToString());

		Writer->WriteArrayStart(TEXT("inputs"));
		for (const FFunctionExpressionInput& FunctionInput : FunctionCall->FunctionInputs)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("id"), GetGuidString(FunctionInput.ExpressionInputId));
			Writer->WriteValue(TEXT("name"), FunctionInput.ExpressionInput != nullptr ? FunctionInput.ExpressionInput->InputName.ToString() : FunctionInput.Input.InputName.ToString());
			Writer->WriteValue(TEXT("description"), FunctionInput.ExpressionInput != nullptr ? FunctionInput.ExpressionInput->Description : FString());
			Writer->WriteValue(TEXT("type"), FunctionInput.ExpressionInput != nullptr ? GetFunctionInputTypeName(FunctionInput.ExpressionInput->InputType) : FString());
			Writer->WriteValue(TEXT("sort_priority"), FunctionInput.ExpressionInput != nullptr ? FunctionInput.ExpressionInput->SortPriority : 0);
			Writer->WriteValue(TEXT("connected"), FunctionInput.Input.Expression != nullptr);
			if (FunctionInput.Input.Expression != nullptr)
			{
				Writer->WriteValue(TEXT("expression_id"), ExpressionIds.FindRef(FunctionInput.Input.Expression));
				Writer->WriteValue(TEXT("output_index"), FunctionInput.Input.OutputIndex);
				Writer->WriteValue(TEXT("output_name"), GetMaterialExpressionOutputName(FunctionInput.Input.Expression, FunctionInput.Input.OutputIndex));
			}
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("outputs"));
		for (const FFunctionExpressionOutput& FunctionOutput : FunctionCall->FunctionOutputs)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("id"), GetGuidString(FunctionOutput.ExpressionOutputId));
			Writer->WriteValue(TEXT("name"), FunctionOutput.ExpressionOutput != nullptr ? FunctionOutput.ExpressionOutput->OutputName.ToString() : FunctionOutput.Output.OutputName.ToString());
			Writer->WriteValue(TEXT("description"), FunctionOutput.ExpressionOutput != nullptr ? FunctionOutput.ExpressionOutput->Description : FString());
			Writer->WriteValue(TEXT("sort_priority"), FunctionOutput.ExpressionOutput != nullptr ? FunctionOutput.ExpressionOutput->SortPriority : 0);
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();

		Writer->WriteObjectEnd();
	}

	void WriteMaterialExpressionNode(
		const UMaterialExpression* Expression,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Expression == nullptr)
		{
			return;
		}

		TSet<FString> UniqueReferencedTextures;
		for (UObject* ReferencedObject : Expression->GetReferencedTextures())
		{
			if (ReferencedObject != nullptr)
			{
				UniqueReferencedTextures.Add(GetStableAssetReference(ReferencedObject));
			}
		}

		TArray<FString> ReferencedTextures;
		ReferencedTextures.Reserve(UniqueReferencedTextures.Num());
		for (const FString& Reference : UniqueReferencedTextures)
		{
			ReferencedTextures.Add(Reference);
		}
		Algo::Sort(ReferencedTextures);

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("id"), ExpressionIds.FindRef(Expression));
		Writer->WriteValue(TEXT("object_name"), Expression->GetName());
		Writer->WriteValue(TEXT("object_path"), Expression->GetPathName());
		Writer->WriteValue(TEXT("class"), Expression->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("caption"), GetMaterialExpressionCaption(Expression));
		Writer->WriteValue(TEXT("description"), Expression->GetDescription());
		Writer->WriteValue(TEXT("comment"), Expression->Desc);
		Writer->WriteValue(TEXT("guid"), GetGuidString(Expression->MaterialExpressionGuid));
		Writer->WriteValue(TEXT("editor_x"), Expression->MaterialExpressionEditorX);
		Writer->WriteValue(TEXT("editor_y"), Expression->MaterialExpressionEditorY);
		Writer->WriteValue(TEXT("realtime_preview"), Expression->bRealtimePreview);
		Writer->WriteValue(TEXT("is_parameter_expression"), Expression->bIsParameterExpression);
		Writer->WriteValue(TEXT("subgraph_expression_id"), ExpressionIds.FindRef(Expression->SubgraphExpression));
		Writer->WriteValue(TEXT("owning_material"), GetStableAssetReference(Expression->Material));
		Writer->WriteValue(TEXT("owning_function"), GetStableAssetReference(Expression->Function));
		WriteStringArrayField(TEXT("referenced_textures"), ReferencedTextures, Writer);
		Writer->WriteIdentifierPrefix(TEXT("properties"));
		WriteReflectedEditableUObjectPropertiesObject(Expression, Writer, 3);

		if (Expression->HasAParameterName())
		{
			FMaterialParameterMetadata ParameterMetadata;
			const bool bHasParameterMetadata = Expression->GetParameterValue(ParameterMetadata);

			Writer->WriteObjectStart(TEXT("parameter"));
			Writer->WriteValue(TEXT("name"), Expression->GetParameterName().ToString());
			Writer->WriteValue(TEXT("type"), MaterialParameterTypeToString(Expression->GetParameterType()));
			Writer->WriteValue(TEXT("has_metadata"), bHasParameterMetadata);
			if (bHasParameterMetadata)
			{
				Writer->WriteValue(TEXT("group"), ParameterMetadata.Group.ToString());
				Writer->WriteValue(TEXT("sort_priority"), ParameterMetadata.SortPriority);
				Writer->WriteValue(TEXT("description"), ParameterMetadata.Description);
				Writer->WriteValue(TEXT("asset_path"), ParameterMetadata.AssetPath);
				Writer->WriteValue(TEXT("expression_guid"), GetGuidString(ParameterMetadata.ExpressionGuid));
				Writer->WriteIdentifierPrefix(TEXT("default_value"));
				WriteMaterialParameterDefaultValue(Expression->GetParameterType(), ParameterMetadata, Writer);
			}
			Writer->WriteObjectEnd();
		}

		if (const UMaterialExpressionMaterialFunctionCall* FunctionCall = Cast<UMaterialExpressionMaterialFunctionCall>(Expression))
		{
			WriteMaterialFunctionCallDetails(FunctionCall, ExpressionIds, Writer);
		}

		Writer->WriteArrayStart(TEXT("inputs"));
		const int32 InputCount = Expression->CountInputs();
		for (int32 InputIndex = 0; InputIndex < InputCount; ++InputIndex)
		{
			const FExpressionInput* Input = Expression->GetInput(InputIndex);
			if (Input == nullptr)
			{
				continue;
			}

			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("index"), InputIndex);
			Writer->WriteValue(TEXT("name"), Expression->GetInputName(InputIndex).ToString());
			Writer->WriteValue(TEXT("value_type"), GetMaterialValueTypeName(const_cast<UMaterialExpression*>(Expression)->GetInputValueType(InputIndex)));
			Writer->WriteValue(TEXT("connected"), Input->Expression != nullptr);
			if (Input->Expression != nullptr)
			{
				Writer->WriteValue(TEXT("expression_id"), ExpressionIds.FindRef(Input->Expression));
				Writer->WriteValue(TEXT("output_index"), Input->OutputIndex);
				Writer->WriteValue(TEXT("output_name"), GetMaterialExpressionOutputName(Input->Expression, Input->OutputIndex));
			}

			const FString DefaultValue = const_cast<UMaterialExpression*>(Expression)->GetInputPinDefaultValue(InputIndex);
			if (!DefaultValue.IsEmpty())
			{
				Writer->WriteValue(TEXT("default_value"), DefaultValue);
			}

			const bool bHasMask = Input->Mask != 0 || Input->MaskR != 0 || Input->MaskG != 0 || Input->MaskB != 0 || Input->MaskA != 0;
			Writer->WriteValue(TEXT("has_mask"), bHasMask);
			if (bHasMask)
			{
				Writer->WriteIdentifierPrefix(TEXT("mask"));
				WriteMaterialInputMaskObject(*Input, Writer);
			}
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();

		Writer->WriteArrayStart(TEXT("outputs"));
		const TArray<FExpressionOutput>& Outputs = const_cast<UMaterialExpression*>(Expression)->GetOutputs();
		for (int32 OutputIndex = 0; OutputIndex < Outputs.Num(); ++OutputIndex)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("index"), OutputIndex);
			Writer->WriteValue(TEXT("name"), GetMaterialExpressionOutputName(Expression, OutputIndex));
			Writer->WriteValue(TEXT("value_type"), GetMaterialValueTypeName(const_cast<UMaterialExpression*>(Expression)->GetOutputValueType(OutputIndex)));
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();

		Writer->WriteObjectEnd();
	}

	void WriteMaterialUsageObject(const UMaterial* Material, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart(TEXT("usage"));
		Writer->WriteValue(TEXT("used_as_special_engine_material"), Material->bUsedAsSpecialEngineMaterial);
		Writer->WriteValue(TEXT("used_with_static_mesh"), Material->bUsedWithStaticMesh);
		Writer->WriteValue(TEXT("used_with_skeletal_mesh"), Material->bUsedWithSkeletalMesh);
		Writer->WriteValue(TEXT("used_with_editor_compositing"), Material->bUsedWithEditorCompositing);
		Writer->WriteValue(TEXT("used_with_particle_sprites"), Material->bUsedWithParticleSprites);
		Writer->WriteValue(TEXT("used_with_beam_trails"), Material->bUsedWithBeamTrails);
		Writer->WriteValue(TEXT("used_with_mesh_particles"), Material->bUsedWithMeshParticles);
		Writer->WriteValue(TEXT("used_with_niagara_sprites"), Material->bUsedWithNiagaraSprites);
		Writer->WriteValue(TEXT("used_with_niagara_ribbons"), Material->bUsedWithNiagaraRibbons);
		Writer->WriteValue(TEXT("used_with_niagara_mesh_particles"), Material->bUsedWithNiagaraMeshParticles);
		Writer->WriteValue(TEXT("used_with_geometry_cache"), Material->bUsedWithGeometryCache);
		Writer->WriteValue(TEXT("used_with_material_cache"), Material->bUsedWithMaterialCache);
		Writer->WriteValue(TEXT("used_with_static_lighting"), Material->bUsedWithStaticLighting);
		Writer->WriteValue(TEXT("used_with_morph_targets"), Material->bUsedWithMorphTargets);
		Writer->WriteValue(TEXT("used_with_spline_meshes"), Material->bUsedWithSplineMeshes);
		Writer->WriteValue(TEXT("used_with_instanced_static_meshes"), Material->bUsedWithInstancedStaticMeshes);
		Writer->WriteValue(TEXT("used_with_geometry_collections"), Material->bUsedWithGeometryCollections);
		Writer->WriteValue(TEXT("used_with_clothing"), Material->bUsedWithClothing);
		Writer->WriteValue(TEXT("used_with_water"), Material->bUsedWithWater);
		Writer->WriteValue(TEXT("used_with_hair_strands"), Material->bUsedWithHairStrands);
		Writer->WriteValue(TEXT("used_with_lidar_point_cloud"), Material->bUsedWithLidarPointCloud);
		Writer->WriteValue(TEXT("used_with_virtual_heightfield_mesh"), Material->bUsedWithVirtualHeightfieldMesh);
		Writer->WriteValue(TEXT("used_with_nanite"), Material->bUsedWithNanite);
		Writer->WriteValue(TEXT("used_with_volumetric_cloud"), Material->bUsedWithVolumetricCloud);
		Writer->WriteValue(TEXT("used_with_heterogeneous_volumes"), Material->bUsedWithHeterogeneousVolumes);
		Writer->WriteValue(TEXT("used_with_neural_networks"), Material->bUsedWithNeuralNetworks);
		Writer->WriteObjectEnd();
	}

	void WriteMaterialFunctionInterfaceInput(
		const UMaterialExpressionFunctionInput* Input,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Input == nullptr)
		{
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("id"), GetGuidString(Input->Id));
		Writer->WriteValue(TEXT("expression_id"), ExpressionIds.FindRef(Input));
		Writer->WriteValue(TEXT("object_name"), Input->GetName());
		Writer->WriteValue(TEXT("object_path"), Input->GetPathName());
		Writer->WriteValue(TEXT("class"), Input->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("caption"), GetMaterialExpressionCaption(Input));
		Writer->WriteValue(TEXT("name"), Input->InputName.ToString());
		Writer->WriteValue(TEXT("description"), Input->Description);
		Writer->WriteValue(TEXT("type"), GetFunctionInputTypeName(Input->InputType));
		Writer->WriteValue(TEXT("sort_priority"), Input->SortPriority);
		Writer->WriteValue(TEXT("use_preview_value_as_default"), Input->bUsePreviewValueAsDefault);
		Writer->WriteValue(TEXT("output_value_type"), GetMaterialValueTypeName(const_cast<UMaterialExpressionFunctionInput*>(Input)->GetOutputValueType(0)));
		Writer->WriteIdentifierPrefix(TEXT("preview_value"));
		WriteVector4dObject(FVector4d(Input->PreviewValue.X, Input->PreviewValue.Y, Input->PreviewValue.Z, Input->PreviewValue.W), Writer);
		Writer->WriteObjectStart(TEXT("preview"));
		WriteMaterialConnectionFields(Input->Preview, ExpressionIds, Writer);
		Writer->WriteObjectEnd();
		Writer->WriteIdentifierPrefix(TEXT("properties"));
		WriteReflectedEditableUObjectPropertiesObject(Input, Writer, 3);
		Writer->WriteObjectEnd();
	}

	void WriteMaterialFunctionInterfaceOutput(
		const UMaterialExpressionFunctionOutput* Output,
		const TMap<const UMaterialExpression*, FString>& ExpressionIds,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Output == nullptr)
		{
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("id"), GetGuidString(Output->Id));
		Writer->WriteValue(TEXT("expression_id"), ExpressionIds.FindRef(Output));
		Writer->WriteValue(TEXT("object_name"), Output->GetName());
		Writer->WriteValue(TEXT("object_path"), Output->GetPathName());
		Writer->WriteValue(TEXT("class"), Output->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("caption"), GetMaterialExpressionCaption(Output));
		Writer->WriteValue(TEXT("name"), Output->OutputName.ToString());
		Writer->WriteValue(TEXT("description"), Output->Description);
		Writer->WriteValue(TEXT("sort_priority"), Output->SortPriority);
		Writer->WriteValue(TEXT("last_previewed"), Output->bLastPreviewed);
		Writer->WriteValue(TEXT("input_value_type"), GetMaterialValueTypeName(const_cast<UMaterialExpressionFunctionOutput*>(Output)->GetInputValueType(0)));
		Writer->WriteObjectStart(TEXT("source"));
		WriteMaterialConnectionFields(Output->A, ExpressionIds, Writer);
		Writer->WriteObjectEnd();
		Writer->WriteIdentifierPrefix(TEXT("properties"));
		WriteReflectedEditableUObjectPropertiesObject(Output, Writer, 3);
		Writer->WriteObjectEnd();
	}

	void WriteCollectionScalarParameterArrayField(
		const TCHAR* FieldName,
		const TArray<FUnrealAssistantCollectionScalarParameterExport>& Parameters,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteArrayStart(FieldName);
		for (const FUnrealAssistantCollectionScalarParameterExport& Parameter : Parameters)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("array_index"), Parameter.ArrayIndex);
			Writer->WriteValue(TEXT("vector_index"), Parameter.VectorIndex);
			Writer->WriteValue(TEXT("component_index"), Parameter.ComponentIndex);
			Writer->WriteValue(TEXT("name"), Parameter.Name);
			Writer->WriteValue(TEXT("id"), Parameter.Id);
			Writer->WriteValue(TEXT("default_value"), Parameter.DefaultValue);
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();
	}

	void WriteCollectionVectorParameterArrayField(
		const TCHAR* FieldName,
		const TArray<FUnrealAssistantCollectionVectorParameterExport>& Parameters,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteArrayStart(FieldName);
		for (const FUnrealAssistantCollectionVectorParameterExport& Parameter : Parameters)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("array_index"), Parameter.ArrayIndex);
			Writer->WriteValue(TEXT("vector_index"), Parameter.VectorIndex);
			Writer->WriteValue(TEXT("component_index"), Parameter.ComponentIndex);
			Writer->WriteValue(TEXT("name"), Parameter.Name);
			Writer->WriteValue(TEXT("id"), Parameter.Id);
			Writer->WriteIdentifierPrefix(TEXT("default_value"));
			WriteLinearColorObject(Parameter.DefaultValue, Writer);
			Writer->WriteObjectEnd();
		}
		Writer->WriteArrayEnd();
	}

	struct FUnrealAssistantReflectedWriteContext
	{
		const UObject* RootAsset = nullptr;
		TSet<const UObject*> ActiveObjects;
		int32 MaxDepth = 4;
	};

	void WriteReflectedPropertyValue(
		const FProperty* Property,
		const void* ValuePtr,
		int32 Depth,
		FUnrealAssistantReflectedWriteContext& Context,
		const TSharedRef<TJsonWriter<>>& Writer);

	void WriteEditablePropertiesArray(
		const UStruct* Struct,
		const void* ContainerPtr,
		bool bRequireEditable,
		int32 Depth,
		FUnrealAssistantReflectedWriteContext& Context,
		const TSharedRef<TJsonWriter<>>& Writer);

	FString ExportPropertyValueToString(const FProperty* Property, const void* ValuePtr)
	{
		FString ValueText;
		if (Property != nullptr)
		{
			Property->ExportTextItem_Direct(ValueText, ValuePtr, nullptr, nullptr, PPF_None);
		}
		return ValueText;
	}

	bool ShouldExportReflectedProperty(const FProperty* Property, bool bRequireEditable)
	{
		if (Property == nullptr)
		{
			return false;
		}

		if (Property->HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient | CPF_SkipSerialization))
		{
			return false;
		}

		if (CastField<FDelegateProperty>(Property) != nullptr || CastField<FMulticastDelegateProperty>(Property) != nullptr)
		{
			return false;
		}

		if (bRequireEditable && !Property->HasAnyPropertyFlags(CPF_Edit))
		{
			return false;
		}

		return true;
	}

	FString DescribeReflectablePropertyType(const FProperty* Property)
	{
		if (Property == nullptr)
		{
			return TEXT("unknown");
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			return FString::Printf(TEXT("array<%s>"), *DescribeReflectablePropertyType(ArrayProperty->Inner));
		}

		if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
		{
			return FString::Printf(TEXT("set<%s>"), *DescribeReflectablePropertyType(SetProperty->ElementProp));
		}

		if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			return FString::Printf(
				TEXT("map<%s,%s>"),
				*DescribeReflectablePropertyType(MapProperty->KeyProp),
				*DescribeReflectablePropertyType(MapProperty->ValueProp));
		}

		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			return FString::Printf(TEXT("struct:%s"), *GetPathNameSafe(StructProperty->Struct));
		}

		if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			return FString::Printf(TEXT("soft_object:%s"), *GetPathNameSafe(SoftObjectProperty->PropertyClass));
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			return FString::Printf(TEXT("object:%s"), *GetPathNameSafe(ObjectProperty->PropertyClass));
		}

		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			return FString::Printf(TEXT("enum:%s"), *GetPathNameSafe(EnumProperty->GetEnum()));
		}

		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property); ByteProperty != nullptr && ByteProperty->Enum != nullptr)
		{
			return FString::Printf(TEXT("enum:%s"), *GetPathNameSafe(ByteProperty->Enum));
		}

		return Property->GetCPPType();
	}

	int32 CountEditableProperties(const UStruct* Struct, bool bRequireEditable)
	{
		int32 Count = 0;
		for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			if (ShouldExportReflectedProperty(*It, bRequireEditable))
			{
				++Count;
			}
		}
		return Count;
	}

	void WriteGameplayTagQueryObject(const FGameplayTagQuery& Query, const TSharedRef<TJsonWriter<>>& Writer)
	{
		TArray<FGameplayTag> Tags;
		Query.GetGameplayTagArray(Tags);

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("is_empty"), Query.IsEmpty());
		Writer->WriteValue(TEXT("description"), Query.GetDescription());
		Writer->WriteArrayStart(TEXT("tags"));
		for (const FGameplayTag& Tag : Tags)
		{
			Writer->WriteValue(Tag.ToString());
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteInputKeyObject(const FKey& Key, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), Key.GetFName().ToString());
		Writer->WriteValue(TEXT("display_name"), Key.GetDisplayName().ToString());
		Writer->WriteValue(TEXT("is_valid"), Key.IsValid());
		Writer->WriteValue(TEXT("is_modifier_key"), Key.IsModifierKey());
		Writer->WriteValue(TEXT("is_gamepad_key"), Key.IsGamepadKey());
		Writer->WriteValue(TEXT("is_mouse_button"), Key.IsMouseButton());
		Writer->WriteValue(TEXT("is_axis1d"), Key.IsAxis1D());
		Writer->WriteValue(TEXT("is_axis2d"), Key.IsAxis2D());
		Writer->WriteValue(TEXT("is_axis3d"), Key.IsAxis3D());
		Writer->WriteObjectEnd();
	}

	void WritePrimaryAssetIdObject(const FPrimaryAssetId& PrimaryAssetId, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("is_valid"), PrimaryAssetId.IsValid());
		Writer->WriteValue(TEXT("type"), PrimaryAssetId.PrimaryAssetType.ToString());
		Writer->WriteValue(TEXT("name"), PrimaryAssetId.PrimaryAssetName.ToString());
		Writer->WriteValue(TEXT("id"), PrimaryAssetId.ToString());
		Writer->WriteObjectEnd();
	}

	void WriteObjectReferenceSummary(const UObject* Object, const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Object == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("reference"), GetStableAssetReference(Object));
		Writer->WriteValue(TEXT("object_class"), Object->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_name"), Object->GetName());
		Writer->WriteValue(TEXT("object_path"), Object->GetPathName());
		Writer->WriteValue(TEXT("is_asset"), Object->IsAsset());
		Writer->WriteObjectEnd();
	}

	bool ShouldInlineObjectValue(const UObject* ObjectValue, int32 Depth, const FUnrealAssistantReflectedWriteContext& Context)
	{
		return ObjectValue != nullptr
			&& Context.RootAsset != nullptr
			&& !ObjectValue->IsAsset()
			&& ObjectValue->GetOutermost() == Context.RootAsset->GetOutermost()
			&& ObjectValue->IsIn(Context.RootAsset)
			&& Depth < Context.MaxDepth
			&& !Context.ActiveObjects.Contains(ObjectValue);
	}

	void WriteInlineObjectValue(
		const UObject* ObjectValue,
		int32 Depth,
		FUnrealAssistantReflectedWriteContext& Context,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (ObjectValue == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		Context.ActiveObjects.Add(ObjectValue);

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("object_class"), ObjectValue->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_name"), ObjectValue->GetName());
		Writer->WriteValue(TEXT("object_path"), ObjectValue->GetPathName());
		Writer->WriteValue(TEXT("is_asset"), ObjectValue->IsAsset());
		Writer->WriteValue(TEXT("property_count"), CountEditableProperties(ObjectValue->GetClass(), true));
		Writer->WriteArrayStart(TEXT("properties"));
		WriteEditablePropertiesArray(ObjectValue->GetClass(), ObjectValue, true, Depth + 1, Context, Writer);
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();

		Context.ActiveObjects.Remove(ObjectValue);
	}

	void WriteNamedReflectedPropertyValue(
		const UStruct* Struct,
		const void* ContainerPtr,
		const TCHAR* PropertyName,
		int32 Depth,
		FUnrealAssistantReflectedWriteContext& Context,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		const FProperty* Property = FindFProperty<FProperty>(Struct, PropertyName);
		if (Property == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(ContainerPtr);
		WriteReflectedPropertyValue(Property, ValuePtr, Depth, Context, Writer);
	}

	void WriteTriggerEventArray(int32 TriggerEventMask, const TSharedRef<TJsonWriter<>>& Writer)
	{
		static const ETriggerEvent OrderedEvents[] = {
			ETriggerEvent::Triggered,
			ETriggerEvent::Started,
			ETriggerEvent::Ongoing,
			ETriggerEvent::Canceled,
			ETriggerEvent::Completed
		};

		const UEnum* TriggerEventEnum = StaticEnum<ETriggerEvent>();
		Writer->WriteArrayStart();
		for (const ETriggerEvent EventValue : OrderedEvents)
		{
			const int32 EventMask = static_cast<int32>(EventValue);
			if ((TriggerEventMask & EventMask) != 0)
			{
				Writer->WriteValue(TriggerEventEnum != nullptr ? TriggerEventEnum->GetNameStringByValue(EventMask) : LexToString(EventMask));
			}
		}
		Writer->WriteArrayEnd();
	}

	void WriteSupportedTriggerEventsObject(ETriggerEventsSupported SupportedEvents, const TSharedRef<TJsonWriter<>>& Writer)
	{
		const UEnum* SupportedEnum = StaticEnum<ETriggerEventsSupported>();
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("mode"), SupportedEnum != nullptr ? SupportedEnum->GetNameStringByValue(static_cast<int64>(SupportedEvents)) : LexToString(static_cast<int32>(SupportedEvents)));
		Writer->WriteArrayStart(TEXT("events"));
		for (const ETriggerEvent EventValue : {
				ETriggerEvent::Triggered,
				ETriggerEvent::Started,
				ETriggerEvent::Ongoing,
				ETriggerEvent::Canceled,
				ETriggerEvent::Completed })
		{
			if (UInputTrigger::IsSupportedTriggerEvent(SupportedEvents, EventValue))
			{
				Writer->WriteValue(StaticEnum<ETriggerEvent>()->GetNameStringByValue(static_cast<int64>(EventValue)));
			}
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteEditablePropertiesArray(
		const UStruct* Struct,
		const void* ContainerPtr,
		bool bRequireEditable,
		int32 Depth,
		FUnrealAssistantReflectedWriteContext& Context,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			const FProperty* Property = *It;
			if (!ShouldExportReflectedProperty(Property, bRequireEditable))
			{
				continue;
			}

			const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(ContainerPtr);
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("name"), Property->GetName());
			Writer->WriteValue(TEXT("display_name"), FName::NameToDisplayString(Property->GetName(), CastField<FBoolProperty>(Property) != nullptr));
			Writer->WriteValue(TEXT("type"), DescribeReflectablePropertyType(Property));
			Writer->WriteIdentifierPrefix(TEXT("value"));
			WriteReflectedPropertyValue(Property, ValuePtr, Depth + 1, Context, Writer);
			Writer->WriteObjectEnd();
		}
	}

	void WriteReflectedPropertyValue(
		const FProperty* Property,
		const void* ValuePtr,
		int32 Depth,
		FUnrealAssistantReflectedWriteContext& Context,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Property == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			const UObject* ObjectValue = ObjectProperty->GetObjectPropertyValue(ValuePtr);
			if (ObjectValue == nullptr)
			{
				Writer->WriteNull();
				return;
			}

			if (ShouldInlineObjectValue(ObjectValue, Depth, Context))
			{
				WriteInlineObjectValue(ObjectValue, Depth, Context, Writer);
				return;
			}

			WriteObjectReferenceSummary(ObjectValue, Writer);
			return;
		}

		FString PrimitiveType;
		FUnrealAssistantExportValue PrimitiveValue;
		if (TryBuildExportValue(Property, ValuePtr, PrimitiveType, PrimitiveValue))
		{
			WriteExportValue(PrimitiveValue, Writer);
			return;
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (Depth >= Context.MaxDepth)
			{
				Writer->WriteValue(ExportPropertyValueToString(Property, ValuePtr));
				return;
			}

			FScriptArrayHelper ArrayHelper(ArrayProperty, ValuePtr);
			Writer->WriteArrayStart();
			for (int32 Index = 0; Index < ArrayHelper.Num(); ++Index)
			{
				WriteReflectedPropertyValue(ArrayProperty->Inner, ArrayHelper.GetRawPtr(Index), Depth + 1, Context, Writer);
			}
			Writer->WriteArrayEnd();
			return;
		}

		if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
		{
			if (Depth >= Context.MaxDepth)
			{
				Writer->WriteValue(ExportPropertyValueToString(Property, ValuePtr));
				return;
			}

			FScriptSetHelper SetHelper(SetProperty, ValuePtr);
			Writer->WriteArrayStart();
			for (int32 Index = 0; Index < SetHelper.GetMaxIndex(); ++Index)
			{
				if (SetHelper.IsValidIndex(Index))
				{
					WriteReflectedPropertyValue(SetProperty->ElementProp, SetHelper.GetElementPtr(Index), Depth + 1, Context, Writer);
				}
			}
			Writer->WriteArrayEnd();
			return;
		}

		if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			if (Depth >= Context.MaxDepth)
			{
				Writer->WriteValue(ExportPropertyValueToString(Property, ValuePtr));
				return;
			}

			FScriptMapHelper MapHelper(MapProperty, ValuePtr);
			Writer->WriteArrayStart();
			for (int32 Index = 0; Index < MapHelper.GetMaxIndex(); ++Index)
			{
				if (!MapHelper.IsValidIndex(Index))
				{
					continue;
				}

				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("key"));
				WriteReflectedPropertyValue(MapProperty->KeyProp, MapHelper.GetKeyPtr(Index), Depth + 1, Context, Writer);
				Writer->WriteIdentifierPrefix(TEXT("value"));
				WriteReflectedPropertyValue(MapProperty->ValueProp, MapHelper.GetValuePtr(Index), Depth + 1, Context, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			return;
		}

		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			if (StructProperty->Struct == TBaseStructure<FKey>::Get())
			{
				WriteInputKeyObject(*static_cast<const FKey*>(ValuePtr), Writer);
				return;
			}

			if (StructProperty->Struct == TBaseStructure<FGameplayTag>::Get())
			{
				Writer->WriteValue(static_cast<const FGameplayTag*>(ValuePtr)->ToString());
				return;
			}

			if (StructProperty->Struct == TBaseStructure<FGameplayTagContainer>::Get())
			{
				const FGameplayTagContainer& TagContainer = *static_cast<const FGameplayTagContainer*>(ValuePtr);
				TArray<FGameplayTag> Tags;
				TagContainer.GetGameplayTagArray(Tags);
				Writer->WriteArrayStart();
				for (const FGameplayTag& Tag : Tags)
				{
					Writer->WriteValue(Tag.ToString());
				}
				Writer->WriteArrayEnd();
				return;
			}

			if (StructProperty->Struct == TBaseStructure<FGameplayTagQuery>::Get())
			{
				WriteGameplayTagQueryObject(*static_cast<const FGameplayTagQuery*>(ValuePtr), Writer);
				return;
			}

			if (StructProperty->Struct == TBaseStructure<FPrimaryAssetId>::Get())
			{
				WritePrimaryAssetIdObject(*static_cast<const FPrimaryAssetId*>(ValuePtr), Writer);
				return;
			}

			if (Depth >= Context.MaxDepth)
			{
				Writer->WriteValue(ExportPropertyValueToString(Property, ValuePtr));
				return;
			}

			const int32 PropertyCount = CountEditableProperties(StructProperty->Struct, false);
			if (PropertyCount == 0)
			{
				Writer->WriteValue(ExportPropertyValueToString(Property, ValuePtr));
				return;
			}

			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("struct_type"), StructProperty->Struct->GetPathName());
			Writer->WriteArrayStart(TEXT("properties"));
			WriteEditablePropertiesArray(StructProperty->Struct, ValuePtr, false, Depth + 1, Context, Writer);
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();
			return;
		}

		Writer->WriteValue(ExportPropertyValueToString(Property, ValuePtr));
	}

	void WritePlayerMappableKeySettingsObject(
		const UPlayerMappableKeySettings* Settings,
		const UObject* RootAsset,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Settings == nullptr)
		{
			Writer->WriteNull();
			return;
		}

		FUnrealAssistantReflectedWriteContext Context;
		Context.RootAsset = RootAsset;

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("object_class"), Settings->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_name"), Settings->GetName());
		Writer->WriteValue(TEXT("mapping_name"), Settings->GetMappingName().ToString());
		Writer->WriteValue(TEXT("display_name"), Settings->DisplayName.ToString());
		Writer->WriteValue(TEXT("display_category"), Settings->DisplayCategory.ToString());
		Writer->WriteValue(TEXT("property_count"), CountEditableProperties(Settings->GetClass(), true));
		Writer->WriteIdentifierPrefix(TEXT("metadata"));
		WriteObjectReferenceSummary(Settings->Metadata, Writer);
		Writer->WriteArrayStart(TEXT("supported_key_profile_ids"));
		for (const FString& SupportedProfileId : Settings->SupportedKeyProfileIds)
		{
			Writer->WriteValue(SupportedProfileId);
		}
		Writer->WriteArrayEnd();
		Writer->WriteArrayStart(TEXT("properties"));
		WriteEditablePropertiesArray(Settings->GetClass(), Settings, true, 0, Context, Writer);
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	const UPlayerMappableKeySettings* GetLocalInputMappingPlayerMappableKeySettings(const FEnhancedActionKeyMapping& Mapping)
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(FEnhancedActionKeyMapping::StaticStruct(), TEXT("PlayerMappableKeySettings"));
		if (Property == nullptr)
		{
			return nullptr;
		}

		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(&Mapping);
		return Cast<UPlayerMappableKeySettings>(Property->GetObjectPropertyValue(ValuePtr));
	}

	FString GetInputMappingPlayerMappableSettingsSource(const FEnhancedActionKeyMapping& Mapping)
	{
		const UPlayerMappableKeySettings* EffectiveSettings = Mapping.GetPlayerMappableKeySettings();
		const UPlayerMappableKeySettings* LocalSettings = GetLocalInputMappingPlayerMappableKeySettings(Mapping);
		if (EffectiveSettings == nullptr)
		{
			return TEXT("none");
		}

		return EffectiveSettings == LocalSettings ? TEXT("local_override") : TEXT("input_action");
	}

	void WriteInputTriggerObject(
		const UInputTrigger* Trigger,
		int32 TriggerIndex,
		const UObject* RootAsset,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Trigger == nullptr)
		{
			return;
		}

		FUnrealAssistantReflectedWriteContext Context;
		Context.RootAsset = RootAsset;

		const UEnum* TriggerTypeEnum = StaticEnum<ETriggerType>();

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), TriggerIndex);
		Writer->WriteValue(TEXT("object_class"), Trigger->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_name"), Trigger->GetName());
		Writer->WriteValue(TEXT("display_name"), FName::NameToDisplayString(Trigger->GetClass()->GetName(), false));
		Writer->WriteValue(TEXT("trigger_type"), TriggerTypeEnum != nullptr ? TriggerTypeEnum->GetNameStringByValue(static_cast<int64>(Trigger->GetTriggerType())) : LexToString(static_cast<int32>(Trigger->GetTriggerType())));
		Writer->WriteValue(TEXT("property_count"), CountEditableProperties(Trigger->GetClass(), true));
		Writer->WriteIdentifierPrefix(TEXT("supported_trigger_events"));
		WriteSupportedTriggerEventsObject(Trigger->GetSupportedTriggerEvents(), Writer);
		Writer->WriteArrayStart(TEXT("properties"));
		WriteEditablePropertiesArray(Trigger->GetClass(), Trigger, true, 0, Context, Writer);
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteInputModifierObject(
		const UInputModifier* Modifier,
		int32 ModifierIndex,
		const UObject* RootAsset,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		if (Modifier == nullptr)
		{
			return;
		}

		FUnrealAssistantReflectedWriteContext Context;
		Context.RootAsset = RootAsset;

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), ModifierIndex);
		Writer->WriteValue(TEXT("object_class"), Modifier->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_name"), Modifier->GetName());
		Writer->WriteValue(TEXT("display_name"), FName::NameToDisplayString(Modifier->GetClass()->GetName(), false));
		Writer->WriteValue(TEXT("property_count"), CountEditableProperties(Modifier->GetClass(), true));
		Writer->WriteArrayStart(TEXT("properties"));
		WriteEditablePropertiesArray(Modifier->GetClass(), Modifier, true, 0, Context, Writer);
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteInputMappingObject(
		const FEnhancedActionKeyMapping& Mapping,
		int32 MappingIndex,
		const UObject* RootAsset,
		const TSharedRef<TJsonWriter<>>& Writer)
	{
		FUnrealAssistantReflectedWriteContext Context;
		Context.RootAsset = RootAsset;
		const UPlayerMappableKeySettings* LocalPlayerMappableSettings = GetLocalInputMappingPlayerMappableKeySettings(Mapping);
		const UPlayerMappableKeySettings* EffectivePlayerMappableSettings = Mapping.GetPlayerMappableKeySettings();

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("index"), MappingIndex);
		Writer->WriteIdentifierPrefix(TEXT("action"));
		WriteObjectReferenceSummary(Mapping.Action, Writer);
		Writer->WriteValue(TEXT("action_name"), Mapping.Action != nullptr ? Mapping.Action->GetName() : FString());
		Writer->WriteValue(TEXT("action_value_type"), Mapping.Action != nullptr ? StaticEnum<EInputActionValueType>()->GetNameStringByValue(static_cast<int64>(Mapping.Action->ValueType)) : FString());
		Writer->WriteIdentifierPrefix(TEXT("key"));
		WriteInputKeyObject(Mapping.Key, Writer);
		Writer->WriteValue(TEXT("is_player_mappable"), Mapping.IsPlayerMappable());
		Writer->WriteValue(TEXT("mapping_name"), Mapping.GetMappingName().ToString());
		Writer->WriteValue(TEXT("display_name"), Mapping.GetDisplayName().ToString());
		Writer->WriteValue(TEXT("display_category"), Mapping.GetDisplayCategory().ToString());
		Writer->WriteValue(TEXT("player_mappable_settings_source"), GetInputMappingPlayerMappableSettingsSource(Mapping));
		Writer->WriteValue(TEXT("has_local_player_mappable_settings"), LocalPlayerMappableSettings != nullptr);
		Writer->WriteValue(TEXT("uses_local_player_mappable_settings"), EffectivePlayerMappableSettings != nullptr && EffectivePlayerMappableSettings == LocalPlayerMappableSettings);
		Writer->WriteValue(TEXT("should_be_ignored"), Mapping.bShouldBeIgnored != 0);
		Writer->WriteValue(TEXT("has_always_tick_trigger"), Mapping.bHasAlwaysTickTrigger != 0);
		Writer->WriteIdentifierPrefix(TEXT("setting_behavior"));
		WriteNamedReflectedPropertyValue(FEnhancedActionKeyMapping::StaticStruct(), &Mapping, TEXT("SettingBehavior"), 0, Context, Writer);
		Writer->WriteIdentifierPrefix(TEXT("player_mappable_settings"));
		WritePlayerMappableKeySettingsObject(LocalPlayerMappableSettings, RootAsset, Writer);
		Writer->WriteArrayStart(TEXT("triggers"));
		for (int32 TriggerIndex = 0; TriggerIndex < Mapping.Triggers.Num(); ++TriggerIndex)
		{
			WriteInputTriggerObject(Mapping.Triggers[TriggerIndex], TriggerIndex, RootAsset, Writer);
		}
		Writer->WriteArrayEnd();
		Writer->WriteArrayStart(TEXT("modifiers"));
		for (int32 ModifierIndex = 0; ModifierIndex < Mapping.Modifiers.Num(); ++ModifierIndex)
		{
			WriteInputModifierObject(Mapping.Modifiers[ModifierIndex], ModifierIndex, RootAsset, Writer);
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	void WriteClassHierarchyArray(const UClass* AssetClass, const TSharedRef<TJsonWriter<>>& Writer)
	{
		Writer->WriteArrayStart();
		for (const UClass* CurrentClass = AssetClass; CurrentClass != nullptr; CurrentClass = CurrentClass->GetSuperClass())
		{
			Writer->WriteValue(CurrentClass->GetPathName());
		}
		Writer->WriteArrayEnd();
	}

	void CollectStaticMeshMaterialSlots(const UStaticMesh* StaticMesh, TArray<FUnrealAssistantMeshMaterialSlotExport>& OutSlots)
	{
		if (StaticMesh == nullptr)
		{
			return;
		}

		const TArray<FStaticMaterial>& StaticMaterials = StaticMesh->GetStaticMaterials();
		OutSlots.Reserve(StaticMaterials.Num());
		for (const FStaticMaterial& StaticMaterial : StaticMaterials)
		{
			OutSlots.Add({
				StaticMaterial.MaterialSlotName.ToString(),
				StaticMaterial.ImportedMaterialSlotName.ToString(),
				GetStableAssetReference(StaticMaterial.MaterialInterface),
				{}
			});
		}

		const FMeshSectionInfoMap& SectionInfoMap = StaticMesh->GetSectionInfoMap();
		for (int32 LodIndex = 0; LodIndex < StaticMesh->GetNumLODs(); ++LodIndex)
		{
			const int32 SectionCount = StaticMesh->GetNumSections(LodIndex);
			for (int32 SectionIndex = 0; SectionIndex < SectionCount; ++SectionIndex)
			{
				int32 MaterialIndex = SectionInfoMap.Get(LodIndex, SectionIndex).MaterialIndex;
				if (!OutSlots.IsValidIndex(MaterialIndex))
				{
					MaterialIndex = OutSlots.IsValidIndex(SectionIndex) ? SectionIndex : 0;
				}

				if (!OutSlots.IsValidIndex(MaterialIndex))
				{
					continue;
				}

				OutSlots[MaterialIndex].Sections.Add({
					LodIndex,
					SectionIndex
				});
			}
		}

		for (FUnrealAssistantMeshMaterialSlotExport& Slot : OutSlots)
		{
			Algo::Sort(Slot.Sections, [](const FUnrealAssistantMeshMaterialSlotExport::FSectionReference& Left, const FUnrealAssistantMeshMaterialSlotExport::FSectionReference& Right)
			{
				return Left.LodIndex == Right.LodIndex ? Left.SectionIndex < Right.SectionIndex : Left.LodIndex < Right.LodIndex;
			});
		}
	}

	void CollectSkeletalMeshMaterialSlots(const USkeletalMesh* SkeletalMesh, TArray<FUnrealAssistantMeshMaterialSlotExport>& OutSlots)
	{
		if (SkeletalMesh == nullptr)
		{
			return;
		}

		const TArray<FSkeletalMaterial>& Materials = SkeletalMesh->GetMaterials();
		OutSlots.Reserve(Materials.Num());
		for (const FSkeletalMaterial& Material : Materials)
		{
			OutSlots.Add({
				Material.MaterialSlotName.ToString(),
				Material.ImportedMaterialSlotName.ToString(),
				GetStableAssetReference(Material.MaterialInterface),
				{}
			});
		}

		const FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
		if (ImportedModel != nullptr)
		{
			for (int32 LodIndex = 0; LodIndex < ImportedModel->LODModels.Num(); ++LodIndex)
			{
				const FSkeletalMeshLODModel& LodModel = ImportedModel->LODModels[LodIndex];
				const FSkeletalMeshLODInfo* LODInfo = SkeletalMesh->GetLODInfo(LodIndex);
				for (int32 SectionIndex = 0; SectionIndex < LodModel.Sections.Num(); ++SectionIndex)
				{
					int32 MaterialIndex = LodModel.Sections[SectionIndex].MaterialIndex;
					if (LODInfo != nullptr
						&& LODInfo->LODMaterialMap.IsValidIndex(SectionIndex)
						&& LODInfo->LODMaterialMap[SectionIndex] != INDEX_NONE)
					{
						MaterialIndex = LODInfo->LODMaterialMap[SectionIndex];
					}

					if (!OutSlots.IsValidIndex(MaterialIndex))
					{
						continue;
					}

					OutSlots[MaterialIndex].Sections.Add({
						LodIndex,
						SectionIndex
					});
				}
			}
		}

		for (FUnrealAssistantMeshMaterialSlotExport& Slot : OutSlots)
		{
			Algo::Sort(Slot.Sections, [](const FUnrealAssistantMeshMaterialSlotExport::FSectionReference& Left, const FUnrealAssistantMeshMaterialSlotExport::FSectionReference& Right)
			{
				return Left.LodIndex == Right.LodIndex ? Left.SectionIndex < Right.SectionIndex : Left.LodIndex < Right.LodIndex;
			});
		}
	}

	void CollectStaticMeshSockets(const UStaticMesh* StaticMesh, TArray<FUnrealAssistantStaticMeshSocketExport>& OutSockets)
	{
		if (StaticMesh == nullptr)
		{
			return;
		}

		OutSockets.Reserve(StaticMesh->Sockets.Num());
		for (const TObjectPtr<UStaticMeshSocket>& Socket : StaticMesh->Sockets)
		{
			if (Socket == nullptr)
			{
				continue;
			}

			FUnrealAssistantStaticMeshSocketExport Export;
			Export.Name = Socket->SocketName.ToString();
			Export.RelativeLocation = Socket->RelativeLocation;
			Export.RelativeRotation = Socket->RelativeRotation;
			Export.RelativeScale = Socket->RelativeScale;
			Export.Tag = Socket->Tag;
			OutSockets.Add(MoveTemp(Export));
		}

		Algo::Sort(OutSockets, [](const FUnrealAssistantStaticMeshSocketExport& Left, const FUnrealAssistantStaticMeshSocketExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CollectStaticMeshLods(const UStaticMesh* StaticMesh, TArray<FUnrealAssistantStaticMeshLodExport>& OutLods)
	{
		if (StaticMesh == nullptr)
		{
			return;
		}

		const int32 LODCount = StaticMesh->GetNumLODs();
		OutLods.Reserve(LODCount);
		for (int32 LODIndex = 0; LODIndex < LODCount; ++LODIndex)
		{
			OutLods.Add({
				LODIndex,
				StaticMesh->GetNumSections(LODIndex),
				StaticMesh->GetNumVertices(LODIndex),
				StaticMesh->GetNumTriangles(LODIndex),
				StaticMesh->GetNumTexCoords(LODIndex)
			});
		}
	}

	void CollectStaticMeshCollision(const UStaticMesh* StaticMesh, FUnrealAssistantStaticMeshCollisionExport& OutCollision)
	{
		OutCollision = {};
		if (StaticMesh == nullptr)
		{
			return;
		}

		const UBodySetup* BodySetup = StaticMesh->GetBodySetup();
		OutCollision.bHasBodySetup = BodySetup != nullptr;
		if (BodySetup == nullptr)
		{
			return;
		}

		OutCollision.SimplePhysicalMaterial = GetStableAssetReference(BodySetup->PhysMaterial);
		OutCollision.bDoubleSidedGeometry = BodySetup->bDoubleSidedGeometry;

		OutCollision.Spheres.Reserve(BodySetup->AggGeom.SphereElems.Num());
		for (const FKSphereElem& Sphere : BodySetup->AggGeom.SphereElems)
		{
			OutCollision.Spheres.Add({
				Sphere.Center,
				Sphere.Radius
			});
		}

		OutCollision.Boxes.Reserve(BodySetup->AggGeom.BoxElems.Num());
		for (const FKBoxElem& Box : BodySetup->AggGeom.BoxElems)
		{
			OutCollision.Boxes.Add({
				Box.Center,
				Box.Rotation,
				Box.X,
				Box.Y,
				Box.Z
			});
		}

		OutCollision.Capsules.Reserve(BodySetup->AggGeom.SphylElems.Num());
		for (const FKSphylElem& Capsule : BodySetup->AggGeom.SphylElems)
		{
			OutCollision.Capsules.Add({
				Capsule.Center,
				Capsule.Rotation,
				Capsule.Radius,
				Capsule.Length
			});
		}

		OutCollision.Convexes.Reserve(BodySetup->AggGeom.ConvexElems.Num());
		for (const FKConvexElem& Convex : BodySetup->AggGeom.ConvexElems)
		{
			FUnrealAssistantStaticMeshCollisionConvexExport& Export = OutCollision.Convexes.AddDefaulted_GetRef();
			Export.Transform = Convex.GetTransform();
			Export.VertexData = Convex.VertexData;
			Export.IndexData = Convex.IndexData;
		}
	}

	void AddSkeletalSocketExport(const USkeletalMeshSocket* Socket, TArray<FUnrealAssistantSkeletalSocketExport>& OutSockets)
	{
		if (Socket == nullptr)
		{
			return;
		}

		FUnrealAssistantSkeletalSocketExport Export;
		Export.Name = Socket->SocketName.ToString();
		Export.BoneName = Socket->BoneName.ToString();
		Export.RelativeLocation = Socket->RelativeLocation;
		Export.RelativeRotation = Socket->RelativeRotation;
		Export.RelativeScale = Socket->RelativeScale;
		Export.bForceAlwaysAnimated = Socket->bForceAlwaysAnimated;
		OutSockets.Add(MoveTemp(Export));
	}

	void SortSkeletalSocketExports(TArray<FUnrealAssistantSkeletalSocketExport>& OutSockets)
	{
		Algo::Sort(OutSockets, [](const FUnrealAssistantSkeletalSocketExport& Left, const FUnrealAssistantSkeletalSocketExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CollectSkeletalMeshLods(const USkeletalMesh* SkeletalMesh, TArray<FUnrealAssistantSkeletalMeshLodExport>& OutLods)
	{
		if (SkeletalMesh == nullptr)
		{
			return;
		}

		const int32 LODCount = SkeletalMesh->GetLODNum();
		const FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
		OutLods.Reserve(LODCount);
		for (int32 LODIndex = 0; LODIndex < LODCount; ++LODIndex)
		{
			const FSkeletalMeshLODInfo* LODInfo = SkeletalMesh->GetLODInfo(LODIndex);
			FUnrealAssistantSkeletalMeshLodExport Export;
			Export.Index = LODIndex;
			Export.SectionCount = ImportedModel != nullptr && ImportedModel->LODModels.IsValidIndex(LODIndex)
				? ImportedModel->LODModels[LODIndex].Sections.Num()
				: 0;
			Export.ScreenSize = LODInfo != nullptr ? LODInfo->ScreenSize.GetValue() : 0.0;
			OutLods.Add(MoveTemp(Export));
		}
	}

	void CollectSkeletonBones(const USkeleton* Skeleton, TArray<FUnrealAssistantSkeletonBoneExport>& OutBones)
	{
		if (Skeleton == nullptr)
		{
			return;
		}

		const FReferenceSkeleton& ReferenceSkeleton = Skeleton->GetReferenceSkeleton();
		OutBones.Reserve(ReferenceSkeleton.GetNum());
		for (int32 BoneIndex = 0; BoneIndex < ReferenceSkeleton.GetNum(); ++BoneIndex)
		{
			const int32 ParentIndex = ReferenceSkeleton.GetParentIndex(BoneIndex);
			OutBones.Add({
				ReferenceSkeleton.GetBoneName(BoneIndex).ToString(),
				ParentIndex != INDEX_NONE ? ReferenceSkeleton.GetBoneName(ParentIndex).ToString() : FString()
			});
		}
	}

	void CollectVirtualBones(const USkeleton* Skeleton, TArray<FUnrealAssistantVirtualBoneExport>& OutVirtualBones)
	{
		if (Skeleton == nullptr)
		{
			return;
		}

		const TArray<FVirtualBone>& VirtualBones = Skeleton->GetVirtualBones();
		OutVirtualBones.Reserve(VirtualBones.Num());
		for (const FVirtualBone& VirtualBone : VirtualBones)
		{
			OutVirtualBones.Add({
				VirtualBone.VirtualBoneName.ToString(),
				VirtualBone.SourceBoneName.ToString(),
				VirtualBone.TargetBoneName.ToString()
			});
		}

		Algo::Sort(OutVirtualBones, [](const FUnrealAssistantVirtualBoneExport& Left, const FUnrealAssistantVirtualBoneExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CollectWorldStreamingLevels(const UWorld* World, TArray<FUnrealAssistantWorldStreamingLevelExport>& OutLevels)
	{
		if (World == nullptr)
		{
			return;
		}

		OutLevels.Reserve(World->GetStreamingLevels().Num());
		for (ULevelStreaming* StreamingLevel : World->GetStreamingLevels())
		{
			if (StreamingLevel == nullptr)
			{
				continue;
			}

			FUnrealAssistantWorldStreamingLevelExport Export;
			Export.PackageName = StreamingLevel->GetWorldAssetPackageName();
			Export.bShouldBeLoaded = StreamingLevel->ShouldBeLoaded();
			Export.bShouldBeVisible = StreamingLevel->ShouldBeVisible();
			Export.bShouldBeVisibleInEditor = StreamingLevel->GetShouldBeVisibleInEditor();
			Export.Transform = StreamingLevel->LevelTransform;
			OutLevels.Add(MoveTemp(Export));
		}

		Algo::Sort(OutLevels, [](const FUnrealAssistantWorldStreamingLevelExport& Left, const FUnrealAssistantWorldStreamingLevelExport& Right)
		{
			return Left.PackageName < Right.PackageName;
		});
	}

	double GetWorldGlobalGravityZForExport(const AWorldSettings* WorldSettings)
	{
		if (WorldSettings == nullptr)
		{
			return 0.0;
		}

		if (const FFloatProperty* FloatProperty = FindFProperty<FFloatProperty>(WorldSettings->GetClass(), TEXT("GlobalGravityZ")))
		{
			return static_cast<double>(FloatProperty->GetPropertyValue_InContainer(WorldSettings));
		}

		if (const FDoubleProperty* DoubleProperty = FindFProperty<FDoubleProperty>(WorldSettings->GetClass(), TEXT("GlobalGravityZ")))
		{
			return DoubleProperty->GetPropertyValue_InContainer(WorldSettings);
		}

		return static_cast<double>(WorldSettings->WorldGravityZ);
	}

	void CollectPhysicsBodies(const UPhysicsAsset* PhysicsAsset, TArray<FUnrealAssistantPhysicsBodyExport>& OutBodies)
	{
		if (PhysicsAsset == nullptr)
		{
			return;
		}

		TMap<int32, FString> BodyNamesByIndex;
		for (const TPair<FName, int32>& Pair : PhysicsAsset->BodySetupIndexMap)
		{
			BodyNamesByIndex.Add(Pair.Value, Pair.Key.ToString());
		}

		OutBodies.Reserve(PhysicsAsset->SkeletalBodySetups.Num());
		for (int32 BodyIndex = 0; BodyIndex < PhysicsAsset->SkeletalBodySetups.Num(); ++BodyIndex)
		{
			const USkeletalBodySetup* BodySetup = PhysicsAsset->SkeletalBodySetups[BodyIndex];
			if (BodySetup == nullptr)
			{
				continue;
			}

			FUnrealAssistantPhysicsBodyExport Export;
			Export.Name = BodyNamesByIndex.FindRef(BodyIndex);
			Export.bConsiderForBounds = BodySetup->bConsiderForBounds;
			Export.bDoubleSidedGeometry = BodySetup->bDoubleSidedGeometry;
			Export.SimplePhysicalMaterial = GetStableAssetReference(BodySetup->PhysMaterial);
			Export.SphereCount = BodySetup->AggGeom.SphereElems.Num();
			Export.BoxCount = BodySetup->AggGeom.BoxElems.Num();
			Export.CapsuleCount = BodySetup->AggGeom.SphylElems.Num();
			Export.ConvexCount = BodySetup->AggGeom.ConvexElems.Num();
			OutBodies.Add(MoveTemp(Export));
		}

		Algo::Sort(OutBodies, [](const FUnrealAssistantPhysicsBodyExport& Left, const FUnrealAssistantPhysicsBodyExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	void CollectNiagaraUserParameters(const FNiagaraUserRedirectionParameterStore& ParameterStore, TArray<FUnrealAssistantNiagaraParameterExport>& OutParameters)
	{
		FNiagaraEditorModule& NiagaraEditorModule = FNiagaraEditorModule::Get();

		TArray<FNiagaraVariable> Parameters;
		ParameterStore.GetUserParameters(Parameters);

		OutParameters.Reserve(Parameters.Num());
		for (const FNiagaraVariable& Parameter : Parameters)
		{
			FNiagaraVariable CanonicalParameter = Parameter;
			ParameterStore.RedirectUserVariable(CanonicalParameter);

			FUnrealAssistantNiagaraParameterExport Export;
			Export.Name = CanonicalParameter.GetName().ToString();
			Export.Type = CanonicalParameter.GetType().GetNameText().ToString();
			Export.TypeName = CanonicalParameter.GetType().GetName();
			Export.ValueFormat = TEXT("display_text");

			if (const uint8* ValuePtr = ParameterStore.GetParameterData(CanonicalParameter))
			{
				FNiagaraVariable ParameterWithValue = CanonicalParameter;
				ParameterWithValue.SetData(ValuePtr);

				const TSharedPtr<INiagaraEditorTypeUtilities, ESPMode::ThreadSafe> TypeUtilities = NiagaraEditorModule.GetTypeUtilities(CanonicalParameter.GetType());
				if (TypeUtilities.IsValid() && TypeUtilities->CanHandlePinDefaults())
				{
					Export.Value = TypeUtilities->GetPinDefaultStringFromValue(ParameterWithValue);
					Export.ValueFormat = TEXT("niagara_pin_default");
					Export.bWriteSupported = true;
				}
				else
				{
					Export.Value = Parameter.GetType().ToString(ValuePtr);
				}
			}

			OutParameters.Add(MoveTemp(Export));
		}

		Algo::Sort(OutParameters, [](const FUnrealAssistantNiagaraParameterExport& Left, const FUnrealAssistantNiagaraParameterExport& Right)
		{
			return Left.Name < Right.Name;
		});
	}

	int32 CountValidActors(const ULevel* Level)
	{
		if (Level == nullptr)
		{
			return 0;
		}

		int32 Count = 0;
		for (const TObjectPtr<AActor>& Actor : Level->Actors)
		{
			if (Actor != nullptr)
			{
				++Count;
			}
		}
		return Count;
	}

	bool ExportAnimBlueprint(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UAnimBlueprint* AnimBlueprint = Cast<UAnimBlueprint>(Asset);
		if (AnimBlueprint == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as an AnimBlueprint.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.AnimBlueprint and that it can load inside the editor.");
			return false;
		}

		if (AnimBlueprint->GeneratedClass == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("AnimBlueprint is missing a generated class and cannot be exported.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Open or compile the AnimBlueprint inside Unreal Editor, then retry the export.");
			return false;
		}

		TArray<FUnrealAssistantBlueprintVariableExport> Variables;
		TArray<FUnrealAssistantAnimBlueprintGroupExport> Groups;
		TArray<FUnrealAssistantAnimBlueprintAssetOverrideExport> AssetOverrides;
		TArray<FUnrealAssistantBlueprintGraphExport> UbergraphPages;
		TArray<FUnrealAssistantBlueprintGraphExport> FunctionGraphs;
		TArray<FUnrealAssistantBlueprintGraphExport> DelegateSignatureGraphs;
		TArray<FUnrealAssistantBlueprintGraphExport> MacroGraphs;
		TArray<FString> ImplementedInterfaces;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectBlueprintVariables(AnimBlueprint, Variables);

			Groups.Reserve(AnimBlueprint->Groups.Num());
			for (const FAnimGroupInfo& Group : AnimBlueprint->Groups)
			{
				Groups.Add({
					Group.Name.ToString(),
					Group.Color
				});
			}

			Algo::Sort(Groups, [](const FUnrealAssistantAnimBlueprintGroupExport& Left, const FUnrealAssistantAnimBlueprintGroupExport& Right)
			{
				return Left.Name < Right.Name;
			});

			AssetOverrides.Reserve(AnimBlueprint->ParentAssetOverrides.Num());
			for (const FAnimParentNodeAssetOverride& Override : AnimBlueprint->ParentAssetOverrides)
			{
				FUnrealAssistantAnimBlueprintAssetOverrideExport Export;
				Export.ParentNodeGuid = GetGuidString(Override.ParentNodeGuid);
				Export.AnimationAsset = GetStableAssetReference(Override.NewAsset);
				Export.AnimationAssetClass = Override.NewAsset != nullptr ? Override.NewAsset->GetClass()->GetPathName() : FString();
				AssetOverrides.Add(MoveTemp(Export));
			}

			Algo::Sort(AssetOverrides, [](const FUnrealAssistantAnimBlueprintAssetOverrideExport& Left, const FUnrealAssistantAnimBlueprintAssetOverrideExport& Right)
			{
				if (Left.ParentNodeGuid == Right.ParentNodeGuid)
				{
					return Left.AnimationAsset < Right.AnimationAsset;
				}
				return Left.ParentNodeGuid < Right.ParentNodeGuid;
			});

			CollectBlueprintGraphs(AnimBlueprint->UbergraphPages, UbergraphPages);
			CollectBlueprintGraphs(AnimBlueprint->FunctionGraphs, FunctionGraphs);
			CollectBlueprintGraphs(AnimBlueprint->DelegateSignatureGraphs, DelegateSignatureGraphs);
			CollectBlueprintGraphs(AnimBlueprint->MacroGraphs, MacroGraphs);
			CollectBlueprintImplementedInterfaces(AnimBlueprint, ImplementedInterfaces);
		}

		const UAnimBlueprint* ParentAnimBlueprint = UAnimBlueprint::GetParentAnimBlueprint(AnimBlueprint);
		const UAnimBlueprint* RootAnimBlueprint = UAnimBlueprint::FindRootAnimBlueprint(AnimBlueprint);
		const USkeletalMesh* PreviewMesh = AnimBlueprint->GetPreviewMesh();
		const UAnimBlueprint* PreviewAnimationBlueprint = AnimBlueprint->GetPreviewAnimationBlueprint();

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("generated_class"), AnimBlueprint->GeneratedClass->GetPathName());
		Writer->WriteValue(TEXT("parent_class"), AnimBlueprint->ParentClass != nullptr ? AnimBlueprint->ParentClass->GetPathName() : FString());
		Writer->WriteValue(TEXT("compile_status"), GetBlueprintCompileStatusString(AnimBlueprint));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("target_skeleton"), GetStableAssetReference(AnimBlueprint->TargetSkeleton));
			Writer->WriteValue(TEXT("preview_mesh"), GetStableAssetReference(PreviewMesh));
			Writer->WriteValue(TEXT("preview_animation_blueprint"), GetStableAssetReference(PreviewAnimationBlueprint));
			Writer->WriteValue(TEXT("preview_animation_blueprint_application_method"), GetEnumValueName(AnimBlueprint->GetPreviewAnimationBlueprintApplicationMethod()));
			Writer->WriteValue(TEXT("preview_animation_blueprint_tag"), AnimBlueprint->GetPreviewAnimationBlueprintTag().ToString());
			Writer->WriteValue(TEXT("is_template"), AnimBlueprint->bIsTemplate);
			Writer->WriteValue(TEXT("use_multi_threaded_animation_update"), AnimBlueprint->bUseMultiThreadedAnimationUpdate);
			Writer->WriteValue(TEXT("warn_about_blueprint_usage"), AnimBlueprint->bWarnAboutBlueprintUsage);
			Writer->WriteValue(TEXT("enable_linked_anim_layer_instance_sharing"), AnimBlueprint->bEnableLinkedAnimLayerInstanceSharing);
			Writer->WriteValue(TEXT("parent_anim_blueprint"), GetStableAssetReference(ParentAnimBlueprint));
			Writer->WriteValue(TEXT("root_anim_blueprint"), GetStableAssetReference(RootAnimBlueprint));
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("variables"));
			for (const FUnrealAssistantBlueprintVariableExport& Variable : Variables)
			{
				Writer->WriteObjectStart(*Variable.Name);
				Writer->WriteValue(TEXT("type"), Variable.Type);
				Writer->WriteIdentifierPrefix(TEXT("default_value"));
				WriteExportValue(Variable.DefaultValue, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("animation"));
			Writer->WriteArrayStart(TEXT("groups"));
			for (const FUnrealAssistantAnimBlueprintGroupExport& Group : Groups)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Group.Name);
				Writer->WriteIdentifierPrefix(TEXT("color"));
				WriteLinearColorObject(Group.Color, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("asset_overrides"));
			for (const FUnrealAssistantAnimBlueprintAssetOverrideExport& AssetOverride : AssetOverrides)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("parent_node_guid"), AssetOverride.ParentNodeGuid);
				Writer->WriteValue(TEXT("animation_asset"), AssetOverride.AnimationAsset);
				Writer->WriteValue(TEXT("animation_asset_class"), AssetOverride.AnimationAssetClass);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("graphs"));
			Writer->WriteArrayStart(TEXT("ubergraph_pages"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : UbergraphPages)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("function_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : FunctionGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("delegate_signature_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : DelegateSignatureGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("macro_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : MacroGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("implemented_interfaces"), ImplementedInterfaces, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), AnimBlueprint->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportControlRigBlueprint(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UControlRigBlueprint* ControlRigBlueprint = Cast<UControlRigBlueprint>(Asset);
		if (ControlRigBlueprint == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a ControlRigBlueprint.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/ControlRigDeveloper.ControlRigBlueprint and that it can load inside the editor.");
			return false;
		}

		if (ControlRigBlueprint->GeneratedClass == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("ControlRigBlueprint is missing a generated class and cannot be exported.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Open or compile the ControlRigBlueprint inside Unreal Editor, then retry the export.");
			return false;
		}

		ControlRigBlueprint->InitializeModelIfRequired(false);

		URigHierarchy* Hierarchy = ControlRigBlueprint->GetHierarchy();
		TArray<FUnrealAssistantRigVMVariableExport> Variables;
		TArray<FUnrealAssistantRigVMGraphExport> ModelGraphs;
		TArray<FUnrealAssistantControlRigHierarchyElementExport> HierarchyElements;
		TArray<FUnrealAssistantControlRigModuleReferenceExport> ModuleReferences;
		TArray<FUnrealAssistantControlRigModuleExport> Modules;
		TArray<FUnrealAssistantControlRigConnectionExport> Connections;
		TArray<FString> ShapeLibraries;
		TArray<FString> DependencyBlueprints;
		TArray<FString> RootElementKeys;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectRigVMVariables(ControlRigBlueprint->GetMemberVariables(), Variables);
			CollectRigVMGraphs(ControlRigBlueprint->GetAllModels(), ModelGraphs);
			CollectControlRigHierarchyElements(Hierarchy, HierarchyElements);
			CollectControlRigModuleReferences(ControlRigBlueprint->ModuleReferenceData, ModuleReferences);
			CollectControlRigModules(ControlRigBlueprint->ModularRigModel.Modules, Modules);
			CollectControlRigConnections(ControlRigBlueprint->ModularRigModel.Connections, Connections);

			ShapeLibraries.Reserve(ControlRigBlueprint->ShapeLibraries.Num());
			for (const TSoftObjectPtr<UControlRigShapeLibrary>& ShapeLibrary : ControlRigBlueprint->ShapeLibraries)
			{
				const FString ShapeLibraryPath = GetSoftObjectPathString(ShapeLibrary.ToSoftObjectPath());
				if (!ShapeLibraryPath.IsEmpty())
				{
					ShapeLibraries.Add(ShapeLibraryPath);
				}
			}
			Algo::Sort(ShapeLibraries);

			TArray<URigVMBlueprint*> Dependencies = ControlRigBlueprint->GetDependencies(false);
			DependencyBlueprints.Reserve(Dependencies.Num());
			for (URigVMBlueprint* Dependency : Dependencies)
			{
				const FString DependencyPath = GetStableAssetReference(Dependency);
				if (!DependencyPath.IsEmpty())
				{
					DependencyBlueprints.Add(DependencyPath);
				}
			}
			Algo::Sort(DependencyBlueprints);
			DependencyBlueprints.SetNum(Algo::Unique(DependencyBlueprints));

			if (Hierarchy != nullptr)
			{
				const TArray<FRigBaseElement*> RootElements = Hierarchy->GetRootElements();
				RootElementKeys.Reserve(RootElements.Num());
				for (const FRigBaseElement* RootElement : RootElements)
				{
					if (RootElement != nullptr)
					{
						RootElementKeys.Add(RootElement->GetKey().ToString());
					}
				}
				Algo::Sort(RootElementKeys);
			}
		}

		const UClass* ControlRigClass = ControlRigBlueprint->GetControlRigClass();
		const UClass* RigVMHostClass = ControlRigBlueprint->GetRigVMHostClass();
		const USkeletalMesh* PreviewMesh = ControlRigBlueprint->GetPreviewMesh();
		const UTexture2D* RigModuleIcon = ControlRigBlueprint->GetRigModuleIcon();

		auto WriteRigVMVariableArray = [ControlRigBlueprint](const TCHAR* FieldName, const TArray<FUnrealAssistantRigVMVariableExport>& SourceVariables, const TSharedRef<TJsonWriter<>>& Writer)
		{
			Writer->WriteArrayStart(FieldName);
			for (const FUnrealAssistantRigVMVariableExport& Variable : SourceVariables)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Variable.Name);
				Writer->WriteValue(TEXT("cpp_type"), Variable.CppType);
				Writer->WriteValue(TEXT("cpp_type_object"), Variable.CppTypeObject);
				Writer->WriteValue(TEXT("default_value"), ResolveRigVMVariableDefaultValue(ControlRigBlueprint->GeneratedClass, Variable));
				Writer->WriteValue(TEXT("category"), Variable.Category);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
		};

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("generated_class"), ControlRigBlueprint->GeneratedClass->GetPathName());
		Writer->WriteValue(TEXT("parent_class"), ControlRigBlueprint->ParentClass != nullptr ? ControlRigBlueprint->ParentClass->GetPathName() : FString());
		Writer->WriteValue(TEXT("compile_status"), GetBlueprintCompileStatusString(ControlRigBlueprint));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("control_rig_class"), ControlRigClass != nullptr ? ControlRigClass->GetPathName() : FString());
			Writer->WriteValue(TEXT("rig_vm_host_class"), RigVMHostClass != nullptr ? RigVMHostClass->GetPathName() : FString());
			Writer->WriteValue(TEXT("preview_mesh"), GetStableAssetReference(PreviewMesh));
			Writer->WriteValue(TEXT("rig_module_icon"), GetStableAssetReference(RigModuleIcon));
			Writer->WriteValue(TEXT("control_rig_type"), GetEnumValueName(ControlRigBlueprint->ControlRigType));
			Writer->WriteValue(TEXT("item_type_display_name"), ControlRigBlueprint->ItemTypeDisplayName.ToString());
			Writer->WriteValue(TEXT("custom_thumbnail"), ControlRigBlueprint->CustomThumbnail);
			Writer->WriteValue(TEXT("is_modular_rig"), ControlRigBlueprint->IsModularRig());
			Writer->WriteValue(TEXT("is_control_rig_module"), ControlRigBlueprint->IsControlRigModule());
			Writer->WriteValue(TEXT("hierarchy_name_hash"), Hierarchy != nullptr ? static_cast<int64>(Hierarchy->GetNameHash()) : 0);
			Writer->WriteValue(TEXT("hierarchy_topology_hash"), Hierarchy != nullptr ? static_cast<int64>(Hierarchy->GetTopologyHash()) : 0);
			WriteStringArrayField(TEXT("shape_libraries"), ShapeLibraries, Writer);

			Writer->WriteObjectStart(TEXT("runtime_settings"));
			Writer->WriteValue(TEXT("maximum_array_size"), ControlRigBlueprint->VMRuntimeSettings.MaximumArraySize);
			Writer->WriteValue(TEXT("enable_profiling"), ControlRigBlueprint->VMRuntimeSettings.bEnableProfiling);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("compile_settings"));
			Writer->WriteValue(TEXT("surpress_info_messages"), ControlRigBlueprint->VMCompileSettings.SurpressInfoMessages);
			Writer->WriteValue(TEXT("surpress_warnings"), ControlRigBlueprint->VMCompileSettings.SurpressWarnings);
			Writer->WriteValue(TEXT("surpress_errors"), ControlRigBlueprint->VMCompileSettings.SurpressErrors);
			Writer->WriteValue(TEXT("enable_pin_watches"), ControlRigBlueprint->VMCompileSettings.EnablePinWatches);
			Writer->WriteValue(TEXT("warn_about_deprecated_nodes"), ControlRigBlueprint->VMCompileSettings.bWarnAboutDeprecatedNodes);
			Writer->WriteValue(TEXT("warn_about_duplicate_events"), ControlRigBlueprint->VMCompileSettings.bWarnAboutDuplicateEvents);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("graph_display_settings"));
			Writer->WriteValue(TEXT("show_node_instruction_index"), ControlRigBlueprint->RigGraphDisplaySettings.bShowNodeInstructionIndex);
			Writer->WriteValue(TEXT("show_node_run_counts"), ControlRigBlueprint->RigGraphDisplaySettings.bShowNodeRunCounts);
			Writer->WriteValue(TEXT("node_run_lower_bound"), ControlRigBlueprint->RigGraphDisplaySettings.NodeRunLowerBound);
			Writer->WriteValue(TEXT("node_run_limit"), ControlRigBlueprint->RigGraphDisplaySettings.NodeRunLimit);
			Writer->WriteValue(TEXT("auto_determine_range"), ControlRigBlueprint->RigGraphDisplaySettings.bAutoDetermineRange);
			Writer->WriteValue(TEXT("tag_display_mode"), GetEnumValueName(ControlRigBlueprint->RigGraphDisplaySettings.TagDisplayMode));
			Writer->WriteObjectEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("variables"));
			for (const FUnrealAssistantRigVMVariableExport& Variable : Variables)
			{
				Writer->WriteObjectStart(*Variable.Name);
				Writer->WriteValue(TEXT("cpp_type"), Variable.CppType);
				Writer->WriteValue(TEXT("cpp_type_object"), Variable.CppTypeObject);
				Writer->WriteValue(TEXT("default_value"), ResolveRigVMVariableDefaultValue(ControlRigBlueprint->GeneratedClass, Variable));
				Writer->WriteValue(TEXT("category"), Variable.Category);
				Writer->WriteObjectEnd();
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("hierarchy"));
			Writer->WriteValue(TEXT("total_count"), Hierarchy != nullptr ? Hierarchy->Num() : 0);
			Writer->WriteValue(TEXT("bone_count"), Hierarchy != nullptr ? Hierarchy->Num(ERigElementType::Bone) : 0);
			Writer->WriteValue(TEXT("null_count"), Hierarchy != nullptr ? Hierarchy->Num(ERigElementType::Null) : 0);
			Writer->WriteValue(TEXT("control_count"), Hierarchy != nullptr ? Hierarchy->Num(ERigElementType::Control) : 0);
			Writer->WriteValue(TEXT("curve_count"), Hierarchy != nullptr ? Hierarchy->Num(ERigElementType::Curve) : 0);
			Writer->WriteValue(TEXT("reference_count"), Hierarchy != nullptr ? Hierarchy->Num(ERigElementType::Reference) : 0);
			Writer->WriteValue(TEXT("connector_count"), Hierarchy != nullptr ? Hierarchy->Num(ERigElementType::Connector) : 0);
			Writer->WriteValue(TEXT("socket_count"), Hierarchy != nullptr ? Hierarchy->Num(ERigElementType::Socket) : 0);
			WriteStringArrayField(TEXT("root_elements"), RootElementKeys, Writer);

			Writer->WriteArrayStart(TEXT("elements"));
			for (const FUnrealAssistantControlRigHierarchyElementExport& Element : HierarchyElements)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("key"), Element.Key);
				Writer->WriteValue(TEXT("name"), Element.Name);
				Writer->WriteValue(TEXT("display_name"), Element.DisplayName);
				Writer->WriteValue(TEXT("type"), Element.Type);
				WriteStringArrayField(TEXT("parents"), Element.ParentKeys, Writer);
				WriteStringArrayField(TEXT("children"), Element.ChildKeys, Writer);
				Writer->WriteValue(TEXT("selected"), Element.bSelected);
				Writer->WriteValue(TEXT("procedural"), Element.bProcedural);

				if (Element.bHasTransforms)
				{
					Writer->WriteIdentifierPrefix(TEXT("local_transform"));
					WriteTransformObject(Element.LocalTransform, Writer);
					Writer->WriteIdentifierPrefix(TEXT("global_transform"));
					WriteTransformObject(Element.GlobalTransform, Writer);
					Writer->WriteIdentifierPrefix(TEXT("initial_local_transform"));
					WriteTransformObject(Element.InitialLocalTransform, Writer);
					Writer->WriteIdentifierPrefix(TEXT("initial_global_transform"));
					WriteTransformObject(Element.InitialGlobalTransform, Writer);
				}

				if (Element.bHasControlData)
				{
					Writer->WriteObjectStart(TEXT("control"));
					Writer->WriteValue(TEXT("control_type"), Element.ControlType);
					Writer->WriteValue(TEXT("animation_type"), Element.AnimationType);
					Writer->WriteValue(TEXT("shape_name"), Element.ShapeName);
					Writer->WriteValue(TEXT("shape_visible"), Element.bShapeVisible);
					Writer->WriteIdentifierPrefix(TEXT("shape_color"));
					WriteLinearColorObject(Element.ShapeColor, Writer);
					Writer->WriteValue(TEXT("is_transient_control"), Element.bIsTransientControl);
					Writer->WriteValue(TEXT("group_with_parent_control"), Element.bGroupWithParentControl);
					Writer->WriteValue(TEXT("restrict_space_switching"), Element.bRestrictSpaceSwitching);
					Writer->WriteValue(TEXT("is_animation_channel"), Element.bIsAnimationChannel);
					Writer->WriteValue(TEXT("can_drive_controls"), Element.bCanDriveControls);
					Writer->WriteValue(TEXT("control_enum"), Element.ControlEnum);
					Writer->WriteValue(TEXT("preferred_rotation_order"), Element.PreferredRotationOrder);
					WriteStringArrayField(TEXT("driven_controls"), Element.DrivenControls, Writer);
					Writer->WriteValue(TEXT("current_value"), Element.CurrentValue);
					Writer->WriteValue(TEXT("initial_value"), Element.InitialValue);
					Writer->WriteObjectEnd();
				}

				if (Element.bHasCurveValue)
				{
					Writer->WriteValue(TEXT("curve_value"), Element.CurveValue);
				}

				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("modules"));
			Writer->WriteArrayStart(TEXT("references"));
			for (const FUnrealAssistantControlRigModuleReferenceExport& ModuleReference : ModuleReferences)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("module_path"), ModuleReference.ModulePath);
				Writer->WriteValue(TEXT("referenced_module_class"), ModuleReference.ReferencedModuleClass);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("instances"));
			for (const FUnrealAssistantControlRigModuleExport& Module : Modules)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Module.Name);
				Writer->WriteValue(TEXT("module_path"), Module.ModulePath);
				Writer->WriteValue(TEXT("parent_module"), Module.ParentModule);
				Writer->WriteValue(TEXT("referenced_class"), Module.ReferencedClass);
				Writer->WriteObjectStart(TEXT("bindings"));
				for (const FUnrealAssistantStringPairExport& Binding : Module.Bindings)
				{
					Writer->WriteValue(*Binding.Key, Binding.Value);
				}
				Writer->WriteObjectEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("connections"));
			for (const FUnrealAssistantControlRigConnectionExport& Connection : Connections)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("connector"), Connection.Connector);
				WriteStringArrayField(TEXT("targets"), Connection.Targets, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("dependencies"), DependencyBlueprints, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("graphs"));
			Writer->WriteArrayStart(TEXT("model_graphs"));
			for (const FUnrealAssistantRigVMGraphExport& Graph : ModelGraphs)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("graph_name"), Graph.GraphName);
				Writer->WriteValue(TEXT("node_path"), Graph.NodePath);
				Writer->WriteValue(TEXT("schema_class"), Graph.SchemaClass);
				Writer->WriteValue(TEXT("graph_depth"), Graph.GraphDepth);
				Writer->WriteValue(TEXT("contained_graph_count"), Graph.ContainedGraphCount);
				Writer->WriteValue(TEXT("node_count"), Graph.NodeCount);
				Writer->WriteValue(TEXT("link_count"), Graph.LinkCount);
				Writer->WriteValue(TEXT("top_level"), Graph.bTopLevel);
				Writer->WriteValue(TEXT("root_graph"), Graph.bRootGraph);
				WriteStringArrayField(TEXT("event_names"), Graph.EventNames, Writer);
				WriteRigVMVariableArray(TEXT("local_variables"), Graph.LocalVariables, Writer);
				WriteRigVMVariableArray(TEXT("input_arguments"), Graph.InputArguments, Writer);
				WriteRigVMVariableArray(TEXT("output_arguments"), Graph.OutputArguments, Writer);

				Writer->WriteArrayStart(TEXT("nodes"));
				for (const FUnrealAssistantRigVMNodeExport& Node : Graph.Nodes)
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("name"), Node.Name);
					Writer->WriteValue(TEXT("node_path"), Node.NodePath);
					Writer->WriteValue(TEXT("title"), Node.Title);
					Writer->WriteValue(TEXT("class"), Node.ClassPath);
					Writer->WriteValue(TEXT("event_name"), Node.EventName);
					Writer->WriteIdentifierPrefix(TEXT("position"));
					WriteVector2DObject(Node.Position, Writer);
					Writer->WriteIdentifierPrefix(TEXT("size"));
					WriteVector2DObject(Node.Size, Writer);
					Writer->WriteIdentifierPrefix(TEXT("color"));
					WriteLinearColorObject(Node.Color, Writer);
					Writer->WriteValue(TEXT("pin_count"), Node.PinCount);
					Writer->WriteValue(TEXT("orphaned_pin_count"), Node.OrphanedPinCount);
					Writer->WriteValue(TEXT("selected"), Node.bSelected);
					Writer->WriteValue(TEXT("visible_in_ui"), Node.bVisibleInUi);
					Writer->WriteValue(TEXT("pure"), Node.bPure);
					Writer->WriteValue(TEXT("mutable"), Node.bMutable);
					Writer->WriteObjectEnd();
				}
				Writer->WriteArrayEnd();

				WriteStringArrayField(TEXT("links"), Graph.Links, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), ControlRigBlueprint->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportBlueprint(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UBlueprint* Blueprint = Cast<UBlueprint>(Asset);
		if (Blueprint == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a Blueprint.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.Blueprint and that it can load inside the editor.");
			return false;
		}

		if (Blueprint->GeneratedClass == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("Blueprint is missing a generated class and cannot be exported.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Open or compile the Blueprint inside Unreal Editor, then retry the export.");
			return false;
		}

		const UObject* BlueprintCDO = Blueprint->GeneratedClass->GetDefaultObject();
		if (BlueprintCDO == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("Blueprint generated class does not have a default object.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Compile the Blueprint and retry the export.");
			return false;
		}

		const AActor* ActorCDO = Cast<AActor>(BlueprintCDO);
		const APawn* PawnCDO = Cast<APawn>(BlueprintCDO);
		TArray<FString> ActorTags;
		bool bActorHiddenInGame = false;
		bool bCanBeDamaged = false;
		bool bUseControllerRotationPitch = false;
		bool bUseControllerRotationYaw = false;
		bool bUseControllerRotationRoll = false;
		if (ActorCDO != nullptr)
		{
			ActorTags.Reserve(ActorCDO->Tags.Num());
			for (const FName& ActorTag : ActorCDO->Tags)
			{
				ActorTags.Add(ActorTag.ToString());
			}
			Algo::Sort(ActorTags);
			bActorHiddenInGame = ActorCDO->IsHidden();
			bCanBeDamaged = ActorCDO->CanBeDamaged();
		}
		if (PawnCDO != nullptr)
		{
			bUseControllerRotationPitch = PawnCDO->bUseControllerRotationPitch;
			bUseControllerRotationYaw = PawnCDO->bUseControllerRotationYaw;
			bUseControllerRotationRoll = PawnCDO->bUseControllerRotationRoll;
		}

		TArray<FUnrealAssistantBlueprintVariableExport> Variables;
		TArray<FUnrealAssistantBlueprintComponentExport> Components;
		TArray<FUnrealAssistantBlueprintGraphExport> UbergraphPages;
		TArray<FUnrealAssistantBlueprintGraphExport> FunctionGraphs;
		TArray<FUnrealAssistantBlueprintGraphExport> DelegateSignatureGraphs;
		TArray<FUnrealAssistantBlueprintGraphExport> MacroGraphs;
		TArray<FString> ImplementedInterfaces;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectBlueprintVariables(Blueprint, Variables);
			CollectBlueprintComponents(Blueprint, Components);
			CollectBlueprintGraphs(Blueprint->UbergraphPages, UbergraphPages);
			CollectBlueprintGraphs(Blueprint->FunctionGraphs, FunctionGraphs);
			CollectBlueprintGraphs(Blueprint->DelegateSignatureGraphs, DelegateSignatureGraphs);
			CollectBlueprintGraphs(Blueprint->MacroGraphs, MacroGraphs);
			CollectBlueprintImplementedInterfaces(Blueprint, ImplementedInterfaces);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("generated_class"), Blueprint->GeneratedClass->GetPathName());
		Writer->WriteValue(TEXT("parent_class"), Blueprint->ParentClass != nullptr ? Blueprint->ParentClass->GetPathName() : FString());
		Writer->WriteValue(TEXT("compile_status"), GetBlueprintCompileStatusString(Blueprint));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			WriteStringArrayField(TEXT("tags"), ActorTags, Writer);
			Writer->WriteValue(TEXT("actor_hidden_in_game"), bActorHiddenInGame);
			Writer->WriteValue(TEXT("can_be_damaged"), bCanBeDamaged);
			if (PawnCDO != nullptr)
			{
				Writer->WriteValue(TEXT("use_controller_rotation_pitch"), bUseControllerRotationPitch);
				Writer->WriteValue(TEXT("use_controller_rotation_yaw"), bUseControllerRotationYaw);
				Writer->WriteValue(TEXT("use_controller_rotation_roll"), bUseControllerRotationRoll);
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("variables"));
			for (const FUnrealAssistantBlueprintVariableExport& Variable : Variables)
			{
				Writer->WriteObjectStart(*Variable.Name);
				Writer->WriteValue(TEXT("type"), Variable.Type);
				Writer->WriteIdentifierPrefix(TEXT("default_value"));
				WriteExportValue(Variable.DefaultValue, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("components"));
			for (const FUnrealAssistantBlueprintComponentExport& Component : Components)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("id"), Component.Id);
				Writer->WriteValue(TEXT("display_name"), Component.DisplayName);
				Writer->WriteValue(TEXT("class"), Component.ClassPath);
				Writer->WriteValue(TEXT("origin"), Component.Origin);
				Writer->WriteValue(TEXT("parent_id"), Component.ParentId);
				Writer->WriteValue(TEXT("attach_socket"), Component.AttachSocket);
				Writer->WriteValue(TEXT("is_scene_component"), Component.bIsSceneComponent);
				Writer->WriteValue(TEXT("is_root"), Component.bIsRoot);
				Writer->WriteValue(TEXT("can_delete"), Component.bCanDelete);
				Writer->WriteValue(TEXT("can_reparent"), Component.bCanReparent);
				WriteStringArrayField(TEXT("child_ids"), Component.ChildIds, Writer);
				Writer->WriteObjectStart(TEXT("properties"));
				for (const FUnrealAssistantBlueprintComponentPropertyExport& Property : Component.Properties)
				{
					Writer->WriteIdentifierPrefix(*Property.Name);
					WriteExportValue(Property.Value, Writer);
				}
				Writer->WriteObjectEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("graphs"));
			Writer->WriteArrayStart(TEXT("ubergraph_pages"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : UbergraphPages)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("function_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : FunctionGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("delegate_signature_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : DelegateSignatureGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("macro_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : MacroGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("implemented_interfaces"), ImplementedInterfaces, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), Blueprint->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportAnimMontage(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UAnimMontage* AnimMontage = Cast<UAnimMontage>(Asset);
		if (AnimMontage == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as an AnimMontage.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.AnimMontage and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantMontageSectionExport> Sections;
		TArray<FUnrealAssistantAnimNotifyExport> Notifies;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			Sections.Reserve(AnimMontage->CompositeSections.Num());
			for (const FCompositeSection& Section : AnimMontage->CompositeSections)
			{
				Sections.Add({
					Section.SectionName.ToString(),
					Section.GetTime(),
					Section.NextSectionName.IsNone() ? FString() : Section.NextSectionName.ToString()
				});
			}
			Algo::Sort(Sections, [](const FUnrealAssistantMontageSectionExport& Left, const FUnrealAssistantMontageSectionExport& Right)
			{
				if (Left.StartTime == Right.StartTime)
				{
					return Left.Name < Right.Name;
				}

				return Left.StartTime < Right.StartTime;
			});

			CollectAnimNotifyExports(AnimMontage, AnimMontage->Notifies, Notifies, false);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("skeleton"), GetStableAssetReference(AnimMontage->GetSkeleton()));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("rate_scale"), AnimMontage->RateScale);
			Writer->WriteValue(TEXT("enable_auto_blend_out"), AnimMontage->bEnableAutoBlendOut);
			Writer->WriteObjectStart(TEXT("blend_in"));
			Writer->WriteValue(TEXT("blend_time"), AnimMontage->GetDefaultBlendInTime());
			Writer->WriteObjectEnd();
			Writer->WriteObjectStart(TEXT("blend_out"));
			Writer->WriteValue(TEXT("blend_time"), AnimMontage->GetDefaultBlendOutTime());
			Writer->WriteObjectEnd();
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("sections"));
			for (const FUnrealAssistantMontageSectionExport& Section : Sections)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Section.Name);
				Writer->WriteValue(TEXT("start_time"), Section.StartTime);
				Writer->WriteValue(TEXT("next_section"), Section.NextSection);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			WriteAnimNotifyArray(TEXT("notifies"), Notifies, false, false, false, Writer);
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportTexture2D(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UTexture2D* Texture = Cast<UTexture2D>(Asset);
		if (Texture == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a Texture2D.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.Texture2D and that it can load inside the editor.");
			return false;
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("size_x"), Texture->GetSizeX());
			Writer->WriteValue(TEXT("size_y"), Texture->GetSizeY());
			Writer->WriteValue(TEXT("mip_count"), Texture->GetNumMips());
			Writer->WriteValue(TEXT("pixel_format"), GetPixelFormatString(Texture->GetPixelFormat()));
			Writer->WriteValue(TEXT("srgb"), Texture->SRGB != 0);
			Writer->WriteValue(TEXT("lod_group"), UTexture::GetTextureGroupString(Texture->LODGroup));
			Writer->WriteValue(TEXT("lod_bias"), Texture->LODBias);
			Writer->WriteValue(TEXT("virtual_texture_streaming"), Texture->VirtualTextureStreaming != 0);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("compression"));
			Writer->WriteValue(TEXT("settings"), GetEnumValueName(static_cast<TextureCompressionSettings>(Texture->CompressionSettings)));
			Writer->WriteValue(TEXT("no_alpha"), Texture->CompressionNoAlpha != 0);
			Writer->WriteValue(TEXT("y_co_cg"), Texture->CompressionYCoCg != 0);
			Writer->WriteValue(TEXT("lossy_compression_amount"), GetEnumValueName(static_cast<ETextureLossyCompressionAmount>(Texture->LossyCompressionAmount)));
			Writer->WriteValue(TEXT("is_normal_map"), Texture->IsNormalMap());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("sampling"));
			Writer->WriteValue(TEXT("filter"), GetEnumValueName(static_cast<TextureFilter>(Texture->Filter)));
			Writer->WriteValue(TEXT("mip_gen_settings"), UTexture::GetMipGenSettingsString(Texture->MipGenSettings));
			Writer->WriteValue(TEXT("address_x"), GetEnumValueName(static_cast<TextureAddress>(Texture->AddressX)));
			Writer->WriteValue(TEXT("address_y"), GetEnumValueName(static_cast<TextureAddress>(Texture->AddressY)));
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportTextureRenderTarget2D(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UTextureRenderTarget2D* RenderTarget = Cast<UTextureRenderTarget2D>(Asset);
		if (RenderTarget == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a TextureRenderTarget2D.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.TextureRenderTarget2D and that it can load inside the editor.");
			return false;
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("size_x"), RenderTarget->SizeX);
			Writer->WriteValue(TEXT("size_y"), RenderTarget->SizeY);
			Writer->WriteIdentifierPrefix(TEXT("clear_color"));
			WriteLinearColorObject(RenderTarget->ClearColor, Writer);
			Writer->WriteValue(TEXT("render_target_format"), GetEnumValueName(static_cast<ETextureRenderTargetFormat>(RenderTarget->RenderTargetFormat)));
			Writer->WriteValue(TEXT("pixel_format"), GetPixelFormatString(RenderTarget->GetFormat()));
			Writer->WriteValue(TEXT("num_mips"), RenderTarget->GetNumMips());
			Writer->WriteValue(TEXT("display_gamma"), RenderTarget->GetDisplayGamma());
			Writer->WriteValue(TEXT("target_gamma"), RenderTarget->TargetGamma);
			Writer->WriteValue(TEXT("sample_count"), GetEnumValueName(RenderTarget->GetSampleCount()));
			Writer->WriteValue(TEXT("supports_uav"), RenderTarget->bSupportsUAV != 0);
			Writer->WriteValue(TEXT("gpu_shared"), RenderTarget->bGPUSharedFlag != 0);
			Writer->WriteValue(TEXT("auto_generate_mips"), RenderTarget->bAutoGenerateMips != 0);
			Writer->WriteValue(TEXT("force_linear_gamma"), RenderTarget->bForceLinearGamma != 0);
			Writer->WriteValue(TEXT("needs_two_copies"), RenderTarget->bNeedsTwoCopies != 0);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("sampling"));
			Writer->WriteValue(TEXT("address_x"), GetEnumValueName(static_cast<TextureAddress>(RenderTarget->AddressX)));
			Writer->WriteValue(TEXT("address_y"), GetEnumValueName(static_cast<TextureAddress>(RenderTarget->AddressY)));
			Writer->WriteValue(TEXT("mips_sampler_filter"), GetEnumValueName(static_cast<TextureFilter>(RenderTarget->MipsSamplerFilter)));
			Writer->WriteValue(TEXT("mips_address_u"), GetEnumValueName(static_cast<TextureAddress>(RenderTarget->MipsAddressU)));
			Writer->WriteValue(TEXT("mips_address_v"), GetEnumValueName(static_cast<TextureAddress>(RenderTarget->MipsAddressV)));
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), RenderTarget->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportCurveFloat(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UCurveFloat* CurveFloat = Cast<UCurveFloat>(Asset);
		if (CurveFloat == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a CurveFloat.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.CurveFloat and that it can load inside the editor.");
			return false;
		}

		const FRichCurve& Curve = CurveFloat->FloatCurve;

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("is_event_curve"), CurveFloat->bIsEventCurve);
			WriteRichCurveSummaryFields(Curve, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("keys"));
			WriteRichCurveKeysArray(Curve, Writer);
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), CurveFloat->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportCurveLinearColor(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UCurveLinearColor* CurveLinearColor = Cast<UCurveLinearColor>(Asset);
		if (CurveLinearColor == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a CurveLinearColor.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.CurveLinearColor and that it can load inside the editor.");
			return false;
		}

		constexpr int32 ChannelCount = 4;
		static const TCHAR* ChannelNames[ChannelCount] = {
			TEXT("r"),
			TEXT("g"),
			TEXT("b"),
			TEXT("a")
		};

		int32 TotalKeyCount = 0;
		bool bHasAnyData = false;
		for (int32 ChannelIndex = 0; ChannelIndex < ChannelCount; ++ChannelIndex)
		{
			const FRichCurve& Curve = CurveLinearColor->FloatCurves[ChannelIndex];
			TotalKeyCount += Curve.GetNumKeys();
			bHasAnyData |= Curve.HasAnyData();
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("channel_count"), ChannelCount);
			Writer->WriteValue(TEXT("total_key_count"), TotalKeyCount);
			Writer->WriteValue(TEXT("has_any_data"), bHasAnyData);
			Writer->WriteValue(TEXT("has_alpha_keys"), CurveLinearColor->HasAnyAlphaKeys());
			if (TotalKeyCount > 0)
			{
				float MinTime = 0.0f;
				float MaxTime = 0.0f;
				CurveLinearColor->GetTimeRange(MinTime, MaxTime);
				Writer->WriteObjectStart(TEXT("time_range"));
				Writer->WriteValue(TEXT("has_range"), true);
				Writer->WriteValue(TEXT("min"), MinTime);
				Writer->WriteValue(TEXT("max"), MaxTime);
				Writer->WriteObjectEnd();
			}
			else
			{
				Writer->WriteObjectStart(TEXT("time_range"));
				Writer->WriteValue(TEXT("has_range"), false);
				Writer->WriteObjectEnd();
			}

			Writer->WriteObjectStart(TEXT("key_counts"));
			for (int32 ChannelIndex = 0; ChannelIndex < ChannelCount; ++ChannelIndex)
			{
				Writer->WriteValue(ChannelNames[ChannelIndex], CurveLinearColor->FloatCurves[ChannelIndex].GetNumKeys());
			}
			Writer->WriteObjectEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("adjustments"));
			Writer->WriteValue(TEXT("adjust_hue"), CurveLinearColor->AdjustHue);
			Writer->WriteValue(TEXT("adjust_saturation"), CurveLinearColor->AdjustSaturation);
			Writer->WriteValue(TEXT("adjust_brightness"), CurveLinearColor->AdjustBrightness);
			Writer->WriteValue(TEXT("adjust_brightness_curve"), CurveLinearColor->AdjustBrightnessCurve);
			Writer->WriteValue(TEXT("adjust_vibrance"), CurveLinearColor->AdjustVibrance);
			Writer->WriteValue(TEXT("adjust_min_alpha"), CurveLinearColor->AdjustMinAlpha);
			Writer->WriteValue(TEXT("adjust_max_alpha"), CurveLinearColor->AdjustMaxAlpha);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("curves"));
			for (int32 ChannelIndex = 0; ChannelIndex < ChannelCount; ++ChannelIndex)
			{
				Writer->WriteIdentifierPrefix(ChannelNames[ChannelIndex]);
				WriteRichCurveObject(CurveLinearColor->FloatCurves[ChannelIndex], Writer);
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), CurveLinearColor->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportBehaviorTree(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UBehaviorTree* BehaviorTree = Cast<UBehaviorTree>(Asset);
		if (BehaviorTree == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a BehaviorTree.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/AIModule.BehaviorTree and that it can load inside the editor.");
			return false;
		}

		FUnrealAssistantBehaviorTreeStats Stats;
		AccumulateBehaviorTreeNodeStats(BehaviorTree->RootNode, Stats);
		for (const TObjectPtr<UBTDecorator>& RootDecorator : BehaviorTree->RootDecorators)
		{
			AccumulateBehaviorTreeNodeStats(RootDecorator, Stats);
		}

		const UBlackboardData* BlackboardAsset = BehaviorTree->GetBlackboardAsset();

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("has_root_node"), BehaviorTree->RootNode != nullptr);
			Writer->WriteValue(TEXT("root_node_class"), BehaviorTree->RootNode != nullptr ? BehaviorTree->RootNode->GetClass()->GetPathName() : FString());
			Writer->WriteValue(TEXT("root_node_name"), BehaviorTree->RootNode != nullptr ? BehaviorTree->RootNode->GetNodeName() : FString());
			Writer->WriteValue(TEXT("instance_memory_size"), static_cast<int32>(BehaviorTree->InstanceMemorySize));
			Writer->WriteValue(TEXT("has_blackboard"), BlackboardAsset != nullptr);
			Writer->WriteValue(TEXT("blackboard_key_count"), BlackboardAsset != nullptr ? BlackboardAsset->GetNumKeys() : 0);
			Writer->WriteValue(TEXT("root_decorator_count"), BehaviorTree->RootDecorators.Num());
			Writer->WriteValue(TEXT("root_decorator_logic_count"), BehaviorTree->RootDecoratorOps.Num());
			Writer->WriteValue(TEXT("total_node_count"), Stats.TotalNodeCount);
			Writer->WriteValue(TEXT("composite_count"), Stats.CompositeCount);
			Writer->WriteValue(TEXT("task_count"), Stats.TaskCount);
			Writer->WriteValue(TEXT("decorator_count"), Stats.DecoratorCount);
			Writer->WriteValue(TEXT("service_count"), Stats.ServiceCount);
			Writer->WriteValue(TEXT("max_tree_depth"), Stats.MaxTreeDepth);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("blackboard"));
			Writer->WriteValue(TEXT("asset_path"), GetStableAssetReference(BlackboardAsset));
			Writer->WriteValue(TEXT("class"), BlackboardAsset != nullptr ? BlackboardAsset->GetClass()->GetPathName() : FString());
			Writer->WriteValue(TEXT("local_key_count"), BlackboardAsset != nullptr ? BlackboardAsset->Keys.Num() : 0);
			Writer->WriteValue(TEXT("total_key_count"), BlackboardAsset != nullptr ? BlackboardAsset->GetNumKeys() : 0);
			Writer->WriteValue(TEXT("first_local_key_id"), BlackboardAsset != nullptr ? static_cast<int32>(BlackboardAsset->GetFirstKeyID()) : INDEX_NONE);
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("root_decorators"));
			for (const TObjectPtr<UBTDecorator>& RootDecorator : BehaviorTree->RootDecorators)
			{
				WriteBehaviorTreeNodeObject(RootDecorator, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("root_decorator_logic"));
			for (const FBTDecoratorLogic& Logic : BehaviorTree->RootDecoratorOps)
			{
				WriteBehaviorTreeDecoratorLogicObject(Logic, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("tree"));
			Writer->WriteIdentifierPrefix(TEXT("root_node"));
			WriteBehaviorTreeNodeObject(BehaviorTree->RootNode, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), BehaviorTree->GetOutermost()->IsDirty());
#if WITH_EDITORONLY_DATA
			Writer->WriteValue(TEXT("has_graph"), BehaviorTree->BTGraph != nullptr);
			Writer->WriteValue(TEXT("graph_path"), BehaviorTree->BTGraph != nullptr ? BehaviorTree->BTGraph->GetPathName() : FString());
			Writer->WriteValue(TEXT("last_edited_document_count"), BehaviorTree->LastEditedDocuments.Num());
#endif
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportBlackboardData(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UBlackboardData* BlackboardData = Cast<UBlackboardData>(Asset);
		if (BlackboardData == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a BlackboardData.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/AIModule.BlackboardData and that it can load inside the editor.");
			return false;
		}

		const int32 FirstLocalKeyId = static_cast<int32>(BlackboardData->GetFirstKeyID());
		const int32 ParentKeyCount = FirstLocalKeyId;

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("parent"));
			Writer->WriteValue(TEXT("asset_path"), GetStableAssetReference(BlackboardData->Parent));
			Writer->WriteValue(TEXT("local_key_count"), BlackboardData->Parent != nullptr ? BlackboardData->Parent->Keys.Num() : 0);
			Writer->WriteValue(TEXT("total_key_count"), BlackboardData->Parent != nullptr ? BlackboardData->Parent->GetNumKeys() : 0);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("local_key_count"), BlackboardData->Keys.Num());
			Writer->WriteValue(TEXT("inherited_key_count"), ParentKeyCount);
			Writer->WriteValue(TEXT("total_key_count"), BlackboardData->GetNumKeys());
			Writer->WriteValue(TEXT("first_local_key_id"), FirstLocalKeyId);
			Writer->WriteValue(TEXT("has_parent"), BlackboardData->Parent != nullptr);
			Writer->WriteValue(TEXT("has_synchronized_keys"), BlackboardData->HasSynchronizedKeys());
			Writer->WriteValue(TEXT("is_valid"), BlackboardData->IsValid());
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("keys"));
			for (int32 KeyIndex = 0; KeyIndex < BlackboardData->Keys.Num(); ++KeyIndex)
			{
				WriteBlackboardEntryObject(BlackboardData->Keys[KeyIndex], KeyIndex, FirstLocalKeyId + KeyIndex, false, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("parent_keys"));
			for (int32 KeyIndex = 0; KeyIndex < ParentKeyCount; ++KeyIndex)
			{
				const FBlackboardEntry* ParentEntry = BlackboardData->GetKey(FBlackboard::FKey(KeyIndex));
				if (ParentEntry == nullptr)
				{
					continue;
				}

				WriteBlackboardEntryObject(*ParentEntry, KeyIndex, KeyIndex, true, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), BlackboardData->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportStateTree(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UStateTree* StateTree = Cast<UStateTree>(Asset);
		if (StateTree == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a StateTree.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/StateTreeModule.StateTree and that the StateTree plugin is enabled in the editor.");
			return false;
		}

		const UStateTreeEditorData* EditorData = nullptr;
#if WITH_EDITORONLY_DATA
		EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData);
#endif

		const UStateTreeSchema* Schema = EditorData != nullptr ? EditorData->Schema : StateTree->GetSchema();
		const FInstancedPropertyBag* RootParameters = EditorData != nullptr
			? &EditorData->GetRootParametersPropertyBag()
			: nullptr;

		FUnrealAssistantStateTreeEditorStats Stats;
		if (EditorData != nullptr)
		{
			Stats.TopLevelStateCount = EditorData->SubTrees.Num();
			for (const TObjectPtr<UStateTreeState>& RootState : EditorData->SubTrees)
			{
				AccumulateStateTreeStateStats(RootState, 0, Stats);
			}
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("object_class"), StateTree->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("object_path"), StateTree->GetPathName());
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("ready_to_run"), StateTree->IsReadyToRun());
			Writer->WriteValue(TEXT("has_editor_data"), EditorData != nullptr);
			Writer->WriteValue(TEXT("compiled_hash"), static_cast<int64>(StateTree->LastCompiledEditorDataHash));
			Writer->WriteValue(TEXT("top_level_state_count"), Stats.TopLevelStateCount);
			Writer->WriteValue(TEXT("total_state_count"), Stats.TotalStateCount);
			Writer->WriteValue(TEXT("enabled_state_count"), Stats.EnabledStateCount);
			Writer->WriteValue(TEXT("disabled_state_count"), Stats.DisabledStateCount);
			Writer->WriteValue(TEXT("evaluator_count"), EditorData != nullptr ? EditorData->Evaluators.Num() : 0);
			Writer->WriteValue(TEXT("global_task_count"), EditorData != nullptr ? EditorData->GlobalTasks.Num() : 0);
			Writer->WriteValue(TEXT("enter_condition_count"), Stats.EnterConditionCount);
			Writer->WriteValue(TEXT("task_count"), Stats.TaskCount);
			Writer->WriteValue(TEXT("consideration_count"), Stats.ConsiderationCount);
			Writer->WriteValue(TEXT("transition_count"), Stats.TransitionCount);
			Writer->WriteValue(TEXT("linked_subtree_count"), Stats.LinkedSubtreeCount);
			Writer->WriteValue(TEXT("linked_asset_count"), Stats.LinkedAssetCount);
			Writer->WriteValue(TEXT("max_depth"), Stats.MaxDepth);
			Writer->WriteValue(TEXT("compiled_state_count"), StateTree->GetStates().Num());
			Writer->WriteValue(TEXT("compiled_node_count"), StateTree->GetNodes().Num());
			Writer->WriteValue(TEXT("context_data_count"), StateTree->GetContextDataDescs().Num());
			Writer->WriteValue(TEXT("external_data_count"), StateTree->GetExternalDataDescs().Num());
			Writer->WriteValue(TEXT("binding_count"), EditorData != nullptr ? EditorData->EditorBindings.GetBindings().Num() : static_cast<const FPropertyBindingBindingCollection&>(StateTree->GetPropertyBindings()).GetNumBindings());
			Writer->WriteValue(TEXT("root_parameter_count"), RootParameters != nullptr && RootParameters->GetPropertyBagStruct() != nullptr ? RootParameters->GetPropertyBagStruct()->GetPropertyDescs().Num() : 0);
			Writer->WriteValue(TEXT("global_tasks_completion"), EditorData != nullptr ? GetEnumValueName(EditorData->GlobalTasksCompletion) : FString());
			Writer->WriteValue(TEXT("parameter_data_type"), Schema != nullptr ? GetEnumValueName(Schema->GetGlobalParameterDataType()) : FString());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("schema"));
			Writer->WriteValue(TEXT("class"), Schema != nullptr ? Schema->GetClass()->GetPathName() : FString());
			Writer->WriteValue(TEXT("object_path"), Schema != nullptr ? Schema->GetPathName() : FString());
			Writer->WriteValue(TEXT("scheduled_tick_allowed"), Schema != nullptr ? Schema->IsScheduledTickAllowed() : false);
#if WITH_EDITOR
			Writer->WriteValue(TEXT("allow_enter_conditions"), Schema != nullptr ? Schema->AllowEnterConditions() : false);
			Writer->WriteValue(TEXT("allow_utility_considerations"), Schema != nullptr ? Schema->AllowUtilityConsiderations() : false);
			Writer->WriteValue(TEXT("allow_evaluators"), Schema != nullptr ? Schema->AllowEvaluators() : false);
			Writer->WriteValue(TEXT("allow_multiple_tasks"), Schema != nullptr ? Schema->AllowMultipleTasks() : false);
			Writer->WriteValue(TEXT("allow_global_parameters"), Schema != nullptr ? Schema->AllowGlobalParameters() : false);
			Writer->WriteValue(TEXT("allow_tasks_completion"), Schema != nullptr ? Schema->AllowTasksCompletion() : false);
#endif
			Writer->WriteObjectEnd();

			Writer->WriteIdentifierPrefix(TEXT("parameters"));
			if (RootParameters != nullptr)
			{
				const FGuid RootParametersId = EditorData != nullptr ? EditorData->GetRootParametersGuid() : FGuid();
				WriteInstancedPropertyBagObject(*RootParameters, Writer, 2, EditorData != nullptr ? &RootParametersId : nullptr);
			}
			else
			{
				Writer->WriteNull();
			}

			Writer->WriteArrayStart(TEXT("context_data"));
			for (int32 ContextIndex = 0; ContextIndex < StateTree->GetContextDataDescs().Num(); ++ContextIndex)
			{
				WriteStateTreeExternalDataDescObject(StateTree->GetContextDataDescs()[ContextIndex], ContextIndex, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("external_data"));
			for (int32 ExternalIndex = 0; ExternalIndex < StateTree->GetExternalDataDescs().Num(); ++ExternalIndex)
			{
				WriteStateTreeExternalDataDescObject(StateTree->GetExternalDataDescs()[ExternalIndex], ExternalIndex, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("evaluators"));
			if (EditorData != nullptr)
			{
				for (int32 EvaluatorIndex = 0; EvaluatorIndex < EditorData->Evaluators.Num(); ++EvaluatorIndex)
				{
					WriteStateTreeEditorNodeObject(EditorData->Evaluators[EvaluatorIndex], EditorData, TEXT("Evaluator"), EvaluatorIndex, Writer);
				}
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("global_tasks"));
			if (EditorData != nullptr)
			{
				for (int32 TaskIndex = 0; TaskIndex < EditorData->GlobalTasks.Num(); ++TaskIndex)
				{
					WriteStateTreeEditorNodeObject(EditorData->GlobalTasks[TaskIndex], EditorData, TEXT("GlobalTask"), TaskIndex, Writer);
				}
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("bindings"));
			if (EditorData != nullptr)
			{
				TConstArrayView<FStateTreePropertyPathBinding> Bindings = EditorData->EditorBindings.GetBindings();
				for (int32 BindingIndex = 0; BindingIndex < Bindings.Num(); ++BindingIndex)
				{
					WriteStateTreePropertyBindingObject(Bindings[BindingIndex], BindingIndex, Writer);
				}
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("states"));
			if (EditorData != nullptr)
			{
				for (const TObjectPtr<UStateTreeState>& RootState : EditorData->SubTrees)
				{
					WriteStateTreeStateObject(RootState, EditorData, 0, Writer);
				}
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("runtime_summary"));
			Writer->WriteValue(TEXT("compiled_state_count"), StateTree->GetStates().Num());
			Writer->WriteValue(TEXT("compiled_node_count"), StateTree->GetNodes().Num());
			Writer->WriteValue(TEXT("property_binding_count"), static_cast<const FPropertyBindingBindingCollection&>(StateTree->GetPropertyBindings()).GetNumBindings());
			Writer->WriteValue(TEXT("context_data_count"), StateTree->GetContextDataDescs().Num());
			Writer->WriteValue(TEXT("external_data_count"), StateTree->GetExternalDataDescs().Num());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), StateTree->GetOutermost()->IsDirty());
			Writer->WriteValue(TEXT("has_editor_data"), EditorData != nullptr);
			Writer->WriteValue(TEXT("editor_data_class"), EditorData != nullptr ? EditorData->GetClass()->GetPathName() : FString());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportInputAction(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UInputAction* InputAction = Cast<UInputAction>(Asset);
		if (InputAction == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as an InputAction.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/EnhancedInput.InputAction and that the EnhancedInput plugin is enabled in the editor.");
			return false;
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("object_class"), InputAction->GetClass()->GetPathName());
			Writer->WriteValue(TEXT("object_path"), InputAction->GetPathName());
			Writer->WriteValue(TEXT("action_description"), InputAction->ActionDescription.ToString());
			Writer->WriteValue(TEXT("value_type"), StaticEnum<EInputActionValueType>()->GetNameStringByValue(static_cast<int64>(InputAction->ValueType)));
			Writer->WriteValue(TEXT("accumulation_behavior"), StaticEnum<EInputActionAccumulationBehavior>()->GetNameStringByValue(static_cast<int64>(InputAction->AccumulationBehavior)));
			Writer->WriteValue(TEXT("trigger_when_paused"), InputAction->bTriggerWhenPaused);
			Writer->WriteValue(TEXT("consume_input"), InputAction->bConsumeInput);
			Writer->WriteValue(TEXT("consumes_action_and_axis_mappings"), InputAction->bConsumesActionAndAxisMappings);
			Writer->WriteValue(TEXT("reserve_all_mappings"), InputAction->bReserveAllMappings);
			Writer->WriteValue(TEXT("trigger_count"), InputAction->Triggers.Num());
			Writer->WriteValue(TEXT("modifier_count"), InputAction->Modifiers.Num());
			Writer->WriteValue(TEXT("has_player_mappable_settings"), InputAction->GetPlayerMappableKeySettings() != nullptr);
#if WITH_EDITOR
			Writer->WriteIdentifierPrefix(TEXT("supported_trigger_events"));
			WriteSupportedTriggerEventsObject(InputAction->GetSupportedTriggerEvents(), Writer);
#endif
			Writer->WriteIdentifierPrefix(TEXT("trigger_events_that_consume_legacy_keys"));
			WriteTriggerEventArray(InputAction->TriggerEventsThatConsumeLegacyKeys, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteIdentifierPrefix(TEXT("player_mappable_settings"));
			WritePlayerMappableKeySettingsObject(InputAction->GetPlayerMappableKeySettings(), InputAction, Writer);

			Writer->WriteArrayStart(TEXT("triggers"));
			for (int32 TriggerIndex = 0; TriggerIndex < InputAction->Triggers.Num(); ++TriggerIndex)
			{
				WriteInputTriggerObject(InputAction->Triggers[TriggerIndex], TriggerIndex, InputAction, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("modifiers"));
			for (int32 ModifierIndex = 0; ModifierIndex < InputAction->Modifiers.Num(); ++ModifierIndex)
			{
				WriteInputModifierObject(InputAction->Modifiers[ModifierIndex], ModifierIndex, InputAction, Writer);
			}
			Writer->WriteArrayEnd();

			int32 TriggerPropertyCount = 0;
			for (const TObjectPtr<UInputTrigger>& Trigger : InputAction->Triggers)
			{
				if (Trigger != nullptr)
				{
					TriggerPropertyCount += CountEditableProperties(Trigger->GetClass(), true);
				}
			}

			int32 ModifierPropertyCount = 0;
			for (const TObjectPtr<UInputModifier>& Modifier : InputAction->Modifiers)
			{
				if (Modifier != nullptr)
				{
					ModifierPropertyCount += CountEditableProperties(Modifier->GetClass(), true);
				}
			}

			Writer->WriteObjectStart(TEXT("runtime_summary"));
			Writer->WriteValue(TEXT("trigger_count"), InputAction->Triggers.Num());
			Writer->WriteValue(TEXT("modifier_count"), InputAction->Modifiers.Num());
			Writer->WriteValue(TEXT("trigger_property_count"), TriggerPropertyCount);
			Writer->WriteValue(TEXT("modifier_property_count"), ModifierPropertyCount);
			Writer->WriteValue(TEXT("has_player_mappable_settings"), InputAction->GetPlayerMappableKeySettings() != nullptr);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), InputAction->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportInputMappingContext(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UInputMappingContext* InputMappingContext = Cast<UInputMappingContext>(Asset);
		if (InputMappingContext == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as an InputMappingContext.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/EnhancedInput.InputMappingContext and that the EnhancedInput plugin is enabled in the editor.");
			return false;
		}

		const TArray<FEnhancedActionKeyMapping>& Mappings = InputMappingContext->GetMappings();
		TSet<FString> UniqueActionPaths;
		int32 TotalTriggerCount = 0;
		int32 TotalModifierCount = 0;
		int32 PlayerMappableCount = 0;
		for (const FEnhancedActionKeyMapping& Mapping : Mappings)
		{
			if (Mapping.Action != nullptr)
			{
				UniqueActionPaths.Add(GetStableAssetReference(Mapping.Action));
			}
			TotalTriggerCount += Mapping.Triggers.Num();
			TotalModifierCount += Mapping.Modifiers.Num();
			PlayerMappableCount += Mapping.IsPlayerMappable() ? 1 : 0;
		}

		FUnrealAssistantReflectedWriteContext Context;
		Context.RootAsset = InputMappingContext;

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("object_class"), InputMappingContext->GetClass()->GetPathName());
			Writer->WriteValue(TEXT("object_path"), InputMappingContext->GetPathName());
			Writer->WriteValue(TEXT("context_description"), InputMappingContext->ContextDescription.ToString());
			Writer->WriteValue(TEXT("mapping_count"), Mappings.Num());
			Writer->WriteValue(TEXT("unique_action_count"), UniqueActionPaths.Num());
			Writer->WriteValue(TEXT("registration_tracking_mode"), StaticEnum<EMappingContextRegistrationTrackingMode>()->GetNameStringByValue(static_cast<int64>(InputMappingContext->GetRegistrationTrackingMode())));
			Writer->WriteValue(TEXT("should_filter_by_input_mode"), InputMappingContext->ShouldFilterMappingByInputMode());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("input_mode_filter"));
			Writer->WriteIdentifierPrefix(TEXT("options"));
			WriteNamedReflectedPropertyValue(UInputMappingContext::StaticClass(), InputMappingContext, TEXT("InputModeFilterOptions"), 0, Context, Writer);
			Writer->WriteValue(TEXT("should_filter_by_input_mode"), InputMappingContext->ShouldFilterMappingByInputMode());
			Writer->WriteIdentifierPrefix(TEXT("query_override"));
			WriteNamedReflectedPropertyValue(UInputMappingContext::StaticClass(), InputMappingContext, TEXT("InputModeQueryOverride"), 0, Context, Writer);
			Writer->WriteIdentifierPrefix(TEXT("resolved_query"));
			WriteGameplayTagQueryObject(InputMappingContext->GetInputModeQuery(), Writer);
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("mappings"));
			for (int32 MappingIndex = 0; MappingIndex < Mappings.Num(); ++MappingIndex)
			{
				WriteInputMappingObject(Mappings[MappingIndex], MappingIndex, InputMappingContext, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("runtime_summary"));
			Writer->WriteValue(TEXT("mapping_count"), Mappings.Num());
			Writer->WriteValue(TEXT("unique_action_count"), UniqueActionPaths.Num());
			Writer->WriteValue(TEXT("player_mappable_count"), PlayerMappableCount);
			Writer->WriteValue(TEXT("trigger_count"), TotalTriggerCount);
			Writer->WriteValue(TEXT("modifier_count"), TotalModifierCount);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), InputMappingContext->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportDataAsset(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UDataAsset* DataAsset = Cast<UDataAsset>(Asset);
		if (DataAsset == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a DataAsset.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset inherits from /Script/Engine.DataAsset and that its class can load inside the editor.");
			return false;
		}

		UPrimaryDataAsset* PrimaryDataAsset = Cast<UPrimaryDataAsset>(DataAsset);
		FUnrealAssistantReflectedWriteContext Context;
		Context.RootAsset = DataAsset;

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("object_class"), DataAsset->GetClass()->GetPathName());
			Writer->WriteValue(TEXT("object_path"), DataAsset->GetPathName());
			Writer->WriteValue(TEXT("class_name"), DataAsset->GetClass()->GetName());
			Writer->WriteValue(TEXT("editable_property_count"), CountEditableProperties(DataAsset->GetClass(), true));
			Writer->WriteValue(TEXT("is_primary_data_asset"), PrimaryDataAsset != nullptr);
			Writer->WriteValue(TEXT("is_blueprint_generated_class"), DataAsset->GetClass()->ClassGeneratedBy != nullptr);
			Writer->WriteIdentifierPrefix(TEXT("class_hierarchy"));
			WriteClassHierarchyArray(DataAsset->GetClass(), Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("primary_asset"));
			Writer->WriteValue(TEXT("has_primary_asset_id"), PrimaryDataAsset != nullptr);
			Writer->WriteIdentifierPrefix(TEXT("id"));
			if (PrimaryDataAsset != nullptr)
			{
				WritePrimaryAssetIdObject(PrimaryDataAsset->GetPrimaryAssetId(), Writer);
			}
			else
			{
				Writer->WriteNull();
			}
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("properties"));
			WriteEditablePropertiesArray(DataAsset->GetClass(), DataAsset, true, 0, Context, Writer);
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), DataAsset->GetOutermost()->IsDirty());
			Writer->WriteValue(TEXT("package_name"), DataAsset->GetOutermost()->GetName());
			Writer->WriteValue(TEXT("class_generated_by"), GetPathNameSafe(DataAsset->GetClass()->ClassGeneratedBy));
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportMaterialFunction(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UMaterialFunction* MaterialFunction = Cast<UMaterialFunction>(Asset);
		if (MaterialFunction == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a MaterialFunction.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.MaterialFunction, /Script/Engine.MaterialFunctionMaterialLayer, or /Script/Engine.MaterialFunctionMaterialLayerBlend and that it can load inside the editor.");
			return false;
		}

		TArray<FString> LibraryCategories;
		LibraryCategories.Reserve(MaterialFunction->LibraryCategoriesText.Num());
		for (const FText& Category : MaterialFunction->LibraryCategoriesText)
		{
			LibraryCategories.Add(Category.ToString());
		}

		TArray<FString> ReferencedTextures;
		TArray<FString> DependentFunctions;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> ScalarParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> VectorParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> DoubleVectorParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> TextureParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> TextureCollectionParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> RuntimeVirtualTextureParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> SparseVolumeTextureParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> FontParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> StaticSwitchParameters;
		TArray<FUnrealAssistantMaterialFunctionParameterExport> StaticComponentMaskParameters;
		TArray<const UMaterialExpression*> Expressions;
		TArray<const UMaterialExpressionComment*> Comments;
		TMap<const UMaterialExpression*, FString> ExpressionIds;
		TArray<const UMaterialExpressionFunctionInput*> InterfaceInputs;
		TArray<const UMaterialExpressionFunctionOutput*> InterfaceOutputs;
		const UMaterialFunctionEditorOnlyData* MaterialFunctionEditorData = MaterialFunction->GetEditorOnlyData();
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectMaterialFunctionReferences(MaterialFunction, DependentFunctions);

			if (MaterialFunctionEditorData != nullptr)
			{
				const TConstArrayView<TObjectPtr<UMaterialExpression>> RawExpressions = MaterialFunction->GetExpressions();
				Expressions.Reserve(RawExpressions.Num());
				for (const TObjectPtr<UMaterialExpression>& Expression : RawExpressions)
				{
					if (Expression == nullptr)
					{
						continue;
					}

					Expressions.Add(Expression);
					ExpressionIds.Add(Expression, GetMaterialExpressionId(Expression));
				}

				const TConstArrayView<TObjectPtr<UMaterialExpressionComment>> RawComments = MaterialFunction->GetEditorComments();
				Comments.Reserve(RawComments.Num());
				for (const TObjectPtr<UMaterialExpressionComment>& Comment : RawComments)
				{
					if (Comment == nullptr)
					{
						continue;
					}

					Comments.Add(Comment);
					ExpressionIds.Add(Comment, GetMaterialExpressionId(Comment));
				}

				Algo::Sort(Expressions, [&ExpressionIds](const UMaterialExpression* Left, const UMaterialExpression* Right)
				{
					return ExpressionIds.FindRef(Left) < ExpressionIds.FindRef(Right);
				});
				Algo::Sort(Comments, [&ExpressionIds](const UMaterialExpressionComment* Left, const UMaterialExpressionComment* Right)
				{
					return ExpressionIds.FindRef(Left) < ExpressionIds.FindRef(Right);
				});

				CollectMaterialExpressionTextureReferences(Expressions, ReferencedTextures);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::Scalar, ScalarParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::Vector, VectorParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::DoubleVector, DoubleVectorParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::Texture, TextureParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::TextureCollection, TextureCollectionParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::RuntimeVirtualTexture, RuntimeVirtualTextureParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::SparseVolumeTexture, SparseVolumeTextureParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::Font, FontParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::StaticSwitch, StaticSwitchParameters);
				CollectMaterialFunctionParameters(Expressions, ExpressionIds, EMaterialParameterType::StaticComponentMask, StaticComponentMaskParameters);
				CollectMaterialFunctionInterfaceNodes(Expressions, InterfaceInputs, InterfaceOutputs);
			}
		}

		const int32 ParameterCount =
			ScalarParameters.Num()
			+ VectorParameters.Num()
			+ DoubleVectorParameters.Num()
			+ TextureParameters.Num()
			+ TextureCollectionParameters.Num()
			+ RuntimeVirtualTextureParameters.Num()
			+ SparseVolumeTextureParameters.Num()
			+ FontParameters.Num()
			+ StaticSwitchParameters.Num()
			+ StaticComponentMaskParameters.Num();

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("function_usage"), GetEnumValueName(MaterialFunction->GetMaterialFunctionUsage()));
		Writer->WriteValue(TEXT("expression_count"), Expressions.Num());
		Writer->WriteValue(TEXT("comment_count"), Comments.Num());
		Writer->WriteValue(TEXT("parameter_count"), ParameterCount);
		Writer->WriteValue(TEXT("input_count"), InterfaceInputs.Num());
		Writer->WriteValue(TEXT("output_count"), InterfaceOutputs.Num());
		Writer->WriteValue(TEXT("dependent_function_count"), DependentFunctions.Num());
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("description"), MaterialFunction->Description);
			Writer->WriteValue(TEXT("user_exposed_caption"), MaterialFunction->GetUserExposedCaption());
			Writer->WriteValue(TEXT("expose_to_library"), MaterialFunction->bExposeToLibrary);
			Writer->WriteValue(TEXT("enable_new_hlsl_generator"), MaterialFunction->bEnableNewHLSLGenerator);
			Writer->WriteValue(TEXT("state_id"), GetGuidString(MaterialFunction->StateId));
			Writer->WriteValue(TEXT("material_function_usage"), GetEnumValueName(MaterialFunction->GetMaterialFunctionUsage()));
			Writer->WriteValue(TEXT("preview_blend_mode"), GetBlendModeName(MaterialFunction->PreviewBlendMode));
			Writer->WriteValue(TEXT("preview_material_domain"), GetEnumValueName(static_cast<EMaterialDomain>(MaterialFunction->PreviewMaterialDomain)));
			WriteMaterialValueTypeMaskObject(TEXT("combined_input_types"), static_cast<uint64>(MaterialFunction->CombinedInputTypes), Writer);
			WriteMaterialValueTypeMaskObject(TEXT("combined_output_types"), static_cast<uint64>(MaterialFunction->CombinedOutputTypes), Writer);
			WriteStringArrayField(TEXT("library_categories"), LibraryCategories, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("dependencies"));
			WriteStringArrayField(TEXT("referenced_textures"), ReferencedTextures, Writer);
			WriteStringArrayField(TEXT("dependent_functions"), DependentFunctions, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("parameters"));
			WriteMaterialFunctionParameterArrayField(TEXT("scalar"), EMaterialParameterType::Scalar, ScalarParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("vector"), EMaterialParameterType::Vector, VectorParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("double_vector"), EMaterialParameterType::DoubleVector, DoubleVectorParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("texture"), EMaterialParameterType::Texture, TextureParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("texture_collection"), EMaterialParameterType::TextureCollection, TextureCollectionParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("runtime_virtual_texture"), EMaterialParameterType::RuntimeVirtualTexture, RuntimeVirtualTextureParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("sparse_volume_texture"), EMaterialParameterType::SparseVolumeTexture, SparseVolumeTextureParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("font"), EMaterialParameterType::Font, FontParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("static_switch"), EMaterialParameterType::StaticSwitch, StaticSwitchParameters, Writer);
			WriteMaterialFunctionParameterArrayField(TEXT("static_component_mask"), EMaterialParameterType::StaticComponentMask, StaticComponentMaskParameters, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("interface"));
			Writer->WriteArrayStart(TEXT("inputs"));
			for (const UMaterialExpressionFunctionInput* Input : InterfaceInputs)
			{
				WriteMaterialFunctionInterfaceInput(Input, ExpressionIds, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("outputs"));
			for (const UMaterialExpressionFunctionOutput* Output : InterfaceOutputs)
			{
				WriteMaterialFunctionInterfaceOutput(Output, ExpressionIds, Writer);
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("graph"));
			Writer->WriteArrayStart(TEXT("expressions"));
			for (const UMaterialExpression* Expression : Expressions)
			{
				WriteMaterialExpressionNode(Expression, ExpressionIds, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("comments"));
			for (const UMaterialExpressionComment* Comment : Comments)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("id"), ExpressionIds.FindRef(Comment));
				Writer->WriteValue(TEXT("object_name"), Comment->GetName());
				Writer->WriteValue(TEXT("object_path"), Comment->GetPathName());
				Writer->WriteValue(TEXT("guid"), GetGuidString(Comment->MaterialExpressionGuid));
				Writer->WriteValue(TEXT("text"), Comment->Text);
				Writer->WriteValue(TEXT("editor_x"), Comment->MaterialExpressionEditorX);
				Writer->WriteValue(TEXT("editor_y"), Comment->MaterialExpressionEditorY);
				Writer->WriteValue(TEXT("size_x"), Comment->SizeX);
				Writer->WriteValue(TEXT("size_y"), Comment->SizeY);
				Writer->WriteIdentifierPrefix(TEXT("color"));
				WriteLinearColorObject(Comment->CommentColor, Writer);
				Writer->WriteValue(TEXT("font_size"), Comment->FontSize);
				Writer->WriteValue(TEXT("show_bubble_when_zoomed"), Comment->bCommentBubbleVisible_InDetailsPanel);
				Writer->WriteValue(TEXT("color_bubble"), Comment->bColorCommentBubble);
				Writer->WriteValue(TEXT("group_mode"), Comment->bGroupMode);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), MaterialFunction->GetOutermost()->IsDirty());
			Writer->WriteValue(TEXT("has_editor_only_data"), MaterialFunctionEditorData != nullptr);
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportMaterialParameterCollection(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UMaterialParameterCollection* Collection = Cast<UMaterialParameterCollection>(Asset);
		if (Collection == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a MaterialParameterCollection.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.MaterialParameterCollection and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantCollectionScalarParameterExport> ScalarParameters;
		TArray<FUnrealAssistantCollectionVectorParameterExport> VectorParameters;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			ScalarParameters.Reserve(Collection->ScalarParameters.Num());
			for (int32 ParameterIndex = 0; ParameterIndex < Collection->ScalarParameters.Num(); ++ParameterIndex)
			{
				const FCollectionScalarParameter& Parameter = Collection->ScalarParameters[ParameterIndex];
				int32 VectorIndex = INDEX_NONE;
				int32 ComponentIndex = INDEX_NONE;
				Collection->GetParameterIndex(Parameter.Id, VectorIndex, ComponentIndex);
				ScalarParameters.Add({
					ParameterIndex,
					VectorIndex,
					ComponentIndex,
					Parameter.ParameterName.ToString(),
					GetGuidString(Parameter.Id),
					Parameter.DefaultValue
				});
			}

			VectorParameters.Reserve(Collection->VectorParameters.Num());
			for (int32 ParameterIndex = 0; ParameterIndex < Collection->VectorParameters.Num(); ++ParameterIndex)
			{
				const FCollectionVectorParameter& Parameter = Collection->VectorParameters[ParameterIndex];
				int32 VectorIndex = INDEX_NONE;
				int32 ComponentIndex = INDEX_NONE;
				Collection->GetParameterIndex(Parameter.Id, VectorIndex, ComponentIndex);
				VectorParameters.Add({
					ParameterIndex,
					VectorIndex,
					ComponentIndex,
					Parameter.ParameterName.ToString(),
					GetGuidString(Parameter.Id),
					Parameter.DefaultValue
				});
			}
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("scalar_parameter_count"), Collection->ScalarParameters.Num());
		Writer->WriteValue(TEXT("vector_parameter_count"), Collection->VectorParameters.Num());
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("state_id"), GetGuidString(Collection->StateId));
			Writer->WriteValue(TEXT("total_parameter_count"), Collection->ScalarParameters.Num() + Collection->VectorParameters.Num());
			Writer->WriteValue(TEXT("total_vector_storage"), Collection->GetTotalVectorStorage());
			Writer->WriteValue(TEXT("has_valid_uniform_buffer_struct"), Collection->HasValidUniformBufferStruct());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("parameters"));
			WriteCollectionScalarParameterArrayField(TEXT("scalar"), ScalarParameters, Writer);
			WriteCollectionVectorParameterArrayField(TEXT("vector"), VectorParameters, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), Collection->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportMaterial(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UMaterial* Material = Cast<UMaterial>(Asset);
		if (Material == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a Material.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.Material and that it can load inside the editor.");
			return false;
		}

		TArray<FString> ReferencedTextures;
		TArray<FString> DependentFunctions;
		TArray<FString> RenderTracePhysicalMaterials;
		TArray<FUnrealAssistantMaterialParameterExport> ScalarParameters;
		TArray<FUnrealAssistantMaterialParameterExport> VectorParameters;
		TArray<FUnrealAssistantMaterialParameterExport> DoubleVectorParameters;
		TArray<FUnrealAssistantMaterialParameterExport> TextureParameters;
		TArray<FUnrealAssistantMaterialParameterExport> TextureCollectionParameters;
		TArray<FUnrealAssistantMaterialParameterExport> RuntimeVirtualTextureParameters;
		TArray<FUnrealAssistantMaterialParameterExport> SparseVolumeTextureParameters;
		TArray<FUnrealAssistantMaterialParameterExport> FontParameters;
		TArray<FUnrealAssistantMaterialParameterExport> StaticSwitchParameters;
		TArray<FUnrealAssistantMaterialParameterExport> StaticComponentMaskParameters;
		TArray<FUnrealAssistantMaterialParameterGroupExport> ParameterGroups;
		TArray<const UMaterialExpression*> Expressions;
		TArray<const UMaterialExpressionComment*> Comments;
		TMap<const UMaterialExpression*, FString> ExpressionIds;
		const UMaterialEditorOnlyData* MaterialEditorData = Material->GetEditorOnlyData();
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectMaterialTextureReferences(Material, ReferencedTextures);
			CollectMaterialFunctionReferences(Material, DependentFunctions);

			RenderTracePhysicalMaterials.Reserve(Material->RenderTracePhysicalMaterialOutputs.Num());
			for (const TObjectPtr<UPhysicalMaterial>& PhysicalMaterial : Material->RenderTracePhysicalMaterialOutputs)
			{
				if (PhysicalMaterial != nullptr)
				{
					RenderTracePhysicalMaterials.Add(GetStableAssetReference(PhysicalMaterial));
				}
			}
			Algo::Sort(RenderTracePhysicalMaterials);

			CollectMaterialParameters(Material, EMaterialParameterType::Scalar, ScalarParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::Vector, VectorParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::DoubleVector, DoubleVectorParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::Texture, TextureParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::TextureCollection, TextureCollectionParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::RuntimeVirtualTexture, RuntimeVirtualTextureParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::SparseVolumeTexture, SparseVolumeTextureParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::Font, FontParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::StaticSwitch, StaticSwitchParameters);
			CollectMaterialParameters(Material, EMaterialParameterType::StaticComponentMask, StaticComponentMaskParameters);

			CollectMaterialParameterGroups(MaterialEditorData, ParameterGroups);

			if (MaterialEditorData != nullptr)
			{
				Expressions.Reserve(MaterialEditorData->ExpressionCollection.Expressions.Num());
				for (const TObjectPtr<UMaterialExpression>& Expression : MaterialEditorData->ExpressionCollection.Expressions)
				{
					if (Expression == nullptr)
					{
						continue;
					}

					Expressions.Add(Expression);
					ExpressionIds.Add(Expression, GetMaterialExpressionId(Expression));
				}

				Comments.Reserve(MaterialEditorData->ExpressionCollection.EditorComments.Num());
				for (const TObjectPtr<UMaterialExpressionComment>& Comment : MaterialEditorData->ExpressionCollection.EditorComments)
				{
					if (Comment == nullptr)
					{
						continue;
					}

					Comments.Add(Comment);
					ExpressionIds.Add(Comment, GetMaterialExpressionId(Comment));
				}

				Algo::Sort(Expressions, [&ExpressionIds](const UMaterialExpression* Left, const UMaterialExpression* Right)
				{
					return ExpressionIds.FindRef(Left) < ExpressionIds.FindRef(Right);
				});
				Algo::Sort(Comments, [&ExpressionIds](const UMaterialExpressionComment* Left, const UMaterialExpressionComment* Right)
				{
					return ExpressionIds.FindRef(Left) < ExpressionIds.FindRef(Right);
				});
			}
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("expression_count"), Expressions.Num());
		Writer->WriteValue(TEXT("comment_count"), Comments.Num());
		Writer->WriteValue(TEXT("dependent_function_count"), DependentFunctions.Num());
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("blend_mode"), GetBlendModeName(Material->GetBlendMode()));
			Writer->WriteValue(TEXT("material_domain"), GetEnumValueName(static_cast<EMaterialDomain>(Material->MaterialDomain)));
			Writer->WriteValue(TEXT("material_decal_response"), GetEnumValueName(static_cast<EMaterialDecalResponse>(Material->MaterialDecalResponse)));
			Writer->WriteValue(TEXT("translucency_pass"), GetEnumValueName(static_cast<EMaterialTranslucencyPass>(Material->TranslucencyPass)));
			Writer->WriteValue(TEXT("translucency_lighting_mode"), GetEnumValueName(static_cast<ETranslucencyLightingMode>(Material->TranslucencyLightingMode)));
			Writer->WriteValue(TEXT("two_sided"), Material->IsTwoSided());
			Writer->WriteValue(TEXT("is_thin_surface"), Material->bIsThinSurface);
			Writer->WriteValue(TEXT("uses_material_attributes"), Material->bUseMaterialAttributes);
			Writer->WriteValue(TEXT("cast_dynamic_shadow_as_masked"), Material->bCastDynamicShadowAsMasked);
			Writer->WriteValue(TEXT("dithered_lod_transition"), Material->DitheredLODTransition);
			Writer->WriteValue(TEXT("dither_opacity_mask"), Material->DitherOpacityMask);
			Writer->WriteValue(TEXT("allow_negative_emissive_color"), Material->bAllowNegativeEmissiveColor);
			Writer->WriteValue(TEXT("has_pixel_animation"), Material->bHasPixelAnimation);
			Writer->WriteValue(TEXT("enable_tessellation"), Material->bEnableTessellation);
			Writer->WriteValue(TEXT("enable_displacement_fade"), Material->bEnableDisplacementFade);
			Writer->WriteValue(TEXT("num_customized_uvs"), Material->NumCustomizedUVs);
			Writer->WriteValue(TEXT("tangent_space_normal"), Material->bTangentSpaceNormal);
			Writer->WriteValue(TEXT("responsive_aa"), Material->bEnableResponsiveAA);
			Writer->WriteValue(TEXT("screen_space_reflections"), Material->bScreenSpaceReflections);
			Writer->WriteValue(TEXT("contact_shadows"), Material->bContactShadows);
			Writer->WriteValue(TEXT("disable_depth_test"), Material->bDisableDepthTest);
			Writer->WriteValue(TEXT("write_only_alpha"), Material->bWriteOnlyAlpha);
			Writer->WriteValue(TEXT("generate_spherical_particle_normals"), Material->bGenerateSphericalParticleNormals);
			Writer->WriteValue(TEXT("opacity_mask_clip_value"), Material->GetOpacityMaskClipValue());
			Writer->WriteValue(TEXT("used_shading_models"), GetShadingModelFieldString(Material->GetShadingModels()));
			Writer->WriteObjectEnd();

			WriteMaterialUsageObject(Material, Writer);

			Writer->WriteObjectStart(TEXT("dependencies"));
			Writer->WriteValue(TEXT("physical_material"), GetStableAssetReference(Material->PhysMaterial.Get()));
			Writer->WriteValue(TEXT("physical_material_mask"), GetStableAssetReference(Material->PhysMaterialMask.Get()));
			WriteStringArrayField(TEXT("render_trace_physical_material_outputs"), RenderTracePhysicalMaterials, Writer);
			WriteStringArrayField(TEXT("referenced_textures"), ReferencedTextures, Writer);
			WriteStringArrayField(TEXT("dependent_functions"), DependentFunctions, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("parameters"));
			Writer->WriteArrayStart(TEXT("group_sorting"));
			for (const FUnrealAssistantMaterialParameterGroupExport& Group : ParameterGroups)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Group.Name);
				Writer->WriteValue(TEXT("sort_priority"), Group.SortPriority);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			WriteMaterialParameterArrayField(TEXT("scalar"), EMaterialParameterType::Scalar, ScalarParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("vector"), EMaterialParameterType::Vector, VectorParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("double_vector"), EMaterialParameterType::DoubleVector, DoubleVectorParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("texture"), EMaterialParameterType::Texture, TextureParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("texture_collection"), EMaterialParameterType::TextureCollection, TextureCollectionParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("runtime_virtual_texture"), EMaterialParameterType::RuntimeVirtualTexture, RuntimeVirtualTextureParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("sparse_volume_texture"), EMaterialParameterType::SparseVolumeTexture, SparseVolumeTextureParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("font"), EMaterialParameterType::Font, FontParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("static_switch"), EMaterialParameterType::StaticSwitch, StaticSwitchParameters, Writer);
			WriteMaterialParameterArrayField(TEXT("static_component_mask"), EMaterialParameterType::StaticComponentMask, StaticComponentMaskParameters, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("graph"));
			Writer->WriteArrayStart(TEXT("root_inputs"));
			if (MaterialEditorData != nullptr)
			{
				WriteMaterialRootInput(TEXT("base_color"), TEXT("Float3"), MaterialEditorData->BaseColor, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("metallic"), TEXT("Float"), MaterialEditorData->Metallic, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("specular"), TEXT("Float"), MaterialEditorData->Specular, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("roughness"), TEXT("Float"), MaterialEditorData->Roughness, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("anisotropy"), TEXT("Float"), MaterialEditorData->Anisotropy, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("normal"), TEXT("Float3"), MaterialEditorData->Normal, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("tangent"), TEXT("Float3"), MaterialEditorData->Tangent, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("emissive_color"), TEXT("Float3"), MaterialEditorData->EmissiveColor, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("opacity"), TEXT("Float"), MaterialEditorData->Opacity, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("opacity_mask"), TEXT("Float"), MaterialEditorData->OpacityMask, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("world_position_offset"), TEXT("Float3"), MaterialEditorData->WorldPositionOffset, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("displacement"), TEXT("Float"), MaterialEditorData->Displacement, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("subsurface_color"), TEXT("Float3"), MaterialEditorData->SubsurfaceColor, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("clear_coat"), TEXT("Float"), MaterialEditorData->ClearCoat, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("clear_coat_roughness"), TEXT("Float"), MaterialEditorData->ClearCoatRoughness, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("ambient_occlusion"), TEXT("Float"), MaterialEditorData->AmbientOcclusion, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("refraction"), TEXT("Float"), MaterialEditorData->Refraction, ExpressionIds, Writer);
				for (int32 CustomizedUVIndex = 0; CustomizedUVIndex < UE_ARRAY_COUNT(MaterialEditorData->CustomizedUVs); ++CustomizedUVIndex)
				{
					WriteMaterialRootInput(*FString::Printf(TEXT("customized_uv_%d"), CustomizedUVIndex), TEXT("Float2"), MaterialEditorData->CustomizedUVs[CustomizedUVIndex], ExpressionIds, Writer);
				}
				WriteMaterialRootInput(TEXT("material_attributes"), TEXT("MaterialAttributes"), MaterialEditorData->MaterialAttributes, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("pixel_depth_offset"), TEXT("Float"), MaterialEditorData->PixelDepthOffset, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("shading_model"), TEXT("ShadingModel"), MaterialEditorData->ShadingModelFromMaterialExpression, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("surface_thickness"), TEXT("Float"), MaterialEditorData->SurfaceThickness, ExpressionIds, Writer);
				WriteMaterialRootInput(TEXT("front_material"), TEXT("Substrate"), MaterialEditorData->FrontMaterial, ExpressionIds, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("expressions"));
			for (const UMaterialExpression* Expression : Expressions)
			{
				WriteMaterialExpressionNode(Expression, ExpressionIds, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("comments"));
			for (const UMaterialExpressionComment* Comment : Comments)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("id"), ExpressionIds.FindRef(Comment));
				Writer->WriteValue(TEXT("object_name"), Comment->GetName());
				Writer->WriteValue(TEXT("object_path"), Comment->GetPathName());
				Writer->WriteValue(TEXT("guid"), GetGuidString(Comment->MaterialExpressionGuid));
				Writer->WriteValue(TEXT("text"), Comment->Text);
				Writer->WriteValue(TEXT("editor_x"), Comment->MaterialExpressionEditorX);
				Writer->WriteValue(TEXT("editor_y"), Comment->MaterialExpressionEditorY);
				Writer->WriteValue(TEXT("size_x"), Comment->SizeX);
				Writer->WriteValue(TEXT("size_y"), Comment->SizeY);
				Writer->WriteIdentifierPrefix(TEXT("color"));
				WriteLinearColorObject(Comment->CommentColor, Writer);
				Writer->WriteValue(TEXT("font_size"), Comment->FontSize);
				Writer->WriteValue(TEXT("show_bubble_when_zoomed"), Comment->bCommentBubbleVisible_InDetailsPanel);
				Writer->WriteValue(TEXT("color_bubble"), Comment->bColorCommentBubble);
				Writer->WriteValue(TEXT("group_mode"), Comment->bGroupMode);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), Material->GetOutermost()->IsDirty());
			Writer->WriteValue(TEXT("has_editor_only_data"), MaterialEditorData != nullptr);
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportMaterialInstance(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UMaterialInstance* MaterialInstance = Cast<UMaterialInstance>(Asset);
		if (MaterialInstance == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a MaterialInstance.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.MaterialInstanceConstant and that it can load inside the editor.");
			return false;
		}

		TArray<FString> ReferencedTextures;
		TArray<FUnrealAssistantScalarParameterExport> ScalarParameters;
		TArray<FUnrealAssistantVectorParameterExport> VectorParameters;
		TArray<FUnrealAssistantTextureParameterExport> TextureParameters;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectMaterialTextureReferences(MaterialInstance, ReferencedTextures);

			ScalarParameters.Reserve(MaterialInstance->ScalarParameterValues.Num());
			for (const FScalarParameterValue& Parameter : MaterialInstance->ScalarParameterValues)
			{
				ScalarParameters.Add({
					Parameter.ParameterInfo.Name.ToString(),
					Parameter.ParameterValue
				});
			}
			Algo::Sort(ScalarParameters, [](const FUnrealAssistantScalarParameterExport& Left, const FUnrealAssistantScalarParameterExport& Right)
			{
				return Left.Name < Right.Name;
			});

			VectorParameters.Reserve(MaterialInstance->VectorParameterValues.Num());
			for (const FVectorParameterValue& Parameter : MaterialInstance->VectorParameterValues)
			{
				FUnrealAssistantVectorParameterExport Export;
				Export.Name = Parameter.ParameterInfo.Name.ToString();
				Export.Value = Parameter.ParameterValue;
				VectorParameters.Add(MoveTemp(Export));
			}
			Algo::Sort(VectorParameters, [](const FUnrealAssistantVectorParameterExport& Left, const FUnrealAssistantVectorParameterExport& Right)
			{
				return Left.Name < Right.Name;
			});

			TextureParameters.Reserve(MaterialInstance->TextureParameterValues.Num());
			for (const FTextureParameterValue& Parameter : MaterialInstance->TextureParameterValues)
			{
				TextureParameters.Add({
					Parameter.ParameterInfo.Name.ToString(),
					GetStableAssetReference(Parameter.ParameterValue)
				});
			}
			Algo::Sort(TextureParameters, [](const FUnrealAssistantTextureParameterExport& Left, const FUnrealAssistantTextureParameterExport& Right)
			{
				return Left.Name < Right.Name;
			});
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			const FMaterialInstanceBasePropertyOverrides& BaseOverrides = MaterialInstance->BasePropertyOverrides;

			Writer->WriteObjectStart(TEXT("parent"));
			Writer->WriteValue(TEXT("asset_path"), GetStableAssetReference(MaterialInstance->Parent));
			Writer->WriteValue(TEXT("class"), MaterialInstance->Parent != nullptr ? MaterialInstance->Parent->GetClass()->GetPathName() : FString());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("blend_mode"), GetBlendModeName(MaterialInstance->GetBlendMode()));
			Writer->WriteValue(TEXT("two_sided"), MaterialInstance->IsTwoSided());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("base_property_overrides"));
			Writer->WriteValue(TEXT("override_blend_mode"), BaseOverrides.bOverride_BlendMode != 0);
			if (BaseOverrides.bOverride_BlendMode)
			{
				Writer->WriteValue(TEXT("blend_mode"), GetBlendModeName(BaseOverrides.BlendMode));
			}

			Writer->WriteValue(TEXT("override_shading_model"), BaseOverrides.bOverride_ShadingModel != 0);
			if (BaseOverrides.bOverride_ShadingModel)
			{
				Writer->WriteValue(TEXT("shading_model"), GetEnumValueName(static_cast<EMaterialShadingModel>(BaseOverrides.ShadingModel)));
			}

			Writer->WriteValue(TEXT("override_opacity_mask_clip_value"), BaseOverrides.bOverride_OpacityMaskClipValue != 0);
			if (BaseOverrides.bOverride_OpacityMaskClipValue)
			{
				Writer->WriteValue(TEXT("opacity_mask_clip_value"), BaseOverrides.OpacityMaskClipValue);
			}

			Writer->WriteValue(TEXT("override_two_sided"), BaseOverrides.bOverride_TwoSided != 0);
			if (BaseOverrides.bOverride_TwoSided)
			{
				Writer->WriteValue(TEXT("two_sided"), BaseOverrides.TwoSided != 0);
			}

			Writer->WriteValue(TEXT("override_dithered_lod_transition"), BaseOverrides.bOverride_DitheredLODTransition != 0);
			if (BaseOverrides.bOverride_DitheredLODTransition)
			{
				Writer->WriteValue(TEXT("dithered_lod_transition"), BaseOverrides.DitheredLODTransition != 0);
			}

			Writer->WriteValue(TEXT("override_cast_dynamic_shadow_as_masked"), BaseOverrides.bOverride_CastDynamicShadowAsMasked != 0);
			if (BaseOverrides.bOverride_CastDynamicShadowAsMasked)
			{
				Writer->WriteValue(TEXT("cast_dynamic_shadow_as_masked"), BaseOverrides.bCastDynamicShadowAsMasked != 0);
			}

			Writer->WriteValue(TEXT("override_is_thin_surface"), BaseOverrides.bOverride_bIsThinSurface != 0);
			if (BaseOverrides.bOverride_bIsThinSurface)
			{
				Writer->WriteValue(TEXT("is_thin_surface"), BaseOverrides.bIsThinSurface != 0);
			}

			Writer->WriteValue(TEXT("override_output_translucent_velocity"), BaseOverrides.bOverride_OutputTranslucentVelocity != 0);
			if (BaseOverrides.bOverride_OutputTranslucentVelocity)
			{
				Writer->WriteValue(TEXT("output_translucent_velocity"), BaseOverrides.bOutputTranslucentVelocity != 0);
			}

			Writer->WriteValue(TEXT("override_has_pixel_animation"), BaseOverrides.bOverride_bHasPixelAnimation != 0);
			if (BaseOverrides.bOverride_bHasPixelAnimation)
			{
				Writer->WriteValue(TEXT("has_pixel_animation"), BaseOverrides.bHasPixelAnimation != 0);
			}

			Writer->WriteValue(TEXT("override_enable_tessellation"), BaseOverrides.bOverride_bEnableTessellation != 0);
			if (BaseOverrides.bOverride_bEnableTessellation)
			{
				Writer->WriteValue(TEXT("enable_tessellation"), BaseOverrides.bEnableTessellation != 0);
			}

			Writer->WriteValue(TEXT("override_displacement_scaling"), BaseOverrides.bOverride_DisplacementScaling != 0);
			if (BaseOverrides.bOverride_DisplacementScaling)
			{
				Writer->WriteObjectStart(TEXT("displacement_scaling"));
				Writer->WriteValue(TEXT("magnitude"), BaseOverrides.DisplacementScaling.Magnitude);
				Writer->WriteValue(TEXT("center"), BaseOverrides.DisplacementScaling.Center);
				Writer->WriteObjectEnd();
			}

			Writer->WriteValue(TEXT("override_enable_displacement_fade"), BaseOverrides.bOverride_bEnableDisplacementFade != 0);
			if (BaseOverrides.bOverride_bEnableDisplacementFade)
			{
				Writer->WriteValue(TEXT("enable_displacement_fade"), BaseOverrides.bEnableDisplacementFade != 0);
			}

			Writer->WriteValue(TEXT("override_displacement_fade_range"), BaseOverrides.bOverride_DisplacementFadeRange != 0);
			if (BaseOverrides.bOverride_DisplacementFadeRange)
			{
				Writer->WriteObjectStart(TEXT("displacement_fade_range"));
				Writer->WriteValue(TEXT("start_size_pixels"), BaseOverrides.DisplacementFadeRange.StartSizePixels);
				Writer->WriteValue(TEXT("end_size_pixels"), BaseOverrides.DisplacementFadeRange.EndSizePixels);
				Writer->WriteObjectEnd();
			}

			Writer->WriteValue(TEXT("override_max_world_position_offset_displacement"), BaseOverrides.bOverride_MaxWorldPositionOffsetDisplacement != 0);
			if (BaseOverrides.bOverride_MaxWorldPositionOffsetDisplacement)
			{
				Writer->WriteValue(TEXT("max_world_position_offset_displacement"), BaseOverrides.MaxWorldPositionOffsetDisplacement);
			}

			Writer->WriteValue(TEXT("override_compatible_with_lumen_card_sharing"), BaseOverrides.bOverride_CompatibleWithLumenCardSharing != 0);
			if (BaseOverrides.bOverride_CompatibleWithLumenCardSharing)
			{
				Writer->WriteValue(TEXT("compatible_with_lumen_card_sharing"), BaseOverrides.bCompatibleWithLumenCardSharing != 0);
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("parameter_overrides"));

			Writer->WriteObjectStart(TEXT("scalar"));
			for (const FUnrealAssistantScalarParameterExport& Parameter : ScalarParameters)
			{
				Writer->WriteObjectStart(Parameter.Name);
				Writer->WriteValue(TEXT("value"), Parameter.Value);
				Writer->WriteObjectEnd();
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("vector"));
			for (const FUnrealAssistantVectorParameterExport& Parameter : VectorParameters)
			{
				Writer->WriteObjectStart(Parameter.Name);
				Writer->WriteIdentifierPrefix(TEXT("value"));
				WriteLinearColorObject(Parameter.Value, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("texture"));
			for (const FUnrealAssistantTextureParameterExport& Parameter : TextureParameters)
			{
				Writer->WriteObjectStart(Parameter.Name);
				Writer->WriteValue(TEXT("value"), Parameter.Value);
				Writer->WriteObjectEnd();
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectEnd();

			WriteStringArrayField(TEXT("referenced_textures"), ReferencedTextures, Writer);
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportStaticMesh(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UStaticMesh* StaticMesh = Cast<UStaticMesh>(Asset);
		if (StaticMesh == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a StaticMesh.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.StaticMesh and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantMeshMaterialSlotExport> MaterialSlots;
		TArray<FUnrealAssistantStaticMeshSocketExport> Sockets;
		TArray<FUnrealAssistantStaticMeshLodExport> Lods;
		FUnrealAssistantStaticMeshCollisionExport Collision;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectStaticMeshMaterialSlots(StaticMesh, MaterialSlots);
			CollectStaticMeshSockets(StaticMesh, Sockets);
			CollectStaticMeshLods(StaticMesh, Lods);
			CollectStaticMeshCollision(StaticMesh, Collision);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("lod_count"), StaticMesh->GetNumLODs());
			Writer->WriteValue(TEXT("material_slot_count"), StaticMesh->GetStaticMaterials().Num());
			Writer->WriteValue(TEXT("socket_count"), Sockets.Num());
			Writer->WriteValue(TEXT("light_map_resolution"), StaticMesh->GetLightMapResolution());
			Writer->WriteValue(TEXT("light_map_coordinate_index"), StaticMesh->GetLightMapCoordinateIndex());
			Writer->WriteValue(TEXT("nanite_enabled"), StaticMesh->IsNaniteEnabled());
			Writer->WriteObjectEnd();

			Writer->WriteIdentifierPrefix(TEXT("bounds"));
			WriteBoundsObject(StaticMesh->GetBounds(), Writer);

			Writer->WriteArrayStart(TEXT("lods"));
			for (const FUnrealAssistantStaticMeshLodExport& LOD : Lods)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("index"), LOD.Index);
				Writer->WriteValue(TEXT("section_count"), LOD.SectionCount);
				Writer->WriteValue(TEXT("vertex_count"), LOD.VertexCount);
				Writer->WriteValue(TEXT("triangle_count"), LOD.TriangleCount);
				Writer->WriteValue(TEXT("tex_coord_count"), LOD.TexCoordCount);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("material_slots"));
			for (const FUnrealAssistantMeshMaterialSlotExport& Slot : MaterialSlots)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("slot_name"), Slot.SlotName);
				Writer->WriteValue(TEXT("imported_slot_name"), Slot.ImportedSlotName);
				Writer->WriteValue(TEXT("material"), Slot.MaterialReference);
				Writer->WriteArrayStart(TEXT("sections"));
				for (const FUnrealAssistantMeshMaterialSlotExport::FSectionReference& Section : Slot.Sections)
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("lod_index"), Section.LodIndex);
					Writer->WriteValue(TEXT("section_index"), Section.SectionIndex);
					Writer->WriteObjectEnd();
				}
				Writer->WriteArrayEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("sockets"));
			for (const FUnrealAssistantStaticMeshSocketExport& Socket : Sockets)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Socket.Name);
				Writer->WriteValue(TEXT("tag"), Socket.Tag);
				Writer->WriteIdentifierPrefix(TEXT("relative_transform"));
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("location"));
				WriteVectorObject(Socket.RelativeLocation, Writer);
				Writer->WriteIdentifierPrefix(TEXT("rotation"));
				WriteRotatorObject(Socket.RelativeRotation, Writer);
				Writer->WriteIdentifierPrefix(TEXT("scale"));
				WriteVectorObject(Socket.RelativeScale, Writer);
				Writer->WriteObjectEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("collision"));
			Writer->WriteValue(TEXT("has_body_setup"), Collision.bHasBodySetup);
			Writer->WriteValue(TEXT("simple_physical_material"), Collision.SimplePhysicalMaterial);
			Writer->WriteValue(TEXT("double_sided_geometry"), Collision.bDoubleSidedGeometry);
			Writer->WriteValue(TEXT("sphere_count"), Collision.Spheres.Num());
			Writer->WriteValue(TEXT("box_count"), Collision.Boxes.Num());
			Writer->WriteValue(TEXT("capsule_count"), Collision.Capsules.Num());
			Writer->WriteValue(TEXT("convex_count"), Collision.Convexes.Num());

			Writer->WriteArrayStart(TEXT("spheres"));
			for (const FUnrealAssistantStaticMeshCollisionSphereExport& Sphere : Collision.Spheres)
			{
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("center"));
				WriteVectorObject(Sphere.Center, Writer);
				Writer->WriteValue(TEXT("radius"), Sphere.Radius);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("boxes"));
			for (const FUnrealAssistantStaticMeshCollisionBoxExport& Box : Collision.Boxes)
			{
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("center"));
				WriteVectorObject(Box.Center, Writer);
				Writer->WriteIdentifierPrefix(TEXT("rotation"));
				WriteRotatorObject(Box.Rotation, Writer);
				Writer->WriteValue(TEXT("x"), Box.X);
				Writer->WriteValue(TEXT("y"), Box.Y);
				Writer->WriteValue(TEXT("z"), Box.Z);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("capsules"));
			for (const FUnrealAssistantStaticMeshCollisionCapsuleExport& Capsule : Collision.Capsules)
			{
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("center"));
				WriteVectorObject(Capsule.Center, Writer);
				Writer->WriteIdentifierPrefix(TEXT("rotation"));
				WriteRotatorObject(Capsule.Rotation, Writer);
				Writer->WriteValue(TEXT("radius"), Capsule.Radius);
				Writer->WriteValue(TEXT("length"), Capsule.Length);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("convexes"));
			for (const FUnrealAssistantStaticMeshCollisionConvexExport& Convex : Collision.Convexes)
			{
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("transform"));
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("location"));
				WriteVectorObject(Convex.Transform.GetLocation(), Writer);
				Writer->WriteIdentifierPrefix(TEXT("rotation"));
				WriteRotatorObject(Convex.Transform.Rotator(), Writer);
				Writer->WriteIdentifierPrefix(TEXT("scale"));
				WriteVectorObject(Convex.Transform.GetScale3D(), Writer);
				Writer->WriteObjectEnd();

				Writer->WriteArrayStart(TEXT("vertex_data"));
				for (const FVector& Vertex : Convex.VertexData)
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("x"), Vertex.X);
					Writer->WriteValue(TEXT("y"), Vertex.Y);
					Writer->WriteValue(TEXT("z"), Vertex.Z);
					Writer->WriteObjectEnd();
				}
				Writer->WriteArrayEnd();

				Writer->WriteArrayStart(TEXT("index_data"));
				for (const int32 Index : Convex.IndexData)
				{
					Writer->WriteValue(Index);
				}
				Writer->WriteArrayEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportSkeletalMesh(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(Asset);
		if (SkeletalMesh == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a SkeletalMesh.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.SkeletalMesh and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantMeshMaterialSlotExport> MaterialSlots;
		TArray<FUnrealAssistantSkeletalSocketExport> Sockets;
		TArray<FUnrealAssistantSkeletalMeshLodExport> Lods;
		TArray<FString> MorphTargetNames;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectSkeletalMeshMaterialSlots(SkeletalMesh, MaterialSlots);
			for (const TObjectPtr<USkeletalMeshSocket>& Socket : SkeletalMesh->GetMeshOnlySocketList())
			{
				AddSkeletalSocketExport(Socket, Sockets);
			}
			SortSkeletalSocketExports(Sockets);
			CollectSkeletalMeshLods(SkeletalMesh, Lods);

			MorphTargetNames.Reserve(SkeletalMesh->GetMorphTargets().Num());
			for (const TObjectPtr<UMorphTarget>& MorphTarget : SkeletalMesh->GetMorphTargets())
			{
				if (MorphTarget != nullptr)
				{
					MorphTargetNames.Add(MorphTarget->GetName());
				}
			}
			Algo::Sort(MorphTargetNames);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("skeleton"), GetStableAssetReference(SkeletalMesh->GetSkeleton()));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("lod_count"), SkeletalMesh->GetLODNum());
			Writer->WriteValue(TEXT("material_slot_count"), SkeletalMesh->GetMaterials().Num());
			Writer->WriteValue(TEXT("socket_count"), Sockets.Num());
			Writer->WriteValue(TEXT("bone_count"), SkeletalMesh->GetRefSkeleton().GetNum());
			Writer->WriteValue(TEXT("morph_target_count"), MorphTargetNames.Num());
			Writer->WriteValue(TEXT("nanite_enabled"), SkeletalMesh->IsNaniteEnabled());
			Writer->WriteObjectEnd();

			Writer->WriteIdentifierPrefix(TEXT("bounds"));
			Writer->WriteObjectStart();
			Writer->WriteIdentifierPrefix(TEXT("current"));
			WriteBoundsObject(SkeletalMesh->GetBounds(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("imported"));
			WriteBoundsObject(SkeletalMesh->GetImportedBounds(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("positive_extension"));
			WriteVectorObject(SkeletalMesh->GetPositiveBoundsExtension(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("negative_extension"));
			WriteVectorObject(SkeletalMesh->GetNegativeBoundsExtension(), Writer);
			Writer->WriteValue(TEXT("physics_asset"), GetStableAssetReference(SkeletalMesh->GetPhysicsAsset()));
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("lods"));
			for (const FUnrealAssistantSkeletalMeshLodExport& LOD : Lods)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("index"), LOD.Index);
				Writer->WriteValue(TEXT("section_count"), LOD.SectionCount);
				Writer->WriteValue(TEXT("screen_size"), LOD.ScreenSize);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("material_slots"));
			for (const FUnrealAssistantMeshMaterialSlotExport& Slot : MaterialSlots)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("slot_name"), Slot.SlotName);
				Writer->WriteValue(TEXT("imported_slot_name"), Slot.ImportedSlotName);
				Writer->WriteValue(TEXT("material"), Slot.MaterialReference);
				Writer->WriteArrayStart(TEXT("sections"));
				for (const FUnrealAssistantMeshMaterialSlotExport::FSectionReference& Section : Slot.Sections)
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("lod_index"), Section.LodIndex);
					Writer->WriteValue(TEXT("section_index"), Section.SectionIndex);
					Writer->WriteObjectEnd();
				}
				Writer->WriteArrayEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("sockets"));
			for (const FUnrealAssistantSkeletalSocketExport& Socket : Sockets)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Socket.Name);
				Writer->WriteValue(TEXT("bone_name"), Socket.BoneName);
				Writer->WriteValue(TEXT("force_always_animated"), Socket.bForceAlwaysAnimated);
				Writer->WriteIdentifierPrefix(TEXT("relative_transform"));
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("location"));
				WriteVectorObject(Socket.RelativeLocation, Writer);
				Writer->WriteIdentifierPrefix(TEXT("rotation"));
				WriteRotatorObject(Socket.RelativeRotation, Writer);
				Writer->WriteIdentifierPrefix(TEXT("scale"));
				WriteVectorObject(Socket.RelativeScale, Writer);
				Writer->WriteObjectEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("morph_targets"), MorphTargetNames, Writer);
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportSkeleton(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		USkeleton* Skeleton = Cast<USkeleton>(Asset);
		if (Skeleton == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a Skeleton.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.Skeleton and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantSkeletonBoneExport> Bones;
		TArray<FUnrealAssistantSkeletalSocketExport> Sockets;
		TArray<FUnrealAssistantVirtualBoneExport> VirtualBones;
		TArray<FString> AnimationNotifyNames;
		TArray<FString> CompatibleSkeletons;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectSkeletonBones(Skeleton, Bones);
			CollectVirtualBones(Skeleton, VirtualBones);

			for (const TObjectPtr<USkeletalMeshSocket>& Socket : Skeleton->Sockets)
			{
				AddSkeletalSocketExport(Socket, Sockets);
			}
			SortSkeletalSocketExports(Sockets);

			const TArray<TSoftObjectPtr<USkeleton>>& CompatibleSkeletonRefs = Skeleton->GetCompatibleSkeletons();
			CompatibleSkeletons.Reserve(CompatibleSkeletonRefs.Num());
			for (const TSoftObjectPtr<USkeleton>& CompatibleSkeleton : CompatibleSkeletonRefs)
			{
				const FSoftObjectPath SoftObjectPath = CompatibleSkeleton.ToSoftObjectPath();
				if (SoftObjectPath.IsValid())
				{
					CompatibleSkeletons.Add(SoftObjectPath.GetAssetPathString());
				}
			}
			Algo::Sort(CompatibleSkeletons);

			TArray<FName> AnimationNotifies;
			Skeleton->CollectAnimationNotifies(AnimationNotifies);
			AnimationNotifyNames.Reserve(AnimationNotifies.Num());
			for (const FName NotifyName : AnimationNotifies)
			{
				AnimationNotifyNames.Add(NotifyName.ToString());
			}
			Algo::Sort(AnimationNotifyNames);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("guid"), GetGuidString(Skeleton->GetGuid()));
		Writer->WriteValue(TEXT("virtual_bone_guid"), GetGuidString(Skeleton->GetVirtualBoneGuid()));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("bone_count"), Bones.Num());
			Writer->WriteValue(TEXT("socket_count"), Sockets.Num());
			Writer->WriteValue(TEXT("virtual_bone_count"), VirtualBones.Num());
			Writer->WriteValue(TEXT("animation_notify_count"), AnimationNotifyNames.Num());
			Writer->WriteValue(TEXT("compatible_skeleton_count"), CompatibleSkeletons.Num());
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("bones"));
			for (const FUnrealAssistantSkeletonBoneExport& Bone : Bones)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Bone.Name);
				Writer->WriteValue(TEXT("parent"), Bone.ParentName);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("virtual_bones"));
			for (const FUnrealAssistantVirtualBoneExport& VirtualBone : VirtualBones)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), VirtualBone.Name);
				Writer->WriteValue(TEXT("source_bone"), VirtualBone.SourceBone);
				Writer->WriteValue(TEXT("target_bone"), VirtualBone.TargetBone);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("sockets"));
			for (const FUnrealAssistantSkeletalSocketExport& Socket : Sockets)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Socket.Name);
				Writer->WriteValue(TEXT("bone_name"), Socket.BoneName);
				Writer->WriteValue(TEXT("force_always_animated"), Socket.bForceAlwaysAnimated);
				Writer->WriteIdentifierPrefix(TEXT("relative_transform"));
				Writer->WriteObjectStart();
				Writer->WriteIdentifierPrefix(TEXT("location"));
				WriteVectorObject(Socket.RelativeLocation, Writer);
				Writer->WriteIdentifierPrefix(TEXT("rotation"));
				WriteRotatorObject(Socket.RelativeRotation, Writer);
				Writer->WriteIdentifierPrefix(TEXT("scale"));
				WriteVectorObject(Socket.RelativeScale, Writer);
				Writer->WriteObjectEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("animation_notifies"), AnimationNotifyNames, Writer);
			WriteStringArrayField(TEXT("compatible_skeletons"), CompatibleSkeletons, Writer);
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportAnimSequence(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UAnimSequence* AnimSequence = Cast<UAnimSequence>(Asset);
		if (AnimSequence == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as an AnimSequence.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.AnimSequence and that it can load inside the editor.");
			return false;
		}

		int32 NumberOfFrames = 0;
		int32 NumberOfKeys = 0;
		FFrameRate FrameRate(0, 1);
		TArray<FString> BoneTracks;
		TArray<FUnrealAssistantCurveExport> FloatCurves;
		TArray<FUnrealAssistantAnimAttributeExport> Attributes;
		TArray<FString> SyncMarkers;
		TArray<FUnrealAssistantAnimNotifyExport> Notifies;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			if (const IAnimationDataModel* DataModel = AnimSequence->GetDataModel())
			{
				NumberOfFrames = DataModel->GetNumberOfFrames();
				NumberOfKeys = DataModel->GetNumberOfKeys();
				FrameRate = DataModel->GetFrameRate();

				TArray<FName> BoneTrackNames;
				DataModel->GetBoneTrackNames(BoneTrackNames);
				BoneTracks.Reserve(BoneTrackNames.Num());
				for (const FName TrackName : BoneTrackNames)
				{
					BoneTracks.Add(TrackName.ToString());
				}
				Algo::Sort(BoneTracks);

				const TArray<FFloatCurve>& DataCurves = DataModel->GetFloatCurves();
				FloatCurves.Reserve(DataCurves.Num());
				for (const FFloatCurve& Curve : DataCurves)
				{
					FloatCurves.Add({
						Curve.GetName().ToString(),
						TEXT("float")
					});
				}
				Algo::Sort(FloatCurves, [](const FUnrealAssistantCurveExport& Left, const FUnrealAssistantCurveExport& Right)
				{
					return Left.Name < Right.Name;
				});

				TArrayView<const FAnimatedBoneAttribute> AnimatedAttributes = DataModel->GetAttributes();
				Attributes.Reserve(AnimatedAttributes.Num());
				for (const FAnimatedBoneAttribute& Attribute : AnimatedAttributes)
				{
					FUnrealAssistantAnimAttributeExport Export;
					Export.Identifier = Attribute.Identifier.GetName().ToString();
					Export.BoneName = Attribute.Identifier.GetBoneName().ToString();
					Export.Type = Attribute.Identifier.GetType() != nullptr ? Attribute.Identifier.GetType()->GetName() : FString();
					Attributes.Add(MoveTemp(Export));
				}
				Algo::Sort(Attributes, [](const FUnrealAssistantAnimAttributeExport& Left, const FUnrealAssistantAnimAttributeExport& Right)
				{
					if (Left.BoneName == Right.BoneName)
					{
						return Left.Identifier < Right.Identifier;
					}
					return Left.BoneName < Right.BoneName;
				});
			}

			if (TArray<FName>* UniqueMarkerNames = AnimSequence->GetUniqueMarkerNames())
			{
				SyncMarkers.Reserve(UniqueMarkerNames->Num());
				for (const FName MarkerName : *UniqueMarkerNames)
				{
					SyncMarkers.Add(MarkerName.ToString());
				}
				Algo::Sort(SyncMarkers);
			}

			CollectAnimNotifyExports(AnimSequence, AnimSequence->Notifies, Notifies, true);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("skeleton"), GetStableAssetReference(AnimSequence->GetSkeleton()));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("play_length"), AnimSequence->GetPlayLength());
			Writer->WriteValue(TEXT("number_of_frames"), NumberOfFrames);
			Writer->WriteValue(TEXT("number_of_keys"), NumberOfKeys);
			Writer->WriteValue(TEXT("frame_rate_numerator"), FrameRate.Numerator);
			Writer->WriteValue(TEXT("frame_rate_denominator"), FrameRate.Denominator);
			Writer->WriteValue(TEXT("rate_scale"), AnimSequence->RateScale);
			Writer->WriteValue(TEXT("interpolation"), GetEnumValueName(static_cast<EAnimInterpolationType>(AnimSequence->Interpolation)));
			Writer->WriteValue(TEXT("retarget_source"), AnimSequence->RetargetSource.ToString());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("additive"));
			Writer->WriteValue(TEXT("type"), GetEnumValueName(AnimSequence->GetAdditiveAnimType()));
			Writer->WriteValue(TEXT("ref_pose_type"), GetEnumValueName(static_cast<EAdditiveBasePoseType>(AnimSequence->RefPoseType)));
			Writer->WriteValue(TEXT("ref_frame_index"), AnimSequence->RefFrameIndex);
			Writer->WriteValue(TEXT("ref_pose_sequence"), GetStableAssetReference(AnimSequence->RefPoseSeq));
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("root_motion"));
			Writer->WriteValue(TEXT("enable_root_motion"), AnimSequence->bEnableRootMotion);
			Writer->WriteValue(TEXT("root_motion_root_lock"), GetEnumValueName(static_cast<ERootMotionRootLock::Type>(AnimSequence->RootMotionRootLock)));
			Writer->WriteValue(TEXT("force_root_lock"), AnimSequence->bForceRootLock);
			Writer->WriteValue(TEXT("use_normalized_root_motion_scale"), AnimSequence->bUseNormalizedRootMotionScale);
			Writer->WriteObjectEnd();

			WriteStringArrayField(TEXT("bone_tracks"), BoneTracks, Writer);

			Writer->WriteArrayStart(TEXT("float_curves"));
			for (const FUnrealAssistantCurveExport& Curve : FloatCurves)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Curve.Name);
				Writer->WriteValue(TEXT("type"), Curve.Type);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("attributes"));
			for (const FUnrealAssistantAnimAttributeExport& Attribute : Attributes)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Attribute.Identifier);
				Writer->WriteValue(TEXT("bone_name"), Attribute.BoneName);
				Writer->WriteValue(TEXT("type"), Attribute.Type);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("sync_markers"), SyncMarkers, Writer);
			WriteAnimNotifyArray(TEXT("notifies"), Notifies, true, true, true, Writer);
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportBlendSpace(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UBlendSpace* BlendSpace = Cast<UBlendSpace>(Asset);
		if (BlendSpace == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a BlendSpace.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.BlendSpace and that it can load inside the editor.");
			return false;
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("skeleton"), GetStableAssetReference(BlendSpace->GetSkeleton()));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			const FBlendParameter& AxisX = BlendSpace->GetBlendParameter(0);
			const FBlendParameter& AxisY = BlendSpace->GetBlendParameter(1);

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("sample_count"), BlendSpace->GetBlendSamples().Num());
			Writer->WriteValue(TEXT("loop"), BlendSpace->bLoop);
			Writer->WriteValue(TEXT("allow_marker_based_sync"), BlendSpace->bAllowMarkerBasedSync);
			Writer->WriteValue(TEXT("target_weight_interpolation_speed_per_sec"), BlendSpace->TargetWeightInterpolationSpeedPerSec);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("axis_settings"));
			Writer->WriteObjectStart(TEXT("axis_x"));
			Writer->WriteValue(TEXT("name"), AxisX.DisplayName);
			Writer->WriteValue(TEXT("min"), AxisX.Min);
			Writer->WriteValue(TEXT("max"), AxisX.Max);
			Writer->WriteValue(TEXT("grid_num"), AxisX.GridNum);
			Writer->WriteValue(TEXT("wrap_input"), AxisX.bWrapInput);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("axis_y"));
			Writer->WriteValue(TEXT("name"), AxisY.DisplayName);
			Writer->WriteValue(TEXT("min"), AxisY.Min);
			Writer->WriteValue(TEXT("max"), AxisY.Max);
			Writer->WriteValue(TEXT("grid_num"), AxisY.GridNum);
			Writer->WriteValue(TEXT("wrap_input"), AxisY.bWrapInput);
			Writer->WriteObjectEnd();
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("samples"));
			for (const FBlendSample& Sample : BlendSpace->GetBlendSamples())
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("animation"), GetStableAssetReference(Sample.Animation));
				Writer->WriteObjectStart(TEXT("sample_value"));
				Writer->WriteValue(TEXT("x"), Sample.SampleValue.X);
				Writer->WriteValue(TEXT("y"), Sample.SampleValue.Y);
				Writer->WriteValue(TEXT("z"), Sample.SampleValue.Z);
				Writer->WriteObjectEnd();
				Writer->WriteValue(TEXT("rate_scale"), Sample.RateScale);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportLevelSequence(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		ULevelSequence* LevelSequence = Cast<ULevelSequence>(Asset);
		if (LevelSequence == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a LevelSequence.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/LevelSequence.LevelSequence and that it can load inside the editor.");
			return false;
		}

		UMovieScene* MovieScene = LevelSequence->GetMovieScene();
		if (MovieScene == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("LevelSequence is missing its MovieScene and cannot be exported.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Open the LevelSequence inside Unreal Editor and save it, then retry the export.");
			return false;
		}

		auto GuidToString = [](const FGuid& Guid) -> FString
		{
			return Guid.IsValid() ? Guid.ToString() : FString();
		};

		auto WriteColorObject = [](const FColor& Color, const TSharedRef<TJsonWriter<>>& Writer)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("r"), Color.R);
			Writer->WriteValue(TEXT("g"), Color.G);
			Writer->WriteValue(TEXT("b"), Color.B);
			Writer->WriteValue(TEXT("a"), Color.A);
			Writer->WriteObjectEnd();
		};

		auto WriteFrameRateObject = [](const FFrameRate& FrameRate, const TSharedRef<TJsonWriter<>>& Writer)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("numerator"), FrameRate.Numerator);
			Writer->WriteValue(TEXT("denominator"), FrameRate.Denominator);
			Writer->WriteValue(TEXT("as_decimal"), FrameRate.AsDecimal());
			Writer->WriteObjectEnd();
		};

		auto WriteFrameRangeObject = [](const TRange<FFrameNumber>& Range, const TSharedRef<TJsonWriter<>>& Writer)
		{
			Writer->WriteObjectStart();

			const TRangeBound<FFrameNumber> Lower = Range.GetLowerBound();
			Writer->WriteObjectStart(TEXT("lower"));
			Writer->WriteValue(TEXT("open"), Lower.IsOpen());
			Writer->WriteValue(TEXT("inclusive"), Lower.IsInclusive());
			Writer->WriteValue(TEXT("exclusive"), Lower.IsExclusive());
			if (!Lower.IsOpen())
			{
				Writer->WriteValue(TEXT("value"), Lower.GetValue().Value);
			}
			Writer->WriteObjectEnd();

			const TRangeBound<FFrameNumber> Upper = Range.GetUpperBound();
			Writer->WriteObjectStart(TEXT("upper"));
			Writer->WriteValue(TEXT("open"), Upper.IsOpen());
			Writer->WriteValue(TEXT("inclusive"), Upper.IsInclusive());
			Writer->WriteValue(TEXT("exclusive"), Upper.IsExclusive());
			if (!Upper.IsOpen())
			{
				Writer->WriteValue(TEXT("value"), Upper.GetValue().Value);
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectEnd();
		};

		auto WriteFloatRangeObject = [](const TRange<double>& Range, const TSharedRef<TJsonWriter<>>& Writer)
		{
			Writer->WriteObjectStart();

			const TRangeBound<double> Lower = Range.GetLowerBound();
			Writer->WriteObjectStart(TEXT("lower"));
			Writer->WriteValue(TEXT("open"), Lower.IsOpen());
			Writer->WriteValue(TEXT("inclusive"), Lower.IsInclusive());
			Writer->WriteValue(TEXT("exclusive"), Lower.IsExclusive());
			if (!Lower.IsOpen())
			{
				Writer->WriteValue(TEXT("value"), Lower.GetValue());
			}
			Writer->WriteObjectEnd();

			const TRangeBound<double> Upper = Range.GetUpperBound();
			Writer->WriteObjectStart(TEXT("upper"));
			Writer->WriteValue(TEXT("open"), Upper.IsOpen());
			Writer->WriteValue(TEXT("inclusive"), Upper.IsInclusive());
			Writer->WriteValue(TEXT("exclusive"), Upper.IsExclusive());
			if (!Upper.IsOpen())
			{
				Writer->WriteValue(TEXT("value"), Upper.GetValue());
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectEnd();
		};

		auto WriteBindingIdObject = [&GuidToString](const FMovieSceneObjectBindingID& BindingId, const TSharedRef<TJsonWriter<>>& Writer)
		{
			Writer->WriteObjectStart();
			Writer->WriteValue(TEXT("valid"), BindingId.IsValid());
			Writer->WriteValue(TEXT("fixed_binding"), BindingId.IsFixedBinding());
			Writer->WriteValue(TEXT("guid"), GuidToString(BindingId.GetGuid()));
			Writer->WriteValue(TEXT("relative_sequence_id"), BindingId.GetRelativeSequenceID().GetInternalValue());
			Writer->WriteObjectEnd();
		};

		FString DirectorClassPath;
		if (const FObjectPropertyBase* DirectorClassProperty = FindFProperty<FObjectPropertyBase>(ULevelSequence::StaticClass(), TEXT("DirectorClass")))
		{
			const void* ValuePtr = DirectorClassProperty->ContainerPtrToValuePtr<void>(LevelSequence);
			if (const UObject* DirectorClassObject = DirectorClassProperty->GetObjectPropertyValue(ValuePtr))
			{
				DirectorClassPath = DirectorClassObject->GetPathName();
			}
		}

		FString DirectorBlueprintPath;
		FString DirectorBlueprintName;
#if WITH_EDITOR
		if (UBlueprint* DirectorBlueprint = LevelSequence->GetDirectorBlueprint())
		{
			DirectorBlueprintPath = GetStableAssetReference(DirectorBlueprint);
		}
		DirectorBlueprintName = LevelSequence->GetDirectorBlueprintName();
#endif

		TArray<FMovieSceneSpawnable> Spawnables;
		if (const FArrayProperty* SpawnablesProperty = FindFProperty<FArrayProperty>(UMovieScene::StaticClass(), TEXT("Spawnables")))
		{
			const void* ArrayPtr = SpawnablesProperty->ContainerPtrToValuePtr<void>(MovieScene);
			FScriptArrayHelper ArrayHelper(SpawnablesProperty, ArrayPtr);
			Spawnables.Reserve(ArrayHelper.Num());
			for (int32 Index = 0; Index < ArrayHelper.Num(); ++Index)
			{
				Spawnables.Add(*reinterpret_cast<const FMovieSceneSpawnable*>(ArrayHelper.GetRawPtr(Index)));
			}
		}

		TArray<FMovieScenePossessable> Possessables;
		if (const FArrayProperty* PossessablesProperty = FindFProperty<FArrayProperty>(UMovieScene::StaticClass(), TEXT("Possessables")))
		{
			const void* ArrayPtr = PossessablesProperty->ContainerPtrToValuePtr<void>(MovieScene);
			FScriptArrayHelper ArrayHelper(PossessablesProperty, ArrayPtr);
			Possessables.Reserve(ArrayHelper.Num());
			for (int32 Index = 0; Index < ArrayHelper.Num(); ++Index)
			{
				Possessables.Add(*reinterpret_cast<const FMovieScenePossessable*>(ArrayHelper.GetRawPtr(Index)));
			}
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("movie_scene_class"), MovieScene->GetClass()->GetPathName());
		Writer->WriteValue(TEXT("movie_scene_signature"), GuidToString(MovieScene->GetSignature()));
		Writer->WriteValue(TEXT("director_class"), DirectorClassPath);
		Writer->WriteValue(TEXT("director_blueprint"), DirectorBlueprintPath);
		Writer->WriteValue(TEXT("director_blueprint_name"), DirectorBlueprintName);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			TSet<FGuid> SpawnableGuids;
			for (const FMovieSceneSpawnable& Spawnable : Spawnables)
			{
				SpawnableGuids.Add(Spawnable.GetGuid());
			}

			TSet<FGuid> PossessableGuids;
			for (const FMovieScenePossessable& Possessable : Possessables)
			{
				PossessableGuids.Add(Possessable.GetGuid());
			}

			auto WriteSectionChannels = [&](const UMovieSceneSection* Section)
			{
				Writer->WriteArrayStart(TEXT("channels"));
				const FMovieSceneChannelProxy& ChannelProxy = Section->GetChannelProxy();
				for (const FMovieSceneChannelEntry& Entry : ChannelProxy.GetAllEntries())
				{
					const TArrayView<FMovieSceneChannel* const> Channels = Entry.GetChannels();
					const TArrayView<const FMovieSceneChannelMetaData> MetaDataEntries = Entry.GetMetaData();

					for (int32 ChannelIndex = 0; ChannelIndex < Channels.Num(); ++ChannelIndex)
					{
						const FMovieSceneChannel* Channel = Channels[ChannelIndex];
						const FMovieSceneChannelMetaData* MetaData = MetaDataEntries.IsValidIndex(ChannelIndex) ? &MetaDataEntries[ChannelIndex] : nullptr;

						Writer->WriteObjectStart();
						Writer->WriteValue(TEXT("channel_type"), Entry.GetChannelTypeName().ToString());
						Writer->WriteValue(TEXT("index"), ChannelIndex);
						if (MetaData != nullptr)
						{
							Writer->WriteValue(TEXT("name"), MetaData->Name.ToString());
							Writer->WriteValue(TEXT("display_name"), MetaData->DisplayText.ToString());
							Writer->WriteValue(TEXT("group"), MetaData->Group.ToString());
							Writer->WriteValue(TEXT("enabled"), MetaData->bEnabled);
							Writer->WriteValue(TEXT("relative_to_section"), MetaData->bRelativeToSection);
							Writer->WriteValue(TEXT("sort_order"), static_cast<int64>(MetaData->SortOrder));
						}

						const FName ChannelTypeName = Entry.GetChannelTypeName();
						if (ChannelTypeName == FMovieSceneDoubleChannel::StaticStruct()->GetFName())
						{
							const FMovieSceneDoubleChannel* TypedChannel = static_cast<const FMovieSceneDoubleChannel*>(Channel);
							Writer->WriteValue(TEXT("supported"), true);
							Writer->WriteValue(TEXT("value_type"), TEXT("double"));
							Writer->WriteValue(TEXT("key_count"), TypedChannel->GetTimes().Num());
							Writer->WriteArrayStart(TEXT("keys"));
							for (int32 KeyIndex = 0; KeyIndex < TypedChannel->GetTimes().Num() && KeyIndex < TypedChannel->GetValues().Num(); ++KeyIndex)
							{
								Writer->WriteObjectStart();
								Writer->WriteValue(TEXT("frame"), TypedChannel->GetTimes()[KeyIndex].Value);
								Writer->WriteValue(TEXT("value"), TypedChannel->GetValues()[KeyIndex].Value);
								Writer->WriteValue(TEXT("interpolation"), GetEnumValueName(TypedChannel->GetValues()[KeyIndex].InterpMode.GetValue()));
								Writer->WriteObjectEnd();
							}
							Writer->WriteArrayEnd();
						}
						else if (ChannelTypeName == FMovieSceneFloatChannel::StaticStruct()->GetFName())
						{
							const FMovieSceneFloatChannel* TypedChannel = static_cast<const FMovieSceneFloatChannel*>(Channel);
							Writer->WriteValue(TEXT("supported"), true);
							Writer->WriteValue(TEXT("value_type"), TEXT("float"));
							Writer->WriteValue(TEXT("key_count"), TypedChannel->GetTimes().Num());
							Writer->WriteArrayStart(TEXT("keys"));
							for (int32 KeyIndex = 0; KeyIndex < TypedChannel->GetTimes().Num() && KeyIndex < TypedChannel->GetValues().Num(); ++KeyIndex)
							{
								Writer->WriteObjectStart();
								Writer->WriteValue(TEXT("frame"), TypedChannel->GetTimes()[KeyIndex].Value);
								Writer->WriteValue(TEXT("value"), TypedChannel->GetValues()[KeyIndex].Value);
								Writer->WriteValue(TEXT("interpolation"), GetEnumValueName(TypedChannel->GetValues()[KeyIndex].InterpMode.GetValue()));
								Writer->WriteObjectEnd();
							}
							Writer->WriteArrayEnd();
						}
						else if (ChannelTypeName == FMovieSceneBoolChannel::StaticStruct()->GetFName())
						{
							const FMovieSceneBoolChannel* TypedChannel = static_cast<const FMovieSceneBoolChannel*>(Channel);
							Writer->WriteValue(TEXT("supported"), true);
							Writer->WriteValue(TEXT("value_type"), TEXT("bool"));
							Writer->WriteValue(TEXT("key_count"), TypedChannel->GetTimes().Num());
							Writer->WriteArrayStart(TEXT("keys"));
							for (int32 KeyIndex = 0; KeyIndex < TypedChannel->GetTimes().Num() && KeyIndex < TypedChannel->GetValues().Num(); ++KeyIndex)
							{
								Writer->WriteObjectStart();
								Writer->WriteValue(TEXT("frame"), TypedChannel->GetTimes()[KeyIndex].Value);
								Writer->WriteValue(TEXT("value"), TypedChannel->GetValues()[KeyIndex]);
								Writer->WriteObjectEnd();
							}
							Writer->WriteArrayEnd();
						}
						else if (ChannelTypeName == FMovieSceneIntegerChannel::StaticStruct()->GetFName())
						{
							const FMovieSceneIntegerChannel* TypedChannel = static_cast<const FMovieSceneIntegerChannel*>(Channel);
							const TMovieSceneChannelData<const int32> ChannelData = TypedChannel->GetData();
							Writer->WriteValue(TEXT("supported"), true);
							Writer->WriteValue(TEXT("value_type"), TEXT("int32"));
							Writer->WriteValue(TEXT("key_count"), ChannelData.GetTimes().Num());
							Writer->WriteArrayStart(TEXT("keys"));
							for (int32 KeyIndex = 0; KeyIndex < ChannelData.GetTimes().Num() && KeyIndex < ChannelData.GetValues().Num(); ++KeyIndex)
							{
								Writer->WriteObjectStart();
								Writer->WriteValue(TEXT("frame"), ChannelData.GetTimes()[KeyIndex].Value);
								Writer->WriteValue(TEXT("value"), ChannelData.GetValues()[KeyIndex]);
								Writer->WriteObjectEnd();
							}
							Writer->WriteArrayEnd();
						}
						else if (ChannelTypeName == FMovieSceneByteChannel::StaticStruct()->GetFName())
						{
							const FMovieSceneByteChannel* TypedChannel = static_cast<const FMovieSceneByteChannel*>(Channel);
							const TMovieSceneChannelData<const uint8> ChannelData = TypedChannel->GetData();
							Writer->WriteValue(TEXT("supported"), true);
							Writer->WriteValue(TEXT("value_type"), TEXT("byte"));
							Writer->WriteValue(TEXT("key_count"), ChannelData.GetTimes().Num());
							Writer->WriteArrayStart(TEXT("keys"));
							for (int32 KeyIndex = 0; KeyIndex < ChannelData.GetTimes().Num() && KeyIndex < ChannelData.GetValues().Num(); ++KeyIndex)
							{
								Writer->WriteObjectStart();
								Writer->WriteValue(TEXT("frame"), ChannelData.GetTimes()[KeyIndex].Value);
								Writer->WriteValue(TEXT("value"), TypedChannel->GetEnum() != nullptr ? TypedChannel->GetEnum()->GetNameStringByValue(ChannelData.GetValues()[KeyIndex]) : LexToString(ChannelData.GetValues()[KeyIndex]));
								Writer->WriteObjectEnd();
							}
							Writer->WriteArrayEnd();
						}
						else if (ChannelTypeName == FMovieSceneObjectPathChannel::StaticStruct()->GetFName())
						{
							const FMovieSceneObjectPathChannel* TypedChannel = static_cast<const FMovieSceneObjectPathChannel*>(Channel);
							const TMovieSceneChannelData<const FMovieSceneObjectPathChannelKeyValue> ChannelData = TypedChannel->GetData();
							Writer->WriteValue(TEXT("supported"), true);
							Writer->WriteValue(TEXT("value_type"), TEXT("object_path"));
							Writer->WriteValue(TEXT("key_count"), ChannelData.GetTimes().Num());
							Writer->WriteArrayStart(TEXT("keys"));
							for (int32 KeyIndex = 0; KeyIndex < ChannelData.GetTimes().Num() && KeyIndex < ChannelData.GetValues().Num(); ++KeyIndex)
							{
								Writer->WriteObjectStart();
								Writer->WriteValue(TEXT("frame"), ChannelData.GetTimes()[KeyIndex].Value);
								Writer->WriteValue(TEXT("value"), GetStableAssetReference(ChannelData.GetValues()[KeyIndex].Get()));
								Writer->WriteObjectEnd();
							}
							Writer->WriteArrayEnd();
						}
						else
						{
							Writer->WriteValue(TEXT("supported"), false);
						}

						Writer->WriteObjectEnd();
					}
				}
				Writer->WriteArrayEnd();
			};

			TFunction<void(const UMovieSceneTrack*)> WriteTrackObject;
			WriteTrackObject = [&](const UMovieSceneTrack* Track)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Track->GetName());
				Writer->WriteValue(TEXT("class"), Track->GetClass()->GetPathName());
				Writer->WriteValue(TEXT("signature"), GuidToString(Track->GetSignature()));
				Writer->WriteValue(TEXT("display_name"), Track->GetDisplayName().ToString());
				Writer->WriteValue(TEXT("track_name"), Track->GetTrackName().ToString());
				Writer->WriteValue(TEXT("is_camera_cut_track"), Track == MovieScene->GetCameraCutTrack());
				Writer->WriteValue(TEXT("eval_disabled"), Track->IsEvalDisabled());
				Writer->WriteValue(TEXT("sorting_order"), Track->GetSortingOrder());
				Writer->WriteIdentifierPrefix(TEXT("color_tint"));
				WriteColorObject(Track->GetColorTint(), Writer);
				if (const UMovieScenePropertyTrack* PropertyTrack = Cast<UMovieScenePropertyTrack>(Track))
				{
					Writer->WriteObjectStart(TEXT("property_binding"));
					Writer->WriteValue(TEXT("property_name"), PropertyTrack->GetPropertyName().ToString());
					Writer->WriteValue(TEXT("property_path"), PropertyTrack->GetPropertyPath().ToString());
					Writer->WriteObjectEnd();
				}

				Writer->WriteArrayStart(TEXT("sections"));
				for (const UMovieSceneSection* Section : Track->GetAllSections())
				{
					if (Section == nullptr)
					{
						continue;
					}

					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("name"), Section->GetName());
					Writer->WriteValue(TEXT("class"), Section->GetClass()->GetPathName());
					Writer->WriteValue(TEXT("signature"), GuidToString(Section->GetSignature()));
					Writer->WriteValue(TEXT("row_index"), Section->GetRowIndex());
					Writer->WriteValue(TEXT("active"), Section->IsActive());
					Writer->WriteValue(TEXT("locked"), Section->IsLocked());
					Writer->WriteValue(TEXT("overlap_priority"), Section->GetOverlapPriority());
					Writer->WriteValue(TEXT("pre_roll_frames"), Section->GetPreRollFrames());
					Writer->WriteValue(TEXT("post_roll_frames"), Section->GetPostRollFrames());
					Writer->WriteValue(TEXT("completion_mode"), GetEnumValueName(Section->EvalOptions.CompletionMode));
					Writer->WriteIdentifierPrefix(TEXT("range"));
					WriteFrameRangeObject(Section->GetRange(), Writer);
					WriteSectionChannels(Section);
					Writer->WriteObjectEnd();
				}
				Writer->WriteArrayEnd();
				Writer->WriteObjectEnd();
			};

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteObjectStart(TEXT("playback"));
			Writer->WriteIdentifierPrefix(TEXT("playback_range"));
			WriteFrameRangeObject(MovieScene->GetPlaybackRange(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("selection_range"));
			WriteFrameRangeObject(MovieScene->GetSelectionRange(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("view_range"));
			WriteFloatRangeObject(MovieScene->GetEditorData().GetViewRange(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("working_range"));
			WriteFloatRangeObject(MovieScene->GetEditorData().GetWorkingRange(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("tick_resolution"));
			WriteFrameRateObject(MovieScene->GetTickResolution(), Writer);
			Writer->WriteIdentifierPrefix(TEXT("display_rate"));
			WriteFrameRateObject(MovieScene->GetDisplayRate(), Writer);
			Writer->WriteValue(TEXT("evaluation_type"), GetEnumValueName(MovieScene->GetEvaluationType()));
			Writer->WriteValue(TEXT("clock_source"), GetEnumValueName(MovieScene->GetClockSource()));
			Writer->WriteValue(TEXT("playback_range_locked"), MovieScene->IsPlaybackRangeLocked());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("counts"));
			Writer->WriteValue(TEXT("master_track_count"), MovieScene->GetTracks().Num());
			Writer->WriteValue(TEXT("object_binding_count"), MovieScene->GetBindings().Num());
			Writer->WriteValue(TEXT("spawnable_count"), Spawnables.Num());
			Writer->WriteValue(TEXT("possessable_count"), Possessables.Num());
			Writer->WriteValue(TEXT("section_count"), MovieScene->GetAllSections().Num());
			Writer->WriteValue(TEXT("marked_frame_count"), MovieScene->GetMarkedFrames().Num());
			Writer->WriteValue(TEXT("root_folder_count"), MovieScene->GetRootFolders().Num());
			Writer->WriteValue(TEXT("node_group_count"), MovieScene->GetNodeGroups().Num());
			Writer->WriteObjectEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("bindings"));
			Writer->WriteArrayStart(TEXT("spawnables"));
			for (const FMovieSceneSpawnable& Spawnable : Spawnables)
			{
				TArray<FString> Tags;
				for (const FName& Tag : Spawnable.Tags)
				{
					Tags.Add(Tag.ToString());
				}
				Tags.Sort();

				TArray<FString> ChildPossessables;
				for (const FGuid& ChildGuid : Spawnable.GetChildPossessables())
				{
					ChildPossessables.Add(GuidToString(ChildGuid));
				}
				ChildPossessables.Sort();

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("guid"), GuidToString(Spawnable.GetGuid()));
				Writer->WriteValue(TEXT("name"), Spawnable.GetName());
				Writer->WriteValue(TEXT("template_object"), GetStableAssetReference(Spawnable.GetObjectTemplate()));
				Writer->WriteValue(TEXT("template_class"), Spawnable.GetObjectTemplate() != nullptr ? Spawnable.GetObjectTemplate()->GetClass()->GetPathName() : FString());
				Writer->WriteValue(TEXT("spawn_ownership"), GetEnumValueName(Spawnable.GetSpawnOwnership()));
				Writer->WriteValue(TEXT("level_name"), Spawnable.GetLevelName().ToString());
				Writer->WriteValue(TEXT("continuously_respawn"), Spawnable.bContinuouslyRespawn);
				Writer->WriteValue(TEXT("net_addressable_name"), Spawnable.bNetAddressableName);
				WriteStringArrayField(TEXT("tags"), Tags, Writer);
				WriteStringArrayField(TEXT("child_possessables"), ChildPossessables, Writer);
				Writer->WriteIdentifierPrefix(TEXT("spawn_transform"));
				WriteTransformObject(Spawnable.SpawnTransform, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("possessables"));
			for (const FMovieScenePossessable& Possessable : Possessables)
			{
				TArray<FString> Tags;
				for (const FName& Tag : Possessable.Tags)
				{
					Tags.Add(Tag.ToString());
				}
				Tags.Sort();

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("guid"), GuidToString(Possessable.GetGuid()));
				Writer->WriteValue(TEXT("name"), Possessable.GetName());
				Writer->WriteValue(TEXT("parent_guid"), GuidToString(Possessable.GetParent()));
				Writer->WriteValue(TEXT("possessed_object_class"), Possessable.GetPossessedObjectClass() != nullptr ? Possessable.GetPossessedObjectClass()->GetPathName() : FString());
				WriteStringArrayField(TEXT("tags"), Tags, Writer);
				Writer->WriteIdentifierPrefix(TEXT("spawnable_binding"));
				WriteBindingIdObject(Possessable.GetSpawnableObjectBindingID(), Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("object_bindings"));
			for (const FMovieSceneBinding& Binding : MovieScene->GetBindings())
			{
				FString BindingKind = TEXT("unresolved");
				if (SpawnableGuids.Contains(Binding.GetObjectGuid()))
				{
					BindingKind = TEXT("spawnable");
				}
				else if (PossessableGuids.Contains(Binding.GetObjectGuid()))
				{
					BindingKind = TEXT("possessable");
				}

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("guid"), GuidToString(Binding.GetObjectGuid()));
				Writer->WriteValue(TEXT("name"), Binding.GetName());
				Writer->WriteValue(TEXT("display_name"), MovieScene->GetObjectDisplayName(Binding.GetObjectGuid()).ToString());
				Writer->WriteValue(TEXT("binding_kind"), BindingKind);
				Writer->WriteValue(TEXT("sorting_order"), Binding.GetSortingOrder());
				Writer->WriteArrayStart(TEXT("tracks"));
				for (const UMovieSceneTrack* Track : Binding.GetTracks())
				{
					if (Track != nullptr)
					{
						WriteTrackObject(Track);
					}
				}
				Writer->WriteArrayEnd();
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("tracks"));
			Writer->WriteArrayStart(TEXT("master_tracks"));
			for (const UMovieSceneTrack* Track : MovieScene->GetTracks())
			{
				if (Track != nullptr)
				{
					WriteTrackObject(Track);
				}
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			TFunction<void(const UMovieSceneFolder*)> WriteFolderObject;
			WriteFolderObject = [&](const UMovieSceneFolder* Folder)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Folder->GetFolderName().ToString());
				Writer->WriteValue(TEXT("sorting_order"), Folder->GetSortingOrder());
				Writer->WriteIdentifierPrefix(TEXT("color"));
				WriteColorObject(Folder->GetFolderColor(), Writer);

				Writer->WriteArrayStart(TEXT("child_object_bindings"));
				for (const FGuid& BindingGuid : Folder->GetChildObjectBindings())
				{
					Writer->WriteValue(GuidToString(BindingGuid));
				}
				Writer->WriteArrayEnd();

				Writer->WriteArrayStart(TEXT("child_tracks"));
				for (const UMovieSceneTrack* Track : Folder->GetChildTracks())
				{
					if (Track != nullptr)
					{
						Writer->WriteObjectStart();
						Writer->WriteValue(TEXT("name"), Track->GetName());
						Writer->WriteValue(TEXT("class"), Track->GetClass()->GetPathName());
						Writer->WriteValue(TEXT("signature"), GuidToString(Track->GetSignature()));
						Writer->WriteObjectEnd();
					}
				}
				Writer->WriteArrayEnd();

				Writer->WriteArrayStart(TEXT("child_folders"));
				for (const UMovieSceneFolder* ChildFolder : Folder->GetChildFolders())
				{
					if (ChildFolder != nullptr)
					{
						WriteFolderObject(ChildFolder);
					}
				}
				Writer->WriteArrayEnd();
				Writer->WriteObjectEnd();
			};

			Writer->WriteArrayStart(TEXT("folders"));
			for (const UMovieSceneFolder* RootFolder : MovieScene->GetRootFolders())
			{
				if (RootFolder != nullptr)
				{
					WriteFolderObject(RootFolder);
				}
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("marked_frames"));
			for (const FMovieSceneMarkedFrame& MarkedFrame : MovieScene->GetMarkedFrames())
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("frame"), MarkedFrame.FrameNumber.Value);
				Writer->WriteValue(TEXT("label"), MarkedFrame.Label);
				Writer->WriteValue(TEXT("comment"), MarkedFrame.Comment);
				Writer->WriteValue(TEXT("use_custom_color"), MarkedFrame.bUseCustomColor);
				if (MarkedFrame.bUseCustomColor)
				{
					Writer->WriteIdentifierPrefix(TEXT("custom_color"));
					WriteLinearColorObject(MarkedFrame.CustomColor, Writer);
				}
				Writer->WriteValue(TEXT("determinism_fence"), MarkedFrame.bIsDeterminismFence);
				Writer->WriteValue(TEXT("inclusive_time"), MarkedFrame.bIsInclusiveTime);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), LevelSequence->GetOutermost()->IsDirty());

			Writer->WriteArrayStart(TEXT("expansion_states"));
			TArray<FString> ExpansionStateKeys;
			MovieScene->GetEditorData().ExpansionStates.GetKeys(ExpansionStateKeys);
			ExpansionStateKeys.Sort();
			for (const FString& ExpansionStateKey : ExpansionStateKeys)
			{
				if (const FMovieSceneExpansionState* ExpansionState = MovieScene->GetEditorData().ExpansionStates.Find(ExpansionStateKey))
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("node_path"), ExpansionStateKey);
					Writer->WriteValue(TEXT("expanded"), ExpansionState->bExpanded);
					Writer->WriteObjectEnd();
				}
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("pinned_nodes"), MovieScene->GetEditorData().PinnedNodes, Writer);
			WriteStringArrayField(TEXT("solo_nodes"), MovieScene->GetEditorData().SoloNodes, Writer);
			WriteStringArrayField(TEXT("mute_nodes"), MovieScene->GetEditorData().MuteNodes, Writer);

			Writer->WriteArrayStart(TEXT("node_groups"));
			for (UMovieSceneNodeGroup* NodeGroup : MovieScene->GetNodeGroups())
			{
				if (NodeGroup == nullptr)
				{
					continue;
				}

				TArray<FString> Nodes;
				for (const FString& NodePath : NodeGroup->GetNodes())
				{
					Nodes.Add(NodePath);
				}
				Nodes.Sort();

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), NodeGroup->GetName().ToString());
				Writer->WriteValue(TEXT("enable_filter"), NodeGroup->GetEnableFilter());
				WriteStringArrayField(TEXT("nodes"), Nodes, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportWorld(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UWorld* World = Cast<UWorld>(Asset);
		if (World == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a World.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.World and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantWorldStreamingLevelExport> StreamingLevels;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectWorldStreamingLevels(World, StreamingLevels);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			const AWorldSettings* WorldSettings = World->GetWorldSettings(false, false);
			const ULevel* CurrentLevel = World->GetCurrentLevel();

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("world_type"), GetWorldTypeName(static_cast<EWorldType::Type>(World->WorldType)));
			Writer->WriteValue(TEXT("level_count"), World->GetNumLevels());
			Writer->WriteValue(TEXT("is_partitioned_world"), World->IsPartitionedWorld());
			Writer->WriteValue(TEXT("persistent_level_actor_count"), CountValidActors(World->PersistentLevel));
			Writer->WriteValue(TEXT("streaming_level_count"), StreamingLevels.Num());
			Writer->WriteValue(TEXT("current_level"), CurrentLevel != nullptr ? CurrentLevel->GetOutermost()->GetName() : FString());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("world_settings"));
			Writer->WriteValue(TEXT("class"), WorldSettings != nullptr ? WorldSettings->GetClass()->GetPathName() : FString());
			if (WorldSettings != nullptr)
			{
				Writer->WriteValue(TEXT("world_to_meters"), WorldSettings->WorldToMeters);
				Writer->WriteValue(TEXT("enable_world_bounds_checks"), WorldSettings->AreWorldBoundsChecksEnabled());
				Writer->WriteValue(TEXT("kill_z"), WorldSettings->KillZ);
				Writer->WriteValue(TEXT("global_gravity_set"), WorldSettings->bGlobalGravitySet != 0);
				Writer->WriteValue(TEXT("world_gravity_z"), GetWorldGlobalGravityZForExport(WorldSettings));
				Writer->WriteValue(TEXT("default_game_mode"), WorldSettings->DefaultGameMode != nullptr ? WorldSettings->DefaultGameMode->GetPathName() : FString());
			}
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("streaming_levels"));
			for (const FUnrealAssistantWorldStreamingLevelExport& StreamingLevel : StreamingLevels)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("package_name"), StreamingLevel.PackageName);
				Writer->WriteValue(TEXT("should_be_loaded"), StreamingLevel.bShouldBeLoaded);
				Writer->WriteValue(TEXT("should_be_visible"), StreamingLevel.bShouldBeVisible);
				Writer->WriteValue(TEXT("should_be_visible_in_editor"), StreamingLevel.bShouldBeVisibleInEditor);
				Writer->WriteIdentifierPrefix(TEXT("level_transform"));
				WriteTransformObject(StreamingLevel.Transform, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportPhysicsAsset(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UPhysicsAsset* PhysicsAsset = Cast<UPhysicsAsset>(Asset);
		if (PhysicsAsset == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a PhysicsAsset.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.PhysicsAsset and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantPhysicsBodyExport> Bodies;
		TArray<FUnrealAssistantPhysicsConstraintExport> Constraints;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			PhysicsAsset->UpdateBodySetupIndexMap();
			CollectPhysicsBodies(PhysicsAsset, Bodies);

			Constraints.Reserve(PhysicsAsset->ConstraintSetup.Num());
			for (const TObjectPtr<UPhysicsConstraintTemplate>& ConstraintTemplate : PhysicsAsset->ConstraintSetup)
			{
				if (ConstraintTemplate == nullptr)
				{
					continue;
				}

				Constraints.Add({
					ConstraintTemplate->DefaultInstance.JointName.ToString(),
					ConstraintTemplate->DefaultInstance.GetChildBoneName().ToString(),
					ConstraintTemplate->DefaultInstance.GetParentBoneName().ToString(),
					ConstraintTemplate->DefaultInstance.IsCollisionDisabled(),
					GetLinearConstraintMotionName(ConstraintTemplate->DefaultInstance.GetLinearXMotion()),
					GetLinearConstraintMotionName(ConstraintTemplate->DefaultInstance.GetLinearYMotion()),
					GetLinearConstraintMotionName(ConstraintTemplate->DefaultInstance.GetLinearZMotion()),
					GetAngularConstraintMotionName(ConstraintTemplate->DefaultInstance.GetAngularSwing1Motion()),
					GetAngularConstraintMotionName(ConstraintTemplate->DefaultInstance.GetAngularSwing2Motion()),
					GetAngularConstraintMotionName(ConstraintTemplate->DefaultInstance.GetAngularTwistMotion())
				});
			}
			Algo::Sort(Constraints, [](const FUnrealAssistantPhysicsConstraintExport& Left, const FUnrealAssistantPhysicsConstraintExport& Right)
			{
				if (Left.Name == Right.Name)
				{
					if (Left.ChildBone == Right.ChildBone)
					{
						return Left.ParentBone < Right.ParentBone;
					}
					return Left.ChildBone < Right.ChildBone;
				}

				return Left.Name < Right.Name;
			});
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("body_count"), Bodies.Num());
			Writer->WriteValue(TEXT("constraint_count"), Constraints.Num());
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("bodies"));
			for (const FUnrealAssistantPhysicsBodyExport& Body : Bodies)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Body.Name);
				Writer->WriteValue(TEXT("consider_for_bounds"), Body.bConsiderForBounds);
				Writer->WriteValue(TEXT("double_sided_geometry"), Body.bDoubleSidedGeometry);
				Writer->WriteValue(TEXT("simple_physical_material"), Body.SimplePhysicalMaterial);
				Writer->WriteValue(TEXT("sphere_count"), Body.SphereCount);
				Writer->WriteValue(TEXT("box_count"), Body.BoxCount);
				Writer->WriteValue(TEXT("capsule_count"), Body.CapsuleCount);
				Writer->WriteValue(TEXT("convex_count"), Body.ConvexCount);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("constraints"));
			for (const FUnrealAssistantPhysicsConstraintExport& Constraint : Constraints)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Constraint.Name);
				Writer->WriteValue(TEXT("child_bone"), Constraint.ChildBone);
				Writer->WriteValue(TEXT("parent_bone"), Constraint.ParentBone);
				Writer->WriteValue(TEXT("disable_collision"), Constraint.bDisableCollision);
				Writer->WriteValue(TEXT("linear_x_motion"), Constraint.LinearXMotion);
				Writer->WriteValue(TEXT("linear_y_motion"), Constraint.LinearYMotion);
				Writer->WriteValue(TEXT("linear_z_motion"), Constraint.LinearZMotion);
				Writer->WriteValue(TEXT("angular_swing1_motion"), Constraint.AngularSwing1Motion);
				Writer->WriteValue(TEXT("angular_swing2_motion"), Constraint.AngularSwing2Motion);
				Writer->WriteValue(TEXT("angular_twist_motion"), Constraint.AngularTwistMotion);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportWidgetBlueprint(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UWidgetBlueprint* WidgetBlueprint = Cast<UWidgetBlueprint>(Asset);
		if (WidgetBlueprint == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a WidgetBlueprint.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/UMGEditor.WidgetBlueprint and that it can load inside the editor.");
			return false;
		}

		if (WidgetBlueprint->GeneratedClass == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("WidgetBlueprint is missing a generated class and cannot be exported.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Open or compile the WidgetBlueprint inside Unreal Editor, then retry the export.");
			return false;
		}

		UWidgetBlueprintGeneratedClass* WidgetBlueprintClass = Cast<UWidgetBlueprintGeneratedClass>(WidgetBlueprint->GeneratedClass);
		if (WidgetBlueprintClass == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("WidgetBlueprint generated class could not be resolved as a WidgetBlueprintGeneratedClass.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Compile the WidgetBlueprint and retry the export.");
			return false;
		}

		UWidgetTree* WidgetTree = WidgetBlueprintClass->GetWidgetTreeArchetype();

		TArray<FUnrealAssistantBlueprintVariableExport> Variables;
		TArray<FUnrealAssistantBlueprintGraphExport> UbergraphPages;
		TArray<FUnrealAssistantBlueprintGraphExport> FunctionGraphs;
		TArray<FUnrealAssistantBlueprintGraphExport> DelegateSignatureGraphs;
		TArray<FUnrealAssistantBlueprintGraphExport> MacroGraphs;
		TArray<FString> ImplementedInterfaces;
		TArray<FDelegateEditorBinding> Bindings;
		TArray<UWidgetAnimation*> Animations;
		bool bHasLatentActions = false;
		bool bHasAnimations = false;
		bool bClassRequiresNativeTick = false;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectBlueprintVariables(WidgetBlueprint, Variables);
			CollectBlueprintGraphs(WidgetBlueprint->UbergraphPages, UbergraphPages);
			CollectBlueprintGraphs(WidgetBlueprint->FunctionGraphs, FunctionGraphs);
			CollectBlueprintGraphs(WidgetBlueprint->DelegateSignatureGraphs, DelegateSignatureGraphs);
			CollectBlueprintGraphs(WidgetBlueprint->MacroGraphs, MacroGraphs);
			CollectBlueprintImplementedInterfaces(WidgetBlueprint, ImplementedInterfaces);
			Bindings = WidgetBlueprint->Bindings;
			Animations.Reserve(WidgetBlueprint->Animations.Num());
			for (const TObjectPtr<UWidgetAnimation>& Animation : WidgetBlueprint->Animations)
			{
				if (Animation != nullptr)
				{
					Animations.Add(Animation);
				}
			}

			Algo::Sort(Bindings, [](const FDelegateEditorBinding& Left, const FDelegateEditorBinding& Right)
			{
				if (Left.ObjectName == Right.ObjectName)
				{
					return Left.PropertyName.LexicalLess(Right.PropertyName);
				}
				return Left.ObjectName < Right.ObjectName;
			});

			Algo::Sort(Animations, [](const UWidgetAnimation* Left, const UWidgetAnimation* Right)
			{
				if (Left == nullptr || Right == nullptr)
				{
					return Left != nullptr;
				}
				return Left->GetName() < Right->GetName();
			});

			WidgetBlueprint->UpdateTickabilityStats(bHasLatentActions, bHasAnimations, bClassRequiresNativeTick);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("generated_class"), WidgetBlueprint->GeneratedClass->GetPathName());
		Writer->WriteValue(TEXT("parent_class"), WidgetBlueprint->ParentClass != nullptr ? WidgetBlueprint->ParentClass->GetPathName() : FString());
		Writer->WriteValue(TEXT("compile_status"), GetBlueprintCompileStatusString(WidgetBlueprint));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("palette_category"), WidgetBlueprint->PaletteCategory);
			Writer->WriteValue(TEXT("can_call_initialized_without_player_context"), WidgetBlueprint->bCanCallInitializedWithoutPlayerContext);
			Writer->WriteValue(TEXT("has_latent_actions"), bHasLatentActions);
			Writer->WriteValue(TEXT("has_animations"), bHasAnimations);
			Writer->WriteValue(TEXT("class_requires_native_tick"), bClassRequiresNativeTick);
			Writer->WriteValue(TEXT("root_widget_name"), WidgetTree != nullptr && WidgetTree->RootWidget != nullptr ? WidgetTree->RootWidget->GetName() : FString());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("variables"));
			for (const FUnrealAssistantBlueprintVariableExport& Variable : Variables)
			{
				Writer->WriteObjectStart(*Variable.Name);
				Writer->WriteValue(TEXT("type"), Variable.Type);
				Writer->WriteIdentifierPrefix(TEXT("default_value"));
				WriteExportValue(Variable.DefaultValue, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("widget_tree"));
			TSet<const UWidget*> VisitedWidgets;
			Writer->WriteIdentifierPrefix(TEXT("root"));
			WriteWidgetNode(WidgetTree != nullptr ? WidgetTree->RootWidget : nullptr, VisitedWidgets, Writer);
			Writer->WriteArrayStart(TEXT("named_slot_bindings"));
			if (WidgetTree != nullptr)
			{
				TArray<FName> SlotNames;
				WidgetTree->GetSlotNames(SlotNames);
				Algo::Sort(SlotNames, [](const FName& Left, const FName& Right)
				{
					return Left.LexicalLess(Right);
				});

				for (const FName SlotName : SlotNames)
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("slot_name"), SlotName.ToString());
					Writer->WriteIdentifierPrefix(TEXT("content"));
					WriteWidgetNode(WidgetTree->GetContentForSlot(SlotName), VisitedWidgets, Writer);
					Writer->WriteObjectEnd();
				}
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("bindings"));
			for (const FDelegateEditorBinding& Binding : Bindings)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("object_name"), Binding.ObjectName);
				Writer->WriteValue(TEXT("property_name"), Binding.PropertyName.ToString());
				Writer->WriteValue(TEXT("function_name"), Binding.FunctionName.ToString());
				Writer->WriteValue(TEXT("source_property"), Binding.SourceProperty.ToString());
				Writer->WriteValue(TEXT("source_path"), Binding.SourcePath.GetDisplayText().ToString());
				Writer->WriteValue(TEXT("member_guid"), GetGuidString(Binding.MemberGuid));
				Writer->WriteValue(TEXT("kind"), GetEnumValueName(Binding.Kind));
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("animations"));
			for (const UWidgetAnimation* Animation : Animations)
			{
				if (Animation == nullptr)
				{
					continue;
				}

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Animation->GetName());
				Writer->WriteValue(TEXT("display_label"), Animation->GetDisplayLabel());
				Writer->WriteValue(TEXT("start_time"), Animation->GetStartTime());
				Writer->WriteValue(TEXT("end_time"), Animation->GetEndTime());

				Writer->WriteArrayStart(TEXT("bindings"));
				for (const FWidgetAnimationBinding& Binding : Animation->GetBindings())
				{
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("widget_name"), Binding.WidgetName.ToString());
					Writer->WriteValue(TEXT("slot_widget_name"), Binding.SlotWidgetName.ToString());
					Writer->WriteValue(TEXT("animation_guid"), GetGuidString(Binding.AnimationGuid));
					Writer->WriteValue(TEXT("is_root_widget"), Binding.bIsRootWidget);
					Writer->WriteValue(TEXT("resolver_function"), Binding.DynamicBinding.Function != nullptr ? Binding.DynamicBinding.Function->GetName() : Binding.DynamicBinding.CompiledFunctionName.ToString());
					Writer->WriteObjectEnd();
				}
				Writer->WriteArrayEnd();

				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("graphs"));
			Writer->WriteArrayStart(TEXT("ubergraph_pages"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : UbergraphPages)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("function_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : FunctionGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("delegate_signature_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : DelegateSignatureGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("macro_graphs"));
			for (const FUnrealAssistantBlueprintGraphExport& Graph : MacroGraphs)
			{
				WriteBlueprintGraphObject(Graph, Writer);
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("implemented_interfaces"), ImplementedInterfaces, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), WidgetBlueprint->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportNiagaraSystem(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UNiagaraSystem* NiagaraSystem = Cast<UNiagaraSystem>(Asset);
		if (NiagaraSystem == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a NiagaraSystem.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Niagara.NiagaraSystem and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantNiagaraParameterExport> UserParameters;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectNiagaraUserParameters(NiagaraSystem->GetExposedParameters(), UserParameters);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			const TOptional<float> MaxDeltaTime = NiagaraSystem->GetMaxDeltaTime();

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("emitter_count"), NiagaraSystem->GetNumEmitters());
			Writer->WriteValue(TEXT("user_parameter_count"), UserParameters.Num());
			Writer->WriteValue(TEXT("determinism"), NiagaraSystem->NeedsDeterminism());
			Writer->WriteValue(TEXT("random_seed"), NiagaraSystem->GetRandomSeed());
			Writer->WriteValue(TEXT("warmup_time"), NiagaraSystem->GetWarmupTime());
			Writer->WriteValue(TEXT("warmup_tick_count"), NiagaraSystem->GetWarmupTickCount());
			Writer->WriteValue(TEXT("warmup_tick_delta"), NiagaraSystem->GetWarmupTickDelta());
			Writer->WriteValue(TEXT("has_fixed_tick_delta"), NiagaraSystem->HasFixedTickDelta());
			Writer->WriteValue(TEXT("fixed_tick_delta_time"), NiagaraSystem->GetFixedTickDeltaTime());
			Writer->WriteValue(TEXT("fixed_bounds_enabled"), NiagaraSystem->bFixedBounds);
			Writer->WriteValue(TEXT("is_valid"), NiagaraSystem->IsValid());
			Writer->WriteValue(TEXT("is_ready_to_run"), NiagaraSystem->IsReadyToRun());
			Writer->WriteValue(TEXT("has_max_delta_time"), MaxDeltaTime.IsSet());
			if (MaxDeltaTime.IsSet())
			{
				Writer->WriteValue(TEXT("max_delta_time"), MaxDeltaTime.GetValue());
			}
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("fixed_bounds"));
			Writer->WriteValue(TEXT("enabled"), NiagaraSystem->bFixedBounds);
			Writer->WriteIdentifierPrefix(TEXT("box"));
			WriteBoxObject(NiagaraSystem->GetFixedBounds(), Writer);
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("emitters"));
			for (const FNiagaraEmitterHandle& EmitterHandle : NiagaraSystem->GetEmitterHandles())
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), EmitterHandle.GetName().ToString());
				Writer->WriteValue(TEXT("id"), GetGuidString(EmitterHandle.GetId()));
				Writer->WriteValue(TEXT("id_name"), EmitterHandle.GetIdName().ToString());
				Writer->WriteValue(TEXT("enabled"), EmitterHandle.GetIsEnabled());
				Writer->WriteValue(TEXT("mode"), GetEnumValueName(EmitterHandle.GetEmitterMode()));
				Writer->WriteValue(TEXT("unique_instance_name"), EmitterHandle.GetUniqueInstanceName());

				const FVersionedNiagaraEmitter Instance = EmitterHandle.GetInstance();
				Writer->WriteValue(TEXT("instance_object"), GetStableAssetReference(Instance.Emitter));
				Writer->WriteValue(TEXT("version"), GetGuidString(Instance.Version));

				if (const FVersionedNiagaraEmitterData* EmitterData = EmitterHandle.GetEmitterData())
				{
					int32 RendererCount = 0;
					EmitterData->ForEachRenderer([&RendererCount](const auto&)
					{
						++RendererCount;
					});

					Writer->WriteValue(TEXT("local_space"), EmitterData->bLocalSpace);
					Writer->WriteValue(TEXT("determinism"), EmitterData->bDeterminism);
					Writer->WriteValue(TEXT("random_seed"), EmitterData->RandomSeed);
					Writer->WriteValue(TEXT("interpolated_spawn_mode"), GetEnumValueName(EmitterData->InterpolatedSpawnMode));
					Writer->WriteValue(TEXT("sim_target"), GetEnumValueName(EmitterData->SimTarget));
					Writer->WriteValue(TEXT("calculate_bounds_mode"), GetEnumValueName(EmitterData->CalculateBoundsMode));
					Writer->WriteValue(TEXT("requires_persistent_ids"), EmitterData->bRequiresPersistentIDs);
					Writer->WriteValue(TEXT("max_gpu_particles_spawn_per_frame"), EmitterData->MaxGPUParticlesSpawnPerFrame);
					Writer->WriteValue(TEXT("allocation_mode"), GetEnumValueName(EmitterData->AllocationMode));
					Writer->WriteValue(TEXT("pre_allocation_count"), EmitterData->PreAllocationCount);
					Writer->WriteValue(TEXT("dependency_count"), EmitterData->EmitterDependencies.Num());
					Writer->WriteValue(TEXT("event_handler_count"), EmitterData->EventHandlerScriptProps.Num());
					Writer->WriteValue(TEXT("renderer_count"), RendererCount);

					Writer->WriteIdentifierPrefix(TEXT("fixed_bounds"));
					WriteBoxObject(EmitterData->FixedBounds, Writer);

#if WITH_EDITORONLY_DATA
					Writer->WriteValue(TEXT("source_emitter"), GetStableAssetReference(EmitterData->GetParent().Emitter));
#endif
				}

				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("user_parameters"));
			for (const FUnrealAssistantNiagaraParameterExport& Parameter : UserParameters)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Parameter.Name);
				Writer->WriteValue(TEXT("type"), Parameter.Type);
				Writer->WriteValue(TEXT("type_name"), Parameter.TypeName);
				Writer->WriteValue(TEXT("value_format"), Parameter.ValueFormat);
				Writer->WriteValue(TEXT("write_supported"), Parameter.bWriteSupported);
				Writer->WriteValue(TEXT("value"), Parameter.Value);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportNiagaraEmitter(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UNiagaraEmitter* NiagaraEmitter = Cast<UNiagaraEmitter>(Asset);
		if (NiagaraEmitter == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a NiagaraEmitter.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Niagara.NiagaraEmitter and that it can load inside the editor.");
			return false;
		}

		const FVersionedNiagaraEmitterData* EmitterData = NiagaraEmitter->GetLatestEmitterData();
		if (EmitterData == nullptr)
		{
			OutError.Code = TEXT("ASSET_NOT_READY");
			OutError.Message = TEXT("NiagaraEmitter is missing exposed version data and cannot be exported.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Open the NiagaraEmitter in Unreal Editor and save it, then retry the export.");
			return false;
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteValue(TEXT("unique_emitter_name"), NiagaraEmitter->GetUniqueEmitterName());
#if WITH_EDITORONLY_DATA
		Writer->WriteValue(TEXT("versioning_enabled"), NiagaraEmitter->IsVersioningEnabled());
		Writer->WriteValue(TEXT("is_inheritable"), NiagaraEmitter->bIsInheritable);
		Writer->WriteValue(TEXT("category"), NiagaraEmitter->Category.ToString());
		Writer->WriteValue(TEXT("library_visibility"), GetEnumValueName(NiagaraEmitter->LibraryVisibility));
		Writer->WriteValue(TEXT("template_asset_description"), NiagaraEmitter->TemplateAssetDescription.ToString());
		Writer->WriteValue(TEXT("thumbnail"), GetStableAssetReference(NiagaraEmitter->ThumbnailImage));
#endif
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
#if WITH_EDITORONLY_DATA
			const FNiagaraAssetVersion ExposedVersion = NiagaraEmitter->GetExposedVersion();
			TArray<FNiagaraAssetVersion> AvailableVersions = NiagaraEmitter->GetAllAvailableVersions();
			Algo::Sort(AvailableVersions);
#endif
			const FVersionedNiagaraEmitter ParentEmitter = EmitterData->GetParent();
			const FVersionedNiagaraEmitter ParentAtLastMerge = EmitterData->GetParentAtLastMerge();

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("local_space"), EmitterData->bLocalSpace);
			Writer->WriteValue(TEXT("determinism"), EmitterData->bDeterminism);
			Writer->WriteValue(TEXT("random_seed"), EmitterData->RandomSeed);
			Writer->WriteValue(TEXT("interpolated_spawn_mode"), GetEnumValueName(EmitterData->InterpolatedSpawnMode));
			Writer->WriteValue(TEXT("sim_target"), GetEnumValueName(EmitterData->SimTarget));
			Writer->WriteValue(TEXT("calculate_bounds_mode"), GetEnumValueName(EmitterData->CalculateBoundsMode));
			Writer->WriteValue(TEXT("requires_persistent_ids"), EmitterData->bRequiresPersistentIDs);
			Writer->WriteValue(TEXT("max_gpu_particles_spawn_per_frame"), EmitterData->MaxGPUParticlesSpawnPerFrame);
			Writer->WriteValue(TEXT("allocation_mode"), GetEnumValueName(EmitterData->AllocationMode));
			Writer->WriteValue(TEXT("pre_allocation_count"), EmitterData->PreAllocationCount);
			Writer->WriteValue(TEXT("renderer_count"), EmitterData->GetRenderers().Num());
			Writer->WriteValue(TEXT("event_handler_count"), EmitterData->GetEventHandlers().Num());
			Writer->WriteValue(TEXT("simulation_stage_count"), EmitterData->GetSimulationStages().Num());
			Writer->WriteValue(TEXT("dependency_count"), EmitterData->EmitterDependencies.Num());
#if WITH_EDITORONLY_DATA
			Writer->WriteValue(TEXT("attributes_to_preserve_count"), EmitterData->AttributesToPreserve.Num());
			Writer->WriteValue(TEXT("version_count"), AvailableVersions.Num());
			Writer->WriteValue(TEXT("exposed_version_guid"), GetGuidString(ExposedVersion.VersionGuid));
#endif
			Writer->WriteValue(TEXT("is_valid"), EmitterData->IsValid());
			Writer->WriteValue(TEXT("is_ready_to_run"), EmitterData->IsReadyToRun());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("fixed_bounds"));
			Writer->WriteIdentifierPrefix(TEXT("box"));
			WriteBoxObject(EmitterData->FixedBounds, Writer);
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("versioning"));
#if WITH_EDITORONLY_DATA
			Writer->WriteValue(TEXT("enabled"), NiagaraEmitter->IsVersioningEnabled());
			Writer->WriteObjectStart(TEXT("exposed_version"));
			Writer->WriteValue(TEXT("major"), ExposedVersion.MajorVersion);
			Writer->WriteValue(TEXT("minor"), ExposedVersion.MinorVersion);
			Writer->WriteValue(TEXT("guid"), GetGuidString(ExposedVersion.VersionGuid));
			Writer->WriteValue(TEXT("visible_in_selector"), ExposedVersion.bIsVisibleInVersionSelector);
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("available_versions"));
			for (const FNiagaraAssetVersion& Version : AvailableVersions)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("major"), Version.MajorVersion);
				Writer->WriteValue(TEXT("minor"), Version.MinorVersion);
				Writer->WriteValue(TEXT("guid"), GetGuidString(Version.VersionGuid));
				Writer->WriteValue(TEXT("visible_in_selector"), Version.bIsVisibleInVersionSelector);

				if (const FVersionedNiagaraEmitterData* VersionData = NiagaraEmitter->GetEmitterData(Version.VersionGuid))
				{
					Writer->WriteValue(TEXT("deprecated"), VersionData->bDeprecated);
					Writer->WriteValue(TEXT("version_change_description"), VersionData->VersionChangeDescription.ToString());
					Writer->WriteValue(TEXT("deprecation_message"), VersionData->DeprecationMessage.ToString());
				}

				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
#else
			Writer->WriteValue(TEXT("enabled"), false);
#endif
			Writer->WriteObjectStart(TEXT("parent_emitter"));
			Writer->WriteValue(TEXT("asset_path"), GetStableAssetReference(ParentEmitter.Emitter));
			Writer->WriteValue(TEXT("version_guid"), GetGuidString(ParentEmitter.Version));
			Writer->WriteObjectEnd();
			Writer->WriteObjectStart(TEXT("parent_at_last_merge"));
			Writer->WriteValue(TEXT("asset_path"), GetStableAssetReference(ParentAtLastMerge.Emitter));
			Writer->WriteValue(TEXT("version_guid"), GetGuidString(ParentAtLastMerge.Version));
			Writer->WriteObjectEnd();
#if WITH_EDITORONLY_DATA
			Writer->WriteValue(TEXT("graph_source"), GetStableAssetReference(EmitterData->GraphSource));
			Writer->WriteValue(TEXT("scratch_pad_container"), GetStableAssetReference(EmitterData->ScratchPads));
			Writer->WriteValue(TEXT("parent_scratch_pad_container"), GetStableAssetReference(EmitterData->ParentScratchPads));
			Writer->WriteArrayStart(TEXT("scratch_pad_scripts"));
			if (EmitterData->ScratchPads != nullptr)
			{
				for (const TObjectPtr<UNiagaraScript>& ScratchPadScript : EmitterData->ScratchPads->Scripts)
				{
					WriteNiagaraScriptObject(ScratchPadScript, Writer);
				}
			}
			Writer->WriteArrayEnd();
			Writer->WriteArrayStart(TEXT("parent_scratch_pad_scripts"));
			if (EmitterData->ParentScratchPads != nullptr)
			{
				for (const TObjectPtr<UNiagaraScript>& ScratchPadScript : EmitterData->ParentScratchPads->Scripts)
				{
					WriteNiagaraScriptObject(ScratchPadScript, Writer);
				}
			}
			Writer->WriteArrayEnd();
			WriteStringArrayField(TEXT("attributes_to_preserve"), EmitterData->AttributesToPreserve, Writer);
#endif
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("scripts"));
			Writer->WriteIdentifierPrefix(TEXT("particle_spawn"));
			WriteNiagaraScriptObject(EmitterData->SpawnScriptProps.Script, Writer, &EmitterData->Version.VersionGuid);
			Writer->WriteIdentifierPrefix(TEXT("particle_update"));
			WriteNiagaraScriptObject(EmitterData->UpdateScriptProps.Script, Writer, &EmitterData->Version.VersionGuid);
#if WITH_EDITORONLY_DATA
			Writer->WriteIdentifierPrefix(TEXT("emitter_spawn"));
			WriteNiagaraScriptObject(EmitterData->EmitterSpawnScriptProps.Script, Writer, &EmitterData->Version.VersionGuid);
			Writer->WriteIdentifierPrefix(TEXT("emitter_update"));
			WriteNiagaraScriptObject(EmitterData->EmitterUpdateScriptProps.Script, Writer, &EmitterData->Version.VersionGuid);
#endif
			Writer->WriteIdentifierPrefix(TEXT("gpu_compute"));
			WriteNiagaraScriptObject(EmitterData->GetGPUComputeScript(), Writer, &EmitterData->Version.VersionGuid);
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("dependencies"));
			for (const FNiagaraDataInterfaceEmitterBinding& Dependency : EmitterData->EmitterDependencies)
			{
				WriteNiagaraDataInterfaceEmitterBindingObject(Dependency, Writer);
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("renderers"));
			for (int32 RendererIndex = 0; RendererIndex < EmitterData->GetRenderers().Num(); ++RendererIndex)
			{
				const UNiagaraRendererProperties* Renderer = EmitterData->GetRenderers()[RendererIndex];
				if (Renderer == nullptr)
				{
					continue;
				}

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("index"), RendererIndex);
				Writer->WriteValue(TEXT("name"), Renderer->GetName());
				Writer->WriteValue(TEXT("class"), Renderer->GetClass()->GetPathName());
				Writer->WriteValue(TEXT("object_path"), Renderer->GetPathName());
				Writer->WriteValue(TEXT("enabled"), Renderer->GetIsEnabled());
				Writer->WriteValue(TEXT("active"), Renderer->GetIsActive());
				Writer->WriteValue(TEXT("source_mode"), GetEnumValueName(Renderer->GetCurrentSourceMode()));
				Writer->WriteValue(TEXT("sort_order_hint"), Renderer->SortOrderHint);
				Writer->WriteValue(TEXT("motion_vector_setting"), GetEnumValueName(Renderer->MotionVectorSetting));
				Writer->WriteValue(TEXT("allow_in_cull_proxies"), Renderer->bAllowInCullProxies);
				Writer->WriteValue(TEXT("outer_emitter_version"), GetGuidString(Renderer->OuterEmitterVersion));

				Writer->WriteIdentifierPrefix(TEXT("renderer_enabled_binding"));
				WriteNiagaraVariableAttributeBindingObject(Renderer->RendererEnabledBinding, Writer);

				Writer->WriteArrayStart(TEXT("bound_attributes"));
				for (const FNiagaraVariable& BoundAttribute : Renderer->GetBoundAttributes())
				{
					WriteNiagaraVariableObject(BoundAttribute, Writer);
				}
				Writer->WriteArrayEnd();

				Writer->WriteIdentifierPrefix(TEXT("properties"));
				WriteReflectedEditableUObjectPropertiesObject(Renderer, Writer, 3);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("event_handlers"));
			for (int32 EventHandlerIndex = 0; EventHandlerIndex < EmitterData->GetEventHandlers().Num(); ++EventHandlerIndex)
			{
				const FNiagaraEventScriptProperties& EventHandler = EmitterData->GetEventHandlers()[EventHandlerIndex];
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("index"), EventHandlerIndex);
				Writer->WriteValue(TEXT("execution_mode"), GetEnumValueName(EventHandler.ExecutionMode));
				Writer->WriteValue(TEXT("spawn_number"), static_cast<uint32>(EventHandler.SpawnNumber));
				Writer->WriteValue(TEXT("max_events_per_frame"), static_cast<uint32>(EventHandler.MaxEventsPerFrame));
				Writer->WriteValue(TEXT("source_emitter_id"), GetGuidString(EventHandler.SourceEmitterID));
				Writer->WriteValue(TEXT("source_event_name"), EventHandler.SourceEventName.ToString());
				Writer->WriteValue(TEXT("random_spawn_number"), EventHandler.bRandomSpawnNumber);
				Writer->WriteValue(TEXT("min_spawn_number"), static_cast<uint32>(EventHandler.MinSpawnNumber));
				Writer->WriteValue(TEXT("update_attribute_initial_values"), EventHandler.UpdateAttributeInitialValues);

				Writer->WriteIdentifierPrefix(TEXT("script"));
				WriteNiagaraScriptObject(EventHandler.Script, Writer, &EmitterData->Version.VersionGuid);

				Writer->WriteArrayStart(TEXT("event_receivers"));
				for (const FNiagaraEventReceiverProperties& Receiver : EventHandler.EventReceivers)
				{
					WriteNiagaraEventReceiverObject(Receiver, Writer);
				}
				Writer->WriteArrayEnd();

				Writer->WriteArrayStart(TEXT("event_generators"));
				for (const FNiagaraEventGeneratorProperties& Generator : EventHandler.EventGenerators)
				{
					WriteNiagaraEventGeneratorObject(Generator, Writer);
				}
				Writer->WriteArrayEnd();

				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("simulation_stages"));
			for (int32 StageIndex = 0; StageIndex < EmitterData->GetSimulationStages().Num(); ++StageIndex)
			{
				const UNiagaraSimulationStageBase* Stage = EmitterData->GetSimulationStages()[StageIndex];
				if (Stage == nullptr)
				{
					continue;
				}

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("index"), StageIndex);
				Writer->WriteValue(TEXT("name"), Stage->SimulationStageName.ToString());
				Writer->WriteValue(TEXT("class"), Stage->GetClass()->GetPathName());
				Writer->WriteValue(TEXT("object_path"), Stage->GetPathName());
				Writer->WriteValue(TEXT("enabled"), Stage->bEnabled);
				Writer->WriteIdentifierPrefix(TEXT("script"));
				WriteNiagaraScriptObject(Stage->Script, Writer, &EmitterData->Version.VersionGuid);
				Writer->WriteIdentifierPrefix(TEXT("properties"));
				WriteReflectedEditableUObjectPropertiesObject(Stage, Writer, 3);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("renderer_bindings"));
			WriteNiagaraParameterStoreArray(EmitterData->RendererBindings, Writer);
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), NiagaraEmitter->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportNiagaraParameterCollection(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		UNiagaraParameterCollection* ParameterCollection = Cast<UNiagaraParameterCollection>(Asset);
		if (ParameterCollection == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as a NiagaraParameterCollection.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Niagara.NiagaraParameterCollection and that it can load inside the editor.");
			return false;
		}

		const UNiagaraParameterCollectionInstance* DefaultInstance = ParameterCollection->GetDefaultInstance();
		const FNiagaraParameterStore* DefaultParameterStore = DefaultInstance != nullptr ? &DefaultInstance->GetParameterStore() : nullptr;

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			const TArray<FNiagaraVariable>& Parameters = ParameterCollection->GetParameters();

			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("namespace"), ParameterCollection->GetNamespace().ToString());
			Writer->WriteValue(TEXT("full_namespace"), ParameterCollection->GetFullNamespaceName().ToString());
			Writer->WriteValue(TEXT("parameter_count"), Parameters.Num());
			Writer->WriteValue(TEXT("source_material_collection"), GetStableAssetReference(ParameterCollection->GetSourceCollection()));
			Writer->WriteValue(TEXT("has_default_instance"), DefaultInstance != nullptr);
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("parameters"));
			for (const FNiagaraVariable& Parameter : Parameters)
			{
				const FNiagaraVariable FriendlyParameter = ParameterCollection->FriendlyParameterFromCollectionParameter(Parameter);

				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("full_name"), Parameter.GetName().ToString());
				Writer->WriteValue(TEXT("friendly_name"), FriendlyParameter.GetName().ToString());
				Writer->WriteValue(TEXT("type"), Parameter.GetType().GetNameText().ToString());
				Writer->WriteValue(TEXT("write_supported"), IsSupportedNiagaraParameterCollectionDefinitionType(Parameter));
				if (DefaultParameterStore != nullptr)
				{
					if (Parameter.IsDataInterface())
					{
						Writer->WriteValue(TEXT("default_value"), GetStableAssetReference(DefaultParameterStore->GetDataInterface(Parameter)));
					}
					else if (Parameter.IsUObject())
					{
						Writer->WriteValue(TEXT("default_value"), GetStableAssetReference(DefaultParameterStore->GetUObject(Parameter)));
					}
					else if (const uint8* ValuePtr = DefaultParameterStore->GetParameterData(Parameter))
					{
						Writer->WriteValue(TEXT("default_value"), Parameter.GetType().ToString(ValuePtr));
					}
				}
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteObjectStart(TEXT("default_instance"));
			Writer->WriteValue(TEXT("object_path"), DefaultInstance != nullptr ? DefaultInstance->GetPathName() : FString());
			Writer->WriteValue(TEXT("is_default_instance"), DefaultInstance != nullptr ? DefaultInstance->IsDefaultInstance() : false);
			Writer->WriteValue(TEXT("overridden_parameter_count"), DefaultInstance != nullptr ? DefaultInstance->OverridenParameters.Num() : 0);

			Writer->WriteArrayStart(TEXT("overridden_parameters"));
			if (DefaultInstance != nullptr)
			{
				for (const FNiagaraVariable& OverriddenParameter : DefaultInstance->OverridenParameters)
				{
					const FNiagaraVariable FriendlyParameter = ParameterCollection->FriendlyParameterFromCollectionParameter(OverriddenParameter);
					Writer->WriteObjectStart();
					Writer->WriteValue(TEXT("full_name"), OverriddenParameter.GetName().ToString());
					Writer->WriteValue(TEXT("friendly_name"), FriendlyParameter.GetName().ToString());
					Writer->WriteValue(TEXT("type"), OverriddenParameter.GetType().GetNameText().ToString());
					Writer->WriteObjectEnd();
				}
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("parameters"));
			if (DefaultParameterStore != nullptr)
			{
				WriteNiagaraParameterStoreArray(*DefaultParameterStore, Writer);
			}
			Writer->WriteArrayEnd();
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("editor_state"));
			Writer->WriteValue(TEXT("is_dirty"), ParameterCollection->GetOutermost()->IsDirty());
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}

	bool ExportGeneric(
		const FAssetData& AssetData,
		UObject* Asset,
		const FUnrealAssistantAssetSupport& Support,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult)
	{
		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		if (Asset != nullptr)
		{
			Writer->WriteValue(TEXT("object_class"), Asset->GetClass()->GetPathName());
			Writer->WriteValue(TEXT("object_path"), Asset->GetPathName());
			Writer->WriteValue(TEXT("is_asset"), Asset->IsAsset());
		}
		Writer->WriteObjectEnd();

		WriteAssetRegistryTagsField(AssetData, TEXT("asset_registry_tags"), Writer);

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("object_summary"));
			Writer->WriteValue(TEXT("loaded"), Asset != nullptr);
			if (Asset != nullptr)
			{
				Writer->WriteValue(TEXT("class_name"), Asset->GetClass()->GetName());
				Writer->WriteValue(TEXT("package_dirty"), Asset->GetOutermost()->IsDirty());
				Writer->WriteValue(TEXT("package_name"), Asset->GetOutermost()->GetName());
			}
			Writer->WriteObjectEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}
}

FUnrealAssistantAssetSupport FUnrealAssistantAssetExporter::DescribeSupport(const FAssetData& AssetData)
{
	if (!AssetData.IsValid())
	{
		return {};
	}

	const FUnrealAssistantAssetSupport DirectSupport = DescribeSupportFromAssetClass(AssetData.AssetClassPath.ToString());
	if (DirectSupport.bCanExport && DirectSupport.ExportProfile != TEXT("generic"))
	{
		return DirectSupport;
	}

	if (AssetData.IsInstanceOf(UInputAction::StaticClass(), EResolveClass::Yes))
	{
		return DescribeSupportFromAssetClass(InputActionAssetClass);
	}

	if (AssetData.IsInstanceOf(UInputMappingContext::StaticClass(), EResolveClass::Yes))
	{
		return DescribeSupportFromAssetClass(InputMappingContextAssetClass);
	}

	if (AssetData.IsInstanceOf(UPrimaryDataAsset::StaticClass(), EResolveClass::Yes))
	{
		return DescribeSupportFromAssetClass(PrimaryDataAssetAssetClass);
	}

	if (AssetData.IsInstanceOf(UDataAsset::StaticClass(), EResolveClass::Yes))
	{
		return DescribeSupportFromAssetClass(DataAssetAssetClass);
	}

	return DirectSupport;
}

bool FUnrealAssistantAssetExporter::Export(
	const FAssetData& AssetData,
	UObject* Asset,
	const FString& ExportMode,
	FUnrealAssistantAssetExportResult& OutResult,
	FUnrealAssistantCommandError& OutError)
{
	if (!IsSupportedExportMode(ExportMode))
	{
		OutError.Code = TEXT("INVALID_REQUEST");
		OutError.Message = FString::Printf(TEXT("Unsupported export_mode '%s'."), *ExportMode);
		OutError.Path = TEXT("export_mode");
		OutError.Hint = TEXT("Use metadata_only, editable_view or bridge_full.");
		return false;
	}

	const FString AssetClass = AssetData.AssetClassPath.ToString();
	const FUnrealAssistantAssetSupport Support = DescribeSupport(AssetData);
	if (!Support.bCanExport)
	{
		OutError.Code = TEXT("UNSUPPORTED_ASSET");
		OutError.Message = FString::Printf(TEXT("Asset class '%s' is not supported by export_asset_json."), *AssetClass);
		OutError.AssetPath = AssetData.PackageName.ToString();
		OutError.Hint = TEXT("Use inspect_asset to see which bridge capabilities are available for the asset.");
		return false;
	}

	if (AssetClass == BlueprintAssetClass)
	{
		return ExportBlueprint(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == AnimBlueprintAssetClass)
	{
		return ExportAnimBlueprint(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == ControlRigBlueprintAssetClass)
	{
		return ExportControlRigBlueprint(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == AnimMontageAssetClass)
	{
		return ExportAnimMontage(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == Texture2DAssetClass)
	{
		return ExportTexture2D(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == TextureRenderTarget2DAssetClass)
	{
		return ExportTextureRenderTarget2D(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (IsMaterialFunctionAssetClass(AssetClass))
	{
		return ExportMaterialFunction(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == MaterialParameterCollectionAssetClass)
	{
		return ExportMaterialParameterCollection(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == MaterialAssetClass)
	{
		return ExportMaterial(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == MaterialInstanceAssetClass)
	{
		return ExportMaterialInstance(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == StaticMeshAssetClass)
	{
		return ExportStaticMesh(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == SkeletalMeshAssetClass)
	{
		return ExportSkeletalMesh(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == SkeletonAssetClass)
	{
		return ExportSkeleton(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == AnimSequenceAssetClass)
	{
		return ExportAnimSequence(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == BlendSpaceAssetClass)
	{
		return ExportBlendSpace(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == CurveFloatAssetClass)
	{
		return ExportCurveFloat(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == CurveLinearColorAssetClass)
	{
		return ExportCurveLinearColor(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == BehaviorTreeAssetClass)
	{
		return ExportBehaviorTree(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == BlackboardDataAssetClass)
	{
		return ExportBlackboardData(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == StateTreeAssetClass)
	{
		return ExportStateTree(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (Asset != nullptr && Asset->IsA(UInputAction::StaticClass()))
	{
		return ExportInputAction(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (Asset != nullptr && Asset->IsA(UInputMappingContext::StaticClass()))
	{
		return ExportInputMappingContext(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (Asset != nullptr && Asset->IsA(UPrimaryDataAsset::StaticClass()))
	{
		return ExportDataAsset(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (Asset != nullptr && Asset->IsA(UDataAsset::StaticClass()))
	{
		return ExportDataAsset(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == LevelSequenceAssetClass)
	{
		return ExportLevelSequence(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == WorldAssetClass)
	{
		return ExportWorld(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == PhysicsAssetClass)
	{
		return ExportPhysicsAsset(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == WidgetBlueprintAssetClass)
	{
		return ExportWidgetBlueprint(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == NiagaraEmitterAssetClass)
	{
		return ExportNiagaraEmitter(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == NiagaraParameterCollectionAssetClass)
	{
		return ExportNiagaraParameterCollection(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == NiagaraSystemAssetClass)
	{
		return ExportNiagaraSystem(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	return ExportGeneric(AssetData, Asset, Support, ExportMode, OutResult);
}
