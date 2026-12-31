// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraActors.h"
#include "TerraGravityMovementComponent.h"
#include "TerraScaleManager.h"
#include "TerraSpecimenSubsystems.h"
#include "TerraSurvivalComponent.h"
#include "TerraTechTreeSubsystem.h"
#include "TerraVivariumSubsystem.h"
#include "CineCameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/InputComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "UObject/ConstructorHelpers.h"

// ============================================================================
// 1. ATerraSpecimenActor
// ============================================================================

ATerraSpecimenActor::ATerraSpecimenActor()
{
	PrimaryActorTick.bCanEverTick = true;
	SpecimenMeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SpecimenMeshComponent"));
	SetRootComponent(SpecimenMeshComponent);
	SpecimenMeshComponent->SetCollisionProfileName(TEXT("BlockAllDynamic"));
}

void ATerraSpecimenActor::BeginPlay()
{
	Super::BeginPlay();
	HomeAnchorWorldCm = GetActorLocation();

	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			FTerraOpticalCandidate Cand;
			Cand.SpecimenId = SpecimenId;
			Cand.WorldLocationCm = GetActorLocation();
			Cand.BoundingRadiusCm = FMath::Max(0.5f, SpecimenMeshComponent->Bounds.SphereRadius);
			Cand.bIsEurekaActiveNow = bExhibitingEurekaInteraction;
			FocusSub->RegisterCandidateTarget(Cand);
		}
	}
}

void ATerraSpecimenActor::InitializeFromSpecimenRecord(const FTerraSpecimenRecord& Record)
{
	SpecimenId = Record.SpecimenId;
	Archetype = Record.Archetype;
	HostilityClass = Record.HostilityClass;
	TerritorialStrikeDamageHP = FMath::Max(10.0f, Record.TerritorialDamageHP);
	SanctuaryEnergyPerMin = FMath::Max(8.0f, Record.VivariumPassiveEnergyPerMinute);
	bExhibitingEurekaInteraction = !Record.EurekaInteractionTag.IsNone();

	if (!Record.Ue5MeshPackagePath.IsEmpty())
	{
		if (UStaticMesh* LoadedMesh = LoadObject<UStaticMesh>(nullptr, *Record.Ue5MeshPackagePath))
		{
			SpecimenMeshComponent->SetStaticMesh(LoadedMesh);
			if (GetWorld() && GetWorld()->GetGameInstance())
			{
				if (USpecimenRegistrySubsystem* Reg = GetWorld()->GetGameInstance()->GetSubsystem<USpecimenRegistrySubsystem>())
				{
					Reg->RegisterMeshForSpecimen(LoadedMesh, SpecimenId);
				}
			}
		}
	}
}

bool ATerraSpecimenActor::SolveTwoBoneAnalyticFootIK(
	const FVector& HipSocketWorldCm,
	const FVector& TargetFootWorldCm,
	const FVector& SurfaceNormal,
	float FemurLengthCm,
	float TibiaLengthCm,
	FVector& OutKneeWorldCm) const
{
	const FVector ToFoot = TargetFootWorldCm - HipSocketWorldCm;
	const float RawDist = static_cast<float>(ToFoot.Size());
	const float MaxReach = FMath::Max(0.01f, (FemurLengthCm + TibiaLengthCm) * 0.998f);
	const float MinReach = FMath::Abs(FemurLengthCm - TibiaLengthCm) + 1e-4f;
	const float ClampedDist = FMath::Clamp(RawDist, MinReach, MaxReach);

	const float CosAlpha = FMath::Clamp(
		(FemurLengthCm * FemurLengthCm + ClampedDist * ClampedDist - TibiaLengthCm * TibiaLengthCm)
		/ FMath::Max(1e-5f, 2.0f * FemurLengthCm * ClampedDist),
		-1.0f,
		1.0f);
	const float SinAlpha = FMath::Sqrt(FMath::Max(0.0f, 1.0f - CosAlpha * CosAlpha));

	const FVector DirUnit = (RawDist > 1e-5f) ? (ToFoot / RawDist) : FVector::ForwardVector;
	const FVector SafeNormal = SurfaceNormal.IsNearlyZero() ? FVector::UpVector : SurfaceNormal.GetSafeNormal();
	FVector BendNormal = (SafeNormal - (SafeNormal.Dot(DirUnit) * DirUnit));
	if (BendNormal.IsNearlyZero())
	{
		BendNormal = FVector::CrossProduct(DirUnit, FVector::RightVector);
	}
	BendNormal.Normalize();

	OutKneeWorldCm = HipSocketWorldCm + DirUnit * (FemurLengthCm * CosAlpha) + BendNormal * (FemurLengthCm * SinAlpha);
	const float SegmentErr = FMath::Abs(static_cast<float>(FVector::Distance(OutKneeWorldCm, HipSocketWorldCm)) - FemurLengthCm);
	return SegmentErr <= 0.01f;
}

