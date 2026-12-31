// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "TerraTypes.h"
#include "TerraGravityMovementComponent.generated.h"

/**
 * Spherical Planet Centripetal Gravity & 360-Degree Surface Adhesion Movement Component:
 *   - Planet center `(0, 0, 0)`, sea-level radius `R = 10,000.0 m` (`1,000,000.0 cm`).
 *   - Uses native UE 5.8/5.9 `UCharacterMovementComponent::SetGravityDirection` + gimbal-lock-free
 *     quaternion alignment (`FQuat::FindBetweenNormals`).
 *   - Supports `Notch 4 (7 mm)` (and Frog Wet Adhesion module) 360-degree surface-normal adhesion
 *     walking across vertical (`90 deg`) stems/walls and inverted (`180 deg`) cave ceilings.
 *   - Scales walk speed, step height, effective gravity, and terminal fall velocity (`0` micro fall damage),
 *     plus dynamic world origin rebasing (`UWorld::SetNewWorldOrigin`) for sub-millimeter precision.
 */
UCLASS(ClassGroup = (TerraScale), meta = (BlueprintSpawnableComponent))
class TERRASCALE_API UTerraGravityMovementComponent : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	UTerraGravityMovementComponent();

	virtual void TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Planet center in world space (adjusted automatically whenever `SetNewWorldOrigin` shifts coordinates). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|SphericalGravity")
	FVector PlanetCenterWorldCm = FVector::ZeroVector;

	/** Enables 360-degree surface-normal adhesion walking (`Notch 4: 7mm` or `FrogWetAdhesionPads` module). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|SurfaceAdhesion")
	bool bSurfaceAdhesion360Enabled = false;

	/** Current active scale factor `S` (`1.0` at Notch 1 down to `0.004118` at Notch 4). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|ScaleKinematics")
	double ActiveScaleFactorS = 1.0;

	/** Scaled terminal fall speed (cm/s); prevents fall damage at micro scales due to air-viscosity drag. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|ScaleKinematics")
	float CurrentTerminalFallSpeedCmPerSec = 5300.0f;

	/** Count of dynamic LWC micro-reference origin updates executed during micro-scale traversal. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OriginRebasing")
	int32 OriginRebaseCount = 0;

	/** High-precision LWC local micro-reference origin (updated without destructive mid-tick SetNewWorldOrigin). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OriginRebasing")
	FVector LocalMicroReferenceOriginCm = FVector::ZeroVector;

	/** True when Shift sprint / micro surface-tension dive boost is held. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|ScaleKinematics")
	bool bSprintOrDiveBoostActive = false;

	/** Compute radial outward normal (`Up`) from `PlanetCenterWorldCm` to `WorldLocationCm` (gimbal-lock free). */
	UFUNCTION(BlueprintPure, Category = "TerraScale|SphericalGravity")
	FVector ComputeSphericalUpVector(const FVector& WorldLocationCm) const;

	/** Compute centripetal gravity direction (`-Up`) at `WorldLocationCm`. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|SphericalGravity")
	FVector ComputeCentripetalGravityDirection(const FVector& WorldLocationCm) const;

	/** Compute altitude in meters relative to `R = 10,000.0 m` sea-level sphere. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|SphericalGravity")
	double ComputeSphericalAltitudeMeters(const FVector& WorldLocationCm) const;

	/** Apply scale-coupled movement speed, step height, gravity scale, and micro Reynolds terminal velocity. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|ScaleKinematics")
	void ApplyScaleKinematics(double InScaleFactorS, bool bEnable360Adhesion);

	/** Toggle Shift sprint / micro water-droplet dive velocity boost (`1.85x`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|ScaleKinematics")
	void SetSprintOrDiveBoost(bool bEnabled);

	/** Override adhesion surface normal directly (used by stem/ceiling walkers and deterministic tests). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|SurfaceAdhesion")
	void SetSurfaceAdhesionNormal(const FVector& InSurfaceNormal, bool bEnableOverride);

	/** Evaluate and execute `UWorld::SetNewWorldOrigin` when micro-scale distance exceeds threshold. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|OriginRebasing")
	bool EvaluateDynamicOriginRebasing(const FVector& ReferenceWorldLocationCm, bool bForceRebase = false);

	/** Returns true if a fall impact speed causes zero structural damage at current scale `S`. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|ScaleKinematics")
	bool IsFallImpactHarmlessAtCurrentScale(float ImpactSpeedCmPerSec) const;

	/** Align owning actor rotation via shortest-arc quaternion so local `+Z` matches `-GetGravityDirection()`. */
	void AlignOwnerUpQuaternion(float DeltaTime, float InterpSpeed = 14.0f);

private:
	bool bHasExplicitAdhesionNormal = false;
	FVector ExplicitAdhesionNormal = FVector::UpVector;

	bool TraceLocalAdhesionSurfaceNormal(FVector& OutSurfaceNormal) const;
};
