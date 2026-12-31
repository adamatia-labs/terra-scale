// Copyright Epic Games, Inc. All Rights Reserved.

#include "TerraEditorPipelineLibrary.h"
#include "TerraActors.h"
#include "TerraSpecimenSubsystems.h"
#include "TerraTypes.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/Texture2D.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_EDITOR
#include "AssetCompilingManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Async/ParallelFor.h"
#include "ContentStreaming.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "EditorAssetLibrary.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Factories/MaterialFactoryNew.h"
#include "Factories/MaterialInstanceConstantFactoryNew.h"
#include "FileHelpers.h"
#include "GameFramework/PlayerStart.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "MaterialEditingLibrary.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionQualitySwitch.h"
#include "Materials/MaterialExpressionSaturate.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSine.h"
#include "Materials/MaterialExpressionSubstrate.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MeshDescription.h"
#include "MeshDescriptionBuilder.h"
#include "PhysicsEngine/BodySetup.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogTerraEditorPipeline, Log, All);

bool UTerraEditorPipelineLibrary::ApplyLosslessNaniteAndDirectCmSockets(
	UStaticMesh* Mesh,
	const TArray<FName>& SocketNames,
	const TArray<FVector>& SocketLocationsCmDirect,
	float ExpectedMaxExtentCm)
{
#if WITH_EDITOR
	if (!Mesh)
	{
		return false;
	}

	Mesh->Modify();

	if (Mesh->GetNumSourceModels() > 0)
	{
		FStaticMeshSourceModel& SourceModel = Mesh->GetSourceModel(0);
		SourceModel.BuildSettings.bUseFullPrecisionUVs = true;
		SourceModel.BuildSettings.bUseHighPrecisionTangentBasis = true;
		SourceModel.BuildSettings.bRecomputeNormals = false;
		SourceModel.BuildSettings.bRecomputeTangents = false;
		SourceModel.ReductionSettings.PercentTriangles = 1.0f;
		SourceModel.ReductionSettings.PercentVertices = 1.0f;
	}

	FMeshNaniteSettings Nanite = Mesh->GetNaniteSettings();
	Nanite.bEnabled = true;
	Nanite.bExplicitTangents = true;
	Nanite.bLerpUVs = true;
	Nanite.TargetMinimumResidencyInKB = MAX_uint32; // Keep 100% of 4K photogrammetry Nanite clusters immediately resident in VRAM (zero 4K->root-page pop-in!)
	Nanite.KeepPercentTriangles = 1.0f;
	Nanite.TrimRelativeError = 0.0f;
	// Critical for Apple Silicon Metal SM6 (and any non-64-bit-image-atomic RHI pass):
	// ENaniteFallbackTarget::Auto decimates 1M-tri trees down to ~4K origami tris; PercentTriangles keeps full photogrammetry detail!
	Nanite.FallbackTarget = ENaniteFallbackTarget::PercentTriangles;
	const bool bUltraDenseCanopy = Mesh->GetName().Contains(TEXT("SM_TR_01"));
	Nanite.FallbackPercentTriangles = bUltraDenseCanopy ? 0.30f : 1.0f;
	Nanite.FallbackRelativeError = 0.0f;
	if (Mesh->GetOutermost()->GetName().Contains(TEXT("/FLORA/")))
	{
		Nanite.ShapePreservation = ENaniteShapePreservation::PreserveArea;
	}
	Mesh->SetNaniteSettings(Nanite);

	const int32 NumSockets = FMath::Min(SocketNames.Num(), SocketLocationsCmDirect.Num());
	const float SafeBoundGuardCm = FMath::Max(ExpectedMaxExtentCm * 2.5f, 15.0f);

	// Clear any raw glTF empty-node duplicate sockets (e.g. SOCKET_Socket_*) so only canonical 1:1 cm sockets remain
	Mesh->Sockets.Reset();

	for (int32 Idx = 0; Idx < NumSockets; ++Idx)
	{
		const FName SocketName = SocketNames[Idx];
		if (SocketName.IsNone())
		{
			continue;
		}

		const FVector DirectCm = SocketLocationsCmDirect[Idx];
		if (ExpectedMaxExtentCm > 0.0f && DirectCm.GetAbsMax() > SafeBoundGuardCm)
		{
			UE_LOG(
				LogTerraEditorPipeline,
				Error,
				TEXT("Socket '%s' on '%s' has coordinate (%s) exceeding 2.5x expected extent %.3f cm — x100 double-scale guard triggered!"),
				*SocketName.ToString(),
				*Mesh->GetName(),
				*DirectCm.ToString(),
				ExpectedMaxExtentCm);
			return false;
		}

		UStaticMeshSocket* Socket = NewObject<UStaticMeshSocket>(Mesh);
		Socket->SocketName = SocketName;
		Socket->RelativeLocation = DirectCm; // 1:1 cm direct assignment (NO x100)
		Socket->RelativeRotation = FRotator::ZeroRotator;
		Socket->RelativeScale = FVector::OneVector;
		Mesh->AddSocket(Socket);
	}

	Mesh->CreateBodySetup();
	if (UBodySetup* BS = Mesh->GetBodySetup())
	{
		BS->CollisionTraceFlag = CTF_UseComplexAsSimple;
		BS->bHasCookedCollisionData = true;
		if (BS->AggGeom.GetElementCount() == 0)
		{
			const FBoxSphereBounds B = Mesh->GetBounds();
			FKBoxElem BoxElem(
				FMath::Max(0.2f, static_cast<float>(B.BoxExtent.X * 2.0)),
				FMath::Max(0.2f, static_cast<float>(B.BoxExtent.Y * 2.0)),
				FMath::Max(0.2f, static_cast<float>(B.BoxExtent.Z * 2.0)));
			BoxElem.Center = B.Origin;
			BS->AggGeom.BoxElems.Add(BoxElem);
		}
	}

	Mesh->Build(false);
	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();
	return UEditorAssetLibrary::SaveLoadedAsset(Mesh, false);
#else
	return false;
#endif
}

bool UTerraEditorPipelineLibrary::ApplyLosslessTextureSettings(
	UTexture2D* Texture,
	bool bEnableSVT,
	bool bIsNormalMap,
	bool bIsLinearMask,
	bool bIs16BitHeightMap)
{
#if WITH_EDITOR
	if (!Texture)
	{
		return false;
	}

	Texture->Modify();
	Texture->MaxTextureSize = 0;
	Texture->MipGenSettings = TMGS_FromTextureGroup;

	if (bIs16BitHeightMap)
	{
		Texture->SRGB = false;
		Texture->CompressionSettings = TC_Grayscale;
		Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
		Texture->VirtualTextureStreaming = false;
	}
	else
	{
		if (bIsNormalMap)
		{
			Texture->SRGB = false;
			Texture->CompressionSettings = TC_Normalmap;
			Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
		}
		else if (bIsLinearMask)
		{
			Texture->SRGB = false;
			Texture->CompressionSettings = TC_Masks;
			Texture->LODGroup = TEXTUREGROUP_WorldSpecular;
		}
		else
		{
			Texture->SRGB = true;
			Texture->CompressionSettings = TC_Default;
			Texture->LODGroup = TEXTUREGROUP_World;
		}

		if (bEnableSVT)
		{
			const int32 SizeX = Texture->Source.GetSizeX();
			const int32 SizeY = Texture->Source.GetSizeY();
			if (SizeX > 0 && SizeY > 0 && (!FMath::IsPowerOfTwo(SizeX) || !FMath::IsPowerOfTwo(SizeY)))
			{
				Texture->PowerOfTwoMode = ETexturePowerOfTwoSetting::PadToPowerOfTwo;
			}
		}
		Texture->VirtualTextureStreaming = bEnableSVT;
	}

	Texture->PostEditChange();
	Texture->UpdateResource();
	Texture->MarkPackageDirty();
	return UEditorAssetLibrary::SaveLoadedAsset(Texture, false);
#else
	return false;
#endif
}

#if WITH_EDITOR
namespace TerraEditorInternal
{
	static bool SavePackageDirect(UPackage* Package, UObject* Asset)
	{
		if (!Package || !Asset)
		{
			return false;
		}
		Package->MarkPackageDirty();
		const FString PackageFilename = FPackageName::LongPackageNameToFilename(
			Package->GetName(),
			Asset->IsA<UWorld>() ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(PackageFilename), true);

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		SaveArgs.bSlowTask = false;
		return UPackage::SavePackage(Package, Asset, *PackageFilename, SaveArgs);
	}

	static UTexture2D* CreateOrLoadDefaultTexture(
		const FString& PackagePath,
		const FString& AssetName,
		FColor FillColor,
		bool bSRGB,
		TextureCompressionSettings Compression,
		bool bEnableVT,
		bool bUse16BitGray = false)
	{
		if (UEditorAssetLibrary::DoesAssetExist(PackagePath))
		{
			if (UTexture2D* Existing = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(PackagePath)))
			{
				return Existing;
			}
		}

		UPackage* Pkg = CreatePackage(*PackagePath);
		Pkg->FullyLoad();
		UTexture2D* Tex = NewObject<UTexture2D>(Pkg, *AssetName, RF_Public | RF_Standalone);

		constexpr int32 Dim = 128;
		if (bUse16BitGray)
		{
			TArray<uint16> Pixels16;
			Pixels16.Init(32768, Dim * Dim);
			Tex->Source.Init(Dim, Dim, 1, 1, TSF_G16, reinterpret_cast<const uint8*>(Pixels16.GetData()));
		}
		else
		{
			TArray<uint8> Pixels;
			Pixels.SetNumUninitialized(Dim * Dim * 4);
			for (int32 i = 0; i < Dim * Dim; ++i)
			{
				Pixels[i * 4 + 0] = FillColor.B;
				Pixels[i * 4 + 1] = FillColor.G;
				Pixels[i * 4 + 2] = FillColor.R;
				Pixels[i * 4 + 3] = FillColor.A;
			}
			Tex->Source.Init(Dim, Dim, 1, 1, TSF_BGRA8, Pixels.GetData());
		}

