#!/usr/bin/env python3
"""Builds a world AppVar (.8xv) for the engine: the file format that src/world.h describes.

Usage: python3 utils/make_world.py [out.8xv] [--preset PRESET] [--name NAME]
                                   [--appvar WORLD] [--ram] [--bin out.bin]

  --preset   test     (default) a 6 x 6 chunk world with features across chunk borders
             dense    every chunk near the 255 voxel limit (benchmarks, worst case)
             random   random boxes of random size, colour and height scattered over the ground plane
             tutorial 24 x 24 chunks: a hub village, paths to a forest, a lake, a hill and a tower
             islands  24 x 24 chunks of sea with small islands (huts, trees, a lighthouse)
             plains   24 x 24 chunks of open grassland with far-apart landmarks
             The last three are large but sparse (a few features in view at once), and stay
             under BIG_WORLD_MAX bytes. Save & Quit needs free RAM the size of the world while
             the game runs (it says so when there is not enough)
  --appvar   the AppVar name on the calculator (the engine lists every AppVar starting with "VXWD", whatever its name)
  --ram      send it to RAM instead of the archive
  --bin      also write the raw AppVar contents

File format (all little endian, src/world.h has the same as C structs):

  header, 48 bytes
    0   4  magic "VXWD"
    4   1  format version (5; 4 is the same without run chunks, and also read)
    5   4  CRC-32 (zlib's) of every byte after this field, to the end of the file
    9  16  world name, NUL terminated (at most 15 characters)
    25  7  last played: year (2 bytes), month, day, hour, minute, second. Year 0: never
    32  1  size_x: chunks along x: the box around the chunks the file lists (the game grows it when it
           saves a block placed outside it). make_world.py centres a world on chunk 127 (margin())
    33  1  size_z: chunks along z
    34  2  spawn cell x (int16)
    36  2  spawn cell z (int16)
    38  1  spawn yaw (256 steps per turn, 0 looks along +z)
    39  1  ground plane material (0 .. 15), or 255: none
    40  1  1: a saved player position follows (written by the game's Save & Quit), 0: none
    41  2  saved cell x (int16)
    43  2  saved cell z (int16)
    45  1  saved feet cell y (int8)
    46  1  saved yaw (256 steps per turn)
    47  1  time of day, 256 steps per day, 0 the start of daylight (written by the game)
  chunk index: one 4 byte entry for each chunk that has voxels (the others are empty), sorted by key,
  then a last entry with key 0xffff. Its size does not depend on the world's size
    0   2  key: cz << 8 | cx (both 0 .. 254)
    2   2  offset of its bytes from the start of the file; the chunks follow each other in index
           order, so a chunk's size is the next entry's offset - its own; the last entry's offset is
           the end of the chunks
  mob block (optional, only between the index and the first record), 85 bytes
    0   4  magic "VXMB"
    4   1  number of mobs (0 .. 8)
    5  80  8 entries of 10 bytes, the unused ones zero: x, z, y (int24, 1/256 cells; y the feet,
           down positive, the ground 0), type (0 zombie, 1 creeper, 2 chicken)
  inventory block (optional, written by the game after the mob block or in its place), 47 bytes
    0   4  magic "VXI3"
    4  30  slots, the first 9 the hotbar, the last 3 the furnace's input, fuel and output: a block
           (0 .. 15), an item (16 rotten flesh, 17 gunpowder, 18 raw chicken, 19 cooked chicken,
           20 charcoal) or 255 empty; every block once (TNT and glass once unlocked), an item once
           if its count > 0
   34   5  item counts (0 .. 99)
   39   1  smelts the furnace's last fuel still gives (0 .. 7)
   40   3  the furnace last opened: cell x, z (low bytes), y (int8; 127 none)
   43   4  achievement bits (15 used); bytes 45, 46: health and hunger below full (0: full)
    (older builds wrote "VXIV", 34 bytes: 27 slots and 3 counts, which the game still reads, and
    "VXI2", which it ignores)
  a chunk is either plain records, 4 bytes each (a count of at most 255: size / 4), or runs (when
  smaller, which is almost always: the writer and the game both use them for every chunk whose runs
  are fewer bytes than its voxels) starting with a byte 0xff, then 3 bytes each (size - 1) / 3
    0   1  x + 8 z of the first voxel (as below)
    1   1  y cell of the first voxel (int8)
    2   1  material << 4 | axis << 3 | (length - 1): length 1 .. 8 voxels of that material, the
           next one at y + 1 (axis 0) or x + 1 (axis 1) from the one before. No faces: the game
           computes them (computeExposure) after loading, with the neighbouring chunks at hand
  records of a plain chunk, 4 bytes each: a voxel
    0   1  x + 8 z, x and z within the chunk (0 .. 7): world cell (8 cx + x, 8 cz + z)
    1   1  y cell (int8, -96 .. 95). y grows downward and the ground is at y = 0, so a floor
           tile is y = 0 and a block standing on it y = -1
    2   1  material (0 .. 15, a block: TNT .. SAND below)
    3   1  exposed faces: +x 1, -x 2, +z 4, -z 8, top 16, bottom 32 (engine.h FACE_*): the
           faces whose neighbouring cell is empty (outside the world counts as empty)

A chunk is a column: 8 x 8 cells, any height, at most 255 voxels. Version 3 (a dense index, one
entry for every chunk of size_x * size_z) is not read.

  edit log (optional, written by the game's Save & Quit when it cannot merge the log into the
  chunk records, or by older builds; this script writes none): the blocks
  placed and broken, one entry per cell that differs from the records above, at the very end
    entries, 5 bytes each, sorted by (chunk, x + 8 z, y) with y compared as y + 128, no two alike
      0   2  chunk key (cz << 8 | cx, both 0 .. 254: any chunk, also one the index does not list)
      2   1  x + 8 z within the chunk
      3   1  y cell (int8, -96 .. 95)
      4   1  material (0 .. 15), or 255: no voxel (one of the records removed)
    then 2  number of entries (at most 1024)
    then 4  "VXED"
  The chunk records end before it, maybe with padding between (a later, shorter log is written
  over the old one, at the end: the file never shrinks). The CRC covers it. The faces of a chunk
  with entries are computed in the game.

With a ground plane, every cell at y >= 0 is solid ground of that material, drawn by the engine as
the background below the horizon, for free. The file then holds no voxels of the ground material
at y >= 0 and none below y = 0 (they could never be seen); voxels of other materials at y = 0
(paths, patches) are drawn over the ground, top face only (the ground counts as solid for the
exposed faces).
"""

