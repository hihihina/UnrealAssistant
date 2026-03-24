#include "ControlRig/UnrealAssistantControlRigBlueprintWriter.h"

#include "AssetRegistry/AssetData.h"
#include "ControlRigBlueprint.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"

namespace
{
	constexpr const TCHAR* ControlRigPatchHint = TEXT("Use export_asset_json first and patch active ControlRigBlueprint Layer 1 routes under /defaults, /variables, or /hierarchy.");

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
		HierarchyCurveValue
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
	};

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

	bool TryGetDefaultsObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutObject)
	{
		return TryGetObjectField(Snapshot, TEXT("defaults"), OutObject);
	}

	bool TryGetVariablesObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutObject)
	{
		return TryGetObjectField(Snapshot, TEXT("variables"), OutObject);
	}

	bool TryGetHierarchyElementsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		TSharedPtr<FJsonObject> HierarchyObject;
		return TryGetObjectField(Snapshot, TEXT("hierarchy"), HierarchyObject)
			&& HierarchyObject->TryGetArrayField(TEXT("elements"), OutArray)
			&& OutArray != nullptr;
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

		OutReason = TEXT("ControlRig routes must start with /defaults, /variables, or /hierarchy.");
		return false;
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

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantControlRigPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, ControlRigBlueprint, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current ControlRigBlueprint value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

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
