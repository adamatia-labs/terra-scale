// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraTechTreeSubsystem.h"
#include "TerraSpecimenSubsystems.h"
#include "TerraSurvivalComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"

void UTerraTechTreeSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Collection.InitializeDependency<USpecimenRegistrySubsystem>();
	Super::Initialize(Collection);
	ResetAndSeedDefaultWS01TechTree();
}

void UTerraTechTreeSubsystem::ResetAndSeedDefaultWS01TechTree()
{
	TechNodes.Empty();
	DiscoveredSpecimens.Empty();
	TriggeredEurekaTags.Empty();
	DynamicFaunaScanCounts.Empty();
	BiomeChronicles.Empty();
	UnlockedArchitecturalSkins.Empty();
	CurrentBioEnergy = 40.0f;
	MaxBioEnergyCapacity = 300.0f;

	auto AddNode = [this](FTerraTechNode Node)
	{
		TechNodes.Add(Node.NodeId, MoveTemp(Node));
	};

	// --- TIER 1: Foundation & Dew Recovery ---
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T1_BASALT_SANCTUARY");
		N.Tier = 1;
		N.TitleKR = TEXT("현무암 주상절리 거점 기초");
		N.DescriptionKR = TEXT("실스캔 현무암·석회암 구조 해석으로 비바리움 미소 기후 코어와 파노라마 돔을 해금합니다.");
		N.BaseEnergyCost = 35.0f;
		N.TriggerSpecimenCode = TEXT("RK_01");
		N.GrantedSuitSlot = ETerraSuitSlot::Slot5_MineralCarapace;
		N.UnlockedVivariumFacilities = {ETerraVivariumFacilityType::MicroClimateCore, ETerraVivariumFacilityType::MineralPanoramaDome};
		AddNode(N);
	}
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T1_DEW_RECOVERY_POD");
		N.Tier = 1;
		N.TitleKR = TEXT("솔이끼 모세관 이슬 회복 포드");
		N.DescriptionKR = TEXT("솔이끼 수관의 응결 수분 포집 원리로 슈트 내구도(HP)를 회복하는 이슬 포드를 건축합니다.");
		N.BaseEnergyCost = 30.0f;
		N.TriggerSpecimenCode = TEXT("FL_01");
		N.UnlockedVivariumFacilities = {ETerraVivariumFacilityType::DewRecoveryPod};
		AddNode(N);
	}

	// --- TIER 2: Wetland Mobility, Karst Optics & Non-Lethal Micro Defense ---
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T2_FROG_WET_ADHESION");
		N.Tier = 2;
		N.TitleKR = TEXT("청개구리 습윤 육각 점착 패드");
		N.DescriptionKR = TEXT("Notch 3(3.5cm)에서도 젖은 수직 바위와 동굴 벽면을 미끄러짐 없이 등반합니다.");
		N.BaseEnergyCost = 65.0f;
		N.TriggerSpecimenCode = TEXT("CR_16");
		N.EurekaTriggerTag = TEXT("EUREKA_WETLAND_ADHESION_BUOYANCY");
		N.PrerequisiteNodeIds = {TEXT("TECH_T1_BASALT_SANCTUARY")};
		N.GrantedSuitSlot = ETerraSuitSlot::Slot1_SurfaceAdhesion;
		N.GrantedSuitModule = ETerraSuitModuleId::FrogWetAdhesionPads;
		AddNode(N);
	}
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T2_WATERLILY_BUOYANCY");
		N.Tier = 2;
		N.TitleKR = TEXT("수련 통기조직 수상 부력 모듈");
		N.DescriptionKR = TEXT("담수 수련 습지 수면 위에서 침강하지 않고 안정적인 수상 기동과 스캔을 지원합니다.");
		N.BaseEnergyCost = 60.0f;
		N.TriggerSpecimenCode = TEXT("FL_05");
		N.EurekaTriggerTag = TEXT("EUREKA_WETLAND_ADHESION_BUOYANCY");
		N.PrerequisiteNodeIds = {TEXT("TECH_T1_DEW_RECOVERY_POD")};
		N.GrantedSuitSlot = ETerraSuitSlot::Slot2_HydroBuoyancy;
		N.GrantedSuitModule = ETerraSuitModuleId::WaterlilyBuoyancyBladder;
		AddNode(N);
	}
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T2_BIOLUM_CALCITE_OPTICS");
		N.Tier = 2;
		N.TitleKR = TEXT("발광 애주름버섯·방해석 프리즘 광학 & 위장");
		N.DescriptionKR = TEXT("525nm 생체 발광 랜턴, 방해석 에너지 응축기 및 굴절 광학 위장 슈트 모듈을 복합 해금합니다.");
		N.BaseEnergyCost = 85.0f;
		N.TriggerSpecimenCode = TEXT("FG_01");
		N.EurekaTriggerTag = TEXT("EUREKA_CAVERN_BIOLUM_PRISM");
		N.PrerequisiteNodeIds = {TEXT("TECH_T1_BASALT_SANCTUARY")};
		N.GrantedSuitSlot = ETerraSuitSlot::Slot3_OpticsAndBiolum;
		N.GrantedSuitModule = ETerraSuitModuleId::OpticalCamouflageCloak;
		N.UnlockedVivariumFacilities = {ETerraVivariumFacilityType::CalciteEnergyCondenser};
		AddNode(N);
	}
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T2_SURFACE_TENSION_SHIELD");
		N.Tier = 2;
		N.TitleKR = TEXT("석순 낙수 표면장력 탄성 실드");
		N.DescriptionKR = TEXT("웨버 수(e=0.65) 수막 장력을 모사해 호전적 생물의 타격을 1회 무피해 탄성 반사합니다.");
		N.BaseEnergyCost = 80.0f;
		N.TriggerSpecimenCode = TEXT("MN_04");
		N.EurekaTriggerTag = TEXT("EUREKA_KARST_WATER_SURFACE_TENSION");
		N.PrerequisiteNodeIds = {TEXT("TECH_T1_DEW_RECOVERY_POD")};
		N.GrantedSuitSlot = ETerraSuitSlot::Slot7_NonLethalDefenseEvasion;
		N.GrantedSuitModule = ETerraSuitModuleId::SurfaceTensionElasticShield;
		AddNode(N);
	}
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T2_BEETLE_PHEROMONE_DECOY");
		N.Tier = 2;
		N.TitleKR = TEXT("딱정벌레·무당벌레 페로몬 교란 미끼");
		N.DescriptionKR = TEXT("영역 방어 곤충의 경계 어그로를 비살상 페로몬 파장으로 분산시켜 안전 스캔 창을 확보합니다.");
		N.BaseEnergyCost = 75.0f;
		N.TriggerSpecimenCode = TEXT("CR_14");
		N.PrerequisiteNodeIds = {TEXT("TECH_T1_BASALT_SANCTUARY")};
		N.GrantedSuitSlot = ETerraSuitSlot::Slot7_NonLethalDefenseEvasion;
		N.GrantedSuitModule = ETerraSuitModuleId::LadybugPheromoneDecoy;
		AddNode(N);
	}

	// --- TIER 3: Swallowtail Glider & Ant-Aphid Symbiotic Bio-Energy Automation ---
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T3_BUTTERFLY_SCALE_GLIDER");
		N.Tier = 3;
		N.TitleKR = TEXT("나비 인분 미세 와류 활강익");
		N.DescriptionKR = TEXT("Notch 2~4 고공 수관·싱크홀 낙하 시 양력 활강 및 무소음 공중 접근을 가능케 합니다.");
		N.BaseEnergyCost = 120.0f;
		N.TriggerSpecimenCode = TEXT("CR_01");
		N.PrerequisiteNodeIds = {TEXT("TECH_T2_FROG_WET_ADHESION")};
		N.GrantedSuitSlot = ETerraSuitSlot::Slot4_AerialGlider;
		N.GrantedSuitModule = ETerraSuitModuleId::ButterflyScaleGliderWings;
		AddNode(N);
	}
	{
		FTerraTechNode N;
		N.NodeId = TEXT("TECH_T3_SYMBIOTIC_HONEYDEW_CYCLE");
		N.Tier = 3;
		N.TitleKR = TEXT("왕개미-진딧물 감로 공생 자동 순환망");
		N.DescriptionKR = TEXT("거점 비바리움 내 복원 생물들의 분당 생태 에너지 순환 효율을 2.0배로 증폭합니다.");
		N.BaseEnergyCost = 140.0f;
		N.TriggerSpecimenCode = TEXT("CR_03");
		N.EurekaTriggerTag = TEXT("EUREKA_ANT_APHID_HONEYDEW");
		N.PrerequisiteNodeIds = {TEXT("TECH_T2_BIOLUM_CALCITE_OPTICS"), TEXT("TECH_T2_SURFACE_TENSION_SHIELD")};
		AddNode(N);
	}

	for (const FName Biome : {FName(TEXT("BM_01_TEMPERATE_FOREST")), FName(TEXT("BM_07_KARST_CAVE")), FName(TEXT("BM_09_WATERLILY_WETLAND"))})
	{
		FTerraBiomeChronicleProgress Prog;
		Prog.BiomeId = Biome;
		if (const USpecimenRegistrySubsystem* Reg = GetGameInstance() ? GetGameInstance()->GetSubsystem<USpecimenRegistrySubsystem>() : nullptr)
		{
			Prog.TotalCount = FMath::Max(1, Reg->GetBiomeTotalSpecimenCount(Biome));
		}
		BiomeChronicles.Add(Biome, Prog);
	}
}

