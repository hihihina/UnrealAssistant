#include "Export/UnrealAssistantAssetExporter.h"

#include "Algo/Sort.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetData.h"
#include "Components/ActorComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/Blueprint.h"
#include "Engine/Level.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PixelFormat.h"
#include "Protocol/UnrealAssistantProtocolTypes.h"
#include "Serialization/JsonWriter.h"
#include "SubobjectData.h"
#include "SubobjectDataHandle.h"
#include "SubobjectDataSubsystem.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* BlueprintAssetClass = TEXT("/Script/Engine.Blueprint");
	constexpr const TCHAR* AnimMontageAssetClass = TEXT("/Script/Engine.AnimMontage");
	constexpr const TCHAR* AnimSequenceAssetClass = TEXT("/Script/Engine.AnimSequence");
	constexpr const TCHAR* BlendSpaceAssetClass = TEXT("/Script/Engine.BlendSpace");
	constexpr const TCHAR* Texture2DAssetClass = TEXT("/Script/Engine.Texture2D");
	constexpr const TCHAR* MaterialAssetClass = TEXT("/Script/Engine.Material");
	constexpr const TCHAR* MaterialInstanceAssetClass = TEXT("/Script/Engine.MaterialInstanceConstant");
	constexpr const TCHAR* StaticMeshAssetClass = TEXT("/Script/Engine.StaticMesh");
	constexpr const TCHAR* SkeletalMeshAssetClass = TEXT("/Script/Engine.SkeletalMesh");
	constexpr const TCHAR* SkeletonAssetClass = TEXT("/Script/Engine.Skeleton");
	constexpr const TCHAR* WorldAssetClass = TEXT("/Script/Engine.World");
	constexpr const TCHAR* PhysicsAssetClass = TEXT("/Script/Engine.PhysicsAsset");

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
		TArray<FUnrealAssistantBlueprintComponentPropertyExport> Properties;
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
	};

	struct FUnrealAssistantMeshMaterialSlotExport
	{
		FString SlotName;
		FString ImportedSlotName;
		FString MaterialReference;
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

	struct FUnrealAssistantPhysicsConstraintExport
	{
		FString Name;
		FString ChildBone;
		FString ParentBone;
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

	FUnrealAssistantAssetSupport DescribeSupportFromAssetClass(const FString& AssetClass)
	{
		if (AssetClass.IsEmpty())
		{
			return {};
		}

		if (AssetClass == BlueprintAssetClass)
		{
			return MakeSupport(TEXT("Blueprint"), TEXT("deep_structured"), {
				TEXT("/defaults"),
				TEXT("/variables"),
				TEXT("/components")
			});
		}

		if (AssetClass == AnimMontageAssetClass)
		{
			return MakeSupport(TEXT("AnimMontage"), TEXT("deep_structured"), {
				TEXT("/defaults")
			});
		}

		if (AssetClass == Texture2DAssetClass)
		{
			return MakeSupport(TEXT("Texture2D"), TEXT("summary_structured"), {});
		}

		if (AssetClass == MaterialAssetClass)
		{
			return MakeSupport(TEXT("Material"), TEXT("summary_structured"), {});
		}

		if (AssetClass == MaterialInstanceAssetClass)
		{
			return MakeSupport(TEXT("MaterialInstance"), TEXT("summary_structured"), {});
		}

		if (AssetClass == StaticMeshAssetClass)
		{
			return MakeSupport(TEXT("StaticMesh"), TEXT("summary_structured"), {});
		}

		if (AssetClass == SkeletalMeshAssetClass)
		{
			return MakeSupport(TEXT("SkeletalMesh"), TEXT("summary_structured"), {});
		}

		if (AssetClass == SkeletonAssetClass)
		{
			return MakeSupport(TEXT("Skeleton"), TEXT("summary_structured"), {});
		}

		if (AssetClass == AnimSequenceAssetClass)
		{
			return MakeSupport(TEXT("AnimSequence"), TEXT("summary_structured"), {});
		}

		if (AssetClass == BlendSpaceAssetClass)
		{
			return MakeSupport(TEXT("BlendSpace"), TEXT("summary_structured"), {});
		}

		if (AssetClass == WorldAssetClass)
		{
			return MakeSupport(TEXT("World"), TEXT("summary_structured"), {});
		}

		if (AssetClass == PhysicsAssetClass)
		{
			return MakeSupport(TEXT("PhysicsAsset"), TEXT("summary_structured"), {});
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

	void WriteAnimNotifyArray(
		const TCHAR* FieldName,
		const TArray<FUnrealAssistantAnimNotifyExport>& Notifies,
		bool bIncludeDuration,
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

			FString ComponentId = Data.GetVariableName().ToString();
			if (ComponentId.IsEmpty())
			{
				ComponentId = ComponentTemplate->GetName();
			}
			if (ComponentId.IsEmpty())
			{
				ComponentId = FString::Printf(TEXT("%s_%08X"), *ComponentTemplate->GetClass()->GetName(), GetTypeHash(ComponentKey));
			}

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
			ComponentExport.Id = MoveTemp(ComponentId);
			ComponentExport.DisplayName = Data.GetDisplayString();
			ComponentExport.ClassPath = ComponentTemplate->GetClass()->GetPathName();
			ComponentExport.Origin = MoveTemp(Origin);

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

			OutComponents.Add(MoveTemp(ComponentExport));
		}

		Algo::Sort(OutComponents, [](const FUnrealAssistantBlueprintComponentExport& Left, const FUnrealAssistantBlueprintComponentExport& Right)
		{
			return Left.Id < Right.Id;
		});
	}

	void CollectAnimNotifyExports(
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
			OutNotifies.Add(MoveTemp(NotifyExport));
		}

		Algo::Sort(OutNotifies, [](const FUnrealAssistantAnimNotifyExport& Left, const FUnrealAssistantAnimNotifyExport& Right)
		{
			if (Left.Time == Right.Time)
			{
				return Left.Name < Right.Name;
			}

			return Left.Time < Right.Time;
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
				GetStableAssetReference(StaticMaterial.MaterialInterface)
			});
		}

		Algo::Sort(OutSlots, [](const FUnrealAssistantMeshMaterialSlotExport& Left, const FUnrealAssistantMeshMaterialSlotExport& Right)
		{
			return Left.SlotName < Right.SlotName;
		});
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
				GetStableAssetReference(Material.MaterialInterface)
			});
		}

		Algo::Sort(OutSlots, [](const FUnrealAssistantMeshMaterialSlotExport& Left, const FUnrealAssistantMeshMaterialSlotExport& Right)
		{
			return Left.SlotName < Right.SlotName;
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
		TArray<FString> ActorTags;
		bool bActorHiddenInGame = false;
		bool bCanBeDamaged = false;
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

		TArray<FUnrealAssistantBlueprintVariableExport> Variables;
		TArray<FUnrealAssistantBlueprintComponentExport> Components;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectBlueprintVariables(Blueprint, Variables);
			CollectBlueprintComponents(Blueprint, Components);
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

			CollectAnimNotifyExports(AnimMontage->Notifies, Notifies, false);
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

			WriteAnimNotifyArray(TEXT("notifies"), Notifies, false, Writer);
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
			Writer->WriteValue(TEXT("srgb"), Texture->SRGB);
			Writer->WriteValue(TEXT("lod_group"), UTexture::GetTextureGroupString(Texture->LODGroup));
			Writer->WriteValue(TEXT("mip_gen_settings"), UTexture::GetMipGenSettingsString(Texture->MipGenSettings));
			Writer->WriteValue(TEXT("address_x"), FString::FromInt(static_cast<int32>(Texture->AddressX)));
			Writer->WriteValue(TEXT("address_y"), FString::FromInt(static_cast<int32>(Texture->AddressY)));
			Writer->WriteValue(TEXT("virtual_texture_streaming"), Texture->VirtualTextureStreaming);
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
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectMaterialTextureReferences(Material, ReferencedTextures);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("blend_mode"), GetBlendModeName(Material->GetBlendMode()));
			Writer->WriteValue(TEXT("material_domain"), GetEnumValueName(static_cast<EMaterialDomain>(Material->MaterialDomain)));
			Writer->WriteValue(TEXT("two_sided"), Material->IsTwoSided());
			Writer->WriteValue(TEXT("uses_material_attributes"), Material->bUseMaterialAttributes);
			Writer->WriteValue(TEXT("opacity_mask_clip_value"), Material->GetOpacityMaskClipValue());
			Writer->WriteObjectEnd();

			WriteStringArrayField(TEXT("referenced_textures"), ReferencedTextures, Writer);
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
		Writer->WriteValue(TEXT("parent"), GetStableAssetReference(MaterialInstance->Parent));
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("blend_mode"), GetBlendModeName(MaterialInstance->GetBlendMode()));
			Writer->WriteValue(TEXT("two_sided"), MaterialInstance->IsTwoSided());
			Writer->WriteObjectEnd();

			Writer->WriteObjectStart(TEXT("parameter_overrides"));

			Writer->WriteArrayStart(TEXT("scalar"));
			for (const FUnrealAssistantScalarParameterExport& Parameter : ScalarParameters)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Parameter.Name);
				Writer->WriteValue(TEXT("value"), Parameter.Value);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("vector"));
			for (const FUnrealAssistantVectorParameterExport& Parameter : VectorParameters)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Parameter.Name);
				Writer->WriteIdentifierPrefix(TEXT("value"));
				WriteLinearColorObject(Parameter.Value, Writer);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			Writer->WriteArrayStart(TEXT("texture"));
			for (const FUnrealAssistantTextureParameterExport& Parameter : TextureParameters)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Parameter.Name);
				Writer->WriteValue(TEXT("value"), Parameter.Value);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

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
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectStaticMeshMaterialSlots(StaticMesh, MaterialSlots);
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
			Writer->WriteValue(TEXT("light_map_resolution"), StaticMesh->GetLightMapResolution());
			Writer->WriteValue(TEXT("nanite_enabled"), StaticMesh->IsNaniteEnabled());
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("material_slots"));
			for (const FUnrealAssistantMeshMaterialSlotExport& Slot : MaterialSlots)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("slot_name"), Slot.SlotName);
				Writer->WriteValue(TEXT("imported_slot_name"), Slot.ImportedSlotName);
				Writer->WriteValue(TEXT("material"), Slot.MaterialReference);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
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
		TArray<FString> SocketNames;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			CollectSkeletalMeshMaterialSlots(SkeletalMesh, MaterialSlots);

			TSet<FString> UniqueSockets;
			for (USkeletalMeshSocket* Socket : SkeletalMesh->GetActiveSocketList())
			{
				if (Socket != nullptr)
				{
					UniqueSockets.Add(Socket->SocketName.ToString());
				}
			}
			SocketNames.Reserve(UniqueSockets.Num());
			for (const FString& SocketName : UniqueSockets)
			{
				SocketNames.Add(SocketName);
			}
			Algo::Sort(SocketNames);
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
			Writer->WriteValue(TEXT("socket_count"), SocketNames.Num());
			Writer->WriteValue(TEXT("nanite_enabled"), SkeletalMesh->IsNaniteEnabled());
			Writer->WriteObjectEnd();

			Writer->WriteArrayStart(TEXT("material_slots"));
			for (const FUnrealAssistantMeshMaterialSlotExport& Slot : MaterialSlots)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("slot_name"), Slot.SlotName);
				Writer->WriteValue(TEXT("imported_slot_name"), Slot.ImportedSlotName);
				Writer->WriteValue(TEXT("material"), Slot.MaterialReference);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();

			WriteStringArrayField(TEXT("sockets"), SocketNames, Writer);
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

		TArray<FString> BoneNames;
		TArray<FString> SocketNames;
		TArray<FString> AnimationNotifyNames;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			const FReferenceSkeleton& ReferenceSkeleton = Skeleton->GetReferenceSkeleton();
			BoneNames.Reserve(ReferenceSkeleton.GetNum());
			for (int32 BoneIndex = 0; BoneIndex < ReferenceSkeleton.GetNum(); ++BoneIndex)
			{
				BoneNames.Add(ReferenceSkeleton.GetBoneName(BoneIndex).ToString());
			}

			SocketNames.Reserve(Skeleton->Sockets.Num());
			for (const TObjectPtr<USkeletalMeshSocket>& Socket : Skeleton->Sockets)
			{
				if (Socket != nullptr)
				{
					SocketNames.Add(Socket->SocketName.ToString());
				}
			}
			Algo::Sort(SocketNames);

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
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("bone_count"), BoneNames.Num());
			Writer->WriteValue(TEXT("socket_count"), SocketNames.Num());
			Writer->WriteValue(TEXT("animation_notify_count"), AnimationNotifyNames.Num());
			Writer->WriteObjectEnd();

			WriteStringArrayField(TEXT("bones"), BoneNames, Writer);
			WriteStringArrayField(TEXT("sockets"), SocketNames, Writer);
			WriteStringArrayField(TEXT("animation_notifies"), AnimationNotifyNames, Writer);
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
		TArray<FUnrealAssistantAnimNotifyExport> Notifies;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			if (const IAnimationDataModel* DataModel = AnimSequence->GetDataModel())
			{
				NumberOfFrames = DataModel->GetNumberOfFrames();
			}
			CollectAnimNotifyExports(AnimSequence->Notifies, Notifies, true);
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
			Writer->WriteValue(TEXT("rate_scale"), AnimSequence->RateScale);
			Writer->WriteObjectEnd();

			WriteAnimNotifyArray(TEXT("notifies"), Notifies, true, Writer);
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

		TArray<FString> StreamingLevelNames;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			StreamingLevelNames.Reserve(World->GetStreamingLevels().Num());
			for (ULevelStreaming* StreamingLevel : World->GetStreamingLevels())
			{
				if (StreamingLevel != nullptr)
				{
					StreamingLevelNames.Add(StreamingLevel->GetWorldAssetPackageName());
				}
			}
			Algo::Sort(StreamingLevelNames);
		}

		TSharedRef<TJsonWriter<>> Writer = BeginExportDocument(AssetData, Support, ExportMode, OutResult);
		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
		Writer->WriteValue(TEXT("export_profile"), Support.ExportProfile);
		Writer->WriteObjectEnd();

		if (!IsMetadataOnlyMode(ExportMode))
		{
			Writer->WriteObjectStart(TEXT("defaults"));
			Writer->WriteValue(TEXT("world_type"), GetWorldTypeName(static_cast<EWorldType::Type>(World->WorldType)));
			Writer->WriteValue(TEXT("persistent_level_actor_count"), CountValidActors(World->PersistentLevel));
			Writer->WriteValue(TEXT("streaming_level_count"), StreamingLevelNames.Num());
			Writer->WriteObjectEnd();

			WriteStringArrayField(TEXT("streaming_levels"), StreamingLevelNames, Writer);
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

		TArray<FString> BodyNames;
		TArray<FUnrealAssistantPhysicsConstraintExport> Constraints;
		if (!IsMetadataOnlyMode(ExportMode))
		{
			PhysicsAsset->UpdateBodySetupIndexMap();

			TArray<TPair<FName, int32>> SortedBodyNames;
			for (const TPair<FName, int32>& Pair : PhysicsAsset->BodySetupIndexMap)
			{
				SortedBodyNames.Emplace(Pair.Key, Pair.Value);
			}
			Algo::Sort(SortedBodyNames, [](const TPair<FName, int32>& Left, const TPair<FName, int32>& Right)
			{
				if (Left.Value == Right.Value)
				{
					return Left.Key.LexicalLess(Right.Key);
				}

				return Left.Value < Right.Value;
			});
			for (const TPair<FName, int32>& Pair : SortedBodyNames)
			{
				BodyNames.Add(Pair.Key.ToString());
			}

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
					ConstraintTemplate->DefaultInstance.GetParentBoneName().ToString()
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
			Writer->WriteValue(TEXT("body_count"), BodyNames.Num());
			Writer->WriteValue(TEXT("constraint_count"), Constraints.Num());
			Writer->WriteObjectEnd();

			WriteStringArrayField(TEXT("bodies"), BodyNames, Writer);

			Writer->WriteArrayStart(TEXT("constraints"));
			for (const FUnrealAssistantPhysicsConstraintExport& Constraint : Constraints)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Constraint.Name);
				Writer->WriteValue(TEXT("child_bone"), Constraint.ChildBone);
				Writer->WriteValue(TEXT("parent_bone"), Constraint.ParentBone);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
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

	return DescribeSupportFromAssetClass(AssetData.AssetClassPath.ToString());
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
	const FUnrealAssistantAssetSupport Support = DescribeSupportFromAssetClass(AssetClass);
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

	if (AssetClass == AnimMontageAssetClass)
	{
		return ExportAnimMontage(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == Texture2DAssetClass)
	{
		return ExportTexture2D(AssetData, Asset, Support, ExportMode, OutResult, OutError);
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

	if (AssetClass == WorldAssetClass)
	{
		return ExportWorld(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	if (AssetClass == PhysicsAssetClass)
	{
		return ExportPhysicsAsset(AssetData, Asset, Support, ExportMode, OutResult, OutError);
	}

	return ExportGeneric(AssetData, Asset, Support, ExportMode, OutResult);
}
