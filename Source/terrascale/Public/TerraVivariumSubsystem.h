// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TerraTypes.h"
#include "TerraVivariumSubsystem.generated.h"

class ATerraSpecimenActor;

/** Placed functional facility inside the Base Vivarium Sanctuary (`B` key). */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraPlacedFacility
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	FGuid InstanceGuid;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	ETerraVivariumFacilityType FacilityType = ETerraVivariumFacilityType::DewRecoveryPod;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	FTransform WorldTransform = FTransform::Identity;
};

/** Restored fauna specimen settled inside the Base Vivarium Sanctuary (`ECreatureRole::Sanctuary`). */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraRestoredCreatureEntry
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	FGuid InstanceGuid;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	FName SpecimenId = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	ECreatureRole AssignedRole = ECreatureRole::Sanctuary;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	FVector HabitatLocationCm = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vivarium")
	float BaseEnergyYieldPerMinute = 12.0f;
};

/**
 * Base Vivarium Sanctuary Builder, Eco-Energy Circulation & `v2.3.0-SmallEarth-TechVivarium` Save Subsystem:
 *   - Phase 1 MVP (`B` key inside Sanctuary): spends Bio-Energy to place eco-friendly functional facilities
 *     (`DewRecoveryPod` HP regen, `CalciteEnergyCondenser` energy multiplier, `MicroClimateCore`, `MineralPanoramaDome`)
 *     and restore/release discovered fauna (`ECreatureRole::Sanctuary`) for passive per-minute Bio-Energy circulation.
 *   - Full JSON Save/Load serialization (`v2.3.0-SmallEarth-TechVivarium`).
 */
UCLASS()
class TERRASCALE_API UTerraVivariumSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Vivarium")
	bool bVivariumBuilderModeOpen = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Vivarium")
	bool bPlayerInsideSanctuaryVolume = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Vivarium")
	TArray<FTerraPlacedFacility> PlacedFacilities;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Vivarium")
	TArray<FTerraRestoredCreatureEntry> RestoredSanctuaryCreatures;

	UFUNCTION(BlueprintPure, Category = "TerraScale|Vivarium")
	float GetFacilityBuildEnergyCost(ETerraVivariumFacilityType FacilityType) const;

	/** Place a functional Vivarium facility inside Sanctuary volume (`B` key builder), deducting Bio-Energy. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Vivarium")
	bool PlaceVivariumFacility(
		ETerraVivariumFacilityType FacilityType,
		const FTransform& PlacementTransform,
		bool bBypassVolumeCheckForTest = false);

	/** Restore & release a discovered fauna specimen into the Vivarium Sanctuary (`ECreatureRole::Sanctuary`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Vivarium")
	ATerraSpecimenActor* RestoreCreatureInSanctuary(
		UWorld* TargetWorld,
		FName SpecimenId,
		const FVector& HabitatLocationCm,
		bool bBypassVolumeCheckForTest = false);

	/** Compute total passive Bio-Energy generated per minute by restored Sanctuary fauna & Calcite condensers. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|Vivarium")
	float ComputeTotalPassiveBioEnergyPerMinute() const;

	/** Compute total HP regeneration per second inside Sanctuary from placed `DewRecoveryPod` facilities. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|Vivarium")
	float ComputeSanctuaryHpRegenPerSecond() const;

	/** Advance Vivarium automatic Bio-Energy circulation & Sanctuary HP recovery by `DeltaSeconds`. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|Vivarium")
	float TickVivariumCirculation(float DeltaSeconds);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|Vivarium")
	void ResetVivariumState();

	/** Serialize complete `v2.3.0-SmallEarth-TechVivarium` progression state to JSON file. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|SaveLoad")
	bool SaveProgressionToJsonFile(const FString& FilePath, const FVector& PlayerLocationCm, ETerraScaleNotch CurrentNotch, float SuitHP) const;

	/** Deserialize `v2.3.0-SmallEarth-TechVivarium` JSON file and restore Tech Tree, Codex, & Vivarium state. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|SaveLoad")
	bool LoadProgressionFromJsonFile(const FString& FilePath, FVector& OutPlayerLocationCm, ETerraScaleNotch& OutNotch, float& OutSuitHP);
};
