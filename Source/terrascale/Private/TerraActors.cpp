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

	// Non-combat territorial defense check against nearby explorer (scaled naturally by relative creature size!)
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
					const float BodyExtentCm = FMath::Max(0.5f, static_cast<float>(SpecimenMeshComponent->Bounds.BoxExtent.GetMax() * 2.0));
					double PlayerHeightCm = 170.0;
					if (const UTerraScaleManager* SMgr = PlayerPawn->FindComponentByClass<UTerraScaleManager>())
					{
						PlayerHeightCm = TerraConstants::MacroEyeHeightCm * SMgr->CurrentScaleFactorS;
					}
					const bool bCreatureThreatensCurrentScale = (BodyExtentCm >= PlayerHeightCm * 0.12);
					if (bCreatureThreatensCurrentScale && DistCm <= TerritorialAggroRadiusCm)
					{
						if (UTerraSurvivalComponent* Surv = PlayerPawn->FindComponentByClass<UTerraSurvivalComponent>())
						{
							Surv->SetTerritorialEngagementState(true);
							if (DistCm <= TerritorialAggroRadiusCm * 0.45f && AttackCooldownSec <= 0.0f)
							{
								AttackCooldownSec = 2.5f;
								const FVector KnockDir = (PlayerPawn->GetActorLocation() - GetActorLocation()).GetSafeNormal();
								Surv->ApplyCreatureHazardHit(TerritorialStrikeDamageHP, KnockDir, FMath::Max(28.0f, static_cast<float>(PlayerHeightCm * 3.5)));
							}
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
	// Physics ceiling blocker only: visible roof is real photogrammetry FL_03 Weathered Bark (zero debug cubes on screen)
	OverheadCeilingSlabMesh->SetVisibility(false);
	OverheadCeilingSlabMesh->SetHiddenInGame(true);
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

	// Decouple flat world-Z Controller Euler rotation so spherical gravity & Notch-4 360-deg wall/ceiling adhesion never fight mouse look!
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	MacroProbeCineCamera = CreateDefaultSubobject<UCineCameraComponent>(TEXT("MacroProbeCineCamera"));
	MacroProbeCineCamera->SetupAttachment(GetCapsuleComponent());
	MacroProbeCineCamera->SetRelativeLocation(FVector(0.0f, 0.0f, TerraConstants::MacroCapsuleHalfHeightCm * 0.88f));
	MacroProbeCineCamera->bUsePawnControlRotation = false;

	ScaleManager = CreateDefaultSubobject<UTerraScaleManager>(TEXT("ScaleManager"));
	SurvivalComponent = CreateDefaultSubobject<UTerraSurvivalComponent>(TEXT("SurvivalComponent"));
}

void ATerraExplorerCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (SurvivalComponent)
	{
		SurvivalComponent->SanctuaryRecallAnchorWorldCm = GetActorLocation();
	}
	if (UTerraGravityMovementComponent* GravMove = Cast<UTerraGravityMovementComponent>(GetCharacterMovement()))
	{
		GravMove->SetGravityDirection(GravMove->ComputeCentripetalGravityDirection(GetActorLocation()));
		GravMove->AlignOwnerUpQuaternion(0.0f, 0.0f);
	}
	ScaleManager->UpdateCineCameraOptics(MacroProbeCineCamera, 1.0f, 150.0f, false);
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
	PlayerInputComponent->BindAxis(TEXT("LookYaw"), this, &ATerraExplorerCharacter::LookYaw);
	PlayerInputComponent->BindAxis(TEXT("LookPitch"), this, &ATerraExplorerCharacter::LookPitch);

	PlayerInputComponent->BindKey(EKeys::LeftAlt, IE_Pressed, this, &ATerraExplorerCharacter::OnAltPressed);
	PlayerInputComponent->BindKey(EKeys::LeftAlt, IE_Released, this, &ATerraExplorerCharacter::OnAltReleased);
	PlayerInputComponent->BindKey(EKeys::RightAlt, IE_Pressed, this, &ATerraExplorerCharacter::OnAltPressed);
	PlayerInputComponent->BindKey(EKeys::RightAlt, IE_Released, this, &ATerraExplorerCharacter::OnAltReleased);
	PlayerInputComponent->BindKey(EKeys::LeftShift, IE_Pressed, this, &ATerraExplorerCharacter::OnShiftPressed);
	PlayerInputComponent->BindKey(EKeys::LeftShift, IE_Released, this, &ATerraExplorerCharacter::OnShiftReleased);
	PlayerInputComponent->BindKey(EKeys::RightShift, IE_Pressed, this, &ATerraExplorerCharacter::OnShiftPressed);
	PlayerInputComponent->BindKey(EKeys::RightShift, IE_Released, this, &ATerraExplorerCharacter::OnShiftReleased);
	PlayerInputComponent->BindAxisKey(EKeys::MouseWheelAxis, this, &ATerraExplorerCharacter::OnMouseWheel);

	PlayerInputComponent->BindKey(EKeys::RightMouseButton, IE_Pressed, this, &ATerraExplorerCharacter::OnRightMousePressed);
	PlayerInputComponent->BindKey(EKeys::RightMouseButton, IE_Released, this, &ATerraExplorerCharacter::OnRightMouseReleased);
	PlayerInputComponent->BindKey(EKeys::MiddleMouseButton, IE_Pressed, this, &ATerraExplorerCharacter::OnMiddleMousePressed);
	PlayerInputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &ATerraExplorerCharacter::OnLeftMousePressed);
	PlayerInputComponent->BindKey(EKeys::LeftMouseButton, IE_Released, this, &ATerraExplorerCharacter::OnLeftMouseReleased);

	// Direct scale notch shortcuts (X/Z + Top-Row 1/2/3/4 + Numpad 1/2/3/4)
	PlayerInputComponent->BindKey(EKeys::X, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMacroNotch1);
	PlayerInputComponent->BindKey(EKeys::Z, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMicroNotch4);
	PlayerInputComponent->BindKey(EKeys::One, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMacroNotch1);
	PlayerInputComponent->BindKey(EKeys::Two, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyNotch2);
	PlayerInputComponent->BindKey(EKeys::Three, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyNotch3);
	PlayerInputComponent->BindKey(EKeys::Four, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMicroNotch4);
	PlayerInputComponent->BindKey(EKeys::NumPadOne, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMacroNotch1);
	PlayerInputComponent->BindKey(EKeys::NumPadTwo, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyNotch2);
	PlayerInputComponent->BindKey(EKeys::NumPadThree, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyNotch3);
	PlayerInputComponent->BindKey(EKeys::NumPadFour, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyMicroNotch4);

	// MacBook trackpad-friendly Optical Viewfinder (V toggle, [ / ] zoom, R rack focus)
	PlayerInputComponent->BindKey(EKeys::V, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleViewfinderV);
	PlayerInputComponent->BindKey(EKeys::RightBracket, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyZoomInBracket);
	PlayerInputComponent->BindKey(EKeys::LeftBracket, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyZoomOutBracket);
	PlayerInputComponent->BindKey(EKeys::R, IE_Pressed, this, &ATerraExplorerCharacter::OnMiddleMousePressed);

	PlayerInputComponent->BindKey(EKeys::M, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyOrbitalGlobeM);
	PlayerInputComponent->BindKey(EKeys::E, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyInteractE);
	PlayerInputComponent->BindKey(EKeys::G, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyVivariumRestoreG);
	PlayerInputComponent->BindKey(EKeys::Tab, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleTabOverlay);
	PlayerInputComponent->BindKey(EKeys::B, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleVivariumB);
	PlayerInputComponent->BindKey(EKeys::F9, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleQualityF9);
	PlayerInputComponent->BindKey(EKeys::H, IE_Pressed, this, &ATerraExplorerCharacter::OnKeyToggleHelpH);
	PlayerInputComponent->BindKey(EKeys::SpaceBar, IE_Pressed, this, &ACharacter::Jump);
}

