#include "Texture/UnrealAssistantTextureRenderTarget2DWriter.h"

#include "AssetRegistry/AssetData.h"
#include "Dom/JsonValue.h"
#include "Engine/Texture.h"
#include "Engine/TextureRenderTarget.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Patching/UnrealAssistantPatchJsonUtils.h"
#include "PixelFormat.h"
#include "RenderingThread.h"
#include "ScopedTransaction.h"

namespace
{
	constexpr const TCHAR* TextureRenderTarget2DPatchHint = TEXT("Use export_asset_json first to inspect writable TextureRenderTarget2D routes.");

	enum class ETextureRenderTarget2DFieldKind : uint8
	{
		SizeX,
		SizeY,
		ClearColor,
		RenderTargetFormat,
		TargetGamma,
		SupportsUav,
		GpuShared,
		AutoGenerateMips,
		AddressX,
		AddressY,
		MipsSamplerFilter,
		MipsAddressU,
		MipsAddressV
	};

	struct FTextureRenderTarget2DRouteSpec
	{
		const TCHAR* Path;
		ETextureRenderTarget2DFieldKind FieldKind;
	};

	struct FUnrealAssistantTextureRenderTarget2DPatchStep
	{
		FString Op;
		const FTextureRenderTarget2DRouteSpec* RouteSpec = nullptr;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDesiredTextureRenderTarget2DState
	{
		int32 SizeX = 1;
		int32 SizeY = 1;
		FLinearColor ClearColor = FLinearColor::Black;
		ETextureRenderTargetFormat RenderTargetFormat = RTF_RGBA16f;
		float TargetGamma = 0.0f;
		bool bSupportsUAV = false;
		bool bGPUShared = false;
		bool bAutoGenerateMips = false;
		TextureAddress AddressX = TA_Wrap;
		TextureAddress AddressY = TA_Wrap;
		TextureFilter MipsSamplerFilter = TF_Default;
		TextureAddress MipsAddressU = TA_Clamp;
		TextureAddress MipsAddressV = TA_Clamp;
		bool bForceLinearGamma = true;
		EPixelFormat PixelFormat = PF_Unknown;
		int32 NumMips = 1;
		float DisplayGamma = 1.0f;
	};