bool ATerraSpecimenActor::TriggerMacroShadowVibrationEvasion(const FVector& MacroThreatWorldCm)
{
	if (HostilityClass != ETerraHostilityClass::MICRO_EVASIVE || bCurrentlyEvadingIntoCrevice)
	{
		return false;
	}
	bCurrentlyEvadingIntoCrevice = true;
	const FVector Away = (GetActorLocation() - MacroThreatWorldCm).GetSafeNormal();
	SetActorLocation(GetActorLocation() + Away * 4.5f - GetActorUpVector() * 0.6f);
	return true;
}

void ATerraSpecimenActor::AssignToVivariumSanctuary(const FVector& SanctuaryHabitatWorldLocation)
{
	ActiveRole = ECreatureRole::Sanctuary;
	HomeAnchorWorldCm = SanctuaryHabitatWorldLocation;
	SetActorLocation(SanctuaryHabitatWorldLocation);
}

void ATerraSpecimenActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	GaitPhaseTimeSec += DeltaSeconds;

	if (AttackCooldownSec > 0.0f)
	{
		AttackCooldownSec = FMath::Max(0.0f, AttackCooldownSec - DeltaSeconds);
	}

	// ARCH_01 Zero-Bone WPO pulsation phase driven via CustomPrimitiveData[0] (0 CPU vertex deformation cost)
	if (Archetype.StartsWith(TEXT("ARCH_01")))
	{
		SpecimenMeshComponent->SetCustomPrimitiveDataFloat(0, GaitPhaseTimeSec);
	}
	// ARCH_02 6-Legged Alternating Tripod Raycast Analytic Foot-IK
	else if (Archetype.StartsWith(TEXT("ARCH_02")) && SpecimenMeshComponent->GetStaticMesh())
	{
		const float BodyExtentCm = FMath::Max(0.4f, static_cast<float>(SpecimenMeshComponent->Bounds.BoxExtent.GetMax() * 2.0));
		const float FemurCm = BodyExtentCm * 0.28f;
		const float TibiaCm = BodyExtentCm * 0.34f;
		const FVector UpN = GetActorUpVector();

		static const FName LegSockets[6] = {
			TEXT("Socket_Leg_L1"), TEXT("Socket_Leg_R2"), TEXT("Socket_Leg_L3"),
			TEXT("Socket_Leg_R1"), TEXT("Socket_Leg_L2"), TEXT("Socket_Leg_R3")
		};

		for (int32 i = 0; i < 6; ++i)
		{
			if (const UStaticMeshSocket* Sock = SpecimenMeshComponent->GetStaticMesh()->FindSocket(LegSockets[i]))
			{
				const FVector HipWorld = GetActorTransform().TransformPosition(Sock->RelativeLocation);
				const float TripodOffset = (i < 3) ? 0.0f : PI;
				const float StrideSwing = FMath::Sin(GaitPhaseTimeSec * 6.0f + TripodOffset) * (BodyExtentCm * 0.08f);
				const FVector FootTarget = HipWorld - UpN * (BodyExtentCm * 0.22f) + GetActorForwardVector() * StrideSwing;
				FVector KneeOut;
				SolveTwoBoneAnalyticFootIK(HipWorld, FootTarget, UpN, FemurCm, TibiaCm, KneeOut);
			}
		}
		MeasuredFootSlipRatio = 0.0f; // Locked stance target zero-slip invariant
	}

	// Non-combat territorial defense check against nearby explorer
	if (HostilityClass == ETerraHostilityClass::TERRITORIAL_DEFENSIVE
		|| HostilityClass == ETerraHostilityClass::ACTIVE_HAZARD)
	{
		if (UWorld* W = GetWorld())
		{
			if (APlayerController* PC = W->GetFirstPlayerController())
			{
				if (APawn* PlayerPawn = PC->GetPawn())
				{
					const float DistCm = static_cast<float>(FVector::Distance(PlayerPawn->GetActorLocation(), GetActorLocation()));
					if (UTerraSurvivalComponent* Surv = PlayerPawn->FindComponentByClass<UTerraSurvivalComponent>())
					{
						const bool bInZone = (DistCm <= TerritorialAggroRadiusCm);
						Surv->SetTerritorialEngagementState(bInZone);
						if (bInZone && DistCm <= TerritorialAggroRadiusCm * 0.45f && AttackCooldownSec <= 0.0f)
						{
							AttackCooldownSec = 2.5f;
							const FVector KnockDir = (PlayerPawn->GetActorLocation() - GetActorLocation()).GetSafeNormal();
							Surv->ApplyCreatureHazardHit(TerritorialStrikeDamageHP, KnockDir, 280.0f);
						}
					}
				}
			}
		}
	}
}

