#!/usr/bin/env python3
"""
TERRA SCALE (Small Earth v2.4) — Default 4K Un-Decimated Ground-Truth Remote Pull Client
Target: Unreal Engine 5.8 / 5.9 Editor Python (`UnrealEditor-Cmd -run=pythonscript`)

Default Ground-Truth Rules (`4K_UNDECIMATED_DIRECT`):
  1. Never settle for 1K / decimated WebGL meshes in UE5:
     - Pulls canonical `specimen_manifest.json`, museum/Micro-CT fauna & mineral scans (`CR_*`, `MN_*`, `FG_01`
       with verified `1:1 cm` sockets), and 16-bit hydro-enforced GIS DEM from `latest-specimens`.
     - Upgrades botanical & lithic specimens (`FL_01..05`, `RK_01..02`) directly from Poly Haven's REST API
       at FULL un-decimated photogrammetry triangle density (`41K ~ 362K tris`) + native `4K` DirectX normals
       (`nor_dx_4k`), native `4K` PNG Alpha Cutout masks (`alpha_4k.png`), and `16-bit` displacement (`disp_4k.png`).
     - Pulls & registers full-canopy forest trees (`TR_01` 1.76M-tri broadleaf canopy tree, `TR_02` 398K-tri pine),
       gnarled root archways (`TR_03` 225K-tri), mossy fallen logs (`TR_04` 155K-tri), shrubs (`FL_06`), and
       karst cliff faces (`RK_03`) into `specimen_manifest` so 100% of world flora/geology is scannable.
     - Pulls 3 dedicated `4K` seamless PBR ground surfaces (`forest_ground_04`, `mossy_rock`, `brown_mud_leaves_01`)
       with `16-bit` `4K` displacement maps for Nanite Terrain Tessellation (`/Game/TerraScale/Specimens/Surfaces4K/`).
  2. Stateless OS temp streaming (`tempfile.TemporaryDirectory()`): zero raw archives left on disk or in Git.
  3. Incremental SHA-256 + `qualityTier` ledger (`Saved/RemotePullLedger.json`): skips already-imported 4K assets.
  4. Direct `1 UU = 1 cm` socket assignment (`DO NOT multiply socketsCm by 100`).
"""

from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
import os
import shutil
import sys
import tempfile
import urllib.request
import zipfile

import unreal

RELEASE_API_URL = "https://api.github.com/repos/adamatia-labs/terra-scale-modelling/releases/tags/latest-specimens"
POLYHAVEN_FILES_API = "https://api.polyhaven.com/files"
USER_AGENT = "TerraScale-UE5-4KGroundTruthPull/2.4"
QUALITY_TIER = "4K_UNDECIMATED_CENTERED_V24"

# Many Poly Haven multi-variant glTFs arrange 3~6 separate variants in a wide studio showcase lineup/grid.
# Select & horizontally center the single best hero variant at (0, 0, 0) (or assemble a compact circular moss tuft)
# so every StaticMesh pivot is dead-center and sits flush on curved/sloped terrain with zero floating outer rocks!
HERO_NODE_BY_PH_ID = {
    "fern_02": "fern_02_b",
    "bark_debris_01": "bark_debris_01_b",
    "calathea_orbifolia_01": "calathea_orbifolia_01_a",
    "rock_moss_set_01": "rock_moss_set_01_rock05",
    "pine_sapling_small": "pine_sapling_small_a",
    "shrub_02": "shrub_02_a",
}

# Upgrade canonical 1K web-decimated specimens directly to raw Poly Haven 4K un-decimated photogrammetry
POLYHAVEN_4K_SPECIMEN_UPGRADES = {
    "SP_FLORA_FL01_MOSS_CARPET": {"ph_id": "moss_01", "want_disp": True},
    "SP_FLORA_FL02_WOODLAND_FERN": {"ph_id": "fern_02", "want_disp": True},
    "SP_FLORA_FL03_WEATHERED_BARK": {"ph_id": "bark_debris_01", "want_disp": False},
    "SP_FLORA_FL04_OAK_STUMP": {"ph_id": "tree_stump_01", "want_disp": False},
    "SP_FLORA_FL05_WATERLILY_ROSETTE": {"ph_id": "calathea_orbifolia_01", "want_disp": False},
    "SP_ROCK_RK01_BASALT_BOULDER": {"ph_id": "boulder_01", "want_disp": False},
    "SP_ROCK_RK02_WETLAND_MOSS_STONE": {"ph_id": "rock_moss_set_01", "want_disp": False},
}

