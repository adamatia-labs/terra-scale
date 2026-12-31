// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraSpecimenSubsystems.h"
#include "terrascale.h"
#include "TerraActors.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Scalability.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

// ============================================================================
// 1. UTerraQualitySubsystem (`terra.Quality Cine` / `terra.Quality Dev`)
// ============================================================================

static void ApplyConsoleVarFloat(const TCHAR* Name, float Value, EConsoleVariableFlags PriorityFlag = ECVF_SetByScalability)
{
	if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		Var->Set(Value, PriorityFlag);
	}
}

static void ApplyConsoleVarInt(const TCHAR* Name, int32 Value, EConsoleVariableFlags PriorityFlag = ECVF_SetByScalability)
{
	if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		Var->Set(Value, PriorityFlag);
	}
}

void UTerraQualitySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	if (!IConsoleManager::Get().FindConsoleObject(TEXT("terra.Quality")))
	{
		QualityConsoleCmd = IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("terra.Quality"),
			TEXT("Non-destructively switch TERRA SCALE viewport preset: 'terra.Quality Cine' or 'terra.Quality Dev'"),
			FConsoleCommandWithArgsDelegate::CreateUObject(this, &UTerraQualitySubsystem::HandleConsoleQualityCommand),
			ECVF_Default);
	}
}

void UTerraQualitySubsystem::Deinitialize()
{
	if (QualityConsoleCmd)
	{
		IConsoleManager::Get().UnregisterConsoleObject(QualityConsoleCmd);
		QualityConsoleCmd = nullptr;
	}
	Super::Deinitialize();
}

void UTerraQualitySubsystem::HandleConsoleQualityCommand(const TArray<FString>& Args)
{
	if (Args.Num() == 0)
	{
		ToggleQualityPreset();
		return;
	}
	if (Args[0].Equals(TEXT("Dev"), ESearchCase::IgnoreCase))
	{
		ApplyQualityPreset(ETerraQualityPreset::Dev);
	}
	else
	{
		ApplyQualityPreset(ETerraQualityPreset::Cine);
	}
}

void UTerraQualitySubsystem::ApplyQualityPreset(ETerraQualityPreset NewPreset)
{
	ActivePreset = NewPreset;
	Scalability::FQualityLevels Levels = Scalability::GetQualityLevels();

	if (NewPreset == ETerraQualityPreset::Cine)
	{
		// Top-Down Master Documentary Fidelity (@4 Cinematic)
		Levels.SetFromSingleQualityLevel(4);
		Levels.ResolutionQuality = 100.0f;
		Scalability::SetQualityLevels(Levels, true);

		ApplyConsoleVarInt(TEXT("r.MaterialQualityLevel"), 1, ECVF_SetByScalability); // High/Epic -> activates full multi-slab QualitySwitch
		ApplyConsoleVarFloat(TEXT("r.ScreenPercentage"), 100.0f, ECVF_SetByScalability);
		ApplyConsoleVarFloat(TEXT("r.Nanite.MaxPixelsPerEdge"), 0.5f, ECVF_SetByCode);
		ApplyConsoleVarInt(TEXT("r.Nanite.Tessellation"), 1, ECVF_SetByCode);
		ApplyConsoleVarInt(TEXT("r.Lumen.TraceMeshSDFs"), 1, ECVF_SetByCode);
		ApplyConsoleVarFloat(TEXT("r.Lumen.Reflections.MaxRoughnessToTrace"), 0.85f, ECVF_SetByCode);
		UE_LOG(LogTerraScale, Log, TEXT("[terra.Quality] Applied CINE Master Documentary Fidelity preset (100%% res, full Nanite displacement & Substrate)."));
	}
	else
	{
		// Apple Silicon 24GB Unified Memory Lightweight Dev Viewport (@1 Medium, zero .uasset alteration)
		Levels.SetFromSingleQualityLevel(1);
		Levels.ResolutionQuality = 75.0f;
		Scalability::SetQualityLevels(Levels, true);

		ApplyConsoleVarInt(TEXT("r.MaterialQualityLevel"), 2, ECVF_SetByScalability); // Medium -> activates simplified Dev slab via QualitySwitch
		ApplyConsoleVarFloat(TEXT("r.ScreenPercentage"), 75.0f, ECVF_SetByScalability);
		ApplyConsoleVarFloat(TEXT("r.Nanite.MaxPixelsPerEdge"), 2.0f, ECVF_SetByCode);
		ApplyConsoleVarInt(TEXT("r.Lumen.TraceMeshSDFs"), 0, ECVF_SetByCode);
		ApplyConsoleVarFloat(TEXT("r.Lumen.Reflections.MaxRoughnessToTrace"), 0.40f, ECVF_SetByCode);
		UE_LOG(LogTerraScale, Log, TEXT("[terra.Quality] Applied DEV Lightweight Viewport preset (75%% res, QualitySwitch simplified slabs)."));
	}
}

