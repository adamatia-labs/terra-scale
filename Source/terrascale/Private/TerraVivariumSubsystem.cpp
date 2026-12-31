// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraVivariumSubsystem.h"
#include "TerraActors.h"
#include "TerraSpecimenSubsystems.h"
#include "TerraSurvivalComponent.h"
#include "TerraTechTreeSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

float UTerraVivariumSubsystem::GetFacilityBuildEnergyCost(ETerraVivariumFacilityType FacilityType) const
{
	switch (FacilityType)
	{
	case ETerraVivariumFacilityType::DewRecoveryPod: return 25.0f;
	case ETerraVivariumFacilityType::CalciteEnergyCondenser: return 45.0f;
	case ETerraVivariumFacilityType::MicroClimateCore: return 40.0f;
	case ETerraVivariumFacilityType::MineralPanoramaDome: return 55.0f;
	default: return 30.0f;
	}
}

bool UTerraVivariumSubsystem::PlaceVivariumFacility(
	ETerraVivariumFacilityType FacilityType,
	const FTransform& PlacementTransform,
	bool bBypassVolumeCheckForTest)
{
	if (!bBypassVolumeCheckForTest && !bPlayerInsideSanctuaryVolume)
	{
		return false;
	}

	UTerraTechTreeSubsystem* Tech = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTerraTechTreeSubsystem>() : nullptr;
	if (!Tech || !Tech->IsVivariumFacilityUnlocked(FacilityType))
	{
		return false;
	}

	const float Cost = GetFacilityBuildEnergyCost(FacilityType);
	if (!Tech->SpendBioEnergy(Cost))
	{
		return false;
	}

	FTerraPlacedFacility Placed;
	Placed.InstanceGuid = FGuid::NewGuid();
	Placed.FacilityType = FacilityType;
	Placed.WorldTransform = PlacementTransform;
	PlacedFacilities.Add(Placed);

	// Spawn physical real-scan biomimetic facility structure in live gameplay world
	if (UWorld* W = GetWorld())
	{
		if (W->IsGameWorld())
		{
			const TCHAR* MeshPath = TEXT("/Game/TerraScale/Specimens/FLORA/FL_01_SP_FLORA_FL01_MOSS_CARPET/SM_FL_01_sp_flora_fl01_moss_carpet.SM_FL_01_sp_flora_fl01_moss_carpet");
			FVector VisScale(18.0, 18.0, 22.0);
			FLinearColor GlowCol(0.35f, 0.95f, 0.65f);
			if (FacilityType == ETerraVivariumFacilityType::CalciteEnergyCondenser)
			{
				MeshPath = TEXT("/Game/TerraScale/Specimens/MINERAL_ROCK/MN_01_SP_MINERAL_MN01_CALCITE_CLUSTER/SM_MN_01_sp_mineral_mn01_calcite_cluster.SM_MN_01_sp_mineral_mn01_calcite_cluster");
				VisScale = FVector(12.0, 12.0, 16.0);
				GlowCol = FLinearColor(0.35f, 0.88f, 1.0f);
			}
			else if (FacilityType == ETerraVivariumFacilityType::MicroClimateCore)
			{
				MeshPath = TEXT("/Game/TerraScale/Specimens/MINERAL_ROCK/RK_02_SP_ROCK_RK02_WETLAND_MOSS_STONE/SM_RK_02_sp_rock_rk02_wetland_moss_stone.SM_RK_02_sp_rock_rk02_wetland_moss_stone");
				VisScale = FVector(3.2, 3.2, 3.6);
				GlowCol = FLinearColor(0.45f, 0.98f, 0.55f);
			}
			else if (FacilityType == ETerraVivariumFacilityType::MineralPanoramaDome)
			{
				MeshPath = TEXT("/Game/TerraScale/Specimens/MINERAL_ROCK/MN_02_SP_MINERAL_MN02_QUARTZ_CLUSTER/SM_MN_02_sp_mineral_mn02_quartz_cluster.SM_MN_02_sp_mineral_mn02_quartz_cluster");
				VisScale = FVector(22.0, 22.0, 22.0);
				GlowCol = FLinearColor(0.82f, 0.94f, 1.0f);
			}

			if (UStaticMesh* FacMesh = LoadObject<UStaticMesh>(nullptr, MeshPath))
			{
				FActorSpawnParameters SP;
				SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				if (AStaticMeshActor* FacActor = W->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), PlacementTransform.GetLocation(), PlacementTransform.Rotator(), SP))
				{
					FacActor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
					FacActor->GetStaticMeshComponent()->SetStaticMesh(FacMesh);
					FacActor->SetActorScale3D(VisScale);
					auto* Glow = NewObject<UPointLightComponent>(FacActor, TEXT("VivariumEcoGlow"));
					Glow->SetupAttachment(FacActor->GetRootComponent());
					Glow->SetRelativeLocation(FVector(0.0f, 0.0f, 45.0f));
					Glow->SetLightColor(GlowCol);
					Glow->SetIntensity(950.0f);
					Glow->SetAttenuationRadius(380.0f);
					Glow->RegisterComponent();
				}
			}
		}
	}
	return true;
}

