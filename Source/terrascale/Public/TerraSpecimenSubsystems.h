// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/ObjectKey.h"
#include "TerraTypes.h"
#include "TerraSpecimenSubsystems.generated.h"

class UStaticMesh;
class UPrimitiveComponent;
class IConsoleObject;

/**
 * Non-Destructive Top-Down Quality Preset Controller (`terra.Quality Cine` / `terra.Quality Dev`).
 * Switches scalability CVars & Material QualitySwitch levels at runtime without touching any `.uasset`.
 */
UCLASS()
class TERRASCALE_API UTerraQualitySubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|Quality")
	ETerraQualityPreset ActivePreset = ETerraQualityPreset::Cine;

	UFUNCTION(BlueprintCallable, Category = "TerraScale|Quality")
	void ApplyQualityPreset(ETerraQualityPreset NewPreset);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|Quality")
	ETerraQualityPreset ToggleQualityPreset();

private:
	IConsoleObject* QualityConsoleCmd = nullptr;
	void HandleConsoleQualityCommand(const TArray<FString>& Args);
};

/**
 * Zero-Actor-Overhead O(1) Specimen Registry Subsystem (`Mesh -> SpecimenId` Hash Map):
 *   - Loads `specimen_manifest.json` (`v2.2.0` schema + `v2.3.0` gameplay extension defaults).
 *   - Resolves PCG, HISM (`UHierarchicalInstancedStaticMeshComponent`), and `UStaticMeshComponent`
 *     hit results in O(1) via `TObjectKey<const UStaticMesh>` without spawning per-instance Actors.
 */
UCLASS()
class TERRASCALE_API USpecimenRegistrySubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	/** Load or reload `specimen_manifest.json` from an explicit path (or default `Saved/RemoteSpecimens/specimen_manifest.json`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|SpecimenRegistry")
	bool LoadManifestFromJsonFile(const FString& JsonFilePath);

	/** Register a `UStaticMesh` asset against a `SpecimenId` in the O(1) reverse lookup table. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|SpecimenRegistry")
	void RegisterMeshForSpecimen(const UStaticMesh* Mesh, FName SpecimenId);

	/** Automatically bind any already-imported `/Game/TerraScale/Specimens/...` StaticMeshes in memory/disk. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|SpecimenRegistry")
	int32 AutoBindImportedSpecimenMeshes();

	/** O(1) reverse lookup from a `UStaticMesh*` to its `SpecimenId`. */
	UFUNCTION(BlueprintPure, Category = "TerraScale|SpecimenRegistry")
	FName ResolveSpecimenIdFromMesh(const UStaticMesh* Mesh) const;

	/** O(1) reverse lookup from a trace `FHitResult` (works for PCG/HISM instances, StaticMeshes, and `ATerraSpecimenActor`). */
	UFUNCTION(BlueprintPure, Category = "TerraScale|SpecimenRegistry")
	bool ResolveSpecimenFromHit(const FHitResult& Hit, FTerraSpecimenRecord& OutRecord) const;

	UFUNCTION(BlueprintPure, Category = "TerraScale|SpecimenRegistry")
	bool GetSpecimenRecord(FName SpecimenId, FTerraSpecimenRecord& OutRecord) const;

	UFUNCTION(BlueprintPure, Category = "TerraScale|SpecimenRegistry")
	int32 GetTotalSpecimenCount() const { return SpecimenRecordsById.Num(); }

	UFUNCTION(BlueprintPure, Category = "TerraScale|SpecimenRegistry")
	TArray<FTerraSpecimenRecord> GetAllSpecimenRecords() const;

	UFUNCTION(BlueprintPure, Category = "TerraScale|SpecimenRegistry")
	int32 GetBiomeTotalSpecimenCount(FName BiomeId) const;

	const TMap<FName, FTerraSpecimenRecord>& GetSpecimenMap() const { return SpecimenRecordsById; }

