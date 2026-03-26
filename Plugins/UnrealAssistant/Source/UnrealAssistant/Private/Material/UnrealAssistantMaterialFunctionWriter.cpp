#include "Material/UnrealAssistantMaterialFunctionWriter.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "JsonObjectConverter.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialFunction.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr const TCHAR* MaterialFunctionPatchHint = TEXT("Use export_asset_json first and patch active MaterialFunction routes under /defaults, /interface/*/properties/*, /graph/expressions/*/properties/*, or exact /graph/comments.");
	constexpr const TCHAR* MaterialFunctionStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /graph/comments block. Do not mix this exact Layer 2 structure route with MaterialFunction Layer 1 routes.");

	enum class EMaterialFunctionTargetKind : uint8
	{
		FunctionProperty,
		InterfaceInputProperty,
		InterfaceOutputProperty,
		ExpressionProperty
	};

	enum class EMaterialFunctionStructureKind : uint8
	{
		GraphComments
	};

	struct FMaterialFunctionDefaultRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* SnapshotFieldName;
		const TCHAR* PropertyName;
	};

	struct FMaterialFunctionStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* SnapshotObjectPath;
		const TCHAR* SnapshotFieldName;
		EMaterialFunctionStructureKind Kind;
	};

	struct FResolvedMaterialFunctionBinding
	{
		EMaterialFunctionTargetKind TargetKind = EMaterialFunctionTargetKind::FunctionProperty;
		FString RoutePath;
		const FMaterialFunctionDefaultRouteSpec* DefaultRouteSpec = nullptr;
		FString StableEntryId;
		int32 SnapshotArrayIndex = INDEX_NONE;
		FString PropertyName;
		UObject* TargetObject = nullptr;
		FProperty* Property = nullptr;
	};

	struct FMaterialFunctionPatchStep
	{
		FResolvedMaterialFunctionBinding Binding;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FUnrealAssistantMaterialFunctionCommentSpec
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

	struct FMaterialFunctionStructurePatchStep
	{
		const FMaterialFunctionStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantMaterialFunctionCommentSpec> Comments;
	};

	const FMaterialFunctionDefaultRouteSpec MaterialFunctionDefaultRouteSpecs[] = {
		{ TEXT("/defaults/description"), TEXT("description"), TEXT("Description") },
		{ TEXT("/defaults/user_exposed_caption"), TEXT("user_exposed_caption"), TEXT("UserExposedCaption") },
		{ TEXT("/defaults/expose_to_library"), TEXT("expose_to_library"), TEXT("bExposeToLibrary") },
		{ TEXT("/defaults/enable_new_hlsl_generator"), TEXT("enable_new_hlsl_generator"), TEXT("bEnableNewHLSLGenerator") },
		{ TEXT("/defaults/preview_blend_mode"), TEXT("preview_blend_mode"), TEXT("PreviewBlendMode") },
		{ TEXT("/defaults/preview_material_domain"), TEXT("preview_material_domain"), TEXT("PreviewMaterialDomain") },
		{ TEXT("/defaults/library_categories"), TEXT("library_categories"), TEXT("LibraryCategoriesText") }
	};

	const FMaterialFunctionStructureRouteSpec MaterialFunctionStructureRouteSpecs[] = {
		{ TEXT("/graph/comments"), TEXT("graph"), TEXT("comments"), EMaterialFunctionStructureKind::GraphComments }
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

	bool IsExplicitNullJsonValue(const TSharedPtr<FJsonValue>& Value)
	{
		return !Value.IsValid() || Value->Type == EJson::Null || Value->Type == EJson::None;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = MaterialFunctionPatchHint)
	{
		return { Code, Message, AssetPath, PatchPath, Hint };
	}

	const FMaterialFunctionStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FMaterialFunctionStructureRouteSpec& Spec : MaterialFunctionStructureRouteSpecs)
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

	FString GetGuidString(const FGuid& Guid)
	{
		return Guid.IsValid() ? Guid.ToString(EGuidFormats::DigitsWithHyphensLower) : FString();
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

	void CollectMaterialFunctionExpressions(
		UMaterialFunction* MaterialFunction,
		TArray<UMaterialExpression*>& OutExpressions,
		TMap<FString, UMaterialExpression*>& OutExpressionById,
		TArray<UMaterialExpressionFunctionInput*>& OutInputs,
		TArray<UMaterialExpressionFunctionOutput*>& OutOutputs)
	{
		OutExpressions.Reset();
		OutExpressionById.Reset();
		OutInputs.Reset();
		OutOutputs.Reset();

		if (MaterialFunction == nullptr)
		{
			return;
		}

		const TConstArrayView<TObjectPtr<UMaterialExpression>> RawExpressions = MaterialFunction->GetExpressions();
		OutExpressions.Reserve(RawExpressions.Num());
		for (const TObjectPtr<UMaterialExpression>& Expression : RawExpressions)
		{
			if (Expression == nullptr)
			{
				continue;
			}

			UMaterialExpression* MutableExpression = Expression.Get();
			const FString ExpressionId = GetMaterialExpressionId(MutableExpression);
			OutExpressions.Add(MutableExpression);
			OutExpressionById.Add(ExpressionId, MutableExpression);

			if (UMaterialExpressionFunctionInput* Input = Cast<UMaterialExpressionFunctionInput>(MutableExpression))
			{
				OutInputs.Add(Input);
			}
			else if (UMaterialExpressionFunctionOutput* Output = Cast<UMaterialExpressionFunctionOutput>(MutableExpression))
			{
				OutOutputs.Add(Output);
			}
		}

		Algo::Sort(OutExpressions, [](const UMaterialExpression* Left, const UMaterialExpression* Right)
		{
			return GetMaterialExpressionId(Left) < GetMaterialExpressionId(Right);
		});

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

	FString GetMaterialFunctionCommentStableId(const UMaterialExpressionComment* Comment)
	{
		return GetMaterialExpressionId(Comment);
	}

	void CollectMaterialFunctionComments(UMaterialFunction* MaterialFunction, TArray<UMaterialExpressionComment*>& OutComments, TMap<FString, UMaterialExpressionComment*>& OutCommentMap)
	{
		OutComments.Reset();
		OutCommentMap.Reset();

		if (MaterialFunction == nullptr)
		{
			return;
		}

		const TConstArrayView<TObjectPtr<UMaterialExpressionComment>> RawComments = MaterialFunction->GetEditorComments();
		OutComments.Reserve(RawComments.Num());
		for (const TObjectPtr<UMaterialExpressionComment>& Comment : RawComments)
		{
			if (Comment == nullptr)
			{
				continue;
			}

			const FString StableId = GetMaterialFunctionCommentStableId(Comment);
			OutComments.Add(Comment.Get());
			OutCommentMap.Add(StableId, Comment.Get());
		}

		Algo::Sort(OutComments, [](const UMaterialExpressionComment* Left, const UMaterialExpressionComment* Right)
		{
			return GetMaterialFunctionCommentStableId(Left) < GetMaterialFunctionCommentStableId(Right);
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

	bool TryParseMaterialFunctionCommentGuid(const FString& Input, FGuid& OutGuid)
	{
		OutGuid.Invalidate();
		const FString Trimmed = Input.TrimStartAndEnd();
		return !Trimmed.IsEmpty() && FGuid::Parse(Trimmed, OutGuid);
	}

	TSharedPtr<FJsonValue> MakeMaterialFunctionCommentJsonValue(const FUnrealAssistantMaterialFunctionCommentSpec& Comment)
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

	TSharedPtr<FJsonValue> MakeMaterialFunctionCommentsJsonValue(const TArray<FUnrealAssistantMaterialFunctionCommentSpec>& Comments)
	{
		TArray<FUnrealAssistantMaterialFunctionCommentSpec> SortedComments = Comments;
		Algo::Sort(SortedComments, [](const FUnrealAssistantMaterialFunctionCommentSpec& Left, const FUnrealAssistantMaterialFunctionCommentSpec& Right)
		{
			return Left.StableId < Right.StableId;
		});

		TArray<TSharedPtr<FJsonValue>> JsonComments;
		JsonComments.Reserve(SortedComments.Num());
		for (const FUnrealAssistantMaterialFunctionCommentSpec& Comment : SortedComments)
		{
			JsonComments.Add(MakeMaterialFunctionCommentJsonValue(Comment));
		}

		return MakeShared<FJsonValueArray>(JsonComments);
	}

	bool TryBuildMaterialFunctionCommentSpec(
		UMaterialFunction* MaterialFunction,
		const TSharedPtr<FJsonObject>& CommentObject,
		const TMap<FString, UMaterialExpressionComment*>& ExistingCommentsById,
		TSet<FString>& SeenStableIds,
		FUnrealAssistantMaterialFunctionCommentSpec& OutSpec,
		FString& OutReason)
	{
		OutSpec = {};
		OutReason.Reset();

		if (MaterialFunction == nullptr)
		{
			OutReason = TEXT("MaterialFunction is null.");
			return false;
		}

		if (!CommentObject.IsValid())
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments requires each array entry to be an object.");
			return false;
		}

		FString RequestedGuidString;
		FString RequestedIdString;
		const bool bHasGuid = TryGetStringField(CommentObject, TEXT("guid"), RequestedGuidString) && !RequestedGuidString.TrimStartAndEnd().IsEmpty();
		const bool bHasId = TryGetStringField(CommentObject, TEXT("id"), RequestedIdString) && !RequestedIdString.TrimStartAndEnd().IsEmpty();

		FGuid RequestedGuid;
		const bool bGuidParsed = bHasGuid && TryParseMaterialFunctionCommentGuid(RequestedGuidString, RequestedGuid);
		if (bHasGuid && !bGuidParsed)
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments entries must provide a valid GUID string when the optional 'guid' field is present.");
			return false;
		}

		FGuid RequestedIdGuid;
		const bool bIdParsedAsGuid = bHasId && TryParseMaterialFunctionCommentGuid(RequestedIdString, RequestedIdGuid);
		if (bGuidParsed && bIdParsedAsGuid && RequestedGuid != RequestedIdGuid)
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments entry provided conflicting 'id' and 'guid' values.");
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
			OutReason = TEXT("MaterialFunction exact /graph/comments requires each entry to provide a string 'text'.");
			return false;
		}

		if (!TryGetInt32Field(CommentObject, TEXT("editor_x"), OutSpec.EditorX) ||
			!TryGetInt32Field(CommentObject, TEXT("editor_y"), OutSpec.EditorY) ||
			!TryGetInt32Field(CommentObject, TEXT("size_x"), OutSpec.SizeX) ||
			!TryGetInt32Field(CommentObject, TEXT("size_y"), OutSpec.SizeY))
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments requires integer editor_x, editor_y, size_x, and size_y fields.");
			return false;
		}

		const TSharedPtr<FJsonValue>* ColorValue = CommentObject->Values.Find(TEXT("color"));
		if (ColorValue == nullptr || !TryReadLinearColorValue(*ColorValue, OutSpec.Color, OutReason))
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments requires a valid 'color' object with numeric r/g/b/a fields.");
			return false;
		}

		if (!TryGetInt32Field(CommentObject, TEXT("font_size"), OutSpec.FontSize))
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments requires an integer 'font_size' field.");
			return false;
		}

		if (!TryGetBoolField(CommentObject, TEXT("show_bubble_when_zoomed"), OutSpec.bShowBubbleWhenZoomed) ||
			!TryGetBoolField(CommentObject, TEXT("color_bubble"), OutSpec.bColorBubble) ||
			!TryGetBoolField(CommentObject, TEXT("group_mode"), OutSpec.bGroupMode))
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments requires boolean show_bubble_when_zoomed, color_bubble, and group_mode fields.");
			return false;
		}

		if (!ExistingLookupKey.IsEmpty())
		{
			if (UMaterialExpressionComment* const* ExistingComment = ExistingCommentsById.Find(ExistingLookupKey))
			{
				OutSpec.ExistingComment = *ExistingComment;
				OutSpec.Guid = OutSpec.ExistingComment->MaterialExpressionGuid;
				OutSpec.StableId = GetMaterialFunctionCommentStableId(OutSpec.ExistingComment);
				OutSpec.ObjectName = OutSpec.ExistingComment->GetName();
				OutSpec.ObjectPath = OutSpec.ExistingComment->GetPathName();
			}
		}

		if (!OutSpec.ExistingComment)
		{
			OutSpec.Guid = bGuidParsed ? RequestedGuid : (bIdParsedAsGuid ? RequestedIdGuid : FGuid::NewGuid());
			OutSpec.StableId = OutSpec.Guid.ToString(EGuidFormats::DigitsWithHyphensLower);
			const FString BaseName = FString::Printf(TEXT("MaterialExpressionComment_UA_%s"), *OutSpec.Guid.ToString(EGuidFormats::Digits).Left(8));
			const FName UniqueName = MakeUniqueObjectName(MaterialFunction, UMaterialExpressionComment::StaticClass(), FName(*BaseName));
			OutSpec.ObjectName = UniqueName.ToString();
			OutSpec.ObjectPath = FString::Printf(TEXT("%s:%s"), *MaterialFunction->GetPathName(), *OutSpec.ObjectName);
		}

		if (SeenStableIds.Contains(OutSpec.StableId))
		{
			OutReason = FString::Printf(TEXT("MaterialFunction exact /graph/comments cannot contain duplicate comment identities. '%s' appears more than once."), *OutSpec.StableId);
			return false;
		}

		SeenStableIds.Add(OutSpec.StableId);
		return true;
	}

	bool TryParseMaterialFunctionCommentsValue(
		UMaterialFunction* MaterialFunction,
		const TSharedPtr<FJsonValue>& InputValue,
		const TMap<FString, UMaterialExpressionComment*>& ExistingCommentsById,
		TArray<FUnrealAssistantMaterialFunctionCommentSpec>& OutComments,
		FString& OutReason)
	{
		OutComments.Reset();
		OutReason.Reset();

		if (!InputValue.IsValid() || InputValue->Type != EJson::Array)
		{
			OutReason = TEXT("MaterialFunction exact /graph/comments expects an array value.");
			return false;
		}

		TSet<FString> SeenStableIds;
		for (const TSharedPtr<FJsonValue>& EntryValue : InputValue->AsArray())
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				OutReason = TEXT("MaterialFunction exact /graph/comments requires each array entry to be an object.");
				return false;
			}

			FUnrealAssistantMaterialFunctionCommentSpec Spec;
			if (!TryBuildMaterialFunctionCommentSpec(MaterialFunction, EntryValue->AsObject(), ExistingCommentsById, SeenStableIds, Spec, OutReason))
			{
				return false;
			}

			OutComments.Add(MoveTemp(Spec));
		}

		Algo::Sort(OutComments, [](const FUnrealAssistantMaterialFunctionCommentSpec& Left, const FUnrealAssistantMaterialFunctionCommentSpec& Right)
		{
			return Left.StableId < Right.StableId;
		});
		return true;
	}

	bool AreMaterialFunctionCommentValuesEquivalent(const TSharedPtr<FJsonValue>& LeftValue, const TSharedPtr<FJsonValue>& RightValue)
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

	bool TryGetObjectField(const TSharedPtr<FJsonObject>& Parent, const TCHAR* FieldName, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Parent.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* Value = Parent->Values.Find(FieldName);
		if (Value == nullptr || !Value->IsValid() || (*Value)->Type != EJson::Object)
		{
			return false;
		}

		OutObject = (*Value)->AsObject();
		return OutObject.IsValid();
	}

	bool TryGetArrayField(const TSharedPtr<FJsonObject>& Parent, const TCHAR* FieldName, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		if (!Parent.IsValid())
		{
			return false;
		}

		return Parent->TryGetArrayField(FieldName, OutArray) && OutArray != nullptr;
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

	bool TryGetInterfaceArray(const TSharedPtr<FJsonObject>& Snapshot, bool bInputs, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		TSharedPtr<FJsonObject> InterfaceObject;
		if (!TryGetObjectField(Snapshot, TEXT("interface"), InterfaceObject))
		{
			return false;
		}

		return TryGetArrayField(InterfaceObject, bInputs ? TEXT("inputs") : TEXT("outputs"), OutArray);
	}

	bool TryGetExpressionsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		TSharedPtr<FJsonObject> GraphObject;
		if (!TryGetObjectField(Snapshot, TEXT("graph"), GraphObject))
		{
			return false;
		}

		return TryGetArrayField(GraphObject, TEXT("expressions"), OutArray);
	}

	bool TryGetCommentsArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		TSharedPtr<FJsonObject> GraphObject;
		if (!TryGetObjectField(Snapshot, TEXT("graph"), GraphObject))
		{
			return false;
		}

		return TryGetArrayField(GraphObject, TEXT("comments"), OutArray);
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(const TSharedPtr<FJsonObject>& Snapshot, const FMaterialFunctionStructureRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ContainerObject;
		if (!TryGetObjectField(Snapshot, Spec.SnapshotObjectPath, ContainerObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = ContainerObject->Values.Find(Spec.SnapshotFieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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

	FString GetStableEntryIdFromSnapshotObject(const TSharedPtr<FJsonObject>& EntryObject)
	{
		if (!EntryObject.IsValid())
		{
			return FString();
		}

		FString StableId;
		if (EntryObject->TryGetStringField(TEXT("expression_id"), StableId) && !StableId.IsEmpty())
		{
			return StableId;
		}

		if (EntryObject->TryGetStringField(TEXT("id"), StableId) && !StableId.IsEmpty())
		{
			return StableId;
		}

		return FString();
	}

	bool TryResolveSnapshotEntryBySelector(
		const TArray<TSharedPtr<FJsonValue>>* Entries,
		const FString& Selector,
		TSharedPtr<FJsonObject>& OutEntryObject,
		int32& OutIndex,
		FString& OutStableEntryId,
		FString& OutReason)
	{
		OutEntryObject.Reset();
		OutIndex = INDEX_NONE;
		OutStableEntryId.Reset();
		if (Entries == nullptr)
		{
			OutReason = TEXT("Snapshot entry array is missing.");
			return false;
		}

		int32 ParsedIndex = INDEX_NONE;
		if (Selector.IsNumeric() && LexTryParseString(ParsedIndex, *Selector))
		{
			if (!TryGetArrayObjectAt(Entries, ParsedIndex, OutEntryObject))
			{
				OutReason = TEXT("Snapshot entry index is out of range.");
				return false;
			}

			OutIndex = ParsedIndex;
			OutStableEntryId = GetStableEntryIdFromSnapshotObject(OutEntryObject);
			return true;
		}

		for (int32 Index = 0; Index < Entries->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> EntryObject;
			if (!TryGetArrayObjectAt(Entries, Index, EntryObject))
			{
				continue;
			}

			FString Candidate;
			if ((EntryObject->TryGetStringField(TEXT("expression_id"), Candidate) && Candidate.Equals(Selector, ESearchCase::CaseSensitive))
				|| (EntryObject->TryGetStringField(TEXT("id"), Candidate) && Candidate.Equals(Selector, ESearchCase::CaseSensitive))
				|| (EntryObject->TryGetStringField(TEXT("name"), Candidate) && Candidate.Equals(Selector, ESearchCase::CaseSensitive))
				|| (EntryObject->TryGetStringField(TEXT("object_name"), Candidate) && Candidate.Equals(Selector, ESearchCase::CaseSensitive)))
			{
				OutEntryObject = EntryObject;
				OutIndex = Index;
				OutStableEntryId = GetStableEntryIdFromSnapshotObject(EntryObject);
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Snapshot entry '%s' could not be resolved."), *Selector);
		return false;
	}

	bool TryFindSnapshotEntryByStableId(
		const TArray<TSharedPtr<FJsonValue>>* Entries,
		const FString& StableEntryId,
		TSharedPtr<FJsonObject>& OutEntryObject)
	{
		OutEntryObject.Reset();
		if (Entries == nullptr || StableEntryId.IsEmpty())
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& EntryValue : *Entries)
		{
			if (!EntryValue.IsValid() || EntryValue->Type != EJson::Object)
			{
				continue;
			}

			const TSharedPtr<FJsonObject> EntryObject = EntryValue->AsObject();
			if (!EntryObject.IsValid())
			{
				continue;
			}

			if (GetStableEntryIdFromSnapshotObject(EntryObject).Equals(StableEntryId, ESearchCase::CaseSensitive))
			{
				OutEntryObject = EntryObject;
				return true;
			}
		}

		return false;
	}

	TSharedPtr<FJsonValue> GetCurrentRouteValue(const TSharedPtr<FJsonObject>& Snapshot, const FResolvedMaterialFunctionBinding& Binding)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (Binding.TargetKind == EMaterialFunctionTargetKind::FunctionProperty)
		{
			TSharedPtr<FJsonObject> DefaultsObject;
			if (Binding.DefaultRouteSpec == nullptr || !TryGetDefaultsObject(Snapshot, DefaultsObject))
			{
				return MakeShared<FJsonValueNull>();
			}

			const TSharedPtr<FJsonValue>* Value = DefaultsObject->Values.Find(Binding.DefaultRouteSpec->SnapshotFieldName);
			return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
		}

		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (Binding.TargetKind == EMaterialFunctionTargetKind::ExpressionProperty)
		{
			if (!TryGetExpressionsArray(Snapshot, Entries))
			{
				return MakeShared<FJsonValueNull>();
			}
		}
		else
		{
			if (!TryGetInterfaceArray(Snapshot, Binding.TargetKind == EMaterialFunctionTargetKind::InterfaceInputProperty, Entries))
			{
				return MakeShared<FJsonValueNull>();
			}
		}

		TSharedPtr<FJsonObject> EntryObject;
		if (!TryFindSnapshotEntryByStableId(Entries, Binding.StableEntryId, EntryObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> PropertiesObject;
		if (!TryGetObjectField(EntryObject, TEXT("properties"), PropertiesObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		const TSharedPtr<FJsonValue>* Value = PropertiesObject->Values.Find(Binding.PropertyName);
		return Value != nullptr ? UnrealAssistant::Patching::CloneJsonValue(*Value) : MakeShared<FJsonValueNull>();
	}

	const FMaterialFunctionDefaultRouteSpec* FindDefaultRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FMaterialFunctionDefaultRouteSpec& Spec : MaterialFunctionDefaultRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	bool TryResolveDefaultBinding(UMaterialFunction* MaterialFunction, const FString& Path, FResolvedMaterialFunctionBinding& OutBinding, FString& OutReason)
	{
		OutBinding = {};
		const FMaterialFunctionDefaultRouteSpec* Spec = FindDefaultRouteSpec(Path);
		if (Spec == nullptr)
		{
			OutReason = TEXT("MaterialFunction defaults route is not in the active Layer 1 allowlist.");
			return false;
		}

		FProperty* Property = nullptr;
		if (!TryResolveObjectPropertyBinding(MaterialFunction, Spec->PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EMaterialFunctionTargetKind::FunctionProperty;
		OutBinding.RoutePath = Spec->Path;
		OutBinding.DefaultRouteSpec = Spec;
		OutBinding.PropertyName = Spec->PropertyName;
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveInterfaceBinding(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TMap<FString, UMaterialExpression*>& ExpressionById,
		const FString& Path,
		FResolvedMaterialFunctionBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const TArray<FString> Tokens = TokenizePatchPath(Path);
		if (Tokens.Num() != 5 || !Tokens[0].Equals(TEXT("interface"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("MaterialFunction interface routes must use /interface/inputs|outputs/<entry>/properties/<field>.");
			return false;
		}

		const bool bInputs = Tokens[1].Equals(TEXT("inputs"), ESearchCase::CaseSensitive);
		const bool bOutputs = Tokens[1].Equals(TEXT("outputs"), ESearchCase::CaseSensitive);
		if (!bInputs && !bOutputs)
		{
			OutReason = TEXT("MaterialFunction interface routes must target either inputs or outputs.");
			return false;
		}

		if (!Tokens[3].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("MaterialFunction interface routes must end with /properties/<field>.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!TryGetInterfaceArray(BeforeSnapshot, bInputs, Entries))
		{
			OutReason = bInputs ? TEXT("Preview snapshot is missing interface.inputs.") : TEXT("Preview snapshot is missing interface.outputs.");
			return false;
		}

		TSharedPtr<FJsonObject> EntryObject;
		int32 SnapshotArrayIndex = INDEX_NONE;
		FString StableEntryId;
		if (!TryResolveSnapshotEntryBySelector(Entries, Tokens[2], EntryObject, SnapshotArrayIndex, StableEntryId, OutReason))
		{
			return false;
		}

		if (StableEntryId.IsEmpty())
		{
			OutReason = TEXT("MaterialFunction interface entry is missing a stable expression_id/id.");
			return false;
		}

		TSharedPtr<FJsonObject> PropertiesObject;
		if (!TryGetObjectField(EntryObject, TEXT("properties"), PropertiesObject))
		{
			OutReason = TEXT("MaterialFunction interface entry is missing a properties object.");
			return false;
		}

		UMaterialExpression* const* TargetExpression = ExpressionById.Find(StableEntryId);
		if (TargetExpression == nullptr || *TargetExpression == nullptr)
		{
			OutReason = FString::Printf(TEXT("MaterialFunction live interface entry '%s' could not be resolved."), *StableEntryId);
			return false;
		}

		FProperty* Property = nullptr;
		const FString PropertyName = Tokens[4];
		if (!TryResolveObjectPropertyBinding(*TargetExpression, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = bInputs ? EMaterialFunctionTargetKind::InterfaceInputProperty : EMaterialFunctionTargetKind::InterfaceOutputProperty;
		OutBinding.RoutePath = FString::Printf(TEXT("/interface/%s/%s/properties/%s"), bInputs ? TEXT("inputs") : TEXT("outputs"), *StableEntryId, *PropertyName);
		OutBinding.StableEntryId = StableEntryId;
		OutBinding.SnapshotArrayIndex = SnapshotArrayIndex;
		OutBinding.PropertyName = PropertyName;
		OutBinding.TargetObject = *TargetExpression;
		OutBinding.Property = Property;
		return true;
	}

	bool TryResolveExpressionBinding(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TMap<FString, UMaterialExpression*>& ExpressionById,
		const FString& Path,
		FResolvedMaterialFunctionBinding& OutBinding,
		FString& OutReason)
	{
		OutBinding = {};
		const TArray<FString> Tokens = TokenizePatchPath(Path);
		if (Tokens.Num() != 5
			|| !Tokens[0].Equals(TEXT("graph"), ESearchCase::CaseSensitive)
			|| !Tokens[1].Equals(TEXT("expressions"), ESearchCase::CaseSensitive)
			|| !Tokens[3].Equals(TEXT("properties"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("MaterialFunction graph routes must use /graph/expressions/<expression>/properties/<field>.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* Expressions = nullptr;
		if (!TryGetExpressionsArray(BeforeSnapshot, Expressions))
		{
			OutReason = TEXT("Preview snapshot is missing graph.expressions.");
			return false;
		}

		TSharedPtr<FJsonObject> EntryObject;
		int32 SnapshotArrayIndex = INDEX_NONE;
		FString StableEntryId;
		if (!TryResolveSnapshotEntryBySelector(Expressions, Tokens[2], EntryObject, SnapshotArrayIndex, StableEntryId, OutReason))
		{
			return false;
		}

		if (StableEntryId.IsEmpty())
		{
			OutReason = TEXT("MaterialFunction graph expression is missing a stable id.");
			return false;
		}

		TSharedPtr<FJsonObject> PropertiesObject;
		if (!TryGetObjectField(EntryObject, TEXT("properties"), PropertiesObject))
		{
			OutReason = TEXT("MaterialFunction graph expression is missing a properties object.");
			return false;
		}

		UMaterialExpression* const* TargetExpression = ExpressionById.Find(StableEntryId);
		if (TargetExpression == nullptr || *TargetExpression == nullptr)
		{
			OutReason = FString::Printf(TEXT("MaterialFunction live expression '%s' could not be resolved."), *StableEntryId);
			return false;
		}

		FProperty* Property = nullptr;
		const FString PropertyName = Tokens[4];
		if (!TryResolveObjectPropertyBinding(*TargetExpression, PropertyName, Property, OutReason))
		{
			return false;
		}

		OutBinding.TargetKind = EMaterialFunctionTargetKind::ExpressionProperty;
		OutBinding.RoutePath = FString::Printf(TEXT("/graph/expressions/%s/properties/%s"), *StableEntryId, *PropertyName);
		OutBinding.StableEntryId = StableEntryId;
		OutBinding.SnapshotArrayIndex = SnapshotArrayIndex;
		OutBinding.PropertyName = PropertyName;
		OutBinding.TargetObject = *TargetExpression;
		OutBinding.Property = Property;
		return true;
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		UMaterialFunction* MaterialFunction,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TMap<FString, UMaterialExpression*>& ExpressionById,
		const FUnrealAssistantPatchOperation& Operation,
		FMaterialFunctionPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};
		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("MaterialFunction route '%s' only supports replace."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		FString ResolveReason;
		const FString NormalizedPath = NormalizePatchPath(Operation.Path);
		const TArray<FString> PathTokens = TokenizePatchPath(NormalizedPath);
		const FString RootToken = PathTokens.Num() > 0 ? PathTokens[0] : FString();

		bool bResolved = false;
		if (RootToken.Equals(TEXT("defaults"), ESearchCase::CaseSensitive))
		{
			bResolved = TryResolveDefaultBinding(MaterialFunction, NormalizedPath, OutStep.Binding, ResolveReason);
		}
		else if (RootToken.Equals(TEXT("interface"), ESearchCase::CaseSensitive))
		{
			bResolved = TryResolveInterfaceBinding(BeforeSnapshot, ExpressionById, NormalizedPath, OutStep.Binding, ResolveReason);
		}
		else if (RootToken.Equals(TEXT("graph"), ESearchCase::CaseSensitive))
		{
			bResolved = TryResolveExpressionBinding(BeforeSnapshot, ExpressionById, NormalizedPath, OutStep.Binding, ResolveReason);
		}
		else
		{
			ResolveReason = TEXT("MaterialFunction routes must start with /defaults, /interface, or /graph.");
		}

		if (!bResolved)
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_PATH"), ResolveReason, AssetData.PackageName.ToString(), Operation.Path);
			return false;
		}

		FString CanonicalReason;
		if (!TryCanonicalizePropertyValue(OutStep.Binding.Property, Operation.Value, OutStep.NewValue, CanonicalReason))
		{
			OutError = MakePatchError(TEXT("INVALID_PATCH_VALUE"), CanonicalReason, AssetData.PackageName.ToString(), OutStep.Binding.RoutePath);
			return false;
		}

		OutStep.OldValue = GetCurrentRouteValue(BeforeSnapshot, OutStep.Binding);
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FMaterialFunctionPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FMaterialFunctionPatchStep& Step : Steps)
		{
			if (Step.Binding.TargetKind == EMaterialFunctionTargetKind::FunctionProperty)
			{
				TSharedPtr<FJsonObject> DefaultsObject;
				if (Step.Binding.DefaultRouteSpec == nullptr || !TryGetDefaultsObject(OutPreviewSnapshot, DefaultsObject))
				{
					OutReason = TEXT("Preview snapshot is missing defaults.");
					return false;
				}

				DefaultsObject->SetField(Step.Binding.DefaultRouteSpec->SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
				continue;
			}

			const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
			if (Step.Binding.TargetKind == EMaterialFunctionTargetKind::ExpressionProperty)
			{
				if (!TryGetExpressionsArray(OutPreviewSnapshot, Entries))
				{
					OutReason = TEXT("Preview snapshot is missing graph.expressions.");
					return false;
				}
			}
			else
			{
				const bool bInputs = Step.Binding.TargetKind == EMaterialFunctionTargetKind::InterfaceInputProperty;
				if (!TryGetInterfaceArray(OutPreviewSnapshot, bInputs, Entries))
				{
					OutReason = bInputs ? TEXT("Preview snapshot is missing interface.inputs.") : TEXT("Preview snapshot is missing interface.outputs.");
					return false;
				}
			}

			TSharedPtr<FJsonObject> EntryObject;
			if (!TryFindSnapshotEntryByStableId(Entries, Step.Binding.StableEntryId, EntryObject))
			{
				if (!TryGetArrayObjectAt(Entries, Step.Binding.SnapshotArrayIndex, EntryObject))
				{
					OutReason = TEXT("Preview snapshot entry could not be resolved.");
					return false;
				}
			}

			TSharedPtr<FJsonObject> PropertiesObject;
			if (!TryGetObjectField(EntryObject, TEXT("properties"), PropertiesObject))
			{
				PropertiesObject = MakeShared<FJsonObject>();
				EntryObject->SetObjectField(TEXT("properties"), PropertiesObject);
			}

			PropertiesObject->SetField(Step.Binding.PropertyName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}

		return true;
	}

	void AddStepIfChanged(TArray<FUnrealAssistantJsonPatchChange>& OutChanges, const FMaterialFunctionPatchStep& Step)
	{
		if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Step.Binding.RoutePath;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
	}

	bool DoWritableRouteValuesMatch(
		const TArray<FMaterialFunctionPatchStep>& Steps,
		const TSharedPtr<FJsonObject>& LeftSnapshot,
		const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FMaterialFunctionPatchStep& Step : Steps)
		{
			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentRouteValue(LeftSnapshot, Step.Binding),
				GetCurrentRouteValue(RightSnapshot, Step.Binding)))
			{
				return false;
			}
		}

		return true;
	}

	void ApplyStructurePreviewSnapshot(const TSharedPtr<FJsonObject>& PreviewSnapshot, const TArray<FMaterialFunctionStructurePatchStep>& Steps)
	{
		if (!PreviewSnapshot.IsValid())
		{
			return;
		}

		TSharedPtr<FJsonObject> GraphObject;
		if (!TryGetObjectField(PreviewSnapshot, TEXT("graph"), GraphObject))
		{
			GraphObject = MakeShared<FJsonObject>();
			PreviewSnapshot->SetObjectField(TEXT("graph"), GraphObject);
		}

		for (const FMaterialFunctionStructurePatchStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			GraphObject->SetField(Step.RouteSpec->SnapshotFieldName, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}
	}

	void BuildStructureDiffFromPatchSteps(const TArray<FMaterialFunctionStructurePatchStep>& Steps, TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FMaterialFunctionStructurePatchStep& Step : Steps)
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

	bool DoStructureRouteValuesMatch(const TArray<FMaterialFunctionStructurePatchStep>& Steps, const TSharedPtr<FJsonObject>& LeftSnapshot, const TSharedPtr<FJsonObject>& RightSnapshot)
	{
		for (const FMaterialFunctionStructurePatchStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			const TSharedPtr<FJsonValue> LeftValue = GetCurrentStructureValue(LeftSnapshot, *Step.RouteSpec);
			const TSharedPtr<FJsonValue> RightValue = GetCurrentStructureValue(RightSnapshot, *Step.RouteSpec);
			if (Step.RouteSpec->Kind == EMaterialFunctionStructureKind::GraphComments)
			{
				if (!AreMaterialFunctionCommentValuesEquivalent(LeftValue, RightValue))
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
		UMaterialFunction* MaterialFunction,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FMaterialFunctionStructurePatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TArray<UMaterialExpressionComment*> ExistingComments;
		TMap<FString, UMaterialExpressionComment*> ExistingCommentsById;
		CollectMaterialFunctionComments(MaterialFunction, ExistingComments, ExistingCommentsById);

		TSet<FString> SeenPaths;
		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_OPERATION"), FString::Printf(TEXT("MaterialFunction structure route '%s' only supports replace."), *Operation.Path), AssetData.PackageName.ToString(), Operation.Path, MaterialFunctionStructurePatchHint));
				return false;
			}

			const FString NormalizedPath = NormalizePatchPath(Operation.Path);
			if (SeenPaths.Contains(NormalizedPath))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_REQUEST"), FString::Printf(TEXT("MaterialFunction exact route '%s' appears more than once in the same request."), *NormalizedPath), AssetData.PackageName.ToString(), Operation.Path, MaterialFunctionStructurePatchHint));
				return false;
			}
			SeenPaths.Add(NormalizedPath);

			const FMaterialFunctionStructureRouteSpec* RouteSpec = FindStructureRouteSpec(NormalizedPath);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_PATH"), TEXT("MaterialFunction structure routes currently support only exact /graph/comments."), AssetData.PackageName.ToString(), Operation.Path, MaterialFunctionStructurePatchHint));
				return false;
			}

			FMaterialFunctionStructurePatchStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (!TryParseMaterialFunctionCommentsValue(MaterialFunction, Operation.Value, ExistingCommentsById, Step.Comments, ParseReason))
			{
				OutErrors.Add(MakePatchError(TEXT("INVALID_PATCH_VALUE"), ParseReason, AssetData.PackageName.ToString(), Operation.Path, MaterialFunctionStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeMaterialFunctionCommentsJsonValue(Step.Comments);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(TEXT("Patch '/graph/comments' does not change the current MaterialFunction comment block and was skipped."));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyStructureSteps(UMaterialFunction* MaterialFunction, const TArray<FMaterialFunctionStructurePatchStep>& Steps, FString& OutReason)
	{
		if (MaterialFunction == nullptr)
		{
			OutReason = TEXT("MaterialFunction is null.");
			return false;
		}

		UMaterialFunctionEditorOnlyData* EditorOnlyData = MaterialFunction->GetEditorOnlyData();
		if (EditorOnlyData == nullptr)
		{
			OutReason = TEXT("MaterialFunction is missing editor-only data.");
			return false;
		}

		MaterialFunction->Modify();
		EditorOnlyData->Modify();
		MaterialFunction->PreEditChange(nullptr);

		for (const FMaterialFunctionStructurePatchStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind != EMaterialFunctionStructureKind::GraphComments)
			{
				OutReason = TEXT("Unsupported MaterialFunction structure route kind.");
				return false;
			}

			TArray<UMaterialExpressionComment*> LiveComments;
			TMap<FString, UMaterialExpressionComment*> LiveCommentsById;
			CollectMaterialFunctionComments(MaterialFunction, LiveComments, LiveCommentsById);

			TArray<TObjectPtr<UMaterialExpressionComment>> FinalComments;
			FinalComments.Reserve(Step.Comments.Num());
			for (const FUnrealAssistantMaterialFunctionCommentSpec& PlannedComment : Step.Comments)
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
					Comment = NewObject<UMaterialExpressionComment>(MaterialFunction, FName(*PlannedComment.ObjectName), RF_Transactional);
				}

				if (Comment == nullptr)
				{
					OutReason = TEXT("Failed to allocate a MaterialFunction comment expression.");
					return false;
				}

				Comment->Modify();
				Comment->Material = nullptr;
				Comment->Function = MaterialFunction;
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

			EditorOnlyData->ExpressionCollection.EditorComments = MoveTemp(FinalComments);
		}

		MaterialFunction->PostEditChange();
		MaterialFunction->MarkPackageDirty();
		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UMaterialFunction* MaterialFunction,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, MaterialFunction, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FMaterialFunctionStructurePatchStep> PatchSteps;
		if (!BuildStructurePatchPlan(AssetData, MaterialFunction, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.AfterPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
		ApplyStructurePreviewSnapshot(OutResult.AfterPreviewSnapshot, PatchSteps);

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromPatchSteps(PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialFunction assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save MaterialFunction assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective MaterialFunction structure changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(MaterialFunction, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), MaterialFunctionStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(MaterialFunction, TEXT("MaterialFunction"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialFunction auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, MaterialFunction, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live MaterialFunction structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		UMaterialFunction* MaterialFunction,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FMaterialFunctionPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		TArray<UMaterialExpression*> Expressions;
		TMap<FString, UMaterialExpression*> ExpressionById;
		TArray<UMaterialExpressionFunctionInput*> Inputs;
		TArray<UMaterialExpressionFunctionOutput*> Outputs;
		CollectMaterialFunctionExpressions(MaterialFunction, Expressions, ExpressionById, Inputs, Outputs);

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FMaterialFunctionPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, MaterialFunction, BeforeSnapshot, ExpressionById, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current MaterialFunction value and was skipped."), *Step.Binding.RoutePath));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyPatchSteps(UMaterialFunction* MaterialFunction, const TArray<FMaterialFunctionPatchStep>& Steps, FString& OutReason)
	{
		if (MaterialFunction == nullptr)
		{
			OutReason = TEXT("MaterialFunction is null.");
			return false;
		}

		MaterialFunction->Modify();
		if (UMaterialFunctionEditorOnlyData* EditorOnlyData = MaterialFunction->GetEditorOnlyData())
		{
			EditorOnlyData->Modify();
		}
		MaterialFunction->PreEditChange(nullptr);

		for (const FMaterialFunctionPatchStep& Step : Steps)
		{
			UObject* TargetObject = Step.Binding.TargetKind == EMaterialFunctionTargetKind::FunctionProperty
				? static_cast<UObject*>(MaterialFunction)
				: Step.Binding.TargetObject;
			if (TargetObject == nullptr)
			{
				OutReason = TEXT("MaterialFunction patch target object is missing.");
				return false;
			}

			TargetObject->Modify();

			const FString LivePropertyName =
				Step.Binding.TargetKind == EMaterialFunctionTargetKind::FunctionProperty && Step.Binding.DefaultRouteSpec != nullptr
				? Step.Binding.DefaultRouteSpec->PropertyName
				: Step.Binding.PropertyName;

			FProperty* LiveProperty = nullptr;
			if (!TryResolveObjectPropertyBinding(TargetObject, LivePropertyName, LiveProperty, OutReason))
			{
				return false;
			}

			void* ValuePtr = LiveProperty->ContainerPtrToValuePtr<void>(TargetObject);
			if (ValuePtr == nullptr || !TryApplyPropertyValue(LiveProperty, ValuePtr, Step.NewValue, OutReason))
			{
				return false;
			}
		}

		MaterialFunction->PostEditChange();
		MaterialFunction->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UMaterialFunction* MaterialFunction,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, MaterialFunction, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FMaterialFunctionPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, MaterialFunction, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
		for (const FMaterialFunctionPatchStep& Step : PatchSteps)
		{
			AddStepIfChanged(DiffChanges, Step);
		}

		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialFunction assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save MaterialFunction assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective MaterialFunction changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(MaterialFunction, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(MaterialFunction, TEXT("MaterialFunction"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialFunction auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, MaterialFunction, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoWritableRouteValuesMatch(PatchSteps, OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot))
		{
			OutResult.Warnings.Add(TEXT("Live MaterialFunction result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantMaterialFunctionWriter::ExecutePatch(
	const FAssetData& AssetData,
	UMaterialFunction* MaterialFunction,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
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
			TEXT("MaterialFunction Layer 2 exact /graph/comments requests must currently be sent separately from MaterialFunction Layer 1 /defaults, /interface/inputs|outputs/<entry>/properties/<field>, and /graph/expressions/<expression>/properties/<field> routes."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			MaterialFunctionStructurePatchHint
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, MaterialFunction, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, MaterialFunction, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
