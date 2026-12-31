// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraScaleManager.h"
#include "TerraGravityMovementComponent.h"
#include "TerraSurvivalComponent.h"
#include "CineCameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"

UTerraScaleManager::UTerraScaleManager()
{
	PrimaryComponentTick.bCanEverTick = true;
}

void UTerraScaleManager::BeginPlay()
{
	Super::BeginPlay();
	ApplyInstantScaleState(FTerraScaleMath::GetNotchScaleFactorS(CurrentNotch));
}

double UTerraScaleManager::ComputeMaxClearanceScaleFactor(double DesiredScaleS, float SimulatedOverheadCeilingCm)
{
	LastExpansionPenetrationDepthMeters = 0.0;

	if (DesiredScaleS <= CurrentScaleFactorS)
	{
		return DesiredScaleS;
	}

	// Optional deterministic ceiling height (cm) for narrow-crevice regression testing (`EC-01`)
	if (SimulatedOverheadCeilingCm > 0.0f)
	{
		const double RequiredHeightCm = static_cast<double>(TerraConstants::MacroEyeHeightCm) * DesiredScaleS;
		if (RequiredHeightCm > static_cast<double>(SimulatedOverheadCeilingCm))
		{
			const double SafeMarginCm = 0.002; // 0.02 mm zero-penetration safety skin
			const double ClampedS = FMath::Max(
				CurrentScaleFactorS,
				(static_cast<double>(SimulatedOverheadCeilingCm) - SafeMarginCm) / static_cast<double>(TerraConstants::MacroEyeHeightCm));
			const double ResultingHeightCm = static_cast<double>(TerraConstants::MacroEyeHeightCm) * ClampedS;
			LastExpansionPenetrationDepthMeters = FMath::Max(0.0, (ResultingHeightCm - SimulatedOverheadCeilingCm) * 0.01);
			return ClampedS;
		}
		return DesiredScaleS;
	}

	const AActor* Owner = GetOwner();
	const UWorld* World = GetWorld();
	if (!Owner || !World)
	{
		return DesiredScaleS;
	}

	FVector UpDir = FVector::UpVector;
	if (const UTerraGravityMovementComponent* GravMove = Owner->FindComponentByClass<UTerraGravityMovementComponent>())
	{
		UpDir = -GravMove->GetGravityDirection();
		if (UpDir.IsNearlyZero())
		{
			UpDir = GravMove->ComputeSphericalUpVector(Owner->GetActorLocation());
		}
	}

	float CurrentHalfHeightCm = static_cast<float>(TerraConstants::MacroCapsuleHalfHeightCm * CurrentScaleFactorS);
	if (const ACharacter* CharOwner = Cast<ACharacter>(Owner))
	{
		if (const UCapsuleComponent* Cap = CharOwner->GetCapsuleComponent())
		{
			CurrentHalfHeightCm = Cap->GetUnscaledCapsuleHalfHeight();
		}
	}
	const FVector FeetLocationCm = Owner->GetActorLocation() - UpDir * CurrentHalfHeightCm;

	const float DesiredFullHeightCm = static_cast<float>(TerraConstants::MacroEyeHeightCm * DesiredScaleS);
	// Start the upward ceiling sweep on ECC_Pawn with a current-scale micro-probe sphere right above the feet so
	// solid bark/stone ceilings clamp expansion (`EC-01`) while soft non-blocking fern leaves never false-block!
	const float ProbeRadiusCm = FMath::Max(0.14f, static_cast<float>(TerraConstants::MacroCapsuleRadiusCm * CurrentScaleFactorS * 0.72));
	const FVector SweepStart = FeetLocationCm + UpDir * (ProbeRadiusCm + 0.12f);
	const FVector SweepEnd = FeetLocationCm + UpDir * FMath::Max(ProbeRadiusCm + 0.20f, DesiredFullHeightCm - ProbeRadiusCm);

	FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(TerraEC01ExpansionSweep), true, Owner);

	FHitResult Hit;
	if (World->SweepSingleByChannel(
			Hit,
			SweepStart,
			SweepEnd,
			FQuat::Identity,
			ECC_Pawn,
			FCollisionShape::MakeSphere(ProbeRadiusCm),
			QueryParams))
	{
		const FVector CeilingContact = Hit.ImpactPoint.IsNearlyZero() ? (Hit.Location + UpDir * ProbeRadiusCm) : Hit.ImpactPoint;
		const double AvailableCeilingCm = FMath::Max(
			static_cast<double>(CurrentHalfHeightCm * 2.0f),
			static_cast<double>((CeilingContact - FeetLocationCm).Dot(UpDir) - 0.05));
		const double SafeClampedS = FMath::Clamp(
			AvailableCeilingCm / static_cast<double>(TerraConstants::MacroEyeHeightCm),
			CurrentScaleFactorS,
			DesiredScaleS);
		LastExpansionPenetrationDepthMeters = 0.0;
		return SafeClampedS;
	}

	return DesiredScaleS;
}

