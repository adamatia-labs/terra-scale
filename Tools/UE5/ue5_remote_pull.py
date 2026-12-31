#!/usr/bin/env python3
"""
TERRA SCALE (Small Earth v2.3) — Lossless Remote Real-Scan Incremental Pull Client
Target: Unreal Engine 5.8 / 5.9 Editor Python (`UnrealEditor-Cmd -run=pythonscript`)

Rules Enforced:
  1. Zero dummy primitive sculpting: pulls ONLY real scanned specimens from
     `https://api.github.com/repos/adamatia-labs/terra-scale-modelling/releases/tags/latest-specimens`.
  2. Stateless OS temp streaming (`tempfile.TemporaryDirectory()`): cleaned automatically on exit.
  3. Incremental SHA-256 ledger (`Saved/RemotePullLedger.json`): skips unchanged valid assets.
  4. Top-Down Ground-Truth Fidelity:
     - Full 4K~8K scan texture resolution (`MaxTextureSize = 0`) + SVT (`VirtualTextureStreaming`).
     - Linear 16-bit grayscale heightmaps (`_H_16bit.png`) preserved without sRGB corruption.
     - Full Nanite (`FallbackRelativeError = 0.0`, `KeepPercentTriangles = 1.0`, explicit tangents & lerp UVs).
  5. CRITICAL Unit Rule: `.glb` vertex positions are in meters (`m`, Interchange auto x100 -> `cm`),
     whereas `outputs.socketsCm` are ALREADY in centimeters (`1 UU = 1 cm`).
     Sockets are assigned 1:1 directly to `unreal.Vector(x, y, z)` WITHOUT multiplying by 100!
"""

import hashlib
import json
import os
import shutil
import sys
import tempfile
import urllib.request
import zipfile

import unreal

RELEASE_API_URL = "https://api.github.com/repos/adamatia-labs/terra-scale-modelling/releases/tags/latest-specimens"
USER_AGENT = "TerraScale-UE5-LosslessRemotePull/2.3"


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        while True:
            chunk = fp.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def download_stream(url: str, dest_path: str) -> None:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=180) as resp, open(dest_path, "wb") as out_fp:
        shutil.copyfileobj(resp, out_fp, length=1024 * 1024)


def build_interchange_static_mesh_pipeline() -> unreal.InterchangeGenericAssetsPipeline:
    transient_pkg = unreal.find_object(None, "/Engine/Transient")
    pipeline = unreal.InterchangeGenericAssetsPipeline(transient_pkg, "TerraLosslessScanPipeline")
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
        # We author native physical Substrate Master Materials (MM_Terra_*) instead of legacy glTF materials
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

    if not ok and not imported_objs:
        # Fallback to automated AssetImportTask if a specific format prefers standard factory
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


