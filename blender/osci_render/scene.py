# Writes an animated Blender scene for osci-motion: each object's meshes and
# where it is on every frame, and the cameras. Used by the extension's export,
# and run by osci-motion itself in the Blender on this computer to open any
# file Blender can:
#   blender -b --factory-startup --disable-autoexec -P scene.py -- FILE OUT.osciscene
#
# The file is "OSCISCN1", a uint64 offset to its JSON header (which is last),
# and blocks of numbers the header points into as [offset, bytes, count]:
# little-endian, zlib-compressed when the header says "packed". Places are
# float64 3x4 matrices, row by row, y up; points float32 x, y, z; triangles
# and lines uint32 corners; shown int32, which mesh each frame shows (-1 none).
import hashlib
import json
import math
import os
import struct
import sys
import zlib

import bpy
import numpy as np

SIGNATURE = b"OSCISCN1"
UP = np.array(((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, 0), (0, 0, 0, 1)), np.float64)
# What osci-motion takes of one scene, and of the copies one object scatters.
MOST_FRAMES = 3600
MOST_SCATTERED = 4000000
MOST_COPIES = 200000
SHAPES = {"MESH", "CURVE", "CURVES", "SURFACE", "META", "FONT", "POINTCLOUD"}


class Writer:
    """Writes beside the file, which is only replaced once all of it is there:
    osci-motion may be reading the one before."""

    def __init__(self, path, packed):
        self.path, self.unfinished = path, path + ".unfinished"
        self.file, self.packed = open(self.unfinished, "wb"), packed
        self.file.write(SIGNATURE + struct.pack("<Q", 0))

    def block(self, array, kind, width):
        data = np.ascontiguousarray(array, dtype=kind).tobytes()
        stored = zlib.compress(data, 6) if self.packed else data
        at = self.file.tell()
        self.file.write(stored)
        return [at, len(stored), len(data) // (np.dtype(kind).itemsize * width)]

    def finish(self, header):
        at = self.file.tell()
        self.file.write(json.dumps({**header, "packed": self.packed}).encode())
        self.file.seek(len(SIGNATURE))
        self.file.write(struct.pack("<Q", at))
        self.file.close()
        os.replace(self.unfinished, self.path)

    def abandon(self):
        self.file.close()
        if os.path.exists(self.unfinished):
            os.remove(self.unfinished)


def mesh_arrays(shape):
    """An evaluated object's points, triangles, and edges no face has."""
    try:
        return arrays_of(shape.to_mesh())
    except RuntimeError:
        return None
    finally:
        shape.to_mesh_clear()


def arrays_of(mesh):
    if mesh is None or len(mesh.vertices) == 0:
        return None
    mesh.calc_loop_triangles()
    points = np.empty(len(mesh.vertices) * 3, np.float32)
    mesh.vertices.foreach_get("co", points)
    points = points.reshape(-1, 3)
    triangles = np.empty(len(mesh.loop_triangles) * 3, np.int32)
    mesh.loop_triangles.foreach_get("vertices", triangles)
    lines = np.empty(0, np.int32)
    if len(mesh.edges):
        loose = np.empty(len(mesh.edges), bool)
        mesh.edges.foreach_get("is_loose", loose)
        if loose.any():
            edges = np.empty(len(mesh.edges) * 2, np.int32)
            mesh.edges.foreach_get("vertices", edges)
            lines = edges.reshape(-1, 2)[loose].ravel()
    if not len(triangles) and not len(lines):
        return None
    return points, triangles.astype(np.uint32), lines.astype(np.uint32)


def copies(arrays, places):
    """A mesh in each of many places, as one."""
    points, triangles, lines = arrays
    base = np.arange(len(places)).reshape(-1, 1) * len(points)
    placed = np.einsum("nij,pj->npi", places[:, :3, :3], points.astype(np.float64)) + places[:, None, :3, 3]
    return placed.reshape(-1, 3).astype(np.float32), (triangles[None] + base).ravel(), (lines[None] + base).ravel()


def joined(parts):
    points, triangles, lines, base = [], [], [], 0
    for p, t, l in parts:
        points.append(p)
        triangles.append(t + base)
        lines.append(l + base)
        base += len(p)
    return np.concatenate(points), np.concatenate(triangles).astype(np.uint32), np.concatenate(lines).astype(np.uint32)


def cutters():
    """Objects only there to cut others: not part of the picture themselves."""
    found = set()
    for shape in bpy.data.objects:
        for modifier in shape.modifiers:
            if modifier.type == "BOOLEAN":
                if modifier.operand_type == "OBJECT" and modifier.object:
                    found.add(modifier.object.name_full)
                elif modifier.operand_type == "COLLECTION" and modifier.collection:
                    found.update(o.name_full for o in modifier.collection.all_objects)
    return found


def follows_camera(shape):
    seen = set()
    while shape is not None and shape.name_full not in seen:
        seen.add(shape.name_full)
        if shape.type == "CAMERA":
            return True
        target = next((c.target for c in shape.constraints if c.type in {"CHILD_OF", "COPY_TRANSFORMS"} and c.target), None)
        shape = target or shape.parent
    return False


def stop_cutting_to_view(changed):
    """Some scenes cut everything to what the camera sees, each frame, for
    programs that can't: osci-motion does that itself, and better. What it
    changes goes in `changed`, to put back."""
    for shape in bpy.data.objects:
        for modifier in shape.modifiers:
            if modifier.type == "BOOLEAN" and modifier.operation == "INTERSECT" and modifier.operand_type == "OBJECT" and modifier.object and follows_camera(modifier.object):
                # Without its cutter too, or Blender works the whole shape out
                # again each time the cutter moves.
                changed.append((modifier, modifier.show_viewport, modifier.object))
                modifier.show_viewport = False
                modifier.object = None


def base_colour(shape):
    """Its first material's colour, linear, or white."""
    for slot in getattr(shape, "material_slots", ()):
        material = slot.material
        if material is None:
            continue
        if material.node_tree:
            for node in material.node_tree.nodes:
                if node.type == "BSDF_PRINCIPLED":
                    socket = node.inputs["Base Color"]
                    return None if socket.is_linked else list(socket.default_value)[:3]
        return list(material.diffuse_color)[:3]
    return None


def field_of_view(camera, scene):
    """Degrees across the longer side of the picture, or for a camera without
    perspective 0 and how wide what it sees is."""
    data = camera.data
    if data.type == "ORTHO":
        return 0, data.ortho_scale
    width, height = scene.render.resolution_x * scene.render.pixel_aspect_x, scene.render.resolution_y * scene.render.pixel_aspect_y
    if data.sensor_fit == "VERTICAL" and width > height:
        return math.degrees(2 * math.atan(math.tan(data.angle / 2) * width / height)), 0
    if data.sensor_fit == "HORIZONTAL" and height > width:
        return math.degrees(2 * math.atan(math.tan(data.angle / 2) * height / width)), 0
    return math.degrees(data.angle), 0


def write(path, scene=None, packed=True, progress=None, frames=None):
    """Writes the scene to `path`. `progress(done, total)` is told of each
    frame, and stops the export by returning False. Returns what was written."""
    scene = scene or bpy.context.scene
    layer = bpy.context.view_layer
    first, last = frames or (scene.frame_start, scene.frame_end)
    total = last - first + 1
    if total > MOST_FRAMES:
        raise ValueError(f"A 3D scene can have up to {MOST_FRAMES} frames; this has {total}. Set a shorter frame range.")
    cutting = cutters()
    was = scene.frame_current
    # By their full names, which a linked one doesn't share with another.
    objects, cameras, order, limited = {}, {}, [], set()
    moved = set()

    def updated(_, depsgraph=None):
        depsgraph = depsgraph or bpy.context.evaluated_depsgraph_get()
        for update in depsgraph.updates:
            if update.is_updated_geometry:
                moved.add(update.id.name_full)

    def drawn(shape):
        return shape.type in SHAPES and not shape.hide_render and shape.display_type not in {"BOUNDS", "WIRE"} and shape.name_full not in cutting and shape.visible_get(view_layer=layer)

    def entry(key, name, shape):
        if key not in objects:
            objects[key] = {"name": name, "colour": base_colour(shape), "places": [], "shown": [], "meshes": [], "known": {}, "last": None}
            order.append(key)
        return objects[key]

    def add(record, arrays, index):
        while len(record["shown"]) < index:
            record["shown"].append(-1)
            record["places"].append(record["places"][-1] if record["places"] else None)
        if arrays is None:
            record["shown"].append(-1)
            return
        points, triangles, lines = arrays
        def same_as(array):
            return hashlib.blake2b(array.tobytes(), digest_size=16).digest()

        faces = (same_as(triangles), same_as(lines))
        key = (same_as(points),) + faces
        if key not in record["known"]:
            record["known"][key] = len(record["meshes"])
            previous = record["meshes"][-1] if record["meshes"] else None
            same = previous is not None and previous["faces"] == faces
            record["meshes"].append({
                "faces": faces,
                "points": writer.block(points, "<f4", 3),
                "triangles": previous["triangles"] if same else writer.block(triangles, "<u4", 3),
                "lines": previous["lines"] if same else writer.block(lines, "<u4", 2),
            })
        record["last"] = record["known"][key]
        record["shown"].append(record["last"])

    stopped, changed, writer = False, [], Writer(path, packed)
    bpy.app.handlers.frame_change_post.append(updated)
    try:
        stop_cutting_to_view(changed)
        for index in range(total):
            moved.clear()
            scene.frame_set(first + index)
            depsgraph = bpy.context.evaluated_depsgraph_get()
            # What an object scatters (instances, particles, geometry nodes),
            # as one object of its own, where they are in the scene. Each copy
            # is only there while it is come to, with the mesh it shows, which
            # is not always its object's own.
            scattered, meshes = {}, {}
            for instance in depsgraph.object_instances:
                if not instance.is_instance or not instance.parent or instance.object.type not in SHAPES:
                    continue
                shape, data = instance.object, instance.object.data
                known = data.as_pointer() if data is not None else shape.name_full
                if known not in meshes:
                    meshes[known] = arrays_of(data) if isinstance(data, bpy.types.Mesh) else mesh_arrays(shape)
                if meshes[known] is None:
                    continue
                owner = instance.parent.original
                parts = scattered.setdefault(owner.name_full, {"owner": owner, "source": shape.original, "parts": {}, "size": 0, "copies": 0})
                parts["size"] += len(meshes[known][1]) // 3 + len(meshes[known][2]) // 2
                parts["copies"] += 1
                if parts["size"] > MOST_SCATTERED or parts["copies"] > MOST_COPIES:
                    limited.add(owner.name)
                    continue
                parts["parts"].setdefault(known, []).append(np.array(instance.matrix_world, np.float64))
            for shape in scene.objects:
                evaluated = shape.evaluated_get(depsgraph)
                place = UP @ np.array(evaluated.matrix_world, np.float64)
                if shape.type == "CAMERA":
                    fov, width = field_of_view(evaluated, scene)
                    record = cameras.setdefault(shape.name_full, {"name": shape.name, "places": [], "fov": [], "width": []})
                    record["places"].append(place[:3])
                    record["fov"].append(fov)
                    record["width"].append(width)
                    continue
                if drawn(shape) and not (shape.is_instancer and shape.instance_type in {"VERTS", "FACES"} and not shape.show_instancer_for_render):
                    record = entry(shape.name_full, shape.name, shape)
                    if index and record["last"] is not None and shape.name_full not in moved and (shape.data is None or shape.data.name_full not in moved) and len(record["shown"]) == index and record["shown"][-1] >= 0:
                        record["shown"].append(record["last"])
                    else:
                        add(record, mesh_arrays(evaluated), index)
                    record["places"].append(place[:3])
            for key, found in scattered.items():
                owner = found["owner"]
                if owner.hide_render or not owner.visible_get(view_layer=layer):
                    continue
                parts = [copies(meshes[known], np.array(places)) for known, places in found["parts"].items()]
                record = entry(key + " instances", owner.name + " instances", found["source"])
                add(record, joined(parts) if parts else None, index)
                record["places"].append(UP[:3])
            if progress is not None and progress(index + 1, total) is False:
                stopped = True
                break
    except BaseException:
        writer.abandon()
        raise
    finally:
        bpy.app.handlers.frame_change_post.remove(updated)
        for modifier, shown, cutter in changed:
            modifier.object = cutter
            modifier.show_viewport = shown
        scene.frame_set(was)

    try:
        count = index + 1
        described = []
        for name in order:
            record = objects[name]
            if not record["meshes"]:
                continue
            while len(record["shown"]) < count:
                record["shown"].append(-1)
            while len(record["places"]) < count:
                record["places"].append(record["places"][-1])
            places = [p if p is not None else next(q for q in record["places"] if q is not None) for p in record["places"]]
            if all(np.array_equal(p, places[0]) for p in places):
                places = places[:1]
            described.append({
                "name": record["name"], "colour": record["colour"],
                "places": writer.block(np.array(places), "<f8", 12), "shown": writer.block(np.array(record["shown"]), "<i4", 1),
                "meshes": [{key: mesh[key] for key in ("points", "triangles", "lines")} for mesh in record["meshes"]],
            })
        names = list(cameras)
        cuts = sorted((max(marker.frame, first) - first, names.index(marker.camera.name_full)) for marker in scene.timeline_markers if marker.camera and marker.camera.name_full in names and marker.frame <= last)
        # The last marker before the start is the one in force there.
        starting = [cut for cut in cuts if cut[0] == 0]
        cuts = starting[-1:] + [cut for cut in cuts if cut[0] > 0]
        active = scene.camera.name_full if scene.camera and scene.camera.name_full in names else (names[0] if names else None)
        writer.finish({
            "version": 1, "fps": scene.render.fps / scene.render.fps_base, "frames": count, "objects": described,
            "cameras": [{"name": record["name"], "places": writer.block(np.array(record["places"]), "<f8", 12), "fov": writer.block(np.array(record["fov"]), "<f8", 1), "width": writer.block(np.array(record["width"]), "<f8", 1)} for record in cameras.values()],
            "camera": names.index(active) if active else -1, "cuts": cuts, "stopped": stopped, "limited": sorted(limited),
        })
        return {"objects": len(described), "cameras": len(cameras), "frames": count, "stopped": stopped}
    except BaseException:
        writer.abandon()
        raise


def load(path):
    """Opens any scene Blender can, whatever format it is in."""
    extension = os.path.splitext(path)[1].lower()
    if extension == ".blend":
        bpy.ops.wm.open_mainfile(filepath=path, use_scripts=False)
        return
    bpy.ops.wm.read_factory_settings(use_empty=True)
    if extension == ".abc":
        bpy.ops.wm.alembic_import(filepath=path, as_background_job=False)
    elif extension == ".fbx":
        bpy.ops.import_scene.fbx(filepath=path)
    elif extension in {".glb", ".gltf"}:
        bpy.ops.import_scene.gltf(filepath=path)
    elif extension in {".usd", ".usda", ".usdc", ".usdz"}:
        bpy.ops.wm.usd_import(filepath=path)
    elif extension == ".dae" and hasattr(bpy.ops.wm, "collada_import"):
        bpy.ops.wm.collada_import(filepath=path)
    elif extension == ".ply":
        bpy.ops.wm.ply_import(filepath=path)
    elif extension == ".stl":
        bpy.ops.wm.stl_import(filepath=path)
    else:
        raise ValueError("Blender can't open " + extension + " files here.")
    # Some importers say nothing of a file they can't make sense of.
    if not bpy.context.scene.objects:
        raise ValueError("There's nothing in it, or it is damaged.")
    # Importers leave the scene's range as it was: play what moves.
    if extension in {".fbx", ".glb", ".gltf", ".dae"}:
        ranges = [action.frame_range for action in bpy.data.actions]
        scene = bpy.context.scene
        if ranges:
            scene.frame_start, scene.frame_end = int(math.floor(min(r[0] for r in ranges))), int(math.ceil(max(r[1] for r in ranges)))
        else:
            scene.frame_start = scene.frame_end = 1
    elif extension in {".ply", ".stl"}:
        bpy.context.scene.frame_start = bpy.context.scene.frame_end = 1


# What went wrong in a line, as someone who knows which file it was would
# say it: Blender names its whole path, and says "Error:" first.
def explained(error, source):
    said = " ".join(str(error).split())
    for path in (source, os.path.realpath(source)):
        for named in (' in file "' + path + '"', " file '" + path + "'"):
            said = said.replace(named, "")
        said = said.replace('"' + path + '"', "it").replace(path, "it")
    said = said.removeprefix("Error: ").replace(" Error: ", ". ").strip()
    if not said:
        return type(error).__name__
    return said if said[-1] in ".!?" else said + "."


def main():
    source, out = sys.argv[sys.argv.index("--") + 1:][:2]
    try:
        load(source)

        def said(done, total):
            print("OSCI PROGRESS", done, total, flush=True)

        written = write(out, packed=False, progress=said)
        print("OSCI DONE", json.dumps(written), flush=True)
    except Exception as error:
        print("OSCI FAILED", explained(error, source), flush=True)
        sys.exit(1)


if __name__ == "__main__":
    main()
