// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraGravityMovementComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "Components/CapsuleComponent.h"

UTerraGravityMovementComponent::UTerraGravityMovementComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	bMaintainHorizontalGroundVelocity = true;
	bUseFlatBaseForFloorChecks = false;
	PerchRadiusThreshold = 0.0f;
	MaxDepenetrationWithGeometry = 250.0f;
	MaxDepenetrationWithPawn = 120.0f;
	SetWalkableFloorAngle(89.0f);
	ApplyScaleKinematics(1.0, false);
}

FVector UTerraGravityMovementComponent::ComputeSphericalUpVector(const FVector& WorldLocationCm) const
{
	const FVector Radial = WorldLocationCm - PlanetCenterWorldCm;
	const double DistSq = Radial.SizeSquared();
	if (DistSq <= KINDA_SMALL_NUMBER)
	{
		// Safe pole fallback if evaluated exactly at planet center (0, 0, 0)
		return FVector::UpVector;
	}
	return Radial.GetSafeNormal();
}

FVector UTerraGravityMovementComponent::ComputeCentripetalGravityDirection(const FVector& WorldLocationCm) const
{
	return -ComputeSphericalUpVector(WorldLocationCm);
}

double UTerraGravityMovementComponent::ComputeSphericalAltitudeMeters(const FVector& WorldLocationCm) const
{
	const double RadialDistanceCm = FVector::Distance(WorldLocationCm, PlanetCenterWorldCm);
	return (RadialDistanceCm - TerraConstants::PlanetRadiusCm) * 0.01;
}

void UTerraGravityMovementComponent::ApplyScaleKinematics(double InScaleFactorS, bool bEnable360Adhesion)
{
	ActiveScaleFactorS = FMath::Clamp(InScaleFactorS, 0.001, 2.0);
	bSurfaceAdhesion360Enabled = bEnable360Adhesion;

	// Scale movement speed cleanly so 1.7m -> 18cm -> 3.5cm -> 7mm feels nimble & responsive at every scale
	const float BaseSpeedScale = FMath::Max(0.024f, static_cast<float>(FMath::Pow(ActiveScaleFactorS, 0.70)));
	const float BoostMul = bSprintOrDiveBoostActive ? 1.85f : 1.0f;
	MaxWalkSpeed = 520.0f * BaseSpeedScale * BoostMul;
	MaxAcceleration = FMath::Max(65.0f, 2200.0f * BaseSpeedScale * BoostMul);
	BrakingDecelerationWalking = FMath::Max(65.0f, 2048.0f * BaseSpeedScale);
	MaxStepHeight = FMath::Max(0.18f, 46.0f * static_cast<float>(ActiveScaleFactorS));
	JumpZVelocity = FMath::Max(18.0f, 420.0f * static_cast<float>(FMath::Pow(ActiveScaleFactorS, 0.48)));

	// Micro-scale terminal fall velocity (`V_t ~ sqrt(S)` with quadratic air-drag damping below 3.5cm):
	// At Notch 1 (S=1.0): ~53 m/s (5300 cm/s). At Notch 4 (S=0.004118): ~0.85 m/s (85 cm/s) -> completely harmless!
	if (ActiveScaleFactorS <= 0.025)
	{
		GravityScale = 0.38f;
		CurrentTerminalFallSpeedCmPerSec = static_cast<float>(85.0 * FMath::Sqrt(ActiveScaleFactorS / 0.004118));
		SetWalkableFloorAngle(bSurfaceAdhesion360Enabled ? 180.0f : 78.0f);
	}
	else
	{
		GravityScale = 1.0f;
		CurrentTerminalFallSpeedCmPerSec = static_cast<float>(5300.0 * FMath::Sqrt(ActiveScaleFactorS));
		SetWalkableFloorAngle(bSurfaceAdhesion360Enabled ? 180.0f : 60.0f);
	}
}

void UTerraGravityMovementComponent::SetSprintOrDiveBoost(bool bEnabled)
{
	if (bSprintOrDiveBoostActive != bEnabled)
	{
		bSprintOrDiveBoostActive = bEnabled;
		ApplyScaleKinematics(ActiveScaleFactorS, bSurfaceAdhesion360Enabled);
	}
}

void UTerraGravityMovementComponent::SetSurfaceAdhesionNormal(const FVector& InSurfaceNormal, bool bEnableOverride)
{
	bHasExplicitAdhesionNormal = bEnableOverride && !InSurfaceNormal.IsNearlyZero();
	if (bHasExplicitAdhesionNormal)
	{
		ExplicitAdhesionNormal = InSurfaceNormal.GetSafeNormal();
		bSurfaceAdhesion360Enabled = true;
		SetGravityDirection(-ExplicitAdhesionNormal);
	}
}

