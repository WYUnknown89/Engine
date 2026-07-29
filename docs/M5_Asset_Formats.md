# M5 Asset Format Contracts

## Scope

This document fixes the persisted M5 authoring and cooked-format contracts.
All integers are unsigned fixed-width little-endian values. Floating-point
fields are finite IEEE-754 binary32 bit patterns written little-endian. Readers
reject unsupported versions, nonzero reserved fields, impossible counts,
truncation, trailing bytes, digest mismatches, and values above the documented
M5 safety limits.

## Identity and virtual paths

`AssetId` is a persistent RFC 4122 UUIDv4. Text uses lowercase canonical
`8-4-4-4-12` form; the wire form is the 16 UUID bytes in text order. Zero is
invalid. A rename, move, or content edit does not change identity.

Virtual paths are source-root-relative printable ASCII paths with `/`
separators and source extensions included. Absolute, drive, UNC, empty, dot,
traversal, backslash, control-character, Windows-forbidden, trailing-dot/space,
DOS-device-name, duplicate, and ASCII case-fold-colliding paths are rejected.

## Authoring metadata v1

Every recognized source has a tracked sibling named
`<source-name>.assetmeta`. The file is non-BOM UTF-8, uses LF, ends in one LF,
contains no duplicate or unknown keys, and has this exact line grammar:

```text
ARPG_ASSET_META 1
asset_id=<canonical UUIDv4>
asset_type=<shader|mesh|texture|map|ui_layout>
```

Shader metadata adds `shader_stage=<vertex|fragment>`. Texture metadata adds
`colour_space=<srgb|linear>` and `alpha_mode=<straight|opaque>`. No other M5
type has importer settings. Any type may add one
`dependencies=<uuid>,<uuid>,...` field. Dependency IDs are canonical,
strictly sorted, unique, non-self, and must resolve within the discovered
source tree. Missing references and cycles are rejected before import.

Recognized source suffixes are `.vert.glsl`, `.frag.glsl`, `.glb`, `.png`,
`.amap`, and `.uilayout`.

## AMAP v1 authoring container

AMAP is the safe M5 map-pipeline input and CPU `MapAsset` proof. It does not
create an M6 World or define navigation semantics.

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | ASCII `ARPGAMAP` |
| 8 | 2 | version = 1 |
| 10 | 2 | header size = 92 |
| 12 | 4 | flags = 0 |
| 16 | 4 | reserved = 0 |
| 20 | 4 | width |
| 24 | 4 | height |
| 28 | 4 | tile encoding = 1 |
| 32 | 4 | reserved = 0 |
| 36 | 4 | origin X |
| 40 | 4 | origin Z |
| 44 | 4 | cell size |
| 48 | 4 | reserved = 0 |
| 52 | 8 | payload byte count |
| 60 | 32 | SHA-256 of tile payload |
| 92 | variable | one byte per tile, row-major |

Width and height are nonzero, their product equals the payload size, and the
M5 parser limit is 16,777,216 cells. Cell size is finite and positive. Tile
values are `0x00` void/wall, `0x01` walkable floor, `0x02` player spawn, and
`0x03` enemy spawn.

## Opaque UI layout v1

The source is canonicalized from CRLF to LF and must begin with
`ARPG_UI_LAYOUT_OPAQUE 1\n`. It has a nonempty opaque body, one final LF, no
blank final line, forbidden controls, or trailing line whitespace, and is at
most 64 KiB. Its semantic schema is zero. M13, not M5, owns UI widget meaning.

## Cook key v1

The SHA-256 cook key hashes a domain tag followed by explicit little-endian
fields: identity, asset type, artifact and payload schema versions,
length-prefixed importer identity, canonical metadata, captured source bytes,
dependency count, sorted dependency identities/body digests when dependencies
exist, and the length-prefixed shader compiler/validator identity for shaders.
Aliases are excluded, so a pure move retains the immutable object locator.

The compiler validates the complete source graph before import. It processes
dependencies before consumers and includes each direct dependency's artifact
body digest in the consumer cook key. A changed dependency body therefore
recooks its direct consumers while unrelated immutable artifacts are reused.

## `.arpgasset` v1

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | `ARPGAST\0` |
| 8 | 2 | artifact version = 1 |
| 10 | 2 | header size = 128 |
| 12 | 2 | asset type |
| 14 | 2 | typed payload schema |
| 16 | 4 | flags = 0 |
| 20 | 4 | reserved = 0 |
| 24 | 16 | AssetId |
| 40 | 4 | dependency count |
| 44 | 4 | reserved = 0 |
| 48 | 8 | dependency bytes |
| 56 | 8 | payload bytes |
| 64 | 32 | cook key |
| 96 | 32 | SHA-256 of dependency bytes plus payload |
| 128 | variable | sorted dependency IDs, then typed payload |

Artifact objects are immutable and use
`objects/<compact-asset-id>/<cook-key>.arpgasset`.

Typed payload schemas are v1 except UI semantic schema zero:

- shader: stage, reserved fields, SPIR-V word count, then LE SPIR-V words;
- mesh: counts, bounds, 32-byte position/normal/UV vertices, U32 indices, and
  submesh index ranges;
- texture: dimensions, colour/alpha enums, reserved field, byte count, RGBA8;
- map: dimensions, tile encoding, origin/cell values, reserved fields, byte
  count, and tiles;
- UI layout: container version 1, semantic version 0, flags, byte count,
  document SHA-256, and canonical opaque bytes.

The M5 artifact parser limit is 512 MiB. SPIR-V is limited to 16 MiB, decoded
RGBA8 to 256 MiB, and UI layout data to 64 KiB.

## `catalog.arpgcat` v1

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | `ARPGCAT\0` |
| 8 | 2 | catalog version = 1 |
| 10 | 2 | header size = 68 |
| 12 | 4 | flags = 0 |
| 16 | 4 | reserved = 0 |
| 20 | 4 | record count |
| 24 | 4 | reserved = 0 |
| 28 | 8 | body byte count |
| 36 | 32 | SHA-256 of catalog body |
| 68 | variable | records sorted by AssetId |

Each record has a 100-byte fixed header: AssetId, type, payload schema, cook
key, artifact body digest, dependency count, alias byte count, locator byte
count, and a zero reserved field. Sorted dependency IDs, alias bytes, and
locator bytes follow.

The compiler validates all artifacts and the complete catalog in memory,
publishes immutable objects, writes a temporary catalog, and atomically
replaces `catalog.arpgcat` last. A failed cook therefore leaves the prior
published catalog valid. The M5 catalog parser limit is 256 MiB and 1,000,000
records.

On incremental cooks, the compiler calculates the expected cook key before
import. If that immutable locator already contains an exactly matching,
fully validated artifact, import is skipped and its digest feeds dependent
cook keys. Existing bytes at an immutable locator must match exactly; they are
never overwritten. Shader subprocesses are invoked without a shell, use an
entropy-named exclusive staging directory, and cap captured diagnostics at
1 MiB.

## Runtime contract

`DirectoryAssetStore`, `AssetCatalog`, and `AssetManager` are importer- and
Vulkan-free. Loading is synchronous. Typed handle slots append within a
manager epoch; no individual unload or slot reuse exists. `clear()` advances
the nonzero epoch, invalidating earlier handles. Cached lookup and handle
resolution perform no I/O or allocation.

The renderer synchronously copies cooked shader, mesh, and texture data into
renderer-owned resources. It caches mesh/texture resources by AssetId and
artifact body digest, rejects a different resident digest for the same ID,
validates opaque GPU handles before recording, and retains resources until
renderer shutdown.