void UTerraTechTreeSubsystem::AddBioEnergy(float DeltaEnergy)
{
	if (DeltaEnergy > 0.0f)
	{
		CurrentBioEnergy = FMath::Clamp(CurrentBioEnergy + DeltaEnergy, 0.0f, MaxBioEnergyCapacity);
	}
}

bool UTerraTechTreeSubsystem::SpendBioEnergy(float Cost)
{
	if (Cost < 0.0f || CurrentBioEnergy + 1e-3f < Cost)
	{
		return false;
	}
	CurrentBioEnergy = FMath::Max(0.0f, CurrentBioEnergy - Cost);
	return true;
}

FTerraScanSettlementResult UTerraTechTreeSubsystem::CompleteFocusedScan(
	FName SpecimenId,
	bool bIsEurekaMoment,
	bool bInDeepMicroDungeon,
	float ProximityMeters)
{
	FTerraScanSettlementResult Settlement;
	Settlement.SpecimenId = SpecimenId;

	const USpecimenRegistrySubsystem* Registry = GetGameInstance() ? GetGameInstance()->GetSubsystem<USpecimenRegistrySubsystem>() : nullptr;
	FTerraSpecimenRecord Rec;
	if (!Registry || !Registry->GetSpecimenRecord(SpecimenId, Rec))
	{
		return Settlement;
	}

	const bool bFirstDiscovery = !DiscoveredSpecimens.Contains(SpecimenId);
	Settlement.bFirstDiscoveryOfSpecies = bFirstDiscovery;

	// 1. Differential Bio-Energy Payout Calculation
	float EnergyAward = 0.0f;
	if (Rec.bSilenceAfterDiscovery)
	{
		// Rule 4.1: Static flora/rocks/minerals ONLY grant small Bio-Energy on 1st species scan (blocks infinite farming!)
		if (bFirstDiscovery)
		{
			EnergyAward = Rec.BaseBioEnergyReward;
			if (bInDeepMicroDungeon)
			{
				EnergyAward += 22.0f;
			}
		}
		else
		{
			EnergyAward = 0.0f;
		}
	}
	else
	{
		// Dynamic Fauna / Active Hazards: diminishing repeat observations, high close-range hazard & micro-dungeon bonus
		const int32 PrevScans = DynamicFaunaScanCounts.FindOrAdd(SpecimenId);
		const float RepeatDamping = (PrevScans == 0) ? 1.0f : FMath::Max(0.20f, 0.55f / static_cast<float>(PrevScans));
		DynamicFaunaScanCounts[SpecimenId] = PrevScans + 1;

		EnergyAward = Rec.BaseBioEnergyReward * RepeatDamping;
		if ((Rec.HostilityClass == ETerraHostilityClass::TERRITORIAL_DEFENSIVE
			|| Rec.HostilityClass == ETerraHostilityClass::ACTIVE_HAZARD)
			&& ProximityMeters <= 0.15f)
		{
			EnergyAward += Rec.HazardProximityBonusEnergy * RepeatDamping;
		}
		if (bInDeepMicroDungeon)
		{
			EnergyAward += 25.0f * RepeatDamping;
		}
	}

	// 2. Eureka Moment Detection & Composite Acceleration
	if (bIsEurekaMoment && !Rec.EurekaInteractionTag.IsNone() && !TriggeredEurekaTags.Contains(Rec.EurekaInteractionTag))
	{
		TriggeredEurekaTags.Add(Rec.EurekaInteractionTag);
		Settlement.bEurekaTriggered = true;
		EnergyAward += 65.0f; // Massive Eureka ecological energy surge!
	}

	if (bFirstDiscovery)
	{
		DiscoveredSpecimens.Add(SpecimenId);
		if (!Rec.UnlocksHousingMaterial.IsNone())
		{
			UnlockedArchitecturalSkins.Add(Rec.UnlocksHousingMaterial);
		}
		UpdateBiomeChronicleForDiscovery(Rec.MvpBiomeId);

		// Silence static specimen in active World Optical Viewfinder immediately after first scan
		if (Rec.bSilenceAfterDiscovery && GetGameInstance())
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				if (UWorld* W = Context.World(); W && W->GetGameInstance() == GetGameInstance())
				{
					if (UTerraSpecimenFocusSubsystem* FocusSub = W->GetSubsystem<UTerraSpecimenFocusSubsystem>())
					{
						FocusSub->MarkStaticSpecimenSilenced(SpecimenId);
					}
				}
			}
		}
	}

	// 3. Advance Tech Nodes (`Locked -> Unlocked -> EurekaBoosted`)
	for (const FName& NodeId : Rec.UnlocksTechNodeIds)
	{
		if (FTerraTechNode* Node = TechNodes.Find(NodeId))
		{
			if (Node->State == ETerraTechNodeState::Locked)
			{
				Node->State = ETerraTechNodeState::Unlocked;
				Settlement.NewlyUnlockedTechNodes.Add(NodeId);
			}
		}
	}

	if (Settlement.bEurekaTriggered)
	{
		for (TPair<FName, FTerraTechNode>& Pair : TechNodes)
		{
			FTerraTechNode& Node = Pair.Value;
			if (Node.EurekaTriggerTag == Rec.EurekaInteractionTag && Node.State != ETerraTechNodeState::Researched)
			{
				Node.State = ETerraTechNodeState::EurekaBoosted;
				Settlement.EurekaBoostedTechNodes.AddUnique(Node.NodeId);
			}
		}
	}

	AddBioEnergy(EnergyAward);
	Settlement.AwardedBioEnergy = EnergyAward;
	return Settlement;
}