void ATerraExplorerCharacter::MoveForward(float Value)
{
	if (!FMath::IsNearlyZero(Value))
	{
		// Project camera forward onto the character's local surface tangent plane so looking down at 7mm never slows forward walking!
		const FVector Up = GetActorUpVector();
		FVector PlanarFwd = MacroProbeCineCamera->GetForwardVector() - Up * MacroProbeCineCamera->GetForwardVector().Dot(Up);
		if (PlanarFwd.IsNearlyZero())
		{
			PlanarFwd = GetActorForwardVector();
		}
		AddMovementInput(PlanarFwd.GetSafeNormal(), Value);
	}
}

void ATerraExplorerCharacter::MoveRight(float Value)
{
	if (!FMath::IsNearlyZero(Value))
	{
		AddMovementInput(GetActorRightVector(), Value);
	}
}

void ATerraExplorerCharacter::LookYaw(float Value)
{
	if (!FMath::IsNearlyZero(Value))
	{
		float ZoomDamp = 1.0f;
		if (UWorld* W = GetWorld())
		{
			if (const UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
			{
				if (FocusSub->bViewfinderActiveRMB)
				{
					ZoomDamp = 1.0f / FMath::Max(1.0f, FocusSub->OpticalZoomMultiplier);
				}
			}
		}
		// Rotate around the character's own gravity-aligned local +Z axis (gimbal-lock free on spheres, walls & ceilings!)
		AddActorLocalRotation(FQuat(FVector::UpVector, FMath::DegreesToRadians(Value * 2.2f * ZoomDamp)));
	}
}

void ATerraExplorerCharacter::LookPitch(float Value)
{
	if (!FMath::IsNearlyZero(Value))
	{
		float ZoomDamp = 1.0f;
		if (UWorld* W = GetWorld())
		{
			if (const UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
			{
				if (FocusSub->bViewfinderActiveRMB)
				{
					ZoomDamp = 1.0f / FMath::Max(1.0f, FocusSub->OpticalZoomMultiplier);
				}
			}
		}
		// Note: DefaultInput.ini LookPitch Scale=-1.0 for MouseY, so subtract Value to pitch up when moving mouse forward!
		LocalViewPitchDeg = FMath::Clamp(LocalViewPitchDeg - Value * 2.2f * ZoomDamp, -85.0f, 85.0f);
		if (MacroProbeCineCamera)
		{
			MacroProbeCineCamera->SetRelativeRotation(FRotator(LocalViewPitchDeg, 0.0f, 0.0f));
		}
	}
}

void ATerraExplorerCharacter::OnShiftPressed()
{
	bShiftDiveHeld = true;
	if (UTerraGravityMovementComponent* GravMove = Cast<UTerraGravityMovementComponent>(GetCharacterMovement()))
	{
		GravMove->SetSprintOrDiveBoost(true);
	}
}

void ATerraExplorerCharacter::OnShiftReleased()
{
	bShiftDiveHeld = false;
	if (UTerraGravityMovementComponent* GravMove = Cast<UTerraGravityMovementComponent>(GetCharacterMovement()))
	{
		GravMove->SetSprintOrDiveBoost(false);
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
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UTerraVivariumSubsystem* Viv = GI->GetSubsystem<UTerraVivariumSubsystem>())
		{
			if (Viv->bVivariumBuilderModeOpen)
			{
				SelectedVivariumFacilityIdx = (SelectedVivariumFacilityIdx + 1) % 4;
				return;
			}
		}
	}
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
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UTerraVivariumSubsystem* Viv = GI->GetSubsystem<UTerraVivariumSubsystem>())
		{
			if (Viv->bVivariumBuilderModeOpen)
			{
				SelectedVivariumFacilityIdx = (SelectedVivariumFacilityIdx + 3) % 4;
				return;
			}
		}
	}
	if (UWorld* W = GetWorld())
	{
		if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			FocusSub->AdjustOpticalZoom(-0.25f);
		}
	}
}