bool UTerraScaleManager::RequestScaleNotch(ETerraScaleNotch NewNotch, bool bInstantSnap)
{
	// Exit orbital globe overview automatically when player adjusts ground scale notch
	if (bIsInOrbitalGlobeMode)
	{
		bIsInOrbitalGlobeMode = false;
		bSubterraneanCrustCutawayActive = false;
	}

	const double DesiredS = FTerraScaleMath::GetNotchScaleFactorS(NewNotch);
	const bool bExpandingUpward = DesiredS > CurrentScaleFactorS + 1e-6;
	LastScaleBlockReason.Empty();

	if (bExpandingUpward)
	{
		if (const AActor* Owner = GetOwner())
		{
			if (const UTerraSurvivalComponent* Survival = Owner->FindComponentByClass<UTerraSurvivalComponent>())
			{
				if (!Survival->CanExpandScaleNow(LastScaleBlockReason))
				{
					OnScaleChanged.Broadcast(CurrentNotch, CurrentScaleFactorS, true);
					return false;
				}
			}
		}

		const double MaxSafeS = ComputeMaxClearanceScaleFactor(DesiredS, -1.0f);
		if (MaxSafeS < DesiredS * 0.96)
		{
			LastScaleBlockReason = TEXT("EC01_OVERHEAD_MICRO_DUNGEON_CEILING_BLOCKED");
			// Clamp smoothly at maximum zero-penetration clearance without piercing ceiling
			TransitionStartScaleS = CurrentScaleFactorS;
			TargetScaleFactorS = MaxSafeS;
			TargetNotch = FTerraScaleMath::NearestNotchFromScaleFactor(MaxSafeS);
			TransitionElapsedSec = 0.0f;
			bIsTransitioningScale = !bInstantSnap && (FMath::Abs(TargetScaleFactorS - CurrentScaleFactorS) > 1e-6);
			DiegeticSilhouetteRemainingSec = 1.5f;
			if (bInstantSnap)
			{
				ApplyInstantScaleState(TargetScaleFactorS);
			}
			OnScaleChanged.Broadcast(TargetNotch, TargetScaleFactorS, true);
			return false;
		}
	}

	TargetNotch = NewNotch;
	TransitionStartScaleS = CurrentScaleFactorS;
	TargetScaleFactorS = DesiredS;
	TransitionElapsedSec = 0.0f;
	DiegeticSilhouetteRemainingSec = 1.5f;

	if (bInstantSnap || FMath::IsNearlyEqual(CurrentScaleFactorS, TargetScaleFactorS, 1e-6))
	{
		bIsTransitioningScale = false;
		ApplyInstantScaleState(TargetScaleFactorS);
	}
	else
	{
		bIsTransitioningScale = true;
	}

	OnScaleChanged.Broadcast(TargetNotch, TargetScaleFactorS, false);
	return true;
}

bool UTerraScaleManager::StepScaleNotch(int32 WheelDirection)
{
	if (WheelDirection == 0)
	{
		return false;
	}
	// WheelUp (+1) -> larger scale (towards Notch 1 = index 0); WheelDown (-1) -> smaller scale (towards Notch 4 = index 3)
	const int32 BaseIdx = static_cast<int32>(bIsTransitioningScale ? TargetNotch : CurrentNotch);
	const int32 NextIdx = FMath::Clamp(BaseIdx - FMath::Sign(WheelDirection), 0, 3);
	return RequestScaleNotch(static_cast<ETerraScaleNotch>(NextIdx), false);
}

bool UTerraScaleManager::ToggleOrbitalGlobeMode()
{
	bIsInOrbitalGlobeMode = !bIsInOrbitalGlobeMode;
	bSubterraneanCrustCutawayActive = bIsInOrbitalGlobeMode && bInsideSubterraneanKarstCave;
	return bIsInOrbitalGlobeMode;
}