		Tex->SRGB = bSRGB;
		Tex->CompressionSettings = Compression;
		Tex->MipGenSettings = TMGS_FromTextureGroup;
		Tex->MaxTextureSize = 0;
		Tex->VirtualTextureStreaming = bEnableVT;
		Tex->PostEditChange();
		Tex->UpdateResource();
		FAssetRegistryModule::AssetCreated(Tex);
		SavePackageDirect(Pkg, Tex);
		return Tex;
	}

	static UMaterial* CreateOrResetMaterialAsset(const FString& PackagePath, const FString& AssetName)
	{
		UMaterial* Mat = nullptr;
		UPackage* Pkg = nullptr;
		if (UEditorAssetLibrary::DoesAssetExist(PackagePath))
		{
			Mat = Cast<UMaterial>(UEditorAssetLibrary::LoadAsset(PackagePath));
			if (Mat)
			{
				Pkg = Mat->GetOutermost();
				UMaterialEditingLibrary::DeleteAllMaterialExpressions(Mat);
			}
		}

		if (!Mat)
		{
			Pkg = CreatePackage(*PackagePath);
			Pkg->FullyLoad();
			UMaterialFactoryNew* Factory = NewObject<UMaterialFactoryNew>();
			Mat = Cast<UMaterial>(Factory->FactoryCreateNew(
				UMaterial::StaticClass(),
				Pkg,
				*AssetName,
				RF_Public | RF_Standalone,
				nullptr,
				GWarn));
			FAssetRegistryModule::AssetCreated(Mat);
		}
		Mat->Modify();
		// Always reset base flags so reloading an existing material package never retains stale properties from earlier runs!
		Mat->BlendMode = BLEND_Opaque;
		Mat->TwoSided = false;
		Mat->bEnableTessellation = false;
		UMaterialEditingLibrary::SetBaseMaterialUsage(Mat, MATUSAGE_InstancedStaticMeshes, true);
		UMaterialEditingLibrary::SetBaseMaterialUsage(Mat, MATUSAGE_Nanite, true);
		return Mat;
	}

	template <typename TExpr>
	static TExpr* AddExpr(UMaterial* Mat, int32 X, int32 Y)
	{
		return CastChecked<TExpr>(UMaterialEditingLibrary::CreateMaterialExpression(Mat, TExpr::StaticClass(), X, Y));
	}

	static UMaterialExpressionTextureSampleParameter2D* AddTexParam(
		UMaterial* Mat,
		FName ParamName,
		UTexture2D* DefaultTex,
		int32 X,
		int32 Y)
	{
		auto* Node = AddExpr<UMaterialExpressionTextureSampleParameter2D>(Mat, X, Y);
		Node->ParameterName = ParamName;
		Node->Texture = DefaultTex;
		Node->AutoSetSampleType();
		return Node;
	}

	static UMaterialExpressionScalarParameter* AddScalarParam(
		UMaterial* Mat,
		FName ParamName,
		float DefaultVal,
		int32 X,
		int32 Y)
	{
		auto* Node = AddExpr<UMaterialExpressionScalarParameter>(Mat, X, Y);
		Node->ParameterName = ParamName;
		Node->DefaultValue = DefaultVal;
		return Node;
	}

	static UMaterialExpressionVectorParameter* AddVecParam(
		UMaterial* Mat,
		FName ParamName,
		FLinearColor DefaultColor,
		int32 X,
		int32 Y)
	{
		auto* Node = AddExpr<UMaterialExpressionVectorParameter>(Mat, X, Y);
		Node->ParameterName = ParamName;
		Node->DefaultValue = DefaultColor;
		return Node;
	}

	static void FinalizeAndSaveMaterial(UMaterial* Mat)
	{
		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		if (!GUsingNullRHI)
		{
			UMaterialEditingLibrary::RecompileMaterial(Mat);
		}
		SavePackageDirect(Mat->GetOutermost(), Mat);
	}

	/**
	 * True 4K Jump-Flooding (JFA) UV Edge-Color Dilation for Alpha-Masked Photogrammetry Foliage:
	 * Poly Haven's `*_diff_4k.jpg` foliage maps store leaves/moss over a pure white (255,255,255) background (up to 94% of texels on `moss_01`).
	 * Without UV edge-color dilation, mipmaps 1..12 average that white background directly into leaf blades and distant canopy crowns.
	 * This floods every background & JPEG-halo pixel (`Alpha < 0.72`) with the exact RGB of its nearest clean interior leaf texel across all 4K mips.
	 */
	static bool DilateFoliageBaseColorFromAlphaMask(UTexture2D* BaseColorTex, UTexture2D* AlphaTex)
	{
		if (!BaseColorTex || !AlphaTex || !BaseColorTex->Source.IsValid() || !AlphaTex->Source.IsValid())
		{
			return false;
		}

		FImage RawBaseImg;
		FImage RawAlphaImg;
		if (!BaseColorTex->Source.GetMipImage(RawBaseImg, 0) || !AlphaTex->Source.GetMipImage(RawAlphaImg, 0))
		{
			return false;
		}

		FImage BaseBgra;
		RawBaseImg.CopyTo(BaseBgra, ERawImageFormat::BGRA8, EGammaSpace::sRGB);
		FImage AlphaG16;
		RawAlphaImg.CopyTo(AlphaG16, ERawImageFormat::G16, EGammaSpace::Linear);

		const int32 BW = BaseBgra.SizeX;
		const int32 BH = BaseBgra.SizeY;
		const int32 AW = AlphaG16.SizeX;
		const int32 AH = AlphaG16.SizeY;
		if (BW <= 4 || BH <= 4 || AW <= 4 || AH <= 4)
		{
			return false;
		}

		TArrayView64<FColor> Pixels = BaseBgra.AsBGRA8();
		const TArrayView64<const uint16> AlphaPx = AlphaG16.AsG16();
		const int64 NumPx = static_cast<int64>(BW) * static_cast<int64>(BH);

		// Fast idempotency check: Poly Haven foliage JPGs use pure black (Luma < 6) or pure white (Luma > 215) in Alpha==0.
		// Once JFA dilates the background with real chlorophyll leaf colors (Luma ~ 45..135), skip on subsequent runs!
		int64 TransparentCount = 0;
		int64 TransparentLumaSum = 0;
		const int32 StrideCheck = FMath::Max(1, BW / 256);
		for (int32 Y = 0; Y < BH; Y += StrideCheck)
		{
			const int32 AY = FMath::Clamp((Y * AH) / BH, 0, AH - 1);
			for (int32 X = 0; X < BW; X += StrideCheck)
			{
				const int32 AX = FMath::Clamp((X * AW) / BW, 0, AW - 1);
				if (AlphaPx[static_cast<int64>(AY) * AW + AX] < 2000)
				{
					const FColor& C = Pixels[static_cast<int64>(Y) * BW + X];
					TransparentLumaSum += (static_cast<int64>(C.R) + C.G + C.B) / 3;
					++TransparentCount;
				}
			}
		}
		if (TransparentCount == 0)
		{
			return false;
		}
		const int64 MeanTransparentLuma = TransparentLumaSum / TransparentCount;
		if (MeanTransparentLuma >= 8 && MeanTransparentLuma <= 210)
		{
			return false;
		}

		TArray<int32> NearestSeed;
		NearestSeed.Init(-1, static_cast<int32>(NumPx));

		int64 SeedCount = 0;
		for (int32 Y = 0; Y < BH; ++Y)
		{
			const int32 AY = FMath::Clamp((Y * AH) / BH, 0, AH - 1);
			for (int32 X = 0; X < BW; ++X)
			{
				const int32 AX = FMath::Clamp((X * AW) / BW, 0, AW - 1);
				const uint16 A = AlphaPx[static_cast<int64>(AY) * AW + AX];
				const int32 Idx = Y * BW + X;
				const FColor& C = Pixels[Idx];
				const int32 Luma = (static_cast<int32>(C.R) + C.G + C.B) / 3;
				// Seed strictly from clean interior foliage texels (`Alpha >= 0.72`) free of JPEG black/white border bleed
				if (A >= 47185 && Luma >= 10 && Luma <= 215)
				{
					NearestSeed[Idx] = Idx;
					++SeedCount;
				}
			}
		}

		if (SeedCount < 64)
		{
			for (int32 Y = 0; Y < BH; ++Y)
			{
				const int32 AY = FMath::Clamp((Y * AH) / BH, 0, AH - 1);
				for (int32 X = 0; X < BW; ++X)
				{
					const int32 AX = FMath::Clamp((X * AW) / BW, 0, AW - 1);
					if (AlphaPx[static_cast<int64>(AY) * AW + AX] >= 34000)
					{
						const int32 Idx = Y * BW + X;
						NearestSeed[Idx] = Idx;
						++SeedCount;
					}
				}
			}
		}
		if (SeedCount == 0)
		{
			return false;
		}

		TArray<int32> NextSeed;
		NextSeed.SetNumUninitialized(static_cast<int32>(NumPx));

		const int32 MaxDim = FMath::Max(BW, BH);
		const int32 JfaSteps[] = { 1024, 512, 256, 128, 64, 32, 16, 8, 4, 2, 1, 1 };
		for (int32 Step : JfaSteps)
		{
			if (Step >= MaxDim)
			{
				continue;
			}
			ParallelFor(BH, [&](int32 Y)
			{
				const int32 RowOffset = Y * BW;
				for (int32 X = 0; X < BW; ++X)
				{
					const int32 CurIdx = RowOffset + X;
					int32 Best = NearestSeed[CurIdx];
					if (Best == CurIdx)
					{
						NextSeed[CurIdx] = Best;
						continue;
					}
					int64 BestDistSq = MAX_int64;
					if (Best >= 0)
					{
						const int64 DX = X - (Best % BW);
						const int64 DY = Y - (Best / BW);
						BestDistSq = DX * DX + DY * DY;
					}
					for (int32 OY = -1; OY <= 1; ++OY)
					{
						const int32 NY = Y + OY * Step;
						if (NY < 0 || NY >= BH)
						{
							continue;
						}
						const int32 NRow = NY * BW;
						for (int32 OX = -1; OX <= 1; ++OX)
						{
							if (OX == 0 && OY == 0)
							{
								continue;
							}
							const int32 NX = X + OX * Step;
							if (NX < 0 || NX >= BW)
							{
								continue;
							}
							const int32 Cand = NearestSeed[NRow + NX];
							if (Cand >= 0)
							{
								const int64 DX = X - (Cand % BW);
								const int64 DY = Y - (Cand / BW);
								const int64 D2 = DX * DX + DY * DY;
								if (D2 < BestDistSq)
								{
									BestDistSq = D2;
									Best = Cand;
								}
							}
						}
					}
					NextSeed[CurIdx] = Best;
				}
			});
			Swap(NearestSeed, NextSeed);
		}

		// Copy snapshot of original seed colors so parallel write-back is race-free
		TArray<FColor> OrigPixels;
		OrigPixels.SetNumUninitialized(static_cast<int32>(NumPx));
		FMemory::Memcpy(OrigPixels.GetData(), Pixels.GetData(), NumPx * sizeof(FColor));

		ParallelFor(BH, [&](int32 Y)
		{
			const int32 RowOffset = Y * BW;
			for (int32 X = 0; X < BW; ++X)
			{
				const int32 Idx = RowOffset + X;
				const int32 Seed = NearestSeed[Idx];
				if (Seed >= 0 && Seed != Idx)
				{
					FColor Filled = OrigPixels[Seed];
					Filled.A = 255;
					Pixels[Idx] = Filled;
				}
				else
				{
					Pixels[Idx].A = 255;
				}
			}
		});

		BaseColorTex->Modify();
		BaseColorTex->Source.Init(BW, BH, 1, 1, TSF_BGRA8, reinterpret_cast<const uint8*>(Pixels.GetData()));
		UTerraEditorPipelineLibrary::ApplyLosslessTextureSettings(BaseColorTex, true, false, false, false);
		UE_LOG(LogTerraEditorPipeline, Display, TEXT("4K JFA UV Color-Dilated foliage albedo: %s (%dx%d, %lld clean leaf seeds)"),
			*BaseColorTex->GetName(), BW, BH, SeedCount);
		return true;
	}

	struct FLocalManifestSpecimen
	{
		FString SpecimenId;
		FString Code;
		FString Domain;
		FString Biome;
		FString Archetype;
		FString ScientificName;
		FString HostilityClass = TEXT("PASSIVE");
		FString EurekaTag;
		double TargetExtentMeters = 0.1;
		FString PolyHavenId;
		FString ImportedAssetPath;
		FString ImportedHeight16AssetPath;
	};

	static TArray<FLocalManifestSpecimen> LoadImportedManifestSpecimens()
	{
		TArray<FLocalManifestSpecimen> Results;
		const FString ManifestPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("RemoteSpecimens"), TEXT("specimen_manifest.json"));
		FString RawJson;
		if (!FFileHelper::LoadFileToString(RawJson, *ManifestPath))
		{
			return Results;
		}

		TSharedPtr<FJsonObject> Root;
		TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RawJson);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			return Results;
		}

		const TArray<TSharedPtr<FJsonValue>>* Specimens = nullptr;
		if (!Root->TryGetArrayField(TEXT("specimens"), Specimens) || !Specimens)
		{
			return Results;
		}

		for (const TSharedPtr<FJsonValue>& Val : *Specimens)
		{
			const TSharedPtr<FJsonObject> Obj = Val.IsValid() ? Val->AsObject() : nullptr;
			if (!Obj.IsValid())
			{
				continue;
			}
			FLocalManifestSpecimen Item;
			Obj->TryGetStringField(TEXT("specimenId"), Item.SpecimenId);
			if (!Obj->TryGetStringField(TEXT("creatureOrAssetCode"), Item.Code))
			{
				Obj->TryGetStringField(TEXT("code"), Item.Code);
			}
			Obj->TryGetStringField(TEXT("domain"), Item.Domain);
			if (!Obj->TryGetStringField(TEXT("mvpBiomeId"), Item.Biome))
			{
				Obj->TryGetStringField(TEXT("biome"), Item.Biome);
			}
			Obj->TryGetStringField(TEXT("archetype"), Item.Archetype);
			Obj->TryGetStringField(TEXT("scientificName"), Item.ScientificName);

			const TSharedPtr<FJsonObject>* PhysObj = nullptr;
			if (Obj->TryGetObjectField(TEXT("physicalMetrics"), PhysObj) && PhysObj && (*PhysObj).IsValid())
			{
				(*PhysObj)->TryGetNumberField(TEXT("targetExtentMeters"), Item.TargetExtentMeters);
			}
			else
			{
				Obj->TryGetNumberField(TEXT("targetExtentMeters"), Item.TargetExtentMeters);
			}

			const TSharedPtr<FJsonObject>* GameplayObj = nullptr;
			if (Obj->TryGetObjectField(TEXT("gameplayBinding"), GameplayObj) && GameplayObj && (*GameplayObj).IsValid())
			{
				(*GameplayObj)->TryGetStringField(TEXT("hostilityClass"), Item.HostilityClass);
				(*GameplayObj)->TryGetStringField(TEXT("eurekaInteractionTag"), Item.EurekaTag);
			}

			const TSharedPtr<FJsonObject>* ProvObj = nullptr;
			if (Obj->TryGetObjectField(TEXT("provenance"), ProvObj) && ProvObj && (*ProvObj).IsValid())
			{
				(*ProvObj)->TryGetStringField(TEXT("assetId"), Item.PolyHavenId);
			}

			const TSharedPtr<FJsonObject>* OutObj = nullptr;
			if (Obj->TryGetObjectField(TEXT("outputs"), OutObj) && OutObj && (*OutObj).IsValid())
			{
				(*OutObj)->TryGetStringField(TEXT("ue5ImportedAssetPath"), Item.ImportedAssetPath);
				(*OutObj)->TryGetStringField(TEXT("ue5ImportedHeight16AssetPath"), Item.ImportedHeight16AssetPath);
			}
			Results.Add(MoveTemp(Item));
		}
		return Results;
	}

	static FVector CrustPositionOn10KmSphere(double PlanarXCm, double PlanarYCm, double AltitudeOffsetCm = 0.0)
	{
		constexpr double R = TerraConstants::PlanetRadiusCm; // 1,000,000.0 cm (10 km)
		const double RadSq = FMath::Max(R * R - PlanarXCm * PlanarXCm - PlanarYCm * PlanarYCm, 1.0);
		const double BaseZ = FMath::Sqrt(RadSq);
		const FVector UnitUp = FVector(PlanarXCm, PlanarYCm, BaseZ).GetSafeNormal();
		return UnitUp * (R + AltitudeOffsetCm);
	}

	static FRotator AlignRotatorToSphereUp(const FVector& WorldPos, float YawDeg)
	{
		const FVector Up = WorldPos.GetSafeNormal();
		const FQuat BaseTilt = FQuat::FindBetweenNormals(FVector::UpVector, Up);
		const FQuat LocalYaw(Up, FMath::DegreesToRadians(YawDeg));
		return (LocalYaw * BaseTilt).Rotator();
	}

	/** Real 16-bit Hydro-Enforced GIS DEM Sampler (`heightmap_hydro_16bit.png` pulled from `latest-specimens`). */
	struct FGisHeightSampler
	{
		int32 Width = 0;
		int32 Height = 0;
		TArray<float> NormalizedHeights;

		void LoadFromSavedTerrain()
		{
			const FString PngPath = FPaths::Combine(
				FPaths::ProjectSavedDir(), TEXT("RemoteSpecimens"), TEXT("terrain"), TEXT("heightmap_hydro_16bit.png"));
			if (!FPaths::FileExists(PngPath))
			{
				return;
			}
			FImage Img;
			if (!FImageUtils::LoadImage(*PngPath, Img) || Img.SizeX <= 0 || Img.SizeY <= 0)
			{
				return;
			}
			FImage LinearImg;
			Img.CopyTo(LinearImg, ERawImageFormat::G16, EGammaSpace::Linear);
			Width = LinearImg.SizeX;
			Height = LinearImg.SizeY;
			const TArrayView64<const uint16> Src = LinearImg.AsG16();
			NormalizedHeights.SetNumUninitialized(Width * Height);
			for (int32 i = 0; i < Width * Height; ++i)
			{
				NormalizedHeights[i] = static_cast<float>(Src[i]) / 65535.0f;
			}
		}

		float SampleNormalized(double U, double V) const
		{
			if (Width <= 1 || Height <= 1 || NormalizedHeights.Num() == 0)
			{
				return 0.5f;
			}
			const double ClampedU = FMath::Clamp(U, 0.0, 1.0) * (Width - 1);
			const double ClampedV = FMath::Clamp(V, 0.0, 1.0) * (Height - 1);
			const int32 X0 = FMath::Clamp(FMath::FloorToInt(ClampedU), 0, Width - 1);
			const int32 Y0 = FMath::Clamp(FMath::FloorToInt(ClampedV), 0, Height - 1);
			const int32 X1 = FMath::Min(X0 + 1, Width - 1);
			const int32 Y1 = FMath::Min(Y0 + 1, Height - 1);
			const float Fx = static_cast<float>(ClampedU - X0);
			const float Fy = static_cast<float>(ClampedV - Y0);
			const float H00 = NormalizedHeights[Y0 * Width + X0];
			const float H10 = NormalizedHeights[Y0 * Width + X1];
			const float H01 = NormalizedHeights[Y1 * Width + X0];
			const float H11 = NormalizedHeights[Y1 * Width + X1];
			return FMath::Lerp(FMath::Lerp(H00, H10, Fx), FMath::Lerp(H01, H11, Fx), Fy);
		}
	};

	/** S-bend horizontal curve of the subterranean Karst Cavern (`BM_07`) blocking direct exterior sky sightlines. */
	static double EvaluateKarstCaveCenterXCm(double YCm)
	{
		const double Phase = FMath::Clamp((YCm - 780.0) / 1500.0, 0.0, 1.0);
		return 320.0 * FMath::Sin(Phase * PI);
	}

	/**
	 * Seamless One-Take WS_01 Elevation & Biome Splat Profile (cm relative to R = 10 km sphere):
	 *   - BM_01 Temperate Forest (`Y = -2,400 .. +620 cm`): GIS rolling mossy hills + gentle central trail.
	 *   - BM_07 Walkable Sinkhole Throat & S-Bend Karst Cavern (`Y = +620 .. +2,320 cm`): smooth ramp descending to `-520 cm`
	 *     cavern floor curving East to `X = +320 cm`, completely occluding direct exterior sky inside the grotto.
	 *   - BM_09 Freshwater Waterlily Wetland (`Y = +2,250 .. +4,400 cm`): spring basin dipping to `-188 cm` pond bed
	 *     (water level at `-122 cm`), surrounded by mossy shoreline banks.
	 */
	static double EvaluateWS01SurfaceAltitudeCm(
		double XCm,
		double YCm,
		const FGisHeightSampler& GisDem,
		FVector4f* OutBiomeWeights = nullptr)
	{
		// Sample real hydro-enforced GIS foothill relief (centered on Mt. Fuji / Suruga temperate-karst transition)
		const double GisU = FMath::Clamp(0.38 + XCm / 18000.0, 0.05, 0.95);
		const double GisV = FMath::Clamp(0.42 + YCm / 22000.0, 0.05, 0.95);
		const double GisDelta = (GisDem.SampleNormalized(GisU, GisV) - 0.36) * 260.0;
		const double MicroUndulation =
			10.0 * FMath::Sin(XCm * 0.0055) * FMath::Cos(YCm * 0.0048) +
			3.5 * FMath::Sin((XCm + YCm) * 0.011);

		// Gentle valley walls rising outside |X| > 650 cm
		const double ValleyFlank = FMath::Pow(FMath::Max(0.0, (FMath::Abs(XCm) - 620.0) / 900.0), 1.55) * 240.0;
		// Keep central forest spawn & micro-dungeon clearing flat & smooth for sub-mm Notch-4 micro-exploration
		const double SpawnClearingMask = FMath::Exp(-(FMath::Square(XCm / 540.0) + FMath::Square((YCm + 60.0) / 720.0)));
		double Alt = (GisDelta * 0.35 + MicroUndulation + ValleyFlank) * (1.0 - 0.92 * SpawnClearingMask);

		float ForestMossW = 1.0f;
		float KarstRockW = FMath::Clamp(static_cast<float>(ValleyFlank / 180.0), 0.0f, 0.85f);
		float WetlandMudW = 0.0f;

		// --- BM_07 Walkable Sinkhole Ramp & S-Bend Subterranean Karst Cavern Trench (Y = 520 .. 2400) ---
		if (YCm > 520.0 && YCm < 2400.0)
		{
			double TargetDepth = 0.0;
			if (YCm < 1100.0)
			{
				const double T = FMath::SmoothStep(520.0, 1100.0, YCm);
				TargetDepth = FMath::Lerp(0.0, -520.0, T);
			}
			else if (YCm <= 1900.0)
			{
				TargetDepth = -520.0 + 7.0 * FMath::Sin(YCm * 0.015) * FMath::Cos(XCm * 0.018);
			}
			else
			{
				const double T = FMath::SmoothStep(1900.0, 2380.0, YCm);
				TargetDepth = FMath::Lerp(-520.0, -142.0, T);
			}

			const double CaveLocalX = FMath::Abs(XCm - EvaluateKarstCaveCenterXCm(YCm));
			const double CorridorMask = 1.0 - FMath::SmoothStep(300.0, 620.0, CaveLocalX);
			Alt = FMath::Lerp(Alt + 95.0, TargetDepth, CorridorMask);
			KarstRockW = FMath::Max(KarstRockW, static_cast<float>(CorridorMask * 0.96));
			ForestMossW *= static_cast<float>(1.0 - CorridorMask * 0.90);
		}

		// --- BM_09 Upwelling Freshwater Waterlily Wetland Pond Basin (Y >= 2150) ---
		if (YCm >= 2150.0)
		{
			const double PondDist = FVector2D(XCm * 0.92, YCm - 3100.0).Size();
			const double PondMask = 1.0 - FMath::SmoothStep(540.0, 1180.0, PondDist);
			const double BasinTransition = FMath::SmoothStep(2150.0, 2500.0, YCm);
			const double PondBedAlt = -188.0 + 8.0 * FMath::Sin(XCm * 0.012);
			Alt = FMath::Lerp(Alt, FMath::Lerp(-75.0 + ValleyFlank * 0.55, PondBedAlt, PondMask), BasinTransition);
			WetlandMudW = static_cast<float>(PondMask * BasinTransition);
			ForestMossW = FMath::Max(ForestMossW, static_cast<float>((1.0 - PondMask) * BasinTransition * 0.85));
		}

		if (OutBiomeWeights)
		{
			const float Sum = FMath::Max(0.001f, ForestMossW + KarstRockW + WetlandMudW);
			*OutBiomeWeights = FVector4f(ForestMossW / Sum, KarstRockW / Sum, WetlandMudW / Sum, 1.0f);
		}
		return Alt;
	}

	/**
	 * Author a permanent Nanite + Complex-As-Simple walkable Spherical Terrain StaticMesh asset
	 * (+ sealed subterranean Karst Cave Vault Roof so Lumen renders genuine dark cave bioluminescence!).
	 */
	static UStaticMesh* BuildOrUpdateSphericalTerrainMeshAsset(
		const FString& PackagePath,
		const FString& AssetName,
		UMaterialInterface* TerrainMaterial,
		const FGisHeightSampler& GisDem,
		bool bIsSandboxDeck)
	{
		UPackage* Pkg = CreatePackage(*PackagePath);
		Pkg->FullyLoad();

		UStaticMesh* Mesh = FindObject<UStaticMesh>(Pkg, *AssetName);
		if (!Mesh)
		{
			Mesh = NewObject<UStaticMesh>(Pkg, *AssetName, RF_Public | RF_Standalone);
			FAssetRegistryModule::AssetCreated(Mesh);
		}
		Mesh->Modify();
		Mesh->SetNumSourceModels(1);
		Mesh->GetStaticMaterials().Reset();
		Mesh->GetStaticMaterials().Add(FStaticMaterial(TerrainMaterial, TEXT("BiomeCrust")));

		FMeshDescription* Desc = Mesh->CreateMeshDescription(0);
		FStaticMeshAttributes Attributes(*Desc);
		Attributes.Register();

		FMeshDescriptionBuilder Builder;
		Builder.SetMeshDescription(Desc);
		Builder.EnablePolyGroups();
		Builder.SetNumUVLayers(1);
		const FPolygonGroupID Group = Builder.AppendPolygonGroup(TEXT("BiomeCrust"));

		const FVector LocalOrigin(0.0, 0.0, TerraConstants::PlanetRadiusCm);

		const int32 NX = bIsSandboxDeck ? 80 : 256;
		const int32 NY = bIsSandboxDeck ? 80 : 352;
		const double MinX = bIsSandboxDeck ? -1400.0 : -3200.0;
		const double MaxX = bIsSandboxDeck ? 1400.0 : 3200.0;
		const double MinY = bIsSandboxDeck ? -1400.0 : -2000.0;
		const double MaxY = bIsSandboxDeck ? 1400.0 : 4400.0;
		const double TilingCm = 180.0; // Crisp 1.8m 4K PBR surface tiling (~0.44 mm/texel + 16-bit Nanite displacement!)

		TArray<FVertexID> GridVerts;
		TArray<FVector2D> GridUVs;
		TArray<FVector4f> GridColors;
		GridVerts.SetNumUninitialized((NX + 1) * (NY + 1));
		GridUVs.SetNumUninitialized((NX + 1) * (NY + 1));
		GridColors.SetNumUninitialized((NX + 1) * (NY + 1));

		for (int32 iy = 0; iy <= NY; ++iy)
		{
			const double YCm = FMath::Lerp(MinY, MaxY, static_cast<double>(iy) / NY);
			for (int32 ix = 0; ix <= NX; ++ix)
			{
				const double XCm = FMath::Lerp(MinX, MaxX, static_cast<double>(ix) / NX);
				FVector4f Weights(1.0f, 0.0f, 0.0f, 1.0f);
				const double AltCm = bIsSandboxDeck ? 0.0 : EvaluateWS01SurfaceAltitudeCm(XCm, YCm, GisDem, &Weights);
				const FVector LocalPos = CrustPositionOn10KmSphere(XCm, YCm, AltCm) - LocalOrigin;

				const int32 Flat = iy * (NX + 1) + ix;
				GridVerts[Flat] = Builder.AppendVertex(LocalPos);
				GridUVs[Flat] = FVector2D(XCm / TilingCm, YCm / TilingCm);
				GridColors[Flat] = Weights;
			}
		}

		auto EmitStyledTriangle = [&](int32 I0, int32 I1, int32 I2, const TArray<FVertexID>& VArr, const TArray<FVector2D>& UVArr, const TArray<FVector4f>& ColArr)
		{
			const FVertexInstanceID VI0 = Builder.AppendInstance(VArr[I0]);
			const FVertexInstanceID VI1 = Builder.AppendInstance(VArr[I1]);
			const FVertexInstanceID VI2 = Builder.AppendInstance(VArr[I2]);
			Builder.SetInstanceUV(VI0, UVArr[I0], 0);
			Builder.SetInstanceUV(VI1, UVArr[I1], 0);
			Builder.SetInstanceUV(VI2, UVArr[I2], 0);
			Builder.SetInstanceColor(VI0, ColArr[I0]);
			Builder.SetInstanceColor(VI1, ColArr[I1]);
			Builder.SetInstanceColor(VI2, ColArr[I2]);
			Builder.AppendTriangle(VI0, VI1, VI2, Group);
		};

		// Upward-facing (+Z) continuous spherical ground crust (UE5 CCW Cross(P2-P0, P1-P0) = +Z)
		for (int32 iy = 0; iy < NY; ++iy)
		{
			for (int32 ix = 0; ix < NX; ++ix)
			{
				const int32 V00 = iy * (NX + 1) + ix;
				const int32 V10 = iy * (NX + 1) + (ix + 1);
				const int32 V01 = (iy + 1) * (NX + 1) + ix;
				const int32 V11 = (iy + 1) * (NX + 1) + (ix + 1);
				EmitStyledTriangle(V00, V01, V10, GridVerts, GridUVs, GridColors);
				EmitStyledTriangle(V10, V01, V11, GridVerts, GridUVs, GridColors);
			}
		}

		// Subterranean S-Bend Karst Cave Roof Vault (Y = +920 .. +2,140 cm):
		// Sidewalls curve all the way down into the trench rock (-545 cm) and the S-bend blocks exterior sky glare!
		if (!bIsSandboxDeck)
		{
			constexpr int32 RX = 40;
			constexpr int32 RY = 52;
			TArray<FVertexID> TopRoofV, InnerCeilV;
			TArray<FVector2D> RoofUV;
			TArray<FVector4f> TopCol, CeilCol;
			TopRoofV.SetNumUninitialized((RX + 1) * (RY + 1));
			InnerCeilV.SetNumUninitialized((RX + 1) * (RY + 1));
			RoofUV.SetNumUninitialized((RX + 1) * (RY + 1));
			TopCol.SetNumUninitialized((RX + 1) * (RY + 1));
			CeilCol.SetNumUninitialized((RX + 1) * (RY + 1));

			for (int32 iy = 0; iy <= RY; ++iy)
			{
				const double VFrac = static_cast<double>(iy) / RY;
				const double YCm = FMath::Lerp(920.0, 2140.0, VFrac);
				const double CaveCenterX = EvaluateKarstCaveCenterXCm(YCm);
				// Lower stone arch brows at North entrance & South spring exit to completely block exterior sky glare from deep grotto
				const double PortalLipDrop = 210.0 * FMath::Pow(FMath::Abs(VFrac * 2.0 - 1.0), 3.0);

				for (int32 ix = 0; ix <= RX; ++ix)
				{
					const double LocalX = FMath::Lerp(-580.0, 580.0, static_cast<double>(ix) / RX);
					const double XCm = CaveCenterX + LocalX;
					// Clamp cos >= 0.0 because IEEE-754 Cos(HALF_PI) can be -4.37e-8, which would cause Pow(neg, 0.58) == NaN!
					const double SafeArchCos = FMath::Max(0.0, FMath::Cos(FMath::Clamp(LocalX / 580.0, -1.0, 1.0) * HALF_PI));
					const double RockNoise = 16.0 * FMath::Sin(LocalX * 0.028) * FMath::Cos(YCm * 0.024);

					// Outer mossy karst ridge over the cavern (+45..+175 cm)
					const double OuterAlt = 25.0 + SafeArchCos * 145.0 + RockNoise * 0.45;
					// Inner karst dome: -185 cm at apex, curving cleanly down to -595 cm at sidewalls (100% watertight rock seal around S-bend!)
					const double InnerAlt = FMath::Lerp(-595.0, -185.0 - PortalLipDrop, FMath::Pow(SafeArchCos, 0.58)) + RockNoise;

					const int32 Flat = iy * (RX + 1) + ix;
					TopRoofV[Flat] = Builder.AppendVertex(CrustPositionOn10KmSphere(XCm, YCm, OuterAlt) - LocalOrigin);
					InnerCeilV[Flat] = Builder.AppendVertex(CrustPositionOn10KmSphere(XCm, YCm, InnerAlt) - LocalOrigin);
					RoofUV[Flat] = FVector2D(LocalX / 160.0, YCm / 160.0);
					TopCol[Flat] = FVector4f(0.80f, 0.20f, 0.0f, 1.0f);
					CeilCol[Flat] = FVector4f(0.0f, 1.0f, 0.0f, 1.0f);
				}
			}

			for (int32 iy = 0; iy < RY; ++iy)
			{
				for (int32 ix = 0; ix < RX; ++ix)
				{
					const int32 V00 = iy * (RX + 1) + ix;
					const int32 V10 = iy * (RX + 1) + (ix + 1);
					const int32 V01 = (iy + 1) * (RX + 1) + ix;
					const int32 V11 = (iy + 1) * (RX + 1) + (ix + 1);
					// Outer hill top (+Z normal)
					EmitStyledTriangle(V00, V01, V10, TopRoofV, RoofUV, TopCol);
					EmitStyledTriangle(V10, V01, V11, TopRoofV, RoofUV, TopCol);
					// Inner cave ceiling (-Z downward normal!)
					EmitStyledTriangle(V00, V10, V01, InnerCeilV, RoofUV, CeilCol);
					EmitStyledTriangle(V10, V11, V01, InnerCeilV, RoofUV, CeilCol);
				}
			}

				// Connect North & South portal arch brows (TopRoof <-> InnerCeil) with proper vertical V-span (no vertical UV stretching!)
			for (int32 ix = 0; ix < RX; ++ix)
			{
				const FVector2D VerticalUvSpan(0.0, 2.4);
				// North brow (iy = 0, facing -Y)
				const int32 N0 = ix;
				const int32 N1 = ix + 1;
				const FVertexInstanceID A0 = Builder.AppendInstance(TopRoofV[N0]);
				const FVertexInstanceID A1 = Builder.AppendInstance(TopRoofV[N1]);
				const FVertexInstanceID B0 = Builder.AppendInstance(InnerCeilV[N0]);
				const FVertexInstanceID B1 = Builder.AppendInstance(InnerCeilV[N1]);
				Builder.SetInstanceUV(A0, RoofUV[N0], 0); Builder.SetInstanceUV(A1, RoofUV[N1], 0);
				Builder.SetInstanceUV(B0, RoofUV[N0] + VerticalUvSpan, 0); Builder.SetInstanceUV(B1, RoofUV[N1] + VerticalUvSpan, 0);
				Builder.SetInstanceColor(A0, TopCol[N0]); Builder.SetInstanceColor(A1, TopCol[N1]);
				Builder.SetInstanceColor(B0, CeilCol[N0]); Builder.SetInstanceColor(B1, CeilCol[N1]);
				Builder.AppendTriangle(A0, A1, B0, Group);
				Builder.AppendTriangle(A1, B1, B0, Group);

				// South brow (iy = RY, facing +Y)
				const int32 S0 = RY * (RX + 1) + ix;
				const int32 S1 = RY * (RX + 1) + ix + 1;
				const FVertexInstanceID C0 = Builder.AppendInstance(TopRoofV[S0]);
				const FVertexInstanceID C1 = Builder.AppendInstance(TopRoofV[S1]);
				const FVertexInstanceID D0 = Builder.AppendInstance(InnerCeilV[S0]);
				const FVertexInstanceID D1 = Builder.AppendInstance(InnerCeilV[S1]);
				Builder.SetInstanceUV(C0, RoofUV[S0], 0); Builder.SetInstanceUV(C1, RoofUV[S1], 0);
				Builder.SetInstanceUV(D0, RoofUV[S0] + VerticalUvSpan, 0); Builder.SetInstanceUV(D1, RoofUV[S1] + VerticalUvSpan, 0);
				Builder.SetInstanceColor(C0, TopCol[S0]); Builder.SetInstanceColor(C1, TopCol[S1]);
				Builder.SetInstanceColor(D0, CeilCol[S0]); Builder.SetInstanceColor(D1, CeilCol[S1]);
				Builder.AppendTriangle(C0, D0, C1, Group);
				Builder.AppendTriangle(C1, D0, D1, Group);
			}
		}

		FStaticMeshOperations::ComputeTriangleTangentsAndNormals(*Desc);
		FStaticMeshOperations::ComputeTangentsAndNormals(*Desc, EComputeNTBsFlags::Normals | EComputeNTBsFlags::Tangents);

		FStaticMeshSourceModel& SrcModel = Mesh->GetSourceModel(0);
		SrcModel.BuildSettings.bRecomputeNormals = false;
		SrcModel.BuildSettings.bRecomputeTangents = false;
		SrcModel.BuildSettings.bUseFullPrecisionUVs = true;
		SrcModel.BuildSettings.bUseHighPrecisionTangentBasis = true;

		Mesh->CommitMeshDescription(0);

		FMeshNaniteSettings Nanite = Mesh->GetNaniteSettings();
		Nanite.bEnabled = true;
		Nanite.TargetMinimumResidencyInKB = MAX_uint32;
		Nanite.KeepPercentTriangles = 1.0f;
		Nanite.FallbackTarget = ENaniteFallbackTarget::PercentTriangles;
		Nanite.FallbackPercentTriangles = 1.0f;
		Nanite.FallbackRelativeError = 0.0f;
		Mesh->SetNaniteSettings(Nanite);

		Mesh->CreateBodySetup();
		if (UBodySetup* BS = Mesh->GetBodySetup())
		{
			BS->CollisionTraceFlag = CTF_UseComplexAsSimple;
			BS->bHasCookedCollisionData = true;
		}

		Mesh->Build(false);
		Mesh->PostEditChange();
		SavePackageDirect(Pkg, Mesh);
		return Mesh;
	}

	/** Author curved IOR 1.333 refractive Freshwater Wetland Pond water surface mesh (`BM_09`). */
	static UStaticMesh* BuildOrUpdateWetlandWaterSurfaceAsset(UMaterialInterface* WaterMat)
	{
		const FString PkgPath = TEXT("/Game/TerraScale/Specimens/Terrain/SM_WS01_WetlandWaterSurface");
		const FString AssetName = TEXT("SM_WS01_WetlandWaterSurface");
		UPackage* Pkg = CreatePackage(*PkgPath);
		Pkg->FullyLoad();

		UStaticMesh* Mesh = FindObject<UStaticMesh>(Pkg, *AssetName);
		if (!Mesh)
		{
			Mesh = NewObject<UStaticMesh>(Pkg, *AssetName, RF_Public | RF_Standalone);
			FAssetRegistryModule::AssetCreated(Mesh);
		}
		Mesh->Modify();
		Mesh->SetNumSourceModels(1);
		Mesh->GetStaticMaterials().Reset();
		Mesh->GetStaticMaterials().Add(FStaticMaterial(WaterMat, TEXT("PureWater")));

		FMeshDescription* Desc = Mesh->CreateMeshDescription(0);
		FStaticMeshAttributes(*Desc).Register();
		FMeshDescriptionBuilder Builder;
		Builder.SetMeshDescription(Desc);
		Builder.EnablePolyGroups();
		Builder.SetNumUVLayers(1);
		const FPolygonGroupID Group = Builder.AppendPolygonGroup(TEXT("PureWater"));

		const FVector LocalOrigin(0.0, 0.0, TerraConstants::PlanetRadiusCm);
		constexpr int32 WX = 40;
		constexpr int32 WY = 40;
		TArray<FVertexID> VIds;
		TArray<FVector2D> UVs;
		VIds.SetNumUninitialized((WX + 1) * (WY + 1));
		UVs.SetNumUninitialized((WX + 1) * (WY + 1));

		for (int32 iy = 0; iy <= WY; ++iy)
		{
			const double YCm = FMath::Lerp(2120.0, 4180.0, static_cast<double>(iy) / WY);
			for (int32 ix = 0; ix <= WX; ++ix)
			{
				const double XCm = FMath::Lerp(-1350.0, 1350.0, static_cast<double>(ix) / WX);
				const int32 Flat = iy * (WX + 1) + ix;
				VIds[Flat] = Builder.AppendVertex(CrustPositionOn10KmSphere(XCm, YCm, -122.0) - LocalOrigin);
				UVs[Flat] = FVector2D(XCm / 150.0, YCm / 150.0);
			}
		}

		for (int32 iy = 0; iy < WY; ++iy)
		{
			for (int32 ix = 0; ix < WX; ++ix)
			{
				const int32 V00 = iy * (WX + 1) + ix;
				const int32 V10 = iy * (WX + 1) + ix + 1;
				const int32 V01 = (iy + 1) * (WX + 1) + ix;
				const int32 V11 = (iy + 1) * (WX + 1) + ix + 1;

				auto EmitTri = [&](int32 A, int32 B, int32 C)
				{
					const FVertexInstanceID IA = Builder.AppendInstance(VIds[A]);
					const FVertexInstanceID IB = Builder.AppendInstance(VIds[B]);
					const FVertexInstanceID IC = Builder.AppendInstance(VIds[C]);
					Builder.SetInstanceUV(IA, UVs[A], 0);
					Builder.SetInstanceUV(IB, UVs[B], 0);
					Builder.SetInstanceUV(IC, UVs[C], 0);
					Builder.AppendTriangle(IA, IB, IC, Group);
				};
				EmitTri(V00, V01, V10);
				EmitTri(V10, V01, V11);
			}
		}

		FStaticMeshOperations::ComputeTriangleTangentsAndNormals(*Desc);
		FStaticMeshOperations::ComputeTangentsAndNormals(*Desc, EComputeNTBsFlags::Normals | EComputeNTBsFlags::Tangents);
		Mesh->CommitMeshDescription(0);
		Mesh->Build(false);
		Mesh->PostEditChange();
		SavePackageDirect(Pkg, Mesh);
		return Mesh;
	}
}
#endif