# Canopy trees, root arches, fallen logs, understory shrubs & karst cliff walls (registered into Codex manifest!)
EXTRA_4K_ENVIRONMENT_SPECIMENS = [
    {
        "specimenId": "SP_FLORA_TR01_CANOPY_BROADLEAF",
        "creatureOrAssetCode": "TR_01",
        "ph_id": "tree_small_02",
        "mvpBiomeId": "BM_01_TEMPERATE_FOREST",
        "domain": "FLORA",
        "archetype": "ARCH_05_BOTANICAL_ELASTIC",
        "scientificName": "Quercus mongolica",
        "commonNameKR": "신갈나무 수관 교목",
        "commonNameEN": "Mongolian Canopy Oak",
        "optimalNotchMin": 1,
        "optimalNotchMax": 2,
        "focusPriorityTier": 3,
    },
    {
        "specimenId": "SP_FLORA_TR02_FOREST_PINE",
        "creatureOrAssetCode": "TR_02",
        "ph_id": "pine_sapling_small",
        "mvpBiomeId": "BM_01_TEMPERATE_FOREST",
        "domain": "FLORA",
        "archetype": "ARCH_05_BOTANICAL_ELASTIC",
        "scientificName": "Pinus densiflora",
        "commonNameKR": "적송 침엽 교목",
        "commonNameEN": "Japanese Red Pine",
        "optimalNotchMin": 1,
        "optimalNotchMax": 2,
        "focusPriorityTier": 3,
    },
    {
        "specimenId": "SP_FLORA_TR03_GNARLED_ROOT_ARCH",
        "creatureOrAssetCode": "TR_03",
        "ph_id": "root_cluster_01",
        "mvpBiomeId": "BM_01_TEMPERATE_FOREST",
        "domain": "FLORA",
        "archetype": "STATIC_NANITE_SPECIMEN",
        "scientificName": "Fagus crenata",
        "commonNameKR": "너도밤나무 노출 뿌리 아치",
        "commonNameEN": "Gnarled Beech Root Archway",
        "optimalNotchMin": 1,
        "optimalNotchMax": 4,
        "focusPriorityTier": 3,
    },
    {
        "specimenId": "SP_FLORA_TR04_FALLEN_MOSS_LOG",
        "creatureOrAssetCode": "TR_04",
        "ph_id": "dead_tree_trunk_02",
        "mvpBiomeId": "BM_01_TEMPERATE_FOREST",
        "domain": "FLORA",
        "archetype": "STATIC_NANITE_SPECIMEN",
        "scientificName": "Betula platyphylla",
        "commonNameKR": "고사목 이끼 통나무",
        "commonNameEN": "Fallen Mossy Birch Trunk",
        "optimalNotchMin": 1,
        "optimalNotchMax": 4,
        "focusPriorityTier": 3,
    },
    {
        "specimenId": "SP_FLORA_FL06_WOODLAND_SHRUB",
        "creatureOrAssetCode": "FL_06",
        "ph_id": "shrub_02",
        "mvpBiomeId": "BM_01_TEMPERATE_FOREST",
        "domain": "FLORA",
        "archetype": "ARCH_05_BOTANICAL_ELASTIC",
        "scientificName": "Viburnum dilatatum",
        "commonNameKR": "산가막살나무 숲 관목",
        "commonNameEN": "Linden Viburnum Woodland Shrub",
        "optimalNotchMin": 1,
        "optimalNotchMax": 3,
        "focusPriorityTier": 3,
    },
    {
        "specimenId": "SP_ROCK_RK03_KARST_CLIFF_FACE",
        "creatureOrAssetCode": "RK_03",
        "ph_id": "rock_face_01",
        "mvpBiomeId": "BM_07_KARST_CAVE",
        "domain": "MINERAL_ROCK",
        "archetype": "STATIC_NANITE_SPECIMEN",
        "scientificName": "Karst Limestone Escarpment",
        "commonNameKR": "카르스트 석회암 절벽 노두",
        "commonNameEN": "Karst Limestone Cliff Outcrop",
        "chemicalFormula": "CaCO3",
        "optimalNotchMin": 1,
        "optimalNotchMax": 2,
        "focusPriorityTier": 3,
    },
]

# Dedicated 4K seamless PBR ground surfaces + 16-bit displacement for Nanite Tessellation terrain
POLYHAVEN_4K_TERRAIN_SURFACES = [
    {"surf_key": "SURF_BM01_FOREST_GROUND", "ph_id": "forrest_ground_01", "dest": "/Game/TerraScale/Specimens/Surfaces4K/ForrestGround01"},
    {"surf_key": "SURF_BM07_MOSSY_KARST", "ph_id": "mossy_rock", "dest": "/Game/TerraScale/Specimens/Surfaces4K/MossyRock"},
    {"surf_key": "SURF_BM09_WETLAND_MUD", "ph_id": "brown_mud_leaves_01", "dest": "/Game/TerraScale/Specimens/Surfaces4K/BrownMudLeaves01"},
]


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        while True:
            chunk = fp.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def fetch_json(url: str) -> dict:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=60) as resp:
        return json.loads(resp.read().decode("utf-8"))


def download_stream(url: str, dest_path: str) -> str:
    os.makedirs(os.path.dirname(dest_path), exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=180) as resp, open(dest_path, "wb") as out_fp:
        shutil.copyfileobj(resp, out_fp, length=1024 * 1024)
    return dest_path


def download_batch_parallel(tasks: list) -> None:
    if not tasks:
        return
    with ThreadPoolExecutor(max_workers=8) as pool:
        futures = [pool.submit(download_stream, url, dst) for (url, dst) in tasks]
        for fut in futures:
            fut.result()


def build_interchange_static_mesh_pipeline() -> unreal.InterchangeGenericAssetsPipeline:
    transient_pkg = unreal.find_object(None, "/Engine/Transient")
    pipeline = unreal.InterchangeGenericAssetsPipeline(transient_pkg, "TerraLossless4KScanPipeline")
    pipeline.set_editor_property("use_source_name_for_asset", True)
    pipeline.set_editor_property("scene_name_sub_folder", False)
    pipeline.set_editor_property("asset_type_sub_folders", False)
    pipeline.set_editor_property("import_offset_uniform_scale", 1.0)

    mesh_pipeline = pipeline.get_editor_property("mesh_pipeline")
    mesh_pipeline.set_editor_property("import_static_meshes", True)
    mesh_pipeline.set_editor_property("import_skeletal_meshes", False)
    mesh_pipeline.set_editor_property(
        "combine_static_meshes_behavior",
        unreal.InterchangeCombineStaticMeshesBehavior.ALL,
    )
    mesh_pipeline.set_editor_property("build_nanite", True)
    mesh_pipeline.set_editor_property("nanite_triangle_threshold", 0)
    mesh_pipeline.set_editor_property("collision", True)

    mat_pipeline = pipeline.get_editor_property("material_pipeline")
    if mat_pipeline is not None:
        mat_pipeline.set_editor_property("import_materials", False)
    return pipeline