import argparse
import struct
import zlib

CHUNK = 8
CHUNK_MAX = 255
Y_MIN, Y_MAX = -96, 95
HEADER_SIZE = 48
VERSION = 4             # a file without run chunks (older builds read it)
VERSION_RUNS = 5        # a file with at least one
RUN_MARK = 0xff
NO_GROUND = 255
MOB_MAX = 8
ZOMBIE, CREEPER, CHICKEN = range(3)
# the materials (colours.c)
TNT, OBSIDIAN, DIRT, GRASS, LOG, COBBLE, STONE, SNOW = range(8)
# chunk coordinates cannot be negative (world.h, 0 .. 254), so a world is moved to their middle, as
# a new world is (world.c): room to grow in every direction
CENTRE = 127


def margin(size):
    """empty chunks before a world `size` chunks across, so that its middle is chunk CENTRE"""
    return CENTRE - size // 2
BRICKS, PLANKS, LAMP, LEAVES, WATER, GLASS, FURNACE, SAND = range(8, 16)
FACES = ((1, 0, 0, 0x01), (-1, 0, 0, 0x02), (0, 0, 1, 0x04), (0, 0, -1, 0x08),
         (0, -1, 0, 0x10), (0, 1, 0, 0x20))         # neighbour offset, FACE_* (y grows downward)


