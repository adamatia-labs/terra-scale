// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/HUD.h"
#include "TerraTypes.h"
#include "TerraCreatureRoleInterface.h"
#include "TerraActors.generated.h"

class UStaticMeshComponent;
class UHierarchicalInstancedStaticMeshComponent;
class UBoxComponent;
class USphereComponent;
class UPointLightComponent;
class UPostProcessComponent;
class UCineCameraComponent;
class UTerraScaleManager;
class UTerraSurvivalComponent;

/**
 * Real-Scan Dynamic Ecology Specimen Actor (`ARCH_01`, `ARCH_02`, `ARCH_05`, Territorial Hazard & Vivarium Sanctuary):
 *   - Uses ONLY real imported `.glb` StaticMeshes from `/Game/TerraScale/Specimens/`.
 *   - `ARCH_01`: Zero-bone WPO wave pulsation via Custom Primitive Data.
 *   - `ARCH_02`: 6-Legged Alternating Tripod (`L1+R2+L3` / `R1+L2+R3`) Surface-Normal Raycast 2-Bone Analytic
 *     Law-of-Cosines Foot-IK reading `Socket_Leg_L1..R3` (`1:1 cm`).
 *   - `ARCH_05`: Botanical elastic deflection & spring recovery when brushed.
 *   - Implements `ITerraCreatureRoleInterface` (`Sanctuary` active + `Companion`/`Mount` Phase 2 hooks).
 */
UCLASS()
class TERRASCALE_API ATerraSpecimenActor : public AActor, public ITerraCreatureRoleInterface
{
	GENERATED_BODY()

public:
	ATerraSpecimenActor();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Specimen")
	TObjectPtr<UStaticMeshComponent> SpecimenMeshComponent;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Specimen")
	FName SpecimenId = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Specimen")
	FString Archetype = TEXT("ARCH_02_EXOSKELETON");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Specimen")
	ETerraHostilityClass HostilityClass = ETerraHostilityClass::PASSIVE;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Specimen")
	bool bExhibitingEurekaInteraction = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Specimen")
	float TerritorialAggroRadiusCm = 18.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Specimen")
	float TerritorialStrikeDamageHP = 22.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|FootIK")
	float MeasuredFootSlipRatio = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Evasion")
	bool bCurrentlyEvadingIntoCrevice = false;

	UFUNCTION(BlueprintCallable, Category = "TerraScale|Specimen")
	void InitializeFromSpecimenRecord(const FTerraSpecimenRecord& Record);