def import_via_interchange(file_path: str, dest_content_dir: str, pipeline=None) -> list:
    if not unreal.EditorAssetLibrary.does_directory_exist(dest_content_dir):
        unreal.EditorAssetLibrary.make_directory(dest_content_dir)

    ic_mgr = unreal.InterchangeManager.get_interchange_manager_scripted()
    src_data = unreal.InterchangeManager.create_source_data(file_path)
    params = unreal.ImportAssetParameters()
    params.set_editor_property("is_automated", True)
    params.set_editor_property("replace_existing", True)
    if pipeline is not None:
        params.set_editor_property("override_pipelines", [unreal.SoftObjectPath(pipeline.get_path_name())])

    result = ic_mgr.import_asset(dest_content_dir, src_data, params)
    if isinstance(result, tuple):
        ok, imported_objs = result
    else:
        ok = bool(result)
        imported_objs = []

    if ok and not imported_objs:
        stem = os.path.splitext(os.path.basename(file_path))[0]
        expected_pkg = f"{dest_content_dir.rstrip('/')}/{stem}"
        if unreal.EditorAssetLibrary.does_asset_exist(expected_pkg):
            loaded_obj = unreal.EditorAssetLibrary.load_asset(expected_pkg)
            if loaded_obj is not None:
                imported_objs = [loaded_obj]

    if not ok and not imported_objs:
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", file_path)
        task.set_editor_property("destination_path", dest_content_dir)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", True)
        task.set_editor_property("save", True)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        imported_objs = list(task.get_editor_property("imported_object_paths") or [])
        resolved = []
        for p in imported_objs:
            obj = unreal.EditorAssetLibrary.load_asset(str(p))
            if obj:
                resolved.append(obj)
        return resolved

    return list(imported_objs)


def select_polyhaven_4k_textures(files_meta: dict, want_disp: bool) -> list:
    """
    Returns list of (channel_role, url, filename) for Unreal-native 4K textures:
      - Diffuse / *_diff -> 4k jpg (sRGB SVT)
      - nor_dx / *_nor_dx -> 4k jpg (Unreal DirectX Y-down Normal SVT!)
      - arm / *_arm (or Rough / *_rough) -> 4k jpg (Linear ORM SVT)
      - Alpha / *_alpha -> 4k png (Linear Alpha Cutout SVT!)
      - Displacement / *_disp -> 4k png (16-bit Linear Nanite Displacement)
    """
    selected = []
    has_arm = any(k.lower() == "arm" or k.lower().endswith("_arm") for k in files_meta.keys())

    for key, val in files_meta.items():
        if not isinstance(val, dict) or "4k" not in val:
            continue
        res4k = val["4k"]
        klow = key.lower()

        if klow == "diffuse" or klow.endswith("_diff"):
            entry = res4k.get("jpg") or res4k.get("png")
            if entry:
                selected.append(("diff", entry["url"], os.path.basename(entry["url"])))
        elif klow == "nor_dx" or klow.endswith("_nor_dx"):
            entry = res4k.get("jpg") or res4k.get("png")
            if entry:
                selected.append(("nor_dx", entry["url"], os.path.basename(entry["url"])))
        elif klow == "arm" or klow.endswith("_arm"):
            entry = res4k.get("jpg") or res4k.get("png")
            if entry:
                selected.append(("arm", entry["url"], os.path.basename(entry["url"])))
        elif (not has_arm) and (klow == "rough" or klow.endswith("_rough")):
            entry = res4k.get("jpg") or res4k.get("png")
            if entry:
                selected.append(("rough", entry["url"], os.path.basename(entry["url"])))
        elif klow == "alpha" or klow.endswith("_alpha"):
            entry = res4k.get("png") or res4k.get("jpg")
            if entry:
                selected.append(("alpha", entry["url"], os.path.basename(entry["url"])))
        elif want_disp and (klow == "displacement" or klow.endswith("_disp")):
            entry = res4k.get("png") or res4k.get("exr")
            if entry:
                selected.append(("disp16", entry["url"], os.path.basename(entry["url"])))

    return selected