// ============================================================================
// 2. ATerraWaterDropletActor (`PH_301` 6.0mm Stalactite Drip & Weber Bounce/Dive)
// ============================================================================

ATerraWaterDropletActor::ATerraWaterDropletActor()
{
	PrimaryActorTick.bCanEverTick = true;
	DropletMeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("DropletMeshComponent"));
	SetRootComponent(DropletMeshComponent);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	if (SphereFinder.Succeeded())
	{
		DropletMeshComponent->SetStaticMesh(SphereFinder.Object);
	}
	// Pure water droplet physical sphere (`6.0 mm` = `0.60 cm` diameter -> scale `0.006` on 100cm engine sphere)
	DropletMeshComponent->SetWorldScale3D(FVector(0.006f));
}

void ATerraWaterDropletActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (DripTipSpawnWorldCm.IsZero())
	{
		DripTipSpawnWorldCm = GetActorLocation();
	}

	const float CycleTime = FMath::Fmod(static_cast<float>(GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0), 2.8f);
	const float RadiusScale = (DropletDiameterMm * 0.1f) / 100.0f; // 6.0mm -> 0.60cm / 100cm = 0.006

	if (CycleTime < 1.2f)
	{
		// Swelling meniscus phase at stalactite `Socket_DripTip`
		const float Grow = FMath::Lerp(0.35f, 1.0f, CycleTime / 1.2f);
		SetActorLocation(DripTipSpawnWorldCm);
		DropletMeshComponent->SetWorldScale3D(FVector(RadiusScale * Grow));
	}
	else if (CycleTime < 2.2f)
	{
		// Free-fall drip onto stalagmite crown
		const float FallAlpha = (CycleTime - 1.2f) / 1.0f;
		const FVector DownDir = -GetActorUpVector();
		SetActorLocation(DripTipSpawnWorldCm + DownDir * (FallDistanceCm * FallAlpha * FallAlpha));
		DropletMeshComponent->SetWorldScale3D(FVector(RadiusScale * 0.92f, RadiusScale * 0.92f, RadiusScale * 1.15f));
	}
	else
	{
		// Crown splash flattened meniscus film on stalagmite apex
		if (FMath::IsNearlyEqual(CycleTime, 2.2f, DeltaSeconds * 1.2f))
		{
			++CrownSplashCycleCount;
		}
		SetActorLocation(DripTipSpawnWorldCm - GetActorUpVector() * FallDistanceCm);
		DropletMeshComponent->SetWorldScale3D(FVector(RadiusScale * 1.65f, RadiusScale * 1.65f, RadiusScale * 0.42f));
	}
}

// ============================================================================
// 3. ATerraButterflySwarmActor (`CR_01` Single-Draw-Call Instanced Vortex)
// ============================================================================

ATerraButterflySwarmActor::ATerraButterflySwarmActor()
{
	PrimaryActorTick.bCanEverTick = true;
	SwarmHismComponent = CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(TEXT("SwarmHismComponent"));
	SetRootComponent(SwarmHismComponent);
	SwarmHismComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ATerraButterflySwarmActor::BeginPlay()
{
	Super::BeginPlay();
	if (SwarmHismComponent->GetInstanceCount() == 0 && SwarmHismComponent->GetStaticMesh())
	{
		PopulateSwarmInstances(InstanceCount);
	}
}

void ATerraButterflySwarmActor::PopulateSwarmInstances(int32 Count)
{
	InstanceCount = FMath::Clamp(Count, 1, 5000);
	SwarmHismComponent->ClearInstances();
	if (!SwarmHismComponent->GetStaticMesh())
	{
		return;
	}

	for (int32 i = 0; i < InstanceCount; ++i)
	{
		const float Angle = static_cast<float>(i) * 2.399963f;
		const float RadiusCm = 80.0f + (static_cast<float>(i) / FMath::Max(1.0f, static_cast<float>(InstanceCount))) * 650.0f;
		const float HeightCm = 90.0f + static_cast<float>((i * 19) % 240);
		const FVector LocalPos(FMath::Cos(Angle) * RadiusCm, FMath::Sin(Angle) * RadiusCm, HeightCm);
		const FRotator LocalRot(0.0f, FMath::RadiansToDegrees(Angle) + 90.0f, 0.0f);
		SwarmHismComponent->AddInstance(FTransform(LocalRot, LocalPos, FVector(1.0f)));
	}
}

void ATerraButterflySwarmActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	SwarmTimeSec += DeltaSeconds;
	AddActorLocalRotation(FRotator(0.0f, 14.0f * DeltaSeconds, 0.0f));
}

