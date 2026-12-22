#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Convert a Sony PSP GMO model ("OMG.00.1PSP") to a binary glTF (.glb).

    gmo2gltf.py INPUT.gmo OUTPUT.glb [--scale S] [--no-anim] [--info]

Reads your own game data (extract a pack with `resc.py extract` first); keep
the output outside the repo. Output: skinned meshes, skeleton, the embedded
texture as PNG, and every motion as a glTF animation ("motion_00" ...).

--scale   multiply all lengths (default 0.01: the game's units look like
          centimetres, glTF/Godot use metres)
--no-anim leave the animations out
--info    print the decoded structure and stop

Format notes (found by inspecting p00.gmo; see docs/res_format.md):
  chunk   u16 id, u16 header size, u32 size, ... name (header size > 0), or
          for data blocks (id >= 0x8000, header size 0) 8 header bytes.
  0004 bone: 8041 parent ref, 8048 translation, 804B rotation (xyzw),
          804C scale, 804E part ref; a "skin" bone also has 8044 (joint
          refs) and 8045 (inverse bind matrices, 4x4 floats each).
  0005 part > 0006 mesh (8061 material ref, 8062 bone palette,
          8066 primitive: arrays ref, type, vertices per strip, strips,
          first vertex) and 0007 arrays (GE vertex type, count, 1, 0, data).
  000B motion: 80B1 frame range, 80B2 frame rate, 80B3 animate (bone ref,
          channel 0x48 translate / 0x4B rotate / 0x4C scale, index, fcurve
          ref), 000C fcurve (format, dim, key count, 0, keys). Format bit
          0x80 = 16-bit half floats, low bits 0 constant, 1 linear, 4 slerp.
