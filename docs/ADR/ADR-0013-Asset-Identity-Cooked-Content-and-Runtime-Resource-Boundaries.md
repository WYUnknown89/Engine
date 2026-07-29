# ADR-0013: Asset Identity, Cooked Content, and Runtime Resource Boundaries

- Status: Accepted for M5 implementation
- Date: 2026-07-29
- Milestone: M5 — Asset Pipeline

## Context

Development sources are expensive and unsafe runtime inputs. The engine needs stable references,
deterministic persisted formats, incremental offline cooking, a headless CPU runtime, and an explicit
boundary between CPU assets and renderer-owned GPU resources.

## Decision

Persistent identity is a UUIDv4 `AssetId`, stored as 16 bytes, ordered lexicographically, and written
as canonical lowercase UUID text. Zero is invalid. Identity survives content, importer-setting,
rename, and move changes; a copied source receives a new ID. Random bytes come through a narrow
cryptographically suitable entropy abstraction. Platform entropy APIs are private, failures are
reported, and tests inject deterministic bytes.

Sources live below `assets-source`; compiled output lives below `assets-compiled`. Source aliases are
ASCII, source-root-relative, case-sensitive `/` paths including extensions. Absolute, drive, UNC,
dot, empty, control-character, backslash, traversal, symlink, and ASCII case-fold-colliding paths are
rejected. Discovery is collected and byte-sorted before diagnostics or import.

Every recognized source has a strict UTF-8 sibling `.assetmeta` v1 file. Metadata uses the
`ARPG_ASSET_META 1` line format and canonical per-type fields. M5 implements shader, mesh, texture,
map, and UI-layout sources end to end. UI layout has semantic schema version zero and remains a
canonical opaque document; M13 owns widget semantics.

`.arpgasset` v1 and `catalog.arpgcat` v1 use explicit fixed-width little-endian fields, checked
arithmetic, exact sizes, reserved-field validation, SHA-256 integrity digests, and no native-struct
dumps. Persistent representational limits are distinct from conservative M5 parser safety limits.
Artifact bodies contain sorted unique dependency IDs followed by the typed payload. Catalog records
are sorted by `AssetId`, include immutable object locators, and are validated transactionally.

Cook keys include identity, type and schema versions, canonical settings, importer identity, defined
source bytes, sorted dependencies and their artifact-body digests, plus shader tool identity and
invocation policy. Aliases are excluded, so a pure move does not change immutable artifact identity.
Engine-owned bytes are deterministic. Shader repeatability is guaranteed only for the identical
supported compiler/validator identity and policy; cross-toolchain and cross-platform SPIR-V equality
is not claimed.

Cooking is synchronous and offline. Artifacts are immutable, and a validated catalog is atomically
published last so failed cooking leaves the prior catalog valid. Dependencies are persisted and the
full graph rejects missing references, duplicates, self-edges, and cycles in deterministic order.
No generic recursive runtime loading is added until a production asset actually needs it.

The headless core owns `AssetCatalog`, `IAssetStore`, `DirectoryAssetStore`, `AssetManager`, typed CPU
assets, and typed `AssetHandle<T>`. Loads are synchronous. Slots append within an epoch and are never
individually removed or reused. `clear()` destroys cached assets and advances the nonzero manager
epoch; stale and wrong-manager handles fail. Prepared lookup and handle resolution perform no I/O or
allocation.

The renderer owns all Vulkan objects. It accepts cooked shader views and synchronous mesh/texture
uploads, copies bytes before returning, and caches GPU resources by `(AssetId, artifact body digest)`.
The same ID with a different resident digest is a controlled error. Renderer handles are opaque,
renderer-specific, non-persistent, validated before command recording, and remain resident until
shutdown. The existing dedicated allocator remains until measurements justify replacement.

## Dependencies

- cgltf v1.15, commit `360db1a95480fe102ae9c69b27c5d101167ff5ba`, archive SHA-256
  `445d135cf793232ae6a585ca1404e4ff28d4f4dbca070689034fe780370ac84a`, MIT.
- LodePNG, commit `ed6fe5825c6a4fbb7f58ab35a4231c7543cd452a`, archive SHA-256
  `c2459a3f9145258f901d262576f7a56ca08087d3b3efeee3ae033c0952120803`, zlib-style license.

Both are tool/compiler dependencies only and are absent from headless runtime builds. `glslc` and
`spirv-val` remain system/Vulkan-SDK prerequisites and are invoked without a shell.

## Consequences and deferred work

M5 deliberately uses synchronous loading/upload and a directory store. Materials, semantic UI,
asynchronous requests, file watching, hot reload, individual unload/eviction, archives, recursive
runtime dependency loading, and allocator replacement are deferred. M5 introduces no World, ECS
map interpretation, navigation, gameplay, or other M6 work.