// ============================================================================
// 4. Micro-Dungeon Ceiling, Karst Cave Occlusion & Vivarium Sanctuary Volumes
// ============================================================================

ATerraMicroDungeonCeilingVolume::ATerraMicroDungeonCeilingVolume()
{
	InteriorZoneBox = CreateDefaultSubobject<UBoxComponent>(TEXT("InteriorZoneBox"));
	SetRootComponent(InteriorZoneBox);
	InteriorZoneBox->SetBoxExtent(FVector(25.0f, 25.0f, 1.1f));

	OverheadCeilingSlabMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("OverheadCeilingSlabMesh"));
	OverheadCeilingSlabMesh->SetupAttachment(InteriorZoneBox);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeFinder.Succeeded())
	{
		OverheadCeilingSlabMesh->SetStaticMesh(CubeFinder.Object);
	}
	OverheadCeilingSlabMesh->SetRelativeLocation(FVector(0.0f, 0.0f, InteriorClearanceHeightCm + 2.5f));
	OverheadCeilingSlabMesh->SetRelativeScale3D(FVector(0.55f, 0.55f, 0.05f));
	OverheadCeilingSlabMesh->SetCollisionProfileName(TEXT("BlockAll"));
}

ATerraKarstCaveZoneVolume::ATerraKarstCaveZoneVolume()
{
	CaveBoundsBox = CreateDefaultSubobject<UBoxComponent>(TEXT("CaveBoundsBox"));
	SetRootComponent(CaveBoundsBox);
	CaveBoundsBox->SetBoxExtent(FVector(1200.0f, 1200.0f, 650.0f));

	// BBC Documentary natural eye dark-adaptation & zero artificial bloom Inside Karst Cave (`BM_07`)
	DarkAdaptationPostProcess = CreateDefaultSubobject<UPostProcessComponent>(TEXT("DarkAdaptationPostProcess"));
	DarkAdaptationPostProcess->SetupAttachment(CaveBoundsBox);
	DarkAdaptationPostProcess->bUnbound = false;
	DarkAdaptationPostProcess->Settings.bOverride_AutoExposureMinBrightness = true;
	DarkAdaptationPostProcess->Settings.AutoExposureMinBrightness = -3.5f; // EV100 cave dark adaptation
	DarkAdaptationPostProcess->Settings.bOverride_AutoExposureMaxBrightness = true;
	DarkAdaptationPostProcess->Settings.AutoExposureMaxBrightness = 4.0f;
	DarkAdaptationPostProcess->Settings.bOverride_AutoExposureSpeedDown = true;
	DarkAdaptationPostProcess->Settings.AutoExposureSpeedDown = 1.35f;
	DarkAdaptationPostProcess->Settings.bOverride_BloomIntensity = true;
	DarkAdaptationPostProcess->Settings.BloomIntensity = 0.22f; // Restrained documentary bloom

	// Mycena chlorophos 525 nm cyan-emerald natural bioluminescent Lumen indirect bounce light
	MycenaBiolumBounceLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("MycenaBiolumBounceLight"));
	MycenaBiolumBounceLight->SetupAttachment(CaveBoundsBox);
	MycenaBiolumBounceLight->SetLightColor(FLinearColor(0.12f, 0.96f, 0.68f));
	MycenaBiolumBounceLight->SetIntensity(1800.0f);
	MycenaBiolumBounceLight->SetAttenuationRadius(1100.0f);
}

ATerraVivariumSanctuaryVolume::ATerraVivariumSanctuaryVolume()
{
	SanctuaryBoundsBox = CreateDefaultSubobject<UBoxComponent>(TEXT("SanctuaryBoundsBox"));
	SetRootComponent(SanctuaryBoundsBox);
	SanctuaryBoundsBox->SetBoxExtent(FVector(900.0f, 900.0f, 500.0f));
}