int32 UTerraEditorPipelineLibrary::BuildAllMasterSubstrateMaterialsAndInstances()
{
#if WITH_EDITOR
	using namespace TerraEditorInternal;

	UTexture2D* DefWhiteVT = CreateOrLoadDefaultTexture(
		TEXT("/Game/TerraScale/Materials/Defaults/T_Terra_DefaultWhite_VT"),
		TEXT("T_Terra_DefaultWhite_VT"),
		FColor(235, 235, 235, 255),
		true,
		TC_Default,
		true,
		false);

	UTexture2D* DefNormalVT = CreateOrLoadDefaultTexture(
		TEXT("/Game/TerraScale/Materials/Defaults/T_Terra_DefaultNormal_VT"),
		TEXT("T_Terra_DefaultNormal_VT"),
		FColor(128, 128, 255, 255),
		false,
		TC_Normalmap,
		true,
		false);

	UTexture2D* DefOrmVT = CreateOrLoadDefaultTexture(
		TEXT("/Game/TerraScale/Materials/Defaults/T_Terra_DefaultORM_VT"),
		TEXT("T_Terra_DefaultORM_VT"),
		FColor(255, 160, 0, 255),
		false,
		TC_Masks,
		true,
		false);

	UTexture2D* DefHeight16 = CreateOrLoadDefaultTexture(
		TEXT("/Game/TerraScale/Materials/Defaults/T_Terra_DefaultHeight16_Linear"),
		TEXT("T_Terra_DefaultHeight16_Linear"),
		FColor(128, 128, 128, 255),
		false,
		TC_Grayscale,
		false,
		true);

	UTexture2D* DefAlphaSolidNonVT = CreateOrLoadDefaultTexture(
		TEXT("/Game/TerraScale/Materials/Defaults/T_Terra_DefaultAlphaSolid_Linear"),
		TEXT("T_Terra_DefaultAlphaSolid_Linear"),
		FColor(255, 255, 255, 255),
		false,
		TC_Masks,
		false,
		false);

	TMap<FString, UMaterial*> MasterMaterials;

	// 1. MM_Terra_LithicDisp
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_LithicDisp"), TEXT("MM_Terra_LithicDisp"));
		Mat->bEnableTessellation = true;
		Mat->DisplacementScaling.Magnitude = 0.65f;
		Mat->DisplacementScaling.Center = 0.5f;

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -900, -300);
		auto* Tint = AddVecParam(Mat, TEXT("AlbedoTint"), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), -900, -60);
		auto* AlbedoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -620, -220);
		AlbedoMul->A.Connect(0, BaseTex);
		AlbedoMul->B.Connect(0, Tint);

		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -900, 180);
		auto* OrmTex = AddTexParam(Mat, TEXT("ORMMap"), DefOrmVT, -900, 440);
		auto* RoughScale = AddScalarParam(Mat, TEXT("RoughnessScale"), 1.0f, -900, 680);
		auto* RoughMul = AddExpr<UMaterialExpressionMultiply>(Mat, -620, 520);
		RoughMul->A.Connect(2, OrmTex);
		RoughMul->B.Connect(0, RoughScale);

		auto* F0Rock = AddScalarParam(Mat, TEXT("DielectricF0"), 0.042f, -620, 20);
		auto* WetCoatRough = AddScalarParam(Mat, TEXT("WetMicroSheenRoughness"), 0.14f, -620, 740);
		auto* WetCoatWeight = AddScalarParam(Mat, TEXT("WetMicroSheenWeight"), 0.25f, -620, 840);

		auto* CineSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -260, -140);
		CineSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		CineSlab->F0.Connect(0, F0Rock);
		CineSlab->Roughness.Connect(0, RoughMul);
		CineSlab->Normal.Connect(0, NormalTex);
		CineSlab->SecondRoughness.Connect(0, WetCoatRough);
		CineSlab->SecondRoughnessWeight.Connect(0, WetCoatWeight);

		auto* DevSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -260, 320);
		DevSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		DevSlab->F0.Connect(0, F0Rock);
		DevSlab->Roughness.Connect(0, RoughMul);
		DevSlab->Normal.Connect(0, NormalTex);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 40, 40);
		QSwitch->Default.Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, DevSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, DevSlab);

		auto* Height16Tex = AddTexParam(Mat, TEXT("HeightMap16"), DefHeight16, -620, 980);
		auto* DispGain = AddScalarParam(Mat, TEXT("DisplacementGain"), 1.0f, -620, 1200);
		auto* DispMul = AddExpr<UMaterialExpressionMultiply>(Mat, -260, 1040);
		DispMul->A.Connect(1, Height16Tex);
		DispMul->B.Connect(0, DispGain);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, QSwitch);
		Ed->Displacement.Connect(0, DispMul);
		Ed->AmbientOcclusion.Connect(1, OrmTex);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_LithicDisp"), Mat);
	}

	// 2. MM_Terra_CalciteCrystal (Nanite-Compatible Opaque Rough-Refraction Substrate SimpleVolume Crystal BSDF)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_CalciteCrystal"), TEXT("MM_Terra_CalciteCrystal"));
		Mat->BlendMode = BLEND_Opaque;

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -880, -260);
		auto* CrystalTint = AddVecParam(Mat, TEXT("CrystalAlbedoTint"), FLinearColor(0.72f, 0.92f, 1.0f, 1.0f), -880, -20);
		auto* AlbedoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -580, -180);
		AlbedoMul->A.Connect(0, BaseTex);
		AlbedoMul->B.Connect(0, CrystalTint);

		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -880, 220);
		auto* CalciteF0 = AddScalarParam(Mat, TEXT("CalciteF0"), 0.058f, -580, 40);
		auto* Roughness = AddScalarParam(Mat, TEXT("CrystalRoughness"), 0.055f, -580, 160);
		auto* MeanFreePathCm = AddVecParam(Mat, TEXT("ChromaticSSSMFPCm"), FLinearColor(4.2f, 4.8f, 5.6f, 1.0f), -580, 300);
		auto* CleavageGlint = AddScalarParam(Mat, TEXT("CleavageGlintDensity"), 0.42f, -580, 480);
		auto* CalciteIOR = AddScalarParam(Mat, TEXT("BirefringentMeanIOR"), 1.572f, -260, 620);

		auto* CineSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -220, -120);
		CineSlab->SubSurfaceType = MSS_SimpleVolume;
		CineSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		CineSlab->F0.Connect(0, CalciteF0);
		CineSlab->Roughness.Connect(0, Roughness);
		CineSlab->Normal.Connect(0, NormalTex);
		CineSlab->SSSMFP.Connect(0, MeanFreePathCm);
		CineSlab->GlintValue.Connect(0, CleavageGlint);

		auto* DevSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -220, 260);
		DevSlab->SubSurfaceType = MSS_SimpleVolume;
		DevSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		DevSlab->F0.Connect(0, CalciteF0);
		DevSlab->Roughness.Connect(0, Roughness);
		DevSlab->Normal.Connect(0, NormalTex);
		DevSlab->SSSMFP.Connect(0, MeanFreePathCm);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 80, 40);
		QSwitch->Default.Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, DevSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, DevSlab);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, QSwitch);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_CalciteCrystal"), Mat);
	}

	// 3. MM_Terra_BotanicalSSS (True 4K Non-VT Alpha-Cutout Masked Nanite Foliage with JFA UV-Dilated Albedo, Wrap-SSS & Dew Film)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_BotanicalSSS"), TEXT("MM_Terra_BotanicalSSS"));
		Mat->BlendMode = BLEND_Masked;
		Mat->OpacityMaskClipValue = 0.50f;
		Mat->TwoSided = true;

		auto* AlphaTex = AddTexParam(Mat, TEXT("AlphaCutoutMap"), DefAlphaSolidNonVT, -980, -580);

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -980, -320);
		auto* Tint = AddVecParam(Mat, TEXT("AlbedoTint"), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), -980, -80);
		auto* AlbedoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -680, -240);
		AlbedoMul->A.Connect(0, BaseTex);
		AlbedoMul->B.Connect(0, Tint);

		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -980, 160);
		auto* OrmTex = AddTexParam(Mat, TEXT("ORMMap"), DefOrmVT, -980, 420);

		// UE 5.9 Substrate `MSS_TwoSidedWrap` normalizes SSSMFP against default 0.01 cm leaf thickness (`Substrate.ush:1659`).
		// Use `UMaterialExpressionSubstrateTransmittanceToMFP` driven by `AlbedoMul * ChlorophyllTransmittanceGain` so backlit leaves,
		// pine needles, ferns & haircap moss transmit rich chlorophyll emerald light (15~28%) instead of 98% blown-out white!
		auto* ChlorophyllTransGain = AddVecParam(
			Mat, TEXT("ChlorophyllTransmittanceGain"), FLinearColor(0.28f, 0.46f, 0.12f, 1.0f), -980, 620);
		auto* LeafTransColor = AddExpr<UMaterialExpressionMultiply>(Mat, -740, 560);
		LeafTransColor->A.Connect(0, AlbedoMul);
		LeafTransColor->B.Connect(0, ChlorophyllTransGain);
		auto* LeafThicknessCm = AddScalarParam(Mat, TEXT("LeafLaminaThicknessCm"), 0.01f, -740, 680);
		auto* LeafTransToMFP = AddExpr<UMaterialExpressionSubstrateTransmittanceToMFP>(Mat, -580, 580);
		LeafTransToMFP->TransmittanceColor.Connect(0, LeafTransColor);
		LeafTransToMFP->Thickness.Connect(0, LeafThicknessCm);

		auto* LeafBaseSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -380, -180);
		LeafBaseSlab->SubSurfaceType = MSS_TwoSidedWrap;
		LeafBaseSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		LeafBaseSlab->Roughness.Connect(2, OrmTex);
		LeafBaseSlab->Normal.Connect(0, NormalTex);
		LeafBaseSlab->SSSMFP.Connect(0, LeafTransToMFP);

		auto* ZeroDiffuse = AddExpr<UMaterialExpressionConstant3Vector>(Mat, -740, -480);
		ZeroDiffuse->Constant = FLinearColor(0.0f, 0.0f, 0.0f, 1.0f);
		auto* WaterF0 = AddScalarParam(Mat, TEXT("WaterFilmF0"), 0.02006f, -740, -380);
		auto* WaterRough = AddScalarParam(Mat, TEXT("WaterFilmRoughness"), 0.12f, -740, 320);
		auto* WaterTransColor = AddVecParam(Mat, TEXT("WaterFilmTransmittance"), FLinearColor(0.96f, 0.99f, 0.98f, 1.0f), -740, 440);
		auto* DewThicknessCm = AddScalarParam(Mat, TEXT("WaterFilmThicknessCm"), 0.008f, -580, 420);
		auto* DewTransToMFP = AddExpr<UMaterialExpressionSubstrateTransmittanceToMFP>(Mat, -580, 320);
		DewTransToMFP->TransmittanceColor.Connect(0, WaterTransColor);
		DewTransToMFP->Thickness.Connect(0, DewThicknessCm);

		auto* DewTopSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -380, -480);
		DewTopSlab->SubSurfaceType = MSS_SimpleVolume;
		DewTopSlab->DiffuseAlbedo.Connect(0, ZeroDiffuse);
		DewTopSlab->F0.Connect(0, WaterF0);
		DewTopSlab->Roughness.Connect(0, WaterRough);
		DewTopSlab->Normal.Connect(0, NormalTex);
		DewTopSlab->SSSMFP.Connect(0, DewTransToMFP);

		auto* LayeredCine = AddExpr<UMaterialExpressionSubstrateVerticalLayering>(Mat, -120, -240);
		// Enable Parameter Blending (`SubstrateTranslatorCommon.cpp:822`) so masked foliage preserves `SINGLE_OPTLEGACYMODE_TWO_SIDED_SSSWRAP`
		// and NEVER triggers screen-space OpaqueRoughRefraction sky bleed through opaque leaves & moss!
		LayeredCine->bUseParameterBlending = true;
		LayeredCine->Top.Connect(0, DewTopSlab);
		LayeredCine->Base.Connect(0, LeafBaseSlab);
		LayeredCine->Thickness.Connect(0, DewThicknessCm);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 120, -100);
		QSwitch->Default.Connect(0, LayeredCine);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, LayeredCine);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, LayeredCine);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, LeafBaseSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, LeafBaseSlab);

		// Non-VT 4K Linear PNG Alpha Cutout Mask (Default 1.0x crisp close-up cutout; distant canopy trees override AlphaCoverageBoost=1.25)
		auto* AlphaBoost = AddScalarParam(Mat, TEXT("AlphaCoverageBoost"), 1.0f, -380, -720);
		auto* BoostedAlpha = AddExpr<UMaterialExpressionMultiply>(Mat, -120, -620);
		BoostedAlpha->A.Connect(1, AlphaTex); // Pin 1 = Red channel of linear TC_Masks 4K Alpha PNG
		BoostedAlpha->B.Connect(0, AlphaBoost);
		auto* SatAlpha = AddExpr<UMaterialExpressionSaturate>(Mat, 100, -620);
		SatAlpha->Input.Connect(0, BoostedAlpha);

		auto* CoverageNode = AddExpr<UMaterialExpressionSubstrateWeight>(Mat, 340, -140);
		CoverageNode->A.Connect(0, QSwitch);
		CoverageNode->Weight.Connect(0, SatAlpha);

		auto* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -700, 740);
		auto* SineNode = AddExpr<UMaterialExpressionSine>(Mat, -520, 740);
		SineNode->Input.Connect(0, TimeNode);
		auto* WindVec = AddVecParam(Mat, TEXT("MicroBreezeOffsetCm"), FLinearColor(0.08f, 0.05f, 0.02f, 0.0f), -520, 880);
		auto* WpoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -220, 780);
		WpoMul->A.Connect(0, SineNode);
		WpoMul->B.Connect(0, WindVec);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, CoverageNode);
		Ed->OpacityMask.Connect(0, SatAlpha);
		Ed->WorldPositionOffset.Connect(0, WpoMul);
		Ed->AmbientOcclusion.Connect(1, OrmTex);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_BotanicalSSS"), Mat);
	}

	// 4. MM_Terra_ChitinIridescent
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_ChitinIridescent"), TEXT("MM_Terra_ChitinIridescent"));

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -920, -280);
		auto* Tint = AddVecParam(Mat, TEXT("ChitinTint"), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), -920, -40);
		auto* AlbedoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -640, -200);
		AlbedoMul->A.Connect(0, BaseTex);
		AlbedoMul->B.Connect(0, Tint);

		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -920, 200);
		auto* OrmTex = AddTexParam(Mat, TEXT("ORMMap"), DefOrmVT, -920, 460);

		auto* BaseF0 = AddScalarParam(Mat, TEXT("ChitinBaseF0"), 0.048f, -920, 700);
		auto* ThinFilmThickness = AddScalarParam(Mat, TEXT("ThinFilmThickness"), 0.42f, -920, 800);
		auto* ThinFilmIOR = AddScalarParam(Mat, TEXT("ChitinIOR"), 1.56f, -920, 900);

		auto* ThinFilm = AddExpr<UMaterialExpressionSubstrateThinFilm>(Mat, -580, 680);
		ThinFilm->Normal.Connect(0, NormalTex);
		ThinFilm->F0.Connect(0, BaseF0);
		ThinFilm->Thickness.Connect(0, ThinFilmThickness);
		ThinFilm->IOR.Connect(0, ThinFilmIOR);

		auto* WaxRough = AddScalarParam(Mat, TEXT("EpicuticleWaxRoughness"), 0.18f, -580, 420);
		auto* WaxWeight = AddScalarParam(Mat, TEXT("EpicuticleWaxWeight"), 0.35f, -580, 520);

		auto* CineSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -240, -80);
		CineSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		CineSlab->F0.Connect(0, ThinFilm);
		CineSlab->F90.Connect(1, ThinFilm);
		CineSlab->Roughness.Connect(2, OrmTex);
		CineSlab->Normal.Connect(0, NormalTex);
		CineSlab->SecondRoughness.Connect(0, WaxRough);
		CineSlab->SecondRoughnessWeight.Connect(0, WaxWeight);

		auto* DevSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -240, 340);
		DevSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		DevSlab->F0.Connect(0, BaseF0);
		DevSlab->Roughness.Connect(2, OrmTex);
		DevSlab->Normal.Connect(0, NormalTex);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 80, 80);
		QSwitch->Default.Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, DevSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, DevSlab);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, QSwitch);
		Ed->AmbientOcclusion.Connect(1, OrmTex);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_ChitinIridescent"), Mat);
	}

	// 5. MM_Terra_BiolumFungi
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_BiolumFungi"), TEXT("MM_Terra_BiolumFungi"));
		Mat->TwoSided = true;

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -880, -280);
		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -880, 20);
		auto* Luciferin525nm = AddVecParam(Mat, TEXT("Luciferin525nmColor"), FLinearColor(0.06f, 0.98f, 0.68f, 1.0f), -880, 280);
		auto* LuminanceGain = AddScalarParam(Mat, TEXT("BiolumLuminance"), 26.0f, -880, 480);
		auto* EmissiveMul = AddExpr<UMaterialExpressionMultiply>(Mat, -560, 340);
		EmissiveMul->A.Connect(0, Luciferin525nm);
		EmissiveMul->B.Connect(0, LuminanceGain);

		auto* CapRough = AddScalarParam(Mat, TEXT("MoistCapRoughness"), 0.22f, -560, -40);
		auto* FungalMFP = AddVecParam(Mat, TEXT("FungalWrapMFPCm"), FLinearColor(0.45f, 0.95f, 0.72f, 1.0f), -560, 120);

		auto* CineSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -220, -100);
		CineSlab->SubSurfaceType = MSS_Wrap;
		CineSlab->DiffuseAlbedo.Connect(0, BaseTex);
		CineSlab->Roughness.Connect(0, CapRough);
		CineSlab->Normal.Connect(0, NormalTex);
		CineSlab->SSSMFP.Connect(0, FungalMFP);
		CineSlab->EmissiveColor.Connect(0, EmissiveMul);

		auto* DevSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -220, 260);
		DevSlab->DiffuseAlbedo.Connect(0, BaseTex);
		DevSlab->Roughness.Connect(0, CapRough);
		DevSlab->EmissiveColor.Connect(0, EmissiveMul);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 80, 60);
		QSwitch->Default.Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, DevSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, DevSlab);

		Mat->GetEditorOnlyData()->FrontMaterial.Connect(0, QSwitch);
		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_BiolumFungi"), Mat);
	}

	// 6. MM_Terra_WaterDroplet
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_WaterDroplet"), TEXT("MM_Terra_WaterDroplet"));
		Mat->BlendMode = BLEND_Translucent;
		Mat->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
		Mat->RefractionMethod = RM_IndexOfRefraction;

		auto* WaterTint = AddVecParam(Mat, TEXT("ShallowWaterAlbedo"), FLinearColor(0.035f, 0.16f, 0.145f, 1.0f), -720, -240);
		auto* PureWaterF0 = AddScalarParam(Mat, TEXT("PureWaterF0"), 0.032f, -720, -80);
		auto* PureWaterRough = AddScalarParam(Mat, TEXT("MeniscusRoughness"), 0.022f, -720, 40);
		auto* PureWaterMFP = AddVecParam(Mat, TEXT("PureWaterMFPCm"), FLinearColor(14.0f, 30.0f, 26.0f, 1.0f), -720, 180);
		auto* PureWaterIOR = AddScalarParam(Mat, TEXT("PureWaterIOR"), 1.333f, -240, 460);

		auto* CineSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -320, -100);
		CineSlab->SubSurfaceType = MSS_SimpleVolume;
		CineSlab->DiffuseAlbedo.Connect(0, WaterTint);
		CineSlab->F0.Connect(0, PureWaterF0);
		CineSlab->Roughness.Connect(0, PureWaterRough);
		CineSlab->SSSMFP.Connect(0, PureWaterMFP);

		auto* DevSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -320, 200);
		DevSlab->SubSurfaceType = MSS_SimpleVolume;
		DevSlab->DiffuseAlbedo.Connect(0, WaterTint);
		DevSlab->F0.Connect(0, PureWaterF0);
		DevSlab->Roughness.Connect(0, PureWaterRough);
		DevSlab->SSSMFP.Connect(0, PureWaterMFP);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 40, 20);
		QSwitch->Default.Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, DevSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, DevSlab);

		auto* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -720, 560);
		auto* FreqParam = AddScalarParam(Mat, TEXT("CapillaryFrequency"), 3.14f, -720, 680);
		auto* TimeMul = AddExpr<UMaterialExpressionMultiply>(Mat, -520, 600);
		TimeMul->A.Connect(0, TimeNode);
		TimeMul->B.Connect(0, FreqParam);
		auto* SineOsc = AddExpr<UMaterialExpressionSine>(Mat, -360, 600);
		SineOsc->Input.Connect(0, TimeMul);

		auto* VtxNormal = AddExpr<UMaterialExpressionVertexNormalWS>(Mat, -520, 760);
		auto* AmpCm = AddScalarParam(Mat, TEXT("CapillaryAmplitudeCm"), 0.004f, -520, 880);
		auto* NormalScaled = AddExpr<UMaterialExpressionMultiply>(Mat, -320, 780);
		NormalScaled->A.Connect(0, VtxNormal);
		NormalScaled->B.Connect(0, AmpCm);

		auto* FinalWpo = AddExpr<UMaterialExpressionMultiply>(Mat, -100, 680);
		FinalWpo->A.Connect(0, SineOsc);
		FinalWpo->B.Connect(0, NormalScaled);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, QSwitch);
		Ed->Refraction.Connect(0, PureWaterIOR);
		Ed->WorldPositionOffset.Connect(0, FinalWpo);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_WaterDroplet"), Mat);
	}

	// 7. MM_Terra_SphericalBiomeCrust (Tri-Biome 4K Seamless PBR Ground Surfaces + 16-bit Nanite Terrain Tessellation)
	{
		auto LoadSurface4KTex = [&](const TCHAR* AssetPath, UTexture2D* Fallback, bool bSvt, bool bNorm, bool bMask, bool bH16) -> UTexture2D*
		{
			if (UEditorAssetLibrary::DoesAssetExist(AssetPath))
			{
				if (UTexture2D* Loaded = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(AssetPath)))
				{
					ApplyLosslessTextureSettings(Loaded, bSvt, bNorm, bMask, bH16);
					return Loaded;
				}
			}
			return Fallback;
		};

		// Dedicated 4K Seamless Photogrammetry Ground Surfaces pulled into /Game/TerraScale/Specimens/Surfaces4K/
		UTexture2D* ForestDiff = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/ForrestGround01/forrest_ground_01_diff_4k"), DefWhiteVT, true, false, false, false);
		UTexture2D* ForestNorm = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/ForrestGround01/forrest_ground_01_nor_dx_4k"), DefNormalVT, true, true, false, false);
		UTexture2D* ForestArm  = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/ForrestGround01/forrest_ground_01_arm_4k"), DefOrmVT, true, false, true, false);
		UTexture2D* ForestDisp = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/ForrestGround01/forrest_ground_01_disp_4k_16bit"), DefHeight16, false, false, false, true);

		UTexture2D* KarstDiff  = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/MossyRock/mossy_rock_diff_4k"), DefWhiteVT, true, false, false, false);
		UTexture2D* KarstNorm  = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/MossyRock/mossy_rock_nor_dx_4k"), DefNormalVT, true, true, false, false);
		UTexture2D* KarstArm   = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/MossyRock/mossy_rock_arm_4k"), DefOrmVT, true, false, true, false);
		UTexture2D* KarstDisp  = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/MossyRock/mossy_rock_disp_4k_16bit"), DefHeight16, false, false, false, true);

		UTexture2D* WetDiff    = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/BrownMudLeaves01/brown_mud_leaves_01_diff_4k"), DefWhiteVT, true, false, false, false);
		UTexture2D* WetNorm    = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/BrownMudLeaves01/brown_mud_leaves_01_nor_dx_4k"), DefNormalVT, true, true, false, false);
		UTexture2D* WetArm     = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/BrownMudLeaves01/brown_mud_leaves_01_arm_4k"), DefOrmVT, true, false, true, false);
		UTexture2D* WetDisp    = LoadSurface4KTex(TEXT("/Game/TerraScale/Specimens/Surfaces4K/BrownMudLeaves01/brown_mud_leaves_01_disp_4k_16bit"), DefHeight16, false, false, false, true);

		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_SphericalBiomeCrust"), TEXT("MM_Terra_SphericalBiomeCrust"));
		Mat->TwoSided = true;
		Mat->bEnableTessellation = true;
		Mat->DisplacementScaling.Magnitude = 4.2f; // 4.2 cm true 16-bit 3D Nanite ground micro-relief (roots, needles, moss, pebbles)
		Mat->DisplacementScaling.Center = 0.5f;

		auto* DetailUV = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -1380, -320);
		DetailUV->UTiling = 1.0f;
		DetailUV->VTiling = 1.0f;
		auto* MacroUV = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -1380, -140);
		MacroUV->UTiling = 0.23f;
		MacroUV->VTiling = 0.23f;

		auto* VtxCol = AddExpr<UMaterialExpressionVertexColor>(Mat, -1380, 120);

		// 1) Albedo Tri-Biome 4K Blend (with rich damp woodland humus balance on Forest floor)
		auto* ForestDiffDetail = AddTexParam(Mat, TEXT("ForestGroundAlbedo4K"), ForestDiff, -1100, -480);
		ForestDiffDetail->Coordinates.Connect(0, DetailUV);
		auto* ForestDiffMacro = AddTexParam(Mat, TEXT("ForestGroundMacro4K"), KarstDiff, -1100, -260);
		ForestDiffMacro->Coordinates.Connect(0, MacroUV);
		auto* ForestRawBlend = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -860, -380);
		ForestRawBlend->A.Connect(0, ForestDiffDetail);
		ForestRawBlend->B.Connect(0, ForestDiffMacro);
		ForestRawBlend->ConstAlpha = 0.28f;
		auto* DampHumusTint = AddVecParam(Mat, TEXT("DampForestHumusTint"), FLinearColor(0.25f, 0.37f, 0.20f, 1.0f), -860, -220);
		auto* ForestAlbedo = AddExpr<UMaterialExpressionMultiply>(Mat, -680, -340);
		ForestAlbedo->A.Connect(0, ForestRawBlend);
		ForestAlbedo->B.Connect(0, DampHumusTint);

		auto* KarstAlbedo = AddTexParam(Mat, TEXT("KarstRockAlbedo4K"), KarstDiff, -1100, -40);
		KarstAlbedo->Coordinates.Connect(0, DetailUV);
		auto* WetAlbedo = AddTexParam(Mat, TEXT("WetlandMudAlbedo4K"), WetDiff, -1100, 180);
		WetAlbedo->Coordinates.Connect(0, DetailUV);

		auto* AlbedoFK = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -540, -180);
		AlbedoFK->A.Connect(0, ForestAlbedo);
		AlbedoFK->B.Connect(0, KarstAlbedo);
		AlbedoFK->Alpha.Connect(2, VtxCol); // Green = Karst Limestone

		auto* FinalAlbedo = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -280, -80);
		FinalAlbedo->A.Connect(0, AlbedoFK);
		FinalAlbedo->B.Connect(0, WetAlbedo);
		FinalAlbedo->Alpha.Connect(3, VtxCol); // Blue = Wetland Mud & Leaves

		// 2) DirectX 4K Normal Tri-Biome Blend
		auto* ForestNormNode = AddTexParam(Mat, TEXT("ForestGroundNormal4K"), ForestNorm, -1100, 420);
		ForestNormNode->Coordinates.Connect(0, DetailUV);
		auto* KarstNormNode = AddTexParam(Mat, TEXT("KarstRockNormal4K"), KarstNorm, -1100, 620);
		KarstNormNode->Coordinates.Connect(0, DetailUV);
		auto* WetNormNode = AddTexParam(Mat, TEXT("WetlandMudNormal4K"), WetNorm, -1100, 820);
		WetNormNode->Coordinates.Connect(0, DetailUV);

		auto* NormFK = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -540, 520);
		NormFK->A.Connect(0, ForestNormNode);
		NormFK->B.Connect(0, KarstNormNode);
		NormFK->Alpha.Connect(2, VtxCol);

		auto* FinalNorm = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -280, 640);
		FinalNorm->A.Connect(0, NormFK);
		FinalNorm->B.Connect(0, WetNormNode);
		FinalNorm->Alpha.Connect(3, VtxCol);

		// 3) 4K ARM (R=AO, G=Roughness) Tri-Biome Blend
		auto* ForestArmNode = AddTexParam(Mat, TEXT("ForestGroundARM4K"), ForestArm, -1100, 1040);
		ForestArmNode->Coordinates.Connect(0, DetailUV);
		auto* KarstArmNode = AddTexParam(Mat, TEXT("KarstRockARM4K"), KarstArm, -1100, 1240);
		KarstArmNode->Coordinates.Connect(0, DetailUV);
		auto* WetArmNode = AddTexParam(Mat, TEXT("WetlandMudARM4K"), WetArm, -1100, 1440);
		WetArmNode->Coordinates.Connect(0, DetailUV);

		auto* RoughFK = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -540, 1120);
		RoughFK->A.Connect(2, ForestArmNode);
		RoughFK->B.Connect(2, KarstArmNode);
		RoughFK->Alpha.Connect(2, VtxCol);

		auto* FinalRough = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -280, 1220);
		FinalRough->A.Connect(0, RoughFK);
		FinalRough->B.Connect(2, WetArmNode);
		FinalRough->Alpha.Connect(3, VtxCol);

		auto* AoFK = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -540, 1340);
		AoFK->A.Connect(1, ForestArmNode);
		AoFK->B.Connect(1, KarstArmNode);
		AoFK->Alpha.Connect(2, VtxCol);

		auto* FinalAO = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -280, 1420);
		FinalAO->A.Connect(0, AoFK);
		FinalAO->B.Connect(1, WetArmNode);
		FinalAO->Alpha.Connect(3, VtxCol);

		// 4) 16-bit 4K Height Displacement Tri-Biome Blend (Nanite Tessellation)
		auto* ForestDispNode = AddTexParam(Mat, TEXT("ForestGroundDisp16"), ForestDisp, -1100, 1660);
		ForestDispNode->Coordinates.Connect(0, DetailUV);
		auto* KarstDispNode = AddTexParam(Mat, TEXT("KarstRockDisp16"), KarstDisp, -1100, 1860);
		KarstDispNode->Coordinates.Connect(0, DetailUV);
		auto* WetDispNode = AddTexParam(Mat, TEXT("WetlandMudDisp16"), WetDisp, -1100, 2060);
		WetDispNode->Coordinates.Connect(0, DetailUV);

		auto* DispFK = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -540, 1760);
		DispFK->A.Connect(1, ForestDispNode);
		DispFK->B.Connect(1, KarstDispNode);
		DispFK->Alpha.Connect(2, VtxCol);

		auto* FinalDisp = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -280, 1880);
		FinalDisp->A.Connect(0, DispFK);
		FinalDisp->B.Connect(1, WetDispNode);
		FinalDisp->Alpha.Connect(3, VtxCol);

		auto* DewSheenRough = AddScalarParam(Mat, TEXT("DewMicroSheenRoughness"), 0.16f, -280, 220);
		auto* DewSheenWeight = AddScalarParam(Mat, TEXT("DewMicroSheenWeight"), 0.18f, -280, 320);

		auto* CineCrustSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, 80, -40);
		CineCrustSlab->DiffuseAlbedo.Connect(0, FinalAlbedo);
		CineCrustSlab->Roughness.Connect(0, FinalRough);
		CineCrustSlab->Normal.Connect(0, FinalNorm);
		CineCrustSlab->SecondRoughness.Connect(0, DewSheenRough);
		CineCrustSlab->SecondRoughnessWeight.Connect(0, DewSheenWeight);

		auto* DevCrustSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, 80, 280);
		DevCrustSlab->DiffuseAlbedo.Connect(0, FinalAlbedo);
		DevCrustSlab->Roughness.Connect(0, FinalRough);
		DevCrustSlab->Normal.Connect(0, FinalNorm);

		auto* CrustQSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 360, 80);
		CrustQSwitch->Default.Connect(0, CineCrustSlab);
		CrustQSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, CineCrustSlab);
		CrustQSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, CineCrustSlab);
		CrustQSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, DevCrustSlab);
		CrustQSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, DevCrustSlab);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, CrustQSwitch);
		Ed->Displacement.Connect(0, FinalDisp);
		Ed->AmbientOcclusion.Connect(0, FinalAO);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_SphericalBiomeCrust"), Mat);
	}

	// Build and bind Multi-Slot 4K-Prioritized Material Instances (`MI_<Code>_*`) for all imported specimens
	int32 BuiltCount = MasterMaterials.Num();
	const TArray<FLocalManifestSpecimen> Specimens = LoadImportedManifestSpecimens();

	enum class ETexChannelRole : uint8 { Diffuse, Normal, ORM, Alpha, Height16 };
	struct FClassifiedTex
	{
		UTexture2D* Tex = nullptr;
		FString LowerName;
		ETexChannelRole Role = ETexChannelRole::Diffuse;
	};

	for (const FLocalManifestSpecimen& Spec : Specimens)
	{
		if (Spec.ImportedAssetPath.IsEmpty() || !UEditorAssetLibrary::DoesAssetExist(Spec.ImportedAssetPath))
		{
			continue;
		}

		UStaticMesh* Mesh = Cast<UStaticMesh>(UEditorAssetLibrary::LoadAsset(Spec.ImportedAssetPath));
		if (!Mesh)
		{
			continue;
		}

		const FString SpecimenFolder = FPaths::GetPath(Spec.ImportedAssetPath);
		const TArray<FString> FolderAssets = UEditorAssetLibrary::ListAssets(SpecimenFolder, true, false);

		TArray<FClassifiedTex> FolderTextures;
		for (const FString& AssetPath : FolderAssets)
		{
			const FString CleanPkgPath = AssetPath.Contains(TEXT(".")) ? AssetPath.Left(AssetPath.Find(TEXT("."))) : AssetPath;
			UObject* LoadedObj = UEditorAssetLibrary::LoadAsset(CleanPkgPath);
			if (UMaterial* OrphanGltfMat = Cast<UMaterial>(LoadedObj))
			{
				// Purge unused legacy glTF-generated UMaterials inside /Specimens/ so only clean Substrate MIs exist (0 compile warnings)
				UEditorAssetLibrary::DeleteLoadedAsset(OrphanGltfMat);
				continue;
			}
			UTexture2D* Tex = Cast<UTexture2D>(LoadedObj);
			if (!Tex)
			{
				continue;
			}
			const FString Lower = Tex->GetName().ToLower();
			FClassifiedTex Item;
			Item.Tex = Tex;
			Item.LowerName = Lower;

			if (Lower.Contains(TEXT("16bit")) || Lower.EndsWith(TEXT("_h")) || Lower.Contains(TEXT("_disp_")))
			{
				Item.Role = ETexChannelRole::Height16;
				ApplyLosslessTextureSettings(Tex, false, false, false, true);
			}
			else if (Lower.Contains(TEXT("_alpha")) || Lower.EndsWith(TEXT("alpha")))
			{
				Item.Role = ETexChannelRole::Alpha;
				// Non-VT + Sharpen5 mipmaps so 4K canopy leaves & pine needles are 100% VRAM-resident and preserve distant alpha coverage!
				Tex->Modify();
				Tex->SRGB = false;
				Tex->CompressionSettings = TC_Masks;
				Tex->LODGroup = TEXTUREGROUP_WorldSpecular;
				Tex->MaxTextureSize = 0;
				Tex->MipGenSettings = TMGS_Sharpen5;
				Tex->VirtualTextureStreaming = false;
				Tex->PostEditChange();
				Tex->UpdateResource();
				Tex->MarkPackageDirty();
				UEditorAssetLibrary::SaveLoadedAsset(Tex, false);
			}
			else if (Tex->CompressionSettings == TC_Normalmap || Lower.Contains(TEXT("_nor_")) || Lower.Contains(TEXT("nor_")) || Lower.Contains(TEXT("normal")))
			{
				Item.Role = ETexChannelRole::Normal;
				ApplyLosslessTextureSettings(Tex, true, true, false, false);
			}
			else if (Lower.Contains(TEXT("_arm_")) || Lower.Contains(TEXT("arm_")) || Lower.Contains(TEXT("_orm_")) || Lower.Contains(TEXT("rough")) || Lower.Contains(TEXT("occlusion")))
			{
				Item.Role = ETexChannelRole::ORM;
				ApplyLosslessTextureSettings(Tex, true, false, true, false);
			}
			else
			{
				Item.Role = ETexChannelRole::Diffuse;
				ApplyLosslessTextureSettings(Tex, true, false, false, false);
			}
			FolderTextures.Add(Item);
		}

		auto PickBestSlotTexture = [&](ETexChannelRole WantedRole, const FString& SlotToken) -> UTexture2D*
		{
			UTexture2D* Best = nullptr;
			int32 BestScore = -10000;
			for (const FClassifiedTex& Cand : FolderTextures)
			{
				if (Cand.Role != WantedRole)
				{
					continue;
				}
				int32 Score = 0;
				if (!Spec.PolyHavenId.IsEmpty() && Cand.LowerName.StartsWith(Spec.PolyHavenId.ToLower()))
				{
					Score += 220;
				}
				if (Cand.LowerName.Contains(TEXT("_4k"))) Score += 120;
				if (Cand.LowerName.Contains(TEXT("_1k"))) Score -= 120;
				if (WantedRole == ETexChannelRole::Normal)
				{
					if (Cand.LowerName.Contains(TEXT("nor_dx"))) Score += 60;
					if (Cand.LowerName.Contains(TEXT("nor_gl"))) Score -= 60;
				}
				if (SlotToken == TEXT("__root_trunk__"))
				{
					if (Cand.LowerName.Contains(TEXT("leaves")) || Cand.LowerName.Contains(TEXT("branch")) || Cand.LowerName.Contains(TEXT("twig")))
					{
						Score -= 300;
					}
				}
				else if (!SlotToken.IsEmpty())
				{
					if (Cand.LowerName.Contains(SlotToken))
					{
						Score += 250;
					}
					else
					{
						Score -= 150;
					}
				}
				if (Score > BestScore)
				{
					BestScore = Score;
					Best = Cand.Tex;
				}
			}
			return Best;
		};

		Mesh->Modify();
		const int32 NumSlots = FMath::Max(1, Mesh->GetStaticMaterials().Num());
		for (int32 SlotIdx = 0; SlotIdx < NumSlots; ++SlotIdx)
		{
			const FString SlotNameLow = Mesh->GetStaticMaterials().IsValidIndex(SlotIdx)
				? Mesh->GetStaticMaterials()[SlotIdx].MaterialSlotName.ToString().ToLower()
				: FString();

			FString SlotToken;
			FString ParentKey = TEXT("MM_Terra_LithicDisp");

			if (SlotNameLow.Contains(TEXT("leaves")))
			{
				SlotToken = TEXT("leaves");
				ParentKey = TEXT("MM_Terra_BotanicalSSS");
			}
			else if (SlotNameLow.Contains(TEXT("twig")))
			{
				SlotToken = TEXT("twig");
				ParentKey = TEXT("MM_Terra_BotanicalSSS");
			}
			else if (SlotNameLow.Contains(TEXT("branch")))
			{
				SlotToken = TEXT("branch");
				ParentKey = TEXT("MM_Terra_LithicDisp");
			}
			else if (SlotNameLow.Contains(TEXT("bark")))
			{
				SlotToken = TEXT("bark");
				ParentKey = TEXT("MM_Terra_LithicDisp");
			}
			else if (SlotNameLow.Contains(TEXT("trunk")) || Spec.Code == TEXT("TR_01"))
			{
				SlotToken = TEXT("__root_trunk__");
				ParentKey = TEXT("MM_Terra_LithicDisp");
			}
			else if (Spec.Domain == TEXT("FUNGI"))
			{
				ParentKey = TEXT("MM_Terra_BiolumFungi");
			}
			else if (Spec.Domain == TEXT("FAUNA"))
			{
				ParentKey = TEXT("MM_Terra_ChitinIridescent");
			}
			else if (Spec.Code == TEXT("MN_01") || Spec.Code == TEXT("MN_02"))
			{
				ParentKey = TEXT("MM_Terra_CalciteCrystal");
			}
			else if (Spec.Domain == TEXT("FLORA") &&
				Spec.Code != TEXT("FL_03") &&
				Spec.Code != TEXT("FL_04") &&
				Spec.Code != TEXT("TR_03") &&
				Spec.Code != TEXT("TR_04"))
			{
				// Masked foliar chlorophyll SSS (`FL_01` Moss, `FL_02` Fern, `FL_05` Waterlily, `FL_06` Shrub)
				ParentKey = TEXT("MM_Terra_BotanicalSSS");
			}

			UMaterial* ParentMat = MasterMaterials.FindRef(ParentKey);
			if (!ParentMat)
			{
				continue;
			}

			UTexture2D* FoundBaseColor = PickBestSlotTexture(ETexChannelRole::Diffuse, SlotToken);
			UTexture2D* FoundNormal = PickBestSlotTexture(ETexChannelRole::Normal, SlotToken);
			UTexture2D* FoundORM = PickBestSlotTexture(ETexChannelRole::ORM, SlotToken);
			UTexture2D* FoundAlpha = PickBestSlotTexture(ETexChannelRole::Alpha, SlotToken);
			UTexture2D* FoundHeight16 = PickBestSlotTexture(ETexChannelRole::Height16, SlotToken);
			if (!FoundHeight16 && !Spec.ImportedHeight16AssetPath.IsEmpty() && UEditorAssetLibrary::DoesAssetExist(Spec.ImportedHeight16AssetPath))
			{
				FoundHeight16 = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(Spec.ImportedHeight16AssetPath));
			}

			const FString MiName = (SlotIdx == 0)
				? FString::Printf(TEXT("MI_%s_%s"), *Spec.Code, *Spec.SpecimenId)
				: FString::Printf(TEXT("MI_%s_%s_Slot%d"), *Spec.Code, *Spec.SpecimenId, SlotIdx);
			const FString MiPkgPath = TEXT("/Game/TerraScale/Materials/Instances/") + MiName;

			UMaterialInstanceConstant* MIC = nullptr;
			if (UEditorAssetLibrary::DoesAssetExist(MiPkgPath))
			{
				MIC = Cast<UMaterialInstanceConstant>(UEditorAssetLibrary::LoadAsset(MiPkgPath));
			}
			if (!MIC)
			{
				UPackage* MiPkg = CreatePackage(*MiPkgPath);
				MiPkg->FullyLoad();
				UMaterialInstanceConstantFactoryNew* MiFactory = NewObject<UMaterialInstanceConstantFactoryNew>();
				MiFactory->InitialParent = ParentMat;
				MIC = Cast<UMaterialInstanceConstant>(MiFactory->FactoryCreateNew(
					UMaterialInstanceConstant::StaticClass(),
					MiPkg,
					*MiName,
					RF_Public | RF_Standalone,
					nullptr,
					GWarn));
				FAssetRegistryModule::AssetCreated(MIC);
			}

			UMaterialEditingLibrary::SetMaterialInstanceParent(MIC, ParentMat);
			UMaterialEditingLibrary::ClearAllMaterialInstanceParameters(MIC);

			if (FoundBaseColor)
			{
				UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(MIC, TEXT("BaseColorMap"), FoundBaseColor);
			}
			if (FoundNormal)
			{
				UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(MIC, TEXT("NormalMap"), FoundNormal);
			}
			if (FoundORM)
			{
				UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(MIC, TEXT("ORMMap"), FoundORM);
			}
			if (ParentKey == TEXT("MM_Terra_BotanicalSSS"))
			{
				if (FoundBaseColor && FoundAlpha)
				{
					DilateFoliageBaseColorFromAlphaMask(FoundBaseColor, FoundAlpha);
				}
				UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(
					MIC, TEXT("AlphaCutoutMap"), FoundAlpha ? FoundAlpha : DefAlphaSolidNonVT);
				if (Spec.Code == TEXT("TR_01") || Spec.Code == TEXT("TR_02") || Spec.Code == TEXT("FL_06"))
				{
					UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("AlphaCoverageBoost"), 1.25f);
				}
				else if (Spec.Code == TEXT("FL_01"))
				{
					UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("AlbedoTint"), FLinearColor(0.76f, 1.05f, 0.58f, 1.0f));
					UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("AlphaCoverageBoost"), 1.05f);
				}
			}
			if (FoundHeight16 && ParentKey == TEXT("MM_Terra_LithicDisp"))
			{
				UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(MIC, TEXT("HeightMap16"), FoundHeight16);
			}

			// Physically grounded species parameters for untextured Micro-CT fauna & mineral specimens
			if (Spec.Code == TEXT("CR_03"))
			{
				UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("ChitinTint"), FLinearColor(0.045f, 0.036f, 0.030f, 1.0f));
				UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("ThinFilmThickness"), 0.16f);
			}
			else if (Spec.Code == TEXT("CR_16"))
			{
				UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("ChitinTint"), FLinearColor(0.14f, 0.58f, 0.16f, 1.0f));
				UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("EpicuticleWaxRoughness"), 0.07f);
				UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("ThinFilmThickness"), 0.05f);
			}
			else if (ParentKey == TEXT("MM_Terra_LithicDisp") &&
				(Spec.Domain == TEXT("FLORA") || Spec.Code == TEXT("TR_01") || Spec.Code == TEXT("TR_02")))
			{
				// Natural 4K photogrammetry wood bark & branches (rough dry bark exterior, subtle organic displacement)
				UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("RoughnessScale"), 1.08f);
				UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("WetMicroSheenWeight"), 0.06f);
				UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("DisplacementGain"), 0.25f);
			}
			else if (Spec.Code == TEXT("MN_01"))
			{
				UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("CrystalAlbedoTint"), FLinearColor(0.75f, 0.94f, 1.0f, 1.0f));
			}
			else if (Spec.Code == TEXT("MN_02"))
			{
				UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("CrystalAlbedoTint"), FLinearColor(0.95f, 0.90f, 1.0f, 1.0f));
			}

			UMaterialEditingLibrary::UpdateMaterialInstance(MIC);
			SavePackageDirect(MIC->GetOutermost(), MIC);
			Mesh->SetMaterial(SlotIdx, MIC);
			++BuiltCount;
		}
		const float WantedFallbackPct = Spec.Code == TEXT("TR_01") ? 0.30f : 1.0f;
		const ENaniteShapePreservation WantedShape = (Spec.Domain == TEXT("FLORA"))
			? ENaniteShapePreservation::PreserveArea
			: ENaniteShapePreservation::None;
		const FMeshNaniteSettings& CurNanite = Mesh->GetNaniteSettings();
		if (CurNanite.TargetMinimumResidencyInKB != MAX_uint32 ||
			CurNanite.FallbackTarget != ENaniteFallbackTarget::PercentTriangles ||
			!FMath::IsNearlyEqual(CurNanite.FallbackPercentTriangles, WantedFallbackPct, 1e-3f) ||
			CurNanite.ShapePreservation != WantedShape)
		{
			FMeshNaniteSettings Nanite = CurNanite;
			Nanite.bEnabled = true;
			Nanite.TargetMinimumResidencyInKB = MAX_uint32;
			Nanite.KeepPercentTriangles = 1.0f;
			Nanite.FallbackTarget = ENaniteFallbackTarget::PercentTriangles;
			Nanite.FallbackPercentTriangles = WantedFallbackPct;
			Nanite.FallbackRelativeError = 0.0f;
			Nanite.ShapePreservation = WantedShape;
			Mesh->SetNaniteSettings(Nanite);
			Mesh->Build(false);
		}
		Mesh->PostEditChange();
		UEditorAssetLibrary::SaveLoadedAsset(Mesh, false);
	}

	UE_LOG(LogTerraEditorPipeline, Display, TEXT("Built %d Master Substrate Materials + Specimen Material Instances."), BuiltCount);
	return BuiltCount;