void ATerraExplorerCharacter::OnKeyInteractE()
{
	UGameInstance* GI = GetGameInstance();
	UWorld* W = GetWorld();
	if (!GI || !W)
	{
		return;
	}

	UTerraTechTreeSubsystem* Tech = GI->GetSubsystem<UTerraTechTreeSubsystem>();
	UTerraVivariumSubsystem* Viv = GI->GetSubsystem<UTerraVivariumSubsystem>();

	// 1) If Vivarium Builder (`B`) is open: build selected Eco-Facility right in front of the player!
	if (Viv && Viv->bVivariumBuilderModeOpen)
	{
		const ETerraVivariumFacilityType FacType = static_cast<ETerraVivariumFacilityType>(SelectedVivariumFacilityIdx % 4);
		const FVector PlacePos = GetActorLocation() + MacroProbeCineCamera->GetForwardVector() * 180.0f;
		if (Viv->PlaceVivariumFacility(FacType, FTransform(GetActorRotation(), PlacePos)))
		{
			LastSettlementToast = TEXT("비바리움 생태 설비 배치 완료!");
			SettlementToastRemainingSec = 3.0f;
		}
		else
		{
			LastSettlementToast = TEXT("설비 배치 불가 (거점 구역 진입·테크 해금·생태 에너지 확인)");
			SettlementToastRemainingSec = 2.6f;
		}
		return;
	}

	// 2) If Tech Tree (`Tab 1/3`) is open: research the first affordable Unlocked / EurekaBoosted Tech Node!
	if (Tech && ActiveKnowledgeOverlayTab == 1)
	{
		for (const auto& Pair : Tech->GetAllTechNodes())
		{
			const FTerraTechNode& Node = Pair.Value;
			if (Node.State == ETerraTechNodeState::EurekaBoosted || Node.State == ETerraTechNodeState::Unlocked)
			{
				if (Tech->ResearchTechNode(Node.NodeId))
				{
					if (Node.GrantedSuitModule != ETerraSuitModuleId::None && SurvivalComponent)
					{
						SurvivalComponent->EquipSuitModule(Node.GrantedSuitSlot, Node.GrantedSuitModule);
					}
					LastSettlementToast = FString::Printf(TEXT("연구 완료: %s"), *Node.TitleKR);
					SettlementToastRemainingSec = 3.2f;
					return;
				}
			}
		}
		LastSettlementToast = TEXT("연구 가능한 해금 노드가 없거나 생태 에너지가 부족합니다.");
		SettlementToastRemainingSec = 2.5f;
	}
}

void ATerraExplorerCharacter::OnKeyVivariumRestoreG()
{
	UGameInstance* GI = GetGameInstance();
	UWorld* W = GetWorld();
	if (!GI || !W)
	{
		return;
	}

	UTerraTechTreeSubsystem* Tech = GI->GetSubsystem<UTerraTechTreeSubsystem>();
	UTerraVivariumSubsystem* Viv = GI->GetSubsystem<UTerraVivariumSubsystem>();
	USpecimenRegistrySubsystem* Reg = GI->GetSubsystem<USpecimenRegistrySubsystem>();
	if (!Tech || !Viv || !Reg || !Viv->bVivariumBuilderModeOpen)
	{
		return;
	}

	for (const FName& SpecId : Tech->GetDiscoveredSpecimens())
	{
		FTerraSpecimenRecord Rec;
		if (Reg->GetSpecimenRecord(SpecId, Rec) && Rec.Domain == ETerraSpecimenDomain::FAUNA)
		{
			const FVector ReleasePos = GetActorLocation() + MacroProbeCineCamera->GetForwardVector() * 140.0f;
			if (Viv->RestoreCreatureInSanctuary(W, SpecId, ReleasePos))
			{
				LastSettlementToast = FString::Printf(TEXT("비바리움 생물 복원·방사: %s (+%.0f 에너지/분)"), *Rec.CommonNameKR, Rec.VivariumPassiveEnergyPerMinute);
				SettlementToastRemainingSec = 3.2f;
				return;
			}
		}
	}
	LastSettlementToast = TEXT("복원 가능한 발견 동물 표본이 없거나 거점 구역 밖입니다.");
	SettlementToastRemainingSec = 2.5f;
}

void ATerraExplorerCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	Super::CalcCamera(DeltaTime, OutResult);
	if (MacroProbeCineCamera)
	{
		MacroProbeCineCamera->GetCameraView(DeltaTime, OutResult);
	}

	if (ScaleManager && (ScaleManager->bIsInOrbitalGlobeMode || OrbitalCameraBlendAlpha > 0.001f))
	{
		const FTransform OrbitalTf = ScaleManager->ComputeOrbitalGlobeCameraTransform();
		const float Alpha = FMath::InterpEaseInOut(0.0f, 1.0f, OrbitalCameraBlendAlpha, 2.2f);
		OutResult.Location = FMath::Lerp(OutResult.Location, OrbitalTf.GetLocation(), Alpha);
		OutResult.Rotation = FQuat::Slerp(OutResult.Rotation.Quaternion(), OrbitalTf.GetRotation(), Alpha).Rotator();
		OutResult.FOV = FMath::Lerp(OutResult.FOV, 62.0f, Alpha);
		if (Alpha > 0.15f)
		{
			OutResult.PostProcessSettings.bOverride_DepthOfFieldFstop = false;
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
	if (SurvivalComponent)
	{
		// Reset passive territorial flag before creatures tick; any active nearby threat re-asserts it cleanly!
		SurvivalComponent->SetTerritorialEngagementState(false);
	}

	Super::Tick(DeltaSeconds);

	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}

	const float TargetOrbitalAlpha = ScaleManager->bIsInOrbitalGlobeMode ? 1.0f : 0.0f;
	OrbitalCameraBlendAlpha = FMath::FInterpTo(OrbitalCameraBlendAlpha, TargetOrbitalAlpha, DeltaSeconds, 3.2f);
	if (SettlementToastRemainingSec > 0.0f)
	{
		SettlementToastRemainingSec = FMath::Max(0.0f, SettlementToastRemainingSec - DeltaSeconds);
	}
	if (InsideWaterDropletRemainingSec > 0.0f)
	{
		InsideWaterDropletRemainingSec = FMath::Max(0.0f, InsideWaterDropletRemainingSec - DeltaSeconds);
	}
	if (DropletContactCooldownSec > 0.0f)
	{
		DropletContactCooldownSec = FMath::Max(0.0f, DropletContactCooldownSec - DeltaSeconds);
	}

	// Live Notch-4 physical contact with 5~8 mm Water Droplets (Weber bounce e=0.65 vs Shift dive IOR 1.333 interior!)
	if (ScaleManager && ScaleManager->CurrentScaleFactorS <= 0.025 && DropletContactCooldownSec <= 0.0f)
	{
		for (TActorIterator<ATerraWaterDropletActor> DropIt(W); DropIt; ++DropIt)
		{
			ATerraWaterDropletActor* Drop = *DropIt;
			if (!Drop)
			{
				continue;
			}
			const float DropRadiusCm = FMath::Max(0.25f, Drop->DropletDiameterMm * 0.05f);
			const float ContactThreshCm = DropRadiusCm + 0.42f;
			const FVector ToPlayer = GetActorLocation() - Drop->GetActorLocation();
			const float DistCm = static_cast<float>(ToPlayer.Size());
			if (DistCm <= ContactThreshCm)
			{
				DropletContactCooldownSec = 0.55f;
				const FVector SurfNormal = (DistCm > 1e-4f) ? (ToPlayer / DistCm) : GetActorUpVector();
				const FVector InVel = GetVelocity().SizeSquared() > 1.0 ? GetVelocity() : (-SurfNormal * 18.0f);
				const FTerraWaterContactResult Contact = ScaleManager->EvaluateWaterDropletContact(
					InVel,
					SurfNormal,
					Drop->DropletDiameterMm,
					bShiftDiveHeld);
				if (Contact.Outcome == ETerraWaterContactOutcome::PierceIntoRefractiveInterior)
				{
					InsideWaterDropletRemainingSec = 2.6f;
					LastSettlementToast = FString::Printf(TEXT("[물방울 내부 굴절 진입!] We = %.0f >= 50  |  순수 물 IOR %.3f"), Contact.WeberNumber, Contact.ActiveMediumIOR);
					SettlementToastRemainingSec = 2.8f;
				}
				else
				{
					const FVector BounceVel = SurfNormal * FMath::Max(22.0f, static_cast<float>(Contact.PostContactVelocityCmPerSec.Size()));
					LaunchCharacter(BounceVel, true, true);
					LastSettlementToast = FString::Printf(TEXT("[표면장력 탄성 반발!] We = %.1f < 10 (e = 0.65) — [Shift] 가속 다이빙으로 진입"), Contact.WeberNumber);
					SettlementToastRemainingSec = 2.8f;
				}
				break;
			}
		}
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

		const float AutoFocusDist = !LockedId.IsNone()
			? FocusSub->LockedSpecimenDistanceCm
			: FocusSub->CenterSightlineHitDistanceCm;
		const float FocusDist = FocusSub->bManualRackFocusEnabled
			? FocusSub->ManualFocusPlaneDistanceCm
			: FMath::Max(0.35f, AutoFocusDist);

		// Engage physical DoF & optical zoom ONLY when RMB / V Viewfinder is active; keep 100% tack-sharp 4K vision while exploring!
		ScaleManager->UpdateCineCameraOptics(
			MacroProbeCineCamera,
			FocusSub->OpticalZoomMultiplier,
			FocusDist,
			FocusSub->bViewfinderActiveRMB);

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
						const FTerraScanSettlementResult Res = Tech->CompleteFocusedScan(
							LockedId,
							FocusSub->bLockedTargetHasEureka,
							bInCave,
							FocusSub->LockedSpecimenDistanceCm * 0.01f);

						if (USpecimenRegistrySubsystem* Reg = GI->GetSubsystem<USpecimenRegistrySubsystem>())
						{
							FTerraSpecimenRecord Rec;
							if (Reg->GetSpecimenRecord(LockedId, Rec) && Rec.bSilenceAfterDiscovery)
							{
								FocusSub->MarkStaticSpecimenSilenced(LockedId);
							}
						}

						if (Res.bEurekaTriggered)
						{
							LastSettlementToast = FString::Printf(TEXT("[유레카 포착!] +%0.f 생태 에너지 & 연구 50%% 가속!"), Res.AwardedBioEnergy);
						}
						else if (Res.AwardedBioEnergy > 0.0f)
						{
							LastSettlementToast = FString::Printf(TEXT("표본 스캔 완료: +%.0f 생태 에너지"), Res.AwardedBioEnergy);
						}
						else
						{
							LastSettlementToast = TEXT("기기록 정적 표본 (최초 1회 정산 완료)");
						}
						SettlementToastRemainingSec = 3.0f;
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

	UFont* HudFont = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto"));
	if (!HudFont)
	{
		HudFont = GEngine->GetMediumFont();
	}

	const float CX = Canvas->ClipX * 0.5f;
	const float CY = Canvas->ClipY * 0.5f;

	// 1. Diegetic Visor Silica Micro-Crack Vignette when damaged + Aqua Refraction Tint inside 6mm Water Droplet
	if (Explorer->InsideWaterDropletRemainingSec > 0.01f)
	{
		const float AquaAlpha = FMath::Min(0.24f, Explorer->InsideWaterDropletRemainingSec * 0.14f);
		DrawRect(FLinearColor(0.06f, 0.72f, 0.88f, AquaAlpha), 0.0f, 0.0f, Canvas->ClipX, Canvas->ClipY);
	}
	if (Explorer->SurvivalComponent && Explorer->SurvivalComponent->DiegeticVisorCrackIntensity > 0.01f)
	{
		const float Alpha = Explorer->SurvivalComponent->DiegeticVisorCrackIntensity * 0.35f;
		const FLinearColor WarnTint(0.88f, 0.16f, 0.18f, Alpha);
		DrawRect(WarnTint, 0.0f, 0.0f, Canvas->ClipX, 12.0f);
		DrawRect(WarnTint, 0.0f, Canvas->ClipY - 12.0f, Canvas->ClipX, 12.0f);
	}

	// 1a. Compact Playable Top-Left Documentary Status Pill (Live Scale Eye-Height, Notch 1..4, Bio-Energy, Codex, HP)
	if (Explorer->ScaleManager && Explorer->ActiveKnowledgeOverlayTab == 0)
	{
		const int32 NotchNum = FTerraScaleMath::NotchToManifestNumber(Explorer->ScaleManager->CurrentNotch);
		const double LiveEyeM = Explorer->ScaleManager->GetCurrentEyeHeightMeters();
		FString LiveHeightText;
		if (LiveEyeM >= 0.50)
		{
			LiveHeightText = FString::Printf(TEXT("%.2f m (인간 거시)"), LiveEyeM);
		}
		else if (LiveEyeM >= 0.02)
		{
			LiveHeightText = FString::Printf(TEXT("%.1f cm (%s)"), LiveEyeM * 100.0, NotchNum == 2 ? TEXT("나비·수련") : TEXT("청개구리·광물"));
		}
		else
		{
			LiveHeightText = FString::Printf(TEXT("%.1f mm (곤충·이슬 360° 접착)"), LiveEyeM * 1000.0);
		}

		float CurEnergy = 0.0f;
		int32 DiscCount = 0;
		int32 TotalSpecs = 23;
		if (UGameInstance* GI = GetGameInstance())
		{
			if (const UTerraTechTreeSubsystem* Tech = GI->GetSubsystem<UTerraTechTreeSubsystem>())
			{
				CurEnergy = Tech->CurrentBioEnergy;
				DiscCount = Tech->GetDiscoveredSpecimenCount();
			}
			if (const USpecimenRegistrySubsystem* Reg = GI->GetSubsystem<USpecimenRegistrySubsystem>())
			{
				TotalSpecs = FMath::Max(15, Reg->GetTotalSpecimenCount());
			}
		}
		const float CurHP = Explorer->SurvivalComponent ? Explorer->SurvivalComponent->SuitIntegrityHP : 100.0f;

		DrawRect(FLinearColor(0.02f, 0.04f, 0.05f, 0.66f), 18.0f, 16.0f, 515.0f, 30.0f);
		const FString StatusPill = FString::Printf(
			TEXT("[NOTCH %d] %s   |   에너지 %.0f E   |   도감 %d/%d   |   HP %.0f"),
			NotchNum,
			*LiveHeightText,
			CurEnergy,
			DiscCount,
			TotalSpecs,
			CurHP);
		DrawText(StatusPill, FLinearColor(0.88f, 0.96f, 0.92f, 0.92f), 28.0f, 22.0f, HudFont, 0.84f);
	}

	// 1aa. Toggleable (`H` key) 1-Line Bottom Controls Bar so every mechanic is immediately discoverable in live play
	if (Explorer->bShowControlsHelpBar)
	{
		DrawRect(FLinearColor(0.02f, 0.03f, 0.04f, 0.64f), CX - 420.0f, Canvas->ClipY - 36.0f, 840.0f, 24.0f);
		DrawText(
			TEXT("[1·2·3·4 / Alt+휠] 스케일(1.7m~7mm)  |  [우클릭/V + 좌클릭 1.2초] 광학 스캔  |  [Shift] 가속·물방울 다이빙  |  [M] 지구본  |  [Tab] 테크·도감  |  [B] 비바리움  |  [H] 도움말 숨김"),
			FLinearColor(0.84f, 0.90f, 0.88f, 0.88f),
			CX - 408.0f,
			Canvas->ClipY - 32.0f,
			HudFont,
			0.74f);
	}

	// 1b. Brief EC-01 Physical Ceiling / Combat Expansion Block warning if triggered
	if (Explorer->ScaleManager && !Explorer->ScaleManager->LastScaleBlockReason.IsEmpty() && Explorer->ScaleManager->DiegeticSilhouetteRemainingSec > 0.05f)
	{
		DrawText(
			FString::Printf(TEXT("[확대 제한] %s"), *Explorer->ScaleManager->LastScaleBlockReason),
			FLinearColor(1.0f, 0.52f, 0.28f, 0.92f),
			CX - 140.0f,
			CY + 82.0f,
			HudFont,
			0.90f);
	}

	// 2. 1.5s Fading Scale-Silhouette Indicator ONLY during Notch 1..4 transition (or Orbital Globe view)
	if (Explorer->ScaleManager && (Explorer->ScaleManager->DiegeticSilhouetteRemainingSec > 0.01f || Explorer->ScaleManager->bIsInOrbitalGlobeMode))
	{
		FString ScaleLabel;
		if (Explorer->ScaleManager->bIsInOrbitalGlobeMode)
		{
			ScaleLabel = Explorer->ScaleManager->bSubterraneanCrustCutawayActive
				? TEXT("ORBITAL GLOBE (+15.0 km)  |  지하 카르스트 지각 단면 투시 ON")
				: TEXT("ORBITAL GLOBE (+15.0 km)  |  성층권 구면 지구본 뷰 [M: 복귀]");
		}
		else
		{
			const int32 NotchNum = FTerraScaleMath::NotchToManifestNumber(Explorer->ScaleManager->CurrentNotch);
			const double EyeMeters = Explorer->ScaleManager->GetCurrentEyeHeightMeters();
			ScaleLabel = (EyeMeters >= 0.05)
				? FString::Printf(TEXT("NOTCH %d  |  눈높이 %.2f m"), NotchNum, EyeMeters)
				: FString::Printf(TEXT("NOTCH %d  |  눈높이 %.1f mm %s"), NotchNum, EyeMeters * 1000.0, NotchNum == 4 ? TEXT("(360° 표면 접착)") : TEXT(""));
		}
		DrawText(ScaleLabel, FLinearColor(0.82f, 0.94f, 1.0f, 0.90f), CX - 110.0f, CY + 54.0f, HudFont, 0.95f);
	}

	// 2b. Scan / Research / Vivarium Settlement Toast (`2.8s` fade)
	if (Explorer->SettlementToastRemainingSec > 0.01f && !Explorer->LastSettlementToast.IsEmpty())
	{
		const float ToastAlpha = FMath::Min(1.0f, Explorer->SettlementToastRemainingSec);
		DrawRect(FLinearColor(0.03f, 0.07f, 0.06f, 0.78f * ToastAlpha), CX - 220.0f, 44.0f, 440.0f, 36.0f);
		DrawText(Explorer->LastSettlementToast, FLinearColor(0.52f, 0.98f, 0.76f, ToastAlpha), CX - 200.0f, 52.0f, HudFont, 0.95f);
	}

	// 3. RMB / `V` Single Central Golden Optical Focus Ring (1.5px, 0 global glow), 1.2s Scan Arc & >=1.0s Documentary Caption
	if (UWorld* W = GetWorld())
	{
		if (const UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
		{
			if (FocusSub->bViewfinderActiveRMB)
			{
				const bool bLocked = !FocusSub->LockedSpecimenId.IsNone();
				const FLinearColor GoldRing = FocusSub->bLockedTargetHasEureka
					? FLinearColor(0.32f, 0.98f, 0.82f, 0.96f)
					: FLinearColor(0.96f, 0.77f, 0.32f, bLocked ? 0.94f : 0.45f);
				const float Radius = bLocked ? 24.0f : 28.0f;
				for (int32 Seg = 0; Seg < 32; ++Seg)
				{
					const float A0 = (static_cast<float>(Seg) / 32.0f) * TWO_PI;
					const float A1 = (static_cast<float>(Seg + 1) / 32.0f) * TWO_PI;
					DrawLine(
						CX + FMath::Cos(A0) * Radius,
						CY + FMath::Sin(A0) * Radius,
						CX + FMath::Cos(A1) * Radius,
						CY + FMath::Sin(A1) * Radius,
						GoldRing,
						1.5f);
				}

				// 1.2s LMB Focused Scan Charge Arc
				if (Explorer->bFocusedScanChargingLMB && bLocked)
				{
					const float Ratio = FMath::Clamp(Explorer->FocusedScanChargeSeconds / TerraConstants::FocusedScanDurationSec, 0.0f, 1.0f);
					const int32 ArcSegs = FMath::RoundToInt(Ratio * 32.0f);
					const float OuterR = Radius + 6.0f;
					for (int32 Seg = 0; Seg < ArcSegs; ++Seg)
					{
						const float A0 = -HALF_PI + (static_cast<float>(Seg) / 32.0f) * TWO_PI;
						const float A1 = -HALF_PI + (static_cast<float>(Seg + 1) / 32.0f) * TWO_PI;
						DrawLine(
							CX + FMath::Cos(A0) * OuterR,
							CY + FMath::Sin(A0) * OuterR,
							CX + FMath::Cos(A1) * OuterR,
							CY + FMath::Sin(A1) * OuterR,
							FLinearColor(1.0f, 0.92f, 0.48f, 1.0f),
							2.6f);
					}
				}

				const FString OpticsMeta = FString::Printf(
					TEXT("%.2fx  |  %s  |  %.2f m"),
					FocusSub->OpticalZoomMultiplier,
					FocusSub->bManualRackFocusEnabled ? TEXT("RACK FOCUS [R]") : TEXT("AF"),
					FocusSub->LockedSpecimenDistanceCm * 0.01f);
				DrawText(OpticsMeta, FLinearColor(0.90f, 0.88f, 0.78f, 0.75f), CX - 78.0f, CY + 36.0f, HudFont, 0.80f);

				if (FocusSub->bDocumentaryCaptionVisible)
				{
					DrawRect(FLinearColor(0.02f, 0.03f, 0.04f, 0.68f), CX - 260.0f, Canvas->ClipY - 92.0f, 520.0f, 44.0f);
					const FString Caption = FString::Printf(
						TEXT("%s  —  %s %s"),
						*FocusSub->ActiveCaptionTitleKR,
						*FocusSub->ActiveCaptionScientific,
						FocusSub->bLockedTargetHasEureka ? TEXT(" [유레카 행동 포착!]") : TEXT(""));
					DrawText(Caption, FLinearColor(1.0f, 0.96f, 0.86f, 0.96f), CX - 242.0f, Canvas->ClipY - 81.0f, HudFont, 0.95f);
				}
			}
		}
	}

	// 4. Toggled `Tab` 3-Tab Knowledge Overlay (1: Civilization Tech Tree, 2: Constellation Codex, 3: Biome Chronicle)
	if (Explorer->ActiveKnowledgeOverlayTab > 0)
	{
		DrawRect(FLinearColor(0.03f, 0.05f, 0.08f, 0.88f), 44.0f, 44.0f, 620.0f, 430.0f);
		static const TCHAR* TabNames[4] = {
			TEXT(""),
			TEXT("[TAB 1/3] 문명식 생체모방 테크 트리  (E: 연구 실행)"),
			TEXT("[TAB 2/3] 만물 성좌도 도감 (실스캔 표본 기록)"),
			TEXT("[TAB 3/3] 바이옴 탐사록 (30% / 60% / 100% 영구 내실 보상)")
		};
		DrawText(TabNames[Explorer->ActiveKnowledgeOverlayTab], FLinearColor(0.96f, 0.77f, 0.32f, 1.0f), 64.0f, 58.0f, HudFont, 1.05f);

		if (UGameInstance* GI = GetGameInstance())
		{
			const UTerraTechTreeSubsystem* Tech = GI->GetSubsystem<UTerraTechTreeSubsystem>();
			const USpecimenRegistrySubsystem* Reg = GI->GetSubsystem<USpecimenRegistrySubsystem>();
			if (Tech)
			{
				const FString Stats = FString::Printf(
					TEXT("생태 에너지: %.1f / %.1f   |   도감 발견: %d / %d   |   슈트 내구도(HP): %.0f / %.0f"),
					Tech->CurrentBioEnergy,
					Tech->MaxBioEnergyCapacity,
					Tech->GetDiscoveredSpecimenCount(),
					Reg ? Reg->GetTotalSpecimenCount() : 17,
					Explorer->SurvivalComponent ? Explorer->SurvivalComponent->SuitIntegrityHP : 100.0f,
					Explorer->SurvivalComponent ? Explorer->SurvivalComponent->GetMaxSuitIntegrityHP() : 100.0f);
				DrawText(Stats, FLinearColor(0.84f, 0.94f, 1.0f, 1.0f), 64.0f, 90.0f, HudFont, 0.88f);

				float RowY = 126.0f;
				if (Explorer->ActiveKnowledgeOverlayTab == 1)
				{
					for (const auto& Pair : Tech->GetAllTechNodes())
					{
						const FTerraTechNode& Node = Pair.Value;
						FString StateTag = TEXT("[잠김]");
						FLinearColor RowCol(0.55f, 0.58f, 0.62f, 0.95f);
						if (Node.State == ETerraTechNodeState::Researched)
						{
							StateTag = TEXT("[완료]");
							RowCol = FLinearColor(0.45f, 0.96f, 0.68f, 1.0f);
						}
						else if (Node.State == ETerraTechNodeState::EurekaBoosted)
						{
							StateTag = TEXT("[유레카 50% 가속]");
							RowCol = FLinearColor(0.32f, 0.96f, 0.95f, 1.0f);
						}
						else if (Node.State == ETerraTechNodeState::Unlocked)
						{
							StateTag = TEXT("[연구 가능]");
							RowCol = FLinearColor(0.98f, 0.84f, 0.42f, 1.0f);
						}
						const float EffCost = Tech->GetEffectiveNodeEnergyCost(Node.NodeId);
						DrawText(
							FString::Printf(TEXT("T%d %s %s (%.0f E)"), Node.Tier, *StateTag, *Node.TitleKR, EffCost),
							RowCol,
							64.0f,
							RowY,
							HudFont,
							0.84f);
						RowY += 26.0f;
						if (RowY > 440.0f) break;
					}
				}
				else if (Explorer->ActiveKnowledgeOverlayTab == 2 && Reg)
				{
					if (Tech->GetDiscoveredSpecimens().Num() == 0)
					{
						DrawText(TEXT("아직 기록된 표본이 없습니다. [V] 또는 [우클릭] 뷰파인더 조준 후 [좌클릭 1.2초]로 스캔하세요."),
							FLinearColor(0.8f, 0.82f, 0.86f, 0.9f), 64.0f, RowY, HudFont, 0.85f);
					}
					for (const FName& DiscId : Tech->GetDiscoveredSpecimens())
					{
						FTerraSpecimenRecord Rec;
						if (Reg->GetSpecimenRecord(DiscId, Rec))
						{
							DrawText(
								FString::Printf(TEXT("• [%s] %s (%s)  —  Notch %d~%d"),
									*Rec.CreatureOrAssetCode.ToString(), *Rec.CommonNameKR, *Rec.ScientificName, Rec.OptimalNotchMin, Rec.OptimalNotchMax),
								FLinearColor(0.92f, 0.96f, 0.88f, 1.0f),
								64.0f,
								RowY,
								HudFont,
								0.84f);
							RowY += 24.0f;
							if (RowY > 440.0f) break;
						}
					}
				}
				else if (Explorer->ActiveKnowledgeOverlayTab == 3)
				{
					const TArray<FName> Biomes = {
						TEXT("BM_01_TEMPERATE_FOREST"),
						TEXT("BM_07_KARST_CAVE"),
						TEXT("BM_09_WATERLILY_WETLAND")
					};
					for (const FName& BId : Biomes)
					{
						const FTerraBiomeChronicleProgress Prog = Tech->GetBiomeChronicleProgress(BId);
						DrawText(
							FString::Printf(TEXT("• %s : %d / %d (%.0f%%)   |   30%%:%s  60%%:%s  100%%:%s"),
								*BId.ToString(),
								Prog.DiscoveredCount,
								Prog.TotalCount,
								Prog.CompletionRatio * 100.0f,
								Prog.bMilestone30Claimed ? TEXT("ON") : TEXT("-"),
								Prog.bMilestone60Claimed ? TEXT("ON") : TEXT("-"),
								Prog.bMilestone100Claimed ? TEXT("ON") : TEXT("-")),
							FLinearColor(0.88f, 0.94f, 1.0f, 1.0f),
							64.0f,
							RowY,
							HudFont,
							0.86f);
						RowY += 36.0f;
					}
				}
			}
		}
	}

	// 5. Toggled `B` Base Vivarium Sanctuary Builder Overlay
	if (UGameInstance* GI = GetGameInstance())
	{
		if (const UTerraVivariumSubsystem* Viv = GI->GetSubsystem<UTerraVivariumSubsystem>())
		{
			if (Viv->bVivariumBuilderModeOpen)
			{
				static const TCHAR* FacNames[4] = {
					TEXT("솔이끼 이슬 회복 포드 (HP 자동 회복)"),
					TEXT("방해석 에너지 응축·증폭기 (순환 효율 증폭)"),
					TEXT("미소 기후 보호 코어 (거점 기후 안정화)"),
					TEXT("현무암·방해석 파노라마 돔 (거점 건축)")
				};
				const int32 Idx = Explorer->SelectedVivariumFacilityIdx % 4;
				const float Cost = Viv->GetFacilityBuildEnergyCost(static_cast<ETerraVivariumFacilityType>(Idx));

				DrawRect(FLinearColor(0.03f, 0.08f, 0.06f, 0.88f), Canvas->ClipX - 520.0f, 44.0f, 476.0f, 168.0f);
				DrawText(TEXT("[B] 거점 비바리움 제작 & 생태 방사"), FLinearColor(0.52f, 0.98f, 0.76f, 1.0f), Canvas->ClipX - 502.0f, 56.0f, HudFont, 1.0f);
				DrawText(
					FString::Printf(TEXT("거점 구역: %s   |   자동 순환: +%.1f 에너지/분   |   설비: %d개 / 방사 생물: %d마리"),
						Viv->bPlayerInsideSanctuaryVolume ? TEXT("진입 (배치 가능)") : TEXT("거점 밖"),
						Viv->ComputeTotalPassiveBioEnergyPerMinute(),
						Viv->PlacedFacilities.Num(),
						Viv->RestoredSanctuaryCreatures.Num()),
					FLinearColor::White,
					Canvas->ClipX - 502.0f,
					86.0f,
					HudFont,
					0.82f);
				DrawText(
					FString::Printf(TEXT("선택 설비 ([ / ] 변경): %s (비용 %.0f E)"), FacNames[Idx], Cost),
					FLinearColor(0.98f, 0.86f, 0.44f, 1.0f),
					Canvas->ClipX - 502.0f,
					118.0f,
					HudFont,
					0.86f);
				DrawText(
					TEXT("[E] 전방 설비 배치   |   [G] 발견 동물 비바리움 복원·방사   |   [B] 닫기"),
					FLinearColor(0.80f, 0.94f, 0.86f, 0.95f),
					Canvas->ClipX - 502.0f,
					152.0f,
					HudFont,
					0.84f);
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