ATerraSpecimenActor* UTerraVivariumSubsystem::RestoreCreatureInSanctuary(
	UWorld* TargetWorld,
	FName SpecimenId,
	const FVector& HabitatLocationCm,
	bool bBypassVolumeCheckForTest)
{
	if (!bBypassVolumeCheckForTest && !bPlayerInsideSanctuaryVolume)
	{
		return nullptr;
	}

	UTerraTechTreeSubsystem* Tech = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTerraTechTreeSubsystem>() : nullptr;
	const USpecimenRegistrySubsystem* Reg = GetGameInstance() ? GetGameInstance()->GetSubsystem<USpecimenRegistrySubsystem>() : nullptr;
	if (!Tech || !Reg || !Tech->IsSpecimenDiscovered(SpecimenId))
	{
		return nullptr;
	}

	FTerraSpecimenRecord Rec;
	if (!Reg->GetSpecimenRecord(SpecimenId, Rec))
	{
		return nullptr;
	}

	const float RestoreEnergyCost = 30.0f;
	if (!Tech->SpendBioEnergy(RestoreEnergyCost))
	{
		return nullptr;
	}

	FTerraRestoredCreatureEntry Entry;
	Entry.InstanceGuid = FGuid::NewGuid();
	Entry.SpecimenId = SpecimenId;
	Entry.AssignedRole = ECreatureRole::Sanctuary;
	Entry.HabitatLocationCm = HabitatLocationCm;
	Entry.BaseEnergyYieldPerMinute = FMath::Max(8.0f, Rec.VivariumPassiveEnergyPerMinute);
	RestoredSanctuaryCreatures.Add(Entry);

	if (TargetWorld)
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ATerraSpecimenActor* Spawned = TargetWorld->SpawnActor<ATerraSpecimenActor>(
			ATerraSpecimenActor::StaticClass(),
			HabitatLocationCm,
			FRotator::ZeroRotator,
			SpawnParams);
		if (Spawned)
		{
			Spawned->InitializeFromSpecimenRecord(Rec);
			Spawned->SetCreatureRole(ECreatureRole::Sanctuary);
			Spawned->AssignToVivariumSanctuary(HabitatLocationCm);
			return Spawned;
		}
	}

	return nullptr;
}

float UTerraVivariumSubsystem::ComputeTotalPassiveBioEnergyPerMinute() const
{
	float BaseSum = 0.0f;
	for (const FTerraRestoredCreatureEntry& C : RestoredSanctuaryCreatures)
	{
		if (C.AssignedRole == ECreatureRole::Sanctuary)
		{
			BaseSum += C.BaseEnergyYieldPerMinute;
		}
	}

	int32 CondenserCount = 0;
	for (const FTerraPlacedFacility& Fac : PlacedFacilities)
	{
		if (Fac.FacilityType == ETerraVivariumFacilityType::CalciteEnergyCondenser)
		{
			++CondenserCount;
			BaseSum += 6.0f; // Ambient crystal condensation baseline
		}
	}

	float Multiplier = 1.0f + 0.35f * static_cast<float>(CondenserCount);
	if (const UTerraTechTreeSubsystem* Tech = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTerraTechTreeSubsystem>() : nullptr)
	{
		if (Tech->IsTechNodeResearched(TEXT("TECH_T3_SYMBIOTIC_HONEYDEW_CYCLE")))
		{
			Multiplier *= 2.0f;
		}
	}

	return BaseSum * Multiplier;
}

