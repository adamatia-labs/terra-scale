// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TerraTypes.h"
#include "TerraScaleManager.generated.h"

class UCineCameraComponent;
class UTerraGravityMovementComponent;
class UTerraSurvivalComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnTerraScaleChangedSignature, ETerraScaleNotch, NewNotch, double, NewScaleFactorS, bool, bBlockedOrClamped);

/**
 * 4-Stage Ground Scale Manager, Laowa 24mm f/14 Macro Probe Optical Rig & Weber Surface-Tension Physics:
 *   - Smooth `0.45s` log-space interpolation across:
 *       * `Notch 1`: `1.70 m` (`S = 1.000000`, `X` key direct)
 *       * `Notch 2`: `18.0 cm` (`S = 0.105882`)
 *       * `Notch 3`: `3.5 cm` (`S = 0.020588`)
 *       * `Notch 4`: `7.0 mm` (`S = 0.004118`, `Z` key direct, 360-deg surface adhesion)
 *   - `M` Key Orbital Globe Mode (`+15,000 m`): elevates orbital camera without altering character scale `S`,
 *     activating subterranean upper-crust dissolve cutaway when inside Karst Cave (`BM_07`).
 *   - `EC-01` Giant-Expansion Cheat Physical & Combat Blocker:
 *       * Pre-checks target capsule clearance via upward `SphereSweep` so covered micro-dungeons
 *         (bark crevices, moss canopies, calcite fractures) clamp expansion at `0.0 m` penetration.
 *       * Blocks/cancels upward scale transition during hostile combat or upon taking damage while charging.
 *   - `Laowa 24mm f/14 2x Macro Probe` CineCamera physical sensor/aperture/DoF calibration & Near-Clip guard.
 */
UCLASS(ClassGroup = (TerraScale), meta = (BlueprintSpawnableComponent))
class TERRASCALE_API UTerraScaleManager : public UActorComponent
{
	GENERATED_BODY()

public:
	UTerraScaleManager();

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Scale")
	ETerraScaleNotch CurrentNotch = ETerraScaleNotch::Notch1_Macro_170cm;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Scale")
	ETerraScaleNotch TargetNotch = ETerraScaleNotch::Notch1_Macro_170cm;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Scale")
	double CurrentScaleFactorS = 1.0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Scale")
	double TargetScaleFactorS = 1.0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Scale")
	bool bIsTransitioningScale = false;

	/** Remaining seconds for the 1.5s diegetic scale-silhouette HUD indicator. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|DiegeticHUD")
	float DiegeticSilhouetteRemainingSec = 0.0f;

	/** True when `M` key `+15,000 m` Stratospheric Orbital Globe Camera mode is active. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OrbitalGlobe")
	bool bIsInOrbitalGlobeMode = false;

	/** True when player enters Orbital Globe mode from inside subterranean Karst Cave (`BM_07`). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OrbitalGlobe")
	bool bSubterraneanCrustCutawayActive = false;

	/** True when player is inside subterranean Karst Cave (`BM_07`) zone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|OrbitalGlobe")
	bool bInsideSubterraneanKarstCave = false;

	/** Last recorded penetration depth (meters) during `EC-01` ceiling clamp tests (must remain `0.0`). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|EC01")
	double LastExpansionPenetrationDepthMeters = 0.0;

	/** Reason string when an upward scale request was physically or tactically blocked. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|EC01")
	FString LastScaleBlockReason;

	UPROPERTY(BlueprintAssignable, Category = "TerraScale|Events")
	FOnTerraScaleChangedSignature OnScaleChanged;

	/** Request transition to a specific ground notch (`Notch 1..4`), enforcing `EC-01` ceiling & combat checks. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Scale")
	bool RequestScaleNotch(ETerraScaleNotch NewNotch, bool bInstantSnap = false);

	/** Step one notch up (`WheelUp`, towards Notch 1) or down (`WheelDown`, towards Notch 4) via `Alt + Wheel`. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Scale")
	bool StepScaleNotch(int32 WheelDirection);

	/** Direct shortcut `X` key -> `Notch 1 (1.70 m)`. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Scale")
	bool JumpToMacroNotch1() { return RequestScaleNotch(ETerraScaleNotch::Notch1_Macro_170cm, false); }

	/** Direct shortcut `Z` key -> `Notch 4 (7.0 mm)`. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Scale")
	bool JumpToMicroNotch4() { return RequestScaleNotch(ETerraScaleNotch::Notch4_Micro_7mm, false); }

	/** Toggle `M` key `+15,000 m` Stratospheric Orbital Globe Camera mode (character `S` stays unchanged!). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|OrbitalGlobe")
	bool ToggleOrbitalGlobeMode();

	/** Compute orbital globe camera world transform (`+15,000 m` above current spherical zenith). */
	UFUNCTION(BlueprintPure, Category = "TerraScale|OrbitalGlobe")
	FTransform ComputeOrbitalGlobeCameraTransform() const;

	/** Called by `UTerraSurvivalComponent` when damaged during an active upward expansion -> cancels cheat! */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EC01")
	void NotifyDamageTakenDuringTransition();

	/**
	 * `EC-01` Pre-expansion clearance solver:
	 * Returns maximum safe scale factor `<= DesiredScaleS` under overhead geometry (`PenetrationDepth == 0.0 m`).
	 * Also accepts an optional synthetic ceiling height override (cm) for headless deterministic unit tests.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EC01")
	double ComputeMaxClearanceScaleFactor(double DesiredScaleS, float SimulatedOverheadCeilingCm = -1.0f);

	/**
	 * Weber-Number (`We = rho * v^2 * d / sigma`) `5~8 mm` Water Droplet Surface-Tension Contact Solver:
	 *   - At `Notch 4 (7 mm)`: normal contact (`We < 10`) -> elastic bounce (`e = 0.65`);
	 *     `Shift` accelerated dive (`We >= 50`) -> pierces meniscus into `IOR 1.333` refractive water interior.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|SurfaceTension")
	FTerraWaterContactResult EvaluateWaterDropletContact(
		const FVector& IncomingVelocityCmPerSec,
		const FVector& DropletSurfaceNormal,
		float DropletDiameterMm = 6.0f,
		bool bShiftDiveActive = false) const;

	/** Calibrate `UCineCameraComponent` (`Laowa 24mm f/14 2x Macro Probe` at `Notch 3~4` + `1.0x~2.5x` zoom; physical DoF active in Viewfinder). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Optics")
	void UpdateCineCameraOptics(UCineCameraComponent* CineCamera, float OpticalZoomMultiplier, float FocusDistanceCm, bool bEnablePhysicalDoF = true) const;

	/** Current world-space eye height above the feet (meters), updating continuously during `0.45s` transitions. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|Scale")
	double GetCurrentEyeHeightMeters() const { return static_cast<double>(TerraConstants::MacroEyeHeightCm) * CurrentScaleFactorS * 0.01; }

	/** Compute stabilized camera Near Clip plane (cm) for current scale `S`. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|Optics")
	float ComputeStabilizedNearClipCm() const;

private:
	double TransitionStartScaleS = 1.0;
	float TransitionElapsedSec = 0.0f;

	void ApplyInstantScaleState(double NewScaleS);
};