def import_polyhaven_4k_model(
    ph_id: str,
    canonical_mesh_stem: str,
    dest_folder: str,
    want_disp: bool,
    tmp_dir: str,
    mesh_pipeline,
) -> tuple:
    """
    Streams un-decimated 4K Poly Haven model (.gltf + .bin) + 4K DirectX normals + 4K PNG alpha + 16-bit disp
    into OS temp and imports losslessly into `dest_folder`. Returns (static_mesh, bin_sha256, h16_asset_path).
    """
    files_meta = fetch_json(f"{POLYHAVEN_FILES_API}/{ph_id}")
    gltf_entry = files_meta["gltf"]["4k"]["gltf"]
    model_tmp = os.path.join(tmp_dir, f"ph_{ph_id}")
    os.makedirs(model_tmp, exist_ok=True)

    raw_gltf_path = os.path.join(model_tmp, f"{canonical_mesh_stem}.gltf")
    dl_tasks = [(gltf_entry["url"], raw_gltf_path)]

    bin_local_paths = []
    for rel_inc, inc_info in gltf_entry.get("include", {}).items():
        if rel_inc.endswith(".bin"):
            dst_bin = os.path.join(model_tmp, rel_inc)
            dl_tasks.append((inc_info["url"], dst_bin))
            bin_local_paths.append(dst_bin)

    tex_specs = select_polyhaven_4k_textures(files_meta, want_disp)
    tex_local_items = []
    for role, url, fname in tex_specs:
        # Tag 16-bit displacement filename explicitly so UE & C++ classify it as 16-bit linear heightmap
        if role == "disp16" and "16bit" not in fname.lower():
            base, ext = os.path.splitext(fname)
            fname = f"{base}_16bit{ext}"
        tex_stem = os.path.splitext(fname)[0]
        if unreal.EditorAssetLibrary.does_asset_exist(f"{dest_folder}/{tex_stem}"):
            continue
        dst_tex = os.path.join(model_tmp, "ue_tex4k", fname)
        dl_tasks.append((url, dst_tex))
        tex_local_items.append((role, dst_tex))

    download_batch_parallel(dl_tasks)

    # Strip glTF image/texture references so Interchange imports pure high-poly geometry while preserving MaterialSlotNames!
    with open(raw_gltf_path, "r", encoding="utf-8") as gfp:
        gltf_json = json.load(gfp)
    gltf_json.pop("images", None)
    gltf_json.pop("textures", None)
    for mat in gltf_json.get("materials", []):
        pbr = mat.get("pbrMetallicRoughness", {})
        pbr.pop("baseColorTexture", None)
        pbr.pop("metallicRoughnessTexture", None)
        mat.pop("normalTexture", None)
        mat.pop("occlusionTexture", None)

    # Normalize multi-variant studio showcase lineups into a centered hero mesh (or organic circular moss cushion)
    scenes = gltf_json.get("scenes", [])
    nodes = gltf_json.get("nodes", [])
    meshes = gltf_json.get("meshes", [])
    accessors = gltf_json.get("accessors", [])

    def compute_node_mesh_bounds(node_obj: dict):
        mi = node_obj.get("mesh")
        if mi is None or mi >= len(meshes):
            return None
        bmin = [1e9, 1e9, 1e9]
        bmax = [-1e9, -1e9, -1e9]
        for prim in meshes[mi].get("primitives", []):
            pos_acc_idx = prim.get("attributes", {}).get("POSITION")
            if pos_acc_idx is not None and pos_acc_idx < len(accessors):
                acc = accessors[pos_acc_idx]
                if "min" in acc and "max" in acc:
                    for axis in range(3):
                        bmin[axis] = min(bmin[axis], float(acc["min"][axis]))
                        bmax[axis] = max(bmax[axis], float(acc["max"][axis]))
        return (bmin, bmax) if bmin[0] <= bmax[0] else None

    if scenes and nodes:
        scene_nodes = scenes[0].get("nodes", [])
        if ph_id == "moss_01" and len(meshes) >= 6:
            # Replace 20cm straight X-axis parade line of 12 stems with an organic 42-stem circular moss cushion (~8 cm)
            tuft_nodes = []
            num_stems = 42
            for s_idx in range(num_stems):
                theta = s_idx * 2.39996323
                rad_m = 0.033 * math.sqrt(s_idx / float(num_stems))
                yaw = (s_idx * 1.917) % (2.0 * math.pi)
                sc_xz = 0.88 + 0.28 * ((s_idx * 7) % 5) / 4.0
                sc_y = 0.85 + 0.35 * (1.0 - s_idx / float(num_stems))
                tuft_nodes.append(
                    {
                        "name": f"moss_01_tuft_{s_idx:02d}",
                        "mesh": s_idx % len(meshes),
                        "translation": [round(rad_m * math.cos(theta), 6), 0.0, round(rad_m * math.sin(theta), 6)],
                        "rotation": [0.0, round(math.sin(yaw * 0.5), 6), 0.0, round(math.cos(yaw * 0.5), 6)],
                        "scale": [round(sc_xz, 4), round(sc_y, 4), round(sc_xz, 4)],
                    }
                )
            gltf_json["nodes"] = tuft_nodes
            scenes[0]["nodes"] = list(range(len(tuft_nodes)))
        else:
            wanted_name = HERO_NODE_BY_PH_ID.get(ph_id)
            chosen_idx = None
            if wanted_name:
                for ni in scene_nodes:
                    if nodes[ni].get("name") == wanted_name:
                        chosen_idx = ni
                        break
            if chosen_idx is None and len(scene_nodes) >= 1:
                chosen_idx = scene_nodes[0]
            if chosen_idx is not None and (wanted_name is not None or len(scene_nodes) == 1):
                hero_node = nodes[chosen_idx]
                hero_node.pop("translation", None)
                bnds = compute_node_mesh_bounds(hero_node)
                if bnds is not None:
                    bmin, bmax = bnds
                    cx = -0.5 * (bmin[0] + bmax[0])
                    cz = -0.5 * (bmin[2] + bmax[2])
                    if abs(cx) > 1e-4 or abs(cz) > 1e-4:
                        hero_node["translation"] = [round(cx, 6), 0.0, round(cz, 6)]
                scenes[0]["nodes"] = [chosen_idx]

    with open(raw_gltf_path, "w", encoding="utf-8") as gfp:
        json.dump(gltf_json, gfp)

    # Purge any legacy 1K textures in dest_folder so only crisp 4K textures remain
    if unreal.EditorAssetLibrary.does_directory_exist(dest_folder):
        for existing_asset in unreal.EditorAssetLibrary.list_assets(dest_folder, recursive=True):
            short_name = existing_asset.split("/")[-1].split(".")[0].lower()
            if short_name.endswith("_1k"):
                unreal.EditorAssetLibrary.delete_asset(existing_asset.split(".")[0])

    imported_mesh_objs = import_via_interchange(raw_gltf_path, dest_folder, mesh_pipeline)
    static_mesh = None
    for obj in imported_mesh_objs:
        if isinstance(obj, unreal.StaticMesh):
            static_mesh = obj
            break
    if static_mesh is None:
        for apath in unreal.EditorAssetLibrary.list_assets(dest_folder, recursive=True):
            loaded = unreal.EditorAssetLibrary.load_asset(apath)
            if isinstance(loaded, unreal.StaticMesh):
                static_mesh = loaded
                break
    if static_mesh is None:
        raise RuntimeError(f"[TerraRemotePull] Failed to import 4K StaticMesh for {ph_id} into {dest_folder}")

    h16_asset_path = ""
    for role, tex_disk_path in tex_local_items:
        tex_objs = import_via_interchange(tex_disk_path, dest_folder, None)
        for tobj in tex_objs:
            if isinstance(tobj, unreal.Texture2D):
                is_h16 = (role == "disp16")
                is_alpha = (role == "alpha")
                is_norm = (role == "nor_dx")
                is_linear_mask = role in ("arm", "rough", "alpha")
                unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(
                    tobj,
                    (not is_h16 and not is_alpha),
                    is_norm,
                    is_linear_mask,
                    is_h16,
                )
                if is_h16:
                    h16_asset_path = tobj.get_path_name().split(".")[0]

    enforced = enforce_4k_folder_texture_settings(dest_folder)
    if enforced["disp16"]:
        h16_asset_path = enforced["disp16"]

    bin_sha = sha256_file(bin_local_paths[0]) if bin_local_paths else sha256_file(raw_gltf_path)
    return static_mesh, bin_sha, h16_asset_path