float UTerraVivariumSubsystem::ComputeSanctuaryHpRegenPerSecond() const
{
	int32 DewPods = 0;
	for (const FTerraPlacedFacility& Fac : PlacedFacilities)
	{
		if (Fac.FacilityType == ETerraVivariumFacilityType::DewRecoveryPod)
		{
			++DewPods;
		}
	}
	return static_cast<float>(DewPods) * 6.5f;
}

float UTerraVivariumSubsystem::TickVivariumCirculation(float DeltaSeconds)
{
	if (DeltaSeconds <= 0.0f)
	{
		return 0.0f;
	}

	const float YieldPerMin = ComputeTotalPassiveBioEnergyPerMinute();
	const float GeneratedEnergy = YieldPerMin * (DeltaSeconds / 60.0f);

	if (UTerraTechTreeSubsystem* Tech = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTerraTechTreeSubsystem>() : nullptr)
	{
		Tech->AddBioEnergy(GeneratedEnergy);
	}

	if (bPlayerInsideSanctuaryVolume && GetGameInstance())
	{
		const float HealAmount = ComputeSanctuaryHpRegenPerSecond() * DeltaSeconds;
		if (HealAmount > 0.0f)
		{
			if (APlayerController* PC = GetGameInstance()->GetFirstLocalPlayerController())
			{
				if (APawn* Pawn = PC->GetPawn())
				{
					if (UTerraSurvivalComponent* Surv = Pawn->FindComponentByClass<UTerraSurvivalComponent>())
					{
						Surv->RestoreSuitIntegrity(HealAmount);
					}
				}
			}
		}
	}

	return GeneratedEnergy;
}

void UTerraVivariumSubsystem::ResetVivariumState()
{
	PlacedFacilities.Empty();
	RestoredSanctuaryCreatures.Empty();
	bVivariumBuilderModeOpen = false;
}