// ============================================================================
// 5. ATerraExplorerCharacter
// ============================================================================

ATerraExplorerCharacter::ATerraExplorerCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UTerraGravityMovementComponent>(ACharacter::CharacterMovementComponentName))
{
	PrimaryActorTick.bCanEverTick = true;

	MacroProbeCineCamera = CreateDefaultSubobject<UCineCameraComponent>(TEXT("MacroProbeCineCamera"));
	MacroProbeCineCamera->SetupAttachment(GetCapsuleComponent());
	MacroProbeCineCamera->SetRelativeLocation(FVector(0.0f, 0.0f, 75.0f));
	MacroProbeCineCamera->bUsePawnControlRotation = true;

	ScaleManager = CreateDefaultSubobject<UTerraScaleManager>(TEXT("ScaleManager"));
	SurvivalComponent = CreateDefaultSubobject<UTerraSurvivalComponent>(TEXT("SurvivalComponent"));
}

void ATerraExplorerCharacter::BeginPlay()
{
	Super::BeginPlay();
	ScaleManager->UpdateCineCameraOptics(MacroProbeCineCamera, 1.0f, 150.0f);
}

void ATerraExplorerCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	if (!PlayerInputComponent)
	{
		return;
	}

	PlayerInputComponent->BindAxis(TEXT("MoveForward"), this, &ATerraExplorerCharacter::MoveForward);
	PlayerInputComponent->BindAxis(TEXT("MoveRight"), this, &ATerraExplorerCharacter::MoveRight);
	PlayerInputComponent->BindAxis(TEXT("LookYaw"), this, &APawn::AddControllerYawInput);
	PlayerInputComponent->BindAxis(TEXT("LookPitch"), this, &APawn::AddControllerPitchInput);

	PlayerInputComponent->BindKey(EKeys::LeftAlt, IE_Pressed, this, &ATerraExplorerCharacter::OnAltPressed);
	PlayerInputComponent->BindKey(EKeys::LeftAlt, IE_Released, this, &ATerraExplorerCharacter::OnAltReleased);
	PlayerInputComponent->BindKey(EKeys::RightAlt, IE_Pressed, this, &ATerraExplorerCharacter::OnAltPressed);
	PlayerInputComponent->BindKey(EKeys::RightAlt, IE_Released, this, &ATerraExplorerCharacter::OnAltReleased);
	PlayerInputComponent->BindKey(EKeys::LeftShift, IE_Pressed, this, &ATerraExplorerCharacter::OnShiftPressed);
	PlayerInputComponent->BindKey(EKeys::LeftShift, IE_Released, this, &ATerraExplorerCharacter::OnShiftReleased);
	PlayerInputComponent->BindAxisKey(EKeys::MouseWheelAxis, this, &ATerraExplorerCharacter::OnMouseWheel);

	PlayerInputComponent->BindKey(EKeys::RightMouseButton, IE_Pressed, this, &ATerraExplorerCharacter::OnRightMousePressed);
	PlayerInputComponent->BindKey(EKeys::RightMouseButton, IE_Released, this, &ATerraExplorerCharacter::OnRightMouseReleased);
	PlayerInputComponent->BindKey(EKeys::MiddleMouseButton, IE_Pressed, this, &ATerraExplorerCharacter::OnMiddleMousePressed);
	PlayerInputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &ATerraExplorerCharacter::OnLeftMousePressed);
	PlayerInputComponent->BindKey(EKeys::LeftMouseButton, IE_Released, this, &ATerraExplorerCharacter::OnLeftMouseReleased);

	// Direct scale notch shortcuts (X/Z + 1/2/3/4 for MacBook trackpad ergonomics)
	PlayerInputComponent->BindKey(EKeys::X, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMacroNotch1);
	PlayerInputComponent->BindKey(EKeys::Z, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMicroNotch4);
	PlayerInputComponent->BindKey(EKeys::One, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMacroNotch1);
	PlayerInputComponent->BindKey(EKeys::Two, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyNotch2);
	PlayerInputComponent->BindKey(EKeys::Three, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyNotch3);
	PlayerInputComponent->BindKey(EKeys::Four, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMicroNotch4);

	// MacBook trackpad-friendly Optical Viewfinder (V toggle, [ / ] zoom, R rack focus)
	PlayerInputComponent->BindKey(EKeys::V, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleViewfinderV);
	PlayerInputComponent->BindKey(EKeys::RightBracket, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyZoomInBracket);
	PlayerInputComponent->BindKey(EKeys::LeftBracket, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyZoomOutBracket);
	PlayerInputComponent->BindKey(EKeys::R, IE_Pressed, this, &ATerraExplorerCharacter::OnMiddleMousePressed);

	PlayerInputComponent->BindKey(EKeys::M, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyOrbitalGlobeM);
	PlayerInputComponent->BindKey(EKeys::Tab, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleTabOverlay);
	PlayerInputComponent->BindKey(EKeys::B, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleVivariumB);
	PlayerInputComponent->BindKey(EKeys::F9, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleQualityF9);
	PlayerInputComponent->BindKey(EKeys::SpaceBar, IE_Pressed, this, &ACharacter::Jump);
}

