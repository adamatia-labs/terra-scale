// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "TerraEditorPipelineLibrary.generated.h"

class UStaticMesh;
class UTexture2D;
class UMaterial;
class UMaterialInterface;

/**
 * Editor Pipeline, Continuous GIS Spherical Crust Builder & Visual Playtest Library (`Small Earth v2.3`):
 *   - Enforces Top-Down Ground-Truth Fidelity on imported real-scan assets (SVT `4K~8K` textures,
 *     full Nanite with `FallbackRelativeError = 0.0`, explicit tangents & full-precision UVs,
 *     linear `16-bit _H` displacement integrity).
 *   - Attaches `UStaticMeshSocket` coordinates in `1:1` centimeters (`socketsCm` without `x100` double scaling).
 *   - Generates the physically-based Master Substrate Materials (`MM_Terra_*`) with `Cine`/`Dev`
 *     `QualitySwitch` branches and binds `MI_*` instances to all imported specimens.
 *   - Builds watertight GIS spherical crust terrain (`SM_WS01_SphericalTerrainCrust`) + refractive wetland pond
 *     (`SM_WS01_WetlandWaterSurface`) and assembles dense multi-scale `L_WS01_VerticalSlice` & `L_Dev_Sandbox`.
 *   - Captures live Metal SM6 / DX12 SM6 playtest tour screenshots across all biomes & scale notches.
 */
UCLASS()
class TERRASCALE_API UTerraEditorPipelineLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static bool ApplyLosslessNaniteAndDirectCmSockets(
		UStaticMesh* Mesh,
		const TArray<FName>& SocketNames,
		const TArray<FVector>& SocketLocationsCmDirect,
		float ExpectedMaxExtentCm);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static bool ApplyLosslessTextureSettings(
		UTexture2D* Texture,
		bool bEnableSVT,
		bool bIsNormalMap,
		bool bIsLinearMask,
		bool bIs16BitHeightMap);

	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static int32 BuildAllMasterSubstrateMaterialsAndInstances();

	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static bool EnsureGisSphericalTerrainMeshes();

	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static bool BuildVerticalSliceAndDevSandboxMaps();

	/** Render live GPU (Metal SM6 / DX12) visual playtest screenshots across all WS_01 biomes & scale notches. */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|VisualPlaytest")
	static int32 CaptureVisualPlaytestTourScreenshots(const FString& OutputDirectoryPath);
};
