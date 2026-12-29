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
 * Editor Pipeline & World Assembly Library (`Small Earth v2.3`):
 *   - Enforces Top-Down Ground-Truth Fidelity on imported real-scan assets (SVT `4K~8K` textures,
 *     full Nanite with `FallbackRelativeError = 0.0`, explicit tangents & full-precision UVs,
 *     linear `16-bit _H` displacement integrity).
 *   - Attaches `UStaticMeshSocket` coordinates in `1:1` centimeters (`socketsCm` without `x100` double scaling).
 *   - Generates the 6 physically-based Master Substrate Materials (`MM_Terra_*`) with `Cine`/`Dev`
 *     `QualitySwitch` branches and binds `MI_*` instances to all imported specimens.
 *   - Assembles `/Game/TerraScale/Maps/L_WS01_VerticalSlice` and `/Game/TerraScale/Maps/L_Dev_Sandbox`
 *     exclusively from real scanned specimens.
 */
UCLASS()
class TERRASCALE_API UTerraEditorPipelineLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Applies lossless Nanite configuration (`FallbackRelativeError = 0.0`, full triangles, high-precision UVs/tangents)
	 * and creates/updates `UStaticMeshSocket` entries directly in `1 UU = 1 cm` without `x100` double scaling.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static bool ApplyLosslessNaniteAndDirectCmSockets(
		UStaticMesh* Mesh,
		const TArray<FName>& SocketNames,
		const TArray<FVector>& SocketLocationsCmDirect,
		float ExpectedMaxExtentCm);

	/**
	 * Configures lossless texture settings (`MaxTextureSize = 0` preserving `4K~8K`, SVT streaming,
	 * linear `16-bit` grayscale heightmaps, normalmap compression, linear ORM masks) and saves the package.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static bool ApplyLosslessTextureSettings(
		UTexture2D* Texture,
		bool bEnableSVT,
		bool bIsNormalMap,
		bool bIsLinearMask,
		bool bIs16BitHeightMap);

	/**
	 * Author and save all 6 physically-based Master Substrate Materials (`MM_Terra_*`) under `/Game/TerraScale/Materials/`
	 * and generate/bind `UMaterialInstanceConstant` (`MI_*`) assets for every imported specimen.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static int32 BuildAllMasterSubstrateMaterialsAndInstances();

	/**
	 * Assemble and save `/Game/TerraScale/Maps/L_WS01_VerticalSlice` (`BM_01` <-> `BM_07` <-> `BM_09` + Micro-Dungeon + Vivarium)
	 * and `/Game/TerraScale/Maps/L_Dev_Sandbox` using ONLY real-scan imported specimens.
	 */
	UFUNCTION(BlueprintCallable, Category = "TerraScale|EditorPipeline")
	static bool BuildVerticalSliceAndDevSandboxMaps();
};
