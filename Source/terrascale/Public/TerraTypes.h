// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "TerraTypes.generated.h"

namespace TerraConstants
{
	/** Small Earth spherical sea-level radius: R = 10.0 km = 10,000.0 m = 1,000,000.0 cm. Planet center is (0, 0, 0). */
	inline constexpr double PlanetRadiusMeters = 10000.0;
	inline constexpr double PlanetRadiusCm = PlanetRadiusMeters * 100.0;

	/** Stratospheric Orbital Globe Camera mode (`M` key): +15.0 km above sea level. */
	inline constexpr double OrbitalGlobeAltitudeMeters = 15000.0;
	inline constexpr double OrbitalGlobeAltitudeCm = OrbitalGlobeAltitudeMeters * 100.0;

	/** Notch 1 macro human baseline capsule & eye geometry (1 UU = 1 cm). */
	inline constexpr float MacroEyeHeightCm = 170.0f;
	inline constexpr float MacroCapsuleHalfHeightCm = 85.0f;
	inline constexpr float MacroCapsuleRadiusCm = 35.0f;

	/** Smooth scale notch snap duration (`Alt + MouseWheel`, `X`, `Z`): 0.45 seconds. */
	inline constexpr float ScaleTransitionDurationSec = 0.45f;

	/** Pure water physical constants at 20 C for Weber-number (`We = rho * v^2 * d / sigma`) surface-tension physics. */
	inline constexpr double PureWaterDensityKgPerM3 = 1000.0;
	inline constexpr double PureWaterSurfaceTensionNPerM = 0.0728;
	inline constexpr float PureWaterIOR = 1.333f;
	inline constexpr float WaterDropletElasticRestitution = 0.65f;
	inline constexpr double WeberElasticBounceMax = 10.0;
	inline constexpr double WeberShiftDivePierceMin = 50.0;

	/** Physical material reference constants (Calcite birefringence, Mycena 525nm bioluminescence). */
	inline constexpr float CalciteOrdinaryIOR = 1.658f;
	inline constexpr float CalciteExtraordinaryIOR = 1.486f;
	inline constexpr float MycenaBiolumPeakWavelengthNm = 525.0f;

	/** Optical viewfinder & focused scan timings. */
	inline constexpr float OpticalConeHalfAngleDeg = 2.5f;
	inline constexpr float OpticalZoomMin = 1.0f;
	inline constexpr float OpticalZoomMax = 2.5f;
	inline constexpr float DocumentaryCaptionDwellSec = 1.0f;
	inline constexpr float FocusedScanDurationSec = 1.2f;

	/** Micro-scale dynamic origin rebasing threshold (cm) to preserve sub-millimeter precision. */
	inline constexpr double MicroOriginRebaseThresholdCm = 25000.0; // 250 m

	/** Canonical save schema version string. */
	inline constexpr const TCHAR* SaveSchemaVersion = TEXT("v2.3.0-SmallEarth-TechVivarium");
}

/** Unified 4-Stage Ground Scale Notches (`Notch 1: 1.7m` .. `Notch 4: 7mm`). */
UENUM(BlueprintType)
enum class ETerraScaleNotch : uint8
{
	Notch1_Macro_170cm = 0 UMETA(DisplayName = "Notch 1 (1.70 m Macro Human)"),
	Notch2_Meso_18cm = 1 UMETA(DisplayName = "Notch 2 (18.0 cm Butterfly / Waterlily)"),
	Notch3_Amphibian_35mm = 2 UMETA(DisplayName = "Notch 3 (3.5 cm Frog / Biolum Fungi / Crystal)"),
	Notch4_Micro_7mm = 3 UMETA(DisplayName = "Notch 4 (7.0 mm Ant / Moss / 6mm Droplet)")
};

/** Non-destructive viewport scalability preset (`terra.Quality Cine` vs `terra.Quality Dev`). */
UENUM(BlueprintType)
enum class ETerraQualityPreset : uint8
{
	Cine = 0 UMETA(DisplayName = "Cine (Master Documentary Fidelity)"),
	Dev = 1 UMETA(DisplayName = "Dev (Apple Silicon Unified Memory Viewport)")
};

