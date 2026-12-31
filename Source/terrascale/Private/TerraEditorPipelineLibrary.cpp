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
#include "ContentStreaming.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "EditorAssetLibrary.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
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
	Nanite.KeepPercentTriangles = 1.0f;
	Nanite.TrimRelativeError = 0.0f;
	Nanite.FallbackPercentTriangles = 1.0f;
	Nanite.FallbackRelativeError = 0.0f;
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

		const int32 NX = bIsSandboxDeck ? 64 : 160;
		const int32 NY = bIsSandboxDeck ? 64 : 220;
		const double MinX = bIsSandboxDeck ? -1400.0 : -3200.0;
		const double MaxX = bIsSandboxDeck ? 1400.0 : 3200.0;
		const double MinY = bIsSandboxDeck ? -1400.0 : -2000.0;
		const double MaxY = bIsSandboxDeck ? 1400.0 : 4400.0;
		const double TilingCm = 220.0; // Crisp 2.2m photogrammetry texture tiling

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
				// Lower stone arch brows at North entrance & South spring exit while keeping ~3.3m dome inside grotto
				const double PortalLipDrop = 95.0 * FMath::Pow(FMath::Abs(VFrac * 2.0 - 1.0), 4.0);

				for (int32 ix = 0; ix <= RX; ++ix)
				{
					const double LocalX = FMath::Lerp(-580.0, 580.0, static_cast<double>(ix) / RX);
					const double XCm = CaveCenterX + LocalX;
					// Clamp cos >= 0.0 because IEEE-754 Cos(HALF_PI) can be -4.37e-8, which would cause Pow(neg, 0.58) == NaN!
					const double SafeArchCos = FMath::Max(0.0, FMath::Cos(FMath::Clamp(LocalX / 580.0, -1.0, 1.0) * HALF_PI));
					const double RockNoise = 16.0 * FMath::Sin(LocalX * 0.028) * FMath::Cos(YCm * 0.024);

					// Outer mossy karst ridge over the cavern (+45..+175 cm)
					const double OuterAlt = 25.0 + SafeArchCos * 145.0 + RockNoise * 0.45;
					// Inner karst dome: -185 cm at apex, curving cleanly down to -545 cm at sidewalls (watertight rock seal!)
					const double InnerAlt = FMath::Lerp(-545.0, -185.0 - PortalLipDrop, FMath::Pow(SafeArchCos, 0.58)) + RockNoise;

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
		Nanite.KeepPercentTriangles = 1.0f;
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

	// 3. MM_Terra_BotanicalSSS (Alpha-Cutout Masked Nanite Foliage with Chlorophyll Wrap-SSS & Dew Film)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_BotanicalSSS"), TEXT("MM_Terra_BotanicalSSS"));
		Mat->BlendMode = BLEND_Masked;
		Mat->OpacityMaskClipValue = 0.33f;
		Mat->TwoSided = true;

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -980, -320);
		auto* Tint = AddVecParam(Mat, TEXT("AlbedoTint"), FLinearColor(0.95f, 1.0f, 0.92f, 1.0f), -980, -80);
		auto* AlbedoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -700, -240);
		AlbedoMul->A.Connect(0, BaseTex);
		AlbedoMul->B.Connect(0, Tint);

		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -980, 160);
		auto* OrmTex = AddTexParam(Mat, TEXT("ORMMap"), DefOrmVT, -980, 420);
		auto* ChlorophyllMFP = AddVecParam(Mat, TEXT("ChlorophyllSSSMFPCm"), FLinearColor(0.32f, 0.88f, 0.16f, 1.0f), -700, 120);

		auto* LeafBaseSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -420, -180);
		LeafBaseSlab->SubSurfaceType = MSS_TwoSidedWrap;
		LeafBaseSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		LeafBaseSlab->Roughness.Connect(2, OrmTex);
		LeafBaseSlab->Normal.Connect(0, NormalTex);
		LeafBaseSlab->SSSMFP.Connect(0, ChlorophyllMFP);

		auto* ZeroDiffuse = AddExpr<UMaterialExpressionConstant3Vector>(Mat, -700, -480);
		ZeroDiffuse->Constant = FLinearColor(0.0f, 0.0f, 0.0f, 1.0f);
		auto* WaterF0 = AddScalarParam(Mat, TEXT("WaterFilmF0"), 0.02006f, -700, -380);
		auto* WaterRough = AddScalarParam(Mat, TEXT("WaterFilmRoughness"), 0.045f, -700, 320);
		auto* WaterMFP = AddVecParam(Mat, TEXT("WaterFilmMFPCm"), FLinearColor(12.0f, 14.0f, 15.0f, 1.0f), -700, 480);

		auto* DewTopSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -420, -480);
		DewTopSlab->SubSurfaceType = MSS_SimpleVolume;
		DewTopSlab->DiffuseAlbedo.Connect(0, ZeroDiffuse);
		DewTopSlab->F0.Connect(0, WaterF0);
		DewTopSlab->Roughness.Connect(0, WaterRough);
		DewTopSlab->Normal.Connect(0, NormalTex);
		DewTopSlab->SSSMFP.Connect(0, WaterMFP);

		auto* DewThicknessCm = AddScalarParam(Mat, TEXT("WaterFilmThicknessCm"), 0.008f, -420, 140);
		auto* LayeredCine = AddExpr<UMaterialExpressionSubstrateVerticalLayering>(Mat, -120, -240);
		LayeredCine->Top.Connect(0, DewTopSlab);
		LayeredCine->Base.Connect(0, LeafBaseSlab);
		LayeredCine->Thickness.Connect(0, DewThicknessCm);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 140, -100);
		QSwitch->Default.Connect(0, LayeredCine);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, LayeredCine);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, LayeredCine);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, LeafBaseSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, LeafBaseSlab);

		auto* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -700, 740);
		auto* SineNode = AddExpr<UMaterialExpressionSine>(Mat, -520, 740);
		SineNode->Input.Connect(0, TimeNode);
		auto* WindVec = AddVecParam(Mat, TEXT("MicroBreezeOffsetCm"), FLinearColor(0.08f, 0.05f, 0.02f, 0.0f), -520, 880);
		auto* WpoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -220, 780);
		WpoMul->A.Connect(0, SineNode);
		WpoMul->B.Connect(0, WindVec);

		// Gamma-invariant Chlorophyll Chroma Cutout: clips neutral white/gray UV card backgrounds (G - B ~= 0) while preserving 100% of green/olive leaves!
		auto* CutoutStrength = AddScalarParam(Mat, TEXT("CutoutMaskStrength"), 0.0f, -980, -520);
		auto* NegOneConst = AddExpr<UMaterialExpressionConstant>(Mat, -980, -600);
		NegOneConst->R = -1.0f;
		auto* NegBlue = AddExpr<UMaterialExpressionMultiply>(Mat, -780, -580);
		NegBlue->A.Connect(3, BaseTex);
		NegBlue->B.Connect(0, NegOneConst);
		auto* GreenMinusBlue = AddExpr<UMaterialExpressionAdd>(Mat, -600, -560);
		GreenMinusBlue->A.Connect(2, BaseTex); // Green - Blue == 0 on neutral white/gray card, >= 0.04 on real leaves!
		GreenMinusBlue->B.Connect(0, NegBlue);
		auto* ChromaGain = AddExpr<UMaterialExpressionConstant>(Mat, -600, -640);
		ChromaGain->R = 11.0f; // 0.033 linear green excess -> 0.36 >= 0.33 OpacityMaskClipValue
		auto* ChromaMask = AddExpr<UMaterialExpressionMultiply>(Mat, -420, -600);
		ChromaMask->A.Connect(0, GreenMinusBlue);
		ChromaMask->B.Connect(0, ChromaGain);

		auto* OneConst = AddExpr<UMaterialExpressionConstant>(Mat, -420, -480);
		OneConst->R = 1.0f;
		auto* MaskLerp = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -220, -540);
		MaskLerp->A.Connect(0, OneConst);
		MaskLerp->B.Connect(0, ChromaMask);
		MaskLerp->Alpha.Connect(0, CutoutStrength);

		auto* FinalMask = AddExpr<UMaterialExpressionMultiply>(Mat, -40, -540);
		FinalMask->A.Connect(4, BaseTex);
		FinalMask->B.Connect(0, MaskLerp);

		// HLSLMaterialTranslator.cpp:1547 always evaluates root MP_OpacityMask for BLEND_Masked even under Substrate!
		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, QSwitch);
		Ed->OpacityMask.Connect(0, FinalMask);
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

	// 7. MM_Terra_SphericalBiomeCrust (Multi-Scale Dual-Frequency Photogrammetry Ground Crust — Zero UV Atlas Padding Stripes!)
	{
		UTexture2D* RealRockDiff = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(TEXT("/Game/TerraScale/Specimens/MINERAL_ROCK/RK_01_SP_ROCK_RK01_BASALT_BOULDER/boulder_01_diff_1k")));
		UTexture2D* RealRockNorm = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(TEXT("/Game/TerraScale/Specimens/MINERAL_ROCK/RK_01_SP_ROCK_RK01_BASALT_BOULDER/boulder_01_nor_gl_1k")));

		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_SphericalBiomeCrust"), TEXT("MM_Terra_SphericalBiomeCrust"));
		Mat->TwoSided = true;

		auto* MacroUV = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -1240, -340);
		MacroUV->UTiling = 0.31f;
		MacroUV->VTiling = 0.31f;
		auto* MicroUV = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -1240, -120);
		MicroUV->UTiling = 1.65f;
		MicroUV->VTiling = 1.65f;

		auto* MacroTex = AddTexParam(Mat, TEXT("MacroGrainAlbedo"), RealRockDiff ? RealRockDiff : DefWhiteVT, -980, -380);
		MacroTex->Coordinates.Connect(0, MacroUV);
		auto* MicroTex = AddTexParam(Mat, TEXT("MicroGrainAlbedo"), RealRockDiff ? RealRockDiff : DefWhiteVT, -980, -140);
		MicroTex->Coordinates.Connect(0, MicroUV);

		auto* DualGrain = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -740, -260);
		DualGrain->A.Connect(0, MacroTex);
		DualGrain->B.Connect(0, MicroTex);
		DualGrain->ConstAlpha = 0.45f;

		auto* VtxCol = AddExpr<UMaterialExpressionVertexColor>(Mat, -980, 180);
		auto* ForestMossTint = AddVecParam(Mat, TEXT("ForestMossTint"), FLinearColor(0.22f, 0.44f, 0.14f, 1.0f), -740, 20);
		auto* KarstRockTint = AddVecParam(Mat, TEXT("KarstRockTint"), FLinearColor(0.38f, 0.43f, 0.46f, 1.0f), -740, 200);
		auto* WetlandBedTint = AddVecParam(Mat, TEXT("WetlandBedTint"), FLinearColor(0.18f, 0.32f, 0.16f, 1.0f), -740, 380);

		auto* LerpTintKarst = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -460, 120);
		LerpTintKarst->A.Connect(0, ForestMossTint);
		LerpTintKarst->B.Connect(0, KarstRockTint);
		LerpTintKarst->Alpha.Connect(2, VtxCol); // Green = Karst Limestone weight

		auto* LerpTintWet = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -240, 220);
		LerpTintWet->A.Connect(0, LerpTintKarst);
		LerpTintWet->B.Connect(0, WetlandBedTint);
		LerpTintWet->Alpha.Connect(3, VtxCol); // Blue = Wetland Silt/Moss weight

		auto* FinalAlbedo = AddExpr<UMaterialExpressionMultiply>(Mat, -40, -60);
		FinalAlbedo->A.Connect(0, DualGrain);
		FinalAlbedo->B.Connect(0, LerpTintWet);

		auto* MacroNorm = AddTexParam(Mat, TEXT("MacroGrainNormal"), RealRockNorm ? RealRockNorm : DefNormalVT, -740, 620);
		MacroNorm->Coordinates.Connect(0, MacroUV);
		auto* MicroNorm = AddTexParam(Mat, TEXT("MicroGrainNormal"), RealRockNorm ? RealRockNorm : DefNormalVT, -740, 840);
		MicroNorm->Coordinates.Connect(0, MicroUV);
		auto* BlendNorm = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -360, 720);
		BlendNorm->A.Connect(0, MacroNorm);
		BlendNorm->B.Connect(0, MicroNorm);
		BlendNorm->ConstAlpha = 0.55f;

		auto* RoughMoss = AddScalarParam(Mat, TEXT("MossRoughness"), 0.86f, -520, 480);
		auto* RoughWet = AddScalarParam(Mat, TEXT("WetRockRoughness"), 0.32f, -520, 560);
		auto* BlendRough = AddExpr<UMaterialExpressionLinearInterpolate>(Mat, -240, 480);
		BlendRough->A.Connect(0, RoughMoss);
		BlendRough->B.Connect(0, RoughWet);
		BlendRough->Alpha.Connect(2, VtxCol);

		auto* CrustSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, 140, 60);
		CrustSlab->DiffuseAlbedo.Connect(0, FinalAlbedo);
		CrustSlab->Roughness.Connect(0, BlendRough);
		CrustSlab->Normal.Connect(0, BlendNorm);

		Mat->GetEditorOnlyData()->FrontMaterial.Connect(0, CrustSlab);
		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_SphericalBiomeCrust"), Mat);
	}

	// Build and bind Material Instances (`MI_<Code>_<SpecimenId>`) for all 17 imported specimens
	int32 BuiltCount = MasterMaterials.Num();
	const TArray<FLocalManifestSpecimen> Specimens = LoadImportedManifestSpecimens();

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

		FString ParentKey = TEXT("MM_Terra_LithicDisp");
		if (Spec.Domain == TEXT("FUNGI"))
		{
			ParentKey = TEXT("MM_Terra_BiolumFungi");
		}
		else if (Spec.Domain == TEXT("FLORA") && Spec.Code != TEXT("FL_03") && Spec.Code != TEXT("FL_04"))
		{
			// Foliar chlorophyll SSS (`FL_01` Moss, `FL_02` Fern, `FL_05` Waterlily); woody stumps/bark (`FL_03/04`) stay opaque LithicDisp!
			ParentKey = TEXT("MM_Terra_BotanicalSSS");
		}
		else if (Spec.Domain == TEXT("FAUNA"))
		{
			ParentKey = TEXT("MM_Terra_ChitinIridescent");
		}
		else if (Spec.Code == TEXT("MN_01") || Spec.Code == TEXT("MN_02"))
		{
			ParentKey = TEXT("MM_Terra_CalciteCrystal");
		}

		UMaterial* ParentMat = MasterMaterials.FindRef(ParentKey);
		if (!ParentMat)
		{
			continue;
		}

		const FString SpecimenFolder = FPaths::GetPath(Spec.ImportedAssetPath);
		const TArray<FString> FolderAssets = UEditorAssetLibrary::ListAssets(SpecimenFolder, true, false);

		UTexture2D* FoundBaseColor = nullptr;
		UTexture2D* FoundNormal = nullptr;
		UTexture2D* FoundORM = nullptr;
		UTexture2D* FoundHeight16 = nullptr;

		if (!Spec.ImportedHeight16AssetPath.IsEmpty() && UEditorAssetLibrary::DoesAssetExist(Spec.ImportedHeight16AssetPath))
		{
			FoundHeight16 = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(Spec.ImportedHeight16AssetPath));
		}

		for (const FString& AssetPath : FolderAssets)
		{
			UTexture2D* Tex = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(AssetPath));
			if (!Tex)
			{
				continue;
			}
			const FString Lower = Tex->GetName().ToLower();
			if (Lower.Contains(TEXT("16bit")) || Lower.EndsWith(TEXT("_h")))
			{
				ApplyLosslessTextureSettings(Tex, false, false, false, true);
				if (!FoundHeight16)
				{
					FoundHeight16 = Tex;
				}
			}
			else if (Tex->CompressionSettings == TC_Normalmap || Lower.Contains(TEXT("nor")) || Lower.Contains(TEXT("normal")))
			{
				ApplyLosslessTextureSettings(Tex, true, true, false, false);
				if (!FoundNormal)
				{
					FoundNormal = Tex;
				}
			}
			else if (!Tex->SRGB || Lower.Contains(TEXT("rough")) || Lower.Contains(TEXT("arm")) || Lower.Contains(TEXT("orm")) || Lower.Contains(TEXT("occlusion")))
			{
				ApplyLosslessTextureSettings(Tex, true, false, true, false);
				if (!FoundORM)
				{
					FoundORM = Tex;
				}
			}
			else
			{
				ApplyLosslessTextureSettings(Tex, true, false, false, false);
				if (!FoundBaseColor)
				{
					FoundBaseColor = Tex;
				}
			}
		}

		const FString MiName = FString::Printf(TEXT("MI_%s_%s"), *Spec.Code, *Spec.SpecimenId);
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
		if (FoundHeight16 && ParentKey == TEXT("MM_Terra_LithicDisp"))
		{
			UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(MIC, TEXT("HeightMap16"), FoundHeight16);
		}

		// Physically grounded species coloration for untextured Micro-CT scans & distinct botanical/mineral specimens
		if (Spec.Code == TEXT("CR_03"))
		{
			// Camponotus japonicus (Japanese Black Carpenter Ant)
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("ChitinTint"), FLinearColor(0.045f, 0.036f, 0.030f, 1.0f));
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("ThinFilmThickness"), 0.16f);
		}
		else if (Spec.Code == TEXT("CR_16"))
		{
			// Dryophytes japonicus (Japanese Emerald Tree Frog)
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("ChitinTint"), FLinearColor(0.14f, 0.58f, 0.16f, 1.0f));
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("EpicuticleWaxRoughness"), 0.07f);
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("ThinFilmThickness"), 0.05f);
		}
		else if (Spec.Code == TEXT("FL_03") || Spec.Code == TEXT("FL_04"))
		{
			// Quercus robur / Salix alba (Opaque Old-Growth Oak Stump & Weathered Bark — rich natural brown wood, zero leaf wrap-SSS)
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("AlbedoTint"), FLinearColor(0.68f, 0.56f, 0.44f, 1.0f));
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("RoughnessScale"), 1.15f);
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("WetMicroSheenWeight"), 0.08f);
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("DisplacementGain"), 0.35f);
		}
		else if (Spec.Code == TEXT("FL_01") || Spec.Code == TEXT("FL_02"))
		{
			// Deep lush woodland emerald chlorophyll + white-card cutout for Polytrichum Moss & Dryopteris Ferns
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("AlbedoTint"), FLinearColor(0.72f, 0.94f, 0.62f, 1.0f));
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, TEXT("CutoutMaskStrength"), 1.0f);
		}
		else if (Spec.Code == TEXT("FL_05"))
		{
			// Nymphaea tetragona (Freshwater Waterlily Floating Rosette)
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("AlbedoTint"), FLinearColor(0.32f, 0.85f, 0.36f, 1.0f));
		}
		else if (Spec.Code == TEXT("MN_01"))
		{
			// Calcite Rhombohedral Crystal Cluster
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("CrystalAlbedoTint"), FLinearColor(0.75f, 0.94f, 1.0f, 1.0f));
		}
		else if (Spec.Code == TEXT("MN_02"))
		{
			// Quartz Hexagonal Prism Cluster
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, TEXT("CrystalAlbedoTint"), FLinearColor(0.95f, 0.90f, 1.0f, 1.0f));
		}

		UMaterialEditingLibrary::UpdateMaterialInstance(MIC);
		SavePackageDirect(MIC->GetOutermost(), MIC);

		Mesh->Modify();
		const int32 NumSlots = FMath::Max(1, Mesh->GetStaticMaterials().Num());
		for (int32 SlotIdx = 0; SlotIdx < NumSlots; ++SlotIdx)
		{
			Mesh->SetMaterial(SlotIdx, MIC);
		}
		Mesh->PostEditChange();
		UEditorAssetLibrary::SaveLoadedAsset(Mesh, false);
		++BuiltCount;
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
			FRotator(-42.0f, 52.0f, 0.0f),
			SpawnParams);
		if (Sun && Sun->GetLightComponent())
		{
			Sun->SetActorLabel(TEXT("Terra_DocumentarySunLight"));
			Sun->GetLightComponent()->SetMobility(EComponentMobility::Movable);
			Sun->GetLightComponent()->SetIntensity(11.0f);
			Sun->GetLightComponent()->SetLightColor(FLinearColor(1.0f, 0.965f, 0.90f));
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
			Sky->GetLightComponent()->bRealTimeCapture = true;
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
			PPV->Settings.AutoExposureMinBrightness = -5.5f;
			PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
			PPV->Settings.AutoExposureMaxBrightness = 14.0f;
			PPV->Settings.bOverride_AutoExposureBias = true;
			PPV->Settings.AutoExposureBias = 0.65f;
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

	auto SpawnHismCluster = [](UWorld* World, const FString& Label, UStaticMesh* Mesh, const TArray<FTransform>& Transforms) -> AActor*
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
		Hism->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Hism->SetCollisionResponseToAllChannels(ECR_Block);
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

		UStaticMesh* BasaltMesh = MeshByCode.FindRef(TEXT("RK_01"));
		UStaticMesh* MossRockMesh = MeshByCode.FindRef(TEXT("RK_02"));
		UStaticMesh* OakStumpMesh = MeshByCode.FindRef(TEXT("FL_04"));
		UStaticMesh* BarkMesh = MeshByCode.FindRef(TEXT("FL_03"));
		UStaticMesh* FernMesh = MeshByCode.FindRef(TEXT("FL_02"));
		UStaticMesh* MossCarpetMesh = MeshByCode.FindRef(TEXT("FL_01"));
		UStaticMesh* StalactiteMesh = MeshByCode.FindRef(TEXT("MN_04"));
		UStaticMesh* CalciteMesh = MeshByCode.FindRef(TEXT("MN_01"));
		UStaticMesh* QuartzMesh = MeshByCode.FindRef(TEXT("MN_02"));
		UStaticMesh* MycenaMesh = MeshByCode.FindRef(TEXT("FG_01"));
		UStaticMesh* WaterlilyMesh = MeshByCode.FindRef(TEXT("FL_05"));

		FRandomStream Rng(20260230);
		TArray<FTransform> StumpTfs, FernTfs, MossTfs, BarkTfs, BasaltOutcropTfs, MossStoneTfs, StalactiteFormationTfs;

		// 2. BM_01 Lush Temperate Forest Grove: Towering Gnarled Oak Trunks, Walkable 1:1 Stumps, Mossy Boulders & Fern Thickets
		struct FStumpPlacement { FVector2D Pos; double ScaleXY; double ScaleZ; };
		const TArray<FStumpPlacement> HeroStumps = {
			{FVector2D(-175.0, 20.0), 1.35, 1.55},   {FVector2D(185.0, -10.0), 1.25, 1.45},
			{FVector2D(-295.0, 175.0), 2.35, 3.40},  {FVector2D(285.0, 210.0), 2.20, 3.25},
			{FVector2D(-210.0, 390.0), 1.60, 2.20},  {FVector2D(225.0, 420.0), 1.75, 2.45},
			{FVector2D(-440.0, -90.0), 2.65, 3.85},  {FVector2D(430.0, -120.0), 2.55, 3.70},
			{FVector2D(-520.0, 280.0), 2.90, 4.10},  {FVector2D(510.0, 310.0), 2.80, 3.95},
			{FVector2D(-380.0, 540.0), 2.40, 3.50},  {FVector2D(390.0, 530.0), 2.45, 3.60},
			{FVector2D(-680.0, 60.0), 3.10, 4.30},   {FVector2D(690.0, 90.0), 3.05, 4.20},
			{FVector2D(-320.0, -390.0), 2.10, 2.90}, {FVector2D(340.0, -410.0), 2.15, 3.00},
			{FVector2D(162.0, 168.0), 1.00, 1.05}    // Exact 1:1 82 cm Oak Stump near the Micro-Dungeon without overlapping it!
		};
		for (int32 i = 0; i < HeroStumps.Num(); ++i)
		{
			const FStumpPlacement& HS = HeroStumps[i];
			const FVector P = SurfacePos(HS.Pos.X, HS.Pos.Y, -4.0);
			StumpTfs.Add(FTransform(AlignRotatorToSphereUp(P, Rng.FRandRange(0.0f, 360.0f)), P, FVector(HS.ScaleXY, HS.ScaleXY, HS.ScaleZ)));

			// Lush woodland fern & moss collar + mossy forest stones around every oak trunk!
			for (int32 k = 0; k < 14; ++k)
			{
				const double Ang = (k / 14.0) * TWO_PI + Rng.FRandRange(-0.18f, 0.18f);
				const double Rad = 36.0 * HS.ScaleXY + Rng.FRandRange(6.0f, 68.0f);
				const double FX = HS.Pos.X + FMath::Cos(Ang) * Rad;
				const double FY = HS.Pos.Y + FMath::Sin(Ang) * Rad;
				if (FVector2D(FX - 95.0, FY - 125.0).Size() < 26.0)
				{
					continue; // Keep Micro-Dungeon entrance unobstructed
				}
				const FVector FP = SurfacePos(FX, FY, -0.3);
				const double FS = Rng.FRandRange(1.35f, 2.85f);
				FernTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(FS)));
				MossTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(Rng.FRandRange(2.4f, 5.2f))));
				if (k % 4 == 0)
				{
					BarkTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(Rng.FRandRange(1.2f, 2.8f))));
				}
				if (k % 5 == 0)
				{
					MossStoneTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(Rng.FRandRange(1.4f, 2.8f))));
				}
			}
		}

		// Dense emerald fern glades & mossy forest floor across BM_01 (framing a winding 1.1m trail from Spawn -> Micro-Dungeon -> Sinkhole)
		for (int32 i = 0; i < 380; ++i)
		{
			const double FX = Rng.FRandRange(-1400.0f, 1400.0f);
			const double FY = Rng.FRandRange(-950.0f, 620.0f);
			const double TrailCenterX = 35.0 * FMath::Sin(FY * 0.008);
			if (FVector2D(FX, FY + 240.0).Size() < 75.0 || FMath::Abs(FX - TrailCenterX) < 52.0 || FVector2D(FX - 95.0, FY - 125.0).Size() < 28.0)
			{
				continue;
			}
			const FVector FP = SurfacePos(FX, FY, -0.3);
			const double FS = (FMath::Abs(FX - TrailCenterX) < 130.0) ? Rng.FRandRange(1.0f, 1.85f) : Rng.FRandRange(1.6f, 3.2f);
			FernTfs.Add(FTransform(AlignRotatorToSphereUp(FP, Rng.FRandRange(0.0f, 360.0f)), FP, FVector(FS)));
		}

		for (int32 i = 0; i < 480; ++i)
		{
			const double MX = Rng.FRandRange(-1250.0f, 1250.0f);
			const double MY = Rng.FRandRange(-850.0f, 640.0f);
			if (FVector2D(MX - 95.0, MY - 125.0).Size() < 26.0)
			{
				continue;
			}
			const FVector MP = SurfacePos(MX, MY, -0.05);
			MossTfs.Add(FTransform(AlignRotatorToSphereUp(MP, Rng.FRandRange(0.0f, 360.0f)), MP, FVector(Rng.FRandRange(1.8f, 5.0f))));
		}

		// Columnar Basalt Cliffs along valley ridges & framing the Karst Sinkhole Portal Arch at Y = +680..+920
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			for (int32 r = 0; r < 16; ++r)
			{
				const double RX = Side * Rng.FRandRange(580.0f, 1200.0f);
				const double RY = -580.0 + r * 115.0 + Rng.FRandRange(-30.0f, 30.0f);
				const FVector RP = SurfacePos(RX, RY, -14.0);
				BasaltOutcropTfs.Add(FTransform(
					AlignRotatorToSphereUp(RP, Rng.FRandRange(0.0f, 360.0f)),
					RP,
					FVector(Rng.FRandRange(2.4f, 4.4f), Rng.FRandRange(2.4f, 4.2f), Rng.FRandRange(3.0f, 5.8f))));
			}
			// Moss-draped Sinkhole Portal Pillars framing the cave throat
			const FVector PillarP = SurfacePos(Side * 340.0, 790.0, -18.0);
			BasaltOutcropTfs.Add(FTransform(AlignRotatorToSphereUp(PillarP, Side * 28.0f), PillarP, FVector(3.2, 3.0, 5.4)));
			const FVector ArchShoulderP = SurfacePos(Side * 210.0, 885.0, 40.0);
			MossStoneTfs.Add(FTransform(AlignRotatorToSphereUp(ArchShoulderP, Side * 45.0f), ArchShoulderP, FVector(3.6, 3.4, 2.8)));
		}

		// Landmark Covered Bark-Tunnel Micro-Dungeon at (X = +95, Y = +125 cm) right off the trail:
		// Exact triangle-grounded 1:1 Polytrichum Moss bamboo-forest + Two-Sided Wooden Bark Cavern Canopy (2.25 cm clearance)
		const FVector MDFloor = SurfacePos(95.0, 125.0, 0.0);
		const FVector MDRoof = SurfacePos(95.0, 125.5, 2.25);
		const FVector MDLeftWall = SurfacePos(76.0, 125.0, 0.3);
		const FVector MDRightWall = SurfacePos(114.0, 125.0, 0.3);
		const FRotator FlippedBarkRoofRot = (FQuat(AlignRotatorToSphereUp(MDRoof, 90.0f)) * FQuat(FVector::ForwardVector, PI)).Rotator();
		BarkTfs.Add(FTransform(FlippedBarkRoofRot, SurfacePos(95.0, 125.5, 2.20), FVector(2.35, 2.75, 0.45)));
		BarkTfs.Add(FTransform(AlignRotatorToSphereUp(MDLeftWall, 6.0f), MDLeftWall, FVector(1.0, 0.75, 1.45)));
		BarkTfs.Add(FTransform(AlignRotatorToSphereUp(MDRightWall, -6.0f), MDRightWall, FVector(1.0, 0.75, 1.45)));

		for (int32 mx = -4; mx <= 4; ++mx)
		{
			for (int32 my = -4; my <= 4; ++my)
			{
				const double OffX = 95.0 + mx * 2.5;
				const double OffY = 125.0 + my * 2.5;
				// Leave tiny central micro-glade open so the 8.5mm Ant, Symbiont, Beetle & 6mm Dewdrop are crystal clear!
				if (FVector2D(OffX - 94.6, OffY - 124.5).Size() < 3.4)
				{
					continue;
				}
				const FVector TinyMossP = SurfacePos(OffX, OffY, -0.04);
				MossTfs.Add(FTransform(AlignRotatorToSphereUp(TinyMossP, (mx * 41 + my * 73) % 360), TinyMossP, FVector(0.85)));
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
		}

		SpawnDynamicSpecimen(World, TEXT("CR_03"), SurfacePos(93.9, 124.3, 0.02), -45.0f, true, TEXT("WS01_BM01_Eureka_CarpenterAnt_CR03"));
		SpawnDynamicSpecimen(World, TEXT("CR_02"), SurfacePos(94.9, 124.8, 0.02), -125.0f, true, TEXT("WS01_BM01_Eureka_HoneydewSymbiont_CR02"));
		SpawnDynamicSpecimen(World, TEXT("CR_14"), SurfacePos(96.1, 125.3, 0.02), -145.0f, false, TEXT("WS01_BM01_Territorial_Beetle_CR14"));

		// Forest Moss Dew Droplet (6.0 mm) glistening right beside the Carpenter Ant inside the Micro-Dungeon!
		if (EngineSphereForWaterMeniscus)
		{
			ATerraWaterDropletActor* MossDew = World->SpawnActor<ATerraWaterDropletActor>(
				ATerraWaterDropletActor::StaticClass(),
				SurfacePos(94.4, 123.7, 0.30),
				AlignRotatorToSphereUp(MDFloor, 0.0f),
				SP);
			if (MossDew)
			{
				MossDew->SetActorLabel(TEXT("WS01_BM01_MossDewDroplet_6mm"));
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
		for (int32 WIdx = 0; WIdx < 135; ++WIdx)
		{
			const double Ang = WIdx * 2.39996; // Golden-angle natural phyllotaxis across the spring pond!
			const double Rad = 45.0 + FMath::Sqrt(static_cast<double>(WIdx) / 135.0) * 720.0;
			const double WX = FMath::Cos(Ang) * Rad;
			const double WY = 3100.0 + FMath::Sin(Ang) * Rad;
			// Float lush green waterlily rosettes cleanly ON TOP of the -122.0 cm water surface (compensating spherical chord sagitta)
			const FVector PadPos = CrustPositionOn10KmSphere(WX, WY, -120.1);
			const double PadScale = (WIdx % 6 == 0) ? 1.25 : Rng.FRandRange(2.8f, 5.2f);
			WaterlilyTfs.Add(FTransform(
				AlignRotatorToSphereUp(PadPos, Rng.FRandRange(0.0f, 360.0f)),
				PadPos,
				FVector(PadScale, PadScale, 1.85)));
		}

		// Grounded Mossy Wetland Boulders (anchored solidly into the pond bed & shoreline — ZERO floating rocks!) + Waterside Grove
		for (int32 s = 0; s < 56; ++s)
		{
			const double Ang = (s / 56.0) * TWO_PI;
			const double Rad = (s % 5 == 0) ? Rng.FRandRange(220.0f, 520.0f) : Rng.FRandRange(640.0f, 1080.0f);
			const double SX = FMath::Cos(Ang) * Rad;
			const double SY = 3100.0 + FMath::Sin(Ang) * Rad;
			// Anchor EVERY wetland boulder cluster deep into the slope/pond-bed so outer sub-rocks never hover!
			const FVector SPt = SurfacePos(SX, SY, -16.0);
			const double BScale = (Rad < 560.0) ? Rng.FRandRange(3.2f, 4.8f) : Rng.FRandRange(1.8f, 3.6f);
			MossStoneTfs.Add(FTransform(AlignRotatorToSphereUp(SPt, Rng.FRandRange(0.0f, 360.0f)), SPt, FVector(BScale, BScale, BScale * 1.15)));

			if (Rad >= 620.0)
			{
				const FVector ShorePos = SurfacePos(SX * 1.06, 3100.0 + (SY - 3100.0) * 1.06, -0.3);
				FernTfs.Add(FTransform(AlignRotatorToSphereUp(ShorePos, Rng.FRandRange(0.0f, 360.0f)), ShorePos, FVector(Rng.FRandRange(1.6f, 3.0f))));
				MossTfs.Add(FTransform(AlignRotatorToSphereUp(ShorePos, Rng.FRandRange(0.0f, 360.0f)), ShorePos, FVector(Rng.FRandRange(2.5f, 5.2f))));
				if (s % 6 == 0)
				{
					const FVector BankTreePos = SurfacePos(SX * 1.18, 3100.0 + (SY - 3100.0) * 1.18, -4.0);
					StumpTfs.Add(FTransform(AlignRotatorToSphereUp(BankTreePos, s * 37.0f), BankTreePos, FVector(2.2, 2.2, 3.2)));
				}
			}
		}

		SpawnHismCluster(World, TEXT("WS01_BM01_OakStumps_HISM"), OakStumpMesh, StumpTfs);
		SpawnHismCluster(World, TEXT("WS01_BM01_WoodlandFerns_HISM"), FernMesh, FernTfs);
		SpawnHismCluster(World, TEXT("WS01_BM01_PolytrichumMoss_HISM"), MossCarpetMesh, MossTfs);
		SpawnHismCluster(World, TEXT("WS01_BM01_WeatheredBark_HISM"), BarkMesh, BarkTfs);
		SpawnHismCluster(World, TEXT("WS01_BM01_BasaltOutcrops_HISM"), BasaltMesh, BasaltOutcropTfs);
		if (StalactiteMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_CavernStalactitePillars_MN04_HISM"), StalactiteMesh, StalactiteFormationTfs);
		}
		SpawnHismCluster(World, TEXT("WS01_BM07_CalciteClusters_MN01_HISM"), CalciteMesh, CalciteTfs);
		if (QuartzMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_QuartzClusters_MN02_HISM"), QuartzMesh, QuartzTfs);
		}
		if (MycenaMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_MycenaColonies_FG01_HISM"), MycenaMesh, MycenaClusterTfs);
		}
		if (WaterlilyMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM09_WaterlilyRosettes_FL05_HISM"), WaterlilyMesh, WaterlilyTfs);
		}
		if (MossRockMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM09_WetlandMossLimestone_RK02_HISM"), MossRockMesh, MossStoneTfs);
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
		UStaticMesh* CalciteMesh = MeshByCode.FindRef(TEXT("MN_01"));
		UStaticMesh* StalactiteMesh = MeshByCode.FindRef(TEXT("MN_04"));
		UStaticMesh* BarkMesh = MeshByCode.FindRef(TEXT("FL_03"));

		if (StumpMesh)
		{
			TArray<FTransform> Stumps = {
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(-220.0, 260.0), 25.0f), CrustPositionOn10KmSphere(-220.0, 260.0), FVector(1.4)),
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(240.0, 260.0), -40.0f), CrustPositionOn10KmSphere(240.0, 260.0), FVector(1.4))
			};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_OakStumps_FL04"), StumpMesh, Stumps);
		}
		if (FernMesh)
		{
			TArray<FTransform> Ferns;
			Ferns.Add(FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 140.0), 0.0f), CrustPositionOn10KmSphere(0.0, 140.0), FVector::OneVector));
			for (int32 i = 0; i < 24; ++i)
			{
				const double A = (i / 24.0) * TWO_PI;
				const FVector P = CrustPositionOn10KmSphere(FMath::Cos(A) * 340.0, 140.0 + FMath::Sin(A) * 340.0);
				Ferns.Add(FTransform(AlignRotatorToSphereUp(P, i * 31.0f), P, FVector(1.5)));
			}
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_Station1_ForegroundFern_FL02"), FernMesh, Ferns);
		}
		if (MossMesh)
		{
			TArray<FTransform> Mosses;
			for (int32 i = 0; i < 40; ++i)
			{
				const FVector P = CrustPositionOn10KmSphere(-180.0 + (i % 8) * 50.0, 80.0 + (i / 8) * 45.0);
				Mosses.Add(FTransform(AlignRotatorToSphereUp(P, i * 47.0f), P, FVector(1.8)));
			}
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_MossCarpet_FL01"), MossMesh, Mosses);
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
				FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(130.0, 150.0, 2.2), 90.0f), CrustPositionOn10KmSphere(130.0, 150.0, 2.2), FVector(1.2))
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
	FlushRenderingCommands();

	FGisHeightSampler GisDem;
	GisDem.LoadFromSavedTerrain();

	auto SurfacePos = [&](double XCm, double YCm, double ExtraHeightCm) -> FVector
	{
		const FVector RayStart = CrustPositionOn10KmSphere(XCm, YCm, 460.0);
		const FVector RayEnd = CrustPositionOn10KmSphere(XCm, YCm, -780.0);
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, RayStart, RayEnd, ECC_Visibility))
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
		if (World->LineTraceSingleByChannel(Hit, RayStart, RayEnd, ECC_Visibility))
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
	Cap->FOVAngle = 78.0f;
	Cap->ShowFlags.SetAtmosphere(true);
	Cap->ShowFlags.SetCloud(true);
	Cap->ShowFlags.SetGlobalIllumination(true);
	Cap->ShowFlags.SetLumenGlobalIllumination(true);
	Cap->ShowFlags.SetLumenReflections(true);
	Cap->ShowFlags.SetNaniteMeshes(true);
	Cap->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
	Cap->PostProcessSettings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
	Cap->PostProcessSettings.bOverride_ReflectionMethod = true;
	Cap->PostProcessSettings.ReflectionMethod = EReflectionMethod::Lumen;
	Cap->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Cap->PostProcessSettings.AutoExposureMethod = AEM_Basic;
	Cap->PostProcessSettings.bOverride_AutoExposureMinBrightness = true;
	Cap->PostProcessSettings.AutoExposureMinBrightness = -6.0f;
	Cap->PostProcessSettings.bOverride_AutoExposureMaxBrightness = true;
	Cap->PostProcessSettings.AutoExposureMaxBrightness = 14.0f;
	Cap->PostProcessSettings.bOverride_AutoExposureSpeedUp = true;
	Cap->PostProcessSettings.AutoExposureSpeedUp = 20.0f;
	Cap->PostProcessSettings.bOverride_AutoExposureSpeedDown = true;
	Cap->PostProcessSettings.AutoExposureSpeedDown = 20.0f;
	Cap->PostProcessSettings.bOverride_AutoExposureBias = true;
	Cap->PostProcessSettings.AutoExposureBias = 0.7f;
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
		// Shot 1: Notch 1 (1.70 m) Spawn Outlook across lush BM_01 Forest Valley toward Towering Oak Trunks & Sinkhole Portal
		{
			TEXT("01_BM01_Forest_Notch1_170cm.png"),
			SurfacePos(0.0, -240.0, 170.0),
			SurfacePos(10.0, 420.0, 85.0),
			78.0f,
			0.75f,
			10.0f
		},
		// Shot 2: Notch 2 (18 cm) Meso View under Woodland Fern Fronds looking across Mossy Forest Glade & Old-Growth Oak Stump
		{
			TEXT("02_BM01_FernCanopy_Notch2_18cm.png"),
			SurfacePos(-60.0, -55.0, 22.0),
			SurfacePos(-175.0, 20.0, 38.0),
			75.0f,
			0.75f,
			1.5f
		},
		// Shot 3: Notch 4 (7 mm) Inside Covered Bark-Tunnel Micro-Dungeon looking at 8.5mm Ant, 7mm Beetle, 6mm Dewdrop & Moss Forest
		{
			TEXT("03_BM01_MicroDungeon_Notch4_7mm.png"),
			SurfacePos(94.5, 121.4, 0.72),
			SurfacePos(94.8, 125.0, 0.36),
			66.0f,
			0.95f,
			0.05f
		},
		// Shot 4: BM_07 Enclosed S-Bend Subterranean Karst Grotto lit by 525nm cyan-green Mycena colonies, Stalactites & Calcite Druses
		{
			TEXT("04_BM07_KarstCave_Biolum_525nm.png"),
			CaveFloorPos(GrottoX1 - 45.0, 1280.0, 145.0),
			CaveFloorPos(GrottoX2 + 30.0, 1650.0, 75.0),
			80.0f,
			1.05f,
			5.0f
		},
		// Shot 5: BM_09 Freshwater Waterlily Wetland Pond (IOR 1.333 refractive spring water, floating waterlilies & grounded mossy boulders)
		{
			TEXT("05_BM09_WaterlilyWetland_Pond.png"),
			CrustPositionOn10KmSphere(-75.0, 2610.0, -82.0),
			CrustPositionOn10KmSphere(15.0, 3020.0, -121.0),
			78.0f,
			0.75f,
			10.0f
		},
		// Shot 6: M-Key Stratospheric Orbital Globe Camera (+15 km looking at Small Earth curved atmosphere & limb)
		{
			TEXT("06_OrbitalGlobe_Curvature_Horizon.png"),
			FVector(0.0, -1450000.0, 1850000.0),
			FVector(0.0, 0.0, 450000.0),
			64.0f,
			0.65f,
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

		// 6 synchronous passes so SVT Virtual Texture feedback pages, Lumen GI, and EV100 exposure fully converge!
		for (int32 WarmIdx = 0; WarmIdx < 6; ++WarmIdx)
		{
			Cap->CaptureScene();
			FlushRenderingCommands();
			FAssetCompilingManager::Get().ProcessAsyncTasks(true);
		}

		UKismetRenderingLibrary::ExportRenderTarget(World, RT, OutDir, Shot.FileName);
		++Captured;
	}
	GNearClippingPlane = SavedNearClip;

	CamHost->Destroy();
	UE_LOG(LogTerraEditorPipeline, Display, TEXT("Captured %d Metal SM6 visual playtest screenshots to %s"), Captured, *OutDir);
	return Captured;
#else
	return 0;
#endif
}
