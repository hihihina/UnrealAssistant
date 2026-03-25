#include "ControlRig/UnrealAssistantControlRigBlueprintWriter.h"

#include "AssetRegistry/AssetData.h"
#include "ModularRigController.h"
#include "ControlRigBlueprint.h"
#include "ControlRig.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "Rigs/RigHierarchyController.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* ControlRigPatchHint = TEXT("Use export_asset_json first and patch active ControlRigBlueprint Layer 1 routes under /defaults, /variables, or /hierarchy, or exact Layer 2 routes /hierarchy/elements and /modules/references.");
	constexpr const TCHAR* ControlRigStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /hierarchy/elements or /modules/references blocks. Do not mix these exact Layer 2 structure routes with Layer 1 property routes in one request.");

	enum class EControlRigTargetKind : uint8
	{
		DefaultPreviewMesh,
		DefaultItemTypeDisplayName,
		DefaultCustomThumbnail,
		DefaultRuntimeMaximumArraySize,
		DefaultRuntimeEnableProfiling,
		DefaultCompileSurpressInfoMessages,
		DefaultCompileSurpressWarnings,
		DefaultCompileSurpressErrors,
		DefaultCompileEnablePinWatches,
		DefaultCompileWarnDeprecatedNodes,
		DefaultCompileWarnDuplicateEvents,
		DefaultGraphShowNodeInstructionIndex,
		DefaultGraphShowNodeRunCounts,
		DefaultGraphNodeRunLowerBound,
		DefaultGraphNodeRunLimit,
		DefaultGraphAutoDetermineRange,
		DefaultGraphTagDisplayMode,
		VariableDefaultValue,
		HierarchyLocalTransform,
		HierarchyGlobalTransform,
		HierarchyInitialLocalTransform,
		HierarchyInitialGlobalTransform,
		HierarchyControlShapeName,
		HierarchyControlShapeVisible,
		HierarchyControlShapeColor,
		HierarchyControlCurrentValue,
		HierarchyControlInitialValue,
		HierarchyControlIsTransientControl,
		HierarchyControlGroupWithParentControl,
		HierarchyControlRestrictSpaceSwitching,
		HierarchyCurveValue,
		HierarchyElementsStructure,
		ModuleReferencesStructure
	};

	struct FControlRigDefaultRouteSpec
	{
		const TCHAR* Path;
		EControlRigTargetKind Kind;
	};

	struct FResolvedControlRigPath
	{
		FString Path;
		EControlRigTargetKind Kind = EControlRigTargetKind::DefaultPreviewMesh;
		FString VariableName;
		FString ElementKey;
		int32 ArrayIndex = INDEX_NONE;
	};

	struct FCanonicalControlRigHierarchyControl
	{
		FString ControlType;
		FString AnimationType;
		FString ShapeName;
		FLinearColor ShapeColor = FLinearColor::White;
		FString CurrentValue;
		FString InitialValue;
		FString ControlEnum;
		FString PreferredRotationOrder;
		TArray<FString> DrivenControls;
		bool bShapeVisible = false;
		bool bIsTransientControl = false;
		bool bGroupWithParentControl = false;
		bool bRestrictSpaceSwitching = false;
		bool bIsAnimationChannel = false;
		bool bCanDriveControls = false;
	};

	struct FCanonicalControlRigHierarchyElement
	{
		FString Key;
		FString Name;
		FString DisplayName;
		FString Type;
		TArray<FString> Parents;
		TArray<FString> Children;
		FTransform LocalTransform = FTransform::Identity;
		FTransform GlobalTransform = FTransform::Identity;
		FTransform InitialLocalTransform = FTransform::Identity;
		FTransform InitialGlobalTransform = FTransform::Identity;
		TOptional<FCanonicalControlRigHierarchyControl> Control;
		TOptional<double> CurveValue;
		bool bSelected = false;
		bool bProcedural = false;
		bool bHasTransforms = false;
	};

	struct FCanonicalControlRigModuleReference
	{
		FString ModulePath;
		FString ReferencedModuleClass;
	};

	struct FUnrealAssistantControlRigPatchStep
	{
		FResolvedControlRigPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		FString StringValue;
		bool BoolValue = false;
		int32 IntValue = 0;
		double NumberValue = 0.0;
		FTransform TransformValue = FTransform::Identity;
		FLinearColor ColorValue = FLinearColor::White;
		USkeletalMesh* PreviewMeshValue = nullptr;
		ERigVMTagDisplayMode TagDisplayModeValue = ERigVMTagDisplayMode::All;
		FRigControlValue ControlValue;
		TArray<FCanonicalControlRigHierarchyElement> HierarchyElementsValue;
		TArray<FCanonicalControlRigModuleReference> ModuleReferencesValue;
	};

	bool TryParseRigElementKey(const FString& KeyString, FRigElementKey& OutKey, FString& OutReason);

	const FControlRigDefaultRouteSpec ControlRigDefaultRouteSpecs[] = {
		{ TEXT("/defaults/preview_mesh"), EControlRigTargetKind::DefaultPreviewMesh },
		{ TEXT("/defaults/item_type_display_name"), EControlRigTargetKind::DefaultItemTypeDisplayName },
		{ TEXT("/defaults/custom_thumbnail"), EControlRigTargetKind::DefaultCustomThumbnail },
		{ TEXT("/defaults/runtime_settings/maximum_array_size"), EControlRigTargetKind::DefaultRuntimeMaximumArraySize },
		{ TEXT("/defaults/runtime_settings/enable_profiling"), EControlRigTargetKind::DefaultRuntimeEnableProfiling },
		{ TEXT("/defaults/compile_settings/surpress_info_messages"), EControlRigTargetKind::DefaultCompileSurpressInfoMessages },
		{ TEXT("/defaults/compile_settings/surpress_warnings"), EControlRigTargetKind::DefaultCompileSurpressWarnings },
		{ TEXT("/defaults/compile_settings/surpress_errors"), EControlRigTargetKind::DefaultCompileSurpressErrors },
		{ TEXT("/defaults/compile_settings/enable_pin_watches"), EControlRigTargetKind::DefaultCompileEnablePinWatches },
		{ TEXT("/defaults/compile_settings/warn_about_deprecated_nodes"), EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes },
		{ TEXT("/defaults/compile_settings/warn_about_duplicate_events"), EControlRigTargetKind::DefaultCompileWarnDuplicateEvents },
		{ TEXT("/defaults/graph_display_settings/show_node_instruction_index"), EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex },
		{ TEXT("/defaults/graph_display_settings/show_node_run_counts"), EControlRigTargetKind::DefaultGraphShowNodeRunCounts },
		{ TEXT("/defaults/graph_display_settings/node_run_lower_bound"), EControlRigTargetKind::DefaultGraphNodeRunLowerBound },
		{ TEXT("/defaults/graph_display_settings/node_run_limit"), EControlRigTargetKind::DefaultGraphNodeRunLimit },
		{ TEXT("/defaults/graph_display_settings/auto_determine_range"), EControlRigTargetKind::DefaultGraphAutoDetermineRange },
		{ TEXT("/defaults/graph_display_settings/tag_display_mode"), EControlRigTargetKind::DefaultGraphTagDisplayMode }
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

	FString EncodeJsonPointerToken(const FString& Token)
	{
		FString Result = Token;
		Result.ReplaceInline(TEXT("~"), TEXT("~0"), ESearchCase::CaseSensitive);
		Result.ReplaceInline(TEXT("/"), TEXT("~1"), ESearchCase::CaseSensitive);
		return Result;
	}

	TArray<FString> TokenizePatchPath(const FString& Path)
	{
		TArray<FString> Tokens;
		NormalizePatchPath(Path).ParseIntoArray(Tokens, TEXT("/"), true);
		for (FString& Token : Tokens)
		{
			Token = DecodeJsonPointerToken(Token);
		}
		return Tokens;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = ControlRigPatchHint)
	{
		return { Code, Message, AssetPath, PatchPath, Hint };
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

	bool TryReadNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return FMath::IsFinite(OutNumber);
	}

	bool TryReadInt32(const TSharedPtr<FJsonValue>& Value, int32& OutInt, FString& OutReason)
	{
		double Number = 0.0;
		if (!TryReadNumber(Value, Number))
		{
			OutReason = TEXT("Expected a finite numeric value.");
			return false;
		}

		const double Rounded = FMath::RoundToDouble(Number);
		if (!FMath::IsNearlyEqual(Number, Rounded))
		{
			OutReason = TEXT("Expected an integer-compatible numeric value.");
			return false;
		}

		if (Rounded < static_cast<double>(MIN_int32) || Rounded > static_cast<double>(MAX_int32))
		{
			OutReason = TEXT("Numeric value is out of int32 range.");
			return false;
		}

		OutInt = static_cast<int32>(Rounded);
		return true;
	}

	bool TryReadLinearColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutColor, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a color object with finite r/g/b/a fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
		double R = 0.0;
		double G = 0.0;
		double B = 0.0;
		double A = 0.0;
		if (!ObjectValue.IsValid()
			|| !ObjectValue->TryGetNumberField(TEXT("r"), R)
			|| !ObjectValue->TryGetNumberField(TEXT("g"), G)
			|| !ObjectValue->TryGetNumberField(TEXT("b"), B)
			|| !ObjectValue->TryGetNumberField(TEXT("a"), A)
			|| !FMath::IsFinite(R)
			|| !FMath::IsFinite(G)
			|| !FMath::IsFinite(B)
			|| !FMath::IsFinite(A))
		{
			OutReason = TEXT("Color values must provide finite r/g/b/a numbers.");
			return false;
		}

		OutColor = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
		return true;
	}

	bool TryReadVectorValue(const TSharedPtr<FJsonValue>& Value, FVector& OutVector, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a vector object with finite x/y/z fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		if (!ObjectValue.IsValid()
			|| !ObjectValue->TryGetNumberField(TEXT("x"), X)
			|| !ObjectValue->TryGetNumberField(TEXT("y"), Y)
			|| !ObjectValue->TryGetNumberField(TEXT("z"), Z)
			|| !FMath::IsFinite(X)
			|| !FMath::IsFinite(Y)
			|| !FMath::IsFinite(Z))
		{
			OutReason = TEXT("Vector values must provide finite x/y/z numbers.");
			return false;
		}

		OutVector = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
		return true;
	}

	bool TryReadRotatorValue(const TSharedPtr<FJsonValue>& Value, FRotator& OutRotator, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a rotator object with finite pitch/yaw/roll fields.");
			return false;
		}

		const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
		double Pitch = 0.0;
		double Yaw = 0.0;
		double Roll = 0.0;
		if (!ObjectValue.IsValid()
			|| !ObjectValue->TryGetNumberField(TEXT("pitch"), Pitch)
			|| !ObjectValue->TryGetNumberField(TEXT("yaw"), Yaw)
			|| !ObjectValue->TryGetNumberField(TEXT("roll"), Roll)
			|| !FMath::IsFinite(Pitch)
			|| !FMath::IsFinite(Yaw)
			|| !FMath::IsFinite(Roll))
		{
			OutReason = TEXT("Rotator values must provide finite pitch/yaw/roll numbers.");
			return false;
		}

		OutRotator = FRotator(static_cast<float>(Pitch), static_cast<float>(Yaw), static_cast<float>(Roll));
		return true;
	}

	bool TryReadTransformValue(const TSharedPtr<FJsonValue>& Value, FTransform& OutTransform, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a transform object with location, rotation, and scale sub-objects.");
			return false;
		}

		const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
		if (!ObjectValue.IsValid())
		{
			OutReason = TEXT("Transform object is invalid.");
			return false;
		}

		const TSharedPtr<FJsonObject>* LocationObject = nullptr;
		const TSharedPtr<FJsonObject>* RotationObject = nullptr;
		const TSharedPtr<FJsonObject>* ScaleObject = nullptr;
		if (!ObjectValue->TryGetObjectField(TEXT("location"), LocationObject)
			|| !ObjectValue->TryGetObjectField(TEXT("rotation"), RotationObject)
			|| !ObjectValue->TryGetObjectField(TEXT("scale"), ScaleObject)
			|| LocationObject == nullptr
			|| RotationObject == nullptr
			|| ScaleObject == nullptr
			|| !LocationObject->IsValid()
			|| !RotationObject->IsValid()
			|| !ScaleObject->IsValid())
		{
			OutReason = TEXT("Transform objects must provide location, rotation, and scale objects.");
			return false;
		}

		FString ValueReason;
		FVector Location = FVector::ZeroVector;
		FVector Scale = FVector::OneVector;
		FRotator Rotation = FRotator::ZeroRotator;
		if (!TryReadVectorValue(MakeShared<FJsonValueObject>(*LocationObject), Location, ValueReason)
			|| !TryReadRotatorValue(MakeShared<FJsonValueObject>(*RotationObject), Rotation, ValueReason)
			|| !TryReadVectorValue(MakeShared<FJsonValueObject>(*ScaleObject), Scale, ValueReason))
		{
			OutReason = ValueReason;
			return false;
		}

		OutTransform = FTransform(Rotation, Location, Scale);
		OutTransform.NormalizeRotation();
		return true;
	}

	TSharedPtr<FJsonValue> MakeVectorJsonValue(const FVector& Vector)
	{
		TSharedPtr<FJsonObject> VectorObject = MakeShared<FJsonObject>();
		VectorObject->SetNumberField(TEXT("x"), Vector.X);
		VectorObject->SetNumberField(TEXT("y"), Vector.Y);
		VectorObject->SetNumberField(TEXT("z"), Vector.Z);
		return MakeShared<FJsonValueObject>(VectorObject);
	}

	TSharedPtr<FJsonValue> MakeRotatorJsonValue(const FRotator& Rotator)
	{
		TSharedPtr<FJsonObject> RotatorObject = MakeShared<FJsonObject>();
		RotatorObject->SetNumberField(TEXT("pitch"), Rotator.Pitch);
		RotatorObject->SetNumberField(TEXT("yaw"), Rotator.Yaw);
		RotatorObject->SetNumberField(TEXT("roll"), Rotator.Roll);
		return MakeShared<FJsonValueObject>(RotatorObject);
	}

	TSharedPtr<FJsonValue> MakeTransformJsonValue(const FTransform& Transform)
	{
		TSharedPtr<FJsonObject> TransformObject = MakeShared<FJsonObject>();
		TransformObject->SetField(TEXT("location"), MakeVectorJsonValue(Transform.GetLocation()));
		TransformObject->SetField(TEXT("rotation"), MakeRotatorJsonValue(Transform.Rotator()));
		TransformObject->SetField(TEXT("scale"), MakeVectorJsonValue(Transform.GetScale3D()));
		return MakeShared<FJsonValueObject>(TransformObject);
	}

	TSharedPtr<FJsonValue> MakeLinearColorJsonValue(const FLinearColor& Color)
	{
		TSharedPtr<FJsonObject> ColorObject = MakeShared<FJsonObject>();
		ColorObject->SetNumberField(TEXT("r"), Color.R);
		ColorObject->SetNumberField(TEXT("g"), Color.G);
		ColorObject->SetNumberField(TEXT("b"), Color.B);
		ColorObject->SetNumberField(TEXT("a"), Color.A);
		return MakeShared<FJsonValueObject>(ColorObject);
	}

	bool IsExplicitNullJsonValue(const TSharedPtr<FJsonValue>& Value)
	{
		return !Value.IsValid() || Value->Type == EJson::Null || Value->Type == EJson::None;
	}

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

	FString GetStableAssetReference(UObject* Object)
	{
		if (Object == nullptr)
		{
			return FString();
		}

		return Object->IsAsset() ? Object->GetOutermost()->GetName() : Object->GetPathName();
	}

	template <typename TObjectType>
	bool TryLoadTypedReference(const FString& ReferencePath, TObjectType*& OutObject, FString& OutReason)
	{
		OutObject = nullptr;
		if (ReferencePath.IsEmpty())
		{
			return true;
		}

		UObject* LoadedObject = FSoftObjectPath(ReferencePath).TryLoad();
		if (LoadedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced object '%s' could not be loaded."), *ReferencePath);
			return false;
		}

		OutObject = Cast<TObjectType>(LoadedObject);
		if (OutObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced object '%s' is not compatible with '%s'."), *ReferencePath, *TObjectType::StaticClass()->GetPathName());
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

	void SortUniqueStrings(TArray<FString>& Values)
	{
		Values.Sort([](const FString& Left, const FString& Right)
		{
			return Left < Right;
		});

		for (int32 Index = Values.Num() - 1; Index > 0; --Index)
		{
			if (Values[Index].Equals(Values[Index - 1], ESearchCase::CaseSensitive))
			{
				Values.RemoveAt(Index);
			}
		}
	}

	bool TryReadStringArray(const TSharedPtr<FJsonValue>& Value, TArray<FString>& OutValues, FString& OutReason)
	{
		OutValues.Reset();
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutReason = TEXT("Expected an array of strings.");
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Entry : Value->AsArray())
		{
			FString EntryString;
			if (!TryReadString(Entry, EntryString))
			{
				OutReason = TEXT("Expected every array entry to be a string.");
				return false;
			}

			EntryString.TrimStartAndEndInline();
			if (EntryString.IsEmpty())
			{
				OutReason = TEXT("Array entries cannot be empty strings.");
				return false;
			}

			OutValues.Add(MoveTemp(EntryString));
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeStringArrayJsonValue(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> ArrayValue;
		ArrayValue.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			ArrayValue.Add(MakeShared<FJsonValueString>(Value));
		}
		return MakeShared<FJsonValueArray>(ArrayValue);
	}

	bool TryParseEulerRotationOrderName(const FString& RequestedName, EEulerRotationOrder& OutValue, FString& OutCanonicalName)
	{
		static const TPair<const TCHAR*, EEulerRotationOrder> RotationOrders[] = {
			{ TEXT("XYZ"), EEulerRotationOrder::XYZ },
			{ TEXT("XZY"), EEulerRotationOrder::XZY },
			{ TEXT("YXZ"), EEulerRotationOrder::YXZ },
			{ TEXT("YZX"), EEulerRotationOrder::YZX },
			{ TEXT("ZXY"), EEulerRotationOrder::ZXY },
			{ TEXT("ZYX"), EEulerRotationOrder::ZYX }
		};

		for (const TPair<const TCHAR*, EEulerRotationOrder>& Entry : RotationOrders)
		{
			if (RequestedName.Equals(Entry.Key, ESearchCase::IgnoreCase))
			{
				OutValue = Entry.Value;
				OutCanonicalName = Entry.Key;
				return true;
			}
		}

		return false;
	}

	int32 CountModulePathDepth(const FString& ModulePath)
	{
		if (ModulePath.IsEmpty())
		{
			return 0;
		}

		int32 Depth = 1;
		for (TCHAR Character : ModulePath)
		{
			if (Character == FRigHierarchyModulePath::ModuleNameSuffixChar)
			{
				++Depth;
			}
		}
		return Depth;
	}

	TSharedPtr<FJsonValue> MakeCanonicalHierarchyElementsJsonValue(const TArray<FCanonicalControlRigHierarchyElement>& Elements)
	{
		TArray<TSharedPtr<FJsonValue>> ArrayValue;
		ArrayValue.Reserve(Elements.Num());
		for (const FCanonicalControlRigHierarchyElement& Element : Elements)
		{
			TSharedPtr<FJsonObject> ElementObject = MakeShared<FJsonObject>();
			ElementObject->SetStringField(TEXT("key"), Element.Key);
			ElementObject->SetStringField(TEXT("name"), Element.Name);
			ElementObject->SetStringField(TEXT("display_name"), Element.DisplayName);
			ElementObject->SetStringField(TEXT("type"), Element.Type);
			ElementObject->SetField(TEXT("parents"), MakeStringArrayJsonValue(Element.Parents));
			ElementObject->SetField(TEXT("children"), MakeStringArrayJsonValue(Element.Children));
			ElementObject->SetBoolField(TEXT("selected"), Element.bSelected);
			ElementObject->SetBoolField(TEXT("procedural"), Element.bProcedural);

			if (Element.bHasTransforms)
			{
				ElementObject->SetField(TEXT("local_transform"), MakeTransformJsonValue(Element.LocalTransform));
				ElementObject->SetField(TEXT("global_transform"), MakeTransformJsonValue(Element.GlobalTransform));
				ElementObject->SetField(TEXT("initial_local_transform"), MakeTransformJsonValue(Element.InitialLocalTransform));
				ElementObject->SetField(TEXT("initial_global_transform"), MakeTransformJsonValue(Element.InitialGlobalTransform));
			}

			if (Element.Control.IsSet())
			{
				const FCanonicalControlRigHierarchyControl& Control = Element.Control.GetValue();
				TSharedPtr<FJsonObject> ControlObject = MakeShared<FJsonObject>();
				ControlObject->SetStringField(TEXT("control_type"), Control.ControlType);
				ControlObject->SetStringField(TEXT("animation_type"), Control.AnimationType);
				ControlObject->SetStringField(TEXT("shape_name"), Control.ShapeName);
				ControlObject->SetBoolField(TEXT("shape_visible"), Control.bShapeVisible);
				ControlObject->SetField(TEXT("shape_color"), MakeLinearColorJsonValue(Control.ShapeColor));
				ControlObject->SetBoolField(TEXT("is_transient_control"), Control.bIsTransientControl);
				ControlObject->SetBoolField(TEXT("group_with_parent_control"), Control.bGroupWithParentControl);
				ControlObject->SetBoolField(TEXT("restrict_space_switching"), Control.bRestrictSpaceSwitching);
				ControlObject->SetBoolField(TEXT("is_animation_channel"), Control.bIsAnimationChannel);
				ControlObject->SetBoolField(TEXT("can_drive_controls"), Control.bCanDriveControls);
				ControlObject->SetStringField(TEXT("control_enum"), Control.ControlEnum);
				ControlObject->SetStringField(TEXT("preferred_rotation_order"), Control.PreferredRotationOrder);
				ControlObject->SetField(TEXT("driven_controls"), MakeStringArrayJsonValue(Control.DrivenControls));
				ControlObject->SetStringField(TEXT("current_value"), Control.CurrentValue);
				ControlObject->SetStringField(TEXT("initial_value"), Control.InitialValue);
				ElementObject->SetObjectField(TEXT("control"), ControlObject);
			}

			if (Element.CurveValue.IsSet())
			{
				ElementObject->SetNumberField(TEXT("curve_value"), Element.CurveValue.GetValue());
			}

			ArrayValue.Add(MakeShared<FJsonValueObject>(ElementObject));
		}

		return MakeShared<FJsonValueArray>(ArrayValue);
	}

	TSharedPtr<FJsonValue> MakeCanonicalModuleReferencesJsonValue(const TArray<FCanonicalControlRigModuleReference>& References)
	{
		TArray<TSharedPtr<FJsonValue>> ArrayValue;
		ArrayValue.Reserve(References.Num());
		for (const FCanonicalControlRigModuleReference& Reference : References)
		{
			TSharedPtr<FJsonObject> ObjectValue = MakeShared<FJsonObject>();
			ObjectValue->SetStringField(TEXT("module_path"), Reference.ModulePath);
			ObjectValue->SetStringField(TEXT("referenced_module_class"), Reference.ReferencedModuleClass);
			ArrayValue.Add(MakeShared<FJsonValueObject>(ObjectValue));
		}
		return MakeShared<FJsonValueArray>(ArrayValue);
	}

	bool TryGetObjectField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		const TSharedPtr<FJsonObject>* ObjectPtr = nullptr;
		if (!Object.IsValid() || !Object->TryGetObjectField(FieldName, ObjectPtr) || ObjectPtr == nullptr || !ObjectPtr->IsValid())
		{
			return false;
		}

		OutObject = *ObjectPtr;
		return true;
	}

	bool TryGetArrayObjectAt(const TArray<TSharedPtr<FJsonValue>>* Array, int32 Index, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (Array == nullptr || !Array->IsValidIndex(Index))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>& Entry = (*Array)[Index];
		if (!Entry.IsValid() || Entry->Type != EJson::Object)
		{
			return false;
		}

		OutObject = Entry->AsObject();
		return OutObject.IsValid();
	}

	bool TryGetArrayField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Object.IsValid()
			&& Object->TryGetArrayField(FieldName, OutArray)
			&& OutArray != nullptr;
	}

	bool TryGetDefaultsObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutObject)
	{
		return TryGetObjectField(Snapshot, TEXT("defaults"), OutObject);
	}

	bool TryGetVariablesObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutObject)
	{
		return TryGetObjectField(Snapshot, TEXT("variables"), OutObject);
	}

	bool TryGetHierarchyObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutObject)
	{
		return TryGetObjectField(Snapshot, TEXT("hierarchy"), OutObject);
	}

	bool TryGetModulesObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutObject)
	{
		return TryGetObjectField(Snapshot, TEXT("modules"), OutObject);
	}

	bool TryGetHierarchyElementsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		TSharedPtr<FJsonObject> HierarchyObject;
		return TryGetObjectField(Snapshot, TEXT("hierarchy"), HierarchyObject)
			&& HierarchyObject->TryGetArrayField(TEXT("elements"), OutArray)
			&& OutArray != nullptr;
	}

	bool TryGetModuleReferencesArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		TSharedPtr<FJsonObject> ModulesObject;
		return TryGetModulesObject(Snapshot, ModulesObject)
			&& TryGetArrayField(ModulesObject, TEXT("references"), OutArray);
	}

	const FControlRigDefaultRouteSpec* FindDefaultRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FControlRigDefaultRouteSpec& Spec : ControlRigDefaultRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	bool TryFindCaseInsensitiveFieldName(const TSharedPtr<FJsonObject>& Object, const FString& RequestedName, FString& OutCanonicalName)
	{
		OutCanonicalName.Reset();
		if (!Object.IsValid())
		{
			return false;
		}

		if (Object->Values.Contains(RequestedName))
		{
			OutCanonicalName = RequestedName;
			return true;
		}

		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Object->Values)
		{
			if (Pair.Key.Equals(RequestedName, ESearchCase::IgnoreCase))
			{
				if (!OutCanonicalName.IsEmpty())
				{
					return false;
				}

				OutCanonicalName = Pair.Key;
			}
		}

		return !OutCanonicalName.IsEmpty();
	}

	bool TryResolveVariableName(const TSharedPtr<FJsonObject>& Snapshot, const FString& Selector, FString& OutVariableName, FString& OutReason)
	{
		TSharedPtr<FJsonObject> VariablesObject;
		if (!TryGetVariablesObject(Snapshot, VariablesObject))
		{
			OutReason = TEXT("Preview snapshot is missing variables.");
			return false;
		}

		if (!TryFindCaseInsensitiveFieldName(VariablesObject, Selector, OutVariableName))
		{
			OutReason = FString::Printf(TEXT("Variable '%s' was not found in the preview snapshot."), *Selector);
			return false;
		}

		return true;
	}

	bool TryResolveHierarchyElement(const TSharedPtr<FJsonObject>& Snapshot, const FString& Selector, FResolvedControlRigPath& OutTarget, TSharedPtr<FJsonObject>& OutElementObject, FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Elements = nullptr;
		if (!TryGetHierarchyElementsArray(Snapshot, Elements))
		{
			OutReason = TEXT("Preview snapshot is missing hierarchy.elements.");
			return false;
		}

		int32 ArrayIndex = INDEX_NONE;
		if (LexTryParseString(ArrayIndex, *Selector))
		{
			if (!TryGetArrayObjectAt(Elements, ArrayIndex, OutElementObject))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element index '%s' is out of range."), *Selector);
				return false;
			}

			if (!OutElementObject->TryGetStringField(TEXT("key"), OutTarget.ElementKey) || OutTarget.ElementKey.IsEmpty())
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' is missing a stable key."), *Selector);
				return false;
			}

			OutTarget.ArrayIndex = ArrayIndex;
			return true;
		}

		TSharedPtr<FJsonObject> KeyMatch;
		int32 KeyMatchIndex = INDEX_NONE;
		TSharedPtr<FJsonObject> NameMatch;
		int32 NameMatchIndex = INDEX_NONE;
		bool bAmbiguousName = false;

		for (int32 Index = 0; Index < Elements->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> ElementObject;
			if (!TryGetArrayObjectAt(Elements, Index, ElementObject))
			{
				continue;
			}

			FString ElementKey;
			if (ElementObject->TryGetStringField(TEXT("key"), ElementKey) && ElementKey.Equals(Selector, ESearchCase::IgnoreCase))
			{
				KeyMatch = ElementObject;
				KeyMatchIndex = Index;
				break;
			}

			FString ElementName;
			if (ElementObject->TryGetStringField(TEXT("name"), ElementName) && ElementName.Equals(Selector, ESearchCase::IgnoreCase))
			{
				if (NameMatch.IsValid())
				{
					bAmbiguousName = true;
				}
				else
				{
					NameMatch = ElementObject;
					NameMatchIndex = Index;
				}
			}
		}

		if (KeyMatch.IsValid())
		{
			OutElementObject = KeyMatch;
			OutTarget.ArrayIndex = KeyMatchIndex;
			OutTarget.ElementKey = KeyMatch->GetStringField(TEXT("key"));
			return true;
		}

		if (bAmbiguousName)
		{
			OutReason = FString::Printf(TEXT("Hierarchy element selector '%s' is ambiguous. Use the stable element key instead."), *Selector);
			return false;
		}

		if (NameMatch.IsValid())
		{
			OutElementObject = NameMatch;
			OutTarget.ArrayIndex = NameMatchIndex;
			OutTarget.ElementKey = NameMatch->GetStringField(TEXT("key"));
			return true;
		}

		OutReason = FString::Printf(TEXT("Hierarchy element '%s' was not found in the preview snapshot."), *Selector);
		return false;
	}

	bool TryResolveDefaultRoute(const FString& Path, FResolvedControlRigPath& OutTarget, FString& OutReason)
	{
		OutTarget = {};
		const FControlRigDefaultRouteSpec* Spec = FindDefaultRouteSpec(Path);
		if (Spec == nullptr)
		{
			OutReason = TEXT("ControlRig defaults route is not in the active Layer 1 allowlist.");
			return false;
		}

		OutTarget.Path = Spec->Path;
		OutTarget.Kind = Spec->Kind;
		return true;
	}

	bool TryResolveVariableRoute(const TSharedPtr<FJsonObject>& Snapshot, const FString& Path, FResolvedControlRigPath& OutTarget, FString& OutReason)
	{
		OutTarget = {};
		const TArray<FString> Tokens = TokenizePatchPath(Path);
		if (Tokens.Num() != 3
			|| !Tokens[0].Equals(TEXT("variables"), ESearchCase::CaseSensitive)
			|| !Tokens[2].Equals(TEXT("default_value"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("ControlRig variable routes must use /variables/<variable>/default_value.");
			return false;
		}

		if (!TryResolveVariableName(Snapshot, Tokens[1], OutTarget.VariableName, OutReason))
		{
			return false;
		}

		OutTarget.Kind = EControlRigTargetKind::VariableDefaultValue;
		OutTarget.Path = FString::Printf(TEXT("/variables/%s/default_value"), *EncodeJsonPointerToken(OutTarget.VariableName));
		return true;
	}

	bool TryResolveHierarchyRoute(const TSharedPtr<FJsonObject>& Snapshot, const FString& Path, FResolvedControlRigPath& OutTarget, FString& OutReason)
	{
		OutTarget = {};
		const TArray<FString> Tokens = TokenizePatchPath(Path);
		if (Tokens.Num() < 4 || Tokens.Num() > 5
			|| !Tokens[0].Equals(TEXT("hierarchy"), ESearchCase::CaseSensitive)
			|| !Tokens[1].Equals(TEXT("elements"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("ControlRig hierarchy routes must use /hierarchy/elements/<element>/<field> or /hierarchy/elements/<element>/control/<field>.");
			return false;
		}

		TSharedPtr<FJsonObject> ElementObject;
		if (!TryResolveHierarchyElement(Snapshot, Tokens[2], OutTarget, ElementObject, OutReason))
		{
			return false;
		}

		const FString EncodedKey = EncodeJsonPointerToken(OutTarget.ElementKey);
		if (Tokens.Num() == 4)
		{
			if (Tokens[3].Equals(TEXT("local_transform"), ESearchCase::CaseSensitive))
			{
				OutTarget.Kind = EControlRigTargetKind::HierarchyLocalTransform;
			}
			else if (Tokens[3].Equals(TEXT("global_transform"), ESearchCase::CaseSensitive))
			{
				OutTarget.Kind = EControlRigTargetKind::HierarchyGlobalTransform;
			}
			else if (Tokens[3].Equals(TEXT("initial_local_transform"), ESearchCase::CaseSensitive))
			{
				OutTarget.Kind = EControlRigTargetKind::HierarchyInitialLocalTransform;
			}
			else if (Tokens[3].Equals(TEXT("initial_global_transform"), ESearchCase::CaseSensitive))
			{
				OutTarget.Kind = EControlRigTargetKind::HierarchyInitialGlobalTransform;
			}
			else if (Tokens[3].Equals(TEXT("curve_value"), ESearchCase::CaseSensitive))
			{
				if (!ElementObject->HasField(TEXT("curve_value")))
				{
					OutReason = TEXT("The selected hierarchy element does not export a curve_value field.");
					return false;
				}

				OutTarget.Kind = EControlRigTargetKind::HierarchyCurveValue;
			}
			else
			{
				OutReason = TEXT("Unsupported ControlRig hierarchy field.");
				return false;
			}

			OutTarget.Path = FString::Printf(TEXT("/hierarchy/elements/%s/%s"), *EncodedKey, *Tokens[3]);
			return true;
		}

		if (!Tokens[3].Equals(TEXT("control"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("Unsupported ControlRig hierarchy route.");
			return false;
		}

		TSharedPtr<FJsonObject> ControlObject;
		if (!TryGetObjectField(ElementObject, TEXT("control"), ControlObject))
		{
			OutReason = TEXT("The selected hierarchy element does not export a control object.");
			return false;
		}

		if (Tokens[4].Equals(TEXT("shape_name"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlShapeName;
		}
		else if (Tokens[4].Equals(TEXT("shape_visible"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlShapeVisible;
		}
		else if (Tokens[4].Equals(TEXT("shape_color"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlShapeColor;
		}
		else if (Tokens[4].Equals(TEXT("current_value"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlCurrentValue;
		}
		else if (Tokens[4].Equals(TEXT("initial_value"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlInitialValue;
		}
		else if (Tokens[4].Equals(TEXT("is_transient_control"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlIsTransientControl;
		}
		else if (Tokens[4].Equals(TEXT("group_with_parent_control"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlGroupWithParentControl;
		}
		else if (Tokens[4].Equals(TEXT("restrict_space_switching"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EControlRigTargetKind::HierarchyControlRestrictSpaceSwitching;
		}
		else
		{
			OutReason = TEXT("Unsupported ControlRig control field.");
			return false;
		}

		OutTarget.Path = FString::Printf(TEXT("/hierarchy/elements/%s/control/%s"), *EncodedKey, *Tokens[4]);
		return true;
	}

	bool TryResolveWritableRoute(const TSharedPtr<FJsonObject>& Snapshot, const FString& Path, FResolvedControlRigPath& OutTarget, FString& OutReason)
	{
		OutTarget = {};
		const FString NormalizedPath = NormalizePatchPath(Path);
		if (NormalizedPath.Equals(TEXT("/hierarchy/elements"), ESearchCase::CaseSensitive))
		{
			OutTarget.Path = NormalizedPath;
			OutTarget.Kind = EControlRigTargetKind::HierarchyElementsStructure;
			return true;
		}

		if (NormalizedPath.Equals(TEXT("/modules/references"), ESearchCase::CaseSensitive))
		{
			OutTarget.Path = NormalizedPath;
			OutTarget.Kind = EControlRigTargetKind::ModuleReferencesStructure;
			return true;
		}

		const TArray<FString> Tokens = TokenizePatchPath(Path);
		if (Tokens.IsEmpty())
		{
			OutReason = TEXT("Patch path is empty.");
			return false;
		}

		if (Tokens[0].Equals(TEXT("defaults"), ESearchCase::CaseSensitive))
		{
			return TryResolveDefaultRoute(Path, OutTarget, OutReason);
		}

		if (Tokens[0].Equals(TEXT("variables"), ESearchCase::CaseSensitive))
		{
			return TryResolveVariableRoute(Snapshot, Path, OutTarget, OutReason);
		}

		if (Tokens[0].Equals(TEXT("hierarchy"), ESearchCase::CaseSensitive))
		{
			return TryResolveHierarchyRoute(Snapshot, Path, OutTarget, OutReason);
		}

		if (Tokens[0].Equals(TEXT("modules"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("ControlRig Layer 2 module routes currently support exact /modules/references only.");
			return false;
		}

		OutReason = TEXT("ControlRig routes must start with /defaults, /variables, /hierarchy, or exact /modules/references.");
		return false;
	}

	bool TryGetRequiredObjectFieldValue(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* FieldName,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		OutValue.Reset();
		if (!Object.IsValid())
		{
			OutReason = TEXT("Encountered an invalid JSON object.");
			return false;
		}

		const TSharedPtr<FJsonValue>* ValuePtr = Object->Values.Find(FieldName);
		if (ValuePtr == nullptr || !ValuePtr->IsValid())
		{
			OutReason = FString::Printf(TEXT("Missing required field '%s'."), FieldName);
			return false;
		}

		OutValue = *ValuePtr;
		return true;
	}

	bool TryFindOptionalFieldValue(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* FieldName,
		TSharedPtr<FJsonValue>& OutValue)
	{
		OutValue.Reset();
		if (!Object.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* ValuePtr = Object->Values.Find(FieldName);
		if (ValuePtr == nullptr || !ValuePtr->IsValid())
		{
			return false;
		}

		OutValue = *ValuePtr;
		return true;
	}

	bool TryCanonicalizeHierarchyControlObject(
		const TSharedPtr<FJsonObject>& ControlObject,
		FCanonicalControlRigHierarchyControl& OutControl,
		FString& OutReason)
	{
		OutControl = {};

		TSharedPtr<FJsonValue> FieldValue;
		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("control_type"), FieldValue, OutReason)
			|| !TryReadString(FieldValue, OutControl.ControlType))
		{
			OutReason = TEXT("Control hierarchy entries require a string control_type.");
			return false;
		}

		int64 EnumValue = 0;
		FString CanonicalEnumName;
		if (!TryResolveEnumValueByName(StaticEnum<ERigControlType>(), OutControl.ControlType, EnumValue, CanonicalEnumName))
		{
			OutReason = FString::Printf(TEXT("Unsupported control_type '%s'."), *OutControl.ControlType);
			return false;
		}
		OutControl.ControlType = CanonicalEnumName;

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("animation_type"), FieldValue, OutReason)
			|| !TryReadString(FieldValue, OutControl.AnimationType))
		{
			OutReason = TEXT("Control hierarchy entries require a string animation_type.");
			return false;
		}

		if (!TryResolveEnumValueByName(StaticEnum<ERigControlAnimationType>(), OutControl.AnimationType, EnumValue, CanonicalEnumName))
		{
			OutReason = FString::Printf(TEXT("Unsupported animation_type '%s'."), *OutControl.AnimationType);
			return false;
		}
		OutControl.AnimationType = CanonicalEnumName;

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("shape_name"), FieldValue, OutReason)
			|| !TryReadString(FieldValue, OutControl.ShapeName))
		{
			OutReason = TEXT("Control hierarchy entries require a string shape_name.");
			return false;
		}

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("shape_visible"), FieldValue, OutReason)
			|| !TryReadBool(FieldValue, OutControl.bShapeVisible))
		{
			OutReason = TEXT("Control hierarchy entries require a boolean shape_visible.");
			return false;
		}

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("shape_color"), FieldValue, OutReason)
			|| !TryReadLinearColorValue(FieldValue, OutControl.ShapeColor, OutReason))
		{
			OutReason = FString::Printf(TEXT("Control hierarchy shape_color is invalid: %s"), *OutReason);
			return false;
		}

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("is_transient_control"), FieldValue, OutReason)
			|| !TryReadBool(FieldValue, OutControl.bIsTransientControl))
		{
			OutReason = TEXT("Control hierarchy entries require a boolean is_transient_control.");
			return false;
		}

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("group_with_parent_control"), FieldValue, OutReason)
			|| !TryReadBool(FieldValue, OutControl.bGroupWithParentControl))
		{
			OutReason = TEXT("Control hierarchy entries require a boolean group_with_parent_control.");
			return false;
		}

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("restrict_space_switching"), FieldValue, OutReason)
			|| !TryReadBool(FieldValue, OutControl.bRestrictSpaceSwitching))
		{
			OutReason = TEXT("Control hierarchy entries require a boolean restrict_space_switching.");
			return false;
		}

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("current_value"), FieldValue, OutReason)
			|| !TryReadString(FieldValue, OutControl.CurrentValue))
		{
			OutReason = TEXT("Control hierarchy entries require a string current_value.");
			return false;
		}

		if (!TryGetRequiredObjectFieldValue(ControlObject, TEXT("initial_value"), FieldValue, OutReason)
			|| !TryReadString(FieldValue, OutControl.InitialValue))
		{
			OutReason = TEXT("Control hierarchy entries require a string initial_value.");
			return false;
		}

		if (TryFindOptionalFieldValue(ControlObject, TEXT("control_enum"), FieldValue))
		{
			if (!TryReadString(FieldValue, OutControl.ControlEnum))
			{
				OutReason = TEXT("Control hierarchy control_enum must be a string.");
				return false;
			}
		}

		if (TryFindOptionalFieldValue(ControlObject, TEXT("preferred_rotation_order"), FieldValue))
		{
			if (!TryReadString(FieldValue, OutControl.PreferredRotationOrder))
			{
				OutReason = TEXT("Control hierarchy preferred_rotation_order must be a string.");
				return false;
			}

			EEulerRotationOrder RotationOrder = EEulerRotationOrder::YZX;
			if (!TryParseEulerRotationOrderName(OutControl.PreferredRotationOrder, RotationOrder, CanonicalEnumName))
			{
				OutReason = FString::Printf(TEXT("Unsupported preferred_rotation_order '%s'."), *OutControl.PreferredRotationOrder);
				return false;
			}
			OutControl.PreferredRotationOrder = CanonicalEnumName;
		}
		else
		{
			OutControl.PreferredRotationOrder = TEXT("YZX");
		}

		if (TryFindOptionalFieldValue(ControlObject, TEXT("driven_controls"), FieldValue))
		{
			if (!TryReadStringArray(FieldValue, OutControl.DrivenControls, OutReason))
			{
				OutReason = FString::Printf(TEXT("Control hierarchy driven_controls is invalid: %s"), *OutReason);
				return false;
			}
			SortUniqueStrings(OutControl.DrivenControls);
		}

		const bool bDerivedAnimationChannel = OutControl.AnimationType.Equals(TEXT("AnimationChannel"), ESearchCase::CaseSensitive);
		const bool bDerivedCanDriveControls =
			OutControl.AnimationType.Equals(TEXT("ProxyControl"), ESearchCase::CaseSensitive)
			|| OutControl.AnimationType.Equals(TEXT("AnimationControl"), ESearchCase::CaseSensitive);

		OutControl.bIsAnimationChannel = bDerivedAnimationChannel;
		OutControl.bCanDriveControls = bDerivedCanDriveControls;

		if (TryFindOptionalFieldValue(ControlObject, TEXT("is_animation_channel"), FieldValue))
		{
			bool bRequestedValue = false;
			if (!TryReadBool(FieldValue, bRequestedValue) || bRequestedValue != bDerivedAnimationChannel)
			{
				OutReason = TEXT("Control hierarchy is_animation_channel does not match the requested animation_type.");
				return false;
			}
		}

		if (TryFindOptionalFieldValue(ControlObject, TEXT("can_drive_controls"), FieldValue))
		{
			bool bRequestedValue = false;
			if (!TryReadBool(FieldValue, bRequestedValue) || bRequestedValue != bDerivedCanDriveControls)
			{
				OutReason = TEXT("Control hierarchy can_drive_controls does not match the requested animation_type.");
				return false;
			}
		}

		return true;
	}

	bool TryCanonicalizeHierarchyElementsValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FCanonicalControlRigHierarchyElement>& OutElements,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutElements.Reset();
		OutCanonicalValue = MakeShared<FJsonValueNull>();

		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("Exact /hierarchy/elements expects an array of exported hierarchy element objects.");
			return false;
		}

		TMap<FString, int32> ElementIndexByKey;
		TMap<FString, TArray<FString>> RequestedChildrenByKey;

		const TArray<TSharedPtr<FJsonValue>>& InputArray = InputValue->AsArray();
		OutElements.Reserve(InputArray.Num());

		for (int32 ElementIndex = 0; ElementIndex < InputArray.Num(); ++ElementIndex)
		{
			const TSharedPtr<FJsonValue>& ElementValue = InputArray[ElementIndex];
			if (!ElementValue.IsValid() || ElementValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Hierarchy element entry %d must be an object."), ElementIndex);
				return false;
			}

			const TSharedPtr<FJsonObject> ElementObject = ElementValue->AsObject();
			FCanonicalControlRigHierarchyElement Element;
			TSharedPtr<FJsonValue> FieldValue;

			if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("key"), FieldValue, OutReason)
				|| !TryReadString(FieldValue, Element.Key))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element entry %d requires a string key."), ElementIndex);
				return false;
			}

			FRigElementKey ParsedKey;
			if (!TryParseRigElementKey(Element.Key, ParsedKey, OutReason))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element entry %d has an invalid key: %s"), ElementIndex, *OutReason);
				return false;
			}

			if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("name"), FieldValue, OutReason)
				|| !TryReadString(FieldValue, Element.Name))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' requires a string name."), *Element.Key);
				return false;
			}

			const FString CanonicalName = ParsedKey.Name.ToString();
			if (!Element.Name.Equals(CanonicalName, ESearchCase::CaseSensitive))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' name must match its stable key name '%s'."), *Element.Key, *CanonicalName);
				return false;
			}

			if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("display_name"), FieldValue, OutReason)
				|| !TryReadString(FieldValue, Element.DisplayName))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' requires a string display_name."), *Element.Key);
				return false;
			}

			if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("type"), FieldValue, OutReason)
				|| !TryReadString(FieldValue, Element.Type))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' requires a string type."), *Element.Key);
				return false;
			}

			const FString CanonicalType = StaticEnum<ERigElementType>()->GetNameStringByValue(static_cast<int64>(ParsedKey.Type));
			if (!Element.Type.Equals(CanonicalType, ESearchCase::CaseSensitive))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' type must match its stable key type '%s'."), *Element.Key, *CanonicalType);
				return false;
			}
			Element.Type = CanonicalType;

			if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("parents"), FieldValue, OutReason)
				|| !TryReadStringArray(FieldValue, Element.Parents, OutReason))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' parents are invalid: %s"), *Element.Key, *OutReason);
				return false;
			}

			if (Element.Parents.Num() > 1)
			{
				OutReason = FString::Printf(TEXT("Exact /hierarchy/elements currently supports at most one parent per element. '%s' declares %d parents, but parent weights are not exported yet."), *Element.Key, Element.Parents.Num());
				return false;
			}

			if (TryFindOptionalFieldValue(ElementObject, TEXT("children"), FieldValue))
			{
				TArray<FString> RequestedChildren;
				if (!TryReadStringArray(FieldValue, RequestedChildren, OutReason))
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' children are invalid: %s"), *Element.Key, *OutReason);
					return false;
				}

				TSet<FString> SeenRequestedChildren;
				for (const FString& RequestedChild : RequestedChildren)
				{
					if (SeenRequestedChildren.Contains(RequestedChild))
					{
						OutReason = FString::Printf(TEXT("Hierarchy element '%s' children contain duplicate entry '%s'."), *Element.Key, *RequestedChild);
						return false;
					}
					SeenRequestedChildren.Add(RequestedChild);
				}
				RequestedChildrenByKey.Add(Element.Key, MoveTemp(RequestedChildren));
			}

			if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("selected"), FieldValue, OutReason)
				|| !TryReadBool(FieldValue, Element.bSelected))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' requires a boolean selected flag."), *Element.Key);
				return false;
			}

			if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("procedural"), FieldValue, OutReason)
				|| !TryReadBool(FieldValue, Element.bProcedural))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' requires a boolean procedural flag."), *Element.Key);
				return false;
			}

			if (Element.bProcedural)
			{
				OutReason = FString::Printf(TEXT("Exact /hierarchy/elements does not author procedural element '%s'."), *Element.Key);
				return false;
			}

			const bool bHasLocalTransform = TryFindOptionalFieldValue(ElementObject, TEXT("local_transform"), FieldValue);
			if (bHasLocalTransform)
			{
				if (!TryReadTransformValue(FieldValue, Element.LocalTransform, OutReason))
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' local_transform is invalid: %s"), *Element.Key, *OutReason);
					return false;
				}

				if (!TryGetRequiredObjectFieldValue(ElementObject, TEXT("initial_local_transform"), FieldValue, OutReason)
					|| !TryReadTransformValue(FieldValue, Element.InitialLocalTransform, OutReason))
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' initial_local_transform is invalid: %s"), *Element.Key, *OutReason);
					return false;
				}

				Element.bHasTransforms = true;
			}

			const bool bHasControlObject = TryFindOptionalFieldValue(ElementObject, TEXT("control"), FieldValue);
			if (bHasControlObject)
			{
				if (ParsedKey.Type != ERigElementType::Control || !FieldValue.IsValid() || FieldValue->Type != EJson::Object)
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' control data is only valid for Control elements."), *Element.Key);
					return false;
				}

				FCanonicalControlRigHierarchyControl Control;
				if (!TryCanonicalizeHierarchyControlObject(FieldValue->AsObject(), Control, OutReason))
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' control data is invalid: %s"), *Element.Key, *OutReason);
					return false;
				}
				Element.Control = MoveTemp(Control);
			}

			if (TryFindOptionalFieldValue(ElementObject, TEXT("curve_value"), FieldValue))
			{
				double CurveValue = 0.0;
				if (ParsedKey.Type != ERigElementType::Curve || !TryReadNumber(FieldValue, CurveValue))
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' curve_value is only valid for Curve elements."), *Element.Key);
					return false;
				}
				Element.CurveValue = CurveValue;
			}

			if (ElementIndexByKey.Contains(Element.Key))
			{
				OutReason = FString::Printf(TEXT("Hierarchy element key '%s' is duplicated inside exact /hierarchy/elements."), *Element.Key);
				return false;
			}

			ElementIndexByKey.Add(Element.Key, OutElements.Num());
			OutElements.Add(MoveTemp(Element));
		}

		for (FCanonicalControlRigHierarchyElement& Element : OutElements)
		{
			if (!Element.Parents.IsEmpty())
			{
				const FString& ParentKey = Element.Parents[0];
				if (ParentKey == Element.Key)
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' cannot parent itself."), *Element.Key);
					return false;
				}

				if (!ElementIndexByKey.Contains(ParentKey))
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' references missing parent '%s'."), *Element.Key, *ParentKey);
					return false;
				}
			}

			if (Element.Control.IsSet())
			{
				for (const FString& DrivenKey : Element.Control->DrivenControls)
				{
					if (!ElementIndexByKey.Contains(DrivenKey))
					{
						OutReason = FString::Printf(TEXT("Hierarchy control '%s' references missing driven control '%s'."), *Element.Key, *DrivenKey);
						return false;
					}
				}
			}
		}

		TMap<FString, bool> VisitState;
		TFunction<bool(const FString&)> ResolveGlobals = [&](const FString& Key) -> bool
		{
			const int32* ElementIndexPtr = ElementIndexByKey.Find(Key);
			if (ElementIndexPtr == nullptr)
			{
				return false;
			}

			FCanonicalControlRigHierarchyElement& Element = OutElements[*ElementIndexPtr];
			bool* ExistingState = VisitState.Find(Key);
			if (ExistingState != nullptr)
			{
				if (!*ExistingState)
				{
					OutReason = FString::Printf(TEXT("Hierarchy parent graph contains a cycle involving '%s'."), *Key);
					return false;
				}
				return true;
			}

			VisitState.Add(Key, false);

			if (Element.bHasTransforms)
			{
				if (Element.Parents.IsEmpty())
				{
					Element.GlobalTransform = Element.LocalTransform;
					Element.InitialGlobalTransform = Element.InitialLocalTransform;
				}
				else
				{
					const int32 ParentIndex = ElementIndexByKey.FindChecked(Element.Parents[0]);
					FCanonicalControlRigHierarchyElement& ParentElement = OutElements[ParentIndex];
					if (!ResolveGlobals(ParentElement.Key))
					{
						return false;
					}

					if (!ParentElement.bHasTransforms)
					{
						OutReason = FString::Printf(TEXT("Hierarchy element '%s' cannot derive transforms because parent '%s' does not export transforms."), *Element.Key, *ParentElement.Key);
						return false;
					}

					Element.GlobalTransform = Element.LocalTransform * ParentElement.GlobalTransform;
					Element.InitialGlobalTransform = Element.InitialLocalTransform * ParentElement.InitialGlobalTransform;
				}
			}

			VisitState[Key] = true;
			return true;
		};

		for (FCanonicalControlRigHierarchyElement& Element : OutElements)
		{
			Element.Children.Reset();
		}

		for (FCanonicalControlRigHierarchyElement& Element : OutElements)
		{
			if (!Element.Parents.IsEmpty())
			{
				OutElements[ElementIndexByKey.FindChecked(Element.Parents[0])].Children.Add(Element.Key);
			}
		}

		for (FCanonicalControlRigHierarchyElement& Element : OutElements)
		{
			if (!ResolveGlobals(Element.Key))
			{
				return false;
			}

			if (const TArray<FString>* RequestedChildren = RequestedChildrenByKey.Find(Element.Key))
			{
				TArray<FString> DerivedChildren = Element.Children;
				TArray<FString> CanonicalRequestedChildren = *RequestedChildren;
				SortUniqueStrings(DerivedChildren);
				SortUniqueStrings(CanonicalRequestedChildren);
				if (DerivedChildren != CanonicalRequestedChildren)
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' children do not match the requested parent relationships."), *Element.Key);
					return false;
				}

				Element.Children = *RequestedChildren;
			}
		}

		OutElements.Sort([](const FCanonicalControlRigHierarchyElement& Left, const FCanonicalControlRigHierarchyElement& Right)
		{
			return Left.Key < Right.Key;
		});

		OutCanonicalValue = MakeCanonicalHierarchyElementsJsonValue(OutElements);
		return true;
	}

	bool TryCanonicalizeModuleReferencesValue(
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<FCanonicalControlRigModuleReference>& OutReferences,
		TSharedPtr<FJsonValue>& OutCanonicalValue,
		FString& OutReason)
	{
		OutReferences.Reset();
		OutCanonicalValue = MakeShared<FJsonValueNull>();

		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("Exact /modules/references expects an array of exported module reference objects.");
			return false;
		}

		TSet<FString> SeenModulePaths;
		const TArray<TSharedPtr<FJsonValue>>& InputArray = InputValue->AsArray();
		OutReferences.Reserve(InputArray.Num());

		for (int32 ReferenceIndex = 0; ReferenceIndex < InputArray.Num(); ++ReferenceIndex)
		{
			const TSharedPtr<FJsonValue>& ReferenceValue = InputArray[ReferenceIndex];
			if (!ReferenceValue.IsValid() || ReferenceValue->Type != EJson::Object)
			{
				OutReason = FString::Printf(TEXT("Module reference entry %d must be an object."), ReferenceIndex);
				return false;
			}

			const TSharedPtr<FJsonObject> ReferenceObject = ReferenceValue->AsObject();
			TSharedPtr<FJsonValue> FieldValue;
			FCanonicalControlRigModuleReference Reference;
			if (!TryGetRequiredObjectFieldValue(ReferenceObject, TEXT("module_path"), FieldValue, OutReason)
				|| !TryReadString(FieldValue, Reference.ModulePath)
				|| Reference.ModulePath.IsEmpty())
			{
				OutReason = FString::Printf(TEXT("Module reference entry %d requires a non-empty string module_path."), ReferenceIndex);
				return false;
			}

			if (!TryGetRequiredObjectFieldValue(ReferenceObject, TEXT("referenced_module_class"), FieldValue, OutReason)
				|| !TryReadString(FieldValue, Reference.ReferencedModuleClass)
				|| Reference.ReferencedModuleClass.IsEmpty())
			{
				OutReason = FString::Printf(TEXT("Module reference '%s' requires a non-empty string referenced_module_class."), *Reference.ModulePath);
				return false;
			}

			if (SeenModulePaths.Contains(Reference.ModulePath))
			{
				OutReason = FString::Printf(TEXT("Module reference path '%s' is duplicated inside exact /modules/references."), *Reference.ModulePath);
				return false;
			}
			SeenModulePaths.Add(Reference.ModulePath);
			OutReferences.Add(MoveTemp(Reference));
		}

		TSet<FString> CanonicalPaths;
		for (const FCanonicalControlRigModuleReference& Reference : OutReferences)
		{
			FString ParentPath;
			FString ModuleName;
			if (FRigHierarchyModulePath(Reference.ModulePath).Split(&ParentPath, &ModuleName))
			{
				if (!CanonicalPaths.Contains(ParentPath))
				{
					OutReason = FString::Printf(TEXT("Module reference '%s' requires parent module '%s' to appear in the same exact /modules/references payload."), *Reference.ModulePath, *ParentPath);
					return false;
				}
			}

			if (ModuleName.IsEmpty())
			{
				ModuleName = Reference.ModulePath;
			}

			if (ModuleName.IsEmpty() || ModuleName.Contains(TEXT("/")) || ModuleName.Contains(TEXT(":")))
			{
				OutReason = FString::Printf(TEXT("Module reference path '%s' is not a valid module path."), *Reference.ModulePath);
				return false;
			}

			CanonicalPaths.Add(Reference.ModulePath);
		}

		OutReferences.Sort([](const FCanonicalControlRigModuleReference& Left, const FCanonicalControlRigModuleReference& Right)
		{
			if (Left.ModulePath == Right.ModulePath)
			{
				return Left.ReferencedModuleClass < Right.ReferencedModuleClass;
			}
			return Left.ModulePath < Right.ModulePath;
		});

		OutCanonicalValue = MakeCanonicalModuleReferencesJsonValue(OutReferences);
		return true;
	}

	void ApplyHierarchySummaryToPreview(
		const TSharedPtr<FJsonObject>& PreviewSnapshot,
		const TArray<FCanonicalControlRigHierarchyElement>& Elements)
	{
		TSharedPtr<FJsonObject> HierarchyObject;
		if (!TryGetHierarchyObject(PreviewSnapshot, HierarchyObject))
		{
			return;
		}

		TArray<FString> RootElements;
		int32 BoneCount = 0;
		int32 NullCount = 0;
		int32 ControlCount = 0;
		int32 CurveCount = 0;
		int32 ReferenceCount = 0;
		int32 ConnectorCount = 0;
		int32 SocketCount = 0;

		for (const FCanonicalControlRigHierarchyElement& Element : Elements)
		{
			if (Element.Parents.IsEmpty())
			{
				RootElements.Add(Element.Key);
			}

			if (Element.Type.Equals(TEXT("Bone"), ESearchCase::CaseSensitive))
			{
				++BoneCount;
			}
			else if (Element.Type.Equals(TEXT("Null"), ESearchCase::CaseSensitive))
			{
				++NullCount;
			}
			else if (Element.Type.Equals(TEXT("Control"), ESearchCase::CaseSensitive))
			{
				++ControlCount;
			}
			else if (Element.Type.Equals(TEXT("Curve"), ESearchCase::CaseSensitive))
			{
				++CurveCount;
			}
			else if (Element.Type.Equals(TEXT("Reference"), ESearchCase::CaseSensitive))
			{
				++ReferenceCount;
			}
			else if (Element.Type.Equals(TEXT("Connector"), ESearchCase::CaseSensitive))
			{
				++ConnectorCount;
			}
			else if (Element.Type.Equals(TEXT("Socket"), ESearchCase::CaseSensitive))
			{
				++SocketCount;
			}
		}

		SortUniqueStrings(RootElements);

		HierarchyObject->SetNumberField(TEXT("total_count"), Elements.Num());
		HierarchyObject->SetNumberField(TEXT("bone_count"), BoneCount);
		HierarchyObject->SetNumberField(TEXT("null_count"), NullCount);
		HierarchyObject->SetNumberField(TEXT("control_count"), ControlCount);
		HierarchyObject->SetNumberField(TEXT("curve_count"), CurveCount);
		HierarchyObject->SetNumberField(TEXT("reference_count"), ReferenceCount);
		HierarchyObject->SetNumberField(TEXT("connector_count"), ConnectorCount);
		HierarchyObject->SetNumberField(TEXT("socket_count"), SocketCount);
		HierarchyObject->SetField(TEXT("root_elements"), MakeStringArrayJsonValue(RootElements));
		HierarchyObject->SetField(TEXT("elements"), MakeCanonicalHierarchyElementsJsonValue(Elements));
	}

	bool TryFindHierarchyElementInSnapshot(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedControlRigPath& Target, TSharedPtr<FJsonObject>& OutElementObject)
	{
		const TArray<TSharedPtr<FJsonValue>>* Elements = nullptr;
		if (!TryGetHierarchyElementsArray(Snapshot, Elements))
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Entry : *Elements)
		{
			if (!Entry.IsValid() || Entry->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> ElementObject = Entry->AsObject();
			if (!ElementObject.IsValid())
			{
				continue;
			}

			FString ElementKey;
			if (ElementObject->TryGetStringField(TEXT("key"), ElementKey) && ElementKey == Target.ElementKey)
			{
				OutElementObject = ElementObject;
				return true;
			}
		}

		return TryGetArrayObjectAt(Elements, Target.ArrayIndex, OutElementObject);
	}

	TSharedPtr<FJsonValue> GetDefaultRouteValue(const TSharedPtr<FJsonObject>& Snapshot, EControlRigTargetKind Kind)
	{
		TSharedPtr<FJsonObject> DefaultsObject;
		if (!TryGetDefaultsObject(Snapshot, DefaultsObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		auto CloneField = [](const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName) -> TSharedPtr<FJsonValue>
		{
			if (!Object.IsValid())
			{
				return MakeShared<FJsonValueNull>();
			}

			const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
			return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
		};

		switch (Kind)
		{
		case EControlRigTargetKind::DefaultPreviewMesh:
			return CloneField(DefaultsObject, TEXT("preview_mesh"));
		case EControlRigTargetKind::DefaultItemTypeDisplayName:
			return CloneField(DefaultsObject, TEXT("item_type_display_name"));
		case EControlRigTargetKind::DefaultCustomThumbnail:
			return CloneField(DefaultsObject, TEXT("custom_thumbnail"));
		case EControlRigTargetKind::DefaultRuntimeMaximumArraySize:
		case EControlRigTargetKind::DefaultRuntimeEnableProfiling:
		{
			TSharedPtr<FJsonObject> RuntimeObject;
			if (!TryGetObjectField(DefaultsObject, TEXT("runtime_settings"), RuntimeObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			return Kind == EControlRigTargetKind::DefaultRuntimeMaximumArraySize
				? CloneField(RuntimeObject, TEXT("maximum_array_size"))
				: CloneField(RuntimeObject, TEXT("enable_profiling"));
		}
		case EControlRigTargetKind::DefaultCompileSurpressInfoMessages:
		case EControlRigTargetKind::DefaultCompileSurpressWarnings:
		case EControlRigTargetKind::DefaultCompileSurpressErrors:
		case EControlRigTargetKind::DefaultCompileEnablePinWatches:
		case EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes:
		case EControlRigTargetKind::DefaultCompileWarnDuplicateEvents:
		{
			TSharedPtr<FJsonObject> CompileObject;
			if (!TryGetObjectField(DefaultsObject, TEXT("compile_settings"), CompileObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			switch (Kind)
			{
			case EControlRigTargetKind::DefaultCompileSurpressInfoMessages:
				return CloneField(CompileObject, TEXT("surpress_info_messages"));
			case EControlRigTargetKind::DefaultCompileSurpressWarnings:
				return CloneField(CompileObject, TEXT("surpress_warnings"));
			case EControlRigTargetKind::DefaultCompileSurpressErrors:
				return CloneField(CompileObject, TEXT("surpress_errors"));
			case EControlRigTargetKind::DefaultCompileEnablePinWatches:
				return CloneField(CompileObject, TEXT("enable_pin_watches"));
			case EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes:
				return CloneField(CompileObject, TEXT("warn_about_deprecated_nodes"));
			default:
				return CloneField(CompileObject, TEXT("warn_about_duplicate_events"));
			}
		}
		case EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex:
		case EControlRigTargetKind::DefaultGraphShowNodeRunCounts:
		case EControlRigTargetKind::DefaultGraphNodeRunLowerBound:
		case EControlRigTargetKind::DefaultGraphNodeRunLimit:
		case EControlRigTargetKind::DefaultGraphAutoDetermineRange:
		case EControlRigTargetKind::DefaultGraphTagDisplayMode:
		{
			TSharedPtr<FJsonObject> GraphObject;
			if (!TryGetObjectField(DefaultsObject, TEXT("graph_display_settings"), GraphObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			switch (Kind)
			{
			case EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex:
				return CloneField(GraphObject, TEXT("show_node_instruction_index"));
			case EControlRigTargetKind::DefaultGraphShowNodeRunCounts:
				return CloneField(GraphObject, TEXT("show_node_run_counts"));
			case EControlRigTargetKind::DefaultGraphNodeRunLowerBound:
				return CloneField(GraphObject, TEXT("node_run_lower_bound"));
			case EControlRigTargetKind::DefaultGraphNodeRunLimit:
				return CloneField(GraphObject, TEXT("node_run_limit"));
			case EControlRigTargetKind::DefaultGraphAutoDetermineRange:
				return CloneField(GraphObject, TEXT("auto_determine_range"));
			default:
				return CloneField(GraphObject, TEXT("tag_display_mode"));
			}
		}
		default:
			return MakeShared<FJsonValueNull>();
		}
	}

	TSharedPtr<FJsonValue> GetCurrentRouteValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedControlRigPath& Target)
	{
		switch (Target.Kind)
		{
		case EControlRigTargetKind::DefaultPreviewMesh:
		case EControlRigTargetKind::DefaultItemTypeDisplayName:
		case EControlRigTargetKind::DefaultCustomThumbnail:
		case EControlRigTargetKind::DefaultRuntimeMaximumArraySize:
		case EControlRigTargetKind::DefaultRuntimeEnableProfiling:
		case EControlRigTargetKind::DefaultCompileSurpressInfoMessages:
		case EControlRigTargetKind::DefaultCompileSurpressWarnings:
		case EControlRigTargetKind::DefaultCompileSurpressErrors:
		case EControlRigTargetKind::DefaultCompileEnablePinWatches:
		case EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes:
		case EControlRigTargetKind::DefaultCompileWarnDuplicateEvents:
		case EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex:
		case EControlRigTargetKind::DefaultGraphShowNodeRunCounts:
		case EControlRigTargetKind::DefaultGraphNodeRunLowerBound:
		case EControlRigTargetKind::DefaultGraphNodeRunLimit:
		case EControlRigTargetKind::DefaultGraphAutoDetermineRange:
		case EControlRigTargetKind::DefaultGraphTagDisplayMode:
			return GetDefaultRouteValue(Snapshot, Target.Kind);

		case EControlRigTargetKind::HierarchyElementsStructure:
		{
			const TArray<TSharedPtr<FJsonValue>>* Elements = nullptr;
			if (!TryGetHierarchyElementsArray(Snapshot, Elements))
			{
				return MakeShared<FJsonValueNull>();
			}
			return UnrealAssistant::Patching::CloneJsonValue(MakeShared<FJsonValueArray>(*Elements));
		}

		case EControlRigTargetKind::ModuleReferencesStructure:
		{
			const TArray<TSharedPtr<FJsonValue>>* References = nullptr;
			if (!TryGetModuleReferencesArray(Snapshot, References))
			{
				return MakeShared<FJsonValueNull>();
			}
			return UnrealAssistant::Patching::CloneJsonValue(MakeShared<FJsonValueArray>(*References));
		}

		case EControlRigTargetKind::VariableDefaultValue:
		{
			TSharedPtr<FJsonObject> VariablesObject;
			if (!TryGetVariablesObject(Snapshot, VariablesObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			TSharedPtr<FJsonObject> VariableObject;
			if (!TryGetObjectField(VariablesObject, *Target.VariableName, VariableObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			const TSharedPtr<FJsonValue>* Value = VariableObject->Values.Find(TEXT("default_value"));
			return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
		}

		default:
		{
			TSharedPtr<FJsonObject> ElementObject;
			if (!TryFindHierarchyElementInSnapshot(Snapshot, Target, ElementObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			auto CloneField = [](const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName) -> TSharedPtr<FJsonValue>
			{
				if (!Object.IsValid())
				{
					return MakeShared<FJsonValueNull>();
				}

				const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
				return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
			};

			switch (Target.Kind)
			{
			case EControlRigTargetKind::HierarchyLocalTransform:
				return CloneField(ElementObject, TEXT("local_transform"));
			case EControlRigTargetKind::HierarchyGlobalTransform:
				return CloneField(ElementObject, TEXT("global_transform"));
			case EControlRigTargetKind::HierarchyInitialLocalTransform:
				return CloneField(ElementObject, TEXT("initial_local_transform"));
			case EControlRigTargetKind::HierarchyInitialGlobalTransform:
				return CloneField(ElementObject, TEXT("initial_global_transform"));
			case EControlRigTargetKind::HierarchyCurveValue:
				return CloneField(ElementObject, TEXT("curve_value"));
			default:
			{
				TSharedPtr<FJsonObject> ControlObject;
				if (!TryGetObjectField(ElementObject, TEXT("control"), ControlObject))
				{
					return MakeShared<FJsonValueNull>();
				}

				switch (Target.Kind)
				{
				case EControlRigTargetKind::HierarchyControlShapeName:
					return CloneField(ControlObject, TEXT("shape_name"));
				case EControlRigTargetKind::HierarchyControlShapeVisible:
					return CloneField(ControlObject, TEXT("shape_visible"));
				case EControlRigTargetKind::HierarchyControlShapeColor:
					return CloneField(ControlObject, TEXT("shape_color"));
				case EControlRigTargetKind::HierarchyControlCurrentValue:
					return CloneField(ControlObject, TEXT("current_value"));
				case EControlRigTargetKind::HierarchyControlInitialValue:
					return CloneField(ControlObject, TEXT("initial_value"));
				case EControlRigTargetKind::HierarchyControlIsTransientControl:
					return CloneField(ControlObject, TEXT("is_transient_control"));
				case EControlRigTargetKind::HierarchyControlGroupWithParentControl:
					return CloneField(ControlObject, TEXT("group_with_parent_control"));
				default:
					return CloneField(ControlObject, TEXT("restrict_space_switching"));
				}
			}
			}
		}
		}
	}

	bool TryResolveLiveVariable(UControlRigBlueprint* ControlRigBlueprint, const FString& VariableName, int32& OutIndex, FString& OutReason)
	{
		OutIndex = INDEX_NONE;
		if (ControlRigBlueprint == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint is null.");
			return false;
		}

		for (int32 Index = 0; Index < ControlRigBlueprint->NewVariables.Num(); ++Index)
		{
			if (ControlRigBlueprint->NewVariables[Index].VarName.ToString().Equals(VariableName, ESearchCase::IgnoreCase))
			{
				if (OutIndex != INDEX_NONE)
				{
					OutReason = FString::Printf(TEXT("Variable '%s' became ambiguous in the live ControlRigBlueprint."), *VariableName);
					return false;
				}

				OutIndex = Index;
			}
		}

		if (OutIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Variable '%s' no longer exists in the live ControlRigBlueprint."), *VariableName);
			return false;
		}

		return true;
	}

	bool TryApplyVariableDefaultValueToCDO(
		UControlRigBlueprint* ControlRigBlueprint,
		const FString& VariableName,
		const FString& RequestedValue,
		FString& OutReason)
	{
		if (ControlRigBlueprint == nullptr || ControlRigBlueprint->GeneratedClass == nullptr)
		{
			return true;
		}

		UObject* DefaultObject = ControlRigBlueprint->GeneratedClass->GetDefaultObject();
		if (DefaultObject == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint generated class does not expose a default object.");
			return false;
		}

		FProperty* TargetProperty = FindFProperty<FProperty>(ControlRigBlueprint->GeneratedClass, FName(*VariableName));
		if (TargetProperty == nullptr)
		{
			OutReason = FString::Printf(TEXT("ControlRig variable '%s' does not map to a generated-class property."), *VariableName);
			return false;
		}

		void* ValuePtr = TargetProperty->ContainerPtrToValuePtr<void>(DefaultObject);
		if (ValuePtr == nullptr)
		{
			OutReason = FString::Printf(TEXT("ControlRig variable '%s' does not expose a writable default-object value."), *VariableName);
			return false;
		}

		DefaultObject->Modify();
		if (RequestedValue.IsEmpty())
		{
			TargetProperty->ClearValue_InContainer(DefaultObject);
			return true;
		}

		if (!TargetProperty->ImportText_Direct(*RequestedValue, ValuePtr, DefaultObject, PPF_None, GWarn))
		{
			OutReason = FString::Printf(TEXT("ControlRig variable '%s' rejected default value '%s'."), *VariableName, *RequestedValue);
			return false;
		}

		return true;
	}

	bool TryParseRigElementKey(const FString& KeyString, FRigElementKey& OutKey, FString& OutReason)
	{
		OutKey = FRigElementKey();
		int32 OpenParenIndex = INDEX_NONE;
		if (!KeyString.FindChar(TEXT('('), OpenParenIndex) || !KeyString.EndsWith(TEXT(")"), ESearchCase::CaseSensitive))
		{
			OutReason = FString::Printf(TEXT("Rig element key '%s' is not in the expected Type(Name) format."), *KeyString);
			return false;
		}

		const FString TypeString = KeyString.Left(OpenParenIndex);
		const FString NameString = KeyString.Mid(OpenParenIndex + 1, KeyString.Len() - OpenParenIndex - 2);
		if (TypeString.IsEmpty() || NameString.IsEmpty())
		{
			OutReason = FString::Printf(TEXT("Rig element key '%s' is incomplete."), *KeyString);
			return false;
		}

		const UEnum* ElementTypeEnum = StaticEnum<ERigElementType>();
		int64 ElementTypeValue = INDEX_NONE;
		FString CanonicalTypeName;
		if (ElementTypeEnum != nullptr)
		{
			TryResolveEnumValueByName(ElementTypeEnum, TypeString, ElementTypeValue, CanonicalTypeName);
		}
		if (ElementTypeValue == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Rig element key '%s' contains an unknown element type '%s'."), *KeyString, *TypeString);
			return false;
		}

		OutKey = FRigElementKey(FName(*NameString), static_cast<ERigElementType>(ElementTypeValue));
		return true;
	}

	bool TryResolveLiveHierarchyKey(UControlRigBlueprint* ControlRigBlueprint, const FResolvedControlRigPath& Target, FRigElementKey& OutKey, FString& OutReason)
	{
		if (ControlRigBlueprint == nullptr || ControlRigBlueprint->Hierarchy == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint hierarchy is unavailable.");
			return false;
		}

		if (!TryParseRigElementKey(Target.ElementKey, OutKey, OutReason))
		{
			return false;
		}

		if (ControlRigBlueprint->Hierarchy->Find(OutKey) == nullptr)
		{
			OutReason = FString::Printf(TEXT("Hierarchy element '%s' no longer exists in the live ControlRigBlueprint."), *Target.ElementKey);
			return false;
		}

		return true;
	}

	bool TryResolveLiveControlElement(UControlRigBlueprint* ControlRigBlueprint, const FResolvedControlRigPath& Target, FRigElementKey& OutKey, FRigControlElement*& OutElement, FString& OutReason)
	{
		OutElement = nullptr;
		if (!TryResolveLiveHierarchyKey(ControlRigBlueprint, Target, OutKey, OutReason))
		{
			return false;
		}

		OutElement = ControlRigBlueprint->Hierarchy->Find<FRigControlElement>(OutKey);
		if (OutElement == nullptr)
		{
			OutReason = FString::Printf(TEXT("Hierarchy element '%s' is not a control in the live ControlRigBlueprint."), *Target.ElementKey);
			return false;
		}

		return true;
	}

	bool TryResolveLiveCurveElement(UControlRigBlueprint* ControlRigBlueprint, const FResolvedControlRigPath& Target, FRigElementKey& OutKey, FRigCurveElement*& OutElement, FString& OutReason)
	{
		OutElement = nullptr;
		if (!TryResolveLiveHierarchyKey(ControlRigBlueprint, Target, OutKey, OutReason))
		{
			return false;
		}

		OutElement = ControlRigBlueprint->Hierarchy->Find<FRigCurveElement>(OutKey);
		if (OutElement == nullptr)
		{
			OutReason = FString::Printf(TEXT("Hierarchy element '%s' is not a curve in the live ControlRigBlueprint."), *Target.ElementKey);
			return false;
		}

		return true;
	}

	template <typename TValue>
	bool TryImportTextStructValue(const FString& TextValue, TValue& OutValue)
	{
		return TBaseStructure<TValue>::Get() != nullptr
			&& TBaseStructure<TValue>::Get()->ImportText(*TextValue, &OutValue, nullptr, PPF_None, nullptr, TBaseStructure<TValue>::Get()->GetName()) != nullptr;
	}

	bool TryParseControlValueString(const FString& InputValue, ERigControlType ControlType, FRigControlValue& OutValue, FString& OutCanonicalString, FString& OutReason)
	{
		FString TrimmedValue = InputValue;
		TrimmedValue.TrimStartAndEndInline();

		switch (ControlType)
		{
		case ERigControlType::Bool:
		{
			const bool bValue = TrimmedValue.Equals(TEXT("true"), ESearchCase::IgnoreCase)
				|| TrimmedValue.Equals(TEXT("1"), ESearchCase::CaseSensitive);
			if (!bValue
				&& !TrimmedValue.Equals(TEXT("false"), ESearchCase::IgnoreCase)
				&& !TrimmedValue.Equals(TEXT("0"), ESearchCase::CaseSensitive))
			{
				OutReason = TEXT("Bool control values must be 'True', 'False', '1', or '0'.");
				return false;
			}

			OutValue = FRigControlValue::Make<bool>(bValue);
			OutCanonicalString = OutValue.ToString<bool>();
			return true;
		}

		case ERigControlType::Float:
		case ERigControlType::ScaleFloat:
		{
			float NumericValue = 0.0f;
			if (!LexTryParseString(NumericValue, *TrimmedValue) || !FMath::IsFinite(NumericValue))
			{
				OutReason = TEXT("Float control values must be valid finite numeric strings.");
				return false;
			}

			OutValue = FRigControlValue::Make<float>(NumericValue);
			OutCanonicalString = OutValue.ToString<float>();
			return true;
		}

		case ERigControlType::Integer:
		{
			int32 NumericValue = 0;
			if (!LexTryParseString(NumericValue, *TrimmedValue))
			{
				OutReason = TEXT("Integer control values must be valid int32 strings.");
				return false;
			}

			OutValue = FRigControlValue::Make<int32>(NumericValue);
			OutCanonicalString = OutValue.ToString<int32>();
			return true;
		}

		case ERigControlType::Vector2D:
		{
			FVector2D ParsedValue = FVector2D::ZeroVector;
			if (!TryImportTextStructValue(TrimmedValue, ParsedValue))
			{
				OutReason = TEXT("Vector2D control values must match Unreal's exported FVector2D text format.");
				return false;
			}

			OutValue = FRigControlValue::Make(ParsedValue);
			OutCanonicalString = OutValue.ToString<FVector2D>();
			return true;
		}

		case ERigControlType::Position:
		case ERigControlType::Scale:
		{
			FVector ParsedValue = FVector::ZeroVector;
			if (!TryImportTextStructValue(TrimmedValue, ParsedValue))
			{
				OutReason = TEXT("Vector control values must match Unreal's exported FVector text format.");
				return false;
			}

			OutValue = FRigControlValue::Make(ParsedValue);
			OutCanonicalString = OutValue.ToString<FVector>();
			return true;
		}

		case ERigControlType::Rotator:
		{
			FRotator ParsedValue = FRotator::ZeroRotator;
			if (!TryImportTextStructValue(TrimmedValue, ParsedValue))
			{
				OutReason = TEXT("Rotator control values must match Unreal's exported FRotator text format.");
				return false;
			}

			OutValue = FRigControlValue::Make(ParsedValue);
			OutCanonicalString = OutValue.ToString<FRotator>();
			return true;
		}

		case ERigControlType::Transform:
		{
			FTransform ParsedValue = FTransform::Identity;
			if (!TryImportTextStructValue(TrimmedValue, ParsedValue))
			{
				OutReason = TEXT("Transform control values must match Unreal's exported FTransform text format.");
				return false;
			}

			OutValue = FRigControlValue::Make(ParsedValue);
			OutCanonicalString = OutValue.ToString<FTransform>();
			return true;
		}

		case ERigControlType::TransformNoScale:
		{
			FTransformNoScale ParsedValue = FTransformNoScale::Identity;
			if (!TryImportTextStructValue(TrimmedValue, ParsedValue))
			{
				OutReason = TEXT("TransformNoScale control values must match Unreal's exported FTransformNoScale text format.");
				return false;
			}

			OutValue = FRigControlValue::Make(ParsedValue);
			OutCanonicalString = OutValue.ToString<FTransformNoScale>();
			return true;
		}

		case ERigControlType::EulerTransform:
		{
			FEulerTransform ParsedValue = FEulerTransform::Identity;
			if (!TryImportTextStructValue(TrimmedValue, ParsedValue))
			{
				OutReason = TEXT("EulerTransform control values must match Unreal's exported FEulerTransform text format.");
				return false;
			}

			OutValue = FRigControlValue::Make(ParsedValue);
			OutCanonicalString = OutValue.ToString<FEulerTransform>();
			return true;
		}

		default:
			OutReason = TEXT("Unsupported control type for current_value or initial_value writes.");
			return false;
		}
	}

	bool TryValidateLiveTarget(UControlRigBlueprint* ControlRigBlueprint, const FResolvedControlRigPath& Target, FString& OutReason)
	{
		switch (Target.Kind)
		{
		case EControlRigTargetKind::VariableDefaultValue:
		{
			int32 VariableIndex = INDEX_NONE;
			return TryResolveLiveVariable(ControlRigBlueprint, Target.VariableName, VariableIndex, OutReason);
		}

		case EControlRigTargetKind::HierarchyLocalTransform:
		case EControlRigTargetKind::HierarchyGlobalTransform:
		case EControlRigTargetKind::HierarchyInitialLocalTransform:
		case EControlRigTargetKind::HierarchyInitialGlobalTransform:
		{
			FRigElementKey ElementKey;
			if (!TryResolveLiveHierarchyKey(ControlRigBlueprint, Target, ElementKey, OutReason))
			{
				return false;
			}

			const FRigBaseElement* Element = ControlRigBlueprint->Hierarchy->Find(ElementKey);
			if (Element == nullptr || Element->GetNumTransforms() <= 0)
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' does not expose transforms in the live ControlRigBlueprint."), *Target.ElementKey);
				return false;
			}

			return true;
		}

		case EControlRigTargetKind::HierarchyControlShapeName:
		case EControlRigTargetKind::HierarchyControlShapeVisible:
		case EControlRigTargetKind::HierarchyControlShapeColor:
		case EControlRigTargetKind::HierarchyControlCurrentValue:
		case EControlRigTargetKind::HierarchyControlInitialValue:
		case EControlRigTargetKind::HierarchyControlIsTransientControl:
		case EControlRigTargetKind::HierarchyControlGroupWithParentControl:
		case EControlRigTargetKind::HierarchyControlRestrictSpaceSwitching:
		{
			FRigElementKey ControlKey;
			FRigControlElement* ControlElement = nullptr;
			return TryResolveLiveControlElement(ControlRigBlueprint, Target, ControlKey, ControlElement, OutReason);
		}

		case EControlRigTargetKind::HierarchyCurveValue:
		{
			FRigElementKey CurveKey;
			FRigCurveElement* CurveElement = nullptr;
			return TryResolveLiveCurveElement(ControlRigBlueprint, Target, CurveKey, CurveElement, OutReason);
		}

		case EControlRigTargetKind::HierarchyElementsStructure:
		{
			if (ControlRigBlueprint == nullptr || ControlRigBlueprint->Hierarchy == nullptr)
			{
				OutReason = TEXT("ControlRigBlueprint hierarchy is unavailable.");
				return false;
			}
			return true;
		}

		case EControlRigTargetKind::ModuleReferencesStructure:
		{
			if (ControlRigBlueprint == nullptr)
			{
				OutReason = TEXT("ControlRigBlueprint is null.");
				return false;
			}

			if (ControlRigBlueprint->GetModularRigController() == nullptr)
			{
				OutReason = TEXT("ControlRigBlueprint does not expose a modular rig controller.");
				return false;
			}
			return true;
		}

		default:
			return true;
		}
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		UControlRigBlueprint* ControlRigBlueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantControlRigPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};
		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("ControlRigBlueprint route '%s' only supports replace."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		FString ResolveReason;
		if (!TryResolveWritableRoute(BeforeSnapshot, Operation.Path, OutStep.Target, ResolveReason))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path);
			return false;
		}

		if (!TryValidateLiveTarget(ControlRigBlueprint, OutStep.Target, ResolveReason))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
			return false;
		}

		OutStep.OldValue = GetCurrentRouteValue(BeforeSnapshot, OutStep.Target);
		if (OutStep.Target.Kind == EControlRigTargetKind::HierarchyElementsStructure)
		{
			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizeHierarchyElementsValue(Operation.Value, OutStep.HierarchyElementsValue, CanonicalValue, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path, ControlRigStructurePatchHint);
				return false;
			}

			OutStep.NewValue = MoveTemp(CanonicalValue);
			return true;
		}

		if (OutStep.Target.Kind == EControlRigTargetKind::ModuleReferencesStructure)
		{
			TSharedPtr<FJsonValue> CanonicalValue;
			if (!TryCanonicalizeModuleReferencesValue(Operation.Value, OutStep.ModuleReferencesValue, CanonicalValue, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path, ControlRigStructurePatchHint);
				return false;
			}

			OutStep.NewValue = MoveTemp(CanonicalValue);
			return true;
		}

		switch (OutStep.Target.Kind)
		{
		case EControlRigTargetKind::DefaultPreviewMesh:
		{
			FString ReferencePath;
			bool bExplicitNull = false;
			if (!TryExtractReferencePath(Operation.Value, ReferencePath, bExplicitNull, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			if (!bExplicitNull && !ReferencePath.IsEmpty() && !TryLoadTypedReference<USkeletalMesh>(ReferencePath, OutStep.PreviewMeshValue, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(OutStep.PreviewMeshValue != nullptr ? GetStableAssetReference(OutStep.PreviewMeshValue) : FString());
			return true;
		}

		case EControlRigTargetKind::DefaultItemTypeDisplayName:
		case EControlRigTargetKind::DefaultCustomThumbnail:
		case EControlRigTargetKind::VariableDefaultValue:
		case EControlRigTargetKind::HierarchyControlShapeName:
		{
			if (!TryReadString(Operation.Value, OutStep.StringValue))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), TEXT("Expected a string value."), AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(OutStep.StringValue);
			return true;
		}

		case EControlRigTargetKind::DefaultRuntimeMaximumArraySize:
		case EControlRigTargetKind::DefaultGraphNodeRunLowerBound:
		case EControlRigTargetKind::DefaultGraphNodeRunLimit:
		{
			if (!TryReadInt32(Operation.Value, OutStep.IntValue, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueNumber>(OutStep.IntValue);
			return true;
		}

		case EControlRigTargetKind::DefaultRuntimeEnableProfiling:
		case EControlRigTargetKind::DefaultCompileSurpressInfoMessages:
		case EControlRigTargetKind::DefaultCompileSurpressWarnings:
		case EControlRigTargetKind::DefaultCompileSurpressErrors:
		case EControlRigTargetKind::DefaultCompileEnablePinWatches:
		case EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes:
		case EControlRigTargetKind::DefaultCompileWarnDuplicateEvents:
		case EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex:
		case EControlRigTargetKind::DefaultGraphShowNodeRunCounts:
		case EControlRigTargetKind::DefaultGraphAutoDetermineRange:
		case EControlRigTargetKind::HierarchyControlShapeVisible:
		case EControlRigTargetKind::HierarchyControlIsTransientControl:
		case EControlRigTargetKind::HierarchyControlGroupWithParentControl:
		case EControlRigTargetKind::HierarchyControlRestrictSpaceSwitching:
		{
			if (!TryReadBool(Operation.Value, OutStep.BoolValue))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), TEXT("Expected a boolean value."), AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueBoolean>(OutStep.BoolValue);
			return true;
		}

		case EControlRigTargetKind::DefaultGraphTagDisplayMode:
		{
			FString RequestedName;
			if (!TryReadString(Operation.Value, RequestedName))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), TEXT("Expected an enum name string."), AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			int64 EnumValue = 0;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(StaticEnum<ERigVMTagDisplayMode>(), RequestedName, EnumValue, CanonicalName))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), FString::Printf(TEXT("Enum value '%s' is not valid for tag_display_mode."), *RequestedName), AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.TagDisplayModeValue = static_cast<ERigVMTagDisplayMode>(EnumValue);
			OutStep.NewValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}

		case EControlRigTargetKind::HierarchyLocalTransform:
		case EControlRigTargetKind::HierarchyGlobalTransform:
		case EControlRigTargetKind::HierarchyInitialLocalTransform:
		case EControlRigTargetKind::HierarchyInitialGlobalTransform:
		{
			if (!TryReadTransformValue(Operation.Value, OutStep.TransformValue, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeTransformJsonValue(OutStep.TransformValue);
			return true;
		}

		case EControlRigTargetKind::HierarchyControlShapeColor:
		{
			if (!TryReadLinearColorValue(Operation.Value, OutStep.ColorValue, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeLinearColorJsonValue(OutStep.ColorValue);
			return true;
		}

		case EControlRigTargetKind::HierarchyControlCurrentValue:
		case EControlRigTargetKind::HierarchyControlInitialValue:
		{
			FString RequestedValue;
			if (!TryReadString(Operation.Value, RequestedValue))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), TEXT("Control current_value and initial_value routes expect Unreal-exported value strings."), AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			FRigElementKey ControlKey;
			FRigControlElement* ControlElement = nullptr;
			if (!TryResolveLiveControlElement(ControlRigBlueprint, OutStep.Target, ControlKey, ControlElement, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			if (!TryParseControlValueString(RequestedValue, ControlElement->Settings.ControlType, OutStep.ControlValue, OutStep.StringValue, ResolveReason))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), ResolveReason, AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueString>(OutStep.StringValue);
			return true;
		}

		case EControlRigTargetKind::HierarchyCurveValue:
		{
			if (!TryReadNumber(Operation.Value, OutStep.NumberValue))
			{
				OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), TEXT("Expected a finite numeric value."), AssetData.PackageName.ToString(), OutStep.Target.Path);
				return false;
			}

			OutStep.NewValue = MakeShared<FJsonValueNumber>(OutStep.NumberValue);
			return true;
		}
		}

		OutError = MakePatchError(TEXT("INTERNAL_ERROR"), TEXT("Unhandled ControlRig patch route."), AssetData.PackageName.ToString(), OutStep.Target.Path);
		return false;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantControlRigPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantControlRigPatchStep& Step : Steps)
		{
			switch (Step.Target.Kind)
			{
			case EControlRigTargetKind::DefaultPreviewMesh:
			case EControlRigTargetKind::DefaultItemTypeDisplayName:
			case EControlRigTargetKind::DefaultCustomThumbnail:
			case EControlRigTargetKind::DefaultRuntimeMaximumArraySize:
			case EControlRigTargetKind::DefaultRuntimeEnableProfiling:
			case EControlRigTargetKind::DefaultCompileSurpressInfoMessages:
			case EControlRigTargetKind::DefaultCompileSurpressWarnings:
			case EControlRigTargetKind::DefaultCompileSurpressErrors:
			case EControlRigTargetKind::DefaultCompileEnablePinWatches:
			case EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes:
			case EControlRigTargetKind::DefaultCompileWarnDuplicateEvents:
			case EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex:
			case EControlRigTargetKind::DefaultGraphShowNodeRunCounts:
			case EControlRigTargetKind::DefaultGraphNodeRunLowerBound:
			case EControlRigTargetKind::DefaultGraphNodeRunLimit:
			case EControlRigTargetKind::DefaultGraphAutoDetermineRange:
			case EControlRigTargetKind::DefaultGraphTagDisplayMode:
			{
				TSharedPtr<FJsonObject> DefaultsObject;
				if (!TryGetDefaultsObject(OutPreviewSnapshot, DefaultsObject))
				{
					OutReason = TEXT("Preview snapshot is missing defaults.");
					return false;
				}

				if (Step.Target.Kind == EControlRigTargetKind::DefaultPreviewMesh)
				{
					DefaultsObject->SetField(TEXT("preview_mesh"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}
				else if (Step.Target.Kind == EControlRigTargetKind::DefaultItemTypeDisplayName)
				{
					DefaultsObject->SetField(TEXT("item_type_display_name"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}
				else if (Step.Target.Kind == EControlRigTargetKind::DefaultCustomThumbnail)
				{
					DefaultsObject->SetField(TEXT("custom_thumbnail"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}
				else if (Step.Target.Kind == EControlRigTargetKind::DefaultRuntimeMaximumArraySize || Step.Target.Kind == EControlRigTargetKind::DefaultRuntimeEnableProfiling)
				{
					TSharedPtr<FJsonObject> RuntimeObject;
					if (!TryGetObjectField(DefaultsObject, TEXT("runtime_settings"), RuntimeObject))
					{
						OutReason = TEXT("Preview snapshot is missing defaults.runtime_settings.");
						return false;
					}

					RuntimeObject->SetField(
						Step.Target.Kind == EControlRigTargetKind::DefaultRuntimeMaximumArraySize ? TEXT("maximum_array_size") : TEXT("enable_profiling"),
						UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}
				else if (Step.Target.Kind >= EControlRigTargetKind::DefaultCompileSurpressInfoMessages && Step.Target.Kind <= EControlRigTargetKind::DefaultCompileWarnDuplicateEvents)
				{
					TSharedPtr<FJsonObject> CompileObject;
					if (!TryGetObjectField(DefaultsObject, TEXT("compile_settings"), CompileObject))
					{
						OutReason = TEXT("Preview snapshot is missing defaults.compile_settings.");
						return false;
					}

					const TCHAR* FieldName =
						Step.Target.Kind == EControlRigTargetKind::DefaultCompileSurpressInfoMessages ? TEXT("surpress_info_messages") :
						Step.Target.Kind == EControlRigTargetKind::DefaultCompileSurpressWarnings ? TEXT("surpress_warnings") :
						Step.Target.Kind == EControlRigTargetKind::DefaultCompileSurpressErrors ? TEXT("surpress_errors") :
						Step.Target.Kind == EControlRigTargetKind::DefaultCompileEnablePinWatches ? TEXT("enable_pin_watches") :
						Step.Target.Kind == EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes ? TEXT("warn_about_deprecated_nodes") :
						TEXT("warn_about_duplicate_events");
					CompileObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}
				else
				{
					TSharedPtr<FJsonObject> GraphObject;
					if (!TryGetObjectField(DefaultsObject, TEXT("graph_display_settings"), GraphObject))
					{
						OutReason = TEXT("Preview snapshot is missing defaults.graph_display_settings.");
						return false;
					}

					const TCHAR* FieldName =
						Step.Target.Kind == EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex ? TEXT("show_node_instruction_index") :
						Step.Target.Kind == EControlRigTargetKind::DefaultGraphShowNodeRunCounts ? TEXT("show_node_run_counts") :
						Step.Target.Kind == EControlRigTargetKind::DefaultGraphNodeRunLowerBound ? TEXT("node_run_lower_bound") :
						Step.Target.Kind == EControlRigTargetKind::DefaultGraphNodeRunLimit ? TEXT("node_run_limit") :
						Step.Target.Kind == EControlRigTargetKind::DefaultGraphAutoDetermineRange ? TEXT("auto_determine_range") :
						TEXT("tag_display_mode");
					GraphObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				}

				break;
			}

			case EControlRigTargetKind::VariableDefaultValue:
			{
				TSharedPtr<FJsonObject> VariablesObject;
				if (!TryGetVariablesObject(OutPreviewSnapshot, VariablesObject))
				{
					OutReason = TEXT("Preview snapshot is missing variables.");
					return false;
				}

				TSharedPtr<FJsonObject> VariableObject;
				if (!TryGetObjectField(VariablesObject, *Step.Target.VariableName, VariableObject))
				{
					OutReason = TEXT("Preview snapshot variable could not be resolved.");
					return false;
				}

				VariableObject->SetField(TEXT("default_value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				break;
			}

			case EControlRigTargetKind::HierarchyElementsStructure:
			{
				ApplyHierarchySummaryToPreview(OutPreviewSnapshot, Step.HierarchyElementsValue);
				break;
			}

			case EControlRigTargetKind::ModuleReferencesStructure:
			{
				TSharedPtr<FJsonObject> ModulesObject;
				if (!TryGetModulesObject(OutPreviewSnapshot, ModulesObject))
				{
					OutReason = TEXT("Preview snapshot is missing modules.");
					return false;
				}

				ModulesObject->SetField(TEXT("references"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				break;
			}

			default:
			{
				TSharedPtr<FJsonObject> ElementObject;
				if (!TryFindHierarchyElementInSnapshot(OutPreviewSnapshot, Step.Target, ElementObject))
				{
					OutReason = TEXT("Preview snapshot hierarchy element could not be resolved.");
					return false;
				}

				switch (Step.Target.Kind)
				{
				case EControlRigTargetKind::HierarchyLocalTransform:
					ElementObject->SetField(TEXT("local_transform"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
					break;
				case EControlRigTargetKind::HierarchyGlobalTransform:
					ElementObject->SetField(TEXT("global_transform"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
					break;
				case EControlRigTargetKind::HierarchyInitialLocalTransform:
					ElementObject->SetField(TEXT("initial_local_transform"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
					break;
				case EControlRigTargetKind::HierarchyInitialGlobalTransform:
					ElementObject->SetField(TEXT("initial_global_transform"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
					break;
				case EControlRigTargetKind::HierarchyCurveValue:
					ElementObject->SetField(TEXT("curve_value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
					break;
				default:
				{
					TSharedPtr<FJsonObject> ControlObject;
					if (!TryGetObjectField(ElementObject, TEXT("control"), ControlObject))
					{
						OutReason = TEXT("Preview snapshot hierarchy element is missing a control object.");
						return false;
					}

					const TCHAR* FieldName =
						Step.Target.Kind == EControlRigTargetKind::HierarchyControlShapeName ? TEXT("shape_name") :
						Step.Target.Kind == EControlRigTargetKind::HierarchyControlShapeVisible ? TEXT("shape_visible") :
						Step.Target.Kind == EControlRigTargetKind::HierarchyControlShapeColor ? TEXT("shape_color") :
						Step.Target.Kind == EControlRigTargetKind::HierarchyControlCurrentValue ? TEXT("current_value") :
						Step.Target.Kind == EControlRigTargetKind::HierarchyControlInitialValue ? TEXT("initial_value") :
						Step.Target.Kind == EControlRigTargetKind::HierarchyControlIsTransientControl ? TEXT("is_transient_control") :
						Step.Target.Kind == EControlRigTargetKind::HierarchyControlGroupWithParentControl ? TEXT("group_with_parent_control") :
						TEXT("restrict_space_switching");
					ControlObject->SetField(FieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
					break;
				}
				}

				break;
			}
			}
		}

		return true;
	}

	void AddStepIfChanged(TArray<FUnrealAssistantJsonPatchChange>& OutChanges, const FUnrealAssistantControlRigPatchStep& Step)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Step.Target.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
	}

	bool DoWritableRouteValuesMatch(
		const TArray<FUnrealAssistantControlRigPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FUnrealAssistantControlRigPatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentRouteValue(LeftSnapshot, Step.Target),
				GetCurrentRouteValue(RightSnapshot, Step.Target)))
			{
				return false;
			}
		}

		return true;
	}

	FString GetBlueprintCompileStatusString(const UBlueprint* Blueprint)
	{
		if (Blueprint == nullptr)
		{
			return TEXT("Unknown");
		}

		switch (Blueprint->Status)
		{
		case BS_Unknown:
			return TEXT("Unknown");
		case BS_Dirty:
			return TEXT("Dirty");
		case BS_Error:
			return TEXT("Error");
		case BS_UpToDate:
			return TEXT("UpToDate");
		case BS_BeingCreated:
			return TEXT("BeingCreated");
		case BS_UpToDateWithWarnings:
			return TEXT("UpToDateWithWarnings");
		default:
			return TEXT("Unknown");
		}
	}

	TSharedPtr<FJsonObject> MakeCompileResult(UBlueprint* Blueprint, bool bAttempted, bool bSuccess, int32 ErrorCount, int32 WarningCount)
	{
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("attempted"), bAttempted);
		Result->SetBoolField(TEXT("success"), bSuccess);
		Result->SetBoolField(TEXT("skipped"), !bAttempted);
		Result->SetStringField(TEXT("status"), GetBlueprintCompileStatusString(Blueprint));
		Result->SetNumberField(TEXT("error_count"), ErrorCount);
		Result->SetNumberField(TEXT("warning_count"), WarningCount);
		return Result;
	}

	bool IsCompileSuccessful(const UBlueprint* Blueprint, int32 ErrorCount)
	{
		return Blueprint != nullptr && ErrorCount == 0 && Blueprint->Status != BS_Error;
	}

	bool TryCompileBlueprint(UControlRigBlueprint* ControlRigBlueprint, TSharedPtr<FJsonObject>& OutCompileResult, FUnrealAssistantCommandError& OutError)
	{
		FCompilerResultsLog CompilerLog;
		FKismetEditorUtilities::CompileBlueprint(ControlRigBlueprint, EBlueprintCompileOptions::None, &CompilerLog);

		const bool bSuccess = IsCompileSuccessful(ControlRigBlueprint, CompilerLog.NumErrors);
		OutCompileResult = MakeCompileResult(ControlRigBlueprint, true, bSuccess, CompilerLog.NumErrors, CompilerLog.NumWarnings);
		if (bSuccess)
		{
			return true;
		}

		OutError = {
			TEXT("COMPILE_FAILED"),
			FString::Printf(TEXT("ControlRigBlueprint '%s' failed to compile after applying the patch."), ControlRigBlueprint != nullptr ? *ControlRigBlueprint->GetPathName() : TEXT("<null>")),
			ControlRigBlueprint != nullptr ? ControlRigBlueprint->GetPathName() : FString(),
			FString(),
			TEXT("Review compile_result for the compiler status and retry with a safer patch.")
		};
		return false;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UControlRigBlueprint* ControlRigBlueprint,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantControlRigPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();
		bool bSawStructureRoute = false;
		bool bSawLayerOneRoute = false;

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantControlRigPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, ControlRigBlueprint, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			const bool bIsStructureRoute =
				Step.Target.Kind == EControlRigTargetKind::HierarchyElementsStructure
				|| Step.Target.Kind == EControlRigTargetKind::ModuleReferencesStructure;
			bSawStructureRoute |= bIsStructureRoute;
			bSawLayerOneRoute |= !bIsStructureRoute;

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current ControlRigBlueprint value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		if (bSawStructureRoute && bSawLayerOneRoute)
		{
			OutErrors.Add(MakePatchError(
				TEXT("MIXED_LAYER_PATCH"),
				TEXT("ControlRig Layer 2 exact structure routes cannot be mixed with Layer 1 property routes in one request."),
				AssetData.PackageName.ToString(),
				TEXT("/"),
				ControlRigStructurePatchHint));
			return false;
		}

		return true;
	}

	bool TryLoadModuleClass(const FString& ReferencePath, TSubclassOf<UControlRig>& OutClass, FString& OutReason)
	{
		OutClass = nullptr;
		if (ReferencePath.IsEmpty())
		{
			OutReason = TEXT("Module class reference cannot be empty.");
			return false;
		}

		UClass* LoadedClass = FSoftClassPath(ReferencePath).TryLoadClass<UControlRig>();
		if (LoadedClass == nullptr)
		{
			OutReason = FString::Printf(TEXT("Referenced module class '%s' could not be loaded."), *ReferencePath);
			return false;
		}

		if (!LoadedClass->IsChildOf(UControlRig::StaticClass()))
		{
			OutReason = FString::Printf(TEXT("Referenced module class '%s' is not a ControlRig class."), *ReferencePath);
			return false;
		}

		UControlRig* ModuleCDO = LoadedClass->GetDefaultObject<UControlRig>();
		if (ModuleCDO == nullptr || !ModuleCDO->IsRigModule())
		{
			OutReason = FString::Printf(TEXT("Referenced class '%s' is not a rig module."), *ReferencePath);
			return false;
		}

		OutClass = LoadedClass;
		return true;
	}

	bool TryResolveLiveElementKey(UControlRigBlueprint* ControlRigBlueprint, const FString& ElementKeyString, FRigElementKey& OutKey, FString& OutReason)
	{
		if (!TryParseRigElementKey(ElementKeyString, OutKey, OutReason))
		{
			return false;
		}

		if (ControlRigBlueprint == nullptr || ControlRigBlueprint->Hierarchy == nullptr || ControlRigBlueprint->Hierarchy->Find(OutKey) == nullptr)
		{
			OutReason = FString::Printf(TEXT("Hierarchy element '%s' no longer exists in the live ControlRigBlueprint."), *ElementKeyString);
			return false;
		}

		return true;
	}

	bool TryResolveControlSettingsFromCanonical(
		UControlRigBlueprint* ControlRigBlueprint,
		const FCanonicalControlRigHierarchyElement& Element,
		const FCanonicalControlRigHierarchyControl& CanonicalControl,
		FRigControlSettings& OutSettings,
		FString& OutReason)
	{
		int64 EnumValue = 0;
		FString CanonicalEnumName;
		if (!TryResolveEnumValueByName(StaticEnum<ERigControlType>(), CanonicalControl.ControlType, EnumValue, CanonicalEnumName))
		{
			OutReason = FString::Printf(TEXT("Control '%s' uses unsupported control_type '%s'."), *Element.Key, *CanonicalControl.ControlType);
			return false;
		}
		OutSettings.ControlType = static_cast<ERigControlType>(EnumValue);

		if (!TryResolveEnumValueByName(StaticEnum<ERigControlAnimationType>(), CanonicalControl.AnimationType, EnumValue, CanonicalEnumName))
		{
			OutReason = FString::Printf(TEXT("Control '%s' uses unsupported animation_type '%s'."), *Element.Key, *CanonicalControl.AnimationType);
			return false;
		}
		OutSettings.AnimationType = static_cast<ERigControlAnimationType>(EnumValue);
		OutSettings.DisplayName = FName(*Element.DisplayName);
		OutSettings.ShapeName = FName(*CanonicalControl.ShapeName);
		OutSettings.ShapeColor = CanonicalControl.ShapeColor;
		OutSettings.bShapeVisible = CanonicalControl.bShapeVisible;
		OutSettings.bIsTransientControl = CanonicalControl.bIsTransientControl;
		OutSettings.bGroupWithParentControl = CanonicalControl.bGroupWithParentControl;
		OutSettings.bRestrictSpaceSwitching = CanonicalControl.bRestrictSpaceSwitching;

		if (CanonicalControl.ControlEnum.IsEmpty())
		{
			OutSettings.ControlEnum = nullptr;
		}
		else
		{
			UEnum* ControlEnum = nullptr;
			if (!TryLoadTypedReference<UEnum>(CanonicalControl.ControlEnum, ControlEnum, OutReason))
			{
				OutReason = FString::Printf(TEXT("Control '%s' has invalid control_enum: %s"), *Element.Key, *OutReason);
				return false;
			}
			OutSettings.ControlEnum = ControlEnum;
		}

		EEulerRotationOrder RotationOrder = EEulerRotationOrder::YZX;
		if (!TryParseEulerRotationOrderName(CanonicalControl.PreferredRotationOrder, RotationOrder, CanonicalEnumName))
		{
			OutReason = FString::Printf(TEXT("Control '%s' has invalid preferred_rotation_order '%s'."), *Element.Key, *CanonicalControl.PreferredRotationOrder);
			return false;
		}
		OutSettings.bUsePreferredRotationOrder = true;
		OutSettings.PreferredRotationOrder = RotationOrder;

		OutSettings.DrivenControls.Reset();
		OutSettings.DrivenControls.Reserve(CanonicalControl.DrivenControls.Num());
		for (const FString& DrivenKeyString : CanonicalControl.DrivenControls)
		{
			FRigElementKey DrivenKey;
			if (!TryResolveLiveElementKey(ControlRigBlueprint, DrivenKeyString, DrivenKey, OutReason))
			{
				OutReason = FString::Printf(TEXT("Control '%s' cannot resolve driven control '%s': %s"), *Element.Key, *DrivenKeyString, *OutReason);
				return false;
			}
			OutSettings.DrivenControls.Add(DrivenKey);
		}

		return true;
	}

	bool TryApplyHierarchyElementsStructureStep(
		UControlRigBlueprint* ControlRigBlueprint,
		const FUnrealAssistantControlRigPatchStep& Step,
		FString& OutReason)
	{
		if (ControlRigBlueprint == nullptr || ControlRigBlueprint->Hierarchy == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint hierarchy is unavailable.");
			return false;
		}

		URigHierarchy* Hierarchy = ControlRigBlueprint->Hierarchy;
		URigHierarchyController* HierarchyController = Hierarchy->GetController(true);
		if (HierarchyController == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint hierarchy controller is unavailable.");
			return false;
		}

		TMap<FString, const FCanonicalControlRigHierarchyElement*> DesiredByKey;
		for (const FCanonicalControlRigHierarchyElement& Element : Step.HierarchyElementsValue)
		{
			DesiredByKey.Add(Element.Key, &Element);
		}

		TArray<FRigElementKey> ExistingKeys;
		ExistingKeys.Reserve(Hierarchy->Num());
		for (int32 ElementIndex = 0; ElementIndex < Hierarchy->Num(); ++ElementIndex)
		{
			if (FRigBaseElement* Element = Hierarchy->Get(ElementIndex))
			{
				ExistingKeys.Add(Element->GetKey());
			}
		}

		TMap<FString, int32> DepthByKey;
		TMap<FString, bool> VisitState;
		TFunction<int32(const FRigElementKey&)> ResolveDepth = [&](const FRigElementKey& Key) -> int32
		{
			const FString KeyString = Key.ToString();
			if (const int32* ExistingDepth = DepthByKey.Find(KeyString))
			{
				return *ExistingDepth;
			}

			if (const bool* ExistingState = VisitState.Find(KeyString))
			{
				if (!*ExistingState)
				{
					OutReason = FString::Printf(TEXT("Live ControlRig hierarchy contains a parent cycle involving '%s'."), *KeyString);
				}
				return 0;
			}

			VisitState.Add(KeyString, false);
			const TArray<FRigElementKey> Parents = Hierarchy->GetParents(Key, false);
			if (Parents.Num() > 1)
			{
				OutReason = FString::Printf(TEXT("Live hierarchy element '%s' has %d parents. Exact /hierarchy/elements currently supports at most one parent because parent weights are not exported yet."), *KeyString, Parents.Num());
				return 0;
			}

			const int32 Depth = Parents.IsEmpty() ? 0 : ResolveDepth(Parents[0]) + 1;
			VisitState[KeyString] = true;
			DepthByKey.Add(KeyString, Depth);
			return Depth;
		};

		TArray<FRigElementKey> KeysToRemove;
		for (const FRigElementKey& ExistingKey : ExistingKeys)
		{
			if (!DesiredByKey.Contains(ExistingKey.ToString()))
			{
				KeysToRemove.Add(ExistingKey);
			}
		}

		KeysToRemove.Sort([&](const FRigElementKey& Left, const FRigElementKey& Right)
		{
			return ResolveDepth(Left) > ResolveDepth(Right);
		});

		if (!OutReason.IsEmpty())
		{
			return false;
		}

		for (const FRigElementKey& KeyToRemove : KeysToRemove)
		{
			if (!HierarchyController->RemoveElement(KeyToRemove, false, false))
			{
				OutReason = FString::Printf(TEXT("Failed to remove hierarchy element '%s' during exact /hierarchy/elements apply."), *KeyToRemove.ToString());
				return false;
			}
		}

		TSet<FString> PendingAdditions;
		for (const FCanonicalControlRigHierarchyElement& Element : Step.HierarchyElementsValue)
		{
			FRigElementKey ParsedKey;
			FString ParseReason;
			if (!TryParseRigElementKey(Element.Key, ParsedKey, ParseReason))
			{
				OutReason = ParseReason;
				return false;
			}

			if (Hierarchy->Find(ParsedKey) == nullptr)
			{
				PendingAdditions.Add(Element.Key);
			}
		}

		while (!PendingAdditions.IsEmpty())
		{
			bool bAddedAny = false;
			for (const FCanonicalControlRigHierarchyElement& Element : Step.HierarchyElementsValue)
			{
				if (!PendingAdditions.Contains(Element.Key))
				{
					continue;
				}

				FRigElementKey DesiredKey;
				if (!TryParseRigElementKey(Element.Key, DesiredKey, OutReason))
				{
					return false;
				}

				FRigElementKey ParentKey;
				if (!Element.Parents.IsEmpty())
				{
					if (!TryParseRigElementKey(Element.Parents[0], ParentKey, OutReason))
					{
						return false;
					}

					if (Hierarchy->Find(ParentKey) == nullptr)
					{
						continue;
					}
				}

				FRigElementKey AddedKey;
				switch (DesiredKey.Type)
				{
				case ERigElementType::Bone:
					AddedKey = HierarchyController->AddBone(DesiredKey.Name, ParentKey, Element.InitialGlobalTransform, true, ERigBoneType::User, false, false);
					break;

				case ERigElementType::Null:
					AddedKey = HierarchyController->AddNull(DesiredKey.Name, ParentKey, Element.InitialGlobalTransform, true, false, false);
					break;

				case ERigElementType::Control:
				{
					if (!Element.Control.IsSet())
					{
						OutReason = FString::Printf(TEXT("New control element '%s' is missing its exported control object."), *Element.Key);
						return false;
					}

					FRigControlSettings Settings;
					if (!TryResolveControlSettingsFromCanonical(ControlRigBlueprint, Element, Element.Control.GetValue(), Settings, OutReason))
					{
						return false;
					}

					FRigControlValue InitialValue;
					FString CanonicalValueString;
					if (!TryParseControlValueString(Element.Control->InitialValue, Settings.ControlType, InitialValue, CanonicalValueString, OutReason))
					{
						OutReason = FString::Printf(TEXT("New control '%s' has invalid initial_value: %s"), *Element.Key, *OutReason);
						return false;
					}

					AddedKey = HierarchyController->AddControl(DesiredKey.Name, ParentKey, Settings, InitialValue, FTransform::Identity, FTransform::Identity, false, false);
					break;
				}

				case ERigElementType::Curve:
					AddedKey = HierarchyController->AddCurve(DesiredKey.Name, static_cast<float>(Element.CurveValue.Get(0.0)), false, false);
					break;

				case ERigElementType::Socket:
					AddedKey = HierarchyController->AddSocket(DesiredKey.Name, ParentKey, Element.InitialGlobalTransform, true, FLinearColor::White, FString(), false, false);
					break;

				case ERigElementType::Connector:
					AddedKey = HierarchyController->AddConnector(DesiredKey.Name, FRigConnectorSettings(), false, false);
					break;

				case ERigElementType::Reference:
					OutReason = FString::Printf(TEXT("Exact /hierarchy/elements does not author new Reference elements yet because the export does not contain a reference transform delegate for '%s'."), *Element.Key);
					return false;

				default:
					OutReason = FString::Printf(TEXT("Exact /hierarchy/elements does not support new element type '%s'."), *Element.Type);
					return false;
				}

				if (!AddedKey.IsValid() || AddedKey != DesiredKey || Hierarchy->Find(DesiredKey) == nullptr)
				{
					OutReason = FString::Printf(TEXT("Failed to create hierarchy element '%s' during exact /hierarchy/elements apply."), *Element.Key);
					return false;
				}

				PendingAdditions.Remove(Element.Key);
				bAddedAny = true;
			}

			if (!bAddedAny)
			{
				OutReason = TEXT("Exact /hierarchy/elements could not resolve the requested parent order for one or more new elements.");
				return false;
			}
		}

		for (const FCanonicalControlRigHierarchyElement& Element : Step.HierarchyElementsValue)
		{
			FRigElementKey ChildKey;
			if (!TryResolveLiveElementKey(ControlRigBlueprint, Element.Key, ChildKey, OutReason))
			{
				return false;
			}

			const TArray<FRigElementKey> CurrentParents = Hierarchy->GetParents(ChildKey, false);
			if (CurrentParents.Num() > 1)
			{
				OutReason = FString::Printf(TEXT("Live hierarchy element '%s' has %d parents. Exact /hierarchy/elements currently supports at most one parent because parent weights are not exported yet."), *Element.Key, CurrentParents.Num());
				return false;
			}

			if (Element.Parents.IsEmpty())
			{
				if (!CurrentParents.IsEmpty() && !HierarchyController->RemoveAllParents(ChildKey, false, false, false))
				{
					OutReason = FString::Printf(TEXT("Failed to detach hierarchy element '%s' from its parent."), *Element.Key);
					return false;
				}
				continue;
			}

			FRigElementKey ParentKey;
			if (!TryResolveLiveElementKey(ControlRigBlueprint, Element.Parents[0], ParentKey, OutReason))
			{
				return false;
			}

			if (CurrentParents.Num() != 1 || CurrentParents[0] != ParentKey)
			{
				if (!HierarchyController->SetParent(ChildKey, ParentKey, false, false, false))
				{
					OutReason = FString::Printf(TEXT("Failed to set parent '%s' for hierarchy element '%s'."), *Element.Parents[0], *Element.Key);
					return false;
				}
			}
		}

		for (const FCanonicalControlRigHierarchyElement& ParentElement : Step.HierarchyElementsValue)
		{
			if (ParentElement.Children.IsEmpty())
			{
				continue;
			}

			for (int32 ChildIndex = 0; ChildIndex < ParentElement.Children.Num(); ++ChildIndex)
			{
				FRigElementKey ChildKey;
				if (!TryResolveLiveElementKey(ControlRigBlueprint, ParentElement.Children[ChildIndex], ChildKey, OutReason))
				{
					return false;
				}

				FRigElementKey LiveParentKey;
				if (!TryResolveLiveElementKey(ControlRigBlueprint, ParentElement.Key, LiveParentKey, OutReason))
				{
					return false;
				}

				const TArray<FRigElementKey> SiblingKeys = Hierarchy->GetChildren(LiveParentKey, false);

				const int32 CurrentIndex = SiblingKeys.IndexOfByKey(ChildKey);
				if (CurrentIndex == INDEX_NONE)
				{
					OutReason = FString::Printf(TEXT("Failed to locate live sibling order for hierarchy element '%s'."), *ParentElement.Children[ChildIndex]);
					return false;
				}

				if (CurrentIndex != ChildIndex && !HierarchyController->ReorderElement(ChildKey, ChildIndex, false, false))
				{
					OutReason = FString::Printf(TEXT("Failed to reorder hierarchy element '%s' during exact /hierarchy/elements apply."), *ParentElement.Children[ChildIndex]);
					return false;
				}
			}
		}

		TArray<FRigElementKey> SelectedKeys;
		SelectedKeys.Reserve(Step.HierarchyElementsValue.Num());
		for (const FCanonicalControlRigHierarchyElement& Element : Step.HierarchyElementsValue)
		{
			FRigElementKey ElementKey;
			if (!TryResolveLiveElementKey(ControlRigBlueprint, Element.Key, ElementKey, OutReason))
			{
				return false;
			}

			if (Element.Type.Equals(TEXT("Control"), ESearchCase::CaseSensitive))
			{
				FRigControlElement* ControlElement = Hierarchy->Find<FRigControlElement>(ElementKey);
				if (ControlElement == nullptr || !Element.Control.IsSet())
				{
					OutReason = FString::Printf(TEXT("Control hierarchy element '%s' is missing live control data."), *Element.Key);
					return false;
				}

				FRigControlSettings Settings = ControlElement->Settings;
				if (!TryResolveControlSettingsFromCanonical(ControlRigBlueprint, Element, Element.Control.GetValue(), Settings, OutReason))
				{
					return false;
				}
				Hierarchy->SetControlSettings(ControlElement, Settings, false, true);

				if (ControlElement->GetDisplayName().ToString() != Element.DisplayName)
				{
					HierarchyController->SetDisplayName(ElementKey, FName(*Element.DisplayName), false, false, false);
				}
			}
			else if (!Element.DisplayName.Equals(Element.Name, ESearchCase::CaseSensitive))
			{
				OutReason = FString::Printf(TEXT("Non-control hierarchy element '%s' cannot change display_name independently from name."), *Element.Key);
				return false;
			}

			if (Element.bHasTransforms)
			{
				Hierarchy->SetInitialLocalTransform(ElementKey, Element.InitialLocalTransform, true, false);
				Hierarchy->SetLocalTransform(ElementKey, Element.LocalTransform, false, true, false);
			}

			if (Element.CurveValue.IsSet())
			{
				FRigCurveElement* CurveElement = Hierarchy->Find<FRigCurveElement>(ElementKey);
				if (CurveElement == nullptr)
				{
					OutReason = FString::Printf(TEXT("Hierarchy element '%s' is not a live curve."), *Element.Key);
					return false;
				}
				Hierarchy->SetCurveValue(CurveElement, static_cast<float>(Element.CurveValue.GetValue()), false, true);
			}

			if (Element.bSelected)
			{
				SelectedKeys.Add(ElementKey);
			}
		}

		for (const FCanonicalControlRigHierarchyElement& Element : Step.HierarchyElementsValue)
		{
			if (!Element.Control.IsSet())
			{
				continue;
			}

			FRigElementKey ControlKey;
			if (!TryResolveLiveElementKey(ControlRigBlueprint, Element.Key, ControlKey, OutReason))
			{
				return false;
			}

			FRigControlElement* ControlElement = Hierarchy->Find<FRigControlElement>(ControlKey);
			if (ControlElement == nullptr)
			{
				OutReason = FString::Printf(TEXT("Hierarchy element '%s' is not a live control."), *Element.Key);
				return false;
			}

			FRigControlValue CurrentValue;
			FString CanonicalValueString;
			if (!TryParseControlValueString(Element.Control->CurrentValue, ControlElement->Settings.ControlType, CurrentValue, CanonicalValueString, OutReason))
			{
				OutReason = FString::Printf(TEXT("Control '%s' has invalid current_value: %s"), *Element.Key, *OutReason);
				return false;
			}

			FRigControlValue InitialValue;
			if (!TryParseControlValueString(Element.Control->InitialValue, ControlElement->Settings.ControlType, InitialValue, CanonicalValueString, OutReason))
			{
				OutReason = FString::Printf(TEXT("Control '%s' has invalid initial_value: %s"), *Element.Key, *OutReason);
				return false;
			}

			Hierarchy->SetControlValue(ControlElement, CurrentValue, ERigControlValueType::Current, false, true);
			Hierarchy->SetControlValue(ControlElement, InitialValue, ERigControlValueType::Initial, false, true);
		}

		if (!HierarchyController->SetSelection(SelectedKeys, false, false))
		{
			OutReason = TEXT("Failed to restore hierarchy selection for exact /hierarchy/elements.");
			return false;
		}

		return true;
	}

	bool TryApplyModuleReferencesStructureStep(
		UControlRigBlueprint* ControlRigBlueprint,
		const FUnrealAssistantControlRigPatchStep& Step,
		FString& OutReason)
	{
		if (ControlRigBlueprint == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint is null.");
			return false;
		}

		UModularRigController* ModularController = ControlRigBlueprint->GetModularRigController();
		if (ModularController == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint does not expose a modular rig controller.");
			return false;
		}

		TArray<FString> CurrentModulePaths;
		ControlRigBlueprint->ModularRigModel.ForEachModule([&CurrentModulePaths](const FRigModuleReference* Module) -> bool
		{
			CurrentModulePaths.Add(Module->GetModulePath().GetPath());
			return true;
		});

		TSet<FString> DesiredModulePaths;
		for (const FCanonicalControlRigModuleReference& Reference : Step.ModuleReferencesValue)
		{
			DesiredModulePaths.Add(Reference.ModulePath);
		}

		TArray<FString> PathsToRemove;
		for (const FString& CurrentPath : CurrentModulePaths)
		{
			if (!DesiredModulePaths.Contains(CurrentPath))
			{
				PathsToRemove.Add(CurrentPath);
			}
		}

		PathsToRemove.Sort([](const FString& Left, const FString& Right)
		{
			return CountModulePathDepth(Left) > CountModulePathDepth(Right);
		});

		for (const FString& ModulePath : PathsToRemove)
		{
			const FRigModuleReference* Module = ControlRigBlueprint->ModularRigModel.FindModuleByPath(ModulePath);
			if (Module == nullptr || !ModularController->DeleteModule(Module->Name, false))
			{
				OutReason = FString::Printf(TEXT("Failed to delete module '%s' during exact /modules/references apply."), *ModulePath);
				return false;
			}
		}

		TArray<FCanonicalControlRigModuleReference> DesiredReferences = Step.ModuleReferencesValue;
		DesiredReferences.Sort([](const FCanonicalControlRigModuleReference& Left, const FCanonicalControlRigModuleReference& Right)
		{
			const int32 LeftDepth = CountModulePathDepth(Left.ModulePath);
			const int32 RightDepth = CountModulePathDepth(Right.ModulePath);
			if (LeftDepth == RightDepth)
			{
				return Left.ModulePath < Right.ModulePath;
			}
			return LeftDepth < RightDepth;
		});

		for (const FCanonicalControlRigModuleReference& Reference : DesiredReferences)
		{
			TSubclassOf<UControlRig> DesiredClass;
			if (!TryLoadModuleClass(Reference.ReferencedModuleClass, DesiredClass, OutReason))
			{
				OutReason = FString::Printf(TEXT("Module reference '%s' is invalid: %s"), *Reference.ModulePath, *OutReason);
				return false;
			}

			if (const FRigModuleReference* ExistingModule = ControlRigBlueprint->ModularRigModel.FindModuleByPath(Reference.ModulePath))
			{
				const FString ExistingClassPath = ExistingModule->Class.ToSoftObjectPath().ToString();
				const FString DesiredClassPath = DesiredClass.Get() != nullptr ? DesiredClass->GetPathName() : FString();
				if (ExistingClassPath != DesiredClassPath && !ModularController->SwapModuleClass(ExistingModule->Name, DesiredClass, false))
				{
					OutReason = FString::Printf(TEXT("Failed to swap module class for '%s' during exact /modules/references apply."), *Reference.ModulePath);
					return false;
				}
				continue;
			}

			FString ParentPath;
			FString ModuleName;
			FName ParentModuleName = NAME_None;
			if (FRigHierarchyModulePath(Reference.ModulePath).Split(&ParentPath, &ModuleName))
			{
				const FRigModuleReference* ParentModule = ControlRigBlueprint->ModularRigModel.FindModuleByPath(ParentPath);
				if (ParentModule == nullptr)
				{
					OutReason = FString::Printf(TEXT("Module reference '%s' cannot resolve parent module '%s' in the live ControlRigBlueprint."), *Reference.ModulePath, *ParentPath);
					return false;
				}
				ParentModuleName = ParentModule->Name;
			}
			else
			{
				ModuleName = Reference.ModulePath;
			}

			if (ModularController->AddModule(FName(*ModuleName), DesiredClass, ParentModuleName, false).IsNone())
			{
				OutReason = FString::Printf(TEXT("Failed to add module '%s' during exact /modules/references apply."), *Reference.ModulePath);
				return false;
			}
		}

		ControlRigBlueprint->ModularRigModel.UpdateCachedChildren();
		ControlRigBlueprint->ModuleReferenceData.Reset();
		ControlRigBlueprint->ModularRigModel.ForEachModule([ControlRigBlueprint](const FRigModuleReference* Module) -> bool
		{
			ControlRigBlueprint->ModuleReferenceData.Add(FModuleReferenceData(Module));
			return true;
		});

		return true;
	}

	bool TryApplyPatchSteps(UControlRigBlueprint* ControlRigBlueprint, const TArray<FUnrealAssistantControlRigPatchStep>& Steps, FString& OutReason)
	{
		if (ControlRigBlueprint == nullptr || ControlRigBlueprint->Hierarchy == nullptr)
		{
			OutReason = TEXT("ControlRigBlueprint hierarchy is unavailable.");
			return false;
		}

		ControlRigBlueprint->InitializeModelIfRequired(false);
		ControlRigBlueprint->Modify();
		ControlRigBlueprint->Hierarchy->Modify();
		ControlRigBlueprint->PreEditChange(nullptr);

		bool bTouchedHierarchy = false;
		for (const FUnrealAssistantControlRigPatchStep& Step : Steps)
		{
			switch (Step.Target.Kind)
			{
			case EControlRigTargetKind::DefaultPreviewMesh:
				ControlRigBlueprint->SetPreviewMesh(Step.PreviewMeshValue, false);
				break;
			case EControlRigTargetKind::DefaultItemTypeDisplayName:
				ControlRigBlueprint->ItemTypeDisplayName = FName(*Step.StringValue);
				break;
			case EControlRigTargetKind::DefaultCustomThumbnail:
				ControlRigBlueprint->CustomThumbnail = Step.StringValue;
				break;
			case EControlRigTargetKind::DefaultRuntimeMaximumArraySize:
				ControlRigBlueprint->VMRuntimeSettings.MaximumArraySize = Step.IntValue;
				break;
			case EControlRigTargetKind::DefaultRuntimeEnableProfiling:
				ControlRigBlueprint->VMRuntimeSettings.bEnableProfiling = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultCompileSurpressInfoMessages:
				ControlRigBlueprint->VMCompileSettings.SurpressInfoMessages = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultCompileSurpressWarnings:
				ControlRigBlueprint->VMCompileSettings.SurpressWarnings = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultCompileSurpressErrors:
				ControlRigBlueprint->VMCompileSettings.SurpressErrors = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultCompileEnablePinWatches:
				ControlRigBlueprint->VMCompileSettings.EnablePinWatches = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultCompileWarnDeprecatedNodes:
				ControlRigBlueprint->VMCompileSettings.bWarnAboutDeprecatedNodes = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultCompileWarnDuplicateEvents:
				ControlRigBlueprint->VMCompileSettings.bWarnAboutDuplicateEvents = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultGraphShowNodeInstructionIndex:
				ControlRigBlueprint->RigGraphDisplaySettings.bShowNodeInstructionIndex = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultGraphShowNodeRunCounts:
				ControlRigBlueprint->RigGraphDisplaySettings.bShowNodeRunCounts = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultGraphNodeRunLowerBound:
				ControlRigBlueprint->RigGraphDisplaySettings.NodeRunLowerBound = Step.IntValue;
				break;
			case EControlRigTargetKind::DefaultGraphNodeRunLimit:
				ControlRigBlueprint->RigGraphDisplaySettings.NodeRunLimit = Step.IntValue;
				break;
			case EControlRigTargetKind::DefaultGraphAutoDetermineRange:
				ControlRigBlueprint->RigGraphDisplaySettings.bAutoDetermineRange = Step.BoolValue;
				break;
			case EControlRigTargetKind::DefaultGraphTagDisplayMode:
				ControlRigBlueprint->RigGraphDisplaySettings.TagDisplayMode = Step.TagDisplayModeValue;
				break;
			case EControlRigTargetKind::VariableDefaultValue:
			{
				int32 VariableIndex = INDEX_NONE;
				if (!TryResolveLiveVariable(ControlRigBlueprint, Step.Target.VariableName, VariableIndex, OutReason))
				{
					return false;
				}

				if (!TryApplyVariableDefaultValueToCDO(ControlRigBlueprint, Step.Target.VariableName, Step.StringValue, OutReason))
				{
					return false;
				}

				ControlRigBlueprint->NewVariables[VariableIndex].DefaultValue = Step.StringValue;
				break;
			}
			case EControlRigTargetKind::HierarchyLocalTransform:
			case EControlRigTargetKind::HierarchyGlobalTransform:
			case EControlRigTargetKind::HierarchyInitialLocalTransform:
			case EControlRigTargetKind::HierarchyInitialGlobalTransform:
			{
				FRigElementKey ElementKey;
				if (!TryResolveLiveHierarchyKey(ControlRigBlueprint, Step.Target, ElementKey, OutReason))
				{
					return false;
				}

				bTouchedHierarchy = true;
				if (Step.Target.Kind == EControlRigTargetKind::HierarchyLocalTransform)
				{
					ControlRigBlueprint->Hierarchy->SetLocalTransform(ElementKey, Step.TransformValue, false, true, false);
				}
				else if (Step.Target.Kind == EControlRigTargetKind::HierarchyGlobalTransform)
				{
					ControlRigBlueprint->Hierarchy->SetGlobalTransform(ElementKey, Step.TransformValue, false, true, false);
				}
				else if (Step.Target.Kind == EControlRigTargetKind::HierarchyInitialLocalTransform)
				{
					ControlRigBlueprint->Hierarchy->SetInitialLocalTransform(ElementKey, Step.TransformValue, true, false);
				}
				else
				{
					ControlRigBlueprint->Hierarchy->SetInitialGlobalTransform(ElementKey, Step.TransformValue, true, false);
				}
				break;
			}
			case EControlRigTargetKind::HierarchyControlShapeName:
			case EControlRigTargetKind::HierarchyControlShapeVisible:
			case EControlRigTargetKind::HierarchyControlShapeColor:
			case EControlRigTargetKind::HierarchyControlIsTransientControl:
			case EControlRigTargetKind::HierarchyControlGroupWithParentControl:
			case EControlRigTargetKind::HierarchyControlRestrictSpaceSwitching:
			{
				FRigElementKey ControlKey;
				FRigControlElement* ControlElement = nullptr;
				if (!TryResolveLiveControlElement(ControlRigBlueprint, Step.Target, ControlKey, ControlElement, OutReason))
				{
					return false;
				}

				FRigControlSettings Settings = ControlElement->Settings;
				if (Step.Target.Kind == EControlRigTargetKind::HierarchyControlShapeName)
				{
					Settings.ShapeName = FName(*Step.StringValue);
				}
				else if (Step.Target.Kind == EControlRigTargetKind::HierarchyControlShapeVisible)
				{
					Settings.bShapeVisible = Step.BoolValue;
				}
				else if (Step.Target.Kind == EControlRigTargetKind::HierarchyControlShapeColor)
				{
					Settings.ShapeColor = Step.ColorValue;
				}
				else if (Step.Target.Kind == EControlRigTargetKind::HierarchyControlIsTransientControl)
				{
					Settings.bIsTransientControl = Step.BoolValue;
				}
				else if (Step.Target.Kind == EControlRigTargetKind::HierarchyControlGroupWithParentControl)
				{
					Settings.bGroupWithParentControl = Step.BoolValue;
				}
				else
				{
					Settings.bRestrictSpaceSwitching = Step.BoolValue;
				}

				bTouchedHierarchy = true;
				ControlRigBlueprint->Hierarchy->SetControlSettings(ControlElement, Settings, false, true);
				break;
			}
			case EControlRigTargetKind::HierarchyControlCurrentValue:
			case EControlRigTargetKind::HierarchyControlInitialValue:
			{
				FRigElementKey ControlKey;
				FRigControlElement* ControlElement = nullptr;
				if (!TryResolveLiveControlElement(ControlRigBlueprint, Step.Target, ControlKey, ControlElement, OutReason))
				{
					return false;
				}

				bTouchedHierarchy = true;
				ControlRigBlueprint->Hierarchy->SetControlValue(
					ControlElement,
					Step.ControlValue,
					Step.Target.Kind == EControlRigTargetKind::HierarchyControlCurrentValue ? ERigControlValueType::Current : ERigControlValueType::Initial,
					false,
					true);
				break;
			}
			case EControlRigTargetKind::HierarchyCurveValue:
			{
				FRigElementKey CurveKey;
				FRigCurveElement* CurveElement = nullptr;
				if (!TryResolveLiveCurveElement(ControlRigBlueprint, Step.Target, CurveKey, CurveElement, OutReason))
				{
					return false;
				}

				bTouchedHierarchy = true;
				ControlRigBlueprint->Hierarchy->SetCurveValue(CurveElement, static_cast<float>(Step.NumberValue), false, true);
				break;
			}
			case EControlRigTargetKind::HierarchyElementsStructure:
			{
				bTouchedHierarchy = true;
				if (!TryApplyHierarchyElementsStructureStep(ControlRigBlueprint, Step, OutReason))
				{
					return false;
				}
				break;
			}
			case EControlRigTargetKind::ModuleReferencesStructure:
			{
				bTouchedHierarchy = true;
				if (!TryApplyModuleReferencesStructureStep(ControlRigBlueprint, Step, OutReason))
				{
					return false;
				}
				break;
			}
			}
		}

		ControlRigBlueprint->PostEditChange();
		if (bTouchedHierarchy)
		{
			ControlRigBlueprint->PropagateHierarchyFromBPToInstances();
		}
		ControlRigBlueprint->RequestAutoVMRecompilation();
		ControlRigBlueprint->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UControlRigBlueprint* ControlRigBlueprint,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoCompile,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, ControlRigBlueprint, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantControlRigPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, ControlRigBlueprint, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
		for (const FUnrealAssistantControlRigPatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, Step);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);

		if (bDryRun)
		{
			OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not compile ControlRigBlueprint assets."));
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save ControlRigBlueprint assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective ControlRigBlueprint changes were planned."));
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective ControlRigBlueprint changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(ControlRigBlueprint, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoCompile)
		{
			FUnrealAssistantCommandError CompileError;
			if (!TryCompileBlueprint(ControlRigBlueprint, OutResult.CompileResult, CompileError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(CompileError));
				return false;
			}
		}
		else
		{
			OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("ControlRigBlueprint auto-compile is disabled in settings."));
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(ControlRigBlueprint, TEXT("ControlRigBlueprint"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("ControlRigBlueprint auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, ControlRigBlueprint, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live ControlRigBlueprint result differs from the dry-run preview snapshot after compile/save."));
		}

		return true;
	}
}

bool FUnrealAssistantControlRigBlueprintWriter::ExecutePatch(
	const FAssetData& AssetData,
	UControlRigBlueprint* ControlRigBlueprint,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	return ExecutePatchInternal(
		AssetData,
		ControlRigBlueprint,
		PatchOperations,
		bDryRun,
		RequestId,
		bAutoCompile,
		bAutoSave,
		OutResult);
}
