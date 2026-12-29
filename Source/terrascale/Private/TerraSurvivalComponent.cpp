// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraSurvivalComponent.h"
#include "TerraScaleManager.h"
#include "TerraActors.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

UTerraSurvivalComponent::UTerraSurvivalComponent()
{
	PrimaryComponentTick.bCanEverTick = true;

	EquippedSuitModules.Add(ETerraSuitSlot::Slot1_SurfaceAdhesion, ETerraSuitModuleId::None);
	EquippedSuitModules.Add(ETerraSuitSlot::Slot2_HydroBuoyancy, ETerraSuitModuleId::None);
	EquippedSuitModules.Add(ETerraSuitSlot::Slot3_OpticsAndBiolum, ETerraSuitModuleId::None);
	EquippedSuitModules.Add(ETerraSuitSlot::Slot4_AerialGlider, ETerraSuitModuleId::None);
	EquippedSuitModules.Add(ETerraSuitSlot::Slot5_MineralCarapace, ETerraSuitModuleId::None);
	EquippedSuitModules.Add(ETerraSuitSlot::Slot6_MicroVibrationSense, ETerraSuitModuleId::None);
	EquippedSuitModules.Add(ETerraSuitSlot::Slot7_NonLethalDefenseEvasion, ETerraSuitModuleId::None);
}

void UTerraSurvivalComponent::EquipSuitModule(ETerraSuitSlot Slot, ETerraSuitModuleId ModuleId)
{
	EquippedSuitModules.Add(Slot, ModuleId);
	if (ModuleId == ETerraSuitModuleId::SurfaceTensionElasticShield)
	{
		bSurfaceTensionShieldCharged = true;
		ShieldRechargeRemainingSec = 0.0f;
	}
}

bool UTerraSurvivalComponent::HasSuitModuleEquipped(ETerraSuitModuleId ModuleId) const
{
	for (const TPair<ETerraSuitSlot, ETerraSuitModuleId>& Pair : EquippedSuitModules)
	{
		if (Pair.Value == ModuleId)
		{
			return true;
		}
	}
	return false;
}

bool UTerraSurvivalComponent::CanExpandScaleNow(FString& OutBlockReason) const
{
	if (bInActiveTerritorialEngagement)
	{
		OutBlockReason = TEXT("COMBAT_TERRITORIAL_ENGAGEMENT_BLOCKS_EXPANSION");
		return false;
	}
	if (CombatScaleLockRemainingSec > 0.0f)
	{
		OutBlockReason = FString::Printf(TEXT("COMBAT_RECENT_HIT_COOLDOWN_%.1fs"), CombatScaleLockRemainingSec);
		return false;
	}
	return true;
}

void UTerraSurvivalComponent::SetTerritorialEngagementState(bool bEngaged)
{
	// Optical Camouflage or Pheromone Decoy suppresses passive territorial aggro lock unless directly struck
	if (bEngaged && (HasSuitModuleEquipped(ETerraSuitModuleId::OpticalCamouflageCloak)
		|| HasSuitModuleEquipped(ETerraSuitModuleId::LadybugPheromoneDecoy)))
	{
		bInActiveTerritorialEngagement = false;
		return;
	}
	bInActiveTerritorialEngagement = bEngaged;
}

float UTerraSurvivalComponent::ApplyCreatureHazardHit(float RawDamageHP, const FVector& KnockbackDirectionWorld, float KnockbackSpeedCmPerSec)
{
	AActor* Owner = GetOwner();
	const FVector SafeKnockDir = KnockbackDirectionWorld.IsNearlyZero() ? FVector::BackwardVector : KnockbackDirectionWorld.GetSafeNormal();

	// Engage 4.0s anti-cheat upward scale lock & cancel any charging macro expansion immediately!
	CombatScaleLockRemainingSec = 4.0f;
	if (Owner)
	{
		if (UTerraScaleManager* ScaleMgr = Owner->FindComponentByClass<UTerraScaleManager>())
		{
			ScaleMgr->NotifyDamageTakenDuringTransition();
		}
		if (ACharacter* Char = Cast<ACharacter>(Owner))
		{
			if (UCharacterMovementComponent* Move = Char->GetCharacterMovement())
			{
				Move->AddImpulse(SafeKnockDir * KnockbackSpeedCmPerSec, true);
			}
		}
	}

	// Slot-7 Surface-Tension Elastic Shield absorbs 1 strike with 0 HP damage and elastic rebound
	if (HasSuitModuleEquipped(ETerraSuitModuleId::SurfaceTensionElasticShield) && bSurfaceTensionShieldCharged)
	{
		bSurfaceTensionShieldCharged = false;
		ShieldRechargeRemainingSec = 12.0f;
		DiegeticVisorCrackIntensity = FMath::Max(DiegeticVisorCrackIntensity, 0.22f);
		OnSuitDamaged.Broadcast(SuitIntegrityHP, 0.0f, true);
		return 0.0f;
	}

	const float AppliedDamage = FMath::Max(0.0f, RawDamageHP);
	SuitIntegrityHP = FMath::Clamp(SuitIntegrityHP - AppliedDamage, 0.0f, GetMaxSuitIntegrityHP());
	const float MissingRatio = 1.0f - (SuitIntegrityHP / FMath::Max(1.0f, GetMaxSuitIntegrityHP()));
	DiegeticVisorCrackIntensity = FMath::Clamp(0.35f + MissingRatio * 0.65f, 0.0f, 1.0f);

	OnSuitDamaged.Broadcast(SuitIntegrityHP, AppliedDamage, false);

	if (SuitIntegrityHP <= 0.0f)
	{
		TriggerTunEmergencyRecall();
	}

	return AppliedDamage;
}