def enforce_4k_folder_texture_settings(dest_folder: str) -> dict:
    """Ensures every 4K texture in dest_folder has exact UE 5.9 SVT / DirectX Normal / Linear Mask / 16-bit Height settings."""
    paths = {"diff": "", "nor_dx": "", "arm": "", "alpha": "", "disp16": ""}
    if not unreal.EditorAssetLibrary.does_directory_exist(dest_folder):
        return paths
    for apath in unreal.EditorAssetLibrary.list_assets(dest_folder, recursive=True):
        pkg_path = apath.split(".")[0]
        obj = unreal.EditorAssetLibrary.load_asset(pkg_path)
        if not isinstance(obj, unreal.Texture2D):
            continue
        low = obj.get_name().lower()
        is_h16 = ("16bit" in low) or low.endswith("_h") or ("_disp_" in low)
        is_norm = ("_nor_" in low) or ("normal" in low)
        is_alpha = ("_alpha_" in low) or low.endswith("_alpha")
        is_arm = ("_arm_" in low) or ("_orm_" in low) or ("_rough_" in low) or ("occlusion" in low)
        unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(
            obj,
            (not is_h16 and not is_alpha),
            is_norm,
            (is_arm or is_alpha),
            is_h16,
        )
        if "_4k" in low or not paths["diff"]:
            if is_h16:
                paths["disp16"] = pkg_path
            elif is_norm and ("nor_dx" in low or not paths["nor_dx"]):
                paths["nor_dx"] = pkg_path
            elif is_alpha:
                paths["alpha"] = pkg_path
            elif is_arm:
                paths["arm"] = pkg_path
            elif "_diff" in low or "diffuse" in low:
                paths["diff"] = pkg_path
    return paths


def import_polyhaven_4k_surface(surf_cfg: dict, tmp_dir: str, old_surfaces: dict) -> dict:
    surf_key = surf_cfg["surf_key"]
    ph_id = surf_cfg["ph_id"]
    dest_folder = surf_cfg["dest"]

    prev = old_surfaces.get(surf_key, {})
    if prev.get("phId") == ph_id and prev.get("sha256") and unreal.EditorAssetLibrary.does_directory_exist(dest_folder):
        enforced = enforce_4k_folder_texture_settings(dest_folder)
        if enforced["diff"] and enforced["nor_dx"] and enforced["disp16"]:
            unreal.log(f"[TerraRemotePull] Incremental VERIFIED & Enforced 4K Surface: {ph_id} -> {dest_folder}")
            return {
                "phId": ph_id,
                "qualityTier": QUALITY_TIER,
                "destFolder": dest_folder,
                "sha256": prev["sha256"],
                "diffAssetPath": enforced["diff"],
                "normalAssetPath": enforced["nor_dx"],
                "armAssetPath": enforced["arm"],
                "disp16AssetPath": enforced["disp16"],
            }

    unreal.log(f"[TerraRemotePull] Pulling 4K PBR Ground Surface + 16-bit Displacement: {ph_id} -> {dest_folder}")
    files_meta = fetch_json(f"{POLYHAVEN_FILES_API}/{ph_id}")
    tex_specs = select_polyhaven_4k_textures(files_meta, True)
    surf_tmp = os.path.join(tmp_dir, f"surf_{ph_id}")
    dl_tasks = []
    local_items = []
    for role, url, fname in tex_specs:
        if role == "disp16" and "16bit" not in fname.lower():
            base, ext = os.path.splitext(fname)
            fname = f"{base}_16bit{ext}"
        dst = os.path.join(surf_tmp, fname)
        dl_tasks.append((url, dst))
        local_items.append((role, dst))

    download_batch_parallel(dl_tasks)

    result_record = {"phId": ph_id, "qualityTier": QUALITY_TIER, "destFolder": dest_folder}
    for role, disk_path in local_items:
        if role == "diff":
            result_record["sha256"] = sha256_file(disk_path)
        objs = import_via_interchange(disk_path, dest_folder, None)
        for tobj in objs:
            if isinstance(tobj, unreal.Texture2D):
                is_h16 = (role == "disp16")
                is_norm = (role == "nor_dx")
                is_mask = role in ("arm", "rough", "alpha")
                unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(
                    tobj, (not is_h16), is_norm, is_mask, is_h16
                )
                pkg_path = tobj.get_path_name().split(".")[0]
                if role == "diff":
                    result_record["diffAssetPath"] = pkg_path
                elif role == "nor_dx":
                    result_record["normalAssetPath"] = pkg_path
                elif role in ("arm", "rough"):
                    result_record["armAssetPath"] = pkg_path
                elif role == "disp16":
                    result_record["disp16AssetPath"] = pkg_path

    return result_record