	/** Analytic 2-Bone Law-of-Cosines Foot-IK solver for `ARCH_02` 6-leg sockets (`L1..R3`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|FootIK")
	bool SolveTwoBoneAnalyticFootIK(
		const FVector& HipSocketWorldCm,
		const FVector& TargetFootWorldCm,
		const FVector& SurfaceNormal,
		float FemurLengthCm,
		float TibiaLengthCm,
		FVector& OutKneeWorldCm) const;

	/** Trigger `1.7 m` macro shadow/footstep retreat on exposed `MICRO_EVASIVE` creatures. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Evasion")
	bool TriggerMacroShadowVibrationEvasion(const FVector& MacroThreatWorldCm);

	// ~Begin ITerraCreatureRoleInterface
	virtual ECreatureRole GetCreatureRole() const override { return ActiveRole; }
	virtual void SetCreatureRole(ECreatureRole NewRole) override { ActiveRole = NewRole; }
	virtual FName GetBoundSpecimenId() const override { return SpecimenId; }
	virtual void AssignToVivariumSanctuary(const FVector& SanctuaryHabitatWorldLocation) override;
	virtual float GetSanctuaryEnergyYieldPerMinute() const override { return SanctuaryEnergyPerMin; }
	virtual bool CanEngageFieldCompanion() const override { return true; }
	virtual bool CanAcceptMicroMount(double RiderScaleFactorS) const override { return RiderScaleFactorS <= 0.05; }
	virtual FTransform GetMicroMountSocketWorldTransform() const override { return GetActorTransform(); }
	// ~End ITerraCreatureRoleInterface

private:
	ECreatureRole ActiveRole = ECreatureRole::Sanctuary;
	float SanctuaryEnergyPerMin = 12.0f;
	float GaitPhaseTimeSec = 0.0f;
	float AttackCooldownSec = 0.0f;
	FVector HomeAnchorWorldCm = FVector::ZeroVector;
};

/**
 * `PH_301` Karst Cave Stalactite `Socket_DripTip` `5~8 mm` Water Droplet & Crown Splash Physics Actor:
 *   - Forms a `6.0 mm` (`0.60 cm` diameter) pure water (`IOR 1.333`) droplet at `Socket_DripTip`,
 *     drips periodically onto karst stalagmite, bursts crown splash instances, and enforces `Notch 4`
 *     Weber-number surface tension (`e = 0.65` solid elastic bounce vs `Shift` dive liquid penetration).
 */
UCLASS()
class TERRASCALE_API ATerraWaterDropletActor : public AActor
{
	GENERATED_BODY()

public:
	ATerraWaterDropletActor();

	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Droplet")
	TObjectPtr<UStaticMeshComponent> DropletMeshComponent;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Droplet")
	float DropletDiameterMm = 6.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Droplet")
	FVector DripTipSpawnWorldCm = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Droplet")
	float FallDistanceCm = 38.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Droplet")
	int32 CrownSplashCycleCount = 0;
};

/**
 * `CR_01` Butterfly Instanced Vortex Swarm Actor (Single HISM Draw Call + Close-Range Tier Swap):
 */
UCLASS()
class TERRASCALE_API ATerraButterflySwarmActor : public AActor
{
	GENERATED_BODY()

public:
	ATerraButterflySwarmActor();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Swarm")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> SwarmHismComponent;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Swarm")
	int32 InstanceCount = 120;

	UFUNCTION(BlueprintCallable, Category = "TerraScale|Swarm")
	void PopulateSwarmInstances(int32 Count);

private:
	float SwarmTimeSec = 0.0f;
};

/**
 * Covered Micro-Dungeon Zone (`Notch 4` Bark Crevice / Haircap Moss Canopy / Karst Calcite Fracture):
 *   - Houses physical overhead ceiling slab blocking `Notch 4 -> Notch 1` giant-expansion cheat (`EC-01`).
 */
UCLASS()
class TERRASCALE_API ATerraMicroDungeonCeilingVolume : public AActor
{
	GENERATED_BODY()

public:
	ATerraMicroDungeonCeilingVolume();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|MicroDungeon")
	TObjectPtr<UStaticMeshComponent> OverheadCeilingSlabMesh;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|MicroDungeon")
	TObjectPtr<UBoxComponent> InteriorZoneBox;

	/** Interior vertical clearance in centimeters (default `2.2 cm` = `22 mm`, blocking `170 cm` Notch 1!). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|MicroDungeon")
	float InteriorClearanceHeightCm = 2.2f;
};

/**
 * `BM_07` Subterranean Karst Cave Occlusion & BBC Documentary Dark-Adaptation Zone:
 *   - Blocks exterior skylight leakage so `Mycena chlorophos` (`525 nm`) bioluminescence drives Lumen GI,
 *     applies natural dark-adaptation EV100 exposure shift, and flags `bInsideSubterraneanKarstCave` for `M` globe cutaway.
 */
UCLASS()
class TERRASCALE_API ATerraKarstCaveZoneVolume : public AActor
{
	GENERATED_BODY()

public:
	ATerraKarstCaveZoneVolume();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|KarstCave")
	TObjectPtr<UBoxComponent> CaveBoundsBox;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|KarstCave")
	TObjectPtr<UPostProcessComponent> DarkAdaptationPostProcess;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|KarstCave")
	TObjectPtr<UPointLightComponent> MycenaBiolumBounceLight;
};

/**
 * Base Vivarium Sanctuary Volume (`B` Key Eco-Facility Placement & Restored Fauna Habitat):
 */
UCLASS()
class TERRASCALE_API ATerraVivariumSanctuaryVolume : public AActor
{
	GENERATED_BODY()

public:
	ATerraVivariumSanctuaryVolume();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Vivarium")
	TObjectPtr<UBoxComponent> SanctuaryBoundsBox;
};

/**
 * 1st-Person Seamless Multi-Scale Explorer Character (`Small Earth v2.3`):
 *   - Zero weapon components; integrates `UTerraGravityMovementComponent`, `UCineCameraComponent`
 *     (`Laowa 24mm f/14 2x Macro Probe`), `UTerraScaleManager`, and `UTerraSurvivalComponent`.
 */
UCLASS()
class TERRASCALE_API ATerraExplorerCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	ATerraExplorerCharacter(const FObjectInitializer& ObjectInitializer);

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(class UInputComponent* PlayerInputComponent) override;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Camera")
	TObjectPtr<UCineCameraComponent> MacroProbeCineCamera;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Components")
	TObjectPtr<UTerraScaleManager> ScaleManager;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Components")
	TObjectPtr<UTerraSurvivalComponent> SurvivalComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|InputState")
	bool bAltKeyHeld = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|InputState")
	bool bShiftDiveHeld = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|InputState")
	bool bFocusedScanChargingLMB = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|InputState")
	float FocusedScanChargeSeconds = 0.0f;