bool UTerraGravityMovementComponent::TraceLocalAdhesionSurfaceNormal(FVector& OutSurfaceNormal) const
{
	const AActor* Owner = GetOwner();
	const UWorld* World = GetWorld();
	if (!Owner || !World)
	{
		return false;
	}

	const FVector Start = Owner->GetActorLocation();
	const FVector CurrentDown = GetGravityDirection().IsNearlyZero()
		? ComputeCentripetalGravityDirection(Start)
		: GetGravityDirection();
	const float ProbeRadiusCm = FMath::Max(0.12f, static_cast<float>(14.0 * ActiveScaleFactorS));
	const float DownProbeDistCm = FMath::Max(1.6f, static_cast<float>(165.0 * ActiveScaleFactorS));

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TerraAdhesionTrace), true, Owner);

	// 1. Forward climbing probe: when walking toward a vertical tree trunk, root arch, boulder, or cave wall at Notch 4,
	// smoothly transition gravity onto the wall normal (`90 deg` -> `180 deg` ceiling adhesion)!
	const FVector PendingInput = GetLastInputVector();
	if (!PendingInput.IsNearlyZero(1e-3))
	{
		const FVector MoveDir = PendingInput.GetSafeNormal();
		const float ForwardProbeCm = FMath::Max(0.75f, static_cast<float>(62.0 * ActiveScaleFactorS));
		FHitResult WallHit;
		if (World->SweepSingleByChannel(
				WallHit,
				Start,
				Start + MoveDir * ForwardProbeCm,
				FQuat::Identity,
				ECC_Pawn,
				FCollisionShape::MakeSphere(ProbeRadiusCm),
				Params))
		{
			if (!WallHit.ImpactNormal.IsNearlyZero())
			{
				OutSurfaceNormal = WallHit.ImpactNormal.GetSafeNormal();
				return true;
			}
		}
	}

	// 2. Downward adhesion probe onto solid walkable geometry (`ECC_Pawn` ignores soft non-blocking fern cards)
	FHitResult FloorHit;
	if (World->SweepSingleByChannel(
			FloorHit,
			Start,
			Start + CurrentDown * DownProbeDistCm,
			FQuat::Identity,
			ECC_Pawn,
			FCollisionShape::MakeSphere(ProbeRadiusCm),
			Params))
	{
		if (!FloorHit.ImpactNormal.IsNearlyZero())
		{
			OutSurfaceNormal = FloorHit.ImpactNormal.GetSafeNormal();
			return true;
		}
	}
	return false;
}

bool UTerraGravityMovementComponent::EvaluateDynamicOriginRebasing(const FVector& ReferenceWorldLocationCm, bool bForceRebase)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	// Only update micro reference origin during micro/amphibian traversal (`Notch 3~4`) or when explicitly forced in tests
	if (!bForceRebase && ActiveScaleFactorS > 0.03)
	{
		return false;
	}

	if (!bForceRebase && FVector::Distance(ReferenceWorldLocationCm, LocalMicroReferenceOriginCm) < TerraConstants::MicroOriginRebaseThresholdCm)
	{
		return false;
	}

	// UE 5.9 Large World Coordinates (LWC 64-bit double FVector + camera-relative FDFVector3 GPU tiles) provide 1.1e-12 m
	// precision natively at R = 10 km without legacy UE4 `UWorld::SetNewWorldOrigin` (which triggers `GPUScene.cpp:699`
	// stale GPU light ensures when called mid-tick with Movable PointLights!). Anchor local double-precision micro frame cleanly:
	LocalMicroReferenceOriginCm = ReferenceWorldLocationCm;
	++OriginRebaseCount;
	return true;
}

bool UTerraGravityMovementComponent::IsFallImpactHarmlessAtCurrentScale(float ImpactSpeedCmPerSec) const
{
	// Below Notch 3 (<= 3.5 cm), exoskeleton/suit Reynolds drag keeps terminal velocity far below injury threshold
	if (ActiveScaleFactorS <= 0.025)
	{
		return true;
	}
	const float SafeSpeedThreshold = 1400.0f * static_cast<float>(FMath::Sqrt(ActiveScaleFactorS));
	return FMath::Abs(ImpactSpeedCmPerSec) <= SafeSpeedThreshold;
}

void UTerraGravityMovementComponent::AlignOwnerUpQuaternion(float DeltaTime, float InterpSpeed)
{
	AActor* Owner = GetOwner();
	if (!Owner)
	{
		return;
	}

	const FVector DesiredUp = -GetGravityDirection();
	if (DesiredUp.IsNearlyZero())
	{
		return;
	}

	const FQuat CurrentQuat = Owner->GetActorQuat();
	const FVector CurrentUp = CurrentQuat.GetUpVector();
	const FQuat DeltaQuat = FQuat::FindBetweenNormals(CurrentUp, DesiredUp);
	const FQuat TargetQuat = (DeltaQuat * CurrentQuat).GetNormalized();

	const FQuat SmoothedQuat = (DeltaTime > 0.0f && InterpSpeed > 0.0f)
		? FQuat::Slerp(CurrentQuat, TargetQuat, FMath::Clamp(DeltaTime * InterpSpeed, 0.0f, 1.0f)).GetNormalized()
		: TargetQuat;

	Owner->SetActorRotation(SmoothedQuat);
}

void UTerraGravityMovementComponent::TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	if (AActor* Owner = GetOwner())
	{
		FVector DesiredGravityDir = ComputeCentripetalGravityDirection(Owner->GetActorLocation());

		if (bSurfaceAdhesion360Enabled)
		{
			if (bHasExplicitAdhesionNormal)
			{
				DesiredGravityDir = -ExplicitAdhesionNormal;
			}
			else
			{
				FVector TracedNormal;
				if (TraceLocalAdhesionSurfaceNormal(TracedNormal))
				{
					DesiredGravityDir = -TracedNormal;
				}
			}
		}

		SetGravityDirection(DesiredGravityDir);

		// Clamp falling component along gravity direction to micro terminal velocity
		const double DownSpeed = Velocity.Dot(DesiredGravityDir);
		if (DownSpeed > CurrentTerminalFallSpeedCmPerSec)
		{
			const FVector LateralVel = ProjectToGravityFloor(Velocity);
			Velocity = LateralVel + DesiredGravityDir * CurrentTerminalFallSpeedCmPerSec;
		}

		AlignOwnerUpQuaternion(DeltaTime, bSurfaceAdhesion360Enabled ? 22.0f : 12.0f);
		EvaluateDynamicOriginRebasing(Owner->GetActorLocation(), false);
	}

	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
}