def main() -> int:
    project_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
    saved_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_saved_dir())
    ledger_path = os.path.join(saved_dir, "RemotePullLedger.json")
    manifest_save_dir = os.path.join(saved_dir, "RemoteSpecimens")
    os.makedirs(manifest_save_dir, exist_ok=True)
    local_manifest_path = os.path.join(manifest_save_dir, "specimen_manifest.json")

    old_ledger = {}
    if os.path.exists(ledger_path):
        try:
            with open(ledger_path, "r", encoding="utf-8") as fp:
                old_ledger = json.load(fp)
        except Exception as exc:
            unreal.log_warning(f"[TerraRemotePull] Ignoring unreadable RemotePullLedger.json: {exc}")

    unreal.log(f"[TerraRemotePull] Querying GitHub Release: {RELEASE_API_URL}")
    req = urllib.request.Request(RELEASE_API_URL, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=45) as resp:
        release_meta = json.loads(resp.read().decode("utf-8"))

    assets_by_name = {a["name"]: a for a in release_meta.get("assets", [])}
    if "specimen_manifest.json" not in assets_by_name or "ue5_ready_bundle.zip" not in assets_by_name:
        raise RuntimeError(
            f"[TerraRemotePull] Missing required release assets. Found: {list(assets_by_name.keys())}"
        )

    release_published_at = release_meta.get("published_at", "")
    mesh_pipeline = build_interchange_static_mesh_pipeline()

    audit_rows = []
    new_ledger_entries = {}

    with tempfile.TemporaryDirectory(prefix="terra_ue5_pull_") as tmp_dir:
        tmp_manifest = os.path.join(tmp_dir, "specimen_manifest.json")
        download_stream(assets_by_name["specimen_manifest.json"]["browser_download_url"], tmp_manifest)

        with open(tmp_manifest, "r", encoding="utf-8") as fp:
            manifest = json.load(fp)

        specimens = manifest.get("specimens", [])
        unreal.log(
            f"[TerraRemotePull] Manifest schemaVersion={manifest.get('schemaVersion')} | specimens={len(specimens)}"
        )

        # Determine which specimens need pull/re-import vs incremental skip
        pending_specimens = []
        old_entries = old_ledger.get("specimens", {})

        for spec in specimens:
            spec_id = spec["specimenId"]
            out_block = spec.get("outputs", {})
            expected_sha = out_block.get("ue5GlbSha256", "")
            prev = old_entries.get(spec_id, {})
            cached_asset_path = prev.get("ue5ImportedAssetPath", "")
            if (
                expected_sha
                and prev.get("ue5GlbSha256") == expected_sha
                and cached_asset_path
                and unreal.EditorAssetLibrary.does_asset_exist(cached_asset_path)
            ):
                spec_folder = cached_asset_path.rsplit("/", 1)[0]
                h16_path = prev.get("ue5ImportedHeight16AssetPath", "")
                for apath in unreal.EditorAssetLibrary.list_assets(spec_folder, recursive=True):
                    loaded = unreal.EditorAssetLibrary.load_asset(apath)
                    if isinstance(loaded, unreal.Texture2D):
                        tname = loaded.get_name().lower()
                        is_h16 = ("16bit" in tname) or tname.endswith("_h")
                        is_norm = ("nor" in tname) or ("normal" in tname)
                        is_mask = ("orm" in tname) or ("arm" in tname) or ("rough" in tname) or ("occlusion" in tname)
                        unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(
                            loaded, (not is_h16), is_norm, is_mask, is_h16
                        )
                        if is_h16 and not h16_path:
                            h16_path = loaded.get_path_name().split(".")[0]
                prev["ue5ImportedHeight16AssetPath"] = h16_path
                out_block["ue5ImportedAssetPath"] = cached_asset_path
                if h16_path:
                    out_block["ue5ImportedHeight16AssetPath"] = h16_path
                new_ledger_entries[spec_id] = prev
                unreal.log(f"[TerraRemotePull] Incremental VERIFIED (SHA-256 unchanged): {spec_id} -> {cached_asset_path}")
            else:
                pending_specimens.append(spec)

        terrain_cache_dir = os.path.join(manifest_save_dir, "terrain")
        os.makedirs(terrain_cache_dir, exist_ok=True)
        need_terrain_files = not os.path.exists(os.path.join(terrain_cache_dir, "heightmap_hydro_16bit.png"))

        if pending_specimens or need_terrain_files:
            tmp_bundle_zip = os.path.join(tmp_dir, "ue5_ready_bundle.zip")
            unreal.log(
                f"[TerraRemotePull] Streaming ue5_ready_bundle.zip ({assets_by_name['ue5_ready_bundle.zip']['size']} bytes) into OS temp..."
            )
            download_stream(assets_by_name["ue5_ready_bundle.zip"]["browser_download_url"], tmp_bundle_zip)

            extract_dir = os.path.join(tmp_dir, "bundle_extracted")
            with zipfile.ZipFile(tmp_bundle_zip, "r") as zf:
                zf.extractall(extract_dir)

            for tf_name in ("heightmap_hydro_16bit.png", "biome_weightmap.png", "planetary_anchors.json", "terrain_metadata.json"):
                src_tf = os.path.join(extract_dir, "terrain", tf_name)
                if os.path.exists(src_tf):
                    shutil.copy2(src_tf, os.path.join(terrain_cache_dir, tf_name))

            # Also import VAT Butterfly swarm texture/mesh if present in bundle
            swarm_exr = os.path.join(extract_dir, "swarm", "T_CR01_Butterfly_VAT_Pos.exr")
            if os.path.exists(swarm_exr):
                import_via_interchange(swarm_exr, "/Game/TerraScale/Specimens/Swarm")

            for spec in pending_specimens:
                spec_id = spec["specimenId"]
                code = spec.get("creatureOrAssetCode") or spec.get("code") or "UNK"
                domain = spec.get("domain", "MINERAL_ROCK")
                out_block = spec.get("outputs", {})
                rel_glb = out_block.get("ue5GlbPath", "")
                rel_h16 = out_block.get("ue5HeightMap16BitPath") or ""
                expected_sha = out_block.get("ue5GlbSha256", "")

                glb_disk_path = os.path.join(extract_dir, rel_glb)
                if not os.path.exists(glb_disk_path):
                    raise FileNotFoundError(f"[TerraRemotePull] Bundle missing {rel_glb} for {spec_id}")

                actual_sha = sha256_file(glb_disk_path)
                if expected_sha and actual_sha.lower() != expected_sha.lower():
                    raise RuntimeError(
                        f"[TerraRemotePull] SHA-256 mismatch on {spec_id}: expected {expected_sha}, got {actual_sha}"
                    )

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
                        unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(
                            obj, True, is_norm, is_mask, False
                        )

                if static_mesh is None:
                    # Locate StaticMesh in dest_folder via EditorAssetLibrary
                    for apath in unreal.EditorAssetLibrary.list_assets(dest_folder, recursive=True):
                        loaded = unreal.EditorAssetLibrary.load_asset(apath)
                        if isinstance(loaded, unreal.StaticMesh):
                            static_mesh = loaded
                            break

                if static_mesh is None:
                    raise RuntimeError(f"[TerraRemotePull] No StaticMesh produced for {spec_id} in {dest_folder}")

                # Optional 16-bit linear heightmap (_H_16bit.png)
                imported_h16_path = ""
                if rel_h16:
                    h16_disk_path = os.path.join(extract_dir, rel_h16)
                    if os.path.exists(h16_disk_path):
                        h16_objs = import_via_interchange(h16_disk_path, dest_folder, None)
                        for hobj in h16_objs:
                            if isinstance(hobj, unreal.Texture2D):
                                unreal.TerraEditorPipelineLibrary.apply_lossless_texture_settings(
                                    hobj, False, False, False, True
                                )
                                imported_h16_path = hobj.get_path_name().split(".")[0]

                # Direct 1:1 cm socket assignment (DO NOT multiply socketsCm by 100!)
                sockets_dict = out_block.get("socketsCm") or {}
                sock_names = []
                sock_locs_cm = []
                for sname, coords in sockets_dict.items():
                    if isinstance(coords, (list, tuple)) and len(coords) >= 3:
                        sock_names.append(unreal.Name(sname))
                        sock_locs_cm.append(unreal.Vector(float(coords[0]), float(coords[1]), float(coords[2])))

                phys = spec.get("physicalMetrics") or {}
                expected_cm = float(phys.get("targetExtentCentimeters") or (float(phys.get("targetExtentMeters", 0.1)) * 100.0))

                ok_nanite = unreal.TerraEditorPipelineLibrary.apply_lossless_nanite_and_direct_cm_sockets(
                    static_mesh,
                    sock_names,
                    sock_locs_cm,
                    expected_cm,
                )
                if not ok_nanite:
                    raise RuntimeError(f"[TerraRemotePull] Lossless Nanite / Direct-cm Socket guard failed on {spec_id}")

                mesh_pkg_path = static_mesh.get_path_name().split(".")[0]
                out_block["ue5ImportedAssetPath"] = mesh_pkg_path
                if imported_h16_path:
                    out_block["ue5ImportedHeight16AssetPath"] = imported_h16_path

                bounds = static_mesh.get_bounds()
                max_dim_cm = max(bounds.box_extent.x, bounds.box_extent.y, bounds.box_extent.z) * 2.0

                new_ledger_entries[spec_id] = {
                    "code": code,
                    "domain": domain,
                    "ue5GlbSha256": actual_sha,
                    "ue5ImportedAssetPath": mesh_pkg_path,
                    "ue5ImportedHeight16AssetPath": imported_h16_path,
                    "measuredMaxDimensionCm": round(max_dim_cm, 4),
                    "targetExtentCm": round(expected_cm, 4),
                    "socketCount": len(sock_names),
                }
                audit_rows.append(new_ledger_entries[spec_id])
                unreal.log(
                    f"[TerraRemotePull] IMPORTED {code} ({spec_id}) -> {mesh_pkg_path} | "
                    f"dim={max_dim_cm:.3f}cm (target={expected_cm:.3f}cm) | sockets={len(sock_names)} | h16={bool(imported_h16_path)}"
                )

        # Save enriched manifest for runtime USpecimenRegistrySubsystem (Saved/ + Packaged Content/TerraScale/Data/*.terramanifest)
        # Note: .terramanifest avoids Unreal Editor's automatic DataTable .json import dialog on startup!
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
            "schemaVersion": manifest.get("schemaVersion", "2.2.0"),
            "totalSpecimens": len(new_ledger_entries),
            "specimens": new_ledger_entries,
        }
        with open(ledger_path, "w", encoding="utf-8") as fp:
            json.dump(ledger_payload, fp, indent=2, ensure_ascii=False)

    unreal.EditorLoadingAndSavingUtils.save_dirty_packages(False, True)
    unreal.log(
        f"[TerraRemotePull] SUCCESS: {len(new_ledger_entries)} real-scan specimens ready under /Game/TerraScale/Specimens/ (OS temp cleaned)."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