FTransform UTerraScaleManager::ComputeOrbitalGlobeCameraTransform() const
{
	const AActor* Owner = GetOwner();
	FVector RadialUp = FVector::UpVector;
	FVector PlanetCenter = FVector::ZeroVector;

	if (Owner)
	{
		if (const UTerraGravityMovementComponent* Grav = Owner->FindComponentByClass<UTerraGravityMovementComponent>())
		{
			PlanetCenter = Grav->PlanetCenterWorldCm;
			RadialUp = Grav->ComputeSphericalUpVector(Owner->GetActorLocation());
		}
		else if (!Owner->GetActorLocation().IsNearlyZero())
		{
			RadialUp = Owner->GetActorLocation().GetSafeNormal();
		}
	}

	const FVector OrbitalCamPos = PlanetCenter + RadialUp * (TerraConstants::PlanetRadiusCm + TerraConstants::OrbitalGlobeAltitudeCm);
	const FMatrix LookDown = FRotationMatrix::MakeFromXZ(-RadialUp, FVector::CrossProduct(RadialUp, FVector::RightVector).GetSafeNormal());
	return FTransform(LookDown.ToQuat(), OrbitalCamPos, FVector::OneVector);
}

void UTerraScaleManager::NotifyDamageTakenDuringTransition()
{
	// Cancel any in-progress upward giant-expansion cheat immediately upon taking hostile damage!
	if (bIsTransitioningScale && TargetScaleFactorS > CurrentScaleFactorS)
	{
		bIsTransitioningScale = false;
		TargetScaleFactorS = CurrentScaleFactorS;
		TargetNotch = FTerraScaleMath::NearestNotchFromScaleFactor(CurrentScaleFactorS);
		LastScaleBlockReason = TEXT("COMBAT_DAMAGE_CANCELLED_UPWARD_EXPANSION");
		ApplyInstantScaleState(CurrentScaleFactorS);
		OnScaleChanged.Broadcast(CurrentNotch, CurrentScaleFactorS, true);
	}
}

FTerraWaterContactResult UTerraScaleManager::EvaluateWaterDropletContact(
	const FVector& IncomingVelocityCmPerSec,
	const FVector& DropletSurfaceNormal,
	float DropletDiameterMm,
	bool bShiftDiveActive) const
{
	FTerraWaterContactResult Result;
	const FVector SafeNormal = DropletSurfaceNormal.IsNearlyZero() ? FVector::UpVector : DropletSurfaceNormal.GetSafeNormal();

	// Macro / Meso scales (> Notch 3) splash through millimeter droplets unimpeded
	if (CurrentScaleFactorS > 0.025)
	{
		Result.Outcome = ETerraWaterContactOutcome::PierceIntoRefractiveInterior;
		Result.PostContactVelocityCmPerSec = IncomingVelocityCmPerSec;
		Result.ActiveMediumIOR = TerraConstants::PureWaterIOR;
		return Result;
	}

	const double DiameterMeters = FMath::Clamp(static_cast<double>(DropletDiameterMm) * 0.001, 0.005, 0.008);
	double EffectiveImpactSpeedMetersPerSec = FMath::Abs(IncomingVelocityCmPerSec.Dot(-SafeNormal)) * 0.01;
	if (bShiftDiveActive)
	{
		// Shift dive boosts micro entry velocity >= 1.45 m/s so Weber Number exceeds 50 (`We ~ 173.28` for 6mm drop)
		EffectiveImpactSpeedMetersPerSec = FMath::Max(EffectiveImpactSpeedMetersPerSec, 1.45);
	}

	Result.WeberNumber = (TerraConstants::PureWaterDensityKgPerM3
		* EffectiveImpactSpeedMetersPerSec * EffectiveImpactSpeedMetersPerSec
		* DiameterMeters) / TerraConstants::PureWaterSurfaceTensionNPerM;

	if (bShiftDiveActive && Result.WeberNumber >= TerraConstants::WeberShiftDivePierceMin)
	{
		Result.Outcome = ETerraWaterContactOutcome::PierceIntoRefractiveInterior;
		Result.PostContactVelocityCmPerSec = IncomingVelocityCmPerSec * 0.72f;
		Result.ActiveMediumIOR = TerraConstants::PureWaterIOR;
	}
	else
	{
		// Elastic surface-tension meniscus bounce (`e = 0.65`) when `We < 10` (or non-dive contact at Notch 4)
		Result.Outcome = ETerraWaterContactOutcome::ElasticSurfaceBounce;
		const FVector NormalComponent = IncomingVelocityCmPerSec.Dot(SafeNormal) * SafeNormal;
		const FVector TangentComponent = IncomingVelocityCmPerSec - NormalComponent;
		Result.PostContactVelocityCmPerSec = TangentComponent - NormalComponent * TerraConstants::WaterDropletElasticRestitution;
		Result.ActiveMediumIOR = 1.0f;
	}

	return Result;
}