"""
import argparse, json, math, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gim2png

BONE, PART, MESH, ARRAYS, MATERIAL, LAYER, TEXTURE, MOTION, FCURVE = 4, 5, 6, 7, 8, 9, 0xA, 0xB, 0xC
CH_TRANSLATE, CH_ROTATE, CH_SCALE = 0x48, 0x4B, 0x4C


# ---------------------------------------------------------------- parsing
def children(g, o, end):
    """(id, header size, size, offset) of each chunk in [o, end)."""
    while o + 8 <= end:
        cid, hs, size = struct.unpack_from("<HHI", g, o)
        if size < 8 or o + size > end:
            break
        yield cid, hs, size, o
        o += size


class Chunk:
    def __init__(self, g, cid, hs, size, off):
        self.g, self.id, self.hs, self.size, self.off = g, cid, hs, size, off
        self.name = g[off + 16:off + hs].split(b"\0")[0].decode("latin1") if hs else ""
        self.kids = [Chunk(g, *c) for c in children(g, off + hs, off + size)] if hs else []

    def data(self):
        return self.g[self.off + (self.hs or 8):self.off + self.size]

    def block(self, bid):
        for k in self.kids:
            if k.id == bid:
                return k.data()
        return None

    def blocks(self, bid):
        return [k.data() for k in self.kids if k.id == bid]

    def of(self, cid):
        return [k for k in self.kids if k.id == cid]


def floats(b, n=None):
    n = len(b) // 4 if n is None else n
    return struct.unpack_from("<%df" % n, b)


def ref_index(v):
    return v & 0xFFF


# ---------------------------------------------------------------- matrices
# 4x4 matrices are row-major lists of 16 floats, column vectors (M * v).
def mat_identity():
    return [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]


def mat_mul(a, b):
    return [sum(a[r * 4 + k] * b[k * 4 + c] for k in range(4)) for r in range(4) for c in range(4)]


def mat_trs(t, q, s):
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    x, y, z, w = x / n, y / n, z / n, w / n
    r = [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
         2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
         2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]
    m = [0.0] * 16
    for i in range(3):
        for j in range(3):
            m[i * 4 + j] = r[i * 3 + j] * s[j]
        m[i * 4 + 3] = t[i]
    m[15] = 1.0
    return m


def mat_inverse(m):
    """Inverse of an affine matrix."""
    a = [m[0:3], m[4:7], m[8:11]]
    det = (a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1])
           - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
           + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]))
    if abs(det) < 1e-20:
        return mat_identity()
    inv = [[0] * 3 for _ in range(3)]
    for i in range(3):
        for j in range(3):
            r1, r2 = (j + 1) % 3, (j + 2) % 3
            c1, c2 = (i + 1) % 3, (i + 2) % 3
            inv[i][j] = (a[r1][c1] * a[r2][c2] - a[r1][c2] * a[r2][c1]) / det
    t = (m[3], m[7], m[11])
    out = mat_identity()
    for i in range(3):
        for j in range(3):
            out[i * 4 + j] = inv[i][j]
        out[i * 4 + 3] = -sum(inv[i][j] * t[j] for j in range(3))
    return out


def mat_decompose(m):
    """(translation, quaternion xyzw, scale) of an affine matrix (no shear)."""
    sx = math.sqrt(m[0] ** 2 + m[4] ** 2 + m[8] ** 2)
    sy = math.sqrt(m[1] ** 2 + m[5] ** 2 + m[9] ** 2)
    sz = math.sqrt(m[2] ** 2 + m[6] ** 2 + m[10] ** 2)
    r = [m[0] / sx, m[1] / sy, m[2] / sz, m[4] / sx, m[5] / sy, m[6] / sz, m[8] / sx, m[9] / sy, m[10] / sz]
    tr = r[0] + r[4] + r[8]
    if tr > 0:
        k = math.sqrt(tr + 1) * 2
        q = ((r[7] - r[5]) / k, (r[2] - r[6]) / k, (r[3] - r[1]) / k, k / 4)
    elif r[0] > r[4] and r[0] > r[8]:
        k = math.sqrt(1 + r[0] - r[4] - r[8]) * 2
        q = (k / 4, (r[1] + r[3]) / k, (r[2] + r[6]) / k, (r[7] - r[5]) / k)
    elif r[4] > r[8]:
        k = math.sqrt(1 + r[4] - r[0] - r[8]) * 2
        q = ((r[1] + r[3]) / k, k / 4, (r[5] + r[7]) / k, (r[2] - r[6]) / k)
    else:
        k = math.sqrt(1 + r[8] - r[0] - r[4]) * 2
        q = ((r[2] + r[6]) / k, (r[5] + r[7]) / k, k / 4, (r[3] - r[1]) / k)
    return (m[3], m[7], m[11]), q, (sx, sy, sz)


def col_major(m):
    return [m[r * 4 + c] for c in range(4) for r in range(4)]


# ---------------------------------------------------------------- vertices
def vertex_layout(vt):
    tex, col, nrm, pos, wgt = vt & 3, vt >> 2 & 7, vt >> 5 & 3, vt >> 7 & 3, vt >> 9 & 3
    nw = (vt >> 14 & 7) + 1 if wgt else 0
    sizes = {1: 1, 2: 2, 3: 4}
    col_size = {4: 2, 5: 2, 6: 2, 7: 4}.get(col, 0)
    off, lay = 0, {}

    def place(name, size, align):
        nonlocal off
        off = (off + align - 1) // align * align
        lay[name] = off
        off += size

    if wgt:
        place("w", nw * sizes[wgt], sizes[wgt])
    if tex:
        place("t", 2 * sizes[tex], sizes[tex])
    if col:
        place("c", col_size, col_size)
    if nrm:
        place("n", 3 * sizes[nrm], sizes[nrm])
    place("p", 3 * sizes[pos], sizes[pos])
    align = max([sizes.get(x, 1) for x in (tex, nrm, pos, wgt)] + [col_size or 1])
    stride = (off + align - 1) // align * align
    return dict(tex=tex, nrm=nrm, pos=pos, wgt=wgt, nw=nw, off=lay, stride=stride)


def read_vertices(g, arr):
    d = arr.data()
    vt, count = struct.unpack_from("<II", d, 0)
    lay = vertex_layout(vt)
    base, st = 16, lay["stride"]
    if base + st * count > len(d):
        raise ValueError(f"{arr.name}: {count} vertices of {st} bytes do not fit")
    fmt = {1: ("b", 127.0), 2: ("h", 32767.0), 3: ("f", 1.0)}
    ufmt = {1: ("B", 128.0), 2: ("H", 32768.0), 3: ("f", 1.0)}
    verts = []
    for i in range(count):
        o = base + i * st
        v = {}
        if lay["wgt"]:
            c, sc = ufmt[lay["wgt"]]
            n = lay["nw"]
            v["w"] = [x / sc for x in struct.unpack_from("<%d%s" % (n, c), d, o + lay["off"]["w"])]
        if lay["tex"]:
            c, sc = ufmt[lay["tex"]]
            if lay["tex"] == 1:  # 8-bit coordinates span the whole texture (checked on p00's 256x256 sheet)
                sc = 256.0
            v["t"] = [x / sc for x in struct.unpack_from("<2" + c, d, o + lay["off"]["t"])]
        if lay["nrm"]:
            c, sc = fmt[lay["nrm"]]
            v["n"] = [x / sc for x in struct.unpack_from("<3" + c, d, o + lay["off"]["n"])]
        c, sc = fmt[lay["pos"]]
        v["p"] = [x / sc for x in struct.unpack_from("<3" + c, d, o + lay["off"]["p"])]
        verts.append(v)
    return vt, lay, verts


# ---------------------------------------------------------------- curves
def half(b, o):
    return struct.unpack_from("<e", b, o)[0]


def read_fcurve(fc):
    """(frames, values per key) for an fcurve chunk.

    Every key is a frame number followed by `dim` values, as 16-bit halves
    when format bit 0x80 is set, else as 32-bit floats. Constants are the
    same with a single key."""
    d = fc.data()
    fmt, dim, count, _ = struct.unpack_from("<IIII", d, 0)
    if fmt & 0x7F not in (0, 1, 4):
        raise ValueError(f"unknown fcurve interpolation {fmt:#x}")
    half_keys = bool(fmt & 0x80)
    key = (2 + 2 * dim) if half_keys else (4 + 4 * dim)
    if 16 + count * key > len(d):
        raise ValueError(f"fcurve {fc.name}: {count} keys of {key} bytes do not fit in {len(d)}")
    frames, vals, o = [], [], 16
    for _ in range(count):
        if half_keys:
            frames.append(half(d, o))
            vals.append([half(d, o + 2 + 2 * i) for i in range(dim)])
        else:
            frames.append(struct.unpack_from("<f", d, o)[0])
            vals.append(list(struct.unpack_from("<%df" % dim, d, o + 4)))
        o += key
    return frames, vals


# ---------------------------------------------------------------- glTF writer
class Gltf:
    def __init__(self):
        self.bin = bytearray()
        self.j = dict(asset=dict(version="2.0", generator="AljibaXC gmo2gltf"), scene=0, scenes=[dict(nodes=[])],
                      nodes=[], buffers=[], bufferViews=[], accessors=[])

    def view(self, data, target=None):
        while len(self.bin) % 4:
            self.bin.append(0)
        v = dict(buffer=0, byteOffset=len(self.bin), byteLength=len(data))
        if target:
            v["target"] = target
        self.bin += data
        self.j["bufferViews"].append(v)
        return len(self.j["bufferViews"]) - 1

    def accessor(self, data, ctype, n, comp, target=None, minmax=False, normalized=False):
        """data: flat list; comp: component count (1 SCALAR, 2..4, 16)."""
        codes = {"f": 5126, "B": 5121, "H": 5123, "I": 5125}
        kind = {1: "SCALAR", 2: "VEC2", 3: "VEC3", 4: "VEC4", 16: "MAT4"}[comp]
        blob = struct.pack("<%d%s" % (len(data), ctype), *data)
        a = dict(bufferView=self.view(blob, target), componentType=codes[ctype], count=n, type=kind)
        if normalized:
            a["normalized"] = True
        if minmax:
            cols = [data[i::comp] for i in range(comp)]
            a["min"] = [min(c) for c in cols]
            a["max"] = [max(c) for c in cols]
        self.j["accessors"].append(a)
        return len(self.j["accessors"]) - 1

    def glb(self):
        j = dict(self.j)
        j["buffers"] = [dict(byteLength=len(self.bin))]
        for k in list(j):
            if isinstance(j[k], list) and not j[k]:
                del j[k]
        js = json.dumps(j, separators=(",", ":")).encode()
        js += b" " * (-len(js) % 4)
        bn = bytes(self.bin) + b"\0" * (-len(self.bin) % 4)
        total = 12 + 8 + len(js) + 8 + len(bn)
        return (struct.pack("<III", 0x46546C67, 2, total) + struct.pack("<II", len(js), 0x4E4F534A) + js
                + struct.pack("<II", len(bn), 0x004E4942) + bn)


# ---------------------------------------------------------------- conversion
def convert(path, scale, with_anim, info_only=False, log=print):
    g = open(path, "rb").read()
    if g[:12] != b"OMG.00.1PSP\0":
        raise SystemExit(f"{path}: not a GMO file")
    top = [Chunk(g, *c) for c in children(g, 16, len(g))]
    model = next(k for k in top[0].kids if k.id == 3) if top and top[0].id == 2 else None
    if model is None:
        raise SystemExit("no model chunk")
    bones, parts, mats, texs, motions = (model.of(x) for x in (BONE, PART, MATERIAL, TEXTURE, MOTION))
    log(f"{os.path.basename(path)}: {len(bones)} bones, {len(parts)} parts, {len(mats)} materials, "
        f"{len(texs)} textures, {len(motions)} motions")

    # skeleton -------------------------------------------------------------
    rest, parent, bone_part = [], [], {}
    for i, b in enumerate(bones):
        t = floats(b.block(0x8048) or b"\0" * 12, 3)
        q = floats(b.block(0x804B) or struct.pack("<4f", 0, 0, 0, 1), 4)
        s = floats(b.block(0x804C) or struct.pack("<3f", 1, 1, 1), 3)
        p = b.block(0x8041)
        parent.append(ref_index(struct.unpack_from("<I", p)[0]) if p else -1)
        rest.append((t, q, s))
        pr = b.block(0x804E)
        if pr:
            bone_part[i] = ref_index(struct.unpack_from("<I", pr)[0])
        log(f"  bone {i:2d} {b.name:6s} parent {parent[-1]:2d} t=({t[0]:.2f},{t[1]:.2f},{t[2]:.2f})"
            + (f" part {bone_part[i]}" if i in bone_part else ""))
    # The stored bone transforms are one pose of the animation, not the bind
    # pose. The skin bones carry the real inverse bind matrices (PSP layout:
    # row vectors, translation in the last row = glTF column-major memory).
    skin_of_bone = {}
    for bi, b in enumerate(bones):
        jl = b.block(0x8044)
        mb = b.block(0x8045)
        if jl and mb:
            n = struct.unpack_from("<I", jl)[0]
            joints = [ref_index(x) for x in struct.unpack_from("<%dI" % n, jl, 4)]
            fileibm = [floats(mb[4 + 64 * k:4 + 64 * (k + 1)], 16) for k in range(n)]
            skin_of_bone[bi] = (joints, fileibm)
    bind = {}
    for joints, fileibm in skin_of_bone.values():
        for j, f in zip(joints, fileibm):
            bind[j] = mat_inverse([f[c * 4 + r] for r in range(4) for c in range(4)])
    world = []
    for i in range(len(bones)):
        if i in bind:
            world.append(bind[i])
            continue
        m = mat_trs(*rest[i])
        world.append(mat_mul(world[parent[i]], m) if 0 <= parent[i] < i else m)
    for i in bind:  # local rest transform = bind pose relative to the parent
        pw = world[parent[i]] if parent[i] >= 0 else mat_identity()
        rest[i] = mat_decompose(mat_mul(mat_inverse(pw), world[i]))
        if max(abs(x - 1) for x in rest[i][2]) > 1e-3:
            log(f"  note: bone {bones[i].name} has non-unit bind scale {rest[i][2]}")

    # textures / materials -----------------------------------------------
    images = []  # png bytes
    for t in texs:
        blob = t.g[t.off:t.off + t.size]
        at = blob.find(b"MIG.00.1PSP")
        if at < 0:
            images.append(None)
            continue
        w, h, rgba = next(gim2png.decode(blob[at:]))
        images.append((gim2png.png(w, h, rgba), any(rgba[3::4][i] < 255 for i in range(0, w * h))))
        log(f"  texture {t.name}: {w}x{h}" + (" with alpha" if images[-1][1] else ""))
    if info_only:
        return None

    gl = Gltf()
    J = gl.j
    for i, b in enumerate(bones):
        t, q, s = rest[i]
        node = dict(name=b.name, translation=[x * scale for x in t], rotation=list(q))
        if any(abs(x - 1) > 1e-6 for x in s):
            node["scale"] = list(s)
        J["nodes"].append(node)
    for i, p in enumerate(parent):
        if p >= 0:
            J["nodes"][p].setdefault("children", []).append(i)
    J["scenes"][0]["nodes"] = [i for i, p in enumerate(parent) if p < 0]

    img_ids = {}
    J["samplers"] = [dict(magFilter=9729, minFilter=9729, wrapS=10497, wrapT=10497)]
    material_ids = {}
    for mi, m in enumerate(mats):
        ti = None
        for layer in m.of(LAYER):
            r = layer.block(0x8091)
            if r:
                ti = ref_index(struct.unpack_from("<I", r)[0])
        mat = dict(name=m.name, pbrMetallicRoughness=dict(metallicFactor=0.0, roughnessFactor=1.0), doubleSided=False)
        if ti is not None and ti < len(images) and images[ti]:
            if ti not in img_ids:
                png, alpha = images[ti]
                J.setdefault("images", []).append(dict(bufferView=gl.view(png), mimeType="image/png", name=texs[ti].name))
                J.setdefault("textures", []).append(dict(source=len(J["images"]) - 1, sampler=0))
                img_ids[ti] = len(J["textures"]) - 1
            mat["pbrMetallicRoughness"]["baseColorTexture"] = dict(index=img_ids[ti])
            if images[ti][1]:
                mat["alphaMode"] = "MASK"
                mat["alphaCutoff"] = 0.5
        J.setdefault("materials", []).append(mat)
        material_ids[mi] = len(J["materials"]) - 1

    # meshes ----------------------------------------------------------------
    worst_weights = 0
    for bi, pi in bone_part.items():
        if pi >= len(parts):
            continue
        part = parts[pi]
        arrays = part.of(ARRAYS)
        decoded = {}
        prims = []
        skin_joints = skin_of_bone.get(bi)
        for mesh in part.of(MESH):
            mref = mesh.block(0x8061)
            mat_index = ref_index(struct.unpack_from("<I", mref)[0]) if mref else None
            pal = mesh.block(0x8062)
            palette = None
            if pal:
                n = struct.unpack_from("<I", pal)[0]
                palette = list(struct.unpack_from("<%dI" % n, pal, 4))
            pos, nrm, uv, jnt, wgt, idx, remap = [], [], [], [], [], [], {}
            for pb in mesh.blocks(0x8066):
                aref, ptype, per, nstrips, first = struct.unpack_from("<IIIII", pb)
                ai = ref_index(aref)
                if ai not in decoded:
                    decoded[ai] = read_vertices(g, arrays[ai])
                vt, lay, verts = decoded[ai]
                if ptype & 0xFF not in (3, 4):
                    log(f"  mesh {mesh.name}: primitive type {ptype:#x} not supported, skipped")
                    continue
                for s in range(nstrips):
                    base = first + s * per
                    ids = []
                    for k in range(per):
                        vi = base + k
                        if vi not in remap:
                            v = verts[vi]
                            remap[vi] = len(pos)
                            pos.append([x * scale for x in v["p"]])
                            nrm.append(v.get("n", [0, 1, 0]))
                            uv.append(v.get("t", [0, 0]))
                            if "w" in v and skin_joints:
                                pairs = sorted(((w, slot) for slot, w in enumerate(v["w"]) if w > 0), reverse=True)
                                worst_weights = max(worst_weights, len(pairs))
                                pairs = pairs[:4] or [(1.0, 0)]
                                tot = sum(w for w, _ in pairs)
                                js = [palette[slot] if palette else slot for _, slot in pairs]
                                ws = [w / tot for w, _ in pairs]
                                jnt.append((js + [0] * 4)[:4])
                                wgt.append((ws + [0.0] * 4)[:4])
                        ids.append(remap[vi])
                    if ptype & 0xFF == 3:
                        tris = [ids[i:i + 3] for i in range(0, per - 2, 3)]
                    else:
                        tris = [([ids[i], ids[i + 1], ids[i + 2]] if i % 2 == 0 else [ids[i + 1], ids[i], ids[i + 2]])
                                for i in range(per - 2)]
                    for a, b2, c in tris:
                        if a != b2 and b2 != c and a != c:
                            idx.append((a, b2, c))
            if not idx:
                continue
            prims.append((mat_index, pos, nrm, uv, jnt, wgt, idx))
        if not prims:
            continue

        gprims = []
        for mat_index, pos, nrm, uv, jnt, wgt, idx in prims:
            # winding: flip if the triangles disagree with the vertex normals
            agree = 0.0
            for a, b2, c in idx:
                pa, pb2, pc = pos[a], pos[b2], pos[c]
                e1 = [pb2[i] - pa[i] for i in range(3)]
                e2 = [pc[i] - pa[i] for i in range(3)]
                fn = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
                vn = [sum(nrm[x][i] for x in (a, b2, c)) for i in range(3)]
                agree += sum(fn[i] * vn[i] for i in range(3))
            flat = [i for t in idx for i in (t if agree >= 0 else (t[0], t[2], t[1]))]
            log(f"  part {part.name}: {len(pos)} vertices, {len(idx)} triangles, winding {'kept' if agree >= 0 else 'flipped'}")
            a = {}
            a["POSITION"] = gl.accessor([x for p in pos for x in p], "f", len(pos), 3, 34962, minmax=True)
            a["NORMAL"] = gl.accessor([x for n in nrm for x in n], "f", len(pos), 3, 34962)
            a["TEXCOORD_0"] = gl.accessor([x for t in uv for x in t], "f", len(pos), 2, 34962)
            if jnt:
                a["JOINTS_0"] = gl.accessor([x for j in jnt for x in j], "B", len(pos), 4, 34962)
                a["WEIGHTS_0"] = gl.accessor([x for w in wgt for x in w], "f", len(pos), 4, 34962)
            ind = gl.accessor(flat, "I" if len(pos) > 65535 else "H", len(flat), 1, 34963)
            gp = dict(attributes=a, indices=ind, mode=4)
            if mat_index in material_ids:
                gp["material"] = material_ids[mat_index]
            gprims.append(gp)
        J.setdefault("meshes", []).append(dict(name=part.name, primitives=gprims))
        mesh_id = len(J["meshes"]) - 1
        if skin_joints:
            joints, fileibm = skin_joints
            ibm_acc = gl.accessor([x * scale if k % 16 in (12, 13, 14) else x
                                   for k, x in enumerate(v for f in fileibm for v in f)], "f", len(fileibm), 16)
            J.setdefault("skins", []).append(dict(name=bones[bi].name, joints=joints, inverseBindMatrices=ibm_acc,
                                                  skeleton=next(i for i, p in enumerate(parent) if p < 0)))
            J["nodes"].append(dict(name=part.name + "_mesh", mesh=mesh_id, skin=len(J["skins"]) - 1))
            J["scenes"][0]["nodes"].append(len(J["nodes"]) - 1)
        else:  # rigid mesh: hang it on its bone
            J["nodes"][bi].setdefault("children", []).append(len(J["nodes"]))
            J["nodes"].append(dict(name=part.name + "_mesh", mesh=mesh_id))
    if worst_weights > 4:
        log(f"  note: some vertices have up to {worst_weights} weights; kept the strongest 4")

    # animation ------------------------------------------------------------
    if with_anim:
        for mi, mo in enumerate(motions):
            fr = mo.block(0x80B2)
            fps = floats(fr, 1)[0] if fr else 30.0
            curves = mo.of(FCURVE)
            samplers, channels = [], []
            for ab in mo.blocks(0x80B3):
                bref, chan, _, cref = struct.unpack_from("<IIII", ab)
                target, ci = ref_index(bref), ref_index(cref)
                path = {CH_TRANSLATE: "translation", CH_ROTATE: "rotation", CH_SCALE: "scale"}.get(chan)
                if path is None or ci >= len(curves) or target >= len(bones):
                    continue
                frames, vals = read_fcurve(curves[ci])
                if not frames:
                    continue
                flat = []
                for v in vals:
                    if path == "translation":
                        v = [x * scale for x in v]
                    elif path == "rotation":
                        n = math.sqrt(sum(x * x for x in v)) or 1.0
                        v = [x / n for x in v]
                    flat += v
                t_acc = gl.accessor([f / fps for f in frames], "f", len(frames), 1, minmax=True)
                v_acc = gl.accessor(flat, "f", len(frames), 4 if path == "rotation" else 3)
                samplers.append(dict(input=t_acc, output=v_acc, interpolation="LINEAR"))
                channels.append(dict(sampler=len(samplers) - 1, target=dict(node=target, path=path)))
            if channels:
                J.setdefault("animations", []).append(dict(name=f"motion_{mi:02d}", samplers=samplers, channels=channels))
        log(f"  {len(J.get('animations', []))} animations")
    return gl.glb()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input")
    ap.add_argument("output", nargs="?")
    ap.add_argument("--scale", type=float, default=0.01)
    ap.add_argument("--no-anim", action="store_true")
    ap.add_argument("--info", action="store_true")
    a = ap.parse_args()
    out = convert(a.input, a.scale, not a.no_anim, a.info)
    if out is not None:
        if not a.output:
            sys.exit("give an output .glb path")
        with open(a.output, "wb") as f:
            f.write(out)
        print(f"wrote {a.output} ({len(out)} bytes)")


if __name__ == "__main__":
    main()