float UTerraTechTreeSubsystem::GetEffectiveNodeEnergyCost(FName NodeId) const
{
	const FTerraTechNode* Node = TechNodes.Find(NodeId);
	if (!Node)
	{
		return 0.0f;
	}
	return (Node->State == ETerraTechNodeState::EurekaBoosted)
		? (Node->BaseEnergyCost * Node->EurekaDiscountMultiplier)
		: Node->BaseEnergyCost;
}

bool UTerraTechTreeSubsystem::ResearchTechNode(FName NodeId)
{
	FTerraTechNode* Node = TechNodes.Find(NodeId);
	if (!Node)
	{
		return false;
	}
	if (Node->State != ETerraTechNodeState::Unlocked && Node->State != ETerraTechNodeState::EurekaBoosted)
	{
		return false;
	}

	// Check prerequisites unless EurekaBoosted composite-unlocked the node
	if (Node->State != ETerraTechNodeState::EurekaBoosted)
	{
		for (const FName& PrereqId : Node->PrerequisiteNodeIds)
		{
			if (!IsTechNodeResearched(PrereqId))
			{
				return false;
			}
		}
	}

	const float Cost = GetEffectiveNodeEnergyCost(NodeId);
	if (!SpendBioEnergy(Cost))
	{
		return false;
	}

	Node->State = ETerraTechNodeState::Researched;

	// Automatically equip newly researched biomimetic suit module if player pawn exists
	if (Node->GrantedSuitModule != ETerraSuitModuleId::None && GetGameInstance())
	{
		if (APlayerController* PC = GetGameInstance()->GetFirstLocalPlayerController())
		{
			if (APawn* Pawn = PC->GetPawn())
			{
				if (UTerraSurvivalComponent* Surv = Pawn->FindComponentByClass<UTerraSurvivalComponent>())
				{
					Surv->EquipSuitModule(Node->GrantedSuitSlot, Node->GrantedSuitModule);
				}
			}
		}
	}

	return true;
}