ETerraQualityPreset UTerraQualitySubsystem::ToggleQualityPreset()
{
	const ETerraQualityPreset Next = (ActivePreset == ETerraQualityPreset::Cine)
		? ETerraQualityPreset::Dev
		: ETerraQualityPreset::Cine;
	ApplyQualityPreset(Next);
	return Next;
}

// ============================================================================
// 2. USpecimenRegistrySubsystem (`O(1) Mesh -> SpecimenId` & Manifest Loader)
// ============================================================================

static ETerraSpecimenDomain ParseDomainString(const FString& DomStr)
{
	if (DomStr.Equals(TEXT("FLORA"), ESearchCase::IgnoreCase)) return ETerraSpecimenDomain::FLORA;
	if (DomStr.Equals(TEXT("FUNGI"), ESearchCase::IgnoreCase) || DomStr.StartsWith(TEXT("FUNGI"), ESearchCase::IgnoreCase)) return ETerraSpecimenDomain::FUNGI;
	if (DomStr.Equals(TEXT("MINERAL_ROCK"), ESearchCase::IgnoreCase)) return ETerraSpecimenDomain::MINERAL_ROCK;
	return ETerraSpecimenDomain::FAUNA;
}

void USpecimenRegistrySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	const FString SavedManifest = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("RemoteSpecimens/specimen_manifest.json"));
	const FString PackagedManifest = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("TerraScale/Data/specimen_manifest.terramanifest"));
	const FString LegacyContentManifest = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("TerraScale/Data/specimen_manifest.json"));

	if (FPaths::FileExists(SavedManifest))
	{
		LoadManifestFromJsonFile(SavedManifest);
	}
	else if (FPaths::FileExists(PackagedManifest))
	{
		LoadManifestFromJsonFile(PackagedManifest);
	}
	else if (FPaths::FileExists(LegacyContentManifest))
	{
		LoadManifestFromJsonFile(LegacyContentManifest);
	}

	AutoBindImportedSpecimenMeshes();
}

