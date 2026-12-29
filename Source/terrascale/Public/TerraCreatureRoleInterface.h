// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "TerraTypes.h"
#include "TerraCreatureRoleInterface.generated.h"

UINTERFACE(MinimalAPI, BlueprintType)
class UTerraCreatureRoleInterface : public UInterface
{
	GENERATED_BODY()
};

/**
 * Decoupled creature role contract (`Small Earth v2.3`):
 *   - Phase 1 MVP (`ECreatureRole::Sanctuary`): Settles inside Vivarium Base Sanctuary and contributes
 *     continuous passive Bio-Energy circulation (`GetSanctuaryEnergyYieldPerMinute()`).
 *   - Phase 2 Reserved (`ECreatureRole::Companion` & `ECreatureRole::Mount`): Cleanly separated hooks for
 *     future field exploration aggro distraction and micro-scale dorsal mounting without refactoring actors.
 */
class TERRASCALE_API ITerraCreatureRoleInterface
{
	GENERATED_BODY()

public:
	virtual ECreatureRole GetCreatureRole() const = 0;
	virtual void SetCreatureRole(ECreatureRole NewRole) = 0;
	virtual FName GetBoundSpecimenId() const = 0;

	// --- Phase 1 MVP: Base Vivarium Sanctuary Settlement & Bio-Energy Circulation ---
	virtual void AssignToVivariumSanctuary(const FVector& SanctuaryHabitatWorldLocation) = 0;
	virtual float GetSanctuaryEnergyYieldPerMinute() const = 0;

	// --- Phase 2 Reserved Hooks: Field Companion & Micro/Meso Mount ---
	virtual bool CanEngageFieldCompanion() const { return false; }
	virtual bool ExecuteCompanionThreatDistraction(AActor* ThreatActor) { return false; }
	virtual bool CanAcceptMicroMount(double RiderScaleFactorS) const { return false; }
	virtual FTransform GetMicroMountSocketWorldTransform() const { return FTransform::Identity; }
};
