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
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "EditorAssetLibrary.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Factories/MaterialFactoryNew.h"
#include "Factories/MaterialInstanceConstantFactoryNew.h"
#include "FileHelpers.h"
#include "GameFramework/PlayerStart.h"
#include "MaterialEditingLibrary.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionQualitySwitch.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSine.h"
#include "Materials/MaterialExpressionSubstrate.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialInstanceConstant.h"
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

		UStaticMeshSocket* Socket = Mesh->FindSocket(SocketName);
		if (!Socket)
		{
			Socket = NewObject<UStaticMeshSocket>(Mesh);
			Socket->SocketName = SocketName;
			Mesh->AddSocket(Socket);
		}
		// CRITICAL: socketsCm from specimen_manifest.json are ALREADY in centimeters (1 UU = 1 cm).
		// Assign 1:1 without multiplying by 100.
		Socket->RelativeLocation = DirectCm;
		Socket->RelativeRotation = FRotator::ZeroRotator;
		Socket->RelativeScale = FVector::OneVector;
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
	Texture->MaxTextureSize = 0; // Zero downscaling: preserve original 4K~8K scan resolution
	Texture->MipGenSettings = TMGS_FromTextureGroup;

	if (bIs16BitHeightMap)
	{
		Texture->SRGB = false;
		Texture->CompressionSettings = TC_Grayscale;
		Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
		// Keep 16-bit displacement heightmap non-VT so vertex/Nanite displacement can sample directly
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
		const FString FullObjectPath = PackagePath + TEXT(".") + AssetName;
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
			Pixels16.Init(32768, Dim * Dim); // Neutral mid-height 0.5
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

			const TSharedPtr<FJsonObject>* TaxObj = nullptr;
			if (Item.ScientificName.IsEmpty() && Obj->TryGetObjectField(TEXT("taxonomy"), TaxObj) && TaxObj && (*TaxObj).IsValid())
			{
				(*TaxObj)->TryGetStringField(TEXT("scientificName"), Item.ScientificName);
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

	// 1. MM_Terra_LithicDisp (Basalt, Mossy Limestone & 16-bit Nanite Displacement + Cine/Dev QualitySwitch)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_LithicDisp"), TEXT("MM_Terra_LithicDisp"));
		Mat->bEnableTessellation = true;
		Mat->DisplacementScaling.Magnitude = 2.5f;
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
		RoughMul->A.Connect(2, OrmTex); // Green channel = Roughness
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
		DispMul->A.Connect(1, Height16Tex); // Red/Gray 16-bit height
		DispMul->B.Connect(0, DispGain);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, QSwitch);
		Ed->Displacement.Connect(0, DispMul);
		Ed->AmbientOcclusion.Connect(1, OrmTex); // Red channel = AO

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_LithicDisp"), Mat);
	}

	// 2. MM_Terra_CalciteCrystal (Calcite CaCO3 Birefringent IOR 1.486~1.658 & Quartz Crystal Refraction)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_CalciteCrystal"), TEXT("MM_Terra_CalciteCrystal"));
		Mat->BlendMode = BLEND_Translucent;
		Mat->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
		Mat->RefractionMethod = RM_IndexOfRefraction;

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -880, -260);
		auto* CrystalTint = AddVecParam(Mat, TEXT("CrystalAlbedoTint"), FLinearColor(0.88f, 0.93f, 0.96f, 1.0f), -880, -20);
		auto* AlbedoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -580, -180);
		AlbedoMul->A.Connect(0, BaseTex);
		AlbedoMul->B.Connect(0, CrystalTint);

		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -880, 220);
		auto* CalciteF0 = AddScalarParam(Mat, TEXT("CalciteF0"), 0.051f, -580, 40);
		auto* Roughness = AddScalarParam(Mat, TEXT("CrystalRoughness"), 0.065f, -580, 160);
		auto* MeanFreePathCm = AddVecParam(Mat, TEXT("ChromaticSSSMFPCm"), FLinearColor(4.2f, 4.6f, 5.1f, 1.0f), -580, 300);
		auto* CleavageGlint = AddScalarParam(Mat, TEXT("CleavageGlintDensity"), 0.42f, -580, 480);
		auto* CalciteIOR = AddScalarParam(Mat, TEXT("BirefringentMeanIOR"), 1.572f, -260, 620); // Mean of 1.486 & 1.658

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
		Ed->Refraction.Connect(0, CalciteIOR);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_CalciteCrystal"), Mat);
	}

	// 3. MM_Terra_BotanicalSSS (Chlorophyll Backlit SSS + Dew Water-Film IOR 1.333 Vertical Layer + Elastic WPO)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_BotanicalSSS"), TEXT("MM_Terra_BotanicalSSS"));
		Mat->TwoSided = true;

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -980, -320);
		auto* Tint = AddVecParam(Mat, TEXT("AlbedoTint"), FLinearColor(0.95f, 1.0f, 0.92f, 1.0f), -980, -80);
		auto* AlbedoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -700, -240);
		AlbedoMul->A.Connect(0, BaseTex);
		AlbedoMul->B.Connect(0, Tint);

		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -980, 160);
		auto* OrmTex = AddTexParam(Mat, TEXT("ORMMap"), DefOrmVT, -980, 420);
		auto* ChlorophyllMFP = AddVecParam(Mat, TEXT("ChlorophyllSSSMFPCm"), FLinearColor(0.32f, 0.88f, 0.16f, 1.0f), -700, 120);

		// Base Chlorophyll Leaf/Moss Slab
		auto* LeafBaseSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -420, -180);
		LeafBaseSlab->SubSurfaceType = MSS_TwoSidedWrap;
		LeafBaseSlab->DiffuseAlbedo.Connect(0, AlbedoMul);
		LeafBaseSlab->Roughness.Connect(2, OrmTex);
		LeafBaseSlab->Normal.Connect(0, NormalTex);
		LeafBaseSlab->SSSMFP.Connect(0, ChlorophyllMFP);

		// Top Pure Water Dew Film Slab (IOR 1.333 -> F0 = 0.02006)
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

		// Gentle Micro-Breeze / Pivot Elastic WPO
		auto* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -700, 740);
		auto* SineNode = AddExpr<UMaterialExpressionSine>(Mat, -520, 740);
		SineNode->Input.Connect(0, TimeNode);
		auto* WindVec = AddVecParam(Mat, TEXT("MicroBreezeOffsetCm"), FLinearColor(0.08f, 0.05f, 0.02f, 0.0f), -520, 880);
		auto* WpoMul = AddExpr<UMaterialExpressionMultiply>(Mat, -220, 780);
		WpoMul->A.Connect(0, SineNode);
		WpoMul->B.Connect(0, WindVec);

		UMaterialEditorOnlyData* Ed = Mat->GetEditorOnlyData();
		Ed->FrontMaterial.Connect(0, QSwitch);
		Ed->WorldPositionOffset.Connect(0, WpoMul);
		Ed->AmbientOcclusion.Connect(1, OrmTex);

		FinalizeAndSaveMaterial(Mat);
		MasterMaterials.Add(TEXT("MM_Terra_BotanicalSSS"), Mat);
	}

	// 4. MM_Terra_ChitinIridescent (Insect Exoskeleton Structural Thin-Film Interference IOR 1.56)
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
		CineSlab->F0.Connect(0, ThinFilm);  // Output 0: Specular Color
		CineSlab->F90.Connect(1, ThinFilm); // Output 1: Edge Specular Color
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

	// 5. MM_Terra_BiolumFungi (Mycena chlorophos 520~530nm Cyan-Green Luciferin Natural Lumen GI Emitter)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_BiolumFungi"), TEXT("MM_Terra_BiolumFungi"));
		Mat->TwoSided = true;

		auto* BaseTex = AddTexParam(Mat, TEXT("BaseColorMap"), DefWhiteVT, -880, -280);
		auto* NormalTex = AddTexParam(Mat, TEXT("NormalMap"), DefNormalVT, -880, 20);
		auto* Luciferin525nm = AddVecParam(Mat, TEXT("Luciferin525nmColor"), FLinearColor(0.06f, 0.96f, 0.66f, 1.0f), -880, 280);
		auto* LuminanceGain = AddScalarParam(Mat, TEXT("BiolumLuminance"), 18.0f, -880, 480);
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

	// 6. MM_Terra_WaterDroplet (Pure Water IOR 1.333 Refractive Meniscus + Surface-Tension Oscillation WPO)
	{
		UMaterial* Mat = CreateOrResetMaterialAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_WaterDroplet"), TEXT("MM_Terra_WaterDroplet"));
		Mat->BlendMode = BLEND_Translucent;
		Mat->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
		Mat->RefractionMethod = RM_IndexOfRefraction;

		auto* ZeroAlbedo = AddExpr<UMaterialExpressionConstant3Vector>(Mat, -720, -240);
		ZeroAlbedo->Constant = FLinearColor(0.0f, 0.0f, 0.0f, 1.0f);
		auto* PureWaterF0 = AddScalarParam(Mat, TEXT("PureWaterF0"), 0.02006f, -720, -80); // ((1.333-1)/(1.333+1))^2
		auto* PureWaterRough = AddScalarParam(Mat, TEXT("MeniscusRoughness"), 0.012f, -720, 40);
		auto* PureWaterMFP = AddVecParam(Mat, TEXT("PureWaterMFPCm"), FLinearColor(24.0f, 28.0f, 32.0f, 1.0f), -720, 180);
		auto* PureWaterIOR = AddScalarParam(Mat, TEXT("PureWaterIOR"), 1.333f, -240, 460);

		auto* CineSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -320, -100);
		CineSlab->SubSurfaceType = MSS_SimpleVolume;
		CineSlab->DiffuseAlbedo.Connect(0, ZeroAlbedo);
		CineSlab->F0.Connect(0, PureWaterF0);
		CineSlab->Roughness.Connect(0, PureWaterRough);
		CineSlab->SSSMFP.Connect(0, PureWaterMFP);

		auto* DevSlab = AddExpr<UMaterialExpressionSubstrateSlabBSDF>(Mat, -320, 200);
		DevSlab->SubSurfaceType = MSS_SimpleVolume;
		DevSlab->DiffuseAlbedo.Connect(0, ZeroAlbedo);
		DevSlab->F0.Connect(0, PureWaterF0);
		DevSlab->Roughness.Connect(0, PureWaterRough);
		DevSlab->SSSMFP.Connect(0, PureWaterMFP);

		auto* QSwitch = AddExpr<UMaterialExpressionQualitySwitch>(Mat, 40, 20);
		QSwitch->Default.Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Epic].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::High].Connect(0, CineSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Medium].Connect(0, DevSlab);
		QSwitch->Inputs[EMaterialQualityLevel::Low].Connect(0, DevSlab);

		// Capillary Surface-Tension Oscillation WPO
		auto* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -720, 560);
		auto* FreqParam = AddScalarParam(Mat, TEXT("CapillaryFrequency"), 6.283f, -720, 680);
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

	// Build and bind Material Instances (`MI_<Code>`) for all imported specimens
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
		else if (Spec.Domain == TEXT("FLORA"))
		{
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

		// Discover any textures imported into the same folder as the specimen StaticMesh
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
			else if (!Tex->SRGB || Lower.Contains(TEXT("rough")) || Lower.Contains(TEXT("arm")) || Lower.Contains(TEXT("orm")))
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
		UMaterialEditingLibrary::UpdateMaterialInstance(MIC);
		SavePackageDirect(MIC->GetOutermost(), MIC);

		// Bind Substrate Material Instance to all material slots of the imported real-scan StaticMesh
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
		UE_LOG(
			LogTerraEditorPipeline,
			Error,
			TEXT("Expected >= 15 imported real-scan specimen meshes before building WS_01 maps, found %d."),
			MeshByCode.Num());
		return false;
	}

	UMaterialInterface* WaterDropletMat = Cast<UMaterialInterface>(
		UEditorAssetLibrary::LoadAsset(TEXT("/Game/TerraScale/Materials/MM_Terra_WaterDroplet")));
	UStaticMesh* EngineSphereForWaterMeniscus = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));

	auto ConfigureDocumentaryLightingAndPostProcess = [](UWorld* World)
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		// BBC The Green Planet natural morning sunlight (restrained physical illuminance, crisp macro shadows)
		ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(
			ADirectionalLight::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 0.0, 1200.0),
			FRotator(-38.0f, -42.0f, 0.0f),
			SpawnParams);
		if (Sun && Sun->GetLightComponent())
		{
			Sun->SetActorLabel(TEXT("Terra_DocumentarySunLight"));
			Sun->GetLightComponent()->SetMobility(EComponentMobility::Movable);
			Sun->GetLightComponent()->SetIntensity(8.5f);
			Sun->GetLightComponent()->SetLightColor(FLinearColor(1.0f, 0.965f, 0.91f));
		}

		AActor* SkyAtmosHost = World->SpawnActor<AActor>(
			AActor::StaticClass(),
			FVector::ZeroVector, // Centered on (0,0,0) planet center!
			FRotator::ZeroRotator,
			SpawnParams);
		if (SkyAtmosHost)
		{
			SkyAtmosHost->SetActorLabel(TEXT("Terra_SmallEarthAtmosphere"));
			USkyAtmosphereComponent* SkyAtmos = NewObject<USkyAtmosphereComponent>(SkyAtmosHost, TEXT("SkyAtmosphere"));
			SkyAtmos->TransformMode = ESkyAtmosphereTransformMode::PlanetCenterAtComponentTransform;
			SkyAtmos->BottomRadius = 10.0f; // 10.0 km Small Earth physical radius!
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
			PPV->Settings.bOverride_AutoExposureMethod = true;
			PPV->Settings.AutoExposureMethod = AEM_Histogram;
			PPV->Settings.bOverride_AutoExposureMinBrightness = true;
			PPV->Settings.AutoExposureMinBrightness = -2.5f; // Smooth Karst Cave dark adaptation
			PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
			PPV->Settings.AutoExposureMaxBrightness = 14.0f;
			PPV->Settings.bOverride_AutoExposureSpeedUp = true;
			PPV->Settings.AutoExposureSpeedUp = 2.4f;
			PPV->Settings.bOverride_AutoExposureSpeedDown = true;
			PPV->Settings.AutoExposureSpeedDown = 1.1f;
			PPV->Settings.bOverride_BloomIntensity = true;
			PPV->Settings.BloomIntensity = 0.18f; // Restrained documentary optics, no exaggerated sci-fi bloom
			PPV->Settings.bOverride_DynamicGlobalIlluminationMethod = true;
			PPV->Settings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
			PPV->Settings.bOverride_ReflectionMethod = true;
			PPV->Settings.ReflectionMethod = EReflectionMethod::Lumen;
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
	// Seamless One-Take Vertical Slice:
	//   BM_01 Temperate Forest & Basalt Hill (+ Covered Micro-Dungeon + Vivarium Sanctuary)
	//   <-> Sinkhole Portal & Lumen-Occluded BM_07 Subterranean Karst Cave (Mycena 525nm GI, Stalactite Drip, Calcite)
	//   <-> Upwelling BM_09 Freshwater Waterlily Wetland
	// =========================================================================
	{
		UWorld* World = UEditorLoadingAndSavingUtils::NewBlankMap(false);
		if (!World)
		{
			return false;
		}
		World->GetWorldSettings()->DefaultGameMode = ATerraGameMode::StaticClass();
		ConfigureDocumentaryLightingAndPostProcess(World);

		UStaticMesh* BasaltMesh = MeshByCode.FindRef(TEXT("RK_01"));
		UStaticMesh* MossRockMesh = MeshByCode.FindRef(TEXT("RK_02"));
		UStaticMesh* OakStumpMesh = MeshByCode.FindRef(TEXT("FL_04"));
		UStaticMesh* BarkMesh = MeshByCode.FindRef(TEXT("FL_03"));
		UStaticMesh* FernMesh = MeshByCode.FindRef(TEXT("FL_02"));
		UStaticMesh* MossCarpetMesh = MeshByCode.FindRef(TEXT("FL_01"));
		UStaticMesh* ForestLitterMesh = MeshByCode.FindRef(TEXT("FL_06"));
		UStaticMesh* StalactiteMesh = MeshByCode.FindRef(TEXT("MN_04"));
		UStaticMesh* CalciteMesh = MeshByCode.FindRef(TEXT("MN_01"));
		UStaticMesh* QuartzMesh = MeshByCode.FindRef(TEXT("MN_02"));
		UStaticMesh* CaveRockMesh = MeshByCode.FindRef(TEXT("MN_03")) ? MeshByCode.FindRef(TEXT("MN_03")) : BasaltMesh;
		UStaticMesh* MycenaMesh = MeshByCode.FindRef(TEXT("FG_01"));
		UStaticMesh* WaterlilyMesh = MeshByCode.FindRef(TEXT("FL_05"));

		// 1. Curved Spherical Crust Mosaic (R = 10 km curvature across BM_01 hill, BM_07 sinkhole rim & cavern floor, BM_09 wetland basin)
		TArray<FTransform> BasaltCrustTransforms;
		for (int32 GX = -6; GX <= 6; ++GX)
		{
			for (int32 GY = -6; GY <= 8; ++GY)
			{
				const double XCm = GX * 320.0;
				const double YCm = GY * 320.0;
				// Sinkhole opening centered near (0, 640) dropping into BM_07 Karst Cave
				const double DistToSinkhole = FVector2D(XCm, YCm - 640.0).Size();
				if (DistToSinkhole < 260.0)
				{
					continue; // Open sinkhole throat into Karst Cave!
				}
				// Gentle BM_09 wetland depression for Y > 1400
				const double AltOffset = (YCm > 1350.0) ? -140.0 : 0.0;
				const FVector Pos = CrustPositionOn10KmSphere(XCm, YCm, AltOffset - 45.0);
				BasaltCrustTransforms.Add(FTransform(
					AlignRotatorToSphereUp(Pos, static_cast<float>((GX * 37 + GY * 53) % 360)),
					Pos,
					FVector(4.5, 4.5, 1.4)));
			}
		}
		SpawnHismCluster(World, TEXT("WS01_BM01_SphericalBasaltCrust_HISM"), BasaltMesh, BasaltCrustTransforms);

		// 2. BM_01 Dewy Temperate Forest & Columnar Basalt Hill
		TArray<FTransform> StumpTransforms;
		TArray<FTransform> FernTransforms;
		TArray<FTransform> MossTransforms;
		TArray<FTransform> BarkTransforms;
		TArray<FTransform> LitterTransforms;

		StumpTransforms.Add(FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(-280.0, 120.0), 15.0f), CrustPositionOn10KmSphere(-280.0, 120.0), FVector::OneVector));
		StumpTransforms.Add(FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(340.0, -180.0), 140.0f), CrustPositionOn10KmSphere(340.0, -180.0), FVector::OneVector));

		for (int32 i = 0; i < 18; ++i)
		{
			const double Angle = i * 0.35;
			const double Rad = 160.0 + (i % 4) * 110.0;
			const double FX = FMath::Cos(Angle) * Rad;
			const double FY = FMath::Sin(Angle) * Rad - 120.0;
			const FVector FPos = CrustPositionOn10KmSphere(FX, FY);
			FernTransforms.Add(FTransform(AlignRotatorToSphereUp(FPos, i * 29.0f), FPos, FVector::OneVector));
			MossTransforms.Add(FTransform(AlignRotatorToSphereUp(FPos, i * 47.0f), FPos, FVector::OneVector));
			if (ForestLitterMesh && (i % 3 == 0))
			{
				LitterTransforms.Add(FTransform(AlignRotatorToSphereUp(FPos, i * 61.0f), FPos, FVector::OneVector));
			}
		}

		// Micro-Dungeon Bark Canopy Arch at (110, 90) with 2.4 cm micro ceiling clearance
		const FVector MicroDungeonOrigin = CrustPositionOn10KmSphere(110.0, 90.0, 0.0);
		BarkTransforms.Add(FTransform(
			AlignRotatorToSphereUp(CrustPositionOn10KmSphere(110.0, 90.0, 2.4), 90.0f),
			CrustPositionOn10KmSphere(110.0, 90.0, 2.4),
			FVector(1.0, 1.0, 1.0)));
		MossTransforms.Add(FTransform(
			AlignRotatorToSphereUp(MicroDungeonOrigin, 0.0f),
			MicroDungeonOrigin,
			FVector::OneVector));

		SpawnHismCluster(World, TEXT("WS01_BM01_OakStumps_HISM"), OakStumpMesh, StumpTransforms);
		SpawnHismCluster(World, TEXT("WS01_BM01_WoodlandFerns_HISM"), FernMesh, FernTransforms);
		SpawnHismCluster(World, TEXT("WS01_BM01_PolytrichumMoss_HISM"), MossCarpetMesh, MossTransforms);
		SpawnHismCluster(World, TEXT("WS01_BM01_WeatheredBark_HISM"), BarkMesh, BarkTransforms);
		if (ForestLitterMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM01_ForestLitter_HISM"), ForestLitterMesh, LitterTransforms);
		}

		// Covered Micro-Dungeon Volume (EC-01 overhead expansion blocker + high-value Ant-Aphid Symbiosis Eureka & Territorial Ladybug)
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ATerraMicroDungeonCeilingVolume* MicroDungeon = World->SpawnActor<ATerraMicroDungeonCeilingVolume>(
			ATerraMicroDungeonCeilingVolume::StaticClass(),
			CrustPositionOn10KmSphere(110.0, 90.0, 1.2),
			AlignRotatorToSphereUp(MicroDungeonOrigin, 0.0f),
			SP);
		if (MicroDungeon)
		{
			MicroDungeon->SetActorLabel(TEXT("WS01_BM01_BarkCrevice_MicroDungeonCeiling"));
			MicroDungeon->InteriorClearanceHeightCm = 2.4f;
		}

		SpawnDynamicSpecimen(World, TEXT("CR_03"), CrustPositionOn10KmSphere(108.0, 89.0, 0.1), 20.0f, true, TEXT("WS01_BM01_Eureka_CarpenterAnt_CR03"));
		SpawnDynamicSpecimen(World, TEXT("CR_02"), CrustPositionOn10KmSphere(109.2, 89.6, 0.1), -40.0f, true, TEXT("WS01_BM01_Eureka_HoneydewSymbiont_CR02"));
		SpawnDynamicSpecimen(World, TEXT("CR_14"), CrustPositionOn10KmSphere(116.0, 93.0, 0.1), 180.0f, false, TEXT("WS01_BM01_Territorial_Beetle_CR14"));

		// Swallowtail Butterfly Swarm over BM_01 Forest Meadow
		ATerraButterflySwarmActor* Swarm = World->SpawnActor<ATerraButterflySwarmActor>(
			ATerraButterflySwarmActor::StaticClass(),
			CrustPositionOn10KmSphere(-80.0, 180.0, 190.0),
			AlignRotatorToSphereUp(CrustPositionOn10KmSphere(-80.0, 180.0, 190.0), 0.0f),
			SP);
		if (Swarm)
		{
			Swarm->SetActorLabel(TEXT("WS01_BM01_SwallowtailSwarm_CR01"));
			if (UStaticMesh* ButterflyMesh = MeshByCode.FindRef(TEXT("CR_01")))
			{
				Swarm->SwarmHismComponent->SetStaticMesh(ButterflyMesh);
				Swarm->PopulateSwarmInstances(48);
			}
		}

		// 3. BM_07 Subterranean Karst Cave (Beneath Sinkhole at Y = 640..1250, Altitude = -520 cm, Lumen Exterior Light Occluded)
		TArray<FTransform> CaveFloorAndVaultTransforms;
		for (int32 CX = -3; CX <= 3; ++CX)
		{
			for (int32 CY = 2; CY <= 5; ++CY)
			{
				const double XCm = CX * 260.0;
				const double YCm = CY * 260.0 + 120.0;
				// Cave floor
				const FVector FloorPos = CrustPositionOn10KmSphere(XCm, YCm, -540.0);
				CaveFloorAndVaultTransforms.Add(FTransform(AlignRotatorToSphereUp(FloorPos, CX * 45.0f), FloorPos, FVector(3.8, 3.8, 1.2)));
				// Cave Lumen-occluding roof vault (leaving sinkhole shaft open at CX==0, CY==2)
				if (!(CX == 0 && CY == 2))
				{
					const FVector RoofPos = CrustPositionOn10KmSphere(XCm, YCm, -40.0);
					CaveFloorAndVaultTransforms.Add(FTransform(AlignRotatorToSphereUp(RoofPos, CY * 60.0f), RoofPos, FVector(4.0, 4.0, 1.5)));
				}
			}
		}
		SpawnHismCluster(World, TEXT("WS01_BM07_KarstCaveVaultAndFloor_HISM"), CaveRockMesh, CaveFloorAndVaultTransforms);

		ATerraKarstCaveZoneVolume* CaveZone = World->SpawnActor<ATerraKarstCaveZoneVolume>(
			ATerraKarstCaveZoneVolume::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 960.0, -290.0),
			AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 960.0, -290.0), 0.0f),
			SP);
		if (CaveZone)
		{
			CaveZone->SetActorLabel(TEXT("WS01_BM07_KarstCave_LumenOcclusionAndDarkAdaptation"));
		}

		// Hanging Karst Stalactites (MN_04) + Exact Socket_DripTip Water Droplets (PH_301) + Calcite (MN_01) + Quartz (MN_02) + Bioluminescent Mycena (FG_01)
		TArray<FTransform> CalciteTransforms;
		TArray<FTransform> QuartzTransforms;
		for (int32 SIdx = 0; SIdx < 4; ++SIdx)
		{
			const double SX = -180.0 + SIdx * 120.0;
			const double SY = 860.0 + (SIdx % 2) * 140.0;
			const FVector StalPos = CrustPositionOn10KmSphere(SX, SY, -140.0);
			if (StalactiteMesh)
			{
				AStaticMeshActor* StalActor = World->SpawnActor<AStaticMeshActor>(
					AStaticMeshActor::StaticClass(),
					StalPos,
					AlignRotatorToSphereUp(StalPos, SIdx * 72.0f),
					SP);
				if (StalActor && StalActor->GetStaticMeshComponent())
				{
					StalActor->SetActorLabel(FString::Printf(TEXT("WS01_BM07_KarstStalactite_MN04_%d"), SIdx));
					StalActor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Static);
					StalActor->GetStaticMeshComponent()->SetStaticMesh(StalactiteMesh);

					FVector DripSpawnWorld = StalPos;
					if (StalActor->GetStaticMeshComponent()->DoesSocketExist(TEXT("Socket_DripTip")))
					{
						DripSpawnWorld = StalActor->GetStaticMeshComponent()->GetSocketLocation(TEXT("Socket_DripTip"));
					}

					ATerraWaterDropletActor* Droplet = World->SpawnActor<ATerraWaterDropletActor>(
						ATerraWaterDropletActor::StaticClass(),
						DripSpawnWorld,
						AlignRotatorToSphereUp(DripSpawnWorld, 0.0f),
						SP);
					if (Droplet)
					{
						Droplet->SetActorLabel(FString::Printf(TEXT("WS01_BM07_PH301_WaterDroplet_%d"), SIdx));
						Droplet->DropletDiameterMm = 6.0f;
						Droplet->FallDistanceCm = 360.0f;
						if (EngineSphereForWaterMeniscus)
						{
							Droplet->DropletMeshComponent->SetStaticMesh(EngineSphereForWaterMeniscus);
							Droplet->DropletMeshComponent->SetRelativeScale3D(FVector(0.006)); // 6.0 mm physical meniscus
							if (WaterDropletMat)
							{
								Droplet->DropletMeshComponent->SetMaterial(0, WaterDropletMat);
							}
						}
					}
				}
			}

			const FVector CaveFloorClusterPos = CrustPositionOn10KmSphere(SX, SY, -515.0);
			CalciteTransforms.Add(FTransform(AlignRotatorToSphereUp(CaveFloorClusterPos, SIdx * 40.0f), CaveFloorClusterPos, FVector::OneVector));
			if (QuartzMesh)
			{
				const FVector QPos = CrustPositionOn10KmSphere(SX + 35.0, SY + 28.0, -515.0);
				QuartzTransforms.Add(FTransform(AlignRotatorToSphereUp(QPos, SIdx * 85.0f), QPos, FVector::OneVector));
			}

			// Mycena chlorophos 525nm bioluminescent cluster illuminating Calcite prisms (Eureka!)
			if (MycenaMesh)
			{
				SpawnDynamicSpecimen(
					World,
					TEXT("FG_01"),
					CrustPositionOn10KmSphere(SX + 8.0, SY - 6.0, -514.0),
					SIdx * 55.0f,
					true,
					FString::Printf(TEXT("WS01_BM07_BiolumMycena_FG01_%d"), SIdx));
			}
		}
		SpawnHismCluster(World, TEXT("WS01_BM07_CalciteClusters_MN01_HISM"), CalciteMesh, CalciteTransforms);
		if (QuartzMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM07_QuartzClusters_MN02_HISM"), QuartzMesh, QuartzTransforms);
		}

		// 4. BM_09 Upwelling Freshwater Waterlily Wetland (Y = 1450..2200, Altitude = -135 cm)
		TArray<FTransform> WetlandRockTransforms;
		TArray<FTransform> WaterlilyTransforms;
		for (int32 WIdx = 0; WIdx < 12; ++WIdx)
		{
			const double WX = -320.0 + (WIdx % 4) * 210.0;
			const double WY = 1520.0 + (WIdx / 4) * 220.0;
			const FVector PadPos = CrustPositionOn10KmSphere(WX, WY, -130.0);
			if (WaterlilyMesh)
			{
				WaterlilyTransforms.Add(FTransform(AlignRotatorToSphereUp(PadPos, WIdx * 33.0f), PadPos, FVector::OneVector));
			}
			if (MossRockMesh && (WIdx % 2 == 0))
			{
				const FVector RPos = CrustPositionOn10KmSphere(WX + 75.0, WY - 45.0, -135.0);
				WetlandRockTransforms.Add(FTransform(AlignRotatorToSphereUp(RPos, WIdx * 51.0f), RPos, FVector(1.4, 1.4, 1.2)));
			}
		}
		if (WaterlilyMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM09_WaterlilyRosettes_FL05_HISM"), WaterlilyMesh, WaterlilyTransforms);
		}
		if (MossRockMesh)
		{
			SpawnHismCluster(World, TEXT("WS01_BM09_WetlandMossLimestone_RK02_HISM"), MossRockMesh, WetlandRockTransforms);
		}

		SpawnDynamicSpecimen(World, TEXT("CR_16"), CrustPositionOn10KmSphere(-110.0, 1740.0, -128.0), 35.0f, true, TEXT("WS01_BM09_Eureka_TreeFrog_CR16"));
		SpawnDynamicSpecimen(World, TEXT("CR_08"), CrustPositionOn10KmSphere(95.0, 1820.0, -132.0), -65.0f, false, TEXT("WS01_BM09_FreshwaterCrustacean_CR08"));

		// 5. Base Vivarium Sanctuary Zone & PlayerStart
		const FVector SanctuaryPos = CrustPositionOn10KmSphere(-220.0, -220.0, 90.0);
		ATerraVivariumSanctuaryVolume* Sanctuary = World->SpawnActor<ATerraVivariumSanctuaryVolume>(
			ATerraVivariumSanctuaryVolume::StaticClass(),
			SanctuaryPos,
			AlignRotatorToSphereUp(SanctuaryPos, 0.0f),
			SP);
		if (Sanctuary)
		{
			Sanctuary->SetActorLabel(TEXT("WS01_BaseVivariumSanctuary"));
		}

		const FVector StartPos = CrustPositionOn10KmSphere(0.0, -160.0, 115.0);
		APlayerStart* PStart = World->SpawnActor<APlayerStart>(
			APlayerStart::StaticClass(),
			StartPos,
			AlignRotatorToSphereUp(StartPos, 90.0f),
			SP);
		if (PStart)
		{
			PStart->SetActorLabel(TEXT("WS01_PlayerStart"));
		}

		if (!UEditorLoadingAndSavingUtils::SaveMap(World, TEXT("/Game/TerraScale/Maps/L_WS01_VerticalSlice")))
		{
			UE_LOG(LogTerraEditorPipeline, Error, TEXT("Failed to save /Game/TerraScale/Maps/L_WS01_VerticalSlice"));
			return false;
		}
	}

	// =========================================================================
	// MAP 2: /Game/TerraScale/Maps/L_Dev_Sandbox (10-Second Rapid Verification Arena)
	// =========================================================================
	{
		UWorld* SandboxWorld = UEditorLoadingAndSavingUtils::NewBlankMap(false);
		if (!SandboxWorld)
		{
			return false;
		}
		SandboxWorld->GetWorldSettings()->DefaultGameMode = ATerraGameMode::StaticClass();
		ConfigureDocumentaryLightingAndPostProcess(SandboxWorld);

		UStaticMesh* BasaltMesh = MeshByCode.FindRef(TEXT("RK_01"));
		UStaticMesh* FernMesh = MeshByCode.FindRef(TEXT("FL_02"));
		UStaticMesh* CalciteMesh = MeshByCode.FindRef(TEXT("MN_01"));
		UStaticMesh* StalactiteMesh = MeshByCode.FindRef(TEXT("MN_04"));
		UStaticMesh* BarkMesh = MeshByCode.FindRef(TEXT("FL_03"));

		TArray<FTransform> FloorTransforms;
		for (int32 GX = -2; GX <= 2; ++GX)
		{
			for (int32 GY = -2; GY <= 2; ++GY)
			{
				const FVector Pos = CrustPositionOn10KmSphere(GX * 280.0, GY * 280.0, -40.0);
				FloorTransforms.Add(FTransform(AlignRotatorToSphereUp(Pos, 0.0f), Pos, FVector(4.0, 4.0, 1.2)));
			}
		}
		SpawnHismCluster(SandboxWorld, TEXT("Sandbox_SphericalBasaltDeck_HISM"), BasaltMesh, FloorTransforms);

		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		// Station 1: Optical Rack Focus & Eureka Lineup directly ahead (+Y)
		if (FernMesh)
		{
			TArray<FTransform> ForegroundFern = {FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 140.0), 0.0f), CrustPositionOn10KmSphere(0.0, 140.0), FVector::OneVector)};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_Station1_ForegroundFern_FL02"), FernMesh, ForegroundFern);
		}
		if (CalciteMesh)
		{
			TArray<FTransform> BackgroundCalcite = {FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 260.0), 25.0f), CrustPositionOn10KmSphere(0.0, 260.0), FVector::OneVector)};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_Station1_BackgroundCalcite_MN01"), CalciteMesh, BackgroundCalcite);
		}
		SpawnDynamicSpecimen(SandboxWorld, TEXT("FG_01"), CrustPositionOn10KmSphere(4.0, 258.0, 1.0), 0.0f, true, TEXT("Sandbox_Station1_EurekaMycena_FG01"));

		// Station 2: Stalactite Socket_DripTip + 6.0 mm Water Droplet Weber Bounce/Dive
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

		// Station 3: EC-01 2.2 cm Micro-Dungeon Ceiling Block + Ant-Aphid Symbiosis + Territorial Beetle
		const FVector MDPos = CrustPositionOn10KmSphere(130.0, 150.0, 1.1);
		if (BarkMesh)
		{
			TArray<FTransform> BarkRoof = {FTransform(AlignRotatorToSphereUp(CrustPositionOn10KmSphere(130.0, 150.0, 2.2), 90.0f), CrustPositionOn10KmSphere(130.0, 150.0, 2.2), FVector::OneVector)};
			SpawnHismCluster(SandboxWorld, TEXT("Sandbox_Station3_MicroDungeonBarkRoof_FL03"), BarkMesh, BarkRoof);
		}
		ATerraMicroDungeonCeilingVolume* SandboxMD = SandboxWorld->SpawnActor<ATerraMicroDungeonCeilingVolume>(
			ATerraMicroDungeonCeilingVolume::StaticClass(),
			MDPos,
			AlignRotatorToSphereUp(MDPos, 0.0f),
			SP);
		if (SandboxMD)
		{
			SandboxMD->SetActorLabel(TEXT("Sandbox_Station3_EC01_MicroDungeonCeiling_22mm"));
			SandboxMD->InteriorClearanceHeightCm = 2.2f;
		}
		SpawnDynamicSpecimen(SandboxWorld, TEXT("CR_03"), CrustPositionOn10KmSphere(128.0, 149.0, 0.1), 15.0f, true, TEXT("Sandbox_Station3_Ant_CR03"));
		SpawnDynamicSpecimen(SandboxWorld, TEXT("CR_02"), CrustPositionOn10KmSphere(129.0, 149.5, 0.1), -20.0f, true, TEXT("Sandbox_Station3_MicroSymbiont_CR02"));
		SpawnDynamicSpecimen(SandboxWorld, TEXT("CR_14"), CrustPositionOn10KmSphere(136.0, 154.0, 0.1), 180.0f, false, TEXT("Sandbox_Station3_TerritorialBeetle_CR14"));

		// Station 4: Vivarium Sanctuary Builder Right Beside Spawn
		ATerraVivariumSanctuaryVolume* SandboxSanctuary = SandboxWorld->SpawnActor<ATerraVivariumSanctuaryVolume>(
			ATerraVivariumSanctuaryVolume::StaticClass(),
			CrustPositionOn10KmSphere(0.0, 0.0, 80.0),
			AlignRotatorToSphereUp(CrustPositionOn10KmSphere(0.0, 0.0, 80.0), 0.0f),
			SP);
		if (SandboxSanctuary)
		{
			SandboxSanctuary->SetActorLabel(TEXT("Sandbox_Station4_VivariumSanctuary"));
		}

		const FVector StartPos = CrustPositionOn10KmSphere(0.0, -40.0, 105.0);
		APlayerStart* PStart = SandboxWorld->SpawnActor<APlayerStart>(
			APlayerStart::StaticClass(),
			StartPos,
			AlignRotatorToSphereUp(StartPos, 90.0f),
			SP);
		if (PStart)
		{
			PStart->SetActorLabel(TEXT("Sandbox_PlayerStart"));
		}

		if (!UEditorLoadingAndSavingUtils::SaveMap(SandboxWorld, TEXT("/Game/TerraScale/Maps/L_Dev_Sandbox")))
		{
			UE_LOG(LogTerraEditorPipeline, Error, TEXT("Failed to save /Game/TerraScale/Maps/L_Dev_Sandbox"));
			return false;
		}
	}

	UE_LOG(LogTerraEditorPipeline, Display, TEXT("Successfully assembled & saved L_WS01_VerticalSlice and L_Dev_Sandbox."));
	return true;
#else
	return false;
#endif
}