void USpecimenRegistrySubsystem::EnrichV23GameplayDefaults(FTerraSpecimenRecord& Record) const
{
	const FString CodeStr = Record.CreatureOrAssetCode.ToString();

	if (Record.Domain == ETerraSpecimenDomain::FAUNA)
	{
		Record.bSilenceAfterDiscovery = false;
		if (CodeStr == TEXT("CR_14") || CodeStr == TEXT("CR_08"))
		{
			// Territorial / defensive armored arthropods (Beetle / Giant Crustacean)
			Record.HostilityClass = ETerraHostilityClass::TERRITORIAL_DEFENSIVE;
			Record.BaseBioEnergyReward = 45.0f;
			Record.HazardProximityBonusEnergy = 35.0f;
			Record.TerritorialDamageHP = 24.0f;
			Record.VivariumPassiveEnergyPerMinute = 14.0f;
		}
		else if (CodeStr == TEXT("CR_03") || CodeStr == TEXT("CR_02"))
		{
			// Carpenter Ant / Micro Arthropod involved in INT_01 Honeydew Symbiosis Eureka
			Record.HostilityClass = (CodeStr == TEXT("CR_03"))
				? ETerraHostilityClass::TERRITORIAL_DEFENSIVE
				: ETerraHostilityClass::MICRO_EVASIVE;
			Record.BaseBioEnergyReward = 32.0f;
			Record.HazardProximityBonusEnergy = 20.0f;
			Record.TerritorialDamageHP = (CodeStr == TEXT("CR_03")) ? 16.0f : 0.0f;
			Record.VivariumPassiveEnergyPerMinute = 18.0f;
			Record.EurekaInteractionTag = TEXT("EUREKA_ANT_APHID_HONEYDEW");
		}
		else
		{
			// Butterfly (CR_01) & Wetland Tree Frog (CR_16)
			Record.HostilityClass = ETerraHostilityClass::MICRO_EVASIVE;
			Record.BaseBioEnergyReward = 35.0f;
			Record.VivariumPassiveEnergyPerMinute = 12.0f;
			if (CodeStr == TEXT("CR_16"))
			{
				Record.EurekaInteractionTag = TEXT("EUREKA_WETLAND_ADHESION_BUOYANCY");
			}
		}
	}
	else if (Record.Domain == ETerraSpecimenDomain::FUNGI)
	{
		Record.HostilityClass = ETerraHostilityClass::PASSIVE;
		Record.BaseBioEnergyReward = 28.0f;
		Record.VivariumPassiveEnergyPerMinute = 9.0f;
		Record.EurekaInteractionTag = TEXT("EUREKA_CAVERN_BIOLUM_PRISM");
	}
	else
	{
		// Static Flora, Rocks & Mineral Clusters: 1st-time discovery reward only (infinite farming blocked)
		Record.HostilityClass = ETerraHostilityClass::PASSIVE;
		Record.bSilenceAfterDiscovery = true;
		Record.BaseBioEnergyReward = (Record.Archetype.Contains(TEXT("MINERAL_CLUSTER")) || Record.bTagStalactiteDripTip)
			? 26.0f
			: 14.0f;
		if (Record.bTagStalactiteDripTip)
		{
			Record.EurekaInteractionTag = TEXT("EUREKA_KARST_WATER_SURFACE_TENSION");
		}
		else if (CodeStr == TEXT("MN_01") || CodeStr == TEXT("MN_02"))
		{
			Record.EurekaInteractionTag = TEXT("EUREKA_CAVERN_BIOLUM_PRISM");
		}
		else if (CodeStr == TEXT("FL_05"))
		{
			Record.EurekaInteractionTag = TEXT("EUREKA_WETLAND_ADHESION_BUOYANCY");
		}
	}

	// Map WS_01 Tier 1~3 Tech Node Unlocks
	if (CodeStr == TEXT("RK_01") || CodeStr == TEXT("RK_02")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T1_BASALT_SANCTUARY"));
	if (CodeStr == TEXT("FL_01")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T1_DEW_RECOVERY_POD"));
	if (CodeStr == TEXT("CR_16")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T2_FROG_WET_ADHESION"));
	if (CodeStr == TEXT("FL_05")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T2_WATERLILY_BUOYANCY"));
	if (CodeStr == TEXT("FG_01") || CodeStr == TEXT("MN_01") || CodeStr == TEXT("MN_02")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T2_BIOLUM_CALCITE_OPTICS"));
	if (CodeStr == TEXT("MN_04")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T2_SURFACE_TENSION_SHIELD"));
	if (CodeStr == TEXT("CR_14")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T2_BEETLE_PHEROMONE_DECOY"));
	if (CodeStr == TEXT("CR_01")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T3_BUTTERFLY_SCALE_GLIDER"));
	if (CodeStr == TEXT("CR_03") || CodeStr == TEXT("CR_02")) Record.UnlocksTechNodeIds.AddUnique(TEXT("TECH_T3_SYMBIOTIC_HONEYDEW_CYCLE"));
}

bool USpecimenRegistrySubsystem::LoadManifestFromJsonFile(const FString& JsonFilePath)
{
	FString RawJson;
	if (!FFileHelper::LoadFileToString(RawJson, *JsonFilePath))
	{
		return false;
	}

	TSharedPtr<FJsonObject> RootObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RawJson);
	if (!FJsonSerializer::Deserialize(Reader, RootObj) || !RootObj.IsValid())
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* SpecimensArray = nullptr;
	if (!RootObj->TryGetArrayField(TEXT("specimens"), SpecimensArray) || !SpecimensArray)
	{
		return false;
	}

	SpecimenRecordsById.Empty();

	for (const TSharedPtr<FJsonValue>& Val : *SpecimensArray)
	{
		const TSharedPtr<FJsonObject> Obj = Val->AsObject();
		if (!Obj.IsValid())
		{
			continue;
		}

		FTerraSpecimenRecord Rec;
		Rec.SpecimenId = FName(*Obj->GetStringField(TEXT("specimenId")));
		if (Rec.SpecimenId.IsNone())
		{
			continue;
		}

		FString CodeStr;
		if (Obj->TryGetStringField(TEXT("creatureOrAssetCode"), CodeStr))
		{
			Rec.CreatureOrAssetCode = FName(*CodeStr);
		}
		else
		{
			Rec.CreatureOrAssetCode = Rec.SpecimenId;
		}

		FString BiomeStr;
		if (Obj->TryGetStringField(TEXT("mvpBiomeId"), BiomeStr) && !BiomeStr.IsEmpty())
		{
			Rec.MvpBiomeId = FName(*BiomeStr);
		}

		FString DomainStr;
		Obj->TryGetStringField(TEXT("domain"), DomainStr);
		Rec.Domain = ParseDomainString(DomainStr);

		Obj->TryGetStringField(TEXT("archetype"), Rec.Archetype);
		Obj->TryGetStringField(TEXT("scientificName"), Rec.ScientificName);
		Obj->TryGetStringField(TEXT("commonNameKR"), Rec.CommonNameKR);
		Obj->TryGetStringField(TEXT("commonNameEN"), Rec.CommonNameEN);
		Obj->TryGetStringField(TEXT("chemicalFormula"), Rec.ChemicalFormula);

		if (const TSharedPtr<FJsonObject>* PhysObj = nullptr; Obj->TryGetObjectField(TEXT("physicalMetrics"), PhysObj) && PhysObj->IsValid())
		{
			(*PhysObj)->TryGetNumberField(TEXT("targetExtentMeters"), Rec.TargetExtentMeters);
			(*PhysObj)->TryGetBoolField(TEXT("tagStalactiteDripTip"), Rec.bTagStalactiteDripTip);
		}

		if (const TSharedPtr<FJsonObject>* OptObj = nullptr; Obj->TryGetObjectField(TEXT("opticalFocus"), OptObj) && OptObj->IsValid())
		{
			(*OptObj)->TryGetNumberField(TEXT("optimalNotchMin"), Rec.OptimalNotchMin);
			(*OptObj)->TryGetNumberField(TEXT("optimalNotchMax"), Rec.OptimalNotchMax);
			double RecZoom = 1.0;
			if ((*OptObj)->TryGetNumberField(TEXT("recommendedOpticalZoom"), RecZoom))
			{
				Rec.RecommendedOpticalZoom = static_cast<float>(RecZoom);
			}
			(*OptObj)->TryGetNumberField(TEXT("focusPriorityTier"), Rec.FocusPriorityTier);
			(*OptObj)->TryGetBoolField(TEXT("silenceAfterDiscovery"), Rec.bSilenceAfterDiscovery);
		}

		if (const TSharedPtr<FJsonObject>* GameObj = nullptr; Obj->TryGetObjectField(TEXT("gameplayBinding"), GameObj) && GameObj->IsValid())
		{
			FString HousingMat;
			if ((*GameObj)->TryGetStringField(TEXT("unlocksHousingMaterial"), HousingMat) && !HousingMat.IsEmpty())
			{
				Rec.UnlocksHousingMaterial = FName(*HousingMat);
			}
		}

		if (const TSharedPtr<FJsonObject>* OutObj = nullptr; Obj->TryGetObjectField(TEXT("outputs"), OutObj) && OutObj->IsValid())
		{
			(*OutObj)->TryGetStringField(TEXT("ue5GlbSha256"), Rec.Ue5GlbSha256);
			FString RelGlbPath;
			if ((*OutObj)->TryGetStringField(TEXT("ue5GlbPath"), RelGlbPath) && !RelGlbPath.IsEmpty())
			{
				const FString Stem = FPaths::GetBaseFilename(RelGlbPath);
				Rec.Ue5MeshPackagePath = FString::Printf(TEXT("/Game/TerraScale/Specimens/%s/%s.%s"), *DomainStr, *Stem, *Stem);
			}

			FString ExplicitAssetPath;
			if ((*OutObj)->TryGetStringField(TEXT("ue5ImportedAssetPath"), ExplicitAssetPath) && !ExplicitAssetPath.IsEmpty())
			{
				Rec.Ue5MeshPackagePath = ExplicitAssetPath;
			}

			// Direct 1 UU = 1 cm socket coordinates (`DO NOT multiply by 100`)
			if (const TSharedPtr<FJsonObject>* SocksObj = nullptr; (*OutObj)->TryGetObjectField(TEXT("socketsCm"), SocksObj) && SocksObj->IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& SockPair : (*SocksObj)->Values)
				{
					const TArray<TSharedPtr<FJsonValue>>* Coords = nullptr;
					if (SockPair.Value.IsValid() && SockPair.Value->TryGetArray(Coords) && Coords && Coords->Num() >= 3)
					{
						const FVector DirectCm(
							(*Coords)[0]->AsNumber(),
							(*Coords)[1]->AsNumber(),
							(*Coords)[2]->AsNumber());
						Rec.SocketsCmDirect.Add(FName(*SockPair.Key), DirectCm);
					}
				}
			}
		}

		EnrichV23GameplayDefaults(Rec);
		SpecimenRecordsById.Add(Rec.SpecimenId, Rec);
	}

	UE_LOG(LogTerraScale, Log, TEXT("[SpecimenRegistry] Loaded %d real-scan specimens from %s"), SpecimenRecordsById.Num(), *JsonFilePath);
	return SpecimenRecordsById.Num() > 0;
}

void USpecimenRegistrySubsystem::RegisterMeshForSpecimen(const UStaticMesh* Mesh, FName SpecimenId)
{
	if (Mesh && !SpecimenId.IsNone())
	{
		MeshToSpecimenIdMap.Add(TObjectKey<const UStaticMesh>(Mesh), SpecimenId);
	}
}

int32 USpecimenRegistrySubsystem::AutoBindImportedSpecimenMeshes()
{
	int32 BoundCount = 0;
	for (const TPair<FName, FTerraSpecimenRecord>& Pair : SpecimenRecordsById)
	{
		if (Pair.Value.Ue5MeshPackagePath.IsEmpty())
		{
			continue;
		}
		if (UStaticMesh* LoadedMesh = LoadObject<UStaticMesh>(nullptr, *Pair.Value.Ue5MeshPackagePath))
		{
			RegisterMeshForSpecimen(LoadedMesh, Pair.Key);
			++BoundCount;
		}
	}
	return BoundCount;
}

FName USpecimenRegistrySubsystem::ResolveSpecimenIdFromMesh(const UStaticMesh* Mesh) const
{
	if (!Mesh)
	{
		return NAME_None;
	}
	if (const FName* Found = MeshToSpecimenIdMap.Find(TObjectKey<const UStaticMesh>(Mesh)))
	{
		return *Found;
	}
	return NAME_None;
}

bool USpecimenRegistrySubsystem::ResolveSpecimenFromHit(const FHitResult& Hit, FTerraSpecimenRecord& OutRecord) const
{
	if (const ATerraSpecimenActor* SpecActor = Cast<ATerraSpecimenActor>(Hit.GetActor()))
	{
		if (GetSpecimenRecord(SpecActor->SpecimenId, OutRecord))
		{
			return true;
		}
	}

	if (const UStaticMeshComponent* MeshComp = Cast<UStaticMeshComponent>(Hit.GetComponent()))
	{
		const FName FoundId = ResolveSpecimenIdFromMesh(MeshComp->GetStaticMesh());
		if (!FoundId.IsNone())
		{
			return GetSpecimenRecord(FoundId, OutRecord);
		}
	}
	return false;
}

bool USpecimenRegistrySubsystem::GetSpecimenRecord(FName SpecimenId, FTerraSpecimenRecord& OutRecord) const
{
	if (const FTerraSpecimenRecord* Found = SpecimenRecordsById.Find(SpecimenId))
	{
		OutRecord = *Found;
		return true;
	}
	return false;
}

TArray<FTerraSpecimenRecord> USpecimenRegistrySubsystem::GetAllSpecimenRecords() const
{
	TArray<FTerraSpecimenRecord> Out;
	SpecimenRecordsById.GenerateValueArray(Out);
	return Out;
}

int32 USpecimenRegistrySubsystem::GetBiomeTotalSpecimenCount(FName BiomeId) const
{
	int32 Count = 0;
	for (const TPair<FName, FTerraSpecimenRecord>& Pair : SpecimenRecordsById)
	{
		if (Pair.Value.MvpBiomeId == BiomeId)
		{
			++Count;
		}
	}
	return Count;
}

// ============================================================================
// 3. UTerraSpecimenFocusSubsystem (4-Stage Optical Focus, Zoom & Rack Focus)
// ============================================================================

void UTerraSpecimenFocusSubsystem::SetViewfinderActive(bool bActive)
{
	bViewfinderActiveRMB = bActive;
	if (!bViewfinderActiveRMB)
	{
		bManualRackFocusEnabled = false;
		StationaryDwellSeconds = 0.0f;
		bDocumentaryCaptionVisible = false;
		LockedSpecimenId = NAME_None;
	}
}

float UTerraSpecimenFocusSubsystem::AdjustOpticalZoom(float WheelDelta)
{
	return SetOpticalZoom(OpticalZoomMultiplier + WheelDelta);
}

float UTerraSpecimenFocusSubsystem::SetOpticalZoom(float ExactZoom)
{
	OpticalZoomMultiplier = FMath::Clamp(ExactZoom, TerraConstants::OpticalZoomMin, TerraConstants::OpticalZoomMax);
	return OpticalZoomMultiplier;
}

float UTerraSpecimenFocusSubsystem::CycleManualRackFocusPlane(float PushFactor)
{
	if (!bManualRackFocusEnabled)
	{
		bManualRackFocusEnabled = true;
		ManualFocusPlaneDistanceCm = FMath::Max(1.0f, LockedSpecimenDistanceCm);
	}
	ManualFocusPlaneDistanceCm = FMath::Clamp(ManualFocusPlaneDistanceCm * (1.0f + PushFactor), 0.25f, 5000.0f);
	return ManualFocusPlaneDistanceCm;
}

void UTerraSpecimenFocusSubsystem::ResetToAutoFocus()
{
	bManualRackFocusEnabled = false;
}

void UTerraSpecimenFocusSubsystem::RegisterCandidateTarget(const FTerraOpticalCandidate& Candidate)
{
	RegisteredCandidates.Add(Candidate);
}

void UTerraSpecimenFocusSubsystem::ClearCandidateTargets()
{
	RegisteredCandidates.Reset();
}

void UTerraSpecimenFocusSubsystem::MarkStaticSpecimenSilenced(FName SpecimenId)
{
	if (!SpecimenId.IsNone())
	{
		SilencedStaticSpecimens.Add(SpecimenId);
	}
}

FName UTerraSpecimenFocusSubsystem::EvaluateViewfinderFrame(
	float DeltaTime,
	const FVector& CameraWorldLocationCm,
	const FVector& CameraForwardVector,
	ETerraScaleNotch CurrentNotch,
	const USpecimenRegistrySubsystem* RegistryOverride)
{
	ActiveGlobalOutlineHighlightCount = 0; // Global highlighting is strictly prohibited (0 outlines)

	const FVector SafeForward = CameraForwardVector.GetSafeNormal();
	float AngularPanDegPerSec = 0.0f;
	if (bHasPreviousForward && DeltaTime > 1e-4f)
	{
		const float Dot = FMath::Clamp(static_cast<float>(PreviousCameraForward.Dot(SafeForward)), -1.0f, 1.0f);
		AngularPanDegPerSec = FMath::RadiansToDegrees(FMath::Acos(Dot)) / DeltaTime;
	}
	PreviousCameraForward = SafeForward;
	bHasPreviousForward = true;

	const USpecimenRegistrySubsystem* Registry = RegistryOverride;
	if (!Registry && GetWorld() && GetWorld()->GetGameInstance())
	{
		Registry = GetWorld()->GetGameInstance()->GetSubsystem<USpecimenRegistrySubsystem>();
	}
	if (!Registry || !bViewfinderActiveRMB)
	{
		LockedSpecimenId = NAME_None;
		bDocumentaryCaptionVisible = false;
		StationaryDwellSeconds = 0.0f;
		return NAME_None;
	}

	const int32 ActiveNotchNumber = FTerraScaleMath::NotchToManifestNumber(CurrentNotch);
	const double ActiveScaleS = FTerraScaleMath::GetNotchScaleFactorS(CurrentNotch);

	// Live Gameplay Optical Cone Raycast: when no synthetic unit-test candidates were pre-registered,
	// cast a 2.5-deg multi-ray optical fan into the 3D world and resolve PCG/HISM/Actor hits in O(1)!
	TArray<FTerraOpticalCandidate> LiveCandidates;
	const TArray<FTerraOpticalCandidate>* SourceCandidates = &RegisteredCandidates;

	if (RegisteredCandidates.Num() == 0 && RegistryOverride == nullptr && GetWorld())
	{
		UWorld* W = GetWorld();
		const_cast<USpecimenRegistrySubsystem*>(Registry)->AutoBindImportedSpecimenMeshes();

		const float MaxTraceRangeCm = static_cast<float>(FMath::Clamp(3400.0 * FMath::Pow(ActiveScaleS, 0.72), 24.0, 3600.0));
		CenterSightlineHitDistanceCm = static_cast<float>(FMath::Clamp(240.0 * ActiveScaleS, 1.4, 240.0));
		FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(TerraOpticalViewfinderTrace), true);
		for (TActorIterator<APawn> PawnIt(W); PawnIt; ++PawnIt)
		{
			QueryParams.AddIgnoredActor(*PawnIt);
		}

		FVector BasisRight, BasisUp;
		SafeForward.FindBestAxisVectors(BasisRight, BasisUp);
		const float ConeTan = FMath::Tan(FMath::DegreesToRadians(TerraConstants::OpticalConeHalfAngleDeg * 0.9f));

		TSet<FName> SeenIds;
		for (int32 RayIdx = 0; RayIdx < 9; ++RayIdx)
		{
			FVector RayDir = SafeForward;
			if (RayIdx > 0)
			{
				const float RingScale = (RayIdx <= 4) ? 0.48f : 0.92f;
				const float AngleRad = ((RayIdx - 1) % 4) * ( HALF_PI );
				RayDir = (SafeForward + (BasisRight * FMath::Cos(AngleRad) + BasisUp * FMath::Sin(AngleRad)) * (ConeTan * RingScale)).GetSafeNormal();
			}

			TArray<FHitResult> Hits;
			W->LineTraceMultiByChannel(
				Hits,
				CameraWorldLocationCm,
				CameraWorldLocationCm + RayDir * MaxTraceRangeCm,
				ECC_Visibility,
				QueryParams);

			// Also check single blocking hit on Visibility channel
			FHitResult SingleHit;
			if (W->LineTraceSingleByChannel(SingleHit, CameraWorldLocationCm, CameraWorldLocationCm + RayDir * MaxTraceRangeCm, ECC_Visibility, QueryParams))
			{
				if (RayIdx == 0 && SingleHit.Distance > 0.2f)
				{
					CenterSightlineHitDistanceCm = SingleHit.Distance;
				}
				Hits.Add(SingleHit);
			}

			for (const FHitResult& Hit : Hits)
			{
				FTerraSpecimenRecord HitRec;
				if (Registry->ResolveSpecimenFromHit(Hit, HitRec) && !HitRec.SpecimenId.IsNone())
				{
					const FName Key = FName(*FString::Printf(TEXT("%s_%d"), *HitRec.SpecimenId.ToString(), FMath::RoundToInt(Hit.Distance * 0.2f)));
					if (!SeenIds.Contains(Key))
					{
						SeenIds.Add(Key);
						FTerraOpticalCandidate LiveCand;
						LiveCand.SpecimenId = HitRec.SpecimenId;
						LiveCand.WorldLocationCm = Hit.ImpactPoint.IsNearlyZero() ? Hit.Location : Hit.ImpactPoint;
						LiveCand.BoundingRadiusCm = static_cast<float>(FMath::Max(0.25, HitRec.TargetExtentMeters * 50.0));
						if (const ATerraSpecimenActor* SpecActor = Cast<ATerraSpecimenActor>(Hit.GetActor()))
						{
							LiveCand.bIsEurekaActiveNow = SpecActor->bExhibitingEurekaInteraction;
						}
						else
						{
							LiveCand.bIsEurekaActiveNow = !HitRec.EurekaInteractionTag.IsNone();
						}
						LiveCandidates.Add(LiveCand);
					}
				}
			}
		}

		// Sub-centimeter dynamic fauna inside the 2.5-deg optical cone (`4.8 mm ~ 8.5 mm` ants/beetles between discrete fan rays)
		const float CosConeLimit = FMath::Cos(FMath::DegreesToRadians(TerraConstants::OpticalConeHalfAngleDeg + 0.5f));
		for (TActorIterator<ATerraSpecimenActor> SpecIt(W); SpecIt; ++SpecIt)
		{
			ATerraSpecimenActor* SpecActor = *SpecIt;
			if (!SpecActor || SpecActor->SpecimenId.IsNone())
			{
				continue;
			}
			const FVector ToSpec = SpecActor->GetActorLocation() - CameraWorldLocationCm;
			const double Dist = ToSpec.Size();
			if (Dist > 0.05 && Dist <= MaxTraceRangeCm && (ToSpec / Dist).Dot(SafeForward) >= CosConeLimit)
			{
				const FName Key = FName(*FString::Printf(TEXT("%s_ACT"), *SpecActor->SpecimenId.ToString()));
				if (!SeenIds.Contains(Key))
				{
					SeenIds.Add(Key);
					FTerraOpticalCandidate LiveCand;
					LiveCand.SpecimenId = SpecActor->SpecimenId;
					LiveCand.WorldLocationCm = SpecActor->GetActorLocation();
					LiveCand.BoundingRadiusCm = FMath::Max(0.25f, static_cast<float>(SpecActor->SpecimenMeshComponent->Bounds.SphereRadius));
					LiveCand.bIsEurekaActiveNow = SpecActor->bExhibitingEurekaInteraction;
					LiveCandidates.Add(LiveCand);
				}
			}
		}
		SourceCandidates = &LiveCandidates;
	}

	struct FScoredCandidate
	{
		FName SpecimenId;
		FTerraSpecimenRecord Record;
		float DistanceCm;
		float EffectiveAngleDeg;
		int32 PriorityTier;
		bool bEureka;
	};

	TArray<FScoredCandidate> Eligible;

	for (const FTerraOpticalCandidate& Cand : *SourceCandidates)
	{
		FTerraSpecimenRecord Rec;
		if (!Registry->GetSpecimenRecord(Cand.SpecimenId, Rec))
		{
			continue;
		}

		// Gate 1: Notch 1..4 Scale Band Cutoff
		if (ActiveNotchNumber < Rec.OptimalNotchMin || ActiveNotchNumber > Rec.OptimalNotchMax)
		{
			continue;
		}

		// Gate 2: Post-Discovery Static Silence Filter
		if (Rec.bSilenceAfterDiscovery && SilencedStaticSpecimens.Contains(Cand.SpecimenId))
		{
			continue;
		}

		// Gate 3: Central 2.5 deg Optical Cone
		const FVector ToTarget = Cand.WorldLocationCm - CameraWorldLocationCm;
		const float DistCm = static_cast<float>(ToTarget.Size());
		if (DistCm <= 1e-3f)
		{
			continue;
		}

		const FVector Dir = ToTarget / DistCm;
		const float CenterAngleDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(static_cast<float>(SafeForward.Dot(Dir)), -1.0f, 1.0f)));
		const float SubtenseDeg = FMath::Min(0.95f, FMath::RadiansToDegrees(FMath::Atan2(Cand.BoundingRadiusCm * 0.45f, DistCm)));
		const float EffectiveAngleDeg = FMath::Max(0.0f, CenterAngleDeg - SubtenseDeg);

		if (EffectiveAngleDeg > TerraConstants::OpticalConeHalfAngleDeg)
		{
			continue;
		}

		if (bManualRackFocusEnabled)
		{
			const float RelDiff = FMath::Abs(DistCm - ManualFocusPlaneDistanceCm) / FMath::Max(1.0f, ManualFocusPlaneDistanceCm);
			if (RelDiff > 0.38f)
			{
				continue;
			}
		}

		Eligible.Add({Cand.SpecimenId, Rec, DistCm, EffectiveAngleDeg, Rec.FocusPriorityTier, Cand.bIsEurekaActiveNow});
	}

	if (Eligible.Num() == 0)
	{
		LockedSpecimenId = NAME_None;
		StationaryDwellSeconds = 0.0f;
		bDocumentaryCaptionVisible = false;
		return NAME_None;
	}

	if (bManualRackFocusEnabled)
	{
		Eligible.Sort([this](const FScoredCandidate& A, const FScoredCandidate& B)
		{
			const float Da = FMath::Abs(A.DistanceCm - ManualFocusPlaneDistanceCm);
			const float Db = FMath::Abs(B.DistanceCm - ManualFocusPlaneDistanceCm);
			if (!FMath::IsNearlyEqual(Da, Db, 0.05f))
			{
				return Da < Db;
			}
			return A.PriorityTier < B.PriorityTier;
		});
	}
	else
	{
		Eligible.Sort([](const FScoredCandidate& A, const FScoredCandidate& B)
		{
			if (A.PriorityTier != B.PriorityTier)
			{
				return A.PriorityTier < B.PriorityTier;
			}
			if (!FMath::IsNearlyEqual(A.EffectiveAngleDeg, B.EffectiveAngleDeg, 0.15f))
			{
				return A.EffectiveAngleDeg < B.EffectiveAngleDeg;
			}
			return A.DistanceCm < B.DistanceCm;
		});
	}

	const FScoredCandidate& Winner = Eligible[0];
	if (LockedSpecimenId != Winner.SpecimenId)
	{
		LockedSpecimenId = Winner.SpecimenId;
		StationaryDwellSeconds = 0.0f;
		bDocumentaryCaptionVisible = false;
	}

	LockedSpecimenDistanceCm = Winner.DistanceCm;
	bLockedTargetHasEureka = Winner.bEureka;

	if (AngularPanDegPerSec <= 8.5f)
	{
		StationaryDwellSeconds += DeltaTime;
	}
	else
	{
		StationaryDwellSeconds = FMath::Max(0.0f, StationaryDwellSeconds - DeltaTime * 2.0f);
	}

	if (StationaryDwellSeconds >= TerraConstants::DocumentaryCaptionDwellSec)
	{
		bDocumentaryCaptionVisible = true;
		ActiveCaptionTitleKR = Winner.Record.CommonNameKR;
		ActiveCaptionScientific = Winner.Record.ChemicalFormula.IsEmpty()
			? Winner.Record.ScientificName
			: FString::Printf(TEXT("%s (%s)"), *Winner.Record.ScientificName, *Winner.Record.ChemicalFormula);
	}
	else
	{
		bDocumentaryCaptionVisible = false;
	}

	return LockedSpecimenId;
}