#else
	return 0;
#endif
}

bool UTerraEditorPipelineLibrary::EnsureGisSphericalTerrainMeshes()
{
#if WITH_EDITOR
	using namespace TerraEditorInternal;

	FGisHeightSampler GisDem;
	GisDem.LoadFromSavedTerrain();

	UMaterialInterface* TerrainBiomeMat = Cast<UMaterialInterface>(
		UEditorAssetLibrary::LoadAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_SphericalBiomeCrust")));
	UMaterialInterface* WaterDropletMat = Cast<UMaterialInterface>(
		UEditorAssetLibrary::LoadAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_WaterDroplet")));

	UStaticMesh* WS01TerrainMesh = BuildOrUpdateSphericalTerrainMeshAsset(
		TEXT("/Game/TerraScale/Specimens/Terrain/SM_WS01_SphericalTerrainCrust"),
		TEXT("SM_WS01_SphericalTerrainCrust"),
		TerrainBiomeMat,
		GisDem,
		false);

	UStaticMesh* SandboxTerrainMesh = BuildOrUpdateSphericalTerrainMeshAsset(
		TEXT("/Game/TerraScale/Specimens/Terrain/SM_Sandbox_SphericalDeck"),
		TEXT("SM_Sandbox_SphericalDeck"),
		TerrainBiomeMat,
		GisDem,
		true);

	UStaticMesh* WetlandWaterMesh = BuildOrUpdateWetlandWaterSurfaceAsset(WaterDropletMat);
	return (WS01TerrainMesh != nullptr) && (SandboxTerrainMesh != nullptr) && (WetlandWaterMesh != nullptr);
#else
	return false;
#endif
}

bool UTerraEditorPipelineLibrary::BuildVerticalSliceAndDevSandboxMaps()
{
#if WITH_EDITOR
	using namespace TerraEditorInternal;

	const TArray<FLocalManifestSpecimen> Specimens = LoadImportedManifestSpecimens();
	TMap<FString, UStaticMesh*> MeshByCode;
	TMap<FString, FLocalManifestSpecimen> SpecByCode;

	for (const FLocalManifestSpecimen& Spec : Specimens)
	{
		if (!Spec.ImportedAssetPath.IsEmpty() && UEditorAssetLibrary::DoesAssetExist(Spec.ImportedAssetPath))
		{
			if (UStaticMesh* LoadedMesh = Cast<UStaticMesh>(UEditorAssetLibrary::LoadAsset(Spec.ImportedAssetPath)))
			{
				MeshByCode.Add(Spec.Code, LoadedMesh);
				SpecByCode.Add(Spec.Code, Spec);
			}
		}
	}

	if (MeshByCode.Num() < 15)
	{
		UE_LOG(LogTerraEditorPipeline, Error, TEXT("Expected >= 15 imported real-scan specimen meshes, found %d."), MeshByCode.Num());
		return false;
	}

	FGisHeightSampler GisDem;
	GisDem.LoadFromSavedTerrain();

	UMaterialInterface* TerrainBiomeMat = Cast<UMaterialInterface>(
		UEditorAssetLibrary::LoadAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_SphericalBiomeCrust")));
	UMaterialInterface* WaterDropletMat = Cast<UMaterialInterface>(
		UEditorAssetLibrary::LoadAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_WaterDroplet")));
	UStaticMesh* EngineSphereForWaterMeniscus = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));

	UStaticMesh* WS01TerrainMesh = BuildOrUpdateSphericalTerrainMeshAsset(
		TEXT("/Game/TerraScale/Specimens/Terrain/SM_WS01_SphericalTerrainCrust"),
		TEXT("SM_WS01_SphericalTerrainCrust"),
		TerrainBiomeMat,
		GisDem,
		false);

	UStaticMesh* SandboxTerrainMesh = BuildOrUpdateSphericalTerrainMeshAsset(
		TEXT("/Game/TerraScale/Specimens/Terrain/SM_Sandbox_SphericalDeck"),
		TEXT("SM_Sandbox_SphericalDeck"),
		TerrainBiomeMat,
		GisDem,
		true);

	UStaticMesh* WetlandWaterMesh = BuildOrUpdateWetlandWaterSurfaceAsset(WaterDropletMat);

	auto ConfigureDocumentaryLightingAndPostProcess = [](UWorld* World)
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(
			ADirectionalLight::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 0.0, 1200.0),
			FRotator(-42.0f, 48.0f, 0.0f),
			SpawnParams);
		if (Sun && Sun->GetLightComponent())
		{
			Sun->SetActorLabel(TEXT("Terra_DocumentarySunLight"));
			Sun->GetLightComponent()->SetMobility(EComponentMobility::Movable);
			Sun->GetLightComponent()->SetIntensity(5.6f);
			Sun->GetLightComponent()->SetLightColor(FLinearColor(1.0f, 0.96f, 0.89f));
			Sun->GetLightComponent()->SetVolumetricScatteringIntensity(1.15f);
			Sun->GetLightComponent()->SetTransmission(true);
			if (UDirectionalLightComponent* DirComp = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
			{
				DirComp->SetAtmosphereSunLight(true);
				DirComp->SetEnableLightShaftOcclusion(true);
				DirComp->SetLightSourceAngle(0.65f);
			}
		}

		AActor* SkyAtmosHost = World->SpawnActor<AActor>(
			AActor::StaticClass(),
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			SpawnParams);
		if (SkyAtmosHost)
		{
			SkyAtmosHost->SetActorLabel(TEXT("Terra_SmallEarthAtmosphere"));
			USkyAtmosphereComponent* SkyAtmos = NewObject<USkyAtmosphereComponent>(SkyAtmosHost, TEXT("SkyAtmosphere"));
			SkyAtmos->TransformMode = ESkyAtmosphereTransformMode::PlanetCenterAtComponentTransform;
			SkyAtmos->BottomRadius = 10.0f;
			SkyAtmosHost->SetRootComponent(SkyAtmos);
			SkyAtmos->RegisterComponent();

			UVolumetricCloudComponent* Clouds = NewObject<UVolumetricCloudComponent>(SkyAtmosHost, TEXT("VolumetricClouds"));
			Clouds->SetupAttachment(SkyAtmos);
			Clouds->LayerBottomAltitude = 1.8f;
			Clouds->LayerHeight = 2.4f;
			Clouds->RegisterComponent();
		}

		ASkyLight* Sky = World->SpawnActor<ASkyLight>(
			ASkyLight::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 0.0, 800.0),
			FRotator::ZeroRotator,
			SpawnParams);
		if (Sky && Sky->GetLightComponent())
		{
			Sky->SetActorLabel(TEXT("Terra_DocumentarySkyLight"));
			Sky->GetLightComponent()->SetMobility(EComponentMobility::Movable);
			Sky->GetLightComponent()->SetRealTimeCapture(true);
			Sky->GetLightComponent()->bRealTimeCapture = true;
			Sky->GetLightComponent()->SetIntensity(2.85f);
			Sky->GetLightComponent()->bLowerHemisphereIsBlack = false;
			Sky->GetLightComponent()->LowerHemisphereColor = FLinearColor(0.11f, 0.17f, 0.09f);
			Sky->GetLightComponent()->SetVolumetricScatteringIntensity(0.85f);
			Sky->GetLightComponent()->MarkRenderStateDirty();
			Sky->GetLightComponent()->RecaptureSky();
		}

		AExponentialHeightFog* Fog = World->SpawnActor<AExponentialHeightFog>(
			AExponentialHeightFog::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 0.0, -60.0),
			FRotator::ZeroRotator,
			SpawnParams);
		if (Fog && Fog->GetComponent())
		{
			Fog->SetActorLabel(TEXT("Terra_VolumetricForestMist"));
			UExponentialHeightFogComponent* FogComp = Fog->GetComponent();
			FogComp->SetFogDensity(0.0075f);
			FogComp->SetFogHeightFalloff(0.18f);
			FogComp->SetFogInscatteringColor(FLinearColor(0.28f, 0.40f, 0.34f));
			FogComp->SetDirectionalInscatteringColor(FLinearColor(0.96f, 0.82f, 0.56f));
			FogComp->SetDirectionalInscatteringExponent(8.0f);
			FogComp->SetFogMaxOpacity(0.52f);
			FogComp->SetFogCutoffDistance(250000.0f); // Cut off before +15 km Orbital Globe altitude
			FogComp->SetVolumetricFog(true);
			FogComp->SetVolumetricFogScatteringDistribution(0.35f);
			FogComp->SetVolumetricFogAlbedo(FColor(236, 244, 234));
			FogComp->SetVolumetricFogExtinctionScale(1.10f);
			FogComp->SetVolumetricFogDistance(6500.0f);
			FogComp->SetVolumetricFogNearFadeInDistance(35.0f);
		}

		APostProcessVolume* PPV = World->SpawnActor<APostProcessVolume>(
			APostProcessVolume::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 0.0, 100.0),
			FRotator::ZeroRotator,
			SpawnParams);
		if (PPV)
		{
			PPV->SetActorLabel(TEXT("Terra_EV100DocumentaryPostProcess"));
			PPV->bUnbound = true;
			// Note: ExtendDefaultLuminanceRange=True in DefaultEngine.ini -> Min/Max are EV100 (UE 5.9 Scene.cpp:504)
			PPV->Settings.bOverride_AutoExposureMethod = true;
			PPV->Settings.AutoExposureMethod = AEM_Histogram;
			PPV->Settings.bOverride_AutoExposureMinBrightness = true;
			PPV->Settings.AutoExposureMinBrightness = -4.5f;
			PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
			PPV->Settings.AutoExposureMaxBrightness = 14.0f;
			PPV->Settings.bOverride_AutoExposureBias = true;
			PPV->Settings.AutoExposureBias = -0.35f;
			PPV->Settings.bOverride_LocalExposureHighlightContrastScale = true;
			PPV->Settings.LocalExposureHighlightContrastScale = 0.78f;
			PPV->Settings.bOverride_LocalExposureShadowContrastScale = true;
			PPV->Settings.LocalExposureShadowContrastScale = 0.68f;
			PPV->Settings.bOverride_AutoExposureSpeedUp = true;
			PPV->Settings.AutoExposureSpeedUp = 2.8f;
			PPV->Settings.bOverride_AutoExposureSpeedDown = true;
			PPV->Settings.AutoExposureSpeedDown = 1.6f;
			PPV->Settings.bOverride_BloomIntensity = true;
			PPV->Settings.BloomIntensity = 0.22f;
			PPV->Settings.bOverride_DynamicGlobalIlluminationMethod = true;
			PPV->Settings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
			PPV->Settings.bOverride_ReflectionMethod = true;
			PPV->Settings.ReflectionMethod = EReflectionMethod::Lumen;
		}
	};

	auto SetDefaultEditorSurfaceCamera = [](UWorld* World, const FVector& CamPos, const FRotator& CamRot)
	{
		World->EditorViews.SetNum(4);
		for (int32 i = 0; i < 4; ++i)
		{
			World->EditorViews[i] = FLevelViewportInfo(CamPos, CamRot, DEFAULT_ORTHOZOOM);
			World->EditorViews[i].CamUpdated = true;
		}
	};

	auto SpawnHismCluster = [](
		UWorld* World,
		const FString& Label,
		UStaticMesh* Mesh,
		const TArray<FTransform>& Transforms,
		bool bBlocksPawnMovement = true) -> AActor*
	{
		if (!World || !Mesh || Transforms.Num() == 0)
		{
			return nullptr;
		}
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* Host = World->SpawnActor<AActor>(AActor::StaticClass(), Transforms[0].GetLocation(), FRotator::ZeroRotator, SP);
		Host->SetActorLabel(Label);
		auto* Hism = NewObject<UHierarchicalInstancedStaticMeshComponent>(Host, *FString::Printf(TEXT("HISM_%s"), *Mesh->GetName()));
		Hism->SetStaticMesh(Mesh);
		Hism->SetMobility(EComponentMobility::Static);
		Hism->SetCanEverAffectNavigation(false); // Prevent Recast NavMesh exporting 600K+ raw photogrammetry leaf triangles!
		if (bBlocksPawnMovement)
		{
			Hism->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Hism->SetCollisionResponseToAllChannels(ECR_Block);
		}
		else
		{
			// Soft herbaceous foliage (ferns, moss blades, shrubs, waterlilies): scannable via Viewfinder (ECC_Visibility)
			// without snagging player walking or falsely triggering EC-01 overhead ceiling blocks in open meadows!
			Hism->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Hism->SetCollisionResponseToAllChannels(ECR_Ignore);
			Hism->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			Hism->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
		}
		Host->SetRootComponent(Hism);
		Hism->RegisterComponent();
		for (const FTransform& T : Transforms)
		{
			Hism->AddInstance(T, true);
		}
		return Host;
	};

	auto SpawnDynamicSpecimen = [&](
		UWorld* World,
		const FString& Code,
		const FVector& WorldLoc,
		float YawDeg,
		bool bEurekaActive,
		const FString& CustomLabel) -> ATerraSpecimenActor*
	{
		UStaticMesh* Mesh = MeshByCode.FindRef(Code);
		const FLocalManifestSpecimen* Spec = SpecByCode.Find(Code);
		if (!World || !Mesh || !Spec)
		{
			return nullptr;
		}

		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ATerraSpecimenActor* Actor = World->SpawnActor<ATerraSpecimenActor>(
			ATerraSpecimenActor::StaticClass(),
			WorldLoc,
			AlignRotatorToSphereUp(WorldLoc, YawDeg),
			SP);
		if (Actor)
		{
			Actor->SetActorLabel(CustomLabel);
			Actor->SpecimenId = FName(*Spec->SpecimenId);
			Actor->Archetype = Spec->Archetype;
			Actor->bExhibitingEurekaInteraction = bEurekaActive;
			if (Spec->HostilityClass == TEXT("TERRITORIAL_DEFENSIVE") || Code == TEXT("CR_14"))
			{
				Actor->HostilityClass = ETerraHostilityClass::TERRITORIAL_DEFENSIVE;
			}
			else if (Spec->Domain == TEXT("FAUNA") && Spec->TargetExtentMeters <= 0.04)
			{
				Actor->HostilityClass = ETerraHostilityClass::MICRO_EVASIVE;
			}
			Actor->SpecimenMeshComponent->SetStaticMesh(Mesh);
		}
		return Actor;
	};

	// =========================================================================
	// MAP 1: /Game/TerraScale/Maps/L_WS01_VerticalSlice
	// Continuous GIS Spherical Terrain + Lush Multi-Scale Ecological Layering
	// =========================================================================
	{
		UWorld* World = UEditorLoadingAndSavingUtils::NewBlankMap(false);
		if (!World)
		{
			return false;
		}
		World->GetWorldSettings()->DefaultGameMode = ATerraGameMode::StaticClass();
		ConfigureDocumentaryLightingAndPostProcess(World);

		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		// 1. Watertight GIS Spherical Crust Terrain + Subterranean S-Bend Karst Cavern Vault + Wetland Water Pond
		const FVector PlanetPoleOrigin(0.0, 0.0, TerraConstants::PlanetRadiusCm);
		AStaticMeshActor* TerrainActor = nullptr;
		if (WS01TerrainMesh)
		{
			TerrainActor = World->SpawnActor<AStaticMeshActor>(
				AStaticMeshActor::StaticClass(), PlanetPoleOrigin, FRotator::ZeroRotator, SP);
			TerrainActor->SetActorLabel(TEXT("WS01_GIS_SphericalTerrainCrust_And_KarstCavern"));
			TerrainActor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Static);
			TerrainActor->GetStaticMeshComponent()->SetStaticMesh(WS01TerrainMesh);
			TerrainActor->GetStaticMeshComponent()->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			TerrainActor->GetStaticMeshComponent()->SetCollisionResponseToAllChannels(ECR_Block);
		}
		if (WetlandWaterMesh)
		{
			AStaticMeshActor* WaterActor = World->SpawnActor<AStaticMeshActor>(
				AStaticMeshActor::StaticClass(), PlanetPoleOrigin, FRotator::ZeroRotator, SP);
			WaterActor->SetActorLabel(TEXT("WS01_BM09_FreshwaterWetlandPond_IOR1333"));
			WaterActor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Static);
			WaterActor->GetStaticMeshComponent()->SetStaticMesh(WetlandWaterMesh);
			WaterActor->GetStaticMeshComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			WaterActor->GetStaticMeshComponent()->SetCastShadow(false);
		}

		// Sub-0.01 mm triangle-exact raycast grounding onto SM_WS01_SphericalTerrainCrust (eliminates facet mismatch at Notch 4 7mm!)
		auto SurfacePos = [&](double XCm, double YCm, double ExtraHeightCm = 0.0) -> FVector
		{
			if (TerrainActor)
			{
				const FVector RayStart = CrustPositionOn10KmSphere(XCm, YCm, 460.0);
				const FVector RayEnd = CrustPositionOn10KmSphere(XCm, YCm, -780.0);
				FHitResult Hit;
				FCollisionQueryParams QP(SCENE_QUERY_STAT(TerraSurfaceGround), true);
				if (TerrainActor->ActorLineTraceSingle(Hit, RayStart, RayEnd, ECC_Visibility, QP))
				{
					const FVector UpDir = Hit.ImpactPoint.GetSafeNormal();
					return Hit.ImpactPoint + UpDir * ExtraHeightCm;
				}
			}
			const double H = EvaluateWS01SurfaceAltitudeCm(XCm, YCm, GisDem, nullptr);
			return CrustPositionOn10KmSphere(XCm, YCm, H + ExtraHeightCm);
		};

		// Subterranean raycast starting BELOW the Karst Cave ceiling (-320 cm) so cave crystals & Mycena sit flush on the -520 cm floor!
		auto CaveFloorPos = [&](double XCm, double YCm, double ExtraHeightCm = 0.0) -> FVector
		{
			if (TerrainActor)
			{
				const FVector RayStart = CrustPositionOn10KmSphere(XCm, YCm, -325.0);
				const FVector RayEnd = CrustPositionOn10KmSphere(XCm, YCm, -780.0);
				FHitResult Hit;
				FCollisionQueryParams QP(SCENE_QUERY_STAT(TerraCaveFloorGround), true);
				if (TerrainActor->ActorLineTraceSingle(Hit, RayStart, RayEnd, ECC_Visibility, QP))
				{
					const FVector UpDir = Hit.ImpactPoint.GetSafeNormal();
					return Hit.ImpactPoint + UpDir * ExtraHeightCm;
				}
			}
			const double H = EvaluateWS01SurfaceAltitudeCm(XCm, YCm, GisDem, nullptr);
			return CrustPositionOn10KmSphere(XCm, YCm, H + ExtraHeightCm);
		};

		UStaticMesh* BasaltMesh = MeshByCode.FindRef(TEXT("RK_01"));       // 183 cm 4K boulder
		UStaticMesh* MossRockMesh = MeshByCode.FindRef(TEXT("RK_02"));     // 300 cm 4K mossy boulder (centered single hero)
		UStaticMesh* KarstCliffMesh = MeshByCode.FindRef(TEXT("RK_03"));   // 495 cm 4K karst cliff wall
		UStaticMesh* OakStumpMesh = MeshByCode.FindRef(TEXT("FL_04"));     // 159 cm 4K oak stump
		UStaticMesh* BarkMesh = MeshByCode.FindRef(TEXT("FL_03"));         // 46.5 cm 4K curved bark arch
		UStaticMesh* FernMesh = MeshByCode.FindRef(TEXT("FL_02"));         // 99 cm 4K alpha-masked fern rosette
		UStaticMesh* MossCarpetMesh = MeshByCode.FindRef(TEXT("FL_01"));   // 8.8 cm 4K 42-stem circular moss cushion
		UStaticMesh* ShrubMesh = MeshByCode.FindRef(TEXT("FL_06"));        // 169 cm 4K alpha-masked woodland shrub
		UStaticMesh* CanopyTreeMesh = MeshByCode.FindRef(TEXT("TR_01"));   // 421 cm (3.41m tall) 1.76M-tri 4K broadleaf canopy tree
		UStaticMesh* PineTreeMesh = MeshByCode.FindRef(TEXT("TR_02"));     // 130 cm 145K-vert 4K red pine
		UStaticMesh* RootArchMesh = MeshByCode.FindRef(TEXT("TR_03"));     // 412 cm 225K-tri 4K gnarled root archway
		UStaticMesh* FallenLogMesh = MeshByCode.FindRef(TEXT("TR_04"));    // 405 cm 155K-tri 4K mossy fallen birch trunk
		UStaticMesh* StalactiteMesh = MeshByCode.FindRef(TEXT("MN_04"));
		UStaticMesh* CalciteMesh = MeshByCode.FindRef(TEXT("MN_01"));
		UStaticMesh* QuartzMesh = MeshByCode.FindRef(TEXT("MN_02"));
		UStaticMesh* MycenaMesh = MeshByCode.FindRef(TEXT("FG_01"));
		UStaticMesh* WaterlilyMesh = MeshByCode.FindRef(TEXT("FL_05"));    // 60 cm 4K alpha-masked waterlily rosette

		FRandomStream Rng(20260230);
		TArray<FTransform> CanopyTreeTfs, PineTfs, RootArchTfs, FallenLogTfs, ShrubTfs;
		TArray<FTransform> StumpTfs, FernTfs, MossTfs, BarkTfs, BasaltOutcropTfs, KarstCliffTfs, MossStoneTfs, StalactiteFormationTfs;

		// 2A. Towering Multi-Story Forest Canopy (TR_01 Broadleaf Oaks 5.2m~8.4m + TR_02 Pines 1.8m~3.8m + FL_06 Shrubs)
		const TArray<FVector2D> HeroCanopyTrees = {
			FVector2D(-290.0, -80.0),  FVector2D(310.0, -60.0),
			FVector2D(-260.0, 185.0),  FVector2D(320.0, 220.0),
			FVector2D(-310.0, 440.0),  FVector2D(295.0, 460.0),
			FVector2D(-560.0, -280.0), FVector2D(540.0, -260.0),
			FVector2D(-620.0, 40.0),   FVector2D(610.0, 80.0),
			FVector2D(-580.0, 340.0),  FVector2D(590.0, 360.0),
			FVector2D(-480.0, 620.0),  FVector2D(490.0, 610.0),
			FVector2D(-880.0, -140.0), FVector2D(890.0, -110.0),
			FVector2D(-920.0, 220.0),  FVector2D(910.0, 250.0),
			FVector2D(-860.0, 540.0),  FVector2D(870.0, 560.0),
			FVector2D(-380.0, -520.0), FVector2D(410.0, -540.0),
			// Waterside Canopy Grove around BM_09 Freshwater Wetland Pond
			FVector2D(-820.0, 2650.0), FVector2D(840.0, 2680.0),
			FVector2D(-960.0, 3150.0), FVector2D(950.0, 3180.0),
			FVector2D(-720.0, 3680.0), FVector2D(740.0, 3660.0),
			FVector2D(-180.0, 3890.0), FVector2D(260.0, 3860.0)
		};
		for (int32 t = 0; t < HeroCanopyTrees.Num(); ++t)
		{
			const FVector2D& TP = HeroCanopyTrees[t];
			const FVector TreeLoc = SurfacePos(TP.X, TP.Y, -6.0);
			const double ScXY = Rng.FRandRange(1.18f, 1.72f);
			const double ScZ = ScXY * Rng.FRandRange(1.02f, 1.15f); // 5.6m ~ 8.8m tall lush emerald forest canopy!
			CanopyTreeTfs.Add(FTransform(AlignRotatorToSphereUp(TreeLoc, Rng.FRandRange(0.0f, 360.0f)), TreeLoc, FVector(ScXY, ScXY, ScZ)));

			// Companion understory shrubs & ferns nestled around canopy tree roots
			for (int32 u = 0; u < 3; ++u)
			{
				const double UAng = (u / 3.0) * TWO_PI + Rng.FRandRange(-0.35f, 0.35f);
				const double URad = Rng.FRandRange(95.0f, 185.0f);
				const double UX = TP.X + FMath::Cos(UAng) * URad;
				const double UY = TP.Y + FMath::Sin(UAng) * URad;
				if (FVector2D(UX - 95.0, UY - 125.0).Size() < 55.0 || FMath::Abs(UX) < 110.0)
				{
					continue;
				}
				const FVector UPos = SurfacePos(UX, UY, -4.0);
				if (u == 0)
				{
					ShrubTfs.Add(FTransform(AlignRotatorToSphereUp(UPos, Rng.FRandRange(0.0f, 360.0f)), UPos, FVector(Rng.FRandRange(0.55f, 0.98f))));
				}
				else
				{
					PineTfs.Add(FTransform(AlignRotatorToSphereUp(UPos, Rng.FRandRange(0.0f, 360.0f)), UPos, FVector(Rng.FRandRange(1.25f, 2.55f))));
				}
			}
		}

		// Gnarled Beech Root Archways (TR_03) & Fallen Mossy Nurse Logs (TR_04) framing the woodland trail
		const TArray<TPair<FVector2D, float>> RootPlacements = {
			{FVector2D(235.0, 145.0), -65.0f},   // Ancient root system behind the Micro-Dungeon glade
			{FVector2D(-245.0, 95.0), 75.0f},
			{FVector2D(-230.0, 340.0), 68.0f},
			{FVector2D(240.0, 390.0), -72.0f},
			{FVector2D(-260.0, 650.0), 45.0f},   // Draping the Karst Sinkhole rim
			{FVector2D(265.0, 660.0), -45.0f},
			{FVector2D(-640.0, 2520.0), 35.0f},
			{FVector2D(660.0, 2560.0), -35.0f}
		};
		for (const auto& RP : RootPlacements)
		{
			const FVector RLoc = SurfacePos(RP.Key.X, RP.Key.Y, -8.0);
			RootArchTfs.Add(FTransform(AlignRotatorToSphereUp(RLoc, RP.Value), RLoc, FVector(Rng.FRandRange(0.75f, 1.08f))));
		}

		const TArray<TPair<FVector2D, float>> FallenLogPlacements = {
			{FVector2D(-310.0, -180.0), 32.0f},
			{FVector2D(335.0, 45.0), -24.0f},
			{FVector2D(-340.0, 265.0), 18.0f},
			{FVector2D(360.0, 510.0), -38.0f},
			{FVector2D(-420.0, -390.0), 52.0f},
			{FVector2D(440.0, -350.0), -48.0f},
			{FVector2D(-760.0, 2890.0), 78.0f},
			{FVector2D(780.0, 3380.0), -82.0f}
		};
		for (const auto& LP : FallenLogPlacements)
		{
			const FVector LLoc = SurfacePos(LP.Key.X, LP.Key.Y, -14.0);
			FallenLogTfs.Add(FTransform(AlignRotatorToSphereUp(LLoc, LP.Value), LLoc, FVector(Rng.FRandRange(0.72f, 1.05f))));
		}

		// 2B. Authentic 1:1 Ancient Oak Stumps (FL_04 = 159 cm at 1.0x — NO artificial vertical stretching!)
		struct FStumpPlacement { FVector2D Pos; double ScaleXY; double ScaleZ; };
		const TArray<FStumpPlacement> HeroStumps = {
			{FVector2D(-175.0, 20.0), 0.92, 0.98},   {FVector2D(195.0, -25.0), 0.82, 0.88},
			{FVector2D(-215.0, 240.0), 0.88, 0.95},  {FVector2D(225.0, 295.0), 0.95, 1.02},
			{FVector2D(-195.0, 490.0), 0.78, 0.85},  {FVector2D(210.0, 510.0), 0.85, 0.92},
			{FVector2D(-440.0, -90.0), 1.05, 1.10},  {FVector2D(430.0, -120.0), 1.00, 1.05},
			{FVector2D(-320.0, -390.0), 0.90, 0.95}, {FVector2D(340.0, -410.0), 0.92, 0.96},
			{FVector2D(168.0, 182.0), 0.68, 0.74}    // Mossy Oak Stump near the Micro-Dungeon without overlapping it!
		};
		for (int32 i = 0; i < HeroStumps.Num(); ++i)
		{
			const FStumpPlacement& HS = HeroStumps[i];
			const FVector P = SurfacePos(HS.Pos.X, HS.Pos.Y, -9.0);
			StumpTfs.Add(FTransform(AlignRotatorToSphereUp(P, Rng.FRandRange(0.0f, 360.0f)), P, FVector(HS.ScaleXY, HS.ScaleXY, HS.ScaleZ)));

			// Lush 1:1 woodland fern & moss collar around every stump!
			for (int32 k = 0; k < 8; ++k)
			{
				const double Ang = (k / 8.0) * TWO_PI + Rng.FRandRange(-0.22f, 0.22f);
				const double Rad = 68.0 * HS.ScaleXY + Rng.FRandRange(10.0f, 52.0f);
				const double FX = HS.Pos.X + FMath::Cos(Ang) * Rad;
				const double FY = HS.Pos.Y + FMath::Sin(Ang) * Rad;
				if (FVector2D(FX - 95.0, FY - 125.0).Size() < 42.0)
				{
					continue; // Keep Micro-Dungeon clearing unobstructed
				}
				const FVector FP = SurfacePos(FX, FY, -1.5);
				FernTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(Rng.FRandRange(0.52f, 0.98f))));
				MossTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(Rng.FRandRange(1.8f, 3.6f))));
				if (k % 3 == 0)
				{
					BarkTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(Rng.FRandRange(0.65f, 1.15f))));
				}
			}
		}

		// True-scale 4K alpha-cutout woodland ferns (FL_02 = 99 cm at 1.0x -> 0.45..1.08x) & moss cushions across BM_01
		for (int32 i = 0; i < 250; ++i)
		{
			const double FX = Rng.FRandRange(-1350.0f, 1350.0f);
			const double FY = Rng.FRandRange(-920.0f, 620.0f);
			const double TrailCenterX = 35.0 * FMath::Sin(FY * 0.008);
			if (FVector2D(FX, FY + 240.0).Size() < 88.0 || FMath::Abs(FX - TrailCenterX) < 76.0 || FVector2D(FX - 95.0, FY - 125.0).Size() < 44.0)
			{
				continue;
			}
			const FVector FP = SurfacePos(FX, FY, -1.5);
			const double FS = (FMath::Abs(FX - TrailCenterX) < 155.0) ? Rng.FRandRange(0.42f, 0.72f) : Rng.FRandRange(0.62f, 1.08f);
			FernTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(FS)));
			if (i % 9 == 0 && FMath::Abs(FX - TrailCenterX) > 190.0)
			{
				ShrubTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(Rng.FRandRange(0.48f, 0.90f))));
			}
		}

		for (int32 i = 0; i < 340; ++i)
		{
			const double MX = Rng.FRandRange(-1250.0f, 1250.0f);
			const double MY = Rng.FRandRange(-850.0f, 640.0f);
			if (FVector2D(MX - 95.0, MY - 125.0).Size() < 34.0)
			{
				continue;
			}
			const FVector MP = SurfacePos(MX, MY, -0.25);
			MossTfs.Add(FTransform(AlignRotatorToSphereUp(MP, Rng.FRandRange(0.0f, 360.0f)), MP, FVector(Rng.FRandRange(1.8f, 4.2f))));
		}

		// 4K Karst Cliff Escarpments (RK_03 = 4.95m) & Natural Forest Boulders (RK_01 = 1.83m) framing valley walls & Sinkhole Portal Arch
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			for (int32 c = 0; c < 10; ++c)
			{
				const double CX = Side * Rng.FRandRange(1020.0f, 1520.0f);
				const double CY = -620.0 + c * 155.0 + Rng.FRandRange(-35.0f, 35.0f);
				const FVector CP = SurfacePos(CX, CY, -34.0);
				KarstCliffTfs.Add(FTransform(
					AlignRotatorToSphereUp(CP, (Side < 0 ? 90.0f : -90.0f) + Rng.FRandRange(-14.0f, 14.0f)),
					CP,
					FVector(Rng.FRandRange(0.90f, 1.35f))));
			}
			for (int32 r = 0; r < 14; ++r)
			{
				const double RX = Side * Rng.FRandRange(420.0f, 920.0f);
				const double RY = -580.0 + r * 110.0 + Rng.FRandRange(-30.0f, 30.0f);
				const FVector RP = SurfacePos(RX, RY, -16.0);
				BasaltOutcropTfs.Add(FTransform(
					AlignRotatorToSphereUp(RP, Rng.FRandRange(0.0f, 360.0f)),
					RP,
					FVector(Rng.FRandRange(0.65f, 1.35f))));
			}
			// Dramatic 4K Karst Limestone Cliff Pillars framing the Sinkhole Portal Throat (Y = 780..910)
			const FVector PortalCliffP = SurfacePos(Side * 410.0, 820.0, -35.0);
			KarstCliffTfs.Add(FTransform(AlignRotatorToSphereUp(PortalCliffP, Side < 0 ? 55.0f : -55.0f), PortalCliffP, FVector(1.05, 1.05, 1.20)));
			const FVector PortalBoulderP = SurfacePos(Side * 250.0, 760.0, -22.0);
			MossStoneTfs.Add(FTransform(AlignRotatorToSphereUp(PortalBoulderP, Side * 35.0f), PortalBoulderP, FVector(0.75, 0.75, 0.85)));
		}

		// Landmark Covered Bark-Tunnel Micro-Dungeon at (X = +95, Y = +125 cm) right off the trail:
		// Centered 4K Bark Arch (`FL_03`: 46.5 x 20.4 x 8.8 cm, bottom z_min = -3.69 cm -> placed at +3.55 cm with ScaleZ=0.32 gives exact 2.37 cm ceiling clearance!)
		const FVector MDFloor = SurfacePos(95.0, 125.0, 0.0);
		const FVector MDRoof = SurfacePos(95.0, 124.5, 3.55);
		const FVector MDLeftWall = SurfacePos(79.0, 124.5, 0.8);
		const FVector MDRightWall = SurfacePos(111.0, 124.5, 0.8);
		BarkTfs.Add(FTransform(AlignRotatorToSphereUp(MDRoof, 0.0f), MDRoof, FVector(1.65, 1.65, 0.32)));
		BarkTfs.Add(FTransform(AlignRotatorToSphereUp(MDLeftWall, 6.0f), MDLeftWall, FVector(0.55, 1.35, 0.55)));
		BarkTfs.Add(FTransform(AlignRotatorToSphereUp(MDRightWall, -6.0f), MDRightWall, FVector(0.55, 1.35, 0.55)));

		for (int32 mx = -3; mx <= 3; ++mx)
		{
			for (int32 my = -3; my <= 3; ++my)
			{
				const double OffX = 95.0 + mx * 3.8;
				const double OffY = 125.0 + my * 3.8;
				// Leave central micro-glade open so the 8.5mm Ant, Symbiont, Beetle & 6mm Dewdrop are crystal clear!
				if (FVector2D(OffX - 94.7, OffY - 124.2).Size() < 5.0)
				{
					continue;
				}
				const FVector TinyMossP = SurfacePos(OffX, OffY, -0.05);
				MossTfs.Add(FTransform(AlignRotatorToSphereUp(TinyMossP, (mx * 41 + my * 73) % 360), TinyMossP, FVector(0.62)));
			}
		}

		ATerraMicroDungeonCeilingVolume* MicroDungeon = World->SpawnActor<ATerraMicroDungeonCeilingVolume>(
			ATerraMicroDungeonCeilingVolume::StaticClass(),
			SurfacePos(95.0, 125.0, 1.2),
			AlignRotatorToSphereUp(MDFloor, 0.0f),
			SP);
		if (MicroDungeon)
		{
			MicroDungeon->SetActorLabel(TEXT("WS01_BM01_BarkCrevice_MicroDungeonCeiling"));
			MicroDungeon->InteriorClearanceHeightCm = 2.4f;
			// Soft dappled macro-crevice bounce light (Laowa 24mm Probe natural fill inside the shaded 2.37cm bark tunnel)
			auto* MicroFill = NewObject<UPointLightComponent>(MicroDungeon, TEXT("MicroCreviceBounceFill"));
			MicroFill->SetupAttachment(MicroDungeon->GetRootComponent());
			MicroFill->SetRelativeLocation(FVector(0.0f, -1.5f, 0.6f));
			MicroFill->SetLightColor(FLinearColor(0.86f, 0.96f, 0.74f));
			MicroFill->SetIntensity(14.0f);
			MicroFill->SetAttenuationRadius(34.0f);
			MicroFill->SetCastShadows(false);
			MicroFill->RegisterComponent();
		}

		SpawnDynamicSpecimen(World, TEXT("CR_03"), SurfacePos(93.9, 124.3, 0.02), -45.0f, true, TEXT("WS01_BM01_Eureka_CarpenterAnt_CR03"));
		SpawnDynamicSpecimen(World, TEXT("CR_02"), SurfacePos(94.9, 124.8, 0.02), -125.0f, true, TEXT("WS01_BM01_Eureka_HoneydewSymbiont_CR02"));
		SpawnDynamicSpecimen(World, TEXT("CR_14"), SurfacePos(96.1, 125.3, 0.02), -145.0f, false, TEXT("WS01_BM01_Territorial_Beetle_CR14"));

		// Forest Moss Dew Droplets (6.0 mm): 1 inside the Micro-Dungeon + 2 glistening right along the Spawn Trail so
		// players shrinking to Notch 4 (`4` key) right after spawn can immediately test Weber bounce (e=0.65) & Shift diving!
		if (EngineSphereForWaterMeniscus)
		{
			const TArray<TPair<FVector2D, FString>> ForestDewSpots = {
				{FVector2D(94.4, 123.7), TEXT("WS01_BM01_MossDewDroplet_6mm")},
				{FVector2D(6.0, -145.0), TEXT("WS01_BM01_SpawnTrailDewDroplet_6mm_0")},
				{FVector2D(-8.0, -85.0), TEXT("WS01_BM01_SpawnTrailDewDroplet_6mm_1")}
			};
			for (const auto& DewSpot : ForestDewSpots)
			{
				const FVector DewBase = SurfacePos(DewSpot.Key.X, DewSpot.Key.Y, 0.30);
				ATerraWaterDropletActor* MossDew = World->SpawnActor<ATerraWaterDropletActor>(
					ATerraWaterDropletActor::StaticClass(),
					DewBase,
					AlignRotatorToSphereUp(DewBase, 0.0f),
					SP);
				if (MossDew)
				{
					MossDew->SetActorLabel(DewSpot.Value);
					MossDew->DropletDiameterMm = 6.0f;
					MossDew->FallDistanceCm = 0.02f;
					MossDew->DropletMeshComponent->SetStaticMesh(EngineSphereForWaterMeniscus);
					MossDew->DropletMeshComponent->SetRelativeScale3D(FVector(0.006));
					if (WaterDropletMat)
					{
						MossDew->DropletMeshComponent->SetMaterial(0, WaterDropletMat);
					}
				}
			}
		}

		// Swallowtail Butterfly Swarm fluttering over the sunlit fern glade ahead of PlayerStart
		ATerraButterflySwarmActor* Swarm = World->SpawnActor<ATerraButterflySwarmActor>(
			ATerraButterflySwarmActor::StaticClass(),
			SurfacePos(-20.0, 180.0, 155.0),
			AlignRotatorToSphereUp(SurfacePos(-20.0, 180.0, 155.0), 0.0f),
			SP);
		if (Swarm)
		{
			Swarm->SetActorLabel(TEXT("WS01_BM01_SwallowtailSwarm_CR01"));
			if (UStaticMesh* ButterflyMesh = MeshByCode.FindRef(TEXT("CR_01")))
			{
				Swarm->SwarmHismComponent->SetStaticMesh(ButterflyMesh);
				Swarm->PopulateSwarmInstances(64);
			}
		}

		// 3. BM_07 Enclosed S-Bend Subterranean Karst Cavern (Y = +980 .. +2,100 cm, Grotto Center X = +320 cm, Floor Alt ~ -520 cm)
		const FVector GrottoCenter = CrustPositionOn10KmSphere(EvaluateKarstCaveCenterXCm(1530.0), 1530.0, -340.0);
		ATerraKarstCaveZoneVolume* CaveZone = World->SpawnActor<ATerraKarstCaveZoneVolume>(
			ATerraKarstCaveZoneVolume::StaticClass(),
			GrottoCenter,
			AlignRotatorToSphereUp(GrottoCenter, 0.0f),
			SP);
		if (CaveZone)
		{
			CaveZone->SetActorLabel(TEXT("WS01_BM07_KarstCave_LumenOcclusionAndDarkAdaptation"));
		}

		TArray<FTransform> CalciteTfs, QuartzTfs, MycenaClusterTfs;
		for (int32 SIdx = 0; SIdx < 24; ++SIdx)
		{
			const double SY = 1040.0 + (SIdx / 3) * 135.0 + Rng.FRandRange(-20.0f, 20.0f);
			const double CaveCenterX = EvaluateKarstCaveCenterXCm(SY);
			const double LocalX = -210.0 + (SIdx % 3) * 210.0 + Rng.FRandRange(-45.0f, 45.0f);
			const double SX = CaveCenterX + LocalX;
			const double SafeArchCos = FMath::Max(0.0, FMath::Cos(FMath::Clamp(LocalX / 580.0, -1.0, 1.0) * HALF_PI));
			const double CeilAlt = FMath::Lerp(-545.0, -185.0, FMath::Pow(SafeArchCos, 0.58)) - 6.0;
			const FVector StalPos = CrustPositionOn10KmSphere(SX, SY, CeilAlt);

			// Dramatic giant cathedral stalactite pillars & ceiling clusters (HISM) + scannable 1:1 Socket_DripTip stalactite actors!
			if (StalactiteMesh)
			{
				const double GiantScale = Rng.FRandRange(2.8f, 5.4f);
				StalactiteFormationTfs.Add(FTransform(
					AlignRotatorToSphereUp(StalPos, Rng.FRandRange(0.0f, 360.0f)),
					StalPos,
					FVector(GiantScale * 0.85, GiantScale * 0.85, GiantScale * 1.25)));

				// Matching inverted floor stalagmites along the cavern walls
				if (FMath::Abs(LocalX) > 120.0)
				{
					const FVector StagPos = CaveFloorPos(SX + LocalX * 0.22, SY, -4.0);
					const FRotator UpsideDownRot = (FQuat(AlignRotatorToSphereUp(StagPos, SIdx * 43.0f)) * FQuat(FVector::RightVector, PI)).Rotator();
					StalactiteFormationTfs.Add(FTransform(UpsideDownRot, StagPos, FVector(GiantScale * 0.9, GiantScale * 0.9, GiantScale * 0.95)));
				}

				if (SIdx < 10)
				{
					AStaticMeshActor* StalActor = World->SpawnActor<AStaticMeshActor>(
						AStaticMeshActor::StaticClass(),
						StalPos,
						AlignRotatorToSphereUp(StalPos, SIdx * 57.0f),
						SP);
					if (StalActor && StalActor->GetStaticMeshComponent())
					{
						StalActor->SetActorLabel(FString::Printf(TEXT("WS01_BM07_KarstStalactite_MN04_%d"), SIdx));
						StalActor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Static);
						StalActor->GetStaticMeshComponent()->SetStaticMesh(StalactiteMesh);
						StalActor->SetActorScale3D(FVector(1.0)); // Exact 1:1 38 cm stalactite preserving canonical Socket_DripTip

						if (SIdx < 6 && EngineSphereForWaterMeniscus)
						{
							const FVector DripWorld = StalActor->GetStaticMeshComponent()->DoesSocketExist(TEXT("Socket_DripTip"))
								? StalActor->GetStaticMeshComponent()->GetSocketLocation(TEXT("Socket_DripTip"))
								: StalPos;
							const FVector FloorBelow = CaveFloorPos(SX, SY, 0.0);
							ATerraWaterDropletActor* Droplet = World->SpawnActor<ATerraWaterDropletActor>(
								ATerraWaterDropletActor::StaticClass(),
								DripWorld,
								AlignRotatorToSphereUp(DripWorld, 0.0f),
								SP);
							if (Droplet)
							{
								Droplet->SetActorLabel(FString::Printf(TEXT("WS01_BM07_PH301_WaterDroplet_%d"), SIdx));
								Droplet->DropletDiameterMm = 6.0f;
								Droplet->FallDistanceCm = FMath::Max(30.0f, static_cast<float>((DripWorld - FloorBelow).Size()));
								Droplet->DropletMeshComponent->SetStaticMesh(EngineSphereForWaterMeniscus);
								Droplet->DropletMeshComponent->SetRelativeScale3D(FVector(0.006));
								if (WaterDropletMat)
								{
									Droplet->DropletMeshComponent->SetMaterial(0, WaterDropletMat);
								}
							}
						}
					}
				}
			}

			// Multi-scale Refractive Calcite & Quartz Crystal Druses + Bioluminescent Mycena chlorophos Colonies on the Cave Floor!
			for (int32 c = 0; c < 6; ++c)
			{
				const double CX = CaveCenterX + Rng.FRandRange(-290.0f, 290.0f);
				const double CY = SY + Rng.FRandRange(-65.0f, 65.0f);
				const FVector CPos = CaveFloorPos(CX, CY, -1.0);
				// Mix large dramatic cavern crystal druses (5x..11x = 50..105 cm) along walls with 1:1 (9.5 cm) floor specimens!
				const double CScale = (FMath::Abs(CX - CaveCenterX) > 135.0) ? Rng.FRandRange(5.5f, 11.5f) : Rng.FRandRange(1.0f, 3.2f);
				CalciteTfs.Add(FTransform(AlignRotatorToSphereUp(CPos, Rng.FRandRange(0.0f, 360.0f)), CPos, FVector(CScale)));

				if (QuartzMesh)
				{
					const FVector QPos = CaveFloorPos(CX + 22.0, CY - 16.0, -1.0);
					const double QScale = (FMath::Abs(CX - CaveCenterX) > 135.0) ? Rng.FRandRange(6.0f, 13.0f) : Rng.FRandRange(1.0f, 3.8f);
					QuartzTfs.Add(FTransform(AlignRotatorToSphereUp(QPos, Rng.FRandRange(0.0f, 360.0f)), QPos, FVector(QScale)));
				}
				if (MycenaMesh)
				{
					const FVector FPos = CaveFloorPos(CX - 12.0, CY + 12.0, -0.2);
					const double MScale = (c % 2 == 0) ? Rng.FRandRange(1.0f, 2.2f) : Rng.FRandRange(3.8f, 7.5f);
					MycenaClusterTfs.Add(FTransform(AlignRotatorToSphereUp(FPos, Rng.FRandRange(0.0f, 360.0f)), FPos, FVector(MScale)));
				}
			}

			// Interactive Eureka Mycena Actor + distributed 525nm cyan-green cave Lumen bounce light
			if (MycenaMesh && (SIdx % 3 == 0))
			{
				ATerraSpecimenActor* BiolumHero = SpawnDynamicSpecimen(
					World,
					TEXT("FG_01"),
					CaveFloorPos(SX + 10.0, SY - 8.0, 0.1),
					SIdx * 45.0f,
					true,
					FString::Printf(TEXT("WS01_BM07_BiolumMycena_FG01_%d"), SIdx));
				if (BiolumHero)
				{
					auto* Glow = NewObject<UPointLightComponent>(BiolumHero, TEXT("Luciferin525nmLight"));
					Glow->SetupAttachment(BiolumHero->GetRootComponent());
					Glow->SetRelativeLocation(FVector(0.0f, 0.0f, 42.0f));
					Glow->SetLightColor(FLinearColor(0.06f, 0.98f, 0.68f));
					Glow->SetIntensity(3600.0f);
					Glow->SetAttenuationRadius(680.0f);
					Glow->RegisterComponent();
				}
			}
		}

		// 4. BM_09 Upwelling Freshwater Waterlily Wetland (Y = +2,350 .. +4,050 cm, Water Surface Alt = -122 cm)
		TArray<FTransform> WaterlilyTfs;
		for (int32 WIdx = 0; WIdx < 115; ++WIdx)
		{
			const double Ang = WIdx * 2.39996; // Golden-angle natural phyllotaxis across the spring pond!
			const double Rad = 55.0 + FMath::Sqrt(static_cast<double>(WIdx) / 115.0) * 690.0;
			const double WX = FMath::Cos(Ang) * Rad;
			const double WY = 3100.0 + FMath::Sin(Ang) * Rad;
			// True-scale 4K alpha-masked floating waterlily rosettes (FL_05 = 60 cm at 1.0x -> 38~72 cm lush floating rosettes above -122 cm water!)
			const FVector PadPos = CrustPositionOn10KmSphere(WX, WY, -120.7);
			const double PadScale = (WIdx % 5 == 0) ? 0.68 : Rng.FRandRange(0.65f, 1.18f);
			WaterlilyTfs.Add(FTransform(
				AlignRotatorToSphereUp(PadPos, Rng.FRandRange(0.0f, 360.0f)),
				PadPos,
				FVector(PadScale, PadScale, PadScale * 0.44)));
		}

		// Grounded Single-Hero 4K Mossy Wetland Boulders (RK_02 = 300 cm at 1.0x -> 0.35..0.78x sunk firmly into shoreline & pond bed!)
		for (int32 s = 0; s < 44; ++s)
		{
			const double Ang = (s / 44.0) * TWO_PI;
			const double Rad = (s % 6 == 0) ? Rng.FRandRange(240.0f, 480.0f) : Rng.FRandRange(640.0f, 1040.0f);
			const double SX = FMath::Cos(Ang) * Rad;
			const double SY = 3100.0 + FMath::Sin(Ang) * Rad;
			const FVector SPt = SurfacePos(SX, SY, -22.0);
			const double BScale = (Rad < 560.0) ? Rng.FRandRange(0.45f, 0.78f) : Rng.FRandRange(0.35f, 0.72f);
			MossStoneTfs.Add(FTransform(AlignRotatorToSphereUp(SPt, Rng.FRandRange(0.0f, 360.0f)), SPt, FVector(BScale, BScale, BScale * 0.92)));

			if (Rad >= 620.0)
			{
				const FVector ShorePos = SurfacePos(SX * 1.05, 3100.0 + (SY - 3100.0) * 1.05, -1.5);
				FernTfs.Add(FTransform(AlignRotatorToSphereUp(ShorePos, Rng.FRandRange(0.0f, 360.0f)), ShorePos, FVector(Rng.FRandRange(0.55f, 1.05f))));
				MossTfs.Add(FTransform(AlignRotatorToSphereUp(ShorePos, Rng.FRandRange(0.0f, 360.0f)), ShorePos, FVector(Rng.FRandRange(2.0f, 4.2f))));
				if (s % 4 == 0)
				{
					const FVector ShrubShorePos = SurfacePos(SX * 1.12, 3100.0 + (SY - 3100.0) * 1.12, -4.0);
					ShrubTfs.Add(FTransform(AlignRotatorToSphereUp(ShrubShorePos, s * 41.0f), ShrubShorePos, FVector(Rng.FRandRange(0.52f, 0.95f))));
				}
				if (s % 5 == 0)
				{
					const FVector PineBankPos = SurfacePos(SX * 1.18, 3100.0 + (SY - 3100.0) * 1.18, -4.0);
					PineTfs.Add(FTransform(AlignRotatorToSphereUp(PineBankPos, s * 37.0f), PineBankPos, FVector(Rng.FRandRange(1.4f, 2.6f))));
				}
			}
		}

		if (CanopyTreeMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM01_CanopyBroadleafOaks_TR01_HISM"), CanopyTreeMesh, CanopyTreeTfs, true);
		}
		if (PineTreeMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM01_ForestRedPines_TR02_HISM"), PineTreeMesh, PineTfs, false);
		}
		if (RootArchMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM01_GnarledRootArches_TR03_HISM"), RootArchMesh, RootArchTfs, true);
		}
		if (FallenLogMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM01_FallenMossLogs_TR04_HISM"), FallenLogMesh, FallenLogTfs, true);
		}
		if (ShrubMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM01_WoodlandShrubs_FL06_HISM"), ShrubMesh, ShrubTfs, false);
		}
		if (KarstCliffMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_KarstCliffEscarpments_RK03_HISM"), KarstCliffMesh, KarstCliffTfs, true);
		}
		SpawnHismCluster(World, TEXT("WS01_BM01_OakStumps_HISM"), OakStumpMesh, StumpTfs, true);
		SpawnHismCluster(World, TEXT("WS01_BM01_WoodlandFerns_HISM"), FernMesh, FernTfs, false);
		SpawnHismCluster(World, TEXT("WS01_BM01_PolytrichumMoss_HISM"), MossCarpetMesh, MossTfs, false);
		SpawnHismCluster(World, TEXT("WS01_BM01_WeatheredBark_HISM"), BarkMesh, BarkTfs, true);
		SpawnHismCluster(World, TEXT("WS01_BM01_BasaltOutcrops_HISM"), BasaltMesh, BasaltOutcropTfs, true);
		if (StalactiteMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_CavernStalactitePillars_MN04_HISM"), StalactiteMesh, StalactiteFormationTfs, true);
		}
		SpawnHismCluster(World, TEXT("WS01_BM07_CalciteClusters_MN01_HISM"), CalciteMesh, CalciteTfs, true);
		if (QuartzMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_QuartzClusters_MN02_HISM"), QuartzMesh, QuartzTfs, true);
		}
		if (MycenaMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_MycenaColonies_FG01_HISM"), MycenaMesh, MycenaClusterTfs, false);
		}
		if (WaterlilyMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM09_WaterlilyRosettes_FL05_HISM"), WaterlilyMesh, WaterlilyTfs, false);
		}
		if (MossRockMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM09_WetlandMossLimestone_RK02_HISM"), MossRockMesh, MossStoneTfs, true);
		}

		// Emerald Tree Frogs perched on floating waterlily pads + Armored Crustaceans on the wetland shore
		SpawnDynamicSpecimen(World, TEXT("CR_16"), CrustPositionOn10KmSphere(-45.0, 2760.0, -119.5), 35.0f, true, TEXT("WS01_BM09_Eureka_TreeFrog_CR16_0"));
		SpawnDynamicSpecimen(World, TEXT("CR_16"), CrustPositionOn10KmSphere(110.0, 2940.0, -119.5), -110.0f, true, TEXT("WS01_BM09_Eureka_TreeFrog_CR16_1"));
		SpawnDynamicSpecimen(World, TEXT("CR_08"), SurfacePos(240.0, 2500.0, 0.5), -65.0f, false, TEXT("WS01_BM09_FreshwaterCrustacean_CR08_0"));
		SpawnDynamicSpecimen(World, TEXT("CR_08"), SurfacePos(-290.0, 2580.0, 0.5), 45.0f, false, TEXT("WS01_BM09_FreshwaterCrustacean_CR08_1"));

		// 5. Base Vivarium Sanctuary Zone (Framed right beside PlayerStart so B-key works immediately!)
		const FVector SanctuaryPos = SurfacePos(-180.0, -180.0, 80.0);
		ATerraVivariumSanctuaryVolume* Sanctuary = World->SpawnActor<ATerraVivariumSanctuaryVolume>(
			ATerraVivariumSanctuaryVolume::StaticClass(),
			SanctuaryPos,
			AlignRotatorToSphereUp(SanctuaryPos, 0.0f),
			SP);
		if (Sanctuary)
		{
			Sanctuary->SetActorLabel(TEXT("WS01_BaseVivariumSanctuary"));
		}

		const FVector StartPos = SurfacePos(0.0, -240.0, 98.0);
		APlayerStart* PStart = World->SpawnActor<APlayerStart>(
			APlayerStart::StaticClass(),
			StartPos,
			AlignRotatorToSphereUp(StartPos, 90.0f), // Facing +Y down the lush forest valley toward the Micro-Dungeon & Sinkhole!
			SP);
		if (PStart)
		{
			PStart->SetActorLabel(TEXT("WS01_PlayerStart"));
		}

		SetDefaultEditorSurfaceCamera(
			World,
			SurfacePos(0.0, -420.0, 230.0),
			FRotator(-12.0f, 90.0f, 0.0f));

		if (!UEditorLoadingAndSavingUtils::SaveMap(World, TEXT("/Game/TerraScale/Maps/L_WS01_VerticalSlice")))
		{
			UE_LOG(LogTerraEditorPipeline, Error, TEXT("Failed to save /Game/TerraScale/Maps/L_WS01_VerticalSlice"));
			return false;
		}
	}

	// =========================================================================
	// MAP 2: /Game/TerraScale/Maps/L_Dev_Sandbox (Continuous Mossy Spherical Deck)
	// =========================================================================
	{
		UWorld* SandboxWorld = UEditorLoadingAndSavingUtils::NewBlankMap(false);
		if (!SandboxWorld)
		{
			return false;
		}
		SandboxWorld->GetWorldSettings()->DefaultGameMode = ATerraGameMode::StaticClass();
		ConfigureDocumentaryLightingAndPostProcess(SandboxWorld);

		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		if (SandboxTerrainMesh)
		{
			AStaticMeshActor* Deck = SandboxWorld->SpawnActor<AStaticMeshActor>(
				AStaticMeshActor::StaticClass(), FVector(0.0, 0.0, TerraConstants::PlanetRadiusCm), FRotator::ZeroRotator, SP);
			Deck->SetActorLabel(TEXT("Sandbox_ContinuousSphericalDeck"));
			Deck->GetStaticMeshComponent()->SetMobility(EComponentMobility::Static);
			Deck->GetStaticMeshComponent()->SetStaticMesh(SandboxTerrainMesh);
			Deck->GetStaticMeshComponent()->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Deck->GetStaticMeshComponent()->SetCollisionResponseToAllChannels(ECR_Block);
		}

		UStaticMesh* FernMesh = MeshByCode.FindRef(TEXT("FL_02"));
		UStaticMesh* MossMesh = MeshByCode.FindRef(TEXT("FL_01"));
		UStaticMesh* StumpMesh = MeshByCode.FindRef(TEXT("FL_04"));
		UStaticMesh* CanopyMesh = MeshByCode.FindRef(TEXT("TR_01"));
		UStaticMesh* PineMesh = MeshByCode.FindRef(TEXT("TR_02"));
		UStaticMesh* CalciteMesh = MeshByCode.FindRef(TEXT("MN_01"));
		UStaticMesh* StalactiteMesh = MeshByCode.FindRef(TEXT("MN_04"));
		UStaticMesh* BarkMesh = MeshByCode.FindRef(TEXT("FL_03"));

		if (CanopyMesh)
		{
			TArray<FTransform> Trees = {
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(-420.0, 420.0, -5.0), 35.0f), CrustPositionOn10KmSphere(-420.0, 420.0, -5.0), FVector(1.65, 1.65, 1.85)),
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(440.0, 430.0, -5.0), -50.0f), CrustPositionOn10KmSphere(440.0, 430.0, -5.0), FVector(1.60, 1.60, 1.80))
			};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_CanopyOaks_TR01"), CanopyMesh, Trees);
		}
		if (PineMesh)
		{
			TArray<FTransform> Pines = {
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(-320.0, 180.0, -3.0), 15.0f), CrustPositionOn10KmSphere(-320.0, 180.0, -3.0), FVector(1.75)),
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(330.0, 190.0, -3.0), -25.0f), CrustPositionOn10KmSphere(330.0, 190.0, -3.0), FVector(1.85))
			};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_RedPines_TR02"), PineMesh, Pines, false);
		}
		if (StumpMesh)
		{
			TArray<FTransform> Stumps = {
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(-220.0, 260.0, -8.0), 25.0f), CrustPositionOn10KmSphere(-220.0, 260.0, -8.0), FVector(0.88)),
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(240.0, 260.0, -8.0), -40.0f), CrustPositionOn10KmSphere(240.0, 260.0, -8.0), FVector(0.88))
			};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_OakStumps_FL04"), StumpMesh, Stumps, true);
		}
		if (FernMesh)
		{
			TArray<FTransform> Ferns;
			Ferns.Add(FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 140.0, -1.5), 0.0f), CrustPositionOn10KmSphere(0.0, 140.0, -1.5), FVector(0.65)));
			for (int32 i = 0; i < 24; ++i)
			{
				const double A = (i / 24.0) * TWO_PI;
				const FVector P = CrustPositionOn10KmSphere(FMath::Cos(A) * 340.0, 140.0 + FMath::Sin(A) * 340.0, -1.5);
				Ferns.Add(FTransform(AlignRotatorToSphereUp(P, i * 31.0f), P, FVector(0.82)));
			}
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_Station1_ForegroundFern_FL02"), FernMesh, Ferns, false);
		}
		if (MossMesh)
		{
			TArray<FTransform> Mosses;
			for (int32 i = 0; i < 40; ++i)
			{
				const FVector P = CrustPositionOn10KmSphere(-180.0 + (i % 8) * 50.0, 80.0 + (i / 8) * 45.0, -0.2);
				Mosses.Add(FTransform(AlignRotatorToSphereUp(P, i * 47.0f), P, FVector(2.2)));
			}
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_MossCarpet_FL01"), MossMesh, Mosses, false);
		}
		if (CalciteMesh)
		{
			TArray<FTransform> BackgroundCalcite = {
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 260.0), 25.0f), CrustPositionOn10KmSphere(0.0, 260.0), FVector(2.2))
			};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_Station1_BackgroundCalcite_MN01"), CalciteMesh, BackgroundCalcite);
		}
		SpawnDynamicSpecimen(SandboxWorld, TEXT("FG_01"), CrustPositionOn10KmSphere(4.0, 255.0, 0.5), 0.0f, true, TEXT("Sandbox_Station1_EurekaMycena_FG01"));

		if (StalactiteMesh)
		{
			const FVector StalPos = CrustPositionOn10KmSphere(-130.0, 150.0, 45.0);
			AStaticMeshActor* Stal = SandboxWorld->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), StalPos, AlignRotatorToSphereUp(StalPos, 0.0f), SP);
			if (Stal && Stal->GetStaticMeshComponent())
			{
				Stal->SetActorLabel(TEXT("Sandbox_Station2_Stalactite_MN04"));
				Stal->GetStaticMeshComponent()->SetStaticMesh(StalactiteMesh);
				const FVector DripLoc = Stal->GetStaticMeshComponent()->DoesSocketExist(TEXT("Socket_DripTip"))
					? Stal->GetStaticMeshComponent()->GetSocketLocation(TEXT("Socket_DripTip"))
					: StalPos;

				ATerraWaterDropletActor* Droplet = SandboxWorld->SpawnActor<ATerraWaterDropletActor>(
					ATerraWaterDropletActor::StaticClass(),
					DripLoc,
					AlignRotatorToSphereUp(DripLoc, 0.0f),
					SP);
				if (Droplet && EngineSphereForWaterMeniscus)
				{
					Droplet->SetActorLabel(TEXT("Sandbox_Station2_PH301_WaterDroplet_6mm"));
					Droplet->DropletDiameterMm = 6.0f;
					Droplet->FallDistanceCm = 42.0f;
					Droplet->DropletMeshComponent->SetStaticMesh(EngineSphereForWaterMeniscus);
					Droplet->DropletMeshComponent->SetRelativeScale3D(FVector(0.006));
					if (WaterDropletMat)
					{
						Droplet->DropletMeshComponent->SetMaterial(0, WaterDropletMat);
					}
				}
			}
		}

		const FVector MDPos = CrustPositionOn10KmSphere(130.0, 150.0, 1.1);
		if (BarkMesh)
		{
			TArray<FTransform> BarkRoof = {
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(130.0, 150.0, 3.45), 0.0f), CrustPositionOn10KmSphere(130.0, 150.0, 3.45), FVector(1.5, 1.5, 0.32))
			};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_Station3_MicroDungeonBarkRoof_FL03"), BarkMesh, BarkRoof);
		}
		ATerraMicroDungeonCeilingVolume* SandboxMD = SandboxWorld->SpawnActor<ATerraMicroDungeonCeilingVolume>(
			ATerraMicroDungeonCeilingVolume::StaticClass(), MDPos, AlignRotatorToSphereUp(MDPos, 0.0f), SP);
		if (SandboxMD)
		{
			SandboxMD->SetActorLabel(TEXT("Sandbox_Station3_EC01_MicroDungeonCeiling_22mm"));
			SandboxMD->InteriorClearanceHeightCm = 2.2f;
		}
		SpawnDynamicSpecimen(SandboxWorld, TEXT("CR_03"), CrustPositionOn10KmSphere(128.0, 149.0, 0.1), 15.0f, true, TEXT("Sandbox_Station3_Ant_CR03"));
		SpawnDynamicSpecimen(SandboxWorld, TEXT("CR_02"), CrustPositionOn10KmSphere(129.0, 149.5, 0.1), -20.0f, true, TEXT("Sandbox_Station3_MicroSymbiont_CR02"));
		SpawnDynamicSpecimen(SandboxWorld, TEXT("CR_14"), CrustPositionOn10KmSphere(136.0, 154.0, 0.1), 180.0f, false, TEXT("Sandbox_Station3_TerritorialBeetle_CR14"));

		ATerraVivariumSanctuaryVolume* SandboxSanctuary = SandboxWorld->SpawnActor<ATerraVivariumSanctuaryVolume>(
			ATerraVivariumSanctuaryVolume::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 0.0, 80.0),
			AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 0.0, 80.0), 0.0f),
			SP);
		if (SandboxSanctuary)
		{
			SandboxSanctuary->SetActorLabel(TEXT("Sandbox_Station4_VivariumSanctuary"));
		}

		const FVector StartPos = CrustPositionOn10KmSphere(0.0, -40.0, 98.0);
		APlayerStart* PStart = SandboxWorld->SpawnActor<APlayerStart>(
			APlayerStart::StaticClass(), StartPos, AlignRotatorToSphereUp(StartPos, 90.0f), SP);
		if (PStart)
		{
			PStart->SetActorLabel(TEXT("Sandbox_PlayerStart"));
		}

		SetDefaultEditorSurfaceCamera(
			SandboxWorld,
			CrustPositionOn10KmSphere(0.0, -240.0, 185.0),
			FRotator(-14.0f, 90.0f, 0.0f));

		if (!UEditorLoadingAndSavingUtils::SaveMap(SandboxWorld, TEXT("/Game/TerraScale/Maps/L_Dev_Sandbox")))
		{
			UE_LOG(LogTerraEditorPipeline, Error, TEXT("Failed to save /Game/TerraScale/Maps/L_Dev_Sandbox"));
			return false;
		}
	}

	UE_LOG(LogTerraEditorPipeline, Display, TEXT("Successfully assembled & saved continuous GIS L_WS01_VerticalSlice and L_Dev_Sandbox."));
	return true;
