#include "Material/UnrealAssistantMaterialParameterCollectionWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Materials/MaterialParameterCollection.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	constexpr const TCHAR* MaterialParameterCollectionPatchHint = TEXT("Use export_asset_json first to inspect writable MaterialParameterCollection parameter default routes.");
	constexpr const TCHAR* MaterialParameterCollectionStructurePatchHint = TEXT("Use export_asset_json first and replace the full exported /parameters block. Do not mix this exact Layer 2 structure route with MaterialParameterCollection Layer 1 default_value routes.");

	enum class EMaterialParameterCollectionParameterKind : uint8
	{
		Scalar,
		Vector
	};

	enum class EMaterialParameterCollectionStructureKind : uint8
	{
		Parameters
	};

	struct FMaterialParameterCollectionStructureRouteSpec
	{
		const TCHAR* Path;
		const TCHAR* RootField;
		EMaterialParameterCollectionStructureKind Kind;
	};

	struct FResolvedMaterialParameterCollectionPath
	{
		EMaterialParameterCollectionParameterKind Kind = EMaterialParameterCollectionParameterKind::Scalar;
		FString Path;
		FString Selector;
		int32 ArrayIndex = INDEX_NONE;
		FString ParameterName;
	};

	struct FUnrealAssistantMaterialParameterCollectionPatchStep
	{
		FResolvedMaterialParameterCollectionPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		float ScalarValue = 0.0f;
		FLinearColor VectorValue = FLinearColor::Black;
	};

	struct FUnrealAssistantMaterialParameterCollectionScalarDefinition
	{
		FString Name;
		FGuid Id;
		float DefaultValue = 0.0f;
	};

	struct FUnrealAssistantMaterialParameterCollectionVectorDefinition
	{
		FString Name;
		FGuid Id;
		FLinearColor DefaultValue = FLinearColor::Black;
	};

	struct FUnrealAssistantMaterialParameterCollectionStructureStep
	{
		const FMaterialParameterCollectionStructureRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<FUnrealAssistantMaterialParameterCollectionScalarDefinition> ScalarParameters;
		TArray<FUnrealAssistantMaterialParameterCollectionVectorDefinition> VectorParameters;
	};

	const FMaterialParameterCollectionStructureRouteSpec MaterialParameterCollectionStructureRouteSpecs[] = {
		{ TEXT("/parameters"), TEXT("parameters"), EMaterialParameterCollectionStructureKind::Parameters }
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

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = MaterialParameterCollectionPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	const FMaterialParameterCollectionStructureRouteSpec* FindStructureRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FMaterialParameterCollectionStructureRouteSpec& Spec : MaterialParameterCollectionStructureRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	bool TryGetParametersObject(const TSharedPtr<FJsonObject>& Snapshot, TSharedPtr<FJsonObject>& OutParameters)
	{
		OutParameters.Reset();
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* ParametersValue = Snapshot->Values.Find(TEXT("parameters"));
		if (ParametersValue == nullptr || !ParametersValue->IsValid() || (*ParametersValue)->Type != EJson::Object)
		{
			return false;
		}

		OutParameters = (*ParametersValue)->AsObject();
		return OutParameters.IsValid();
	}

	bool TryGetParameterArray(
		const TSharedPtr<FJsonObject>& Snapshot,
		const EMaterialParameterCollectionParameterKind Kind,
		const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;

		TSharedPtr<FJsonObject> Parameters;
		if (!TryGetParametersObject(Snapshot, Parameters))
		{
			return false;
		}

		const TCHAR* FieldName = Kind == EMaterialParameterCollectionParameterKind::Scalar ? TEXT("scalar") : TEXT("vector");
		return Parameters->TryGetArrayField(FieldName, OutArray) && OutArray != nullptr;
	}

	bool TryGetParameterObjectAt(
		const TArray<TSharedPtr<FJsonValue>>* Parameters,
		const int32 ArrayIndex,
		TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (Parameters == nullptr || !Parameters->IsValidIndex(ArrayIndex))
		{
			return false;
		}

		const TSharedPtr<FJsonValue>& ParameterValue = (*Parameters)[ArrayIndex];
		if (!ParameterValue.IsValid() || ParameterValue->Type != EJson::Object)
		{
			return false;
		}

		OutObject = ParameterValue->AsObject();
		return OutObject.IsValid();
	}

	bool TryGetParameterName(const TSharedPtr<FJsonObject>& ParameterObject, FString& OutName)
	{
		OutName.Reset();
		return ParameterObject.IsValid() && ParameterObject->TryGetStringField(TEXT("name"), OutName) && !OutName.IsEmpty();
	}

	bool TryResolveTargetFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FString& Path,
		FResolvedMaterialParameterCollectionPath& OutTarget,
		FString& OutReason)
	{
		OutTarget = {};

		TArray<FString> Tokens;
		NormalizePatchPath(Path).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 4 || !Tokens[0].Equals(TEXT("parameters"), ESearchCase::CaseSensitive) || !Tokens[3].Equals(TEXT("default_value"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("MaterialParameterCollection routes must use /parameters/scalar|vector/<parameter>/default_value.");
			return false;
		}

		if (Tokens[1].Equals(TEXT("scalar"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EMaterialParameterCollectionParameterKind::Scalar;
		}
		else if (Tokens[1].Equals(TEXT("vector"), ESearchCase::CaseSensitive))
		{
			OutTarget.Kind = EMaterialParameterCollectionParameterKind::Vector;
		}
		else
		{
			OutReason = TEXT("Only /parameters/scalar and /parameters/vector routes are writable.");
			return false;
		}

		OutTarget.Path = NormalizePatchPath(Path);
		OutTarget.Selector = Tokens[2];

		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetParameterArray(Snapshot, OutTarget.Kind, Parameters))
		{
			OutReason = TEXT("Preview snapshot is missing the expected parameter array.");
			return false;
		}

		int32 ResolvedIndex = INDEX_NONE;
		if (LexTryParseString(ResolvedIndex, *OutTarget.Selector))
		{
			TSharedPtr<FJsonObject> ParameterObject;
			if (!TryGetParameterObjectAt(Parameters, ResolvedIndex, ParameterObject))
			{
				OutReason = FString::Printf(TEXT("Parameter index '%s' is out of range."), *OutTarget.Selector);
				return false;
			}

			FString ParameterName;
			if (!TryGetParameterName(ParameterObject, ParameterName))
			{
				OutReason = TEXT("Resolved parameter entry is missing a stable name.");
				return false;
			}

			OutTarget.ArrayIndex = ResolvedIndex;
			OutTarget.ParameterName = ParameterName;
			return true;
		}

		int32 MatchIndex = INDEX_NONE;
		FString MatchName;
		for (int32 Index = 0; Index < Parameters->Num(); ++Index)
		{
			TSharedPtr<FJsonObject> ParameterObject;
			if (!TryGetParameterObjectAt(Parameters, Index, ParameterObject))
			{
				continue;
			}

			FString ParameterName;
			if (!TryGetParameterName(ParameterObject, ParameterName))
			{
				continue;
			}

			if (!ParameterName.Equals(OutTarget.Selector, ESearchCase::IgnoreCase))
			{
				continue;
			}

			if (MatchIndex != INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Parameter selector '%s' is ambiguous. Use an array index instead."), *OutTarget.Selector);
				return false;
			}

			MatchIndex = Index;
			MatchName = ParameterName;
		}

		if (MatchIndex == INDEX_NONE)
		{
			OutReason = FString::Printf(TEXT("Parameter '%s' was not found in the current parameter array."), *OutTarget.Selector);
			return false;
		}

		OutTarget.ArrayIndex = MatchIndex;
		OutTarget.ParameterName = MatchName;
		return true;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedMaterialParameterCollectionPath& Target)
	{
		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetParameterArray(Snapshot, Target.Kind, Parameters))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ParameterObject;
		if (!TryGetParameterObjectAt(Parameters, Target.ArrayIndex, ParameterObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = ParameterObject->Values.Find(TEXT("default_value")))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	TSharedPtr<FJsonValue> GetCurrentStructureValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FMaterialParameterCollectionStructureRouteSpec& Spec)
	{
		if (!Snapshot.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Snapshot->Values.Find(Spec.RootField))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	FString ToGuidString(const FGuid& Guid)
	{
		return Guid.IsValid() ? Guid.ToString(EGuidFormats::DigitsWithHyphensLower) : FString();
	}

	bool TryReadFiniteNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			return false;
		}

		OutNumber = Value->AsNumber();
		return FMath::IsFinite(OutNumber);
	}

	bool TryReadLinearColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutColor, FString& OutReason)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("Expected a linear color object with r/g/b/a fields.");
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
			OutReason = TEXT("Linear color values must provide finite r/g/b/a numbers.");
			return false;
		}

		OutColor = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
		return true;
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

	void BuildExistingParameterIdMaps(
		UMaterialParameterCollection* Collection,
		TMap<FString, FGuid>& OutScalarIdsByName,
		TMap<FString, FGuid>& OutVectorIdsByName)
	{
		OutScalarIdsByName.Reset();
		OutVectorIdsByName.Reset();

		if (Collection == nullptr)
		{
			return;
		}

		for (const FCollectionScalarParameter& Parameter : Collection->ScalarParameters)
		{
			const FString Name = Parameter.ParameterName.ToString();
			if (Name.IsEmpty() || !Parameter.Id.IsValid())
			{
				continue;
			}

			OutScalarIdsByName.FindOrAdd(Name.ToLower()) = Parameter.Id;
		}

		for (const FCollectionVectorParameter& Parameter : Collection->VectorParameters)
		{
			const FString Name = Parameter.ParameterName.ToString();
			if (Name.IsEmpty() || !Parameter.Id.IsValid())
			{
				continue;
			}

			OutVectorIdsByName.FindOrAdd(Name.ToLower()) = Parameter.Id;
		}
	}

	bool TryResolveParameterGuid(
		const TSharedPtr<FJsonObject>& ParameterObject,
		const FString& ParameterName,
		const TMap<FString, FGuid>& ExistingIdsByName,
		FGuid& OutGuid,
		FString& OutReason)
	{
		OutGuid.Invalidate();

		FString IdString;
		if (ParameterObject.IsValid() && ParameterObject->TryGetStringField(TEXT("id"), IdString) && !IdString.IsEmpty())
		{
			if (!FGuid::Parse(IdString, OutGuid) || !OutGuid.IsValid())
			{
				OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters entry '%s' provided invalid id '%s'."), *ParameterName, *IdString);
				return false;
			}

			return true;
		}

		if (const FGuid* ExistingId = ExistingIdsByName.Find(ParameterName.ToLower()))
		{
			OutGuid = *ExistingId;
			return true;
		}

		OutGuid = FGuid::NewGuid();
		return true;
	}

	bool TryParseScalarParameterDefinition(
		const TSharedPtr<FJsonValue>& ParameterValue,
		const int32 EntryIndex,
		const TMap<FString, FGuid>& ExistingIdsByName,
		TSet<FString>& InOutSeenNames,
		TSet<FGuid>& InOutSeenIds,
		FUnrealAssistantMaterialParameterCollectionScalarDefinition& OutDefinition,
		FString& OutReason)
	{
		OutDefinition = {};
		if (!ParameterValue.IsValid() || ParameterValue->Type != EJson::Object)
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters.scalar requires each array entry to be an object.");
			return false;
		}

		const TSharedPtr<FJsonObject> ParameterObject = ParameterValue->AsObject();
		if (!ParameterObject.IsValid())
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters.scalar requires each array entry to be an object.");
			return false;
		}

		if (!ParameterObject->TryGetStringField(TEXT("name"), OutDefinition.Name) || OutDefinition.Name.TrimStartAndEnd().IsEmpty())
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters.scalar entry at index %d must provide a non-empty string 'name'."), EntryIndex);
			return false;
		}
		OutDefinition.Name.TrimStartAndEndInline();

		const FString NameKey = OutDefinition.Name.ToLower();
		if (InOutSeenNames.Contains(NameKey))
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters cannot contain duplicate parameter names. '%s' appears more than once."), *OutDefinition.Name);
			return false;
		}

		const TSharedPtr<FJsonValue>* DefaultValue = ParameterObject->Values.Find(TEXT("default_value"));
		double NumericValue = 0.0;
		if (DefaultValue == nullptr || !TryReadFiniteNumber(*DefaultValue, NumericValue))
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters.scalar entry '%s' must provide a finite numeric 'default_value'."), *OutDefinition.Name);
			return false;
		}
		OutDefinition.DefaultValue = static_cast<float>(NumericValue);

		if (!TryResolveParameterGuid(ParameterObject, OutDefinition.Name, ExistingIdsByName, OutDefinition.Id, OutReason))
		{
			return false;
		}

		if (InOutSeenIds.Contains(OutDefinition.Id))
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters cannot contain duplicate parameter ids. '%s' appears more than once."), *ToGuidString(OutDefinition.Id));
			return false;
		}

		InOutSeenNames.Add(NameKey);
		InOutSeenIds.Add(OutDefinition.Id);
		return true;
	}

	bool TryParseVectorParameterDefinition(
		const TSharedPtr<FJsonValue>& ParameterValue,
		const int32 EntryIndex,
		const TMap<FString, FGuid>& ExistingIdsByName,
		TSet<FString>& InOutSeenNames,
		TSet<FGuid>& InOutSeenIds,
		FUnrealAssistantMaterialParameterCollectionVectorDefinition& OutDefinition,
		FString& OutReason)
	{
		OutDefinition = {};
		if (!ParameterValue.IsValid() || ParameterValue->Type != EJson::Object)
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters.vector requires each array entry to be an object.");
			return false;
		}

		const TSharedPtr<FJsonObject> ParameterObject = ParameterValue->AsObject();
		if (!ParameterObject.IsValid())
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters.vector requires each array entry to be an object.");
			return false;
		}

		if (!ParameterObject->TryGetStringField(TEXT("name"), OutDefinition.Name) || OutDefinition.Name.TrimStartAndEnd().IsEmpty())
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters.vector entry at index %d must provide a non-empty string 'name'."), EntryIndex);
			return false;
		}
		OutDefinition.Name.TrimStartAndEndInline();

		const FString NameKey = OutDefinition.Name.ToLower();
		if (InOutSeenNames.Contains(NameKey))
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters cannot contain duplicate parameter names. '%s' appears more than once."), *OutDefinition.Name);
			return false;
		}

		const TSharedPtr<FJsonValue>* DefaultValue = ParameterObject->Values.Find(TEXT("default_value"));
		if (DefaultValue == nullptr)
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters.vector entry '%s' must provide 'default_value'."), *OutDefinition.Name);
			return false;
		}

		FString ColorReason;
		if (!TryReadLinearColorValue(*DefaultValue, OutDefinition.DefaultValue, ColorReason))
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters.vector entry '%s' has invalid default_value. %s"), *OutDefinition.Name, *ColorReason);
			return false;
		}

		if (!TryResolveParameterGuid(ParameterObject, OutDefinition.Name, ExistingIdsByName, OutDefinition.Id, OutReason))
		{
			return false;
		}

		if (InOutSeenIds.Contains(OutDefinition.Id))
		{
			OutReason = FString::Printf(TEXT("MaterialParameterCollection exact /parameters cannot contain duplicate parameter ids. '%s' appears more than once."), *ToGuidString(OutDefinition.Id));
			return false;
		}

		InOutSeenNames.Add(NameKey);
		InOutSeenIds.Add(OutDefinition.Id);
		return true;
	}

	bool TryParseStructureParametersValue(
		UMaterialParameterCollection* Collection,
		const TSharedPtr<FJsonValue>& Value,
		TArray<FUnrealAssistantMaterialParameterCollectionScalarDefinition>& OutScalars,
		TArray<FUnrealAssistantMaterialParameterCollectionVectorDefinition>& OutVectors,
		FString& OutReason)
	{
		OutScalars.Reset();
		OutVectors.Reset();

		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters expects an object containing scalar and vector arrays.");
			return false;
		}

		const TSharedPtr<FJsonObject> ParametersObject = Value->AsObject();
		if (!ParametersObject.IsValid())
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters expects an object containing scalar and vector arrays.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* ScalarArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* VectorArray = nullptr;
		if (!ParametersObject->TryGetArrayField(TEXT("scalar"), ScalarArray) || ScalarArray == nullptr)
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters expects 'scalar' to be an array.");
			return false;
		}

		if (!ParametersObject->TryGetArrayField(TEXT("vector"), VectorArray) || VectorArray == nullptr)
		{
			OutReason = TEXT("MaterialParameterCollection exact /parameters expects 'vector' to be an array.");
			return false;
		}

		TMap<FString, FGuid> ExistingScalarIdsByName;
		TMap<FString, FGuid> ExistingVectorIdsByName;
		BuildExistingParameterIdMaps(Collection, ExistingScalarIdsByName, ExistingVectorIdsByName);

		TSet<FString> SeenNames;
		TSet<FGuid> SeenIds;

		OutScalars.Reserve(ScalarArray->Num());
		for (int32 Index = 0; Index < ScalarArray->Num(); ++Index)
		{
			FUnrealAssistantMaterialParameterCollectionScalarDefinition Definition;
			if (!TryParseScalarParameterDefinition((*ScalarArray)[Index], Index, ExistingScalarIdsByName, SeenNames, SeenIds, Definition, OutReason))
			{
				return false;
			}

			OutScalars.Add(MoveTemp(Definition));
		}

		OutVectors.Reserve(VectorArray->Num());
		for (int32 Index = 0; Index < VectorArray->Num(); ++Index)
		{
			FUnrealAssistantMaterialParameterCollectionVectorDefinition Definition;
			if (!TryParseVectorParameterDefinition((*VectorArray)[Index], Index, ExistingVectorIdsByName, SeenNames, SeenIds, Definition, OutReason))
			{
				return false;
			}

			OutVectors.Add(MoveTemp(Definition));
		}

		return true;
	}

	TSharedPtr<FJsonValue> MakeParametersJsonValue(
		const TArray<FUnrealAssistantMaterialParameterCollectionScalarDefinition>& Scalars,
		const TArray<FUnrealAssistantMaterialParameterCollectionVectorDefinition>& Vectors)
	{
		UMaterialParameterCollection* PreviewCollection = NewObject<UMaterialParameterCollection>(GetTransientPackage(), NAME_None, RF_Transient);
		if (PreviewCollection != nullptr)
		{
			PreviewCollection->ScalarParameters.Reserve(Scalars.Num());
			for (const FUnrealAssistantMaterialParameterCollectionScalarDefinition& Scalar : Scalars)
			{
				FCollectionScalarParameter PreviewParameter;
				PreviewParameter.ParameterName = FName(*Scalar.Name);
				PreviewParameter.Id = Scalar.Id;
				PreviewParameter.DefaultValue = Scalar.DefaultValue;
				PreviewCollection->ScalarParameters.Add(MoveTemp(PreviewParameter));
			}

			PreviewCollection->VectorParameters.Reserve(Vectors.Num());
			for (const FUnrealAssistantMaterialParameterCollectionVectorDefinition& Vector : Vectors)
			{
				FCollectionVectorParameter PreviewParameter;
				PreviewParameter.ParameterName = FName(*Vector.Name);
				PreviewParameter.Id = Vector.Id;
				PreviewParameter.DefaultValue = Vector.DefaultValue;
				PreviewCollection->VectorParameters.Add(MoveTemp(PreviewParameter));
			}
		}

		TArray<TSharedPtr<FJsonValue>> ScalarValues;
		ScalarValues.Reserve(Scalars.Num());
		for (int32 Index = 0; Index < Scalars.Num(); ++Index)
		{
			const FUnrealAssistantMaterialParameterCollectionScalarDefinition& Scalar = Scalars[Index];

			int32 VectorIndex = INDEX_NONE;
			int32 ComponentIndex = INDEX_NONE;
			if (PreviewCollection != nullptr)
			{
				PreviewCollection->GetParameterIndex(Scalar.Id, VectorIndex, ComponentIndex);
			}

			TSharedPtr<FJsonObject> ParameterObject = MakeShared<FJsonObject>();
			ParameterObject->SetNumberField(TEXT("array_index"), Index);
			ParameterObject->SetNumberField(TEXT("vector_index"), VectorIndex);
			ParameterObject->SetNumberField(TEXT("component_index"), ComponentIndex);
			ParameterObject->SetStringField(TEXT("name"), Scalar.Name);
			ParameterObject->SetStringField(TEXT("id"), ToGuidString(Scalar.Id));
			ParameterObject->SetNumberField(TEXT("default_value"), Scalar.DefaultValue);
			ScalarValues.Add(MakeShared<FJsonValueObject>(ParameterObject));
		}

		TArray<TSharedPtr<FJsonValue>> VectorValues;
		VectorValues.Reserve(Vectors.Num());
		for (int32 Index = 0; Index < Vectors.Num(); ++Index)
		{
			const FUnrealAssistantMaterialParameterCollectionVectorDefinition& Vector = Vectors[Index];

			int32 VectorIndex = INDEX_NONE;
			int32 ComponentIndex = INDEX_NONE;
			if (PreviewCollection != nullptr)
			{
				PreviewCollection->GetParameterIndex(Vector.Id, VectorIndex, ComponentIndex);
			}

			TSharedPtr<FJsonObject> ParameterObject = MakeShared<FJsonObject>();
			ParameterObject->SetNumberField(TEXT("array_index"), Index);
			ParameterObject->SetNumberField(TEXT("vector_index"), VectorIndex);
			ParameterObject->SetNumberField(TEXT("component_index"), ComponentIndex);
			ParameterObject->SetStringField(TEXT("name"), Vector.Name);
			ParameterObject->SetStringField(TEXT("id"), ToGuidString(Vector.Id));
			ParameterObject->SetField(TEXT("default_value"), MakeLinearColorJsonValue(Vector.DefaultValue));
			VectorValues.Add(MakeShared<FJsonValueObject>(ParameterObject));
		}

		TSharedPtr<FJsonObject> ParametersObject = MakeShared<FJsonObject>();
		ParametersObject->SetArrayField(TEXT("scalar"), ScalarValues);
		ParametersObject->SetArrayField(TEXT("vector"), VectorValues);
		return MakeShared<FJsonValueObject>(ParametersObject);
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantMaterialParameterCollectionPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("MaterialParameterCollection route '%s' only supports replace."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		FString ResolveReason;
		if (!TryResolveTargetFromSnapshot(BeforeSnapshot, Operation.Path, OutStep.Target, ResolveReason))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_PATH"),
				ResolveReason,
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		OutStep.OldValue = GetCurrentValue(BeforeSnapshot, OutStep.Target);
		if (OutStep.Target.Kind == EMaterialParameterCollectionParameterKind::Scalar)
		{
			double NumericValue = 0.0;
			if (!TryReadFiniteNumber(Operation.Value, NumericValue))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					TEXT("Scalar parameter default_value expects a finite number."),
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.ScalarValue = static_cast<float>(NumericValue);
			OutStep.NewValue = MakeShared<FJsonValueNumber>(NumericValue);
		}
		else
		{
			FString ColorReason;
			if (!TryReadLinearColorValue(Operation.Value, OutStep.VectorValue, ColorReason))
			{
				OutError = MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ColorReason,
					AssetData.PackageName.ToString(),
					Operation.Path);
				return false;
			}

			OutStep.NewValue = MakeLinearColorJsonValue(OutStep.VectorValue);
		}

		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantMaterialParameterCollectionPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetParameterArray(Snapshot, Step.Target.Kind, Parameters))
		{
			OutReason = TEXT("Preview snapshot is missing the expected parameter array.");
			return false;
		}

		TSharedPtr<FJsonObject> ParameterObject;
		if (!TryGetParameterObjectAt(Parameters, Step.Target.ArrayIndex, ParameterObject))
		{
			OutReason = TEXT("Preview snapshot parameter entry could not be resolved.");
			return false;
		}

		ParameterObject->SetField(TEXT("default_value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantMaterialParameterCollectionPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromPatchSteps(
		const TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantMaterialParameterCollectionPatchStep& Step : Steps)
		{
			FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
			Change.Op = TEXT("replace");
			Change.Path = Step.Target.Path;
			Change.Before = UnrealAssistant::Patching::CloneJsonValue(Step.OldValue);
			Change.After = UnrealAssistant::Patching::CloneJsonValue(Step.NewValue);
		}
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantMaterialParameterCollectionPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current MaterialParameterCollection value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	void ApplyStructurePreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const TArray<FUnrealAssistantMaterialParameterCollectionStructureStep>& Steps)
	{
		if (!Snapshot.IsValid())
		{
			return;
		}

		for (const FUnrealAssistantMaterialParameterCollectionStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			Snapshot->SetField(Step.RouteSpec->RootField, UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		}
	}

	void AddStructureDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FMaterialParameterCollectionStructureRouteSpec& Spec,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		const TSharedPtr<FJsonValue> BeforeValue = GetCurrentStructureValue(BeforeSnapshot, Spec);
		const TSharedPtr<FJsonValue> AfterValue = GetCurrentStructureValue(AfterSnapshot, Spec);
		if (UnrealAssistant::Patching::AreJsonValuesEqual(BeforeValue, AfterValue))
		{
			return;
		}

		FUnrealAssistantJsonPatchChange& Change = OutChanges.AddDefaulted_GetRef();
		Change.Op = TEXT("replace");
		Change.Path = Spec.Path;
		Change.Before = UnrealAssistant::Patching::CloneJsonValue(BeforeValue);
		Change.After = UnrealAssistant::Patching::CloneJsonValue(AfterValue);
	}

	void BuildStructureDiffFromSnapshots(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const TArray<FUnrealAssistantMaterialParameterCollectionStructureStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantMaterialParameterCollectionStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			AddStructureDiffIfRouteChanged(BeforeSnapshot, AfterSnapshot, *Step.RouteSpec, OutChanges);
		}
	}

	bool AreScalarDefinitionsEquivalent(
		const TArray<FUnrealAssistantMaterialParameterCollectionScalarDefinition>& Left,
		const TArray<FUnrealAssistantMaterialParameterCollectionScalarDefinition>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			const FUnrealAssistantMaterialParameterCollectionScalarDefinition& LeftDefinition = Left[Index];
			const FUnrealAssistantMaterialParameterCollectionScalarDefinition& RightDefinition = Right[Index];
			if (!LeftDefinition.Name.Equals(RightDefinition.Name, ESearchCase::IgnoreCase) ||
				LeftDefinition.Id != RightDefinition.Id ||
				!FMath::IsNearlyEqual(LeftDefinition.DefaultValue, RightDefinition.DefaultValue, KINDA_SMALL_NUMBER))
			{
				return false;
			}
		}

		return true;
	}

	bool AreVectorDefinitionsEquivalent(
		const TArray<FUnrealAssistantMaterialParameterCollectionVectorDefinition>& Left,
		const TArray<FUnrealAssistantMaterialParameterCollectionVectorDefinition>& Right)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}

		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			const FUnrealAssistantMaterialParameterCollectionVectorDefinition& LeftDefinition = Left[Index];
			const FUnrealAssistantMaterialParameterCollectionVectorDefinition& RightDefinition = Right[Index];
			if (!LeftDefinition.Name.Equals(RightDefinition.Name, ESearchCase::IgnoreCase) ||
				LeftDefinition.Id != RightDefinition.Id ||
				!FMath::IsNearlyEqual(LeftDefinition.DefaultValue.R, RightDefinition.DefaultValue.R, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(LeftDefinition.DefaultValue.G, RightDefinition.DefaultValue.G, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(LeftDefinition.DefaultValue.B, RightDefinition.DefaultValue.B, KINDA_SMALL_NUMBER) ||
				!FMath::IsNearlyEqual(LeftDefinition.DefaultValue.A, RightDefinition.DefaultValue.A, KINDA_SMALL_NUMBER))
			{
				return false;
			}
		}

		return true;
	}

	bool TryReadStructureDefinitionsFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FMaterialParameterCollectionStructureRouteSpec& RouteSpec,
		TArray<FUnrealAssistantMaterialParameterCollectionScalarDefinition>& OutScalars,
		TArray<FUnrealAssistantMaterialParameterCollectionVectorDefinition>& OutVectors)
	{
		FString ParseReason;
		return TryParseStructureParametersValue(
			nullptr,
			GetCurrentStructureValue(Snapshot, RouteSpec),
			OutScalars,
			OutVectors,
			ParseReason);
	}

	bool DoStructureRouteValuesMatch(
		const TSharedPtr<FJsonObject>& ExpectedSnapshot,
		const TSharedPtr<FJsonObject>& ActualSnapshot,
		const TArray<FUnrealAssistantMaterialParameterCollectionStructureStep>& Steps)
	{
		for (const FUnrealAssistantMaterialParameterCollectionStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind == EMaterialParameterCollectionStructureKind::Parameters)
			{
				TArray<FUnrealAssistantMaterialParameterCollectionScalarDefinition> LiveScalars;
				TArray<FUnrealAssistantMaterialParameterCollectionVectorDefinition> LiveVectors;
				if (!TryReadStructureDefinitionsFromSnapshot(ActualSnapshot, *Step.RouteSpec, LiveScalars, LiveVectors) ||
					!AreScalarDefinitionsEquivalent(Step.ScalarParameters, LiveScalars) ||
					!AreVectorDefinitionsEquivalent(Step.VectorParameters, LiveVectors))
				{
					return false;
				}

				continue;
			}

			if (!UnrealAssistant::Patching::AreJsonValuesEqual(
				GetCurrentStructureValue(ExpectedSnapshot, *Step.RouteSpec),
				GetCurrentStructureValue(ActualSnapshot, *Step.RouteSpec)))
			{
				return false;
			}
		}

		return true;
	}

	bool BuildStructurePatchPlan(
		const FAssetData& AssetData,
		UMaterialParameterCollection* Collection,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantMaterialParameterCollectionStructureStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_OPERATION"),
					FString::Printf(TEXT("MaterialParameterCollection route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					MaterialParameterCollectionStructurePatchHint));
				return false;
			}

			const FMaterialParameterCollectionStructureRouteSpec* RouteSpec = FindStructureRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("MaterialParameterCollection route '%s' is not currently writable as an exact structure block."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					MaterialParameterCollectionStructurePatchHint));
				return false;
			}

			FUnrealAssistantMaterialParameterCollectionStructureStep Step;
			Step.RouteSpec = RouteSpec;
			Step.OldValue = GetCurrentStructureValue(BeforeSnapshot, *RouteSpec);

			FString ParseReason;
			if (Step.RouteSpec->Kind == EMaterialParameterCollectionStructureKind::Parameters
				&& !TryParseStructureParametersValue(Collection, Operation.Value, Step.ScalarParameters, Step.VectorParameters, ParseReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					ParseReason,
					AssetData.PackageName.ToString(),
					Operation.Path,
					MaterialParameterCollectionStructurePatchHint));
				return false;
			}

			Step.NewValue = MakeParametersJsonValue(Step.ScalarParameters, Step.VectorParameters);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(TEXT("Patch '/parameters' does not change the current MaterialParameterCollection parameter definition block and was skipped."));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyPatchSteps(
		UMaterialParameterCollection* Collection,
		const TArray<FUnrealAssistantMaterialParameterCollectionPatchStep>& Steps,
		FString& OutReason)
	{
		if (Collection == nullptr)
		{
			OutReason = TEXT("MaterialParameterCollection is null.");
			return false;
		}

		Collection->Modify();
		Collection->PreEditChange(nullptr);

		for (const FUnrealAssistantMaterialParameterCollectionPatchStep& Step : Steps)
		{
			if (Step.Target.Kind == EMaterialParameterCollectionParameterKind::Scalar)
			{
				if (!Collection->ScalarParameters.IsValidIndex(Step.Target.ArrayIndex))
				{
					OutReason = FString::Printf(TEXT("Scalar parameter '%s' no longer exists at index %d."), *Step.Target.ParameterName, Step.Target.ArrayIndex);
					return false;
				}

				Collection->ScalarParameters[Step.Target.ArrayIndex].DefaultValue = Step.ScalarValue;
			}
			else
			{
				if (!Collection->VectorParameters.IsValidIndex(Step.Target.ArrayIndex))
				{
					OutReason = FString::Printf(TEXT("Vector parameter '%s' no longer exists at index %d."), *Step.Target.ParameterName, Step.Target.ArrayIndex);
					return false;
				}

				Collection->VectorParameters[Step.Target.ArrayIndex].DefaultValue = Step.VectorValue;
			}
		}

		Collection->PostEditChange();
		Collection->MarkPackageDirty();
		return true;
	}

	bool TryApplyStructureSteps(
		UMaterialParameterCollection* Collection,
		const TArray<FUnrealAssistantMaterialParameterCollectionStructureStep>& Steps,
		FString& OutReason)
	{
		if (Collection == nullptr)
		{
			OutReason = TEXT("MaterialParameterCollection is null.");
			return false;
		}

		Collection->Modify();
		Collection->PreEditChange(nullptr);

		for (const FUnrealAssistantMaterialParameterCollectionStructureStep& Step : Steps)
		{
			if (Step.RouteSpec == nullptr)
			{
				continue;
			}

			if (Step.RouteSpec->Kind != EMaterialParameterCollectionStructureKind::Parameters)
			{
				OutReason = FString::Printf(TEXT("Unsupported MaterialParameterCollection structure kind for route '%s'."), Step.RouteSpec->Path);
				return false;
			}

			Collection->ScalarParameters.Reset(Step.ScalarParameters.Num());
			for (const FUnrealAssistantMaterialParameterCollectionScalarDefinition& Scalar : Step.ScalarParameters)
			{
				FCollectionScalarParameter Parameter;
				Parameter.ParameterName = FName(*Scalar.Name);
				Parameter.Id = Scalar.Id;
				Parameter.DefaultValue = Scalar.DefaultValue;
				Collection->ScalarParameters.Add(MoveTemp(Parameter));
			}

			Collection->VectorParameters.Reset(Step.VectorParameters.Num());
			for (const FUnrealAssistantMaterialParameterCollectionVectorDefinition& Vector : Step.VectorParameters)
			{
				FCollectionVectorParameter Parameter;
				Parameter.ParameterName = FName(*Vector.Name);
				Parameter.Id = Vector.Id;
				Parameter.DefaultValue = Vector.DefaultValue;
				Collection->VectorParameters.Add(MoveTemp(Parameter));
			}

			Collection->StateId = FGuid::NewGuid();
		}

		Collection->PostEditChange();
		Collection->MarkPackageDirty();
		return true;
	}

	bool ExecuteStructurePatchInternal(
		const FAssetData& AssetData,
		UMaterialParameterCollection* Collection,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Collection, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantMaterialParameterCollectionStructureStep> PatchSteps;
		if (!BuildStructurePatchPlan(AssetData, Collection, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		OutResult.AfterPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
		ApplyStructurePreviewSnapshot(OutResult.AfterPreviewSnapshot, PatchSteps);

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildStructureDiffFromSnapshots(OutResult.BeforeSnapshot, OutResult.AfterPreviewSnapshot, PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialParameterCollection assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save MaterialParameterCollection assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective MaterialParameterCollection changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyStructureSteps(Collection, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply"), MaterialParameterCollectionStructurePatchHint));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(Collection, TEXT("MaterialParameterCollection"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialParameterCollection auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Collection, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!DoStructureRouteValuesMatch(OutResult.AfterPreviewSnapshot, OutResult.AfterSnapshot, PatchSteps))
		{
			OutResult.Warnings.Add(TEXT("Live MaterialParameterCollection structure result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UMaterialParameterCollection* Collection,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Collection, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantMaterialParameterCollectionPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialParameterCollection assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save MaterialParameterCollection assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective MaterialParameterCollection changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(Collection, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(Collection, TEXT("MaterialParameterCollection"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("MaterialParameterCollection auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, Collection, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live MaterialParameterCollection result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantMaterialParameterCollectionWriter::ExecutePatch(
	const FAssetData& AssetData,
	UMaterialParameterCollection* Collection,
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
			TEXT("MaterialParameterCollection Layer 2 exact /parameters requests must currently be sent separately from MaterialParameterCollection Layer 1 default_value routes under /parameters/scalar|vector/<parameter>/default_value."),
			AssetData.PackageName.ToString(),
			TEXT("patch"),
			MaterialParameterCollectionStructurePatchHint
		});
		return false;
	}

	if (bHasStructureOperations)
	{
		return ExecuteStructurePatchInternal(AssetData, Collection, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
	}

	return ExecutePatchInternal(AssetData, Collection, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