def main() -> int:
    project_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
    saved_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_saved_dir())
    ledger_path = os.path.join(saved_dir, "RemotePullLedger.json")
    manifest_save_dir = os.path.join(saved_dir, "RemoteSpecimens")
    os.makedirs(manifest_save_dir, exist_ok=True)
    local_manifest_path = os.path.join(manifest_save_dir, "specimen_manifest.json")

    use_4k_direct = os.environ.get("TERRA_LEGACY_1K", "0") != "1"

    old_ledger = {}
    if os.path.exists(ledger_path):
        try:
            with open(ledger_path, "r", encoding="utf-8") as fp:
                old_ledger = json.load(fp)
        except Exception as exc:
            unreal.log_warning(f"[TerraRemotePull] Ignoring unreadable RemotePullLedger.json: {exc}")

    unreal.log(f"[TerraRemotePull] Querying GitHub Release: {RELEASE_API_URL} (4K Direct Mode={use_4k_direct})")
    release_meta = fetch_json(RELEASE_API_URL)
    assets_by_name = {a["name"]: a for a in release_meta.get("assets", [])}
    if "specimen_manifest.json" not in assets_by_name or "ue5_ready_bundle.zip" not in assets_by_name:
        raise RuntimeError(f"[TerraRemotePull] Missing required release assets: {list(assets_by_name.keys())}")

    release_published_at = release_meta.get("published_at", "")
    mesh_pipeline = build_interchange_static_mesh_pipeline()
    new_ledger_entries = {}
    new_surface_entries = {}

    with tempfile.TemporaryDirectory(prefix="terra_ue5_4k_pull_") as tmp_dir:
        tmp_manifest = os.path.join(tmp_dir, "specimen_manifest.json")
        download_stream(assets_by_name["specimen_manifest.json"]["browser_download_url"], tmp_manifest)
        with open(tmp_manifest, "r", encoding="utf-8") as fp:
            manifest = json.load(fp)

        specimens = manifest.get("specimens", [])
        existing_ids = {s["specimenId"] for s in specimens}

        # Append the 6 4K Canopy Tree / Root Arch / Fallen Log / Shrub / Cliff specimens into the canonical manifest!
        if use_4k_direct:
            for extra in EXTRA_4K_ENVIRONMENT_SPECIMENS:
                if extra["specimenId"] not in existing_ids:
                    code = extra["creatureOrAssetCode"]
                    sid_low = extra["specimenId"].lower()
                    specimens.append(
                        {
                            "specimenId": extra["specimenId"],
                            "creatureOrAssetCode": code,
                            "mvpBiomeId": extra["mvpBiomeId"],
                            "domain": extra["domain"],
                            "archetype": extra["archetype"],
                            "scientificName": extra["scientificName"],
                            "commonNameKR": extra["commonNameKR"],
                            "commonNameEN": extra["commonNameEN"],
                            "chemicalFormula": extra.get("chemicalFormula", ""),
                            "physicalMetrics": {
                                "targetExtentMeters": 2.0,
                                "targetExtentCentimeters": 200.0,
                                "requiresArthropodSockets": False,
                                "tagStalactiteDripTip": False,
                            },
                            "opticalFocus": {
                                "optimalNotchMin": extra["optimalNotchMin"],
                                "optimalNotchMax": extra["optimalNotchMax"],
                                "recommendedOpticalZoom": 1.2,
                                "focusPriorityTier": extra["focusPriorityTier"],
                                "silenceAfterDiscovery": True,
                            },
                            "gameplayBinding": {"hostilityClass": "PASSIVE"},
                            "provenance": {
                                "source": "Poly Haven 4K Photogrammetry",
                                "assetId": extra["ph_id"],
                                "license": "CC0",
                            },
                            "outputs": {
                                "ue5GlbPath": f"meshes/SM_{code}_{sid_low}.glb",
                                "socketsCm": {},
                            },
                            "_directPolyHaven4k": {"ph_id": extra["ph_id"], "want_disp": False},
                        }
                    )

        old_entries = old_ledger.get("specimens", {})
        old_surfaces = old_ledger.get("surfaces4k", {})

        pending_bundle_specimens = []
        pending_ph4k_specimens = []

        for spec in specimens:
            spec_id = spec["specimenId"]
            out_block = spec.get("outputs", {})
            prev = old_entries.get(spec_id, {})
            cached_asset_path = prev.get("ue5ImportedAssetPath", "")

            ph_cfg = spec.get("_directPolyHaven4k") or (
                POLYHAVEN_4K_SPECIMEN_UPGRADES.get(spec_id) if use_4k_direct else None
            )

            if ph_cfg is not None:
                if (
                    prev.get("qualityTier") == QUALITY_TIER
                    and prev.get("polyHavenId") == ph_cfg["ph_id"]
                    and prev.get("ue5GlbSha256")
                    and len(prev.get("ue5GlbSha256", "")) == 64
                    and cached_asset_path
                    and unreal.EditorAssetLibrary.does_asset_exist(cached_asset_path)
                ):
                    out_block["ue5ImportedAssetPath"] = cached_asset_path
                    out_block["ue5GlbSha256"] = prev["ue5GlbSha256"]
                    if prev.get("ue5ImportedHeight16AssetPath"):
                        out_block["ue5ImportedHeight16AssetPath"] = prev["ue5ImportedHeight16AssetPath"]
                    phys = spec.setdefault("physicalMetrics", {})
                    phys["targetExtentCentimeters"] = prev.get("measuredMaxDimensionCm", 100.0)
                    phys["targetExtentMeters"] = round(phys["targetExtentCentimeters"] / 100.0, 4)
                    new_ledger_entries[spec_id] = prev
                    unreal.log(f"[TerraRemotePull] Incremental VERIFIED 4K Scan: {spec_id} -> {cached_asset_path}")
                else:
                    pending_ph4k_specimens.append((spec, ph_cfg))
            else:
                expected_sha = out_block.get("ue5GlbSha256", "")
                if (
                    expected_sha
                    and prev.get("ue5GlbSha256") == expected_sha
                    and cached_asset_path
                    and unreal.EditorAssetLibrary.does_asset_exist(cached_asset_path)
                ):
                    out_block["ue5ImportedAssetPath"] = cached_asset_path
                    if prev.get("ue5ImportedHeight16AssetPath"):
                        out_block["ue5ImportedHeight16AssetPath"] = prev["ue5ImportedHeight16AssetPath"]
                    new_ledger_entries[spec_id] = prev
                    unreal.log(f"[TerraRemotePull] Incremental VERIFIED Bundle Scan: {spec_id} -> {cached_asset_path}")
                else:
                    pending_bundle_specimens.append(spec)

        # 1. Pull GIS terrain DEM & any pending museum/Micro-CT bundle specimens
        terrain_cache_dir = os.path.join(manifest_save_dir, "terrain")
        os.makedirs(terrain_cache_dir, exist_ok=True)
        need_terrain_files = not os.path.exists(os.path.join(terrain_cache_dir, "heightmap_hydro_16bit.png"))

        if pending_bundle_specimens or need_terrain_files:
            tmp_bundle_zip = os.path.join(tmp_dir, "ue5_ready_bundle.zip")
            download_stream(assets_by_name["ue5_ready_bundle.zip"]["browser_download_url"], tmp_bundle_zip)
            extract_dir = os.path.join(tmp_dir, "bundle_extracted")
            with zipfile.ZipFile(tmp_bundle_zip, "r") as zf:
                zf.extractall(extract_dir)

            for tf_name in ("heightmap_hydro_16bit.png", "biome_weightmap.png", "planetary_anchors.json", "terrain_metadata.json"):
                src_tf = os.path.join(extract_dir, "terrain", tf_name)
                if os.path.exists(src_tf):
                    shutil.copy2(src_tf, os.path.join(terrain_cache_dir, tf_name))

            swarm_exr = os.path.join(extract_dir, "swarm", "T_CR01_Butterfly_VAT_Pos.exr")
            if os.path.exists(swarm_exr):
                import_via_interchange(swarm_exr, "/Game/TerraScale/Specimens/Swarm")

            for spec in pending_bundle_specimens:
                spec_id = spec["specimenId"]
                code = spec.get("creatureOrAssetCode") or spec.get("code") or "UNK"
                domain = spec.get("domain", "MINERAL_ROCK")
                out_block = spec.get("outputs", {})
                rel_glb = out_block.get("ue5GlbPath", "")
                rel_h16 = out_block.get("ue5HeightMap16BitPath") or ""
                expected_sha = out_block.get("ue5GlbSha256", "")

                glb_disk_path = os.path.join(extract_dir, rel_glb)
                actual_sha = sha256_file(glb_disk_path)
                if expected_sha and actual_sha.lower() != expected_sha.lower():
                    raise RuntimeError(f"[TerraRemotePull] SHA-256 mismatch on {spec_id}")

                dest_folder = f"/Game/TerraScale/Specimens/{domain}/{code}_{spec_id}"
                imported_objs = import_via_interchange(glb_disk_path, dest_folder, mesh_pipeline)

                static_mesh = None
                for obj in imported_objs:
                    if isinstance(obj, unreal.StaticMesh):
                        static_mesh = obj
                    elif isinstance(obj, unreal.Texture2D):
                        tname = obj.get_name().lower()
                        is_norm = ("nor" in tname) or ("normal" in tname)
                        is_mask = ("orm" in tname) or ("arm" in tname) or ("rough" in tname)
                        unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(obj, True, is_norm, is_mask, False)

                if static_mesh is None:
                    for apath in unreal.EditorAssetLibrary.list_assets(dest_folder, recursive=True):
                        loaded = unreal.EditorAssetLibrary.load_asset(apath)
                        if isinstance(loaded, unreal.StaticMesh):
                            static_mesh = loaded
                            break

                imported_h16_path = ""
                if rel_h16:
                    h16_disk_path = os.path.join(extract_dir, rel_h16)
                    if os.path.exists(h16_disk_path):
                        for hobj in import_via_interchange(h16_disk_path, dest_folder, None):
                            if isinstance(hobj, unreal.Texture2D):
                                unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(hobj, False, False, False, True)
                                imported_h16_path = hobj.get_path_name().split(".")[0]

                sockets_dict = out_block.get("socketsCm") or {}
                sock_names, sock_locs_cm = [], []
                for sname, coords in sockets_dict.items():
                    if isinstance(coords, (list, tuple)) and len(coords) >= 3:
                        sock_names.append(unreal.Name(sname))
                        sock_locs_cm.append(unreal.Vector(float(coords[0]), float(coords[1]), float(coords[2])))

                phys = spec.get("physicalMetrics") or {}
                expected_cm = float(phys.get("targetExtentCentimeters") or (float(phys.get("targetExtentMeters", 0.1)) * 100.0))
                if not unreal.TerraEditorPipelineLibrary.apply_lossless_nanite_and_direct_cm_sockets(
                    static_mesh, sock_names, sock_locs_cm, expected_cm
                ):
                    raise RuntimeError(f"[TerraRemotePull] Nanite/Socket guard failed on {spec_id}")

                mesh_pkg_path = static_mesh.get_path_name().split(".")[0]
                out_block["ue5ImportedAssetPath"] = mesh_pkg_path
                if imported_h16_path:
                    out_block["ue5ImportedHeight16AssetPath"] = imported_h16_path

                bounds = static_mesh.get_bounds()
                max_dim_cm = max(bounds.box_extent.x, bounds.box_extent.y, bounds.box_extent.z) * 2.0
                new_ledger_entries[spec_id] = {
                    "code": code,
                    "domain": domain,
                    "qualityTier": "MUSEUM_BUNDLE_LOSSLESS",
                    "ue5GlbSha256": actual_sha,
                    "ue5ImportedAssetPath": mesh_pkg_path,
                    "ue5ImportedHeight16AssetPath": imported_h16_path,
                    "measuredMaxDimensionCm": round(max_dim_cm, 4),
                    "targetExtentCm": round(expected_cm, 4),
                    "socketCount": len(sock_names),
                }

        # 2. Pull un-decimated 4K Poly Haven photogrammetry models (4K DirectX normals + 4K PNG Alpha + 16-bit Disp)
        for spec, ph_cfg in pending_ph4k_specimens:
            spec.pop("_directPolyHaven4k", None)
            spec_id = spec["specimenId"]
            code = spec.get("creatureOrAssetCode") or spec.get("code") or "UNK"
            domain = spec.get("domain", "FLORA")
            out_block = spec.setdefault("outputs", {})
            rel_glb = out_block.get("ue5GlbPath", f"meshes/SM_{code}_{spec_id.lower()}.glb")
            canonical_stem = os.path.splitext(os.path.basename(rel_glb))[0]
            dest_folder = f"/Game/TerraScale/Specimens/{domain}/{code}_{spec_id}"

            unreal.log(f"[TerraRemotePull] Pulling 4K Un-Decimated Photogrammetry: {ph_cfg['ph_id']} -> {dest_folder}/{canonical_stem}")
            static_mesh, bin_sha, h16_path = import_polyhaven_4k_model(
                ph_cfg["ph_id"],
                canonical_stem,
                dest_folder,
                bool(ph_cfg.get("want_disp", False)),
                tmp_dir,
                mesh_pipeline,
            )

            bounds = static_mesh.get_bounds()
            max_dim_cm = max(bounds.box_extent.x, bounds.box_extent.y, bounds.box_extent.z) * 2.0
            if not unreal.TerraEditorPipelineLibrary.apply_lossless_nanite_and_direct_cm_sockets(
                static_mesh, [], [], max_dim_cm
            ):
                raise RuntimeError(f"[TerraRemotePull] Nanite setup failed on 4K scan {spec_id}")

            mesh_pkg_path = static_mesh.get_path_name().split(".")[0]
            out_block["ue5ImportedAssetPath"] = mesh_pkg_path
            out_block["ue5GlbSha256"] = bin_sha
            if h16_path:
                out_block["ue5ImportedHeight16AssetPath"] = h16_path

            phys = spec.setdefault("physicalMetrics", {})
            phys["targetExtentCentimeters"] = round(max_dim_cm, 4)
            phys["targetExtentMeters"] = round(max_dim_cm / 100.0, 4)

            new_ledger_entries[spec_id] = {
                "code": code,
                "domain": domain,
                "polyHavenId": ph_cfg["ph_id"],
                "qualityTier": QUALITY_TIER,
                "ue5GlbSha256": bin_sha,
                "ue5ImportedAssetPath": mesh_pkg_path,
                "ue5ImportedHeight16AssetPath": h16_path,
                "measuredMaxDimensionCm": round(max_dim_cm, 4),
                "targetExtentCm": round(max_dim_cm, 4),
                "socketCount": 0,
            }
            unreal.log(
                f"[TerraRemotePull] IMPORTED 4K {code} ({ph_cfg['ph_id']}) -> {mesh_pkg_path} | 1:1 dim={max_dim_cm:.2f} cm"
            )

        # Clean internal helper key if skipped incrementally
        for spec in specimens:
            spec.pop("_directPolyHaven4k", None)

        # 3. Pull 3 dedicated 4K seamless PBR Ground Surfaces + 16-bit Nanite Displacement maps
        if use_4k_direct:
            for surf_cfg in POLYHAVEN_4K_TERRAIN_SURFACES:
                new_surface_entries[surf_cfg["surf_key"]] = import_polyhaven_4k_surface(surf_cfg, tmp_dir, old_surfaces)

        with open(local_manifest_path, "w", encoding="utf-8") as fp:
            json.dump(manifest, fp, indent=2, ensure_ascii=False)

        content_data_dir = os.path.join(project_dir, "Content", "TerraScale", "Data")
        os.makedirs(content_data_dir, exist_ok=True)
        legacy_json = os.path.join(content_data_dir, "specimen_manifest.json")
        if os.path.exists(legacy_json):
            os.remove(legacy_json)
        packaged_manifest_path = os.path.join(content_data_dir, "specimen_manifest.terramanifest")
        with open(packaged_manifest_path, "w", encoding="utf-8") as fp:
            json.dump(manifest, fp, indent=2, ensure_ascii=False)

        ledger_payload = {
            "releaseTag": release_meta.get("tag_name", "latest-specimens"),
            "releasePublishedAt": release_published_at,
            "schemaVersion": "2.4.0",
            "defaultQualityMode": QUALITY_TIER if use_4k_direct else "LEGACY_1K",
            "totalSpecimens": len(new_ledger_entries),
            "specimens": new_ledger_entries,
            "surfaces4k": new_surface_entries,
        }
        with open(ledger_path, "w", encoding="utf-8") as fp:
            json.dump(ledger_payload, fp, indent=2, ensure_ascii=False)

    unreal.EditorLoadingAndSavingUtils.save_dirty_packages(False, True)
    unreal.log(
        f"[TerraRemotePull] SUCCESS: {len(new_ledger_entries)} specimens + {len(new_surface_entries)} 4K PBR ground surfaces ready."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