bool UTerraVivariumSubsystem::SaveProgressionToJsonFile(
	const FString& FilePath,
	const FVector& PlayerLocationCm,
	ETerraScaleNotch CurrentNotch,
	float SuitHP) const
{
	const UTerraTechTreeSubsystem* Tech = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTerraTechTreeSubsystem>() : nullptr;
	if (!Tech)
	{
		return false;
	}

	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("schemaVersion"), TerraConstants::SaveSchemaVersion);
	Root->SetNumberField(TEXT("currentNotch"), FTerraScaleMath::NotchToManifestNumber(CurrentNotch));
	Root->SetNumberField(TEXT("suitIntegrityHP"), SuitHP);
	Root->SetNumberField(TEXT("currentBioEnergy"), Tech->CurrentBioEnergy);
	Root->SetNumberField(TEXT("maxBioEnergyCapacity"), Tech->MaxBioEnergyCapacity);

	TArray<TSharedPtr<FJsonValue>> LocArr = {
		MakeShared<FJsonValueNumber>(PlayerLocationCm.X),
		MakeShared<FJsonValueNumber>(PlayerLocationCm.Y),
		MakeShared<FJsonValueNumber>(PlayerLocationCm.Z)
	};
	Root->SetArrayField(TEXT("playerLocationCm"), LocArr);

	TArray<TSharedPtr<FJsonValue>> DiscArr;
	for (const FName& Id : Tech->GetDiscoveredSpecimens())
	{
		DiscArr.Add(MakeShared<FJsonValueString>(Id.ToString()));
	}
	Root->SetArrayField(TEXT("discoveredSpecimens"), DiscArr);

	TArray<TSharedPtr<FJsonValue>> EurekaArr;
	for (const FName& Tag : Tech->GetTriggeredEurekas())
	{
		EurekaArr.Add(MakeShared<FJsonValueString>(Tag.ToString()));
	}
	Root->SetArrayField(TEXT("triggeredEurekas"), EurekaArr);

	TSharedRef<FJsonObject> NodesObj = MakeShared<FJsonObject>();
	for (const TPair<FName, FTerraTechNode>& Pair : Tech->GetAllTechNodes())
	{
		NodesObj->SetNumberField(Pair.Key.ToString(), static_cast<int32>(Pair.Value.State));
	}
	Root->SetObjectField(TEXT("techNodeStates"), NodesObj);

	TArray<TSharedPtr<FJsonValue>> FacArr;
	for (const FTerraPlacedFacility& Fac : PlacedFacilities)
	{
		TSharedRef<FJsonObject> FObj = MakeShared<FJsonObject>();
		FObj->SetStringField(TEXT("guid"), Fac.InstanceGuid.ToString());
		FObj->SetNumberField(TEXT("facilityType"), static_cast<int32>(Fac.FacilityType));
		const FVector P = Fac.WorldTransform.GetLocation();
		FObj->SetArrayField(TEXT("locationCm"), {
			MakeShared<FJsonValueNumber>(P.X),
			MakeShared<FJsonValueNumber>(P.Y),
			MakeShared<FJsonValueNumber>(P.Z)
		});
		FacArr.Add(MakeShared<FJsonValueObject>(FObj));
	}
	Root->SetArrayField(TEXT("placedVivariumFacilities"), FacArr);

	TArray<TSharedPtr<FJsonValue>> CreatArr;
	for (const FTerraRestoredCreatureEntry& C : RestoredSanctuaryCreatures)
	{
		TSharedRef<FJsonObject> CObj = MakeShared<FJsonObject>();
		CObj->SetStringField(TEXT("guid"), C.InstanceGuid.ToString());
		CObj->SetStringField(TEXT("specimenId"), C.SpecimenId.ToString());
		CObj->SetNumberField(TEXT("role"), static_cast<int32>(C.AssignedRole));
		CObj->SetNumberField(TEXT("yieldPerMin"), C.BaseEnergyYieldPerMinute);
		CObj->SetArrayField(TEXT("habitatLocationCm"), {
			MakeShared<FJsonValueNumber>(C.HabitatLocationCm.X),
			MakeShared<FJsonValueNumber>(C.HabitatLocationCm.Y),
			MakeShared<FJsonValueNumber>(C.HabitatLocationCm.Z)
		});
		CreatArr.Add(MakeShared<FJsonValueObject>(CObj));
	}
	Root->SetArrayField(TEXT("restoredSanctuaryCreatures"), CreatArr);

	FString OutputJson;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutputJson);
	if (!FJsonSerializer::Serialize(Root, Writer))
	{
		return false;
	}

	return FFileHelper::SaveStringToFile(OutputJson, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

bool UTerraVivariumSubsystem::LoadProgressionFromJsonFile(
	const FString& FilePath,
	FVector& OutPlayerLocationCm,
	ETerraScaleNotch& OutNotch,
	float& OutSuitHP)
{
	FString RawJson;
	if (!FFileHelper::LoadFileToString(RawJson, *FilePath))
	{
		return false;
	}

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RawJson);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}

	FString SchemaStr;
	if (!Root->TryGetStringField(TEXT("schemaVersion"), SchemaStr) || SchemaStr != TerraConstants::SaveSchemaVersion)
	{
		return false;
	}

	OutNotch = FTerraScaleMath::ManifestNumberToNotch(static_cast<int32>(Root->GetNumberField(TEXT("currentNotch"))));
	OutSuitHP = static_cast<float>(Root->GetNumberField(TEXT("suitIntegrityHP")));

	const TArray<TSharedPtr<FJsonValue>>* LocArr = nullptr;
	if (Root->TryGetArrayField(TEXT("playerLocationCm"), LocArr) && LocArr && LocArr->Num() >= 3)
	{
		OutPlayerLocationCm = FVector((*LocArr)[0]->AsNumber(), (*LocArr)[1]->AsNumber(), (*LocArr)[2]->AsNumber());
	}

	if (UTerraTechTreeSubsystem* Tech = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTerraTechTreeSubsystem>() : nullptr)
	{
		TSet<FName> DiscSet;
		const TArray<TSharedPtr<FJsonValue>>* DiscArr = nullptr;
		if (Root->TryGetArrayField(TEXT("discoveredSpecimens"), DiscArr) && DiscArr)
		{
			for (const TSharedPtr<FJsonValue>& V : *DiscArr) DiscSet.Add(FName(*V->AsString()));
		}

		TSet<FName> EurekaSet;
		const TArray<TSharedPtr<FJsonValue>>* EurekaArr = nullptr;
		if (Root->TryGetArrayField(TEXT("triggeredEurekas"), EurekaArr) && EurekaArr)
		{
			for (const TSharedPtr<FJsonValue>& V : *EurekaArr) EurekaSet.Add(FName(*V->AsString()));
		}

		TMap<FName, ETerraTechNodeState> NodeStates;
		const TSharedPtr<FJsonObject>* NodesObj = nullptr;
		if (Root->TryGetObjectField(TEXT("techNodeStates"), NodesObj) && NodesObj && NodesObj->IsValid())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*NodesObj)->Values)
			{
				NodeStates.Add(FName(*Pair.Key), static_cast<ETerraTechNodeState>(static_cast<int32>(Pair.Value->AsNumber())));
			}
		}

		Tech->RestoreSerializedState(
			static_cast<float>(Root->GetNumberField(TEXT("currentBioEnergy"))),
			static_cast<float>(Root->GetNumberField(TEXT("maxBioEnergyCapacity"))),
			DiscSet,
			EurekaSet,
			NodeStates);
	}

	PlacedFacilities.Empty();
	const TArray<TSharedPtr<FJsonValue>>* FacArr = nullptr;
	if (Root->TryGetArrayField(TEXT("placedVivariumFacilities"), FacArr) && FacArr)
	{
		for (const TSharedPtr<FJsonValue>& V : *FacArr)
		{
			const TSharedPtr<FJsonObject> FObj = V->AsObject();
			if (!FObj.IsValid()) continue;
			FTerraPlacedFacility Fac;
			FGuid::Parse(FObj->GetStringField(TEXT("guid")), Fac.InstanceGuid);
			Fac.FacilityType = static_cast<ETerraVivariumFacilityType>(static_cast<int32>(FObj->GetNumberField(TEXT("facilityType"))));
			const TArray<TSharedPtr<FJsonValue>>& LArr = FObj->GetArrayField(TEXT("locationCm"));
			if (LArr.Num() >= 3)
			{
				Fac.WorldTransform = FTransform(FVector(LArr[0]->AsNumber(), LArr[1]->AsNumber(), LArr[2]->AsNumber()));
			}
			PlacedFacilities.Add(Fac);
		}
	}

	RestoredSanctuaryCreatures.Empty();
	const TArray<TSharedPtr<FJsonValue>>* CreatArr = nullptr;
	if (Root->TryGetArrayField(TEXT("restoredSanctuaryCreatures"), CreatArr) && CreatArr)
	{
		for (const TSharedPtr<FJsonValue>& V : *CreatArr)
		{
			const TSharedPtr<FJsonObject> CObj = V->AsObject();
			if (!CObj.IsValid()) continue;
			FTerraRestoredCreatureEntry C;
			FGuid::Parse(CObj->GetStringField(TEXT("guid")), C.InstanceGuid);
			C.SpecimenId = FName(*CObj->GetStringField(TEXT("specimenId")));
			C.AssignedRole = static_cast<ECreatureRole>(static_cast<int32>(CObj->GetNumberField(TEXT("role"))));
			C.BaseEnergyYieldPerMinute = static_cast<float>(CObj->GetNumberField(TEXT("yieldPerMin")));
			const TArray<TSharedPtr<FJsonValue>>& HArr = CObj->GetArrayField(TEXT("habitatLocationCm"));
			if (HArr.Num() >= 3)
			{
				C.HabitatLocationCm = FVector(HArr[0]->AsNumber(), HArr[1]->AsNumber(), HArr[2]->AsNumber());
			}
			RestoredSanctuaryCreatures.Add(C);
		}
	}

	return true;
}