/** Universal Specimen Domains matching `specimen_manifest.json` (`v2.2.0` / `v2.3.0`). */
UENUM(BlueprintType)
enum class ETerraSpecimenDomain : uint8
{
	FAUNA = 0,
	FLORA = 1,
	FUNGI = 2,
	MINERAL_ROCK = 3
};

/** Non-combat ecological behavior & hazard classification (`v2.3.0`). */
UENUM(BlueprintType)
enum class ETerraHostilityClass : uint8
{
	PASSIVE = 0,
	MICRO_EVASIVE = 1,
	TERRITORIAL_DEFENSIVE = 2,
	ACTIVE_HAZARD = 3
};

/** 7 Biomimetic Explorer Suit Slots (Slot 7 dedicated to non-lethal survival/evasion). */
UENUM(BlueprintType)
enum class ETerraSuitSlot : uint8
{
	Slot1_SurfaceAdhesion = 0,
	Slot2_HydroBuoyancy = 1,
	Slot3_OpticsAndBiolum = 2,
	Slot4_AerialGlider = 3,
	Slot5_MineralCarapace = 4,
	Slot6_MicroVibrationSense = 5,
	Slot7_NonLethalDefenseEvasion = 6
};

/** Unlockable biomimetic suit modules from the WS_01 Civilization Tech Tree. */
UENUM(BlueprintType)
enum class ETerraSuitModuleId : uint8
{
	None = 0,
	FrogWetAdhesionPads = 1,
	WaterlilyBuoyancyBladder = 2,
	MycenaBiolumLantern = 3,
	CalcitePrismOptics = 4,
	OpticalCamouflageCloak = 5,
	SurfaceTensionElasticShield = 6,
	LadybugPheromoneDecoy = 7,
	ButterflyScaleGliderWings = 8
};

/** Civilization-style Research Tech Node FSM (`Locked -> Unlocked -> EurekaBoosted -> Researched`). */
UENUM(BlueprintType)
enum class ETerraTechNodeState : uint8
{
	Locked = 0,
	Unlocked = 1,
	EurekaBoosted = 2,
	Researched = 3
};

/** Creature deployment role (`Sanctuary` Phase 1 MVP; `Companion` & `Mount` Phase 2 reserved hooks). */
UENUM(BlueprintType)
enum class ECreatureRole : uint8
{
	Sanctuary = 0 UMETA(DisplayName = "Sanctuary (Vivarium Habitat & Passive Bio-Energy)"),
	Companion = 1 UMETA(DisplayName = "Companion (Phase 2 Field Aggro Distraction)"),
	Mount = 2 UMETA(DisplayName = "Mount (Phase 2 Field Micro/Meso Traversal)")
};

/** Outcome of `Notch 4` contact with a `5~8 mm` karst water droplet (`Weber Number` evaluation). */
UENUM(BlueprintType)
enum class ETerraWaterContactOutcome : uint8
{
	NoContact = 0,
	ElasticSurfaceBounce = 1,
	PierceIntoRefractiveInterior = 2
};

/** Vivarium base facility types unlocked via tech blueprints and built with `B` key. */
UENUM(BlueprintType)
enum class ETerraVivariumFacilityType : uint8
{
	DewRecoveryPod = 0 UMETA(DisplayName = "Moss Dew Condensation HP Recovery Pod"),
	CalciteEnergyCondenser = 1 UMETA(DisplayName = "Calcite Bio-Energy Condenser & Amplifier"),
	MicroClimateCore = 2 UMETA(DisplayName = "Karst-Forest Micro-Climate Protection Core"),
	MineralPanoramaDome = 3 UMETA(DisplayName = "Basalt & Calcite Prism Panorama Dome")
};

struct TERRASCALE_API FTerraScaleMath
{
	static constexpr int32 NotchToManifestNumber(ETerraScaleNotch Notch)
	{
		return static_cast<int32>(Notch) + 1; // 1..4
	}

	static constexpr ETerraScaleNotch ManifestNumberToNotch(int32 ManifestNotch)
	{
		const int32 Clamped = (ManifestNotch < 1) ? 1 : ((ManifestNotch > 4) ? 4 : ManifestNotch);
		return static_cast<ETerraScaleNotch>(Clamped - 1);
	}

