#include "Export/UnrealAssistantAssetExporter.h"

#include "Algo/Sort.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "AssetRegistry/AssetData.h"
#include "Components/ActorComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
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

	struct FUnrealAssistantMontageNotifyExport
	{
		FString Name;
		double Time = 0.0;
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

	FString GetStableAssetReference(const UObject* Object)
	{
		if (Object == nullptr)
		{
			return FString();
		}

		return Object->IsAsset() ? Object->GetOutermost()->GetName() : Object->GetPathName();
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

	bool ExportBlueprint(
		const FAssetData& AssetData,
		UBlueprint* Blueprint,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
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

		OutResult.AssetType = TEXT("Blueprint");
		OutResult.ExportMode = ExportMode;

		TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutResult.Json);
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("asset_path"), AssetData.PackageName.ToString());
		Writer->WriteValue(TEXT("asset_type"), OutResult.AssetType);
		Writer->WriteValue(TEXT("package_path"), AssetData.PackagePath.ToString());
		Writer->WriteValue(TEXT("asset_name"), AssetData.AssetName.ToString());

		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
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
		UAnimMontage* AnimMontage,
		const FString& ExportMode,
		FUnrealAssistantAssetExportResult& OutResult,
		FUnrealAssistantCommandError& OutError)
	{
		if (AnimMontage == nullptr)
		{
			OutError.Code = TEXT("ASSET_LOAD_FAILED");
			OutError.Message = TEXT("The requested asset could not be loaded as an AnimMontage.");
			OutError.AssetPath = AssetData.PackageName.ToString();
			OutError.Hint = TEXT("Confirm the asset class is /Script/Engine.AnimMontage and that it can load inside the editor.");
			return false;
		}

		TArray<FUnrealAssistantMontageSectionExport> Sections;
		TArray<FUnrealAssistantMontageNotifyExport> Notifies;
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

			Notifies.Reserve(AnimMontage->Notifies.Num());
			for (const FAnimNotifyEvent& NotifyEvent : AnimMontage->Notifies)
			{
				FString NotifyName;
				if (NotifyEvent.Notify != nullptr)
				{
					NotifyName = NotifyEvent.Notify->GetNotifyName();
				}
				else if (NotifyEvent.NotifyStateClass != nullptr)
				{
					NotifyName = NotifyEvent.NotifyStateClass->GetNotifyName();
				}
				else
				{
					NotifyName = NotifyEvent.NotifyName.ToString();
				}

				FUnrealAssistantMontageNotifyExport NotifyExport;
				NotifyExport.Name = MoveTemp(NotifyName);
				NotifyExport.Time = NotifyEvent.GetTime();
				Notifies.Add(MoveTemp(NotifyExport));
			}
			Algo::Sort(Notifies, [](const FUnrealAssistantMontageNotifyExport& Left, const FUnrealAssistantMontageNotifyExport& Right)
			{
				if (Left.Time == Right.Time)
				{
					return Left.Name < Right.Name;
				}

				return Left.Time < Right.Time;
			});
		}

		OutResult.AssetType = TEXT("AnimMontage");
		OutResult.ExportMode = ExportMode;

		TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutResult.Json);
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("asset_path"), AssetData.PackageName.ToString());
		Writer->WriteValue(TEXT("asset_type"), OutResult.AssetType);
		Writer->WriteValue(TEXT("package_path"), AssetData.PackagePath.ToString());
		Writer->WriteValue(TEXT("asset_name"), AssetData.AssetName.ToString());

		Writer->WriteObjectStart(TEXT("metadata"));
		Writer->WriteValue(TEXT("asset_class"), AssetData.AssetClassPath.ToString());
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

			Writer->WriteArrayStart(TEXT("notifies"));
			for (const FUnrealAssistantMontageNotifyExport& Notify : Notifies)
			{
				Writer->WriteObjectStart();
				Writer->WriteValue(TEXT("name"), Notify.Name);
				Writer->WriteValue(TEXT("time"), Notify.Time);
				Writer->WriteObjectEnd();
			}
			Writer->WriteArrayEnd();
		}

		Writer->WriteObjectEnd();
		Writer->Close();
		return true;
	}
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

	if (UBlueprint* Blueprint = Cast<UBlueprint>(Asset))
	{
		return ExportBlueprint(AssetData, Blueprint, ExportMode, OutResult, OutError);
	}

	if (UAnimMontage* AnimMontage = Cast<UAnimMontage>(Asset))
	{
		return ExportAnimMontage(AssetData, AnimMontage, ExportMode, OutResult, OutError);
	}

	OutError.Code = TEXT("UNSUPPORTED_ASSET");
	OutError.Message = FString::Printf(TEXT("Asset class '%s' is not supported by export_asset_json."), *AssetData.AssetClassPath.ToString());
	OutError.AssetPath = AssetData.PackageName.ToString();
	OutError.Hint = TEXT("Use inspect_asset to see which bridge capabilities are available for the asset.");
	return false;
}
