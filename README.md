## PKZLib
[![Ask DeepWiki](https://deepwiki.com/badge.svg)](https://deepwiki.com/goliathret/PKZLib)
[![Discord Server](https://img.shields.io/badge/-Join%20Server-5865F2?logo=discord&logoColor=white)](https://discord.gg/Pv4STSn6d9)
[![Releases](https://img.shields.io/github/v/release/goliathret/pkzlib)](https://github.com/goliathret/pkzlib/releases)


PKZLib is a C++ library, which aims to recreate parts of the Goliath Engine, created by Beenox, so they can be usable in modern projects, with the main goal being *accurate reading/writing for the engine's proprietary formats*.
This includes chunk handling, and a *Package Manager* for multiple package files at once.

## BaseUtils
BaseUtils is what powers the Goliath Engine's math, logic, and any algorithms implemented in the games. PKZLib contains accurate recreations of the BaseUtils system.

## Building

Header-only C++17, except `Graphics/XenosTexture.cpp` and `BaseUtils/BUPng.cpp`, which build into the
`pkzlib_textures` library on the `thirdparty/textures` submodules (ReXGlue, libsquish, stb). zlib (`contrib/zlib`)
is needed for the `.pkz` container.

```
git submodule update --init
cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out
out/pkzlib_selftest
```

Consumers link the `pkzlib` INTERFACE target.

## Animations

`Resource/RZHAnim.h` plays the skeletal animations (HAnim) of a package, and `Resource/RZAnimEdit.h` changes them
and writes them back: keep some bones, put bones of another clip on, turn the whole body, cut out a part. The rest
of a clip, such as its events, bounds and morphs, goes along as it is.

```cpp
RZAnimEdit shot = RZAnimEdit::Load(heroPackage, 0x70339264);
shot.KeepBones([&](uint32_t bone) { return leftArm.count(bone) != 0; });
shot.Rename("My_Shot");
RZAnimEdit::BuildPackage({shot}, 900).WriteToFile("shot.pkz");
```

`pkztool` does the same from the command line. `bone+` is a bone with all below it:

```sh
pkztool animations BaseHero.pkz Web_Air      # clips, with their CRCs
pkztool bones BaseGameplay.pkz               # the skeleton
pkztool animation shot.pkz 900 BaseAmazing.pkz 0x70339264 --rig BaseGameplay.pkz --keep "Bone_Shoulder_L+" --name My_Shot
```

In a blend tree of the engine, bones without a track show what is played below. So a clip of one arm goes over
any pose of the body.

## Title and platform layouts

Binary layout definitions live in `Formats/<title>/<platform>.h`, such as
`Formats/EOT/Xbox360.h` and `Formats/TASM2/PC.h`. Keep offsets, record sizes,
and chunk versions in the corresponding header. Shared layout structs belong
in `Formats/`. Readers in `Package/`, `Resource/`, and `Geo/` can use the
same struct to decode compatible layouts. Select the layout from the relevant
chunk ID, version, and byte order. Use title metadata when those fields are
ambiguous. Keep typed chunk reads so the compiler's struct layout cannot affect
the on-disk format.

| Title directory | Platform coverage planned |
| --- | --- |
| `SD` | Wii, Xbox 360, PS3, PC |
| `EOT` | Wii, Xbox 360, PS3 |
| `TASM` | Wii, Xbox 360, PS3, PC, Wii U, Vita |
| `TASM2` | Xbox 360, Wii U, PC, PS3, PS4, Xbox One |

Add a platform header when a verified layout needs it. This table tracks the
intended coverage of the repository.

## Schema-driven field dumps (Heavy beta)

`tools/pkzfields.py` walks a raw `.pak` chunk tree and decodes leaf payloads
with composable XML schemas. Engine-wide layouts live in
`schemas/goliath.xml`. Title-specific fields for the dump tools live in the
corresponding XML schema.

```sh
# Decode common package/resource fields.
python tools/pkzfields.py game.pak --chunk GenSub_ResourceHeader

# Add Spider-Man: Edge of Time layouts and inspect its world draw table.
python tools/pkzfields.py level.pak --game eot \
  --chunk RenderOctree_Prims --max-records 8

# Machine-readable output for corpus analysis.
python tools/pkzfields.py game.pak --game eot --json > fields.json
```
