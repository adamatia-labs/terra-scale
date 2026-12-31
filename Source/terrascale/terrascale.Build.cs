// Copyright Epic Games, Inc. All Rights Reserved.

using System.IO;
using UnrealBuildTool;

public class terrascale : ModuleRules
{
	public terrascale(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicIncludePaths.AddRange(new string[]
		{
			ModuleDirectory,
			Path.Combine(ModuleDirectory, "Public")
		});

		PrivateIncludePaths.AddRange(new string[]
		{
			Path.Combine(ModuleDirectory, "Private")
		});

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"CinematicCamera",
			"UMG",
			"Slate",
			"SlateCore",
			"Json",
			"JsonUtilities",
			"Niagara",
			"PCG",
			"ControlRig",
			"PhysicsCore",
			"RenderCore",
			"RHI",
			"ImageCore"
		});

		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[]
			{
				"UnrealEd",
				"MaterialEditor",
				"EditorScriptingUtilities",
				"AssetTools",
				"AssetRegistry",
				"MeshDescription",
				"StaticMeshDescription",
				"MeshConversion"
			});
		}
	}
}