	const FTextureRenderTarget2DRouteSpec TextureRenderTarget2DRouteSpecs[] = {
		{ TEXT("/defaults/size_x"), ETextureRenderTarget2DFieldKind::SizeX },
		{ TEXT("/defaults/size_y"), ETextureRenderTarget2DFieldKind::SizeY },
		{ TEXT("/defaults/clear_color"), ETextureRenderTarget2DFieldKind::ClearColor },
		{ TEXT("/defaults/render_target_format"), ETextureRenderTarget2DFieldKind::RenderTargetFormat },
		{ TEXT("/defaults/target_gamma"), ETextureRenderTarget2DFieldKind::TargetGamma },
		{ TEXT("/defaults/supports_uav"), ETextureRenderTarget2DFieldKind::SupportsUav },
		{ TEXT("/defaults/gpu_shared"), ETextureRenderTarget2DFieldKind::GpuShared },
		{ TEXT("/defaults/auto_generate_mips"), ETextureRenderTarget2DFieldKind::AutoGenerateMips },
		{ TEXT("/sampling/address_x"), ETextureRenderTarget2DFieldKind::AddressX },
		{ TEXT("/sampling/address_y"), ETextureRenderTarget2DFieldKind::AddressY },
		{ TEXT("/sampling/mips_sampler_filter"), ETextureRenderTarget2DFieldKind::MipsSamplerFilter },
		{ TEXT("/sampling/mips_address_u"), ETextureRenderTarget2DFieldKind::MipsAddressU },
		{ TEXT("/sampling/mips_address_v"), ETextureRenderTarget2DFieldKind::MipsAddressV }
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

	const FTextureRenderTarget2DRouteSpec* FindRouteSpec(const FString& Path)
	{
		const FString NormalizedPath = NormalizePatchPath(Path);
		for (const FTextureRenderTarget2DRouteSpec& Spec : TextureRenderTarget2DRouteSpecs)
		{
			if (NormalizedPath.Equals(Spec.Path, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}

		return nullptr;
	}

	FUnrealAssistantCommandError MakePatchError(
		const FString& Code,
		const FString& Message,
		const FString& AssetPath,
		const FString& PatchPath,
		const FString& Hint = TextureRenderTarget2DPatchHint)
	{
		return {
			Code,
			Message,
			AssetPath,
			PatchPath,
			Hint
		};
	}

	template <typename EnumType>
	FString GetEnumValueName(EnumType Value)
	{
		if (const UEnum* Enum = StaticEnum<EnumType>())
		{
			return Enum->GetNameStringByValue(static_cast<int64>(Value));
		}

		return LexToString(static_cast<int64>(Value));
	}

	FString GetPixelFormatName(EPixelFormat PixelFormat)
	{
		return GetPixelFormatString(PixelFormat);
	}

	bool TryGetObjectFieldChecked(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (!Object.IsValid())
		{
			return false;
		}

		const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
		if (Value == nullptr || !Value->IsValid() || (*Value)->Type != EJson::Object)
		{
			return false;
		}

		OutObject = (*Value)->AsObject();
		return OutObject.IsValid();
	}

	TSharedPtr<FJsonValue> GetObjectFieldOrNull(const TSharedPtr<FJsonObject>& Object, const FString& FieldName)
	{
		if (!Object.IsValid())
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName))
		{
			return UnrealAssistant::Patching::CloneJsonValue(*Value);
		}

		return MakeShared<FJsonValueNull>();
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
			const double NumberValue = Value->AsNumber();
			if (!FMath::IsFinite(NumberValue))
			{
				return false;
			}

			const double RoundedValue = FMath::RoundToDouble(NumberValue);
			if (!FMath::IsNearlyEqual(NumberValue, RoundedValue))
			{
				return false;
			}

			OutBool = !FMath::IsNearlyZero(RoundedValue);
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
		return true;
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

	bool TryReadLinearColorValue(const TSharedPtr<FJsonValue>& Value, FLinearColor& OutColor)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			return false;
		}

		const TSharedPtr<FJsonObject> ColorObject = Value->AsObject();
		if (!ColorObject.IsValid())
		{
			return false;
		}

		double R = 0.0;
		double G = 0.0;
		double B = 0.0;
		double A = 1.0;
		if (!ColorObject->TryGetNumberField(TEXT("r"), R) ||
			!ColorObject->TryGetNumberField(TEXT("g"), G) ||
			!ColorObject->TryGetNumberField(TEXT("b"), B))
		{
			return false;
		}

		ColorObject->TryGetNumberField(TEXT("a"), A);
		if (!FMath::IsFinite(R) || !FMath::IsFinite(G) || !FMath::IsFinite(B) || !FMath::IsFinite(A))
		{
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

	template <typename EnumType>
	bool TryResolveEnumValueByName(
		const FString& InputName,
		EnumType& OutValue,
		FString& OutCanonicalName)
	{
		OutCanonicalName.Reset();

		const UEnum* Enum = StaticEnum<EnumType>();
		if (Enum == nullptr)
		{
			return false;
		}

		const FString TrimmedInput = InputName.TrimStartAndEnd();
		if (TrimmedInput.IsEmpty())
		{
			return false;
		}

		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const int64 CandidateValue = Enum->GetValueByIndex(Index);
			if (CandidateValue == INDEX_NONE)
			{
				continue;
			}

			const FString CanonicalName = Enum->GetNameStringByIndex(Index);
			const FString FullyQualifiedName = Enum->GetNameByIndex(Index).ToString();
			const FString DisplayName = Enum->GetDisplayNameTextByIndex(Index).ToString();
			if (CanonicalName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				FullyQualifiedName.Equals(TrimmedInput, ESearchCase::IgnoreCase) ||
				DisplayName.Equals(TrimmedInput, ESearchCase::IgnoreCase))
			{
				OutValue = static_cast<EnumType>(CandidateValue);
				OutCanonicalName = CanonicalName;
				return true;
			}
		}

		return false;
	}

	bool TryCanonicalizeValue(
		const FTextureRenderTarget2DRouteSpec& Spec,
		const TSharedPtr<FJsonValue>& InputValue,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutReason)
	{
		switch (Spec.FieldKind)
		{
		case ETextureRenderTarget2DFieldKind::SizeX:
		case ETextureRenderTarget2DFieldKind::SizeY:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue))
			{
				OutReason = TEXT("Expected a numeric size value.");
				return false;
			}

			const double RoundedValue = FMath::RoundToDouble(NumberValue);
			if (!FMath::IsNearlyEqual(NumberValue, RoundedValue))
			{
				OutReason = TEXT("Render target size must be an integer.");
				return false;
			}

			if (RoundedValue < 1.0)
			{
				OutReason = TEXT("Render target size must be at least 1.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(RoundedValue);
			return true;
		}
		case ETextureRenderTarget2DFieldKind::ClearColor:
		{
			FLinearColor Color;
			if (!TryReadLinearColorValue(InputValue, Color))
			{
				OutReason = TEXT("Expected a linear color object with r/g/b/(optional a).");
				return false;
			}

			OutValue = MakeLinearColorJsonValue(Color);
			return true;
		}
		case ETextureRenderTarget2DFieldKind::TargetGamma:
		{
			double NumberValue = 0.0;
			if (!TryReadNumber(InputValue, NumberValue) || !FMath::IsFinite(NumberValue))
			{
				OutReason = TEXT("Expected a numeric target_gamma value.");
				return false;
			}

			if (NumberValue < 0.0)
			{
				OutReason = TEXT("target_gamma must be greater than or equal to 0.");
				return false;
			}

			OutValue = MakeShared<FJsonValueNumber>(NumberValue);
			return true;
		}
		case ETextureRenderTarget2DFieldKind::SupportsUav:
		case ETextureRenderTarget2DFieldKind::GpuShared:
		case ETextureRenderTarget2DFieldKind::AutoGenerateMips:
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
		case ETextureRenderTarget2DFieldKind::RenderTargetFormat:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a render target format name string.");
				return false;
			}

			ETextureRenderTargetFormat EnumValue = RTF_RGBA16f;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Render target format '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case ETextureRenderTarget2DFieldKind::AddressX:
		case ETextureRenderTarget2DFieldKind::AddressY:
		case ETextureRenderTarget2DFieldKind::MipsAddressU:
		case ETextureRenderTarget2DFieldKind::MipsAddressV:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a texture address mode name string.");
				return false;
			}

