// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TerraTypes.h"
#include "TerraTechTreeSubsystem.generated.h"

/** Single research node in the WS_01 Civilization-Style Biomimetic Tech Tree. */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraTechNode
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	FName NodeId = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	int32 Tier = 1;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	FString TitleKR;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	FString DescriptionKR;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	ETerraTechNodeState State = ETerraTechNodeState::Locked;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	float BaseEnergyCost = 50.0f;

	/** Discounted energy cost when `EurekaBoosted` (`50%` Civilizational Eureka acceleration). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	float EurekaDiscountMultiplier = 0.50f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	FName TriggerSpecimenCode = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	FName EurekaTriggerTag = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	TArray<FName> PrerequisiteNodeIds;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	ETerraSuitSlot GrantedSuitSlot = ETerraSuitSlot::Slot7_NonLethalDefenseEvasion;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	ETerraSuitModuleId GrantedSuitModule = ETerraSuitModuleId::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "TechTree")
	TArray<ETerraVivariumFacilityType> UnlockedVivariumFacilities;
};

/** Result of completing a `1.2s` Left-Click Focused Optical Scan. */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraScanSettlementResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "ScanSettlement")
	FName SpecimenId = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category = "ScanSettlement")
	bool bFirstDiscoveryOfSpecies = false;

	UPROPERTY(BlueprintReadOnly, Category = "ScanSettlement")
	bool bEurekaTriggered = false;

	UPROPERTY(BlueprintReadOnly, Category = "ScanSettlement")
	float AwardedBioEnergy = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "ScanSettlement")
	TArray<FName> NewlyUnlockedTechNodes;

	UPROPERTY(BlueprintReadOnly, Category = "ScanSettlement")
	TArray<FName> EurekaBoostedTechNodes;
};

/** Separated Biome Chronicle milestone tracker (`30% / 60% / 100%` permanent inner-progression rewards). */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraBiomeChronicleProgress
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "BiomeChronicle")
	FName BiomeId = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category = "BiomeChronicle")
	int32 DiscoveredCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "BiomeChronicle")
	int32 TotalCount = 1;

	UPROPERTY(BlueprintReadOnly, Category = "BiomeChronicle")
	float CompletionRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "BiomeChronicle")
	bool bMilestone30Claimed = false;

	UPROPERTY(BlueprintReadOnly, Category = "BiomeChronicle")
	bool bMilestone60Claimed = false;

	UPROPERTY(BlueprintReadOnly, Category = "BiomeChronicle")
	bool bMilestone100Claimed = false;
};

/**
 * Civilization-Style Research Tech Tree, Differential Bio-Energy Economy & Biome Chronicle Subsystem:
 *   - Differential Scan Settlement (`1.2s` LMB Focus Scan):
 *       1) Static flora/rock/minerals: small reward ONLY on 1st discovery (repeat scans grant `0.0` energy).
 *       2) Territorial/hazard close-range or deep micro-dungeon scans: high-density energy payout.
 *       3) Ecological symbiosis / micro-physics Eureka capture: massive energy surge + `EurekaBoosted` acceleration.
 *   - Hosts `WS_01` MVP Tier 1~3 Biomimetic Tech Nodes (`Locked -> Unlocked -> EurekaBoosted -> Researched`).
 *   - Separately tracks `30% / 60% / 100%` Biome Chronicle milestones for `BM_01`, `BM_07`, and `BM_09`.
 */
UCLASS()
class TERRASCALE_API UTerraTechTreeSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|BioEnergy")
	float CurrentBioEnergy = 40.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|BioEnergy")
	float MaxBioEnergyCapacity = 300.0f;

	/** Unlocked architectural housing skins from `100%` Biome Chronicles & mineral discoveries. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|BiomeChronicle")
	TSet<FName> UnlockedArchitecturalSkins;

	UFUNCTION(BlueprintCallable, Category = "TerraScale|TechTree")
	void ResetAndSeedDefaultWS01TechTree();

	/** Settle a `1.2s` focused optical scan with differential rewards, Eureka detection, and Chronicle updates. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|TechTree")
	FTerraScanSettlementResult CompleteFocusedScan(
		FName SpecimenId,
		bool bIsEurekaMoment,
		bool bInDeepMicroDungeon,
		float ProximityMeters);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|BioEnergy")
	void AddBioEnergy(float DeltaEnergy);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|BioEnergy")
	bool SpendBioEnergy(float Cost);

	UFUNCTION(BlueprintPure, Category = "TerraScale|TechTree")
	float GetEffectiveNodeEnergyCost(FName NodeId) const;

	/** Spend Bio-Energy to complete research on an `Unlocked` or `EurekaBoosted` node (`-> Researched`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|TechTree")
	bool ResearchTechNode(FName NodeId);

	UFUNCTION(BlueprintPure, Category = "TerraScale|TechTree")
	bool GetTechNode(FName NodeId, FTerraTechNode& OutNode) const;

	UFUNCTION(BlueprintPure, Category = "TerraScale|TechTree")
	bool IsTechNodeResearched(FName NodeId) const;

	UFUNCTION(BlueprintPure, Category = "TerraScale|TechTree")
	bool IsVivariumFacilityUnlocked(ETerraVivariumFacilityType FacilityType) const;

	UFUNCTION(BlueprintPure, Category = "TerraScale|Codex")
	bool IsSpecimenDiscovered(FName SpecimenId) const { return DiscoveredSpecimens.Contains(SpecimenId); }

	UFUNCTION(BlueprintPure, Category = "TerraScale|Codex")
	int32 GetDiscoveredSpecimenCount() const { return DiscoveredSpecimens.Num(); }

	UFUNCTION(BlueprintPure, Category = "TerraScale|BiomeChronicle")
	FTerraBiomeChronicleProgress GetBiomeChronicleProgress(FName BiomeId) const;

	// State accessors for `v2.3.0-SmallEarth-TechVivarium` JSON Save/Load serialization
	const TMap<FName, FTerraTechNode>& GetAllTechNodes() const { return TechNodes; }
	const TSet<FName>& GetDiscoveredSpecimens() const { return DiscoveredSpecimens; }
	const TSet<FName>& GetTriggeredEurekas() const { return TriggeredEurekaTags; }
	void RestoreSerializedState(
		float InEnergy,
		float InMaxCapacity,
		const TSet<FName>& InDiscovered,
		const TSet<FName>& InEurekas,
		const TMap<FName, ETerraTechNodeState>& InNodeStates);

private:
	UPROPERTY()
	TMap<FName, FTerraTechNode> TechNodes;

	TSet<FName> DiscoveredSpecimens;
	TSet<FName> TriggeredEurekaTags;
	TMap<FName, int32> DynamicFaunaScanCounts;

	UPROPERTY()
	TMap<FName, FTerraBiomeChronicleProgress> BiomeChronicles;

	void UpdateBiomeChronicleForDiscovery(FName BiomeId);
};