bool UTerraTechTreeSubsystem::GetTechNode(FName NodeId, FTerraTechNode& OutNode) const
{
	if (const FTerraTechNode* Found = TechNodes.Find(NodeId))
	{
		OutNode = *Found;
		return true;
	}
	return false;
}

bool UTerraTechTreeSubsystem::IsTechNodeResearched(FName NodeId) const
{
	const FTerraTechNode* Found = TechNodes.Find(NodeId);
	return Found && (Found->State == ETerraTechNodeState::Researched);
}

bool UTerraTechTreeSubsystem::IsVivariumFacilityUnlocked(ETerraVivariumFacilityType FacilityType) const
{
	for (const TPair<FName, FTerraTechNode>& Pair : TechNodes)
	{
		if (Pair.Value.State == ETerraTechNodeState::Researched
			&& Pair.Value.UnlockedVivariumFacilities.Contains(FacilityType))
		{
			return true;
		}
	}
	return false;
}

void UTerraTechTreeSubsystem::UpdateBiomeChronicleForDiscovery(FName BiomeId)
{
	const USpecimenRegistrySubsystem* Reg = GetGameInstance() ? GetGameInstance()->GetSubsystem<USpecimenRegistrySubsystem>() : nullptr;
	FTerraBiomeChronicleProgress& Prog = BiomeChronicles.FindOrAdd(BiomeId);
	Prog.BiomeId = BiomeId;
	Prog.TotalCount = Reg ? FMath::Max(1, Reg->GetBiomeTotalSpecimenCount(BiomeId)) : FMath::Max(1, Prog.TotalCount);

	int32 FoundInBiome = 0;
	if (Reg)
	{
		for (const FName& DiscId : DiscoveredSpecimens)
		{
			FTerraSpecimenRecord R;
			if (Reg->GetSpecimenRecord(DiscId, R) && R.MvpBiomeId == BiomeId)
			{
				++FoundInBiome;
			}
		}
	}
	else
	{
		FoundInBiome = Prog.DiscoveredCount + 1;
	}

	Prog.DiscoveredCount = FoundInBiome;
	Prog.CompletionRatio = FMath::Clamp(static_cast<float>(Prog.DiscoveredCount) / static_cast<float>(Prog.TotalCount), 0.0f, 1.0f);

	// 30% Milestone: +75 Max Bio-Energy Capacity
	if (!Prog.bMilestone30Claimed && Prog.CompletionRatio >= 0.30f - 1e-4f)
	{
		Prog.bMilestone30Claimed = true;
		MaxBioEnergyCapacity += 75.0f;
	}

	// 60% Milestone: +25 Permanent Max SuitIntegrityHP & +20 Stamina
	if (!Prog.bMilestone60Claimed && Prog.CompletionRatio >= 0.60f - 1e-4f)
	{
		Prog.bMilestone60Claimed = true;
		if (GetGameInstance())
		{
			if (APlayerController* PC = GetGameInstance()->GetFirstLocalPlayerController())
			{
				if (APawn* Pawn = PC->GetPawn())
				{
					if (UTerraSurvivalComponent* Surv = Pawn->FindComponentByClass<UTerraSurvivalComponent>())
					{
						Surv->ApplyBiomeChroniclePermanentBonus(25.0f, 20.0f);
					}
				}
			}
		}
	}

	// 100% Milestone: Master Basalt Columnar & Calcite Prism Architectural Skins
	if (!Prog.bMilestone100Claimed && Prog.CompletionRatio >= 1.0f - 1e-4f)
	{
		Prog.bMilestone100Claimed = true;
		UnlockedArchitecturalSkins.Add(TEXT("SKIN_MASTER_BASALT_COLUMNAR_DOME"));
		UnlockedArchitecturalSkins.Add(TEXT("SKIN_MASTER_CALCITE_PRISM_SANCTUARY"));
	}
}

