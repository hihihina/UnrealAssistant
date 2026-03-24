#include "Niagara/UnrealAssistantNiagaraParameterCollectionWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Materials/MaterialParameterCollection.h"
#include "NiagaraParameterCollection.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* NiagaraParameterCollectionPatchHint = TEXT("Use export_asset_json first to inspect writable NiagaraParameterCollection parameter default routes.");

	enum class ENiagaraParameterCollectionValueKind : uint8
	{
		Bool,
		Float,
		Int,
		Vector2,
		Vector3,
		Vector4,
		Color,
		Quat
	};

	struct FResolvedNiagaraParameterCollectionPath
	{
		FString Path;
		FString Selector;
		int32 ParameterIndex = INDEX_NONE;
		int32 DefaultInstanceParameterIndex = INDEX_NONE;
		FString FullName;
		FString FriendlyName;
		FString TypeName;
		ENiagaraParameterCollectionValueKind ValueKind = ENiagaraParameterCollectionValueKind::Float;
		FNiagaraVariable LiveVariable;
	};

	struct FUnrealAssistantNiagaraParameterCollectionPatchStep
	{
		FResolvedNiagaraParameterCollectionPath Target;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
		TArray<uint8> NewBytes;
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
		const FString& Hint = NiagaraParameterCollectionPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	bool TryGetTopLevelParameterArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		return Snapshot.IsValid() && Snapshot->TryGetArrayField(TEXT("parameters"), OutArray) && OutArray != nullptr;
	}

	bool TryGetDefaultInstanceParameterArray(const TSharedPtr<FJsonObject>& Snapshot, const TArray<TSharedPtr<FJsonValue>>*& OutArray)
	{
		OutArray = nullptr;
		if (!Snapshot.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* DefaultInstanceValue = Snapshot->Values.Find(TEXT("default_instance"));
		if (DefaultInstanceValue == nullptr || !DefaultInstanceValue->IsValid() || (*DefaultInstanceValue)->Type != EJson::Object)
		{
			return false;
		}

		const TSharedPtr<FJsonObject> DefaultInstanceObject = (*DefaultInstanceValue)->AsObject();
		return DefaultInstanceObject.IsValid()
			&& DefaultInstanceObject->TryGetArrayField(TEXT("parameters"), OutArray)
			&& OutArray != nullptr;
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

	bool TryGetStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, FString& OutValue)
	{
		OutValue.Reset();
		return Object.IsValid() && Object->TryGetStringField(FieldName, OutValue) && !OutValue.IsEmpty();
	}

	bool TryResolveLiveVariable(
		UNiagaraParameterCollection* ParameterCollection,
		const FString& FullName,
		const FString& FriendlyName,
		FNiagaraVariable& OutVariable,
		FString& OutReason)
	{
		if (ParameterCollection == nullptr)
		{
			OutReason = TEXT("NiagaraParameterCollection is null.");
			return false;
		}

		const FName ExpectedFullName = ParameterCollection->ParameterNameFromFriendlyString(FriendlyName);
		for (const FNiagaraVariable& Variable : ParameterCollection->GetParameters())
		{
			if (Variable.GetName() == ExpectedFullName
				|| Variable.GetName().ToString().Equals(FullName, ESearchCase::IgnoreCase))
			{
				OutVariable = Variable;
				return true;
			}
		}

		OutReason = FString::Printf(TEXT("Parameter '%s' no longer exists in the live NiagaraParameterCollection."), *FullName);
		return false;
	}

	bool TryResolveValueKind(
		const FNiagaraVariable& Variable,
		ENiagaraParameterCollectionValueKind& OutKind,
		FString& OutReason)
	{
		const FNiagaraTypeDefinition& Type = Variable.GetType();
		if (Type == FNiagaraTypeDefinition::GetBoolDef())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Bool;
			return true;
		}

		if (Type == FNiagaraTypeDefinition::GetFloatDef())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Float;
			return true;
		}

		if (Type == FNiagaraTypeDefinition::GetIntDef())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Int;
			return true;
		}

		if (Type == FNiagaraTypeDefinition::GetVec2Def())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Vector2;
			return true;
		}

		if (Type == FNiagaraTypeDefinition::GetVec3Def())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Vector3;
			return true;
		}

		if (Type == FNiagaraTypeDefinition::GetVec4Def())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Vector4;
			return true;
		}

		if (Type == FNiagaraTypeDefinition::GetColorDef())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Color;
			return true;
		}

		if (Type == FNiagaraTypeDefinition::GetQuatDef())
		{
			OutKind = ENiagaraParameterCollectionValueKind::Quat;
			return true;
		}

		OutReason = FString::Printf(
			TEXT("Niagara parameter '%s' uses unsupported type '%s'. Layer 1 currently supports bool, float, int, Vector 2D, Vector, Vector 4, Color, and Quat."),
			*Variable.GetName().ToString(),
			*Type.GetNameText().ToString());
		return false;
	}

	bool TryResolveTargetFromSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		UNiagaraParameterCollection* ParameterCollection,
		const FString& Path,
		FResolvedNiagaraParameterCollectionPath& OutTarget,
		FString& OutReason)
	{
		OutTarget = {};

		TArray<FString> Tokens;
		NormalizePatchPath(Path).ParseIntoArray(Tokens, TEXT("/"), true);
		if (Tokens.Num() != 3
			|| !Tokens[0].Equals(TEXT("parameters"), ESearchCase::CaseSensitive)
			|| !Tokens[2].Equals(TEXT("default_value"), ESearchCase::CaseSensitive))
		{
			OutReason = TEXT("NiagaraParameterCollection routes must use /parameters/<parameter>/default_value.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetTopLevelParameterArray(Snapshot, Parameters))
		{
			OutReason = TEXT("Preview snapshot is missing the top-level parameters array.");
			return false;
		}

		OutTarget.Path = NormalizePatchPath(Path);
		OutTarget.Selector = Tokens[1];

		int32 MatchIndex = INDEX_NONE;
		if (LexTryParseString(MatchIndex, *OutTarget.Selector))
		{
			TSharedPtr<FJsonObject> ParameterObject;
			if (!TryGetParameterObjectAt(Parameters, MatchIndex, ParameterObject))
			{
				OutReason = FString::Printf(TEXT("Parameter index '%s' is out of range."), *OutTarget.Selector);
				return false;
			}

			if (!TryGetStringField(ParameterObject, TEXT("full_name"), OutTarget.FullName)
				|| !TryGetStringField(ParameterObject, TEXT("friendly_name"), OutTarget.FriendlyName)
				|| !TryGetStringField(ParameterObject, TEXT("type"), OutTarget.TypeName))
			{
				OutReason = TEXT("Resolved Niagara parameter entry is missing full_name, friendly_name, or type.");
				return false;
			}

			OutTarget.ParameterIndex = MatchIndex;
		}
		else
		{
			for (int32 ParameterIndex = 0; ParameterIndex < Parameters->Num(); ++ParameterIndex)
			{
				TSharedPtr<FJsonObject> ParameterObject;
				if (!TryGetParameterObjectAt(Parameters, ParameterIndex, ParameterObject))
				{
					continue;
				}

				FString FullName;
				FString FriendlyName;
				FString TypeName;
				if (!TryGetStringField(ParameterObject, TEXT("full_name"), FullName)
					|| !TryGetStringField(ParameterObject, TEXT("friendly_name"), FriendlyName)
					|| !TryGetStringField(ParameterObject, TEXT("type"), TypeName))
				{
					continue;
				}

				if (!FullName.Equals(OutTarget.Selector, ESearchCase::IgnoreCase)
					&& !FriendlyName.Equals(OutTarget.Selector, ESearchCase::IgnoreCase))
				{
					continue;
				}

				if (OutTarget.ParameterIndex != INDEX_NONE)
				{
					OutReason = FString::Printf(TEXT("Parameter selector '%s' is ambiguous. Use a stable array index instead."), *OutTarget.Selector);
					return false;
				}

				OutTarget.ParameterIndex = ParameterIndex;
				OutTarget.FullName = FullName;
				OutTarget.FriendlyName = FriendlyName;
				OutTarget.TypeName = TypeName;
			}

			if (OutTarget.ParameterIndex == INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Parameter '%s' was not found in the current parameters export."), *OutTarget.Selector);
				return false;
			}
		}

		FString ResolveReason;
		if (!TryResolveLiveVariable(ParameterCollection, OutTarget.FullName, OutTarget.FriendlyName, OutTarget.LiveVariable, ResolveReason))
		{
			OutReason = MoveTemp(ResolveReason);
			return false;
		}

		if (!TryResolveValueKind(OutTarget.LiveVariable, OutTarget.ValueKind, ResolveReason))
		{
			OutReason = MoveTemp(ResolveReason);
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* DefaultInstanceParameters = nullptr;
		if (TryGetDefaultInstanceParameterArray(Snapshot, DefaultInstanceParameters))
		{
			for (int32 ParameterIndex = 0; ParameterIndex < DefaultInstanceParameters->Num(); ++ParameterIndex)
			{
				TSharedPtr<FJsonObject> ParameterObject;
				if (!TryGetParameterObjectAt(DefaultInstanceParameters, ParameterIndex, ParameterObject))
				{
					continue;
				}

				FString ExportedName;
				if (!TryGetStringField(ParameterObject, TEXT("name"), ExportedName))
				{
					continue;
				}

				if (ExportedName.Equals(OutTarget.FullName, ESearchCase::IgnoreCase))
				{
					OutTarget.DefaultInstanceParameterIndex = ParameterIndex;
					break;
				}
			}
		}

		return true;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FResolvedNiagaraParameterCollectionPath& Target)
	{
		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetTopLevelParameterArray(Snapshot, Parameters))
		{
			return MakeShared<FJsonValueNull>();
		}

		TSharedPtr<FJsonObject> ParameterObject;
		if (!TryGetParameterObjectAt(Parameters, Target.ParameterIndex, ParameterObject))
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = ParameterObject->Values.Find(TEXT("default_value")))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
	}

	bool TryReadFiniteNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
	{
		if (!Value.IsValid())
		{
			return false;
		}

		if (Value->Type == EJson::Number)
		{
			OutNumber = Value->AsNumber();
			return FMath::IsFinite(OutNumber);
		}

		if (Value->Type == EJson::String)
		{
			const FString StringValue = Value->AsString().TrimStartAndEnd();
			return LexTryParseString(OutNumber, *StringValue) && FMath::IsFinite(OutNumber);
		}

		return false;
	}

	bool TryReadIntegerValue(const TSharedPtr<FJsonValue>& Value, int32& OutInteger)
	{
		double Number = 0.0;
		if (!TryReadFiniteNumber(Value, Number))
		{
			return false;
		}

		const double Rounded = FMath::RoundToDouble(Number);
		if (!FMath::IsNearlyEqual(Number, Rounded))
		{
			return false;
		}

		if (Rounded < static_cast<double>(MIN_int32) || Rounded > static_cast<double>(MAX_int32))
		{
			return false;
		}

		OutInteger = static_cast<int32>(Rounded);
		return true;
	}

	bool TryReadBoolValue(const TSharedPtr<FJsonValue>& Value, bool& OutBool)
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

		if (Value->Type == EJson::String)
		{
			const FString StringValue = Value->AsString().TrimStartAndEnd();
			if (StringValue.Equals(TEXT("true"), ESearchCase::IgnoreCase))
			{
				OutBool = true;
				return true;
			}

			if (StringValue.Equals(TEXT("false"), ESearchCase::IgnoreCase))
			{
				OutBool = false;
				return true;
			}

			if (StringValue == TEXT("1"))
			{
				OutBool = true;
				return true;
			}

			if (StringValue == TEXT("0"))
			{
				OutBool = false;
				return true;
			}
		}

		return false;
	}

	bool TryReadNumericField(const TSharedPtr<FJsonObject>& ObjectValue, const TCHAR* FieldName, double& OutValue)
	{
		return ObjectValue.IsValid()
			&& ObjectValue->TryGetNumberField(FieldName, OutValue)
			&& FMath::IsFinite(OutValue);
	}

	bool TryReadNamedNumberFromString(const FString& Text, const TCHAR* Label, double& OutValue)
	{
		const FString SearchToken = FString(Label);
		int32 SearchStart = 0;
		while (SearchStart < Text.Len())
		{
			const int32 LabelIndex = Text.Find(SearchToken, ESearchCase::IgnoreCase, ESearchDir::FromStart, SearchStart);
			if (LabelIndex == INDEX_NONE)
			{
				return false;
			}

			int32 ValueStart = LabelIndex + SearchToken.Len();
			while (ValueStart < Text.Len() && FChar::IsWhitespace(Text[ValueStart]))
			{
				++ValueStart;
			}

			if (ValueStart < Text.Len() && (Text[ValueStart] == TEXT(':') || Text[ValueStart] == TEXT('=')))
			{
				++ValueStart;
			}

			while (ValueStart < Text.Len() && FChar::IsWhitespace(Text[ValueStart]))
			{
				++ValueStart;
			}

			int32 ValueEnd = ValueStart;
			while (ValueEnd < Text.Len()
				&& !FChar::IsWhitespace(Text[ValueEnd])
				&& Text[ValueEnd] != TEXT(',')
				&& Text[ValueEnd] != TEXT(')')
				&& Text[ValueEnd] != TEXT(']'))
			{
				++ValueEnd;
			}

			if (ValueEnd > ValueStart)
			{
				const FString NumberString = Text.Mid(ValueStart, ValueEnd - ValueStart);
				if (LexTryParseString(OutValue, *NumberString) && FMath::IsFinite(OutValue))
				{
					return true;
				}
			}

			SearchStart = LabelIndex + SearchToken.Len();
		}

		return false;
	}

	bool TryReadVector2Value(const TSharedPtr<FJsonValue>& Value, FVector2f& OutValue, FString& OutReason)
	{
		if (!Value.IsValid())
		{
			OutReason = TEXT("Vector 2D parameters expect an object with x and y fields.");
			return false;
		}

		double X = 0.0;
		double Y = 0.0;
		if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
			if (!TryReadNumericField(ObjectValue, TEXT("x"), X) || !TryReadNumericField(ObjectValue, TEXT("y"), Y))
			{
				OutReason = TEXT("Vector 2D values must provide finite x and y numbers.");
				return false;
			}
		}
		else if (Value->Type == EJson::String)
		{
			const FString StringValue = Value->AsString();
			if (!TryReadNamedNumberFromString(StringValue, TEXT("X"), X)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("Y"), Y))
			{
				OutReason = TEXT("Vector 2D string values must contain X and Y numbers.");
				return false;
			}
		}
		else
		{
			OutReason = TEXT("Vector 2D parameters expect an object with x and y fields.");
			return false;
		}

		OutValue = FVector2f(static_cast<float>(X), static_cast<float>(Y));
		return true;
	}

	bool TryReadVector3Value(const TSharedPtr<FJsonValue>& Value, FVector3f& OutValue, FString& OutReason)
	{
		if (!Value.IsValid())
		{
			OutReason = TEXT("Vector parameters expect an object with x, y, and z fields.");
			return false;
		}

		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
			if (!TryReadNumericField(ObjectValue, TEXT("x"), X)
				|| !TryReadNumericField(ObjectValue, TEXT("y"), Y)
				|| !TryReadNumericField(ObjectValue, TEXT("z"), Z))
			{
				OutReason = TEXT("Vector values must provide finite x, y, and z numbers.");
				return false;
			}
		}
		else if (Value->Type == EJson::String)
		{
			const FString StringValue = Value->AsString();
			if (!TryReadNamedNumberFromString(StringValue, TEXT("X"), X)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("Y"), Y)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("Z"), Z))
			{
				OutReason = TEXT("Vector string values must contain X, Y, and Z numbers.");
				return false;
			}
		}
		else
		{
			OutReason = TEXT("Vector parameters expect an object with x, y, and z fields.");
			return false;
		}

		OutValue = FVector3f(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
		return true;
	}

	bool TryReadVector4Value(const TSharedPtr<FJsonValue>& Value, FVector4f& OutValue, FString& OutReason)
	{
		if (!Value.IsValid())
		{
			OutReason = TEXT("Vector 4 parameters expect an object with x, y, z, and w fields.");
			return false;
		}

		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		double W = 0.0;
		if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
			if (!TryReadNumericField(ObjectValue, TEXT("x"), X)
				|| !TryReadNumericField(ObjectValue, TEXT("y"), Y)
				|| !TryReadNumericField(ObjectValue, TEXT("z"), Z)
				|| !TryReadNumericField(ObjectValue, TEXT("w"), W))
			{
				OutReason = TEXT("Vector 4 values must provide finite x, y, z, and w numbers.");
				return false;
			}
		}
		else if (Value->Type == EJson::String)
		{
			const FString StringValue = Value->AsString();
			if (!TryReadNamedNumberFromString(StringValue, TEXT("X"), X)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("Y"), Y)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("Z"), Z)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("W"), W))
			{
				OutReason = TEXT("Vector 4 string values must contain X, Y, Z, and W numbers.");
				return false;
			}
		}
		else
		{
			OutReason = TEXT("Vector 4 parameters expect an object with x, y, z, and w fields.");
			return false;
		}

		OutValue = FVector4f(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z), static_cast<float>(W));
		return true;
	}

	bool TryReadColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutValue, FString& OutReason)
	{
		if (!Value.IsValid())
		{
			OutReason = TEXT("Color parameters expect an object with r, g, b, and a fields.");
			return false;
		}

		double R = 0.0;
		double G = 0.0;
		double B = 0.0;
		double A = 0.0;
		if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
			if (!TryReadNumericField(ObjectValue, TEXT("r"), R)
				|| !TryReadNumericField(ObjectValue, TEXT("g"), G)
				|| !TryReadNumericField(ObjectValue, TEXT("b"), B)
				|| !TryReadNumericField(ObjectValue, TEXT("a"), A))
			{
				OutReason = TEXT("Color values must provide finite r, g, b, and a numbers.");
				return false;
			}
		}
		else if (Value->Type == EJson::String)
		{
			const FString StringValue = Value->AsString();
			if (!TryReadNamedNumberFromString(StringValue, TEXT("R"), R)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("G"), G)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("B"), B)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("A"), A))
			{
				OutReason = TEXT("Color string values must contain R, G, B, and A numbers.");
				return false;
			}
		}
		else
		{
			OutReason = TEXT("Color parameters expect an object with r, g, b, and a fields.");
			return false;
		}

		OutValue = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
		return true;
	}

	bool TryReadQuatValue(const TSharedPtr<FJsonValue>& Value, FQuat4f& OutValue, FString& OutReason)
	{
		if (!Value.IsValid())
		{
			OutReason = TEXT("Quat parameters expect an object with x, y, z, and w fields.");
			return false;
		}

		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		double W = 0.0;
		if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ObjectValue = Value->AsObject();
			if (!TryReadNumericField(ObjectValue, TEXT("x"), X)
				|| !TryReadNumericField(ObjectValue, TEXT("y"), Y)
				|| !TryReadNumericField(ObjectValue, TEXT("z"), Z)
				|| !TryReadNumericField(ObjectValue, TEXT("w"), W))
			{
				OutReason = TEXT("Quat values must provide finite x, y, z, and w numbers.");
				return false;
			}
		}
		else if (Value->Type == EJson::String)
		{
			const FString StringValue = Value->AsString();
			if (!TryReadNamedNumberFromString(StringValue, TEXT("X"), X)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("Y"), Y)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("Z"), Z)
				|| !TryReadNamedNumberFromString(StringValue, TEXT("W"), W))
			{
				OutReason = TEXT("Quat string values must contain X, Y, Z, and W numbers.");
				return false;
			}
		}
		else
		{
			OutReason = TEXT("Quat parameters expect an object with x, y, z, and w fields.");
			return false;
		}

		OutValue = FQuat4f(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z), static_cast<float>(W));
		return true;
	}

	template <typename TValueType>
	void BuildValueBytes(
		const FNiagaraVariable& Variable,
		const TValueType& TypedValue,
		TArray<uint8>& OutBytes,
		TSharedPtr<FJsonValue>& OutPreviewValue)
	{
		OutBytes.SetNumUninitialized(sizeof(TValueType));
		FMemory::Memcpy(OutBytes.GetData(), &TypedValue, sizeof(TValueType));
		OutPreviewValue = MakeShared<FJsonValueString>(Variable.GetType().ToString(OutBytes.GetData()));
	}

	bool TryBuildPreviewValue(
		const FResolvedNiagaraParameterCollectionPath& Target,
		const TSharedPtr<FJsonValue>& InputValue,
		TArray<uint8>& OutBytes,
		TSharedPtr<FJsonValue>& OutPreviewValue,
		FString& OutReason)
	{
		switch (Target.ValueKind)
		{
		case ENiagaraParameterCollectionValueKind::Bool:
		{
			bool bValue = false;
			if (!TryReadBoolValue(InputValue, bValue))
			{
				OutReason = TEXT("Bool parameters expect a JSON boolean value.");
				return false;
			}

			BuildValueBytes(Target.LiveVariable, FNiagaraBool(bValue), OutBytes, OutPreviewValue);
			return true;
		}

		case ENiagaraParameterCollectionValueKind::Float:
		{
			double NumericValue = 0.0;
			if (!TryReadFiniteNumber(InputValue, NumericValue))
			{
				OutReason = TEXT("Float parameters expect a finite JSON number.");
				return false;
			}

			BuildValueBytes(Target.LiveVariable, static_cast<float>(NumericValue), OutBytes, OutPreviewValue);
			return true;
		}

		case ENiagaraParameterCollectionValueKind::Int:
		{
			int32 IntegerValue = 0;
			if (!TryReadIntegerValue(InputValue, IntegerValue))
			{
				OutReason = TEXT("Integer parameters expect a finite JSON integer.");
				return false;
			}

			BuildValueBytes(Target.LiveVariable, IntegerValue, OutBytes, OutPreviewValue);
			return true;
		}

		case ENiagaraParameterCollectionValueKind::Vector2:
		{
			FVector2f VectorValue = FVector2f::ZeroVector;
			if (!TryReadVector2Value(InputValue, VectorValue, OutReason))
			{
				return false;
			}

			BuildValueBytes(Target.LiveVariable, VectorValue, OutBytes, OutPreviewValue);
			return true;
		}

		case ENiagaraParameterCollectionValueKind::Vector3:
		{
			FVector3f VectorValue = FVector3f::ZeroVector;
			if (!TryReadVector3Value(InputValue, VectorValue, OutReason))
			{
				return false;
			}

			BuildValueBytes(Target.LiveVariable, VectorValue, OutBytes, OutPreviewValue);
			return true;
		}

		case ENiagaraParameterCollectionValueKind::Vector4:
		{
			FVector4f VectorValue(0.0f, 0.0f, 0.0f, 0.0f);
			if (!TryReadVector4Value(InputValue, VectorValue, OutReason))
			{
				return false;
			}

			BuildValueBytes(Target.LiveVariable, VectorValue, OutBytes, OutPreviewValue);
			return true;
		}

		case ENiagaraParameterCollectionValueKind::Color:
		{
			FLinearColor ColorValue = FLinearColor::Black;
			if (!TryReadColorValue(InputValue, ColorValue, OutReason))
			{
				return false;
			}

			BuildValueBytes(Target.LiveVariable, ColorValue, OutBytes, OutPreviewValue);
			return true;
		}

		case ENiagaraParameterCollectionValueKind::Quat:
		{
			FQuat4f QuatValue = FQuat4f::Identity;
			if (!TryReadQuatValue(InputValue, QuatValue, OutReason))
			{
				return false;
			}

			BuildValueBytes(Target.LiveVariable, QuatValue, OutBytes, OutPreviewValue);
			return true;
		}
		}

		OutReason = TEXT("Unsupported Niagara parameter kind.");
		return false;
	}

	bool IsDrivenBySourceMaterialCollection(
		UNiagaraParameterCollection* ParameterCollection,
		const FResolvedNiagaraParameterCollectionPath& Target)
	{
		const UMaterialParameterCollection* SourceCollection = ParameterCollection != nullptr ? ParameterCollection->GetSourceCollection() : nullptr;
		if (SourceCollection == nullptr || ParameterCollection == nullptr)
		{
			return false;
		}

		const FName ParameterName = ParameterCollection->ParameterNameFromFriendlyString(Target.FriendlyName);
		return SourceCollection->GetParameterId(ParameterName).IsValid();
	}

	bool TryBuildPatchStep(
		const FAssetData& AssetData,
		UNiagaraParameterCollection* ParameterCollection,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const FUnrealAssistantPatchOperation& Operation,
		FUnrealAssistantNiagaraParameterCollectionPatchStep& OutStep,
		FUnrealAssistantCommandError& OutError)
	{
		OutStep = {};

		if (!Operation.Op.Equals(TEXT("replace"), ESearchCase::IgnoreCase))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_OPERATION"),
				FString::Printf(TEXT("NiagaraParameterCollection route '%s' only supports replace."), *Operation.Path),
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		FString ResolveReason;
		if (!TryResolveTargetFromSnapshot(BeforeSnapshot, ParameterCollection, Operation.Path, OutStep.Target, ResolveReason))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_PATH"),
				ResolveReason,
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		if (IsDrivenBySourceMaterialCollection(ParameterCollection, OutStep.Target))
		{
			OutError = MakePatchError(
				TEXT("PATCH_ROUTE_BLOCKED"),
				FString::Printf(TEXT("Niagara parameter '%s' is currently driven by the linked MaterialParameterCollection and cannot be patched here."), *OutStep.Target.FriendlyName),
				AssetData.PackageName.ToString(),
				Operation.Path,
				TEXT("Patch the source MaterialParameterCollection instead, or remove the NPC source-material link before retrying."));
			return false;
		}

		OutStep.OldValue = GetCurrentValue(BeforeSnapshot, OutStep.Target);

		FString ValueReason;
		if (!TryBuildPreviewValue(OutStep.Target, Operation.Value, OutStep.NewBytes, OutStep.NewValue, ValueReason))
		{
			OutError = MakePatchError(
				TEXT("INVALID_PATCH_VALUE"),
				ValueReason,
				AssetData.PackageName.ToString(),
				Operation.Path);
			return false;
		}

		return true;
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantNiagaraParameterCollectionPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		if (!TryGetTopLevelParameterArray(Snapshot, Parameters))
		{
			OutReason = TEXT("Preview snapshot is missing the top-level parameters array.");
			return false;
		}

		TSharedPtr<FJsonObject> ParameterObject;
		if (!TryGetParameterObjectAt(Parameters, Step.Target.ParameterIndex, ParameterObject))
		{
			OutReason = TEXT("Preview snapshot parameter entry could not be resolved.");
			return false;
		}

		ParameterObject->SetField(TEXT("default_value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));

		const TArray<TSharedPtr<FJsonValue>>* DefaultInstanceParameters = nullptr;
		if (TryGetDefaultInstanceParameterArray(Snapshot, DefaultInstanceParameters)
			&& Step.Target.DefaultInstanceParameterIndex != INDEX_NONE)
		{
			TSharedPtr<FJsonObject> DefaultInstanceObject;
			if (TryGetParameterObjectAt(DefaultInstanceParameters, Step.Target.DefaultInstanceParameterIndex, DefaultInstanceObject))
			{
				DefaultInstanceObject->SetField(TEXT("value"), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
			}
		}

		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantNiagaraParameterCollectionPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantNiagaraParameterCollectionPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		return true;
	}

	void BuildDiffFromPatchSteps(
		const TArray<FUnrealAssistantNiagaraParameterCollectionPatchStep>& Steps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();
		for (const FUnrealAssistantNiagaraParameterCollectionPatchStep& Step : Steps)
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
		UNiagaraParameterCollection* ParameterCollection,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantNiagaraParameterCollectionPatchStep>& OutSteps,
		TArray<FString>& OutWarnings,
		TArray<FUnrealAssistantCommandError>& OutErrors)
	{
		OutSteps.Reset();
		OutWarnings.Reset();
		OutErrors.Reset();

		for (const FUnrealAssistantPatchOperation& Operation : PatchOperations)
		{
			FUnrealAssistantNiagaraParameterCollectionPatchStep Step;
			FUnrealAssistantCommandError StepError;
			if (!TryBuildPatchStep(AssetData, ParameterCollection, BeforeSnapshot, Operation, Step, StepError))
			{
				OutErrors.Add(MoveTemp(StepError));
				return false;
			}

			if (UnrealAssistant::Patching::AreJsonValuesEqual(Step.OldValue, Step.NewValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current NiagaraParameterCollection value and was skipped."), *Step.Target.Path));
				continue;
			}

			OutSteps.Add(MoveTemp(Step));
		}

		return true;
	}

	bool TryApplyPatchSteps(
		UNiagaraParameterCollection* ParameterCollection,
		const TArray<FUnrealAssistantNiagaraParameterCollectionPatchStep>& Steps,
		FString& OutReason)
	{
		if (ParameterCollection == nullptr)
		{
			OutReason = TEXT("NiagaraParameterCollection is null.");
			return false;
		}

		UNiagaraParameterCollectionInstance* DefaultInstance = ParameterCollection->GetDefaultInstance();
		if (DefaultInstance == nullptr)
		{
			OutReason = TEXT("NiagaraParameterCollection is missing its default instance.");
			return false;
		}

		ParameterCollection->Modify();
		DefaultInstance->Modify();
		ParameterCollection->PreEditChange(nullptr);

		for (const FUnrealAssistantNiagaraParameterCollectionPatchStep& Step : Steps)
		{
			if (ParameterCollection->IndexOfParameter(Step.Target.LiveVariable) == INDEX_NONE)
			{
				OutReason = FString::Printf(TEXT("Niagara parameter '%s' no longer exists in the collection."), *Step.Target.FullName);
				return false;
			}

			if (IsDrivenBySourceMaterialCollection(ParameterCollection, Step.Target))
			{
				OutReason = FString::Printf(TEXT("Niagara parameter '%s' is currently driven by the linked MaterialParameterCollection."), *Step.Target.FriendlyName);
				return false;
			}

			if (!DefaultInstance->GetParameterStore().SetParameterData(Step.NewBytes.GetData(), Step.Target.LiveVariable, false))
			{
				OutReason = FString::Printf(TEXT("Failed to set Niagara parameter '%s' in the default instance store."), *Step.Target.FullName);
				return false;
			}
		}

		DefaultInstance->GetParameterStore().Tick();
		ParameterCollection->PostEditChange();
		ParameterCollection->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UNiagaraParameterCollection* ParameterCollection,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, ParameterCollection, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantNiagaraParameterCollectionPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, ParameterCollection, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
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
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraParameterCollection assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save NiagaraParameterCollection assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective NiagaraParameterCollection changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyPatchSteps(ParameterCollection, PatchSteps, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(ParameterCollection, TEXT("NiagaraParameterCollection"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("NiagaraParameterCollection auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, ParameterCollection, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live NiagaraParameterCollection result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantNiagaraParameterCollectionWriter::ExecutePatch(
	const FAssetData& AssetData,
	UNiagaraParameterCollection* ParameterCollection,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, ParameterCollection, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