float UTerraScaleManager::ComputeStabilizedNearClipCm() const
{
	if (bIsInOrbitalGlobeMode)
	{
		return 100.0f; // 1.0 m near clip in +15km stratospheric view
	}
	// Scales from 10.0 cm at Notch 1 down to 0.035 cm (0.35 mm) at Notch 4 (7 mm)
	return FMath::Clamp(static_cast<float>(10.0 * CurrentScaleFactorS), 0.035f, 10.0f);
}

void UTerraScaleManager::UpdateCineCameraOptics(
	UCineCameraComponent* CineCamera,
	float OpticalZoomMultiplier,
	float FocusDistanceCm,
	bool bEnablePhysicalDoF) const
{
	if (!CineCamera)
	{
		return;
	}

	const float ClampedZoom = bEnablePhysicalDoF
		? FMath::Clamp(OpticalZoomMultiplier, TerraConstants::OpticalZoomMin, TerraConstants::OpticalZoomMax)
		: 1.0f;

	// Full-frame 36mm x 24mm documentary sensor
	FCameraFilmbackSettings Filmback = CineCamera->Filmback;
	Filmback.SensorWidth = 36.0f;
	Filmback.SensorHeight = 24.0f;
	CineCamera->SetFilmback(Filmback);

	FCameraLensSettings Lens = CineCamera->LensSettings;
	Lens.MinFocalLength = 14.0f;
	Lens.MaxFocalLength = 120.0f;
	Lens.MinFStop = 1.4f;
	Lens.MaxFStop = 32.0f;
	Lens.DiaphragmBladeCount = 7; // Smooth circular macro bokeh
	CineCamera->SetLensSettings(Lens);

	// Notch 3~4: Laowa 24mm f/14 2x Macro Probe optical profile (wide close-up perspective + shallow macro DoF)
	// Notch 1~2: BBC Green Planet 32mm f/5.6 natural documentary lens
	const bool bMacroProbeRegime = (CurrentScaleFactorS <= 0.03);
	const float BaseFocalMm = bMacroProbeRegime ? 24.0f : 32.0f;
	const float PhysicalApertureFStop = bMacroProbeRegime ? 14.0f : 5.6f;

	// Subtle cinematic warp-breathing FOV feel during active 0.45s scale transitions
	float TransitionFocalOffsetMm = 0.0f;
	if (bIsTransitioningScale)
	{
		const float Phase = FMath::Clamp(TransitionElapsedSec / TerraConstants::ScaleTransitionDurationSec, 0.0f, 1.0f);
		TransitionFocalOffsetMm = -2.2f * FMath::Sin(Phase * PI);
	}

	CineCamera->SetCurrentFocalLength(FMath::Max(16.0f, BaseFocalMm * ClampedZoom + TransitionFocalOffsetMm));
	CineCamera->SetCurrentAperture(PhysicalApertureFStop);

	FCameraFocusSettings Focus = CineCamera->FocusSettings;
	if (bEnablePhysicalDoF)
	{
		Focus.FocusMethod = ECameraFocusMethod::Manual;
		Focus.ManualFocusDistance = FMath::Max(0.25f, FocusDistanceCm);
		Focus.bSmoothFocusChanges = true;
		Focus.FocusSmoothingInterpSpeed = 14.0f;
	}
	else
	{
		// Crystal-sharp 4K unobstructed vision during normal exploration; physical DoF engages on RMB/V Viewfinder!
		Focus.FocusMethod = ECameraFocusMethod::Disable;
	}
	CineCamera->SetFocusSettings(Focus);
}