FTerraBiomeChronicleProgress UTerraTechTreeSubsystem::GetBiomeChronicleProgress(FName BiomeId) const
{
	if (const FTerraBiomeChronicleProgress* Found = BiomeChronicles.Find(BiomeId))
	{
		return *Found;
	}
	FTerraBiomeChronicleProgress Empty;
	Empty.BiomeId = BiomeId;
	return Empty;
}

void UTerraTechTreeSubsystem::RestoreSerializedState(
	float InEnergy,
	float InMaxCapacity,
	const TSet<FName>& InDiscovered,
	const TSet<FName>& InEurekas,
	const TMap<FName, ETerraTechNodeState>& InNodeStates)
{
	MaxBioEnergyCapacity = FMath::Max(100.0f, InMaxCapacity);
	CurrentBioEnergy = FMath::Clamp(InEnergy, 0.0f, MaxBioEnergyCapacity);
	DiscoveredSpecimens = InDiscovered;
	TriggeredEurekaTags = InEurekas;

	for (const TPair<FName, ETerraTechNodeState>& Pair : InNodeStates)
	{
		if (FTerraTechNode* Node = TechNodes.Find(Pair.Key))
		{
			Node->State = Pair.Value;
		}
	}

	for (const FName Biome : {FName(TEXT("BM_01_TEMPERATE_FOREST")), FName(TEXT("BM_07_KARST_CAVE")), FName(TEXT("BM_09_WATERLILY_WETLAND"))})
	{
		UpdateBiomeChronicleForDiscovery(Biome);
	}
}