			TextureAddress EnumValue = TA_Wrap;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture address mode '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		case ETextureRenderTarget2DFieldKind::MipsSamplerFilter:
		{
			FString EnumName;
			if (!TryReadString(InputValue, EnumName))
			{
				OutReason = TEXT("Expected a texture filter name string.");
				return false;
			}

			TextureFilter EnumValue = TF_Default;
			FString CanonicalName;
			if (!TryResolveEnumValueByName(EnumName, EnumValue, CanonicalName))
			{
				OutReason = FString::Printf(TEXT("Texture filter '%s' is not valid."), *EnumName);
				return false;
			}

			OutValue = MakeShared<FJsonValueString>(CanonicalName);
			return true;
		}
		default:
			OutReason = TEXT("Unsupported TextureRenderTarget2D patch field.");
			return false;
		}
	}

	bool TryGetRouteContainer(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTextureRenderTarget2DRouteSpec& Spec,
		TSharedPtr<FJsonObject>& OutContainer)
	{
		switch (Spec.FieldKind)
		{
		case ETextureRenderTarget2DFieldKind::SizeX:
		case ETextureRenderTarget2DFieldKind::SizeY:
		case ETextureRenderTarget2DFieldKind::ClearColor:
		case ETextureRenderTarget2DFieldKind::RenderTargetFormat:
		case ETextureRenderTarget2DFieldKind::TargetGamma:
		case ETextureRenderTarget2DFieldKind::SupportsUav:
		case ETextureRenderTarget2DFieldKind::GpuShared:
		case ETextureRenderTarget2DFieldKind::AutoGenerateMips:
			return TryGetObjectFieldChecked(Snapshot, TEXT("defaults"), OutContainer);
		case ETextureRenderTarget2DFieldKind::AddressX:
		case ETextureRenderTarget2DFieldKind::AddressY:
		case ETextureRenderTarget2DFieldKind::MipsSamplerFilter:
		case ETextureRenderTarget2DFieldKind::MipsAddressU:
		case ETextureRenderTarget2DFieldKind::MipsAddressV:
			return TryGetObjectFieldChecked(Snapshot, TEXT("sampling"), OutContainer);
		default:
			return false;
		}
	}

	FString GetRouteFieldName(const FTextureRenderTarget2DRouteSpec& Spec)
	{
		const FString NormalizedPath = NormalizePatchPath(Spec.Path);
		FString Left;
		FString Right;
		if (NormalizedPath.Split(TEXT("/"), &Left, &Right, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
		{
			return Right;
		}

		return NormalizedPath;
	}

	TSharedPtr<FJsonValue> GetCurrentValue(const TSharedPtr<FJsonObject>& Snapshot, const FTextureRenderTarget2DRouteSpec& Spec)
	{
		TSharedPtr<FJsonObject> Container;
		if (!TryGetRouteContainer(Snapshot, Spec, Container))
		{
			return MakeShared<FJsonValueNull>();
		}

		return GetObjectFieldOrNull(Container, GetRouteFieldName(Spec));
	}

	bool ApplyStepToPreviewSnapshot(
		const FUnrealAssistantTextureRenderTarget2DPatchStep& Step,
		const TSharedPtr<FJsonObject>& Snapshot,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> Container;
		if (!TryGetRouteContainer(Snapshot, *Step.RouteSpec, Container))
		{
			OutReason = TEXT("TextureRenderTarget2D preview snapshot is missing the expected container block.");
			return false;
		}

		Container->SetField(GetRouteFieldName(*Step.RouteSpec), UnrealAssistant::Patching::CloneJsonValue(Step.NewValue));
		return true;
	}

	bool TryReadRouteBool(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTextureRenderTarget2DRouteSpec& Spec,
		bool& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		if (!TryReadBool(Value, OutValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid boolean at '%s'."), Spec.Path);
			return false;
		}

		return true;
	}

	bool TryReadRouteInteger(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTextureRenderTarget2DRouteSpec& Spec,
		int32& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		double NumberValue = 0.0;
		if (!TryReadNumber(Value, NumberValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid number at '%s'."), Spec.Path);
			return false;
		}

		OutValue = static_cast<int32>(FMath::RoundToDouble(NumberValue));
		return true;
	}

	bool TryReadRouteFloat(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTextureRenderTarget2DRouteSpec& Spec,
		float& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		double NumberValue = 0.0;
		if (!TryReadNumber(Value, NumberValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid number at '%s'."), Spec.Path);
			return false;
		}

		OutValue = static_cast<float>(NumberValue);
		return true;
	}

	bool TryReadRouteString(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTextureRenderTarget2DRouteSpec& Spec,
		FString& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		if (!TryReadString(Value, OutValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid string at '%s'."), Spec.Path);
			return false;
		}

		return true;
	}

	bool TryReadRouteLinearColor(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FTextureRenderTarget2DRouteSpec& Spec,
		FLinearColor& OutValue,
		FString& OutReason)
	{
		const TSharedPtr<FJsonValue> Value = GetCurrentValue(Snapshot, Spec);
		if (!TryReadLinearColorValue(Value, OutValue))
		{
			OutReason = FString::Printf(TEXT("Preview snapshot is missing or has an invalid color object at '%s'."), Spec.Path);
			return false;
		}

		return true;
	}

	int32 ClampRenderTargetDimension(const int32 InValue, const ETextureRenderTargetFormat Format)
	{
		constexpr int32 MaxSize = 16384;
		const EPixelFormat PixelFormat = GetPixelFormatFromRenderTargetFormat(Format);
		const int32 BlockSize = (PixelFormat >= 0 && PixelFormat < PF_MAX) ? FMath::Max(1, GPixelFormats[PixelFormat].BlockSizeX) : 1;
		const int32 Clamped = FMath::Clamp(InValue, 1, MaxSize);
		const int32 BlockAligned = Clamped - (Clamped % BlockSize);
		return FMath::Clamp(BlockAligned, 1, MaxSize);
	}

	void NormalizeDesiredState(FDesiredTextureRenderTarget2DState& State)
	{
		State.SizeX = ClampRenderTargetDimension(State.SizeX, State.RenderTargetFormat);
		State.SizeY = ClampRenderTargetDimension(State.SizeY, State.RenderTargetFormat);
		State.bForceLinearGamma = State.RenderTargetFormat != RTF_RGBA8_SRGB;
		State.PixelFormat = GetPixelFormatFromRenderTargetFormat(State.RenderTargetFormat);
		// Keep preview snapshots aligned with the exporter: unloaded TextureRenderTarget2D assets
		// currently report zero cooked mips even when auto mip generation is enabled.
		State.NumMips = 0;

		if (State.TargetGamma > UE_KINDA_SMALL_NUMBER * 10.0f)
		{
			State.DisplayGamma = State.TargetGamma;
		}
		else if (State.PixelFormat == PF_FloatRGB || State.PixelFormat == PF_FloatRGBA || State.bForceLinearGamma)
		{
			State.DisplayGamma = 1.0f;
		}
		else
		{
			State.DisplayGamma = UTextureRenderTarget::GetDefaultDisplayGamma();
		}
	}

	bool TryExtractDesiredState(
		const TSharedPtr<FJsonObject>& Snapshot,
		FDesiredTextureRenderTarget2DState& OutState,
		FString& OutReason)
	{
		if (!TryReadRouteInteger(Snapshot, TextureRenderTarget2DRouteSpecs[0], OutState.SizeX, OutReason))
		{
			return false;
		}

		if (!TryReadRouteInteger(Snapshot, TextureRenderTarget2DRouteSpecs[1], OutState.SizeY, OutReason))
		{
			return false;
		}

		if (!TryReadRouteLinearColor(Snapshot, TextureRenderTarget2DRouteSpecs[2], OutState.ClearColor, OutReason))
		{
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, TextureRenderTarget2DRouteSpecs[3], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.RenderTargetFormat, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid defaults.render_target_format value.");
				return false;
			}
		}

		if (!TryReadRouteFloat(Snapshot, TextureRenderTarget2DRouteSpecs[4], OutState.TargetGamma, OutReason))
		{
			return false;
		}

		if (!TryReadRouteBool(Snapshot, TextureRenderTarget2DRouteSpecs[5], OutState.bSupportsUAV, OutReason))
		{
			return false;
		}

		if (!TryReadRouteBool(Snapshot, TextureRenderTarget2DRouteSpecs[6], OutState.bGPUShared, OutReason))
		{
			return false;
		}

		if (!TryReadRouteBool(Snapshot, TextureRenderTarget2DRouteSpecs[7], OutState.bAutoGenerateMips, OutReason))
		{
			return false;
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, TextureRenderTarget2DRouteSpecs[8], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.AddressX, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.address_x value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, TextureRenderTarget2DRouteSpecs[9], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.AddressY, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.address_y value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, TextureRenderTarget2DRouteSpecs[10], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.MipsSamplerFilter, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.mips_sampler_filter value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, TextureRenderTarget2DRouteSpecs[11], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.MipsAddressU, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.mips_address_u value.");
				return false;
			}
		}

		{
			FString EnumName;
			FString CanonicalName;
			if (!TryReadRouteString(Snapshot, TextureRenderTarget2DRouteSpecs[12], EnumName, OutReason) ||
				!TryResolveEnumValueByName(EnumName, OutState.MipsAddressV, CanonicalName))
			{
				OutReason = TEXT("Preview snapshot has an invalid sampling.mips_address_v value.");
				return false;
			}
		}

		NormalizeDesiredState(OutState);
		return true;
	}

	bool ApplyDesiredStateToPreviewSnapshot(
		const TSharedPtr<FJsonObject>& Snapshot,
		const FDesiredTextureRenderTarget2DState& DesiredState,
		FString& OutReason)
	{
		TSharedPtr<FJsonObject> DefaultsObject;
		TSharedPtr<FJsonObject> SamplingObject;
		if (!TryGetObjectFieldChecked(Snapshot, TEXT("defaults"), DefaultsObject) ||
			!TryGetObjectFieldChecked(Snapshot, TEXT("sampling"), SamplingObject))
		{
			OutReason = TEXT("TextureRenderTarget2D preview snapshot is missing defaults or sampling blocks.");
			return false;
		}

		DefaultsObject->SetNumberField(TEXT("size_x"), DesiredState.SizeX);
		DefaultsObject->SetNumberField(TEXT("size_y"), DesiredState.SizeY);
		DefaultsObject->SetField(TEXT("clear_color"), MakeLinearColorJsonValue(DesiredState.ClearColor));
		DefaultsObject->SetStringField(TEXT("render_target_format"), GetEnumValueName(DesiredState.RenderTargetFormat));
		DefaultsObject->SetStringField(TEXT("pixel_format"), GetPixelFormatName(DesiredState.PixelFormat));
		DefaultsObject->SetNumberField(TEXT("num_mips"), DesiredState.NumMips);
		DefaultsObject->SetNumberField(TEXT("display_gamma"), DesiredState.DisplayGamma);
		DefaultsObject->SetNumberField(TEXT("target_gamma"), DesiredState.TargetGamma);
		DefaultsObject->SetStringField(TEXT("sample_count"), TEXT("RTSC_1"));
		DefaultsObject->SetBoolField(TEXT("supports_uav"), DesiredState.bSupportsUAV);
		DefaultsObject->SetBoolField(TEXT("gpu_shared"), DesiredState.bGPUShared);
		DefaultsObject->SetBoolField(TEXT("auto_generate_mips"), DesiredState.bAutoGenerateMips);
		DefaultsObject->SetBoolField(TEXT("force_linear_gamma"), DesiredState.bForceLinearGamma);

		SamplingObject->SetStringField(TEXT("address_x"), GetEnumValueName(DesiredState.AddressX));
		SamplingObject->SetStringField(TEXT("address_y"), GetEnumValueName(DesiredState.AddressY));
		SamplingObject->SetStringField(TEXT("mips_sampler_filter"), GetEnumValueName(DesiredState.MipsSamplerFilter));
		SamplingObject->SetStringField(TEXT("mips_address_u"), GetEnumValueName(DesiredState.MipsAddressU));
		SamplingObject->SetStringField(TEXT("mips_address_v"), GetEnumValueName(DesiredState.MipsAddressV));
		return true;
	}

	bool TryGeneratePreviewSnapshot(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantTextureRenderTarget2DPatchStep>& Steps,
		TSharedPtr<FJsonObject>& OutPreviewSnapshot,
		FDesiredTextureRenderTarget2DState& OutDesiredState,
		FString& OutReason)
	{
		OutPreviewSnapshot = UnrealAssistant::Patching::CloneJsonObject(BeforeSnapshot);
		for (const FUnrealAssistantTextureRenderTarget2DPatchStep& Step : Steps)
		{
			if (!ApplyStepToPreviewSnapshot(Step, OutPreviewSnapshot, OutReason))
			{
				return false;
			}
		}

		if (!TryExtractDesiredState(OutPreviewSnapshot, OutDesiredState, OutReason))
		{
			return false;
		}

		return ApplyDesiredStateToPreviewSnapshot(OutPreviewSnapshot, OutDesiredState, OutReason);
	}

	void AddDiffIfRouteChanged(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterSnapshot,
		const FTextureRenderTarget2DRouteSpec& Spec,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		const TSharedPtr<FJsonValue> BeforeValue = GetCurrentValue(BeforeSnapshot, Spec);
		const TSharedPtr<FJsonValue> AfterValue = GetCurrentValue(AfterSnapshot, Spec);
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

	void BuildDiffFromSnapshots(
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TSharedPtr<FJsonObject>& AfterPreviewSnapshot,
		const TArray<FUnrealAssistantTextureRenderTarget2DPatchStep>& PatchSteps,
		TArray<FUnrealAssistantJsonPatchChange>& OutChanges)
	{
		OutChanges.Reset();

		TSet<const FTextureRenderTarget2DRouteSpec*> UniqueSpecs;
		for (const FUnrealAssistantTextureRenderTarget2DPatchStep& Step : PatchSteps)
		{
			if (Step.RouteSpec != nullptr)
			{
				UniqueSpecs.Add(Step.RouteSpec);
			}
		}

		for (const FTextureRenderTarget2DRouteSpec* Spec : UniqueSpecs)
		{
			AddDiffIfRouteChanged(BeforeSnapshot, AfterPreviewSnapshot, *Spec, OutChanges);
		}
	}

	bool BuildPatchPlan(
		const FAssetData& AssetData,
		const TSharedPtr<FJsonObject>& BeforeSnapshot,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		TArray<FUnrealAssistantTextureRenderTarget2DPatchStep>& OutSteps,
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
					FString::Printf(TEXT("TextureRenderTarget2D route '%s' only supports replace."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const FTextureRenderTarget2DRouteSpec* RouteSpec = FindRouteSpec(Operation.Path);
			if (RouteSpec == nullptr)
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_PATH"),
					FString::Printf(TEXT("TextureRenderTarget2D route '%s' is not currently writable."), *Operation.Path),
					AssetData.PackageName.ToString(),
					Operation.Path,
					TEXT("Use one of the active TextureRenderTarget2D property-layer routes under /defaults or /sampling.")));
				return false;
			}

			TSharedPtr<FJsonValue> CanonicalValue;
			FString CanonicalReason;
			if (!TryCanonicalizeValue(*RouteSpec, Operation.Value, CanonicalValue, CanonicalReason))
			{
				OutErrors.Add(MakePatchError(
					TEXT("INVALID_PATCH_VALUE"),
					CanonicalReason,
					AssetData.PackageName.ToString(),
					Operation.Path));
				return false;
			}

			const TSharedPtr<FJsonValue> OldValue = GetCurrentValue(BeforeSnapshot, *RouteSpec);
			if (UnrealAssistant::Patching::AreJsonValuesEqual(OldValue, CanonicalValue))
			{
				OutWarnings.Add(FString::Printf(TEXT("Patch '%s' does not change the current TextureRenderTarget2D value and was skipped."), *Operation.Path));
				continue;
			}

			FUnrealAssistantTextureRenderTarget2DPatchStep& Step = OutSteps.AddDefaulted_GetRef();
			Step.Op = TEXT("replace");
			Step.RouteSpec = RouteSpec;
			Step.NewValue = CanonicalValue;
		}

		return true;
	}

	bool TryApplyDesiredState(UTextureRenderTarget2D* RenderTarget, const FDesiredTextureRenderTarget2DState& DesiredState, FString& OutReason)
	{
		if (RenderTarget == nullptr)
		{
			OutReason = TEXT("TextureRenderTarget2D is null.");
			return false;
		}

		RenderTarget->Modify();
		RenderTarget->SizeX = DesiredState.SizeX;
		RenderTarget->SizeY = DesiredState.SizeY;
		RenderTarget->ClearColor = DesiredState.ClearColor;
		RenderTarget->RenderTargetFormat = DesiredState.RenderTargetFormat;
		RenderTarget->TargetGamma = DesiredState.TargetGamma;
		RenderTarget->bSupportsUAV = DesiredState.bSupportsUAV;
		RenderTarget->bGPUSharedFlag = DesiredState.bGPUShared;
		RenderTarget->bAutoGenerateMips = DesiredState.bAutoGenerateMips;
		RenderTarget->AddressX = DesiredState.AddressX;
		RenderTarget->AddressY = DesiredState.AddressY;
		RenderTarget->MipsSamplerFilter = DesiredState.MipsSamplerFilter;
		RenderTarget->MipsAddressU = DesiredState.MipsAddressU;
		RenderTarget->MipsAddressV = DesiredState.MipsAddressV;
		RenderTarget->bForceLinearGamma = DesiredState.bForceLinearGamma;
		RenderTarget->SRGB = (DesiredState.RenderTargetFormat == RTF_RGBA8_SRGB);
		RenderTarget->UpdateResource();
		FlushRenderingCommands();
		RenderTarget->MarkPackageDirty();
		return true;
	}

	bool ExecutePatchInternal(
		const FAssetData& AssetData,
		UTextureRenderTarget2D* RenderTarget,
		const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
		bool bDryRun,
		const FString& RequestId,
		bool bAutoSave,
		FUnrealAssistantAssetPatchResult& OutResult)
	{
		OutResult = {};
		OutResult.RequestedOperationCount = PatchOperations.Num();

		FUnrealAssistantCommandError SnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, RenderTarget, OutResult.BeforeSnapshot, SnapshotError))
		{
			OutResult.Errors.Add(MoveTemp(SnapshotError));
			return false;
		}

		TArray<FUnrealAssistantTextureRenderTarget2DPatchStep> PatchSteps;
		if (!BuildPatchPlan(AssetData, OutResult.BeforeSnapshot, PatchOperations, PatchSteps, OutResult.Warnings, OutResult.Errors))
		{
			return false;
		}

		FDesiredTextureRenderTarget2DState DesiredState;
		FString PreviewReason;
		if (!TryGeneratePreviewSnapshot(OutResult.BeforeSnapshot, PatchSteps, OutResult.AfterPreviewSnapshot, DesiredState, PreviewReason))
		{
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), PreviewReason, AssetData.PackageName.ToString(), TEXT("preview")));
			return false;
		}

		TArray<FUnrealAssistantJsonPatchChange> DiffChanges;
		BuildDiffFromSnapshots(OutResult.BeforeSnapshot, OutResult.AfterPreviewSnapshot, PatchSteps, DiffChanges);
		OutResult.PlannedChangeCount = DiffChanges.Num();
		OutResult.PreviewDiff = UnrealAssistant::Patching::BuildDiffObject(DiffChanges);
		OutResult.CompileResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("TextureRenderTarget2D assets do not use Blueprint compile."));

		if (bDryRun)
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("Dry-run does not save TextureRenderTarget2D assets."));
			return true;
		}

		if (DiffChanges.IsEmpty())
		{
			OutResult.AfterSnapshot = UnrealAssistant::Patching::CloneJsonObject(OutResult.BeforeSnapshot);
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("No effective TextureRenderTarget2D changes were planned."));
			return true;
		}

		const FString TransactionTitle = FString::Printf(TEXT("UnrealAssistant:%s:%s"), *RequestId, *AssetData.PackageName.ToString());
		FScopedTransaction Transaction(FText::FromString(TransactionTitle));

		FString ApplyReason;
		if (!TryApplyDesiredState(RenderTarget, DesiredState, ApplyReason))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MakePatchError(TEXT("INTERNAL_ERROR"), ApplyReason, AssetData.PackageName.ToString(), TEXT("apply")));
			return false;
		}

		if (bAutoSave)
		{
			FUnrealAssistantCommandError SaveError;
			if (!UnrealAssistant::Patching::TrySaveAssetPackage(RenderTarget, TEXT("TextureRenderTarget2D"), OutResult.SaveResult, SaveError))
			{
				Transaction.Cancel();
				OutResult.Errors.Add(MoveTemp(SaveError));
				return false;
			}
		}
		else
		{
			OutResult.SaveResult = UnrealAssistant::Patching::MakeSkippedResult(TEXT("TextureRenderTarget2D auto-save is disabled in settings."));
		}

		FUnrealAssistantCommandError AfterSnapshotError;
		if (!UnrealAssistant::Patching::TryExportSnapshotJsonObject(AssetData, RenderTarget, OutResult.AfterSnapshot, AfterSnapshotError))
		{
			Transaction.Cancel();
			OutResult.Errors.Add(MoveTemp(AfterSnapshotError));
			return false;
		}

		if (!UnrealAssistant::Patching::AreJsonValuesEqual(
			MakeShared<FJsonValueObject>(OutResult.AfterPreviewSnapshot),
			MakeShared<FJsonValueObject>(OutResult.AfterSnapshot)))
		{
			OutResult.Warnings.Add(TEXT("Live TextureRenderTarget2D result differs from the dry-run preview snapshot after save."));
		}

		return true;
	}
}

bool FUnrealAssistantTextureRenderTarget2DWriter::ExecutePatch(
	const FAssetData& AssetData,
	UTextureRenderTarget2D* RenderTarget,
	const TArray<FUnrealAssistantPatchOperation>& PatchOperations,
	bool bDryRun,
	const FString& RequestId,
	bool bAutoCompile,
	bool bAutoSave,
	FUnrealAssistantAssetPatchResult& OutResult)
{
	(void)bAutoCompile;
	return ExecutePatchInternal(AssetData, RenderTarget, PatchOperations, bDryRun, RequestId, bAutoSave, OutResult);
}