	/** `Tab` 3-Tab Overlay (`0 = Closed`, `1 = Civilization Tech Tree`, `2 = Constellation Codex`, `3 = Biome Chronicle`). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|DiegeticUI")
	int32 ActiveKnowledgeOverlayTab = 0;

	/** Selected Vivarium Facility index (`0..3`) when `B` Sanctuary Builder is open. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|DiegeticUI")
	int32 SelectedVivariumFacilityIdx = 0;

	/** Brief diegetic scan/research settlement banner (`2.8s` fade). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|DiegeticUI")
	FString LastSettlementToast;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|DiegeticUI")
	float SettlementToastRemainingSec = 0.0f;

	/** Gimbal-lock-free local camera pitch (-85..+85 deg) relative to spherical / 360-adhesion surface horizon. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Camera")
	float LocalViewPitchDeg = 0.0f;

	/** Toggleable (`H` key) 1-line bottom Korean controls guide for effortless live playtesting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|DiegeticUI")
	bool bShowControlsHelpBar = true;

	/** Remaining seconds of `IOR 1.333` refractive water-droplet interior immersion after a `Notch 4` `Shift` dive. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|SurfaceTension")
	float InsideWaterDropletRemainingSec = 0.0f;

	float OrbitalCameraBlendAlpha = 0.0f;
	float DropletContactCooldownSec = 0.0f;

private:
	void MoveForward(float Value);
	void MoveRight(float Value);
	void LookYaw(float Value);
	void LookPitch(float Value);
	void OnAltPressed() { bAltKeyHeld = true; }
	void OnAltReleased() { bAltKeyHeld = false; }
	void OnShiftPressed();
	void OnShiftReleased();
	void OnMouseWheel(float WheelAxis);
	void OnRightMousePressed();
	void OnRightMouseReleased();
	void OnMiddleMousePressed();
	void OnLeftMousePressed();
	void OnLeftMouseReleased();
	void OnKeyMacroNotch1();
	void OnKeyNotch2();
	void OnKeyNotch3();
	void OnKeyMicroNotch4();
	void OnKeyOrbitalGlobeM();
	void OnKeyToggleViewfinderV();
	void OnKeyZoomInBracket();
	void OnKeyZoomOutBracket();
	void OnKeyInteractE();
	void OnKeyVivariumRestoreG();
	void OnKeyToggleTabOverlay();
	void OnKeyToggleVivariumB();
	void OnKeyToggleQualityF9();
	void OnKeyToggleHelpH() { bShowControlsHelpBar = !bShowControlsHelpBar; }
};

/**
 * Zero-HUD Diegetic Feedback & Lightweight `Tab`/`B` Overlay HUD (`0%` normal screen clutter):
 */
UCLASS()
class TERRASCALE_API ATerraDiegeticHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;
};

/**
 * Default TerraScale GameMode binding `ATerraExplorerCharacter` and `ATerraDiegeticHUD`:
 */
UCLASS()
class TERRASCALE_API ATerraGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ATerraGameMode();
};