void UTerraScaleManager::ApplyInstantScaleState(double NewScaleS)
{
	CurrentScaleFactorS = FMath::Clamp(NewScaleS, 0.004, 1.0);
	CurrentNotch = FTerraScaleMath::NearestNotchFromScaleFactor(CurrentScaleFactorS);

	// Stabilize engine near clip plane dynamically for millimeter close-ups without z-fighting
	GNearClippingPlane = ComputeStabilizedNearClipCm();

	AActor* Owner = GetOwner();
	if (!Owner)
	{
		return;
	}

	UTerraGravityMovementComponent* GravMove = Owner->FindComponentByClass<UTerraGravityMovementComponent>();
	FVector UpDir = Owner->GetActorUpVector();
	if (GravMove)
	{
		const FVector GravDir = GravMove->GetGravityDirection();
		UpDir = GravDir.IsNearlyZero()
			? GravMove->ComputeSphericalUpVector(Owner->GetActorLocation())
			: (-GravDir).GetSafeNormal();
	}
	if (UpDir.IsNearlyZero())
	{
		UpDir = FVector::UpVector;
	}

	if (ACharacter* Character = Cast<ACharacter>(Owner))
	{
		const float NewRadius = FMath::Max(0.14f, static_cast<float>(TerraConstants::MacroCapsuleRadiusCm * CurrentScaleFactorS));
		const float NewHalfHeight = FMath::Max(0.35f, static_cast<float>(TerraConstants::MacroCapsuleHalfHeightCm * CurrentScaleFactorS));

		if (UCapsuleComponent* Capsule = Character->GetCapsuleComponent())
		{
			const float OldHalfHeight = Capsule->GetUnscaledCapsuleHalfHeight();
			const FVector OldCenter = Character->GetActorLocation();
			FVector FeetAnchorCm = OldCenter - UpDir * OldHalfHeight;

			// Snap feet cleanly onto underlying solid floor ONLY when grounded (never pull player out of an active mid-air jump!)
			if ((!GravMove || !GravMove->IsFalling()) && GetWorld())
			{
				FCollisionQueryParams FloorQP(SCENE_QUERY_STAT(TerraScaleFeetAnchor), true, Character);
				FHitResult FloorHit;
				const float MaxFloorSnapCm = FMath::Clamp(OldHalfHeight * 0.25f, 0.8f, 6.0f);
				if (GetWorld()->LineTraceSingleByChannel(
						FloorHit,
						OldCenter,
						FeetAnchorCm - UpDir * MaxFloorSnapCm,
						ECC_Pawn,
						FloorQP))
				{
					FeetAnchorCm = FloorHit.ImpactPoint;
				}
			}

			Capsule->SetCapsuleSize(NewRadius, NewHalfHeight, true);

			if (!FMath::IsNearlyEqual(OldHalfHeight, NewHalfHeight, 1e-4f))
			{
				const FVector PinnedCenterCm = FeetAnchorCm + UpDir * (NewHalfHeight + 0.015f);
				Character->SetActorLocation(PinnedCenterCm, false, nullptr, ETeleportType::TeleportPhysics);
			}
		}

		// Continuously scale 1st-person CineCamera eye offset (`+74.8 cm` at Notch 1 down to `+0.31 cm` -> `6.6 mm` total eye height at Notch 4!)
		const float EyeOffsetFromCenterCm = NewHalfHeight * 0.88f;
		Character->BaseEyeHeight = EyeOffsetFromCenterCm;
		if (UCineCameraComponent* CineCam = Character->FindComponentByClass<UCineCameraComponent>())
		{
			CineCam->SetRelativeLocation(FVector(0.0f, 0.0f, EyeOffsetFromCenterCm));
		}
	}

	if (GravMove)
	{
		bool bEnable360Adhesion = (CurrentNotch == ETerraScaleNotch::Notch4_Micro_7mm);
		if (!bEnable360Adhesion)
		{
			if (const UTerraSurvivalComponent* Survival = Owner->FindComponentByClass<UTerraSurvivalComponent>())
			{
				bEnable360Adhesion = Survival->HasSuitModuleEquipped(ETerraSuitModuleId::FrogWetAdhesionPads)
					&& (CurrentNotch == ETerraScaleNotch::Notch3_Amphibian_35mm);
			}
		}
		GravMove->ApplyScaleKinematics(CurrentScaleFactorS, bEnable360Adhesion);
	}
}

void UTerraScaleManager::TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (DiegeticSilhouetteRemainingSec > 0.0f)
	{
		DiegeticSilhouetteRemainingSec = FMath::Max(0.0f, DiegeticSilhouetteRemainingSec - DeltaTime);
	}

	if (bIsTransitioningScale)
	{
		TransitionElapsedSec += DeltaTime;
		const float Alpha = FMath::Clamp(TransitionElapsedSec / TerraConstants::ScaleTransitionDurationSec, 0.0f, 1.0f);
		const float SmoothAlpha = FMath::InterpEaseInOut(0.0f, 1.0f, Alpha, 2.2f);

		// Log-space interpolation ensures uniform perceptual zoom velocity from 1.7m down to 7mm
		const double LogStart = FMath::Loge(FMath::Max(TransitionStartScaleS, 1e-5));
		const double LogTarget = FMath::Loge(FMath::Max(TargetScaleFactorS, 1e-5));
		const double InterpS = FMath::Exp(FMath::Lerp(LogStart, LogTarget, static_cast<double>(SmoothAlpha)));

		ApplyInstantScaleState(InterpS);

		if (Alpha >= 1.0f)
		{
			bIsTransitioningScale = false;
			ApplyInstantScaleState(TargetScaleFactorS);
		}
	}
}