class World:
    def __init__(self, size_x, size_z, name, ground=None):
        self.size_x, self.size_z, self.name = size_x, size_z, name
        self.ground = ground            # ground plane material, or None
        self.cells = {}                 # (x, y, z) -> material
        self.mobs = []                  # (x, y, z, type) in cells, fractions allowed; y the feet
        self.spawn = (size_x * CHUNK // 2, size_z * CHUNK // 2, 0)

    def inside(self, x, z):
        return 0 <= x < self.size_x * CHUNK and 0 <= z < self.size_z * CHUNK

    def set(self, x, y, z, mat):
        if self.inside(x, z):
            assert Y_MIN <= y <= Y_MAX, (x, y, z)
            if self.ground is not None and (y > 0 or (y == 0 and mat == self.ground)):
                self.cells.pop((x, y, z), None)    # part of the ground plane
                return
            self.cells[(x, y, z)] = mat

    def occupied(self, x, y, z):
        # a lamp is drawn as a torch (scene.c): it covers nothing
        return self.cells.get((x, y, z), LAMP) != LAMP or (self.ground is not None and y >= 0)

    def faces(self, x, y, z):
        return sum(bit for dx, dy, dz, bit in FACES if not self.occupied(x + dx, y + dy, z + dz))

    def box(self, x0, x1, y0, y1, z0, z1, mat):
        """every cell with x0 <= x <= x1 and so on (inclusive)"""
        for x in range(x0, x1 + 1):
            for y in range(y0, y1 + 1):
                for z in range(z0, z1 + 1):
                    self.set(x, y, z, mat)

    def tree(self, x, z, height=3, trunk=LOG, leaves=LEAVES):
        for y in range(-1, -height - 1, -1):
            self.set(x, y, z, trunk)
        top = -height - 1
        for dx, dz in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)):
            self.set(x + dx, top, z + dz, leaves)
        self.set(x, top - 1, z, leaves)

    def pack(self):
        """the file, with the world moved margin() chunks along +x and +z, to the middle of a box that
        much wider on every side (cells, spawn and mobs here stay in the world's own coordinates)"""
        mx, mz = margin(self.size_x), margin(self.size_z)
        by_chunk = {}
        for (x, y, z), mat in self.cells.items():
            by_chunk.setdefault((x // CHUNK + mx, z // CHUNK + mz), {})[(x, y, z)] = mat
        chunks = []         # [(cz, cx, records)] of the chunks with voxels, in key order
        for (cz, cx), cells in sorted(((k[::-1], v) for k, v in by_chunk.items()), key=lambda e: e[0]):
            if len(cells) > CHUNK_MAX:
                raise SystemExit(f"chunk ({cx}, {cz}) has {len(cells)} voxels, at most {CHUNK_MAX}")
            assert cx < 255 and cz < 255, "chunk coordinates are at most 254"
            recs = [(x % CHUNK + CHUNK * (z % CHUNK), y, mat, self.faces(x, y, z))
                    for (x, y, z), mat in sorted(cells.items())]
            runs = encode_runs({(r[0], r[1]): r[2] for r in recs})
            chunks.append((cz, cx, recs, runs if len(runs) < 4 * len(recs) else None))

        name = self.name.encode("ascii")
        assert len(name) <= 15, "the name is at most 15 characters"
        sx, sz, syaw = self.spawn
        sx, sz = sx + mx * CHUNK, sz + mz * CHUNK
        index_size = 4 * (len(chunks) + 1)
        body = bytearray()
        index = bytearray()
        offset = HEADER_SIZE + index_size
        mobs = b""
        if self.mobs:
            assert len(self.mobs) <= MOB_MAX
            mobs = b"VXMB" + bytes([len(self.mobs)])
            for x, y, z, kind in self.mobs:
                assert self.inside(int(x), int(z)) and Y_MIN <= y <= Y_MAX and kind <= CHICKEN
                mobs += b"".join(round(v * 256).to_bytes(3, "little", signed=True) for v in (x + mx * CHUNK, z + mz * CHUNK, y))
                mobs += bytes([kind])
            mobs = mobs.ljust(5 + 10 * MOB_MAX, b"\0")
            offset += len(mobs)
        for cz, cx, c, runs in chunks:
            index += struct.pack("<HH", cz << 8 | cx, offset)
            if runs:
                body += runs
                offset += len(runs)
                continue
            for v in c:
                body += struct.pack("<BbBB", *v)
            offset += 4 * len(c)
        index += struct.pack("<HH", 0xffff, offset)
        assert offset <= 65505, f"world too large for one AppVar: {offset} bytes"

        after_crc = (name.ljust(16, b"\0") + struct.pack("<HBBBBB", 0, 0, 0, 0, 0, 0) +
                     struct.pack("<BBhhBB", self.size_x + 2 * mx, self.size_z + 2 * mz, sx, sz, syaw,
                                 NO_GROUND if self.ground is None else self.ground) +
                     bytes(8) + index + mobs + body)
        data = b"VXWD" + bytes([VERSION_RUNS if any(c[3] for c in chunks) else VERSION]) + struct.pack("<I", zlib.crc32(after_crc)) + after_crc
        assert len(data) == offset
        return data, chunks


def encode_runs(local):
    """a chunk as runs (see the format above). local: {(x + 8 z, y): material}. Greedy in (x + 8 z, y)
    order: at the first voxel not in a run, the longer of the lines along x and along y (y on a tie)"""
    used = set()
    out = bytearray([RUN_MARK])
    for xz, y in sorted(local):
        if (xz, y) in used:
            continue
        m = local[(xz, y)]
        lv = lh = 1
        while lv < 8 and local.get((xz, y + lv)) == m and (xz, y + lv) not in used:
            lv += 1
        while lh < 8 and (xz & 7) + lh < CHUNK and local.get((xz + lh, y)) == m and (xz + lh, y) not in used:
            lh += 1
        if lh > lv:
            used.update((xz + i, y) for i in range(lh))
            out += bytes([xz, y & 255, m << 4 | 8 | lh - 1])
        else:
            used.update((xz, y + i) for i in range(lv))
            out += bytes([xz, y & 255, m << 4 | lv - 1])
    return bytes(out)


def to_8xv(data, appvar, archived):
    """a TI-83 Premium CE / TI-84 Plus CE variable file holding one AppVar"""
    name = appvar.encode("ascii")
    assert 1 <= len(name) <= 8
    var_data = struct.pack("<H", len(data)) + data
    entry = (struct.pack("<HHB", 13, len(var_data), 0x15) + name.ljust(8, b"\0") +
             bytes([0, 0x80 if archived else 0]) + struct.pack("<H", len(var_data)) + var_data)
    comment = b"voxel world".ljust(42, b"\0")
    return (b"**TI83F*\x1a\x0a\x00" + comment + struct.pack("<H", len(entry)) + entry +
            struct.pack("<H", sum(entry) & 0xffff))


def floor(w, a=GRASS, b=LEAVES):
    for x in range(w.size_x * CHUNK):
        for z in range(w.size_z * CHUNK):
            w.set(x, 0, z, a if (x + z) % 2 == 0 else b)


def preset_test():
    """6 x 6 chunks (48 x 48 cells) on a green ground plane, spawn in the middle facing +z. Most
    features cross chunk borders (multiples of 8), to exercise the painter order between chunks"""
    w = World(6, 6, "Test World", ground=GRASS)
    n = 6 * CHUNK

    # on the ground plane: a checkered plaza around the spawn and a sand path to the house door
    for x in range(18, 31):
        for z in range(18, 31):
            if (x + z) % 2:
                w.set(x, 0, z, STONE)
    for z in range(22, 30):
        w.set(16, 0, z, SAND)

    # a low wall around the edge of the world
    for i in range(n):
        for y in (-1, -2):
            for x, z in ((i, 0), (i, n - 1), (0, i), (n - 1, i)):
                w.set(x, y, z, STONE)

    # around the spawn (24, 24): roughly the old single-scene layout
    w.box(21, 21, -2, -1, 26, 31, STONE)          # a wall, across the z = 32 border... ends at 31
    w.box(27, 27, -4, -1, 24, 24, BRICKS)     # a brick pillar
    w.box(24, 26, -5, -5, 28, 28, OBSIDIAN)         # a floating slab
    w.box(25, 25, -5, -5, 29, 29, OBSIDIAN)
    w.tree(29, 29)

    # a house across the x = 16 border: walls 3 high with a door, a flat roof
    x0, x1, z0, z1 = 13, 19, 30, 35
    for y in (-1, -2, -3):
        w.box(x0, x1, y, y, z0, z0, PLANKS)
        w.box(x0, x1, y, y, z1, z1, PLANKS)
        w.box(x0, x0, y, y, z0, z1, PLANKS)
        w.box(x1, x1, y, y, z0, z1, PLANKS)
    for y in (-1, -2):
        w.cells.pop((16, y, z0), None)          # the door, facing -z
    w.box(x0, x1, -4, -4, z0, z1, BRICKS)

    # a stepped hill centred on the chunk corner (40, 8): 4 chunks share it
    for level, r in enumerate((5, 4, 3, 2, 1)):
        y = -1 - level
        for x in range(40 - r, 40 + r):
            for z in range(8 - r, 8 + r):
                w.set(x, y, z, SAND if level < 4 else SNOW)

    # a row of pillars along x, one every 3 cells, crossing three chunks
    for x in range(6, 42, 3):
        w.box(x, x, -3, -1, 18, 18, COBBLE)

    # a long wall with gaps along the z = 40 chunk border (cells 39 and 40)
    for x in range(4, 44):
        if x % 10 in (3, 4):
            continue
        w.box(x, x, -2, -1, 40, 40, COBBLE)

    # trees
    for x, z in ((5, 5), (11, 9), (42, 30), (36, 36), (6, 28), (30, 6), (44, 44), (12, 44),
                 (40, 22), (26, 42)):
        w.tree(x, z)

    # a staircase going up towards +x, ending in a platform across the x = 8 / z = 8 corner
    for i in range(5):
        w.box(3 + i, 3 + i, -1 - i, -1, 12, 14, SNOW)
    w.box(8, 11, -5, -5, 10, 15, SNOW)

    # distant towers in the corners (level of detail, far plane)
    for x, z in ((2, 2), (45, 2), (2, 45), (45, 45)):
        w.box(x, x, -8, -1, z, z, BRICKS)

    # mobs around the staircase, and a chicken in the middle of the house
    w.mobs = [(4.5, 0, 10.5, ZOMBIE), (10.5, 0, 16.5, ZOMBIE), (6.5, 0, 16.5, CREEPER),
              (12.5, 0, 12.5, CREEPER), (7.5, 0, 10.5, CHICKEN), (3.5, 0, 16.5, CHICKEN),
              ((x0 + x1 + 1) / 2, 0, (z0 + z1 + 1) / 2, CHICKEN)]

    w.spawn = (24, 24, 0)
    return w


def preset_dense():
    """6 x 6 chunks, each close to the 255 voxel limit: a floor of voxels (no ground plane) plus
    columns of varying height"""
    w = World(6, 6, "Dense World")
    n = 6 * CHUNK
    floor(w)
    seed = 1
    for x in range(n):
        for z in range(n):
            seed = (seed * 1103515245 + 12345) & 0x7fffffff
            h = (seed >> 16) % 7                # 3 per column on average
            if h:
                w.box(x, x, -h, -1, z, z, 1 + (seed >> 8) % 15)
    # trim each chunk to the limit, highest voxels first
    by_chunk = {}
    for (x, y, z) in w.cells:
        by_chunk.setdefault((x // CHUNK, z // CHUNK), []).append((y, x, z))
    for cells in by_chunk.values():
        cells.sort()
        for y, x, z in cells[:max(0, len(cells) - CHUNK_MAX)]:
            del w.cells[(x, y, z)]
    w.spawn = (24, 24, 0)
    return w


def preset_random():
    """6 x 6 chunks on a ground plane with about 120 random boxes (1-3 cells wide and deep, 1-5
    high, random material), spawn in the middle with a clear patch around it. Fixed seed"""
    import random
    rng = random.Random(84)
    w = World(6, 6, "Random Boxes", ground=GRASS)
    n = 6 * CHUNK
    for _ in range(120):
        x, z = rng.randrange(n), rng.randrange(n)
        if abs(x - 24) < 3 and abs(z - 24) < 3:
            continue
        dx, dz, h = rng.randint(0, 2), rng.randint(0, 2), rng.randint(1, 5)
        mat = rng.choice([m for m in range(1, 16) if m not in (GRASS, LAMP, FURNACE, TNT)])
        w.box(x, x + dx, -h, -1, z, z + dz, mat)
    w.spawn = (24, 24, 0)
    return w


# ---- the big, sparse worlds ----
# Large in area, but with features far apart: from anywhere only a few are within the render
# distance (24), so the box count stays near the test world's
BIG = 24                # chunks per side: 192 x 192 cells
BIG_WORLD_MAX = 30000   # bytes (the CRC check at load takes ~2 s per 36 KB)



def house(w, x0, z0, wd, dp, h=3, wall=PLANKS, roof=BRICKS, door="-z", base=0):
    """walls h high around [x0, x0 + wd) x [z0, z0 + dp) standing on y = base, a 2-high door in
    the middle of one side ("-z", "+z", "-x", "+x"), a flat roof"""
    x1, z1 = x0 + wd - 1, z0 + dp - 1
    for y in range(base - 1, base - h - 1, -1):
        w.box(x0, x1, y, y, z0, z0, wall)
        w.box(x0, x1, y, y, z1, z1, wall)
        w.box(x0, x0, y, y, z0, z1, wall)
        w.box(x1, x1, y, y, z0, z1, wall)
    dx, dz = {"-z": ((x0 + x1) // 2, z0), "+z": ((x0 + x1) // 2, z1),
              "-x": (x0, (z0 + z1) // 2), "+x": (x1, (z0 + z1) // 2)}[door]
    for y in (base - 1, base - 2):
        w.cells.pop((dx, y, dz), None)
    w.box(x0, x1, base - h - 1, base - h - 1, z0, z1, roof)


def big_tree(w, x, z, height=4, base=0):
    """a trunk on y = base and a 3 x 3 crown topped by a cross"""
    for y in range(base - 1, base - height - 1, -1):
        w.set(x, y, z, LOG)
    top = base - height - 1
    w.box(x - 1, x + 1, top, top, z - 1, z + 1, LEAVES)
    for dx, dz in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)):
        w.set(x + dx, top - 1, z + dz, LEAVES)


def path(w, a, b, mat=SAND):
    """a 1-wide path on the ground from cell a to cell b (along x, then along z)"""
    (xa, za), (xb, zb) = a, b
    for x in range(min(xa, xb), max(xa, xb) + 1):
        w.cells.setdefault((x, 0, za), mat)
    for z in range(min(za, zb), max(za, zb) + 1):
        w.cells.setdefault((xb, 0, z), mat)


def hill(w, cx, cz, radii, mats):
    """a stepped hill: level k a square of half-size radii[k], one cell high"""
    for level, r in enumerate(radii):
        y = -1 - level
        w.box(cx - r, cx + r, y, y, cz - r, cz + r, mats[min(level, len(mats) - 1)])


def tower(w, cx, cz, r=2, h=8, wall=STONE, top=BRICKS, battlements=True, base=0):
    """a hollow square tower (walls r from the centre) on y = base, a door facing -z, a roof"""
    for y in range(base - 1, base - h - 1, -1):
        for i in range(-r, r + 1):
            for x, z in ((cx + i, cz - r), (cx + i, cz + r), (cx - r, cz + i), (cx + r, cz + i)):
                w.set(x, y, z, wall)
    for y in (base - 1, base - 2):
        w.cells.pop((cx, y, cz - r), None)
    w.box(cx - r, cx + r, base - h - 1, base - h - 1, cz - r, cz + r, top)
    if battlements:
        for i in range(-r, r + 1, 2):
            for x, z in ((cx + i, cz - r), (cx + i, cz + r), (cx - r, cz + i), (cx + r, cz + i)):
                w.set(x, base - h - 2, z, wall)


def scatter(rng, n, spacing, margin, avoid, jitter=None):
    """cells on a jittered grid, spacing apart, margin from the edges, outside the circles in
    avoid ((x, z, radius))"""
    jitter = spacing // 3 if jitter is None else jitter
    out = []
    for gx in range(margin, n - margin, spacing):
        for gz in range(margin, n - margin, spacing):
            x, z = gx + rng.randint(-jitter, jitter), gz + rng.randint(-jitter, jitter)
            if all((x - ax) ** 2 + (z - az) ** 2 > ar * ar for ax, az, ar in avoid):
                out.append((x, z))
    return out


def preset_tutorial():
    """24 x 24 chunks on grass: a village around a well in the middle, sand paths to four areas (a
    forest to the north (+z), a lake to the east (+x), a stepped hill to the south, a tower and
    ruins to the west), pillars in the corners and lone trees between. Spawn on the plaza, facing
    the well and the forest path beyond"""
    import random
    rng = random.Random(1)
    w = World(BIG, BIG, "Tutorial", ground=GRASS)
    n, c = BIG * CHUNK, BIG * CHUNK // 2         # 192 cells, centre 96

    # the plaza: a stone ring of tiles around a well with a roof
    for x in range(c - 5, c + 6):
        for z in range(c - 5, c + 6):
            if max(abs(x - c), abs(z - c)) in (4, 5):
                w.set(x, 0, z, STONE)
    w.box(c - 1, c + 1, -1, -1, c - 1, c + 1, STONE)
    w.cells.pop((c, -1, c), None)
    w.set(c, 0, c, WATER)
    for dx, dz in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        w.box(c + dx, c + dx, -3, -2, c + dz, c + dz, LOG)
    w.box(c - 1, c + 1, -4, -4, c - 1, c + 1, PLANKS)

    # four houses on the diagonals, doors towards the plaza, and two lamps
    house(w, c - 14, c - 14, 6, 5, door="+z")
    house(w, c + 9, c - 14, 5, 6, wall=SAND, roof=PLANKS, door="-x")
    house(w, c - 14, c + 9, 5, 6, wall=SAND, roof=PLANKS, door="+x")
    house(w, c + 9, c + 10, 6, 5, door="-z")
    for x, z in ((c - 8, c - 9), (c + 8, c + 9)):
        w.set(x, -1, z, LOG)
        w.set(x, -2, z, LAMP)

    # the paths
    path(w, (c, c + 6), (c, c + 40))
    path(w, (c + 6, c), (c + 40, c))
    path(w, (c, c - 6), (c, c - 40))
    path(w, (c - 6, c), (c - 40, c))

    # north: the forest, either side of the path's end
    for x, z in scatter(rng, n, 7, 0, []):
        if 2 < abs(x - c) < 30 and c + 44 <= z <= c + 80:
            big_tree(w, x, z, rng.randint(3, 5))

    # east: a lake with a sand shore, a jetty and a boat
    lx, lz = c + 52, c
    for x in range(lx - 9, lx + 10):
        for z in range(lz - 9, lz + 10):
            d = (x - lx) ** 2 + (z - lz) ** 2
            if d <= 49:
                w.set(x, 0, z, WATER)
            elif d <= 81:
                w.set(x, 0, z, SAND)
    w.box(lx - 9, lx - 3, -1, -1, lz, lz, PLANKS)
    w.box(lx, lx + 4, -1, -1, lz - 3, lz - 3, PLANKS)
    w.box(lx + 1, lx + 3, -1, -1, lz - 4, lz - 2, PLANKS)
    w.cells.pop((lx + 2, -1, lz - 3), None)

    # south: a stepped hill with a flag on top
    hx, hz = c, c - 54
    hill(w, hx, hz, (6, 5, 4, 3, 2, 1, 0), (GRASS, GRASS, GRASS, STONE, STONE, SNOW))
    w.box(hx, hx, -11, -8, hz, hz, LOG)
    w.box(hx + 1, hx + 2, -11, -10, hz, hz, BRICKS)

    # west: a tower, and ruined walls around it
    tx, tz = c - 52, c
    tower(w, tx, tz, r=2, h=9)
    for i in range(-10, 11):
        if rng.random() < 0.55:
            w.box(tx + i, tx + i, -rng.randint(1, 3), -1, tz - 10, tz - 10, COBBLE)
        if rng.random() < 0.55:
            w.box(tx - 10, tx - 10, -rng.randint(1, 3), -1, tz + i, tz + i, COBBLE)

    # the corners: tall pillars of different blocks, seen from afar
    for (x, z), mat in zip(((16, 16), (n - 18, 16), (16, n - 18), (n - 18, n - 18)),
                           (BRICKS, SAND, STONE, COBBLE)):
        w.box(x, x + 1, -10, -1, z, z + 1, mat)

    # lone trees and rocks elsewhere, off the paths
    avoid = [(c, c, 20), (c, c + 62, 36), (lx, lz, 14), (hx, hz, 12), (tx, tz, 16)]
    for x, z in scatter(rng, n, 16, 6, avoid):
        if abs(x - c) <= 2 or abs(z - c) <= 2:
            continue
        if rng.random() < 0.8:
            big_tree(w, x, z, rng.randint(3, 5))
        else:
            w.box(x, x + 1, -1, -1, z, z + rng.randint(0, 1), STONE)

    w.spawn = (c, c - 8, 0)
    return w


def preset_islands():
    """24 x 24 chunks of sea (the ground plane) with small sandy islands one cell high, on a
    jittered grid 30 cells apart, each with a tree, a hut or a rock; a lighthouse island in the
    middle, where the player starts. The sea can be walked on"""
    import random
    rng = random.Random(2)
    w = World(BIG, BIG, "Islands", ground=WATER)
    n, c = BIG * CHUNK, BIG * CHUNK // 2

    def island(cx, cz, r):
        for x in range(cx - r, cx + r + 1):
            for z in range(cz - r, cz + r + 1):
                d = (x - cx) ** 2 + (z - cz) ** 2
                if d <= r * r + r:
                    w.set(x, -1, z, SAND if d > (r - 1.5) ** 2 else GRASS)

    island(c, c, 6)
    tower(w, c, c + 2, r=1, h=8, wall=SNOW, top=BRICKS, battlements=False, base=-1)
    w.set(c, -11, c + 2, LAMP)
    w.box(c, c, -1, -1, c - 12, c - 7, PLANKS)            # a jetty to the south
    for x, z in scatter(rng, n, 30, 12, [(c, c, 20)], jitter=7):
        r = rng.randint(3, 5)
        island(x, z, r)
        k = rng.random()
        if k < 0.5:
            big_tree(w, x, z, rng.randint(3, 4), base=-1)
        elif k < 0.75 and r >= 4:
            house(w, x - 2, z - 2, 4, 4, h=2, wall=PLANKS, roof=BRICKS, base=-1,
                  door=rng.choice(("-z", "+z", "-x", "+x")))
        else:
            w.box(x, x + 1, -3, -2, z, z, STONE)
    w.spawn = (c, c - 4, 0)
    return w


def preset_plains():
    """24 x 24 chunks of open grass with far-apart landmarks: a stepped pyramid, a stone circle, a
    ruined wall, a white tower, a pond, a field of dunes, lone trees; a camp at the spawn"""
    import math
    import random
    rng = random.Random(3)
    w = World(BIG, BIG, "Plains", ground=GRASS)
    n, c = BIG * CHUNK, BIG * CHUNK // 2

    # a stepped pyramid to the north-east
    px, pz = c + 48, c + 48
    hill(w, px, pz, (5, 4, 3, 2, 1, 0), (SAND, SAND, SAND, SAND, SAND, COBBLE))
    w.set(px, -7, pz, LAMP)                                 # a torch on the top

    # a stone circle with lintels to the north-west
    sx, sz = c - 48, c + 44
    stones = [(round(sx + 7 * math.cos(2 * math.pi * k / 12)),
               round(sz + 7 * math.sin(2 * math.pi * k / 12))) for k in range(12)]
    for k, (x, z) in enumerate(stones):
        w.box(x, x, -3, -1, z, z, STONE)
        if k % 2 == 0:                  # a lintel on each pair of stones
            w.set(x, -4, z, STONE)
            w.set(stones[k + 1][0], -4, stones[k + 1][1], STONE)
    w.box(sx, sx, -1, -1, sz - 1, sz + 1, COBBLE)

    # a ruined wall across the south
    for x in range(c - 30, c + 30):
        if rng.random() < 0.7:
            w.box(x, x, -rng.randint(1, 3), -1, c - 50, c - 50, COBBLE)

    # a snow tower to the east, a pond to the west
    tower(w, c + 60, c - 10, r=2, h=10, wall=SNOW, top=BRICKS)
    qx, qz = c - 56, c - 12
    for x in range(qx - 6, qx + 7):
        for z in range(qz - 6, qz + 7):
            if (x - qx) ** 2 + (z - qz) ** 2 <= 30:
                w.set(x, 0, z, WATER)

    # low sand dunes in the far south-east
    for x, z in scatter(rng, n, 9, 0, []):
        if x > c + 40 and z < c - 40:
            w.box(x, x + 2, -1, -1, z, z + 1, SAND)
            if rng.random() < 0.4:
                w.set(x + 1, -2, z, SAND)

    # the camp at the spawn: a fire and two tents
    w.set(c, 0, c + 3, COBBLE)
    w.set(c, -1, c + 3, LAMP)
    for tx in (c - 4, c + 3):
        w.box(tx, tx + 1, -1, -1, c + 6, c + 8, SNOW)
        w.box(tx, tx + 1, -2, -2, c + 6, c + 8, BRICKS)

    # lone trees and bushes
    avoid = [(c, c, 12), (px, pz, 10), (sx, sz, 12), (c + 60, c - 10, 8), (qx, qz, 10)]
    for x, z in scatter(rng, n, 18, 6, avoid):
        if x > c + 36 and z < c - 36:
            continue
        if rng.random() < 0.7:
            big_tree(w, x, z, rng.randint(3, 6))
        else:
            w.box(x, x + 1, -1, -1, z, z + 1, LEAVES)
    w.spawn = (c, c, 0)
    return w


PRESETS = {"test": preset_test, "dense": preset_dense, "random": preset_random,
           "tutorial": preset_tutorial, "islands": preset_islands, "plains": preset_plains}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("out", nargs="?", default="bin/WORLD.8xv")
    ap.add_argument("--preset", default="test", choices=tuple(PRESETS))
    ap.add_argument("--name")
    ap.add_argument("--appvar", default="WORLD")
    ap.add_argument("--ram", action="store_true")
    ap.add_argument("--bin")
    a = ap.parse_args()

    w = PRESETS[a.preset]()
    if a.name:
        w.name = a.name
    data, chunks = w.pack()
    if w.size_x >= BIG:
        assert len(data) <= BIG_WORLD_MAX, f"{len(data)} bytes: over BIG_WORLD_MAX"
    with open(a.out, "wb") as f:
        f.write(to_8xv(data, a.appvar, not a.ram))
    if a.bin:
        with open(a.bin, "wb") as f:
            f.write(data)
    counts = [len(c[2]) for c in chunks] or [0]
    print(f"wrote {a.out}: \"{w.name}\", {w.size_x} x {w.size_z} chunks, {len(w.cells)} voxels, "
          f"at most {max(counts)} per chunk, "
          f"{len(data)} bytes")


if __name__ == "__main__":
    main()