	static constexpr double GetNotchEyeHeightMeters(ETerraScaleNotch Notch)
	{
		switch (Notch)
		{
		case ETerraScaleNotch::Notch1_Macro_170cm: return 1.700;
		case ETerraScaleNotch::Notch2_Meso_18cm: return 0.180;
		case ETerraScaleNotch::Notch3_Amphibian_35mm: return 0.035;
		case ETerraScaleNotch::Notch4_Micro_7mm: return 0.007;
		default: return 1.700;
		}
	}

	static constexpr double GetNotchScaleFactorS(ETerraScaleNotch Notch)
	{
		switch (Notch)
		{
		case ETerraScaleNotch::Notch1_Macro_170cm: return 1.000000;
		case ETerraScaleNotch::Notch2_Meso_18cm: return 0.105882;
		case ETerraScaleNotch::Notch3_Amphibian_35mm: return 0.020588;
		case ETerraScaleNotch::Notch4_Micro_7mm: return 0.004118;
		default: return 1.000000;
		}
	}

	static ETerraScaleNotch NearestNotchFromScaleFactor(double ScaleFactorS)
	{
		const double SafeS = FMath::Max(ScaleFactorS, 1e-5);
		const double LogS = FMath::Loge(SafeS);
		ETerraScaleNotch Best = ETerraScaleNotch::Notch1_Macro_170cm;
		double BestDist = TNumericLimits<double>::Max();
		for (int32 i = 0; i < 4; ++i)
		{
			const ETerraScaleNotch Candidate = static_cast<ETerraScaleNotch>(i);
			const double Diff = FMath::Abs(FMath::Loge(GetNotchScaleFactorS(Candidate)) - LogS);
			if (Diff < BestDist)
			{
				BestDist = Diff;
				Best = Candidate;
			}
		}
		return Best;
	}
};

/** Unified Specimen Manifest Record (`v2.2.0` core fields + `v2.3.0` gameplay extension defaults). */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraSpecimenRecord
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FName SpecimenId = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FName CreatureOrAssetCode = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FName MvpBiomeId = TEXT("BM_01_TEMPERATE_FOREST");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	ETerraSpecimenDomain Domain = ETerraSpecimenDomain::FAUNA;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FString Archetype = TEXT("STATIC_NANITE_SPECIMEN");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FString ScientificName;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FString CommonNameKR;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FString CommonNameEN;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen")
	FString ChemicalFormula;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Physical")
	double TargetExtentMeters = 0.10;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Physical")
	bool bTagStalactiteDripTip = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Optical")
	int32 OptimalNotchMin = 1;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Optical")
	int32 OptimalNotchMax = 4;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Optical")
	float RecommendedOpticalZoom = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Optical")
	int32 FocusPriorityTier = 3;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Optical")
	bool bSilenceAfterDiscovery = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	FName UnlocksHousingMaterial = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	ETerraHostilityClass HostilityClass = ETerraHostilityClass::PASSIVE;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	float BaseBioEnergyReward = 15.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	float HazardProximityBonusEnergy = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	float TerritorialDamageHP = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	float VivariumPassiveEnergyPerMinute = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	FName EurekaInteractionTag = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Gameplay")
	TArray<FName> UnlocksTechNodeIds;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Asset")
	FString Ue5MeshPackagePath;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Asset")
	FString Ue5GlbSha256;

	/** Direct 1 UU = 1 cm socket locations from manifest (`DO NOT multiply by 100`). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Specimen|Asset")
	TMap<FName, FVector> SocketsCmDirect;
};

/** Result of a Weber-number water droplet surface-tension evaluation at `Notch 4 (7 mm)`. */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraWaterContactResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "SurfaceTension")
	ETerraWaterContactOutcome Outcome = ETerraWaterContactOutcome::NoContact;

	UPROPERTY(BlueprintReadOnly, Category = "SurfaceTension")
	double WeberNumber = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "SurfaceTension")
	FVector PostContactVelocityCmPerSec = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "SurfaceTension")
	float ActiveMediumIOR = 1.0f;
};
