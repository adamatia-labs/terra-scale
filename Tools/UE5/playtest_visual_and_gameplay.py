#!/usr/bin/env python3
"""
TERRA SCALE (Small Earth v2.3) — Live Metal SM6 / DX12 SM6 Visual & Spatial Playtest Runner
Invoked WITHOUT -NullRHI so real GPU Lumen GI, Nanite, Substrate BSDFs, SkyAtmosphere, and
IOR 1.333 water refraction are rendered and saved to Saved/PlaytestScreenshots/*.png.
"""

import json
import os
import sys
import unreal


def main() -> int:
    project_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
    out_dir = os.path.join(project_dir, "Saved", "PlaytestScreenshots")
    os.makedirs(out_dir, exist_ok=True)

    unreal.log("[TerraPlaytest] Capturing 6 live GPU Metal SM6 / DX12 SM6 tour screenshots...")
    shot_count = unreal.TerraEditorPipelineLibrary.capture_visual_playtest_tour_screenshots(out_dir)
    if shot_count < 6:
        raise RuntimeError(f"[TerraPlaytest] Expected 6 visual playtest screenshots, captured {shot_count}")

    # Audit live world density & specimen distribution in L_WS01_VerticalSlice
    editor_sub = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    world = editor_sub.get_editor_world()
    actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actors = actor_sub.get_all_level_actors()

    hism_summary = {}
    total_hism_instances = 0
    dynamic_specimens = []

    for actor in actors:
        label = actor.get_actor_label()
        hisms = actor.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent)
        for h in hisms:
            cnt = h.get_instance_count()
            hism_summary[label] = cnt
            total_hism_instances += cnt
        if actor.get_class().get_name() == "TerraSpecimenActor":
            dynamic_specimens.append(label)

    metrics = {
        "worldName": world.get_name() if world else "Unknown",
        "capturedScreenshots": shot_count,
        "totalLevelActors": len(actors),
        "totalGroundedHismInstances": total_hism_instances,
        "hismClusters": hism_summary,
        "dynamicInteractiveSpecimens": sorted(dynamic_specimens),
        "screenshots": sorted([f for f in os.listdir(out_dir) if f.endswith(".png")]),
    }

    metrics_path = os.path.join(out_dir, "playtest_metrics.json")
    with open(metrics_path, "w", encoding="utf-8") as fp:
        json.dump(metrics, fp, indent=2, ensure_ascii=False)

    unreal.log(f"[TerraPlaytest] Total grounded HISM real-scan instances: {total_hism_instances} across {len(hism_summary)} clusters.")
    unreal.log(f"[TerraPlaytest] Wrote playtest_metrics.json and {shot_count} PNG screenshots to {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
