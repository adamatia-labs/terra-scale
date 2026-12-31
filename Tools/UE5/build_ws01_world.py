#!/usr/bin/env python3
"""
TERRA SCALE (Small Earth v2.4) — Step 3 Headless 4K Substrate Materials & WS_01 World Assembler
Invoked via: UnrealEditor-Cmd terrascale.uproject -run=pythonscript -script=.../Tools/UE5/build_ws01_world.py -AllowCommandletRendering

Multi-PC Default 4K Behavior:
  - Always ensures the 7 Master Substrate Materials (`MM_Terra_*`, including 4K Alpha-Cutout BotanicalSSS and
    4K 16-bit Nanite-Tessellated SphericalBiomeCrust) and multi-slot Specimen Material Instances (`MI_*`)
    exist and are bound onto the locally pulled `/Game/TerraScale/Specimens/...` 4K StaticMeshes.
  - Builds `/Game/TerraScale/Maps/L_WS01_VerticalSlice` and `/Game/TerraScale/Maps/L_Dev_Sandbox` automatically
    if either `.umap` is missing on disk OR if `TERRA_REBUILD_MAPS=1` is set in the environment (preserving
    any manual level edits committed across PCs by default!).
"""

import os
import sys
import unreal


def main() -> int:
    unreal.log("[TerraStep3Builder] Building/binding 7 Master Substrate Materials (4K SVT + 16-bit Nanite Tessellation) & Multi-Slot Specimen Instances...")
    built_mat_count = unreal.TerraEditorPipelineLibrary.build_all_master_substrate_materials_and_instances()
    if built_mat_count < 7:
        raise RuntimeError(f"[TerraStep3Builder] Expected >= 7 Substrate Materials/Instances, got {built_mat_count}")
    unreal.log(f"[TerraStep3Builder] Built & bound {built_mat_count} Master Substrate Materials + Specimen Instances.")

    unreal.log("[TerraStep3Builder] Ensuring continuous GIS spherical terrain crust & IOR 1.333 wetland water meshes exist...")
    if not unreal.TerraEditorPipelineLibrary.ensure_gis_spherical_terrain_meshes():
        raise RuntimeError("[TerraStep3Builder] Failed to generate GIS spherical terrain & water meshes!")

    project_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
    ws01_umap = os.path.join(project_dir, "Content", "TerraScale", "Maps", "L_WS01_VerticalSlice.umap")
    sandbox_umap = os.path.join(project_dir, "Content", "TerraScale", "Maps", "L_Dev_Sandbox.umap")
    force_rebuild = os.environ.get("TERRA_REBUILD_MAPS", "0") == "1"

    if force_rebuild or (not os.path.exists(ws01_umap)) or (not os.path.exists(sandbox_umap)):
        unreal.log("[TerraStep3Builder] Assembling L_WS01_VerticalSlice (BM_01 <-> BM_07 <-> BM_09) & L_Dev_Sandbox...")
        ok_maps = unreal.TerraEditorPipelineLibrary.build_vertical_slice_and_dev_sandbox_maps()
        if not ok_maps:
            raise RuntimeError("[TerraStep3Builder] Failed to build or save L_WS01_VerticalSlice / L_Dev_Sandbox!")
    else:
        unreal.log("[TerraStep3Builder] Existing L_WS01_VerticalSlice.umap & L_Dev_Sandbox.umap detected (set TERRA_REBUILD_MAPS=1 to regenerate from scratch).")

    unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True)
    unreal.log("[TerraStep3Builder] SUCCESS: Master Substrate Materials, Specimen Bindings, and Playable Maps ready.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