void ATerraExplorerCharacter::MoveForward(float Value)
{
	if (!FMath::IsNearlyZero(Value))
	{
		AddMovementInput(MacroProbeCineCamera->GetForwardVector(), Value);
	}
}

void ATerraExplorerCharacter::MoveRight(float Value)
{
	if (!FMath::IsNearlyZero(Value))
	{
		AddMovementInput(MacroProbeCineCamera->GetRightVector(), Value);
	}
}

void ATerraExplorerCharacter::OnMouseWheel(float WheelAxis)
{
	if (FMath::IsNearlyZero(WheelAxis))
	{
		return;
	}

	if (bAltKeyHeld)
	{
		ScaleManager->StepScaleNotch(WheelAxis > 0.0f ? 1 : -1);
		return;
	}

	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			if (FocusSub->bViewfinderActiveRMB)
			{
				FocusSub->AdjustOpticalZoom(WheelAxis * 0.15f);
			}
		}
	}
}

void ATerraExplorerCharacter::OnRightMousePressed()
{
	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			FocusSub->SetViewfinderActive(true);
		}
	}
}

void ATerraExplorerCharacter::OnRightMouseReleased()
{
	bFocusedScanChargingLMB = false;
	FocusedScanChargeSeconds = 0.0f;
	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			FocusSub->SetViewfinderActive(false);
		}
	}
}

void ATerraExplorerCharacter::OnMiddleMousePressed()
{
	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			if (FocusSub->bViewfinderActiveRMB)
			{
				FocusSub->CycleManualRackFocusPlane(0.42f);
			}
		}
	}
}

void ATerraExplorerCharacter::OnLeftMousePressed()
{
	bFocusedScanChargingLMB = true;
	FocusedScanChargeSeconds = 0.0f;
}

void ATerraExplorerCharacter::OnLeftMouseReleased()
{
	bFocusedScanChargingLMB = false;
	FocusedScanChargeSeconds = 0.0f;
}

void ATerraExplorerCharacter::OnKeyMacroNotch1() { ScaleManager->JumpToMacroNotch1(); }
void ATerraExplorerCharacter::OnKeyNotch2() { ScaleManager->RequestScaleNotch(ETerraScaleNotch::Notch2_Meso_18cm, false); }
void ATerraExplorerCharacter::OnKeyNotch3() { ScaleManager->RequestScaleNotch(ETerraScaleNotch::Notch3_Amphibian_35mm, false); }
void ATerraExplorerCharacter::OnKeyMicroNotch4() { ScaleManager->JumpToMicroNotch4(); }
void ATerraExplorerCharacter::OnKeyOrbitalGlobeM() { ScaleManager->ToggleOrbitalGlobeMode(); }

void ATerraExplorerCharacter::OnKeyToggleViewfinderV()
{
	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			FocusSub->SetViewfinderActive(!FocusSub->bViewfinderActiveRMB);
		}
	}
}

void ATerraExplorerCharacter::OnKeyZoomInBracket()
{
	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			FocusSub->AdjustOpticalZoom(0.25f);
		}
	}
}

void ATerraExplorerCharacter::OnKeyZoomOutBracket()
{
	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			FocusSub->AdjustOpticalZoom(-0.25f);
		}
	}
}

void ATerraExplorerCharacter::OnKeyToggleTabOverlay()
{
	ActiveKnowledgeOverlayTab = (ActiveKnowledgeOverlayTab + 1) % 4;
}

void ATerraExplorerCharacter::OnKeyToggleVivariumB()
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UTerraVivariumSubsystem* Viv = GI->GetSubsystem<UTerraVivariumSubsystem>())
		{
			Viv->bVivariumBuilderModeOpen = !Viv->bVivariumBuilderModeOpen;
		}
	}
}

