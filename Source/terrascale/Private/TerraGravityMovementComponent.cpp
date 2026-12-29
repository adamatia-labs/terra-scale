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

	// Scale movement speed cleanly so 7mm ant traversal feels brisk locally without teleporting meters/sec
	const float SpeedScale = FMath::Max(0.018f, static_cast<float>(FMath::Pow(ActiveScaleFactorS, 0.78)));
	MaxWalkSpeed = 520.0f * SpeedScale;
	MaxStepHeight = FMath::Max(0.12f, 45.0f * static_cast<float>(ActiveScaleFactorS));
	JumpZVelocity = 420.0f * static_cast<float>(FMath::Sqrt(ActiveScaleFactorS));

	// Micro-scale terminal fall velocity (`V_t ~ sqrt(S)` with quadratic air-drag damping below 3.5cm):
	// At Notch 1 (S=1.0): ~53 m/s (5300 cm/s). At Notch 4 (S=0.004118): ~0.85 m/s (85 cm/s) -> completely harmless!
	if (ActiveScaleFactorS <= 0.025)
	{
		GravityScale = 0.38f;
		CurrentTerminalFallSpeedCmPerSec = static_cast<float>(85.0 * FMath::Sqrt(ActiveScaleFactorS / 0.004118));
		SetWalkableFloorAngle(bSurfaceAdhesion360Enabled ? 180.0f : 75.0f);
	}
	else
	{
		GravityScale = 1.0f;
		CurrentTerminalFallSpeedCmPerSec = static_cast<float>(5300.0 * FMath::Sqrt(ActiveScaleFactorS));
		SetWalkableFloorAngle(bSurfaceAdhesion360Enabled ? 180.0f : 55.0f);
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
	const float ProbeDistCm = FMath::Max(2.5f, static_cast<float>(220.0 * ActiveScaleFactorS));

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TerraAdhesionTrace), false, Owner);
	FHitResult Hit;
	if (World->SweepSingleByChannel(
			Hit,
			Start,
			Start + CurrentDown * ProbeDistCm,
			FQuat::Identity,
			ECC_Visibility,
			FCollisionShape::MakeSphere(FMath::Max(0.2f, static_cast<float>(18.0 * ActiveScaleFactorS))),
			Params))
	{
		if (!Hit.ImpactNormal.IsNearlyZero())
		{
			OutSurfaceNormal = Hit.ImpactNormal.GetSafeNormal();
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

	// Only rebase during micro/amphibian traversal (`Notch 3~4`) or when explicitly forced in tests
	if (!bForceRebase && ActiveScaleFactorS > 0.03)
	{
		return false;
	}

	if (!bForceRebase && ReferenceWorldLocationCm.Size() < TerraConstants::MicroOriginRebaseThresholdCm)
	{
		return false;
	}

	const FIntVector CurrentOrigin = World->OriginLocation;
	const FIntVector DeltaInt(
		FMath::RoundToInt(ReferenceWorldLocationCm.X),
		FMath::RoundToInt(ReferenceWorldLocationCm.Y),
		FMath::RoundToInt(ReferenceWorldLocationCm.Z));

	if (DeltaInt.IsZero() && !bForceRebase)
	{
		return false;
	}

	const FIntVector NewOrigin = CurrentOrigin + DeltaInt;
	if (World->SetNewWorldOrigin(NewOrigin))
	{
		// Shift cached planet center by `-DeltaInt` so spherical gravity vector remains invariant!
		PlanetCenterWorldCm -= FVector(DeltaInt);
		++OriginRebaseCount;
		return true;
	}
	return false;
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