private:
	UPROPERTY()
	TMap<FName, FTerraSpecimenRecord> SpecimenRecordsById;

	TMap<TObjectKey<const UStaticMesh>, FName> MeshToSpecimenIdMap;

	void EnrichV23GameplayDefaults(FTerraSpecimenRecord& Record) const;
};

/** Candidate entry evaluated inside the `2.5 deg` optical viewfinder cone. */
USTRUCT(BlueprintType)
struct TERRASCALE_API FTerraOpticalCandidate
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "OpticalFocus")
	FName SpecimenId = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category = "OpticalFocus")
	FVector WorldLocationCm = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "OpticalFocus")
	float BoundingRadiusCm = 5.0f;

	UPROPERTY(BlueprintReadOnly, Category = "OpticalFocus")
	bool bIsEurekaActiveNow = false;
};

/**
 * 4-Stage Optical Viewfinder & Manual Rack Focus World Subsystem:
 *   1. Central single golden focus reticle (`0` global surrounding outline highlights).
 *   2. Current notch band cutoff (`CurrentNotch in [OptimalNotchMin, OptimalNotchMax]`).
 *   3. Central `2.5 deg` cone + 4-Tier priority snap (`Dynamic Fauna > Fungi/Crystal > Unrecorded Static > Silenced`).
 *   4. RMB + Wheel: stepless `1.0x ~ 2.5x` Optical Zoom.
 *   5. RMB + Wheel-Click: Manual Rack Focus (`ManualFocusPlaneDistanceCm`) pushing DoF across overlapping targets.
 *   6. Post-discovery static silence filter (`>= 1.0s` stationary dwell required for silent documentary caption).
 */
UCLASS()
class TERRASCALE_API UTerraSpecimenFocusSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	bool bViewfinderActiveRMB = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	float OpticalZoomMultiplier = 1.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	bool bManualRackFocusEnabled = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	float ManualFocusPlaneDistanceCm = 120.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	FName LockedSpecimenId = NAME_None;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	float LockedSpecimenDistanceCm = 120.0f;

	/** Real-time center sightline surface hit distance (cm) for crisp viewfinder autofocus even before specimen lock. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	float CenterSightlineHitDistanceCm = 120.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	bool bLockedTargetHasEureka = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	float StationaryDwellSeconds = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	bool bDocumentaryCaptionVisible = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	FString ActiveCaptionTitleKR;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	FString ActiveCaptionScientific;

	/** Strictly 0 surrounding global glow highlights at all times (enforced invariant). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "TerraScale|OpticalFocus")
	int32 ActiveGlobalOutlineHighlightCount = 0;

	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	void SetViewfinderActive(bool bActive);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	float AdjustOpticalZoom(float WheelDelta);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	float SetOpticalZoom(float ExactZoom);

	/** RMB + Middle-Wheel Click: cycle/push Manual DoF Focus Plane (`Rack Focus`) along cone sightline. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	float CycleManualRackFocusPlane(float PushFactor = 0.45f);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	void ResetToAutoFocus();

	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	void RegisterCandidateTarget(const FTerraOpticalCandidate& Candidate);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	void ClearCandidateTargets();

	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	void MarkStaticSpecimenSilenced(FName SpecimenId);

	UFUNCTION(BlueprintPure, Category = "TerraScale|OpticalFocus")
	bool IsStaticSpecimenSilenced(FName SpecimenId) const { return SilencedStaticSpecimens.Contains(SpecimenId); }

	/** Evaluate 4-stage optical focus filter for a camera frame (`DeltaTime`, `CamPos`, `CamForward`, `CurrentNotch`). */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|OpticalFocus")
	FName EvaluateViewfinderFrame(
		float DeltaTime,
		const FVector& CameraWorldLocationCm,
		const FVector& CameraForwardVector,
		ETerraScaleNotch CurrentNotch,
		const USpecimenRegistrySubsystem* RegistryOverride = nullptr);

private:
	TArray<FTerraOpticalCandidate> RegisteredCandidates;
	TSet<FName> SilencedStaticSpecimens;
	FVector PreviousCameraForward = FVector::ForwardVector;
	bool bHasPreviousForward = false;
};