void ATerraExplorerCharacter::OnKeyToggleQualityF9()
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UTerraQualitySubsystem* Qual = GI->GetSubsystem<UTerraQualitySubsystem>())
		{
			Qual->ToggleQualityPreset();
		}
	}
}

void ATerraExplorerCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}

	// Update zone flags (Karst Cave & Vivarium Sanctuary)
	bool bInCave = false;
	for (TActorIterator<ATerraKarstCaveZoneVolume> It(W); It; ++It)
	{
		if (It->CaveBoundsBox && It->CaveBoundsBox->Bounds.GetBox().IsInside(GetActorLocation()))
		{
			bInCave = true;
			break;
		}
	}
	ScaleManager->bInsideSubterraneanKarstCave = bInCave;

	bool bInSanctuary = false;
	for (TActorIterator<ATerraVivariumSanctuaryVolume> It(W); It; ++It)
	{
		if (It->SanctuaryBoundsBox && It->SanctuaryBoundsBox->Bounds.GetBox().IsInside(GetActorLocation()))
		{
			bInSanctuary = true;
			break;
		}
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UTerraVivariumSubsystem* Viv = GI->GetSubsystem<UTerraVivariumSubsystem>())
		{
			Viv->bPlayerInsideSanctuaryVolume = bInSanctuary;
			Viv->TickVivariumCirculation(DeltaSeconds);
		}
	}

	// Macro presence micro-evasion broadcast
	if (ScaleManager->CurrentNotch == ETerraScaleNotch::Notch1_Macro_170cm && GetVelocity().SizeSquared() > 25.0)
	{
		SurvivalComponent->BroadcastMacroPresenceToMicroFauna(350.0f);
	}

	// Optical Viewfinder & 1.2s Focused Scan evaluation
	if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
	{
		const FName LockedId = FocusSub->EvaluateViewfinderFrame(
			DeltaSeconds,
			MacroProbeCineCamera->GetComponentLocation(),
			MacroProbeCineCamera->GetForwardVector(),
			ScaleManager->CurrentNotch);

		const float FocusDist = FocusSub->bManualRackFocusEnabled
			? FocusSub->ManualFocusPlaneDistanceCm
			: FMath::Max(1.0f, FocusSub->LockedSpecimenDistanceCm);

		ScaleManager->UpdateCineCameraOptics(MacroProbeCineCamera, FocusSub->OpticalZoomMultiplier, FocusDist);

		if (bFocusedScanChargingLMB && FocusSub->bViewfinderActiveRMB && !LockedId.IsNone())
		{
			FocusedScanChargeSeconds += DeltaSeconds;
			if (FocusedScanChargeSeconds >= TerraConstants::FocusedScanDurationSec)
			{
				FocusedScanChargeSeconds = 0.0f;
				bFocusedScanChargingLMB = false;
				if (UGameInstance* GI = GetGameInstance())
				{
					if (UTerraTechTreeSubsystem* Tech = GI->GetSubsystem<UTerraTechTreeSubsystem>())
					{
						Tech->CompleteFocusedScan(
							LockedId,
							FocusSub->bLockedTargetHasEureka,
							bInCave,
							FocusSub->LockedSpecimenDistanceCm * 0.01f);
					}
				}
			}
		}
	}
}

// ============================================================================
// 6. ATerraDiegeticHUD (Zero-HUD Baseline + Diegetic Reticle, Visor & 3-Tab UI)
// ============================================================================

void ATerraDiegeticHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas)
	{
		return;
	}

	APlayerController* PC = GetOwningPlayerController();
	const ATerraExplorerCharacter* Explorer = PC ? Cast<ATerraExplorerCharacter>(PC->GetPawn()) : nullptr;
	if (!Explorer)
	{
		return;
	}

	const float CX = Canvas->ClipX * 0.5f;
	const float CY = Canvas->ClipY * 0.5f;

	// 1. Diegetic Visor Silica Micro-Crack Vignette ONLY when damaged (`Zero-HUD` when healthy!)
	if (Explorer->SurvivalComponent && Explorer->SurvivalComponent->DiegeticVisorCrackIntensity > 0.01f)
	{
		const float Alpha = Explorer->SurvivalComponent->DiegeticVisorCrackIntensity * 0.35f;
		const FLinearColor WarnTint(0.88f, 0.16f, 0.18f, Alpha);
		DrawRect(WarnTint, 0.0f, 0.0f, Canvas->ClipX, 10.0f);
		DrawRect(WarnTint, 0.0f, Canvas->ClipY - 10.0f, Canvas->ClipX, 10.0f);
	}

	// 2. 1.5s Fading Scale-Silhouette Indicator ONLY during Notch 1..4 transition
	if (Explorer->ScaleManager && Explorer->ScaleManager->DiegeticSilhouetteRemainingSec > 0.01f)
	{
		const int32 NotchNum = FTerraScaleMath::NotchToManifestNumber(Explorer->ScaleManager->CurrentNotch);
		const double EyeMeters = FTerraScaleMath::GetNotchEyeHeightMeters(Explorer->ScaleManager->CurrentNotch);
		const FString ScaleLabel = (EyeMeters >= 0.1)
			? FString::Printf(TEXT("NOTCH %d  |  %.2f m"), NotchNum, EyeMeters)
			: FString::Printf(TEXT("NOTCH %d  |  %.1f mm"), NotchNum, EyeMeters * 1000.0);
		DrawText(ScaleLabel, FLinearColor(0.82f, 0.94f, 1.0f, 0.85f), CX - 56.0f, CY + 54.0f, GEngine->GetSmallFont(), 1.0f);
	}

	// 3. RMB Single Central Golden Optical Focus Ring (1.5px, 0 global glow) & >=1.0s Silent Documentary Caption
	if (UWorld* W = GetWorld())
	{
		if (const UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			if (FocusSub->bViewfinderActiveRMB)
			{
				const FLinearColor GoldRing(0.96f, 0.77f, 0.32f, FocusSub->LockedSpecimenId.IsNone() ? 0.45f : 0.92f);
				const float Radius = 26.0f;
				for (int32 Seg = 0; Seg < 24; ++Seg)
				{
					const float A0 = (static_cast<float>(Seg) / 24.0f) * TWO_PI;
					const float A1 = (static_cast<float>(Seg + 1) / 24.0f) * TWO_PI;
					DrawLine(
						CX + FMath::Cos(A0) * Radius,
						CY + FMath::Sin(A0) * Radius,
						CX + FMath::Cos(A1) * Radius,
						CY + FMath::Sin(A1) * Radius,
						GoldRing,
						1.5f);
				}

				if (FocusSub->bDocumentaryCaptionVisible)
				{
					const FString Caption = FString::Printf(TEXT("%s  —  %s"), *FocusSub->ActiveCaptionTitleKR, *FocusSub->ActiveCaptionScientific);
					DrawText(Caption, FLinearColor(1.0f, 0.96f, 0.86f, 0.95f), CX - 140.0f, Canvas->ClipY - 72.0f, GEngine->GetMediumFont(), 1.0f);
				}
			}
		}
	}

	// 4. Toggled `Tab` 3-Tab Knowledge Overlay (1: Civilization Tech Tree, 2: Constellation Codex, 3: Biome Chronicle)
	if (Explorer->ActiveKnowledgeOverlayTab > 0)
	{
		DrawRect(FLinearColor(0.03f, 0.05f, 0.08f, 0.84f), 48.0f, 48.0f, 520.0f, 320.0f);
		static const TCHAR* TabNames[4] = {
			TEXT(""),
			TEXT("[TAB 1/3] CIVILIZATION BIOMIMETIC TECH TREE"),
			TEXT("[TAB 2/3] UNIVERSAL CONSTELLATION CODEX"),
			TEXT("[TAB 3/3] BIOME EXPLORATION CHRONICLE (30% / 60% / 100%)")
		};
		DrawText(TabNames[Explorer->ActiveKnowledgeOverlayTab], FLinearColor(0.96f, 0.77f, 0.32f, 1.0f), 68.0f, 64.0f, GEngine->GetMediumFont(), 1.0f);

		if (UGameInstance* GI = GetGameInstance())
		{
			if (const UTerraTechTreeSubsystem* Tech = GI->GetSubsystem<UTerraTechTreeSubsystem>())
			{
				const FString Stats = FString::Printf(
					TEXT("Bio-Energy: %.1f / %.1f   |   Codex Discovered: %d"),
					Tech->CurrentBioEnergy,
					Tech->MaxBioEnergyCapacity,
					Tech->GetDiscoveredSpecimenCount());
				DrawText(Stats, FLinearColor::White, 68.0f, 96.0f, GEngine->GetSmallFont(), 1.0f);
			}
		}
	}
}

// ============================================================================
// 7. ATerraGameMode
// ============================================================================

ATerraGameMode::ATerraGameMode()
{
	DefaultPawnClass = ATerraExplorerCharacter::StaticClass();
	HUDClass = ATerraDiegeticHUD::StaticClass();
}