void UTerraSurvivalComponent::RestoreSuitIntegrity(float HealAmountHP)
{
	if (HealAmountHP <= 0.0f)
	{
		return;
	}
	SuitIntegrityHP = FMath::Clamp(SuitIntegrityHP + HealAmountHP, 0.0f, GetMaxSuitIntegrityHP());
	if (SuitIntegrityHP >= GetMaxSuitIntegrityHP() * 0.85f)
	{
		DiegeticVisorCrackIntensity = 0.0f;
	}
}

void UTerraSurvivalComponent::ApplyBiomeChroniclePermanentBonus(float BonusMaxHP, float BonusMaxStamina)
{
	ChronicleBonusMaxHP = FMath::Max(0.0f, ChronicleBonusMaxHP + BonusMaxHP);
	MaxStamina = FMath::Max(100.0f, MaxStamina + BonusMaxStamina);
	SuitIntegrityHP = FMath::Min(GetMaxSuitIntegrityHP(), SuitIntegrityHP + BonusMaxHP);
	CurrentStamina = MaxStamina;
}

void UTerraSurvivalComponent::TriggerTunEmergencyRecall()
{
	++TunEmergencyRecallCount;
	CombatScaleLockRemainingSec = 0.0f;
	bInActiveTerritorialEngagement = false;
	SuitIntegrityHP = GetMaxSuitIntegrityHP() * 0.60f;
	DiegeticVisorCrackIntensity = 0.15f;

	if (AActor* Owner = GetOwner())
	{
		Owner->SetActorLocation(SanctuaryRecallAnchorWorldCm, false, nullptr, ETeleportType::TeleportPhysics);
		if (UTerraScaleManager* ScaleMgr = Owner->FindComponentByClass<UTerraScaleManager>())
		{
			ScaleMgr->RequestScaleNotch(ETerraScaleNotch::Notch1_Macro_170cm, true);
		}
	}

	OnTunEmergencyRecall.Broadcast(SanctuaryRecallAnchorWorldCm);
}

int32 UTerraSurvivalComponent::BroadcastMacroPresenceToMicroFauna(float AlertRadiusCm)
{
	AActor* Owner = GetOwner();
	UWorld* World = GetWorld();
	if (!Owner || !World)
	{
		return 0;
	}

	if (const UTerraScaleManager* ScaleMgr = Owner->FindComponentByClass<UTerraScaleManager>())
	{
		if (ScaleMgr->CurrentNotch != ETerraScaleNotch::Notch1_Macro_170cm)
		{
			return 0;
		}
	}

	int32 EvadedCount = 0;
	const FVector Origin = Owner->GetActorLocation();
	const double RadiusSq = static_cast<double>(AlertRadiusCm) * static_cast<double>(AlertRadiusCm);

	for (TActorIterator<ATerraSpecimenActor> It(World); It; ++It)
	{
		ATerraSpecimenActor* SpecActor = *It;
		if (SpecActor && FVector::DistSquared(SpecActor->GetActorLocation(), Origin) <= RadiusSq)
		{
			if (SpecActor->TriggerMacroShadowVibrationEvasion(Origin))
			{
				++EvadedCount;
			}
		}
	}
	return EvadedCount;
}

void UTerraSurvivalComponent::TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (CombatScaleLockRemainingSec > 0.0f)
	{
		CombatScaleLockRemainingSec = FMath::Max(0.0f, CombatScaleLockRemainingSec - DeltaTime);
	}

	if (!bSurfaceTensionShieldCharged && HasSuitModuleEquipped(ETerraSuitModuleId::SurfaceTensionElasticShield))
	{
		ShieldRechargeRemainingSec = FMath::Max(0.0f, ShieldRechargeRemainingSec - DeltaTime);
		if (ShieldRechargeRemainingSec <= 0.0f)
		{
			bSurfaceTensionShieldCharged = true;
		}
	}

	if (DiegeticVisorCrackIntensity > 0.0f && SuitIntegrityHP > GetMaxSuitIntegrityHP() * 0.45f)
	{
		DiegeticVisorCrackIntensity = FMath::Max(0.0f, DiegeticVisorCrackIntensity - DeltaTime * 0.18f);
	}
}