#else
	return false;
#endif
}

int32 UTerraEditorPipelineLibrary::CaptureVisualPlaytestTourScreenshots(const FString& OutputDirectoryPath)
{
#if WITH_EDITOR
	using namespace TerraEditorInternal;

	const FString OutDir = OutputDirectoryPath.IsEmpty()
		? FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("PlaytestScreenshots"))
		: OutputDirectoryPath;
	IFileManager::Get().MakeDirectory(*OutDir, true);

	UWorld* World = UEditorLoadingAndSavingUtils::LoadMap(TEXT("/Game/TerraScale/Maps/L_WS01_VerticalSlice"));
	if (!World)
	{
		UE_LOG(LogTerraEditorPipeline, Error, TEXT("Failed to load L_WS01_VerticalSlice for visual playtest capture."));
		return 0;
	}

	// Synchronously finish ALL async Metal SM6 / DX12 shader compilations, Lumen cards, Distance Fields & texture streaming!
	FAssetCompilingManager::Get().FinishAllCompilation();
	IStreamingManager::Get().StreamAllResources(10.0f);
	if (IConsoleVariable* VtWait = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VT.WaitBeforeUpdate")))
	{
		VtWait->Set(1, ECVF_SetByCode);
	}
	if (IConsoleVariable* VtSyncAsync = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VT.AsyncPageRequestTask")))
	{
		VtSyncAsync->Set(0, ECVF_SetByCode);
	}
	// Disable 12-frame SkyLight RealTimeCapture time-slicing so all 6 SkyAtmosphere cubemap faces + SH irradiance convolve in Frame 0!
	IConsoleVariable* SkyTimeSliceCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkyLight.RealTimeReflectionCapture.TimeSlice"));
	const int32 SavedSkyTimeSlice = SkyTimeSliceCVar ? SkyTimeSliceCVar->GetInt() : 1;
	if (SkyTimeSliceCVar)
	{
		SkyTimeSliceCVar->Set(0, ECVF_SetByCode);
	}
	FlushRenderingCommands();

	FGisHeightSampler GisDem;
	GisDem.LoadFromSavedTerrain();

	AStaticMeshActor* TerrainOnlyActor = nullptr;
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
	{
		if (It->GetActorLabel().Contains(TEXT("SphericalTerrainCrust")))
		{
			TerrainOnlyActor = *It;
			break;
		}
	}

	auto SurfacePos = [&](double XCm, double YCm, double ExtraHeightCm) -> FVector
	{
		const FVector RayStart = CrustPositionOn10KmSphere(XCm, YCm, 460.0);
		const FVector RayEnd = CrustPositionOn10KmSphere(XCm, YCm, -780.0);
		FHitResult Hit;
		FCollisionQueryParams QP(SCENE_QUERY_STAT(TerraTourTerrainTrace), true);
		if (TerrainOnlyActor && TerrainOnlyActor->ActorLineTraceSingle(Hit, RayStart, RayEnd, ECC_Visibility, QP))
		{
			return Hit.ImpactPoint + Hit.ImpactPoint.GetSafeNormal() * ExtraHeightCm;
		}
		const double H = EvaluateWS01SurfaceAltitudeCm(XCm, YCm, GisDem, nullptr);
		return CrustPositionOn10KmSphere(XCm, YCm, H + ExtraHeightCm);
	};

	auto CaveFloorPos = [&](double XCm, double YCm, double ExtraHeightCm) -> FVector
	{
		const FVector RayStart = CrustPositionOn10KmSphere(XCm, YCm, -325.0);
		const FVector RayEnd = CrustPositionOn10KmSphere(XCm, YCm, -780.0);
		FHitResult Hit;
		FCollisionQueryParams QP(SCENE_QUERY_STAT(TerraTourCaveTrace), true);
		if (TerrainOnlyActor && TerrainOnlyActor->ActorLineTraceSingle(Hit, RayStart, RayEnd, ECC_Visibility, QP))
		{
			return Hit.ImpactPoint + Hit.ImpactPoint.GetSafeNormal() * ExtraHeightCm;
		}
		const double H = EvaluateWS01SurfaceAltitudeCm(XCm, YCm, GisDem, nullptr);
		return CrustPositionOn10KmSphere(XCm, YCm, H + ExtraHeightCm);
	};

	UTextureRenderTarget2D* RT = NewObject<UTextureRenderTarget2D>(GetTransientPackage(), TEXT("RT_TerraPlaytestTour"));
	RT->RenderTargetFormat = RTF_RGBA8_SRGB;
	RT->InitAutoFormat(1280, 720);
	RT->UpdateResourceImmediate(true);

	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* CamHost = World->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SP);
	USceneCaptureComponent2D* Cap = NewObject<USceneCaptureComponent2D>(CamHost, TEXT("PlaytestSceneCapture"));
	Cap->TextureTarget = RT;
	Cap->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
	Cap->bCaptureEveryFrame = false;
	Cap->bCaptureOnMovement = false;
	Cap->bAlwaysPersistRenderingState = true;
	Cap->bOverrideVirtualTextureThrottle = true; // Synchronously upload 100% of 4K SVT Mip-0 tiles (no blurry VT root-page pop-in!)
	Cap->FOVAngle = 78.0f;
	Cap->ShowFlags.SetAtmosphere(true);
	Cap->ShowFlags.SetCloud(true);
	Cap->ShowFlags.SetSkyLighting(true);
	Cap->ShowFlags.SetFog(true);
	Cap->ShowFlags.SetVolumetricFog(true);
	Cap->ShowFlags.SetGlobalIllumination(true);
	Cap->ShowFlags.SetLumenGlobalIllumination(true);
	Cap->ShowFlags.SetLumenReflections(true);
	Cap->ShowFlags.SetNaniteMeshes(true);
	Cap->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
	Cap->PostProcessSettings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
	Cap->PostProcessSettings.bOverride_ReflectionMethod = true;
	Cap->PostProcessSettings.ReflectionMethod = EReflectionMethod::Lumen;
	Cap->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Cap->PostProcessSettings.AutoExposureMethod = AEM_Histogram;
	Cap->PostProcessSettings.bOverride_AutoExposureMinBrightness = true;
	Cap->PostProcessSettings.AutoExposureMinBrightness = -5.0f;
	Cap->PostProcessSettings.bOverride_AutoExposureMaxBrightness = true;
	Cap->PostProcessSettings.AutoExposureMaxBrightness = 14.0f;
	Cap->PostProcessSettings.bOverride_AutoExposureSpeedUp = true;
	Cap->PostProcessSettings.AutoExposureSpeedUp = 20.0f;
	Cap->PostProcessSettings.bOverride_AutoExposureSpeedDown = true;
	Cap->PostProcessSettings.AutoExposureSpeedDown = 20.0f;
	Cap->PostProcessSettings.bOverride_LocalExposureHighlightContrastScale = true;
	Cap->PostProcessSettings.LocalExposureHighlightContrastScale = 0.78f;
	Cap->PostProcessSettings.bOverride_LocalExposureShadowContrastScale = true;
	Cap->PostProcessSettings.LocalExposureShadowContrastScale = 0.68f;
	Cap->PostProcessSettings.bOverride_AutoExposureBias = true;
	Cap->PostProcessSettings.AutoExposureBias = -0.30f;
	CamHost->SetRootComponent(Cap);
	Cap->RegisterComponent();

	struct FTourShot
	{
		FString FileName;
		FVector Location;
		FVector LookAt;
		float FOV;
		float ExposureBias;
		float NearClipCm;
	};

	const double GrottoX1 = EvaluateKarstCaveCenterXCm(1280.0);
	const double GrottoX2 = EvaluateKarstCaveCenterXCm(1650.0);

	const TArray<FTourShot> Shots = {
		// Shot 1: Notch 1 (1.70 m) Spawn Outlook across lush 4K BM_01 Forest Canopy Valley toward Gnarled Oaks, Sunbeams & Karst Cliff Sinkhole
		{
			TEXT("01_BM01_Forest_Notch1_170cm.png"),
			SurfacePos(0.0, -240.0, 170.0),
			SurfacePos(8.0, 420.0, 145.0),
			78.0f,
			-0.42f,
			10.0f
		},
		// Shot 2: Notch 2 (18 cm) Meso View across 4K Alpha-Cutout Fern Glade, Displaced Mossy Soil, Ancient Oak Stump & Leafy Canopy
		{
			TEXT("02_BM01_FernCanopy_Notch2_18cm.png"),
			SurfacePos(-36.0, -98.0, 26.0),
			SurfacePos(-175.0, 20.0, 48.0),
			76.0f,
			-0.38f,
			1.5f
		},
		// Shot 3: Notch 4 (7 mm) Inside Covered Bark-Tunnel Micro-Dungeon looking at 8.5mm Ant, 7mm Beetle, 6mm Dewdrop & Moss Forest
		{
			TEXT("03_BM01_MicroDungeon_Notch4_7mm.png"),
			SurfacePos(94.6, 121.8, 0.70),
			SurfacePos(94.8, 124.7, 0.30),
			66.0f,
			0.15f,
			0.05f
		},
		// Shot 4: BM_07 Enclosed S-Bend Subterranean Karst Grotto lit by 525nm cyan-green Mycena colonies, Stalactites & Calcite Druses
		{
			TEXT("04_BM07_KarstCave_Biolum_525nm.png"),
			CaveFloorPos(GrottoX1 - 45.0, 1280.0, 145.0),
			CaveFloorPos(GrottoX2 + 30.0, 1650.0, 75.0),
			80.0f,
			0.75f,
			5.0f
		},
		// Shot 5: BM_09 Freshwater Waterlily Wetland Pond (IOR 1.333 refractive spring water, floating waterlilies & grounded mossy boulders)
		{
			TEXT("05_BM09_WaterlilyWetland_Pond.png"),
			CrustPositionOn10KmSphere(-75.0, 2610.0, -82.0),
			CrustPositionOn10KmSphere(15.0, 3020.0, -112.0),
			78.0f,
			-0.35f,
			10.0f
		},
		// Shot 6: M-Key Stratospheric Orbital Globe Camera (+15 km looking at Small Earth curved atmosphere & limb)
		{
			TEXT("06_OrbitalGlobe_Curvature_Horizon.png"),
			FVector(0.0, -1450000.0, 1850000.0),
			FVector(0.0, 0.0, 450000.0),
			64.0f,
			0.55f,
			10.0f
		}
	};

	const float SavedNearClip = GNearClippingPlane;
	int32 Captured = 0;
	for (const FTourShot& Shot : Shots)
	{
		GNearClippingPlane = Shot.NearClipCm;
		const FVector Forward = (Shot.LookAt - Shot.Location).GetSafeNormal();
		const FVector Up = Shot.Location.GetSafeNormal();
		const FMatrix RotMat = FRotationMatrix::MakeFromXZ(Forward, Up);
		Cap->SetWorldLocationAndRotation(Shot.Location, RotMat.ToQuat());
		Cap->FOVAngle = Shot.FOV;
		Cap->PostProcessSettings.AutoExposureBias = Shot.ExposureBias;

		// 8 synchronous passes so RealTime SkyLight SH irradiance, SVT Mip-0 tiles, Lumen GI, and EV100 exposure fully converge!
		for (int32 WarmIdx = 0; WarmIdx < 8; ++WarmIdx)
		{
			Cap->CaptureScene();
			FlushRenderingCommands();
			FAssetCompilingManager::Get().ProcessAsyncTasks(true);
		}

		UKismetRenderingLibrary::ExportRenderTarget(World, RT, OutDir, Shot.FileName);
		++Captured;
	}
	GNearClippingPlane = SavedNearClip;
	if (SkyTimeSliceCVar)
	{
		SkyTimeSliceCVar->Set(SavedSkyTimeSlice, ECVF_SetByCode);
	}

	CamHost->Destroy();
	UE_LOG(LogTerraEditorPipeline, Display, TEXT("Captured %d Metal SM6 visual playtest screenshots to %s"), Captured, *OutDir);
	return Captured;
#else
	return 0;
#endif
}
