// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TerraTypes.h"
#include "TerraSurvivalComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnTerraSuitDamagedSignature, float, CurrentHP, float, DamageApplied, bool, bAbsorbedBySurfaceTensionShield);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnTerraTunEmergencyRecallSignature, FVector, RecallSafeLocationCm);

/**
 * Non-Combat Biomimetic Suit Survival & Giant-Expansion Cheat Prevention Component:
 *   - Strictly zero offensive weapon components.
 *   - Manages `SuitIntegrityHP`, `MaxStamina`, and 7 Biomimetic Suit Slots (Slot 7 houses non-lethal
 *     Surface-Tension Elastic Shield, Optical Camouflage Cloak, and Ladybug Pheromone Decoy).
 *   - Processes territorial/active-hazard creature strikes (`SuitIntegrityHP` reduction + elastic knockback;
 *     1-hit zero-damage absorption when `SurfaceTensionElasticShield` is charged).
 *   - Blocks macro scale expansion during active combat/recent damage (`CombatScaleLockRemainingSec > 0`)
 *     and cancels any in-progress upward scale transition immediately when hit.
 *   - Triggers Cryptobiosis (`Tun` State) Emergency Capsule Recall upon `SuitIntegrityHP <= 0`.
 */
UCLASS(ClassGroup = (TerraScale), meta = (BlueprintSpawnableComponent))
class TERRASCALE_API UTerraSurvivalComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTerraSurvivalComponent();

	virtual void TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Survival")
	float BaseMaxSuitIntegrityHP = 100.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Survival")
	float ChronicleBonusMaxHP = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Survival")
	float SuitIntegrityHP = 100.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|Survival")
	float MaxStamina = 100.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Survival")
	float CurrentStamina = 100.0f;

	/** 7 Biomimetic Suit Slots (`Slot 1..7`). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|SuitSlots")
	TMap<ETerraSuitSlot, ETerraSuitModuleId> EquippedSuitModules;

	/** True when Slot-7 `SurfaceTensionElasticShield` is charged and ready to absorb 1 hazard strike. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|SuitSlots")
	bool bSurfaceTensionShieldCharged = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|SuitSlots")
	float ShieldRechargeRemainingSec = 0.0f;

	/** Remaining seconds of upward scale-expansion lock after territorial engagement / taking damage. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|CombatScaleLock")
	float CombatScaleLockRemainingSec = 0.0f;

	/** True when inside a hostile creature's active territorial aggro zone on open ground. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|CombatScaleLock")
	bool bInActiveTerritorialEngagement = false;

	/** Diegetic visor silica micro-crack & peripheral crimson vignette pulse (`0.0 = Zero-HUD clean`). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|DiegeticFeedback")
	float DiegeticVisorCrackIntensity = 0.0f;

	/** Count of Cryptobiosis (`Tun`) Emergency Capsule Recalls triggered when HP reached 0. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|TunRecall")
	int32 TunEmergencyRecallCount = 0;

	/** Safe Vivarium Sanctuary anchor used when `Tun` Emergency Capsule Recall activates. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TerraScale|TunRecall")
	FVector SanctuaryRecallAnchorWorldCm = FVector(0.0, 0.0, TerraConstants::PlanetRadiusCm + 200.0);

	UPROPERTY(BlueprintAssignable, Category = "TerraScale|Events")
	FOnTerraSuitDamagedSignature OnSuitDamaged;

	UPROPERTY(BlueprintAssignable, Category = "TerraScale|Events")
	FOnTerraTunEmergencyRecallSignature OnTunEmergencyRecall;

	UFUNCTION(BlueprintPure, Category = "TerraScale|Survival")
	float GetMaxSuitIntegrityHP() const { return BaseMaxSuitIntegrityHP + ChronicleBonusMaxHP; }

	UFUNCTION(BlueprintCallable, Category = "TerraScale|SuitSlots")
	void EquipSuitModule(ETerraSuitSlot Slot, ETerraSuitModuleId ModuleId);

	UFUNCTION(BlueprintPure, Category = "TerraScale|SuitSlots")
	bool HasSuitModuleEquipped(ETerraSuitModuleId ModuleId) const;

	/** Returns false (with reason) if upward scale expansion is blocked by active combat or recent hit lock. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|CombatScaleLock")
	bool CanExpandScaleNow(FString& OutBlockReason) const;

	UFUNCTION(BlueprintCallable, Category = "TerraScale|CombatScaleLock")
	void SetTerritorialEngagementState(bool bEngaged);

	/**
	 * Apply non-combat territorial/hazard strike:
	 *   - Absorbs 1 hit with 0 HP loss if `SurfaceTensionElasticShield` is charged.
	 *   - Deducts `SuitIntegrityHP`, applies knockback, engages `CombatScaleLockRemainingSec`,
	 *     cancels any charging upward scale transition, and triggers `Tun` Emergency Recall at 0 HP.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Survival")
	float ApplyCreatureHazardHit(float RawDamageHP, const FVector& KnockbackDirectionWorld, float KnockbackSpeedCmPerSec = 420.0f);

	/** Restore `SuitIntegrityHP` (e.g. inside Vivarium `DewRecoveryPod`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Survival")
	void RestoreSuitIntegrity(float HealAmountHP);

	/** Apply permanent Biome Chronicle stat bonuses (`60%` milestone: `+MaxHP`, `+MaxStamina`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Survival")
	void ApplyBiomeChroniclePermanentBonus(float BonusMaxHP, float BonusMaxStamina);

	/**
	 * Broadcast `Notch 1 (1.7 m)` macro shadow & footstep vibration within `AlertRadiusCm`,
	 * causing exposed `MICRO_EVASIVE` micro-specimens to drop/retreat into crevices.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EcologyEvasion")
	int32 BroadcastMacroPresenceToMicroFauna(float AlertRadiusCm = 350.0f);

private:
	void TriggerTunEmergencyRecall();
};
