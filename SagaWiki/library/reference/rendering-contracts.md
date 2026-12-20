---
title: Rendering and graphics contracts
status: bounded
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# Rendering and graphics contracts

This reference describes the current public vocabulary, private backend ownership, frame path, coordinate convention, material and lighting boundaries, world-interest input, and evidence levels for SagaEngine graphics. It is a contract map, not a claim that the renderer or external graphics SDK is finished.

## Ownership split

`Engine/Source/Runtime/RHI` owns the lower-level graphics abstraction: vendor-neutral handles and descriptions, device-facing operations, binding validation, frame-resource vocabulary, backend selection, and private native backend implementation. `Engine/Source/Runtime/Render` owns scene-facing policy: views, cameras, render entities, frame snapshots, culling, LOD, materials, render graph vocabulary, world interest, and submission to an `IRenderBackend`.

SagaGraphics (`SagaEngine/Graphics`, with `IGraphicsBackend` as its backend interface) is the only Saga RHI. The earlier `SagaEngine/RHI` layer (`IRHI` and its handle and descriptor types) never had a backend and was removed together with the renderer scaffolding built on it; architecture tests keep that vocabulary from returning.

The private Diligent implementation spans the intended RHI/Render backend owners. Native device, immediate context, swapchain, pipeline, texture, buffer, descriptor/binding, capture, and synchronization details do not become public contract merely because a test needs to inspect them.

Programs select configuration and host a loop. They do not create an independent Diligent device lifecycle. UI and editor modules can submit engine-level render data, but they do not own native swapchain lifetime unless an explicit host integration contract delegates it.

## Public graphics vocabulary

The public RHI/graphics surface uses backend-neutral concepts:

- opaque buffer, texture, shader, pipeline, view, and sampler handles;
- resource descriptions and usage/access flags;
- pipeline rasterizer, depth/stencil, blend, topology, and shader descriptions;
- binding layouts, binding values, validation results, and fallback status;
- frame resource classes and budget/status snapshots;
- backend request, capability, health, failure, and diagnostic values.

Opaque handles separate identity from native pointers. A handle can be generation-aware so a destroyed slot cannot be mistaken for a newly created object at the same index. Public query APIs can report registered state and approximate logical accounting without exposing a Diligent interface pointer.

Registration or CPU validation is not the same claim as native GPU allocation. A resource description can validate, receive a handle, and appear in a registry while a specific path remains CPU-only. Documentation and tests must state whether evidence reaches actual native creation, upload, binding, draw, or pixel output.

### Target and install boundary

The public graphics target/export exposes only vendor-neutral include and link requirements. Private graphics implementation can depend on the canonical Diligent runtime target. Installed headers/targets must not include or ship Diligent/native SDK headers as if they were SagaEngine API, and an installed consumer must not need private source roots.

Third-party license material can be installed for an artifact without installing the vendor's development headers or backend target. License inclusion and public API exposure are separate decisions.

## Public render vocabulary

The public Render surface describes engine concepts:

- camera, frustum, view, and frame context;
- render entity and render-world input;
- deterministic frame snapshots and draw packets;
- culling and LOD policy;
- material and mesh asset values;
- material graph and runtime build contracts;
- render pipeline and feature configuration;
- render streaming/residency decisions;
- backend interface/factory and submission results.

Some current public headers remain broader than an ideal stable SDK. Their presence records in-tree contract or transitional public-internal debt, not a promise of permanent binary compatibility. Concrete graph compilation, command recording, built-in pass classes, native resource owners, device services, capture, caches, and backend frame execution belong private.

## Config-first extension boundary

Render customization starts with declarative configuration rather than arbitrary native callbacks. There is no public pipeline-configuration type today; one is added when a renderer feature actually reads it, and the private renderer validates such values before translating them into graph and backend operations.

A future custom-pass or plugin boundary would require explicit lifecycle, ordering, resource declaration, validation, compatibility, thread, backend-access, and failure rules. Naming a registry today would imply those rules already exist. Current code must not expose the graphics backend or a native command list to a consumer callback simply to create a quick extension seam.

Allowed public extension data is copied, stable, and engine-owned. Forbidden extension data includes mutable graph compiler state, transient resource lifetime internals, backend caches, native descriptor objects, concrete pass implementation objects, or ownership of presentation.

## Canonical coordinate convention

SagaEngine graphics uses a right-handed coordinate system:

- `+X` points right;
- `+Y` points up;
- camera/world forward is `-Z`;
- clip-space depth is zero at the near plane and one at the far plane;
- counter-clockwise winding is front-facing under the default convention;
- projection/view/model multiplication follows the current math contract;
- normal transformation uses inverse-transpose semantics when non-uniform transforms require it.

Texture and shadow coordinate conversion must have one owner. A backend adjustment such as vertical inversion is applied exactly once. CPU culling, projection math, mesh import, shader transforms, back-face culling, depth tests, frame capture, and shadow projection must agree. A platform adapter may translate the convention for a native API, but it does not redefine engine space.

## Backend selection and capability reporting

Configuration expresses a preference and acceptable fallback. The private factory selects among compiled and available backends in a deterministic order. The request value is not proof that every named backend is present, tested, or equivalent.

Capability state distinguishes:

- not requested;
- requested and available;
- requested but unavailable/unsupported;
- disabled by selected profile or safe fallback.

Capabilities should be conservative. A feature is not advertised because the vendor API could theoretically support it. It is advertised when the selected engine path implements and validates it under the declared backend. Health/failure values distinguish unavailable backend, initialization failure, invalid configuration, minimized/skip conditions, and later runtime failure without exposing native error objects as public ABI.

Capability fallback is deterministic. Required capability failure blocks initialization or the requesting workflow. Optional capability failure selects a declared lower-quality/disabled path and reports it. It never silently maps a requested native API to another while continuing to report the requested API as active.

## Native lifecycle

`DiligentDeviceFactory.cpp` is the singular private native device/context/swapchain creation owner in the current layout. The resulting services are passed through private backend contracts. No Render extension, program, test fixture, or UI adapter creates a second independent native lifecycle for normal engine rendering.

The lifecycle order is:

1. validate backend request and platform/window input;
2. create the native device/context and presentation objects;
3. establish fallback resources, bindings, frame slots, and backend caches;
4. initialize Render resources and higher-level pipelines;
5. execute frames;
6. stop new submissions and drain owned work;
7. release render/native resources in dependency order;
8. destroy presentation and device services.

Normal frame flow does not call global `WaitForIdle`. Per-frame synchronization and frame-slot/timeline ownership preserve throughput and correctness. Full idle waits are reserved for teardown or a diagnostic capture/recovery action that explicitly requires them.

## Frame lifecycle

The high-level backend contract follows begin, submit, and end/present semantics. `BeginFrame` establishes the current render target/frame slot and resets per-frame diagnostics. Render constructs or receives a `RenderFrameSnapshot`, culls and orders visible items, builds draw submissions, and submits through the backend. `EndFrame` finalizes/presents and advances lifetime tracking.

### Command recording

`GraphicsCommandList` records engine-level commands: begin and end a render pass, set a pipeline, binding set, inline constants, vertex buffer or index buffer, set the viewport and scissor, and draw with or without indices. A render pass is described by `GraphicsRenderPassDesc`, which names up to eight color targets and one depth target, each with a load operation (load, clear or don't care) and a store operation. Clearing happens through a pass's load operation; there is no separate clear command. The current swapchain image is the reserved `SwapchainTextureHandle()`, which a backend reports through `GetSwapchainTexture()` and which is invalid when the backend is headless or has no swapchain.

A list can also hold timing scopes: `BeginTimingScope(name)` and `EndTimingScope()` mark work whose GPU time the backend reports under that name. Scopes sit outside render passes, do not nest and need a name; a scope closed with nothing in it is dropped, and `Close` refuses a list with a scope still open. `IGraphicsBackend` takes the same two calls for work issued straight to the backend, and `GpuTimings()` returns `GraphicsGpuTimingReport`: whether the device can time itself, the frames averaged, the frame time and each scope in the order it first ran, summed when a name runs twice in a frame. The report is averaged over about half a second and trails the frame by a few frames, because a frame is read only once the GPU has finished it. The Null backend measures nothing. `IRenderBackend::GpuPassTimings()` passes the report on, with an empty default like `QualityReport()`.

A `PipelineDesc` also sets the raster and depth state: `cullMode` (none, back or front, with `frontCounterClockwise` naming the front face), `slopeScaledDepthBias` for shadow casters, `alphaBlend` for blending over the target, and `depthCompare`, which is `Less` unless a pipeline draws at the far plane of a target cleared to it and needs `LessEqual`, as the sky does. A pipeline with no color target is depth only. A vertex attribute is one to four floats (`Float32` to `Float32x4`) or four bytes. A `SamplerDesc` filters linearly or nearest, wraps, clamps or mirrors, may be anisotropic with 2 to 16 taps (`maxAnisotropy`), and may compare: with `compare` set to `LessEqual` or `GreaterEqual` it returns the share of taps that pass against a depth reference, for shadow maps, and is then never anisotropic.

### Compute passes

A list also records compute work. `BeginComputePass()` opens a compute pass and `EndComputePass()` closes it; only one pass, render or compute, is open at a time, and timing scopes and mip generation stay outside both. In a compute pass a list sets a compute pipeline, its binding set and inline constants, and calls `Dispatch(x, y, z)` with at least one thread group on each axis; vertex and index buffers, the viewport, the scissor and draws belong to render passes and are rejected there with `ComputePassOpen`, and a dispatch outside a compute pass with `ComputePassNotOpen`. The pipeline and constants of one compute pass do not carry into the next, and the list counts compute passes and dispatches in its diagnostics. A compute pipeline is a `PipelineDesc` that names only `computeShader` and its binding layout; `MakeComputePipelineDesc` fills one in and `IsValidComputePipelineDesc` rejects one with any other shader, a vertex layout, targets or depth state. A shader of stage `Compute` is HLSL with its `numthreads`. At submit, a compute pipeline set in a render pass, or a graphics pipeline in a compute pass, fails the list with `PipelineKindMismatch`; `QueryResource` reports which a pipeline is through `computePipeline`.

A compute shader writes textures through `StorageTexture` binding slots. Such a slot is one required element read only by compute shaders, with no sampler and no fallback, and its resource names a texture and the `mipLevel` it writes; every other slot type leaves the mip at 0. The shader reads slot `N` as `RWTexture2D SagaStorage<N>`, or `RWTexture3D` for a volume (`GraphicsStorageTextureName`). The texture needs `TextureUsageFlags::Storage`: a 2D image, not a target, with up to a full mip chain, or a `Texture3D` volume of one mip and up to `kMaxGraphicsTexture3DDepth` (256) slices that a dispatch writes whole and a shader samples as `Texture3D`, in a storage format (`IsStorageFormat`: the single-channel formats `R8Unorm`, `R8Uint`, `R32Float` and `R32Uint`, `Rgba8Unorm`, `Rgba16Float` or `Rgba32Float`), and it may also be `Sampled`. The integer formats (`IsIntegerFormat`) are read with `Load` and never filtered. Each dispatch sees what earlier dispatches and passes of the list wrote; the Diligent backend lets go of the last render pass's targets when a compute pass begins and leaves the barriers to Diligent's state tracking.

Recording rejects a command that breaks the list's rules and records nothing for it: a command after `Close`, a nested render pass, a draw outside a pass, a draw or binding set without a pipeline, an indexed draw without an index buffer, an empty draw, a vertex slot out of range, constants without a pipeline or of a bad size, or an invalid handle. The list counts rejected commands and keeps the last error. Pipeline and index buffer state do not carry across render passes.

### Inline constants

A binding layout slot of type `InlineConstants` declares a block of `constantBytes` that the command list supplies instead of the binding set. The size is a nonzero multiple of 16 bytes and at most 8 KB (`kMaxGraphicsInlineConstantBytes`, enough for 128 bone matrices); the slot has an array count of one, no fallback policy and no paired sampler, and a binding set may not name a resource for it. Only inline slots add their size to the layout key, so every older layout keeps its key.

`SetConstants(slot, bytes)` copies the bytes into the list. It needs an open render or compute pass and a pipeline. The values stay set for every later draw or dispatch of the pass until set again, and a new pass starts without them. A new binding set keeps the values of the slots its layout also declares with the same size and drops the rest, so draws whose layouts differ, such as skinned and static ones, can share a pass. At submit, every draw and dispatch must have exactly the inline slots of the bound set, each with its declared size, or the list fails with `ConstantsMismatch`. A list that needs more than 16 MB of constants in one frame (`kMaxGraphicsFrameConstantBytes`, counted at 256-byte alignment) fails with `ConstantUploadOverflow`.

A shader reads slot `N` as `cbuffer SagaConstants<N>`, so slot 0 is `SagaConstants0`. The Diligent backend makes that variable dynamic and copies each frame's constants into a 1 MB uniform buffer owned by the frame slot. When a chunk is full the frame opens another one and counts it in the upload diagnostics; past 16 chunks the list that overflows fails with `ConstantUploadOverflow`, nothing from it is drawn, and its bytes are taken back so a later list of the same frame still fits. A frame slot's chunks are reused only after the GPU is done with that slot. Before each draw whose constants or binding set changed, the backend points every constant variable at its range and commits the binding. Fixed `CameraCB`/`BoneCB` constant buffers still use their current path until they move to inline constants.

The other binding types are named by slot in the same way, never by what a material uses them for: texture slot `N` is `SagaTexture<N>`, the sampler paired with it is `SagaTexture<N>_sampler`, a sampler that no texture names is `SagaSampler<N>`, a constant buffer is `SagaBuffer<N>` and a storage texture is `SagaStorage<N>`. Every slot has a name, so a layout is not limited to the first two texture slots. `GraphicsTextureName`, `GraphicsPairedSamplerName`, `GraphicsSamplerName`, `GraphicsBufferName` and `GraphicsStorageTextureName` return them. The scene shaders use these names as well; their readable names (`g_Albedo`, `g_ShadowMap` and the rest) are only macros over them.

`IGraphicsBackend::Submit` takes a closed list during an open frame. It first checks that every target, pipeline, binding set and buffer is still live, then resolves every command to native objects, and only then issues native work. If any step fails, nothing from that list reaches the device and `GetLastSubmitFailure()` names the reason. A headless backend validates the list without drawing.

An invalid phase transition is diagnosed: submit before begin, a second begin, end without begin, stale resource submission, or a submission incompatible with the active frame configuration is rejected. The renderer must not continue by drawing with undefined old state.

Frame data is snapshot-like. Simulation and replication do not expose mutable ECS storage to an asynchronous renderer. A snapshot carries the view family, visible/draw data, stable resource handles, and diagnostics/counters needed for that frame. This establishes a possible render-thread boundary without claiming a dedicated render thread is currently complete.

### Overlay submission

Render exposes engine-owned overlay vertices, indices, texture handles, scissor state, draw commands, and typed submission results. The private Diligent path owns transient vertex/index upload, texture creation and destruction, scissor conversion, draw ordering, and native error translation. RmlUi types do not enter Render public contracts, and Diligent types do not enter UI.

An overlay frame is accepted only during the active frame after world submission and before end/present. Invalid texture generations, ranges, scissors, phases, uploads, or device state return a typed failure instead of reusing stale GPU state. A minimized frame can be skipped without corrupting the next frame; shutdown releases UI-owned GPU resources before renderer teardown and remains safe when repeated.

## Render world and interest

`RenderWorld` is the rendering representation of scene-facing entities. It does not own gameplay authority. Extraction maps relevant simulation/client state into render entities and frame packets. Removing a render entity does not delete the authoritative entity; an authoritative entity can exist while it is not rendered.

Four decisions remain separate:

| Decision | Question |
| --- | --- |
| Network relevance | Should data cross the network for this client? |
| Client/world streaming relevance | Should the client retain/load this world cell or entity? |
| Render visibility | Does the item contribute to this view after frustum/occlusion/policy? |
| Resource residency | Which mesh LOD or texture mip bytes/device resources are needed? |

One can inform another, but they are not aliases. The renderer can request resources based on view distance and material importance. It may not promote visibility into server authority or persistence truth.

## Culling, LOD, and residency

CPU-side culling uses the canonical view/frustum contract and produces deterministic decisions for the same snapshot. LOD selection considers distance, projected importance, asset availability, and configured policy. Missing ideal data results in a declared fallback or omission with diagnostics, not an out-of-range resource access.

`RenderStreamingResidency` interprets which texture mip or geometry LOD should be requested. The `Resources` module remains owner of byte streaming and generic residency. Render owns texture/geometry pool policy and GPU lifetime. A resource request records priority and fallback reason so diagnostics can explain visible degradation.

Texture and geometry budgets are estimates for the allocations the owner can measure. CPU source bytes, decoded objects, staging memory, and native GPU allocations are reported separately when possible. A logical registry byte count must not be described as exact physical GPU memory.

## Materials

A material contract separates authoring graph, compiled/derived representation, runtime parameters, and native pipeline/binding state. The authoring graph is project source or editor model. Generated shader/material artifacts are derived and freshness-checked. Runtime material build validates parameter kinds, resource references, shader/pipeline requirements, and fallback behavior. Private RHI code creates native objects.

Material graph categories can include constants, parameters, texture sampling, math, vector operations, coordinate inputs, and output nodes only where the current contract supports them. A node appearing in an authoring descriptor does not prove a complete shader compiler or every combination. Unsupported nodes or connections produce diagnostics rather than silently changing the material.

Parameter overrides identify the parameter and expected kind. Missing resources can use explicit engine fallback bindings; kind mismatch and invalid handles remain errors. Fallback validation is not proof that native descriptors were created or that a draw bound them.

## Lighting and shadows

The evidenced private forward opaque path includes a bounded model: unlit and lit-diffuse shading, directional light and ambient contribution, vertex-normal Lambert response, and a directional shadow-map path on the tested Diligent/Vulkan configuration. The minimum conceptual equation is:

```text
ambient = albedo * ambientColor * ambientIntensity
diffuse = albedo * lightColor * lightIntensity * max(dot(normal, -lightDirection), 0)
final   = ambient + shadowVisibility * diffuse
```

Light direction is the direction rays travel; the surface-to-light vector is its negation. Unlit materials ignore directional and shadow contribution. Ambient remains separate so a surface without positive diffuse can remain visible according to configured ambient intensity.

Local lights are the point and spot lights in `RenderLightingData::localLights`, up to `kMaxLocalLightsPerView` (128) in a view. Lights without intensity or range, or at a position that is not finite, are skipped; past 128 the ones nearest the camera are kept, and `RenderFrameDiagnostics` counts the rest in `localLightsDropped` and the kept ones in `localLightsUploaded`. Before the shadow graph a `LocalLights` compute pass copies the lights into a texture and, for a perspective view, sorts them into clusters: 16 by 9 tiles across the target and 24 slices into it, spaced by the logarithm of the depth out to 300 m, with the last slice reaching past that. Each cluster keeps a 128-bit mask of the lights whose range reaches its box, and the opaque and transparent draws light each pixel only with the lights in its cluster. A view without a perspective projection, such as an orthographic one, and the reflection probe's faces get no clusters and loop over every light, with the same result. A spot light is culled by the sphere of its range, not by its cone, so clusters beside the cone still list it and only cost time. `RenderFrameDiagnostics` counts `localLightPassExecuted` and `localLightClustersBuilt`.

A local light with `LocalLightData::castsShadows` casts shadows while the view's `shadowsEnabled` and `RenderQualitySettings::localShadows` are on. They share one `Depth32Float` 2D array, the local shadow map: a spot light takes one layer, drawn through a perspective projection that covers its outer cone (up to 160 degrees), and a point light six, one for each side of a cube around it. Before the light pass, the lights that cast shadows and whose reach the camera can see get their layers, nearest to the camera first; a light that no longer fits is drawn without shadows and counted in `localShadowLightsDropped`. A `LocalShadows` pass then draws the opaque casters into each layer with the directional shadow's pipelines and slope-scaled bias, leaving out casters wholly outside that layer's frustum. The draws look up each pixel in its light's layer (a point light's side is the largest axis of the way from the light), moved off the surface and towards the light by about one texel of the layer at that distance, and filter a 3x3 of bilinear comparisons. The lights' texture holds, after the lights, which layers each light owns and each layer's light view-projection. Only the first `Submit` of a frame draws the map; later views light the scene without local shadows. Transparent draws and the reflection probe's faces sample the map too when their material receives shadows. `RenderFrameDiagnostics` counts `localShadowLightsDrawn`, `localShadowLayersDrawn`, `localShadowDrawCalls`, `localShadowPassExecuted` and `localShadowMapCreations`.

Indirect light comes from an irradiance volume, `RenderEnvironmentData::irradiance` (`Scene::IrradianceVolumeData`): a box, a blend distance and a revision. While it and `RenderQualitySettings::indirectLight` are on, a grid of probes spans the box, corner to corner, and each probe draws `RenderView::probeDrawItems` (the reflection probe's list) and the sky into six 16 x 16 faces with the scene passes, lit by the sun, the local lights and the sky. When the sun casts shadows, an orthographic shadow over the box and half its size around it is drawn first into the shadow map's first layer, which the frame's own cascades overwrite afterwards, so the probes see shaded ground as shaded. A compute pass turns each probe's faces into first-order spherical harmonics of the cosine-weighted light, kept in three `Rgba16Float` volume textures (red, green and blue). Inside the box, lit surfaces then take their diffuse ambient light from the probes, read trilinearly a quarter of the probes' spacing off the surface, in place of the sky's irradiance and the reflection probe's; past the box it fades back to them over the blend distance. Ambient reflections stay with the sky and the reflection probe. The probes are drawn again, `probesPerFrame` of them each frame and only in the first `Submit` of a frame, when the revision, the box, the grid, the sky, the sun, the local lights or the sun's shadows change; they go into a second set of textures while the scene keeps reading the finished one, and the sets swap when all are done. The probes see one bounce: their own draws do not read the volume. Nothing stops light from leaking through a wall thinner than the probes' spacing, and a probe inside a closed mesh sees through its back faces. `RenderFrameDiagnostics` counts `irradianceProbesDrawn`, `irradianceDrawCalls`, `irradianceShadowDrawCalls`, `irradianceVolumeUpdates` and `irradianceVolumeRead`.

Shadow resources, depth pass, sampling, bias, projection, and capture diagnostics are private implementation; only the cost settings under Quality settings below (on or off, map size, reach, filter width, cascade count) are public. Current evidence for cascaded orthographic shadows from one directional light must not be expanded into a claim beyond the point and spot shadows described above, transparent/skinned/terrain shadow completeness, cross-vendor depth sampling, or production performance.

Shadow bias is tuned in shadow-map texels and converted to world size from the projection in use, so a coarse map and a fine map keep the same bias in metres. The receiver lookup is offset along the vertex normal, most at grazing light, and the depth pass adds a slope-scaled bias. Sampling uses hardware depth comparison with bilinear filtering over a square of taps, so an edge falls off across texels instead of stepping. When no shadow map exists, a one-texel, one-layer depth array cleared to the far plane is bound in its place. These are private defaults, not public settings.

The directional shadow is split into cascades along the view. Each cascade covers a slice of the view depth from the camera out to the shadow reach, with the practical split (three quarters of the way from even slices to logarithmic ones), so near slices are short and far ones long. Each slice is fitted with a sphere and its map snapped to whole texels, so it does not shimmer as the camera moves, and each has its own layer of the shadow map, its own bias and its own normal offset. A receiver reads the cascade its view depth falls in; over the last tenth of each slice it fades into the next cascade, which also covers that band, so no seam shows at the boundary. A caster is drawn only into the cascades whose map square its bounds reach; skinned casters go into every cascade. `RenderFrameDiagnostics::shadowCascades` reports how many cascades the frame drew and `shadowPassDrawCalls` counts each caster once per cascade.

### Quality settings

How much a frame costs is a quality setting, not part of the scene. `RenderView` carries what is in the scene; `IRenderBackend::SetQualitySettings` takes a `Render::Quality::RenderQualitySettings` that applies from the next `Submit`. `MakeRenderQualitySettings` builds one of four presets, and any field can be changed after that:

| Preset | Shadows | Shadow map | Cascades | Shadow reach | Filter | Local shadows | Indirect light | Render scale | Anti-aliasing | Sky reflections | Reflection probe | Ambient occlusion | Bloom | Screen-space reflections | Contact shadows | Volumetric fog |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Low | off | — | — | — | — | off | off | 0.75 | off | 64 | off | off | off | off | off | off |
| Medium | on | 1024 | 2 | 30 m | 3x3 | 512, 12 layers | 8 probes, 8 a frame | 1 | SMAA Medium | 128 | on | GTAO Low, half size, 2 blurs | 4 levels | half size, 32 steps | half size, 8 steps | 80x45x32 cells |
| High (default) | on | 2048 | 3 | 45 m | 3x3 | 1024, 24 layers | 12 probes, 16 a frame | 1 | TAA | 256 | on | GTAO Medium, 2 blurs | 6 levels | 48 steps | 16 steps | 160x90x64 cells |
| Ultra | on | 2048 | 4 | 60 m | 5x5 | 1024, 36 layers | 16 probes, 32 a frame | 1 | TAA | 512 | on | GTAO High, 3 blurs | 6 levels | 64 steps | 24 steps | 160x90x128 cells |

HDR rendering and tone mapping stay on at every level. Render scale sizes the HDR target relative to the back buffer, and the tone-map pass scales it back up, so it only applies when a tone mapper is set. A group for textures is added with its feature.

Sky reflections are `RenderQualitySettings::reflections`: the face size of the environment cube, a power of two from 32 to 1024, or 0 for off. When the sky is on, the backend draws it into a cube on the GPU and filters two maps from it: a specular cube whose mips hold the sky for rising roughness (GGX importance sampling, smallest mip 8 x 8) and a 32 x 32 irradiance cube for diffuse light. Lit PBR surfaces then take their ambient light from these maps, and their ambient specular is weighted with Karis' analytic split-sum fit instead of a lookup table. The maps are drawn again only when the sky, the fog or the sun changes; `RenderFrameDiagnostics::environmentMapUpdates` counts the frames that drew them. With the sky off or the size at 0, the hemisphere ambient is used as before and the maps are freed. The sky cube holds the sky only; the reflection probe below adds the scene.

A view can also carry one reflection probe, `RenderEnvironmentData::probe` (`Scene::ReflectionProbeData`): a position, an axis-aligned box, a blend distance and a revision. When the probe is enabled and `RenderQualitySettings::reflections.probe` is on (every preset but Low), the backend draws the six faces of a cube from the probe's position, the size of the sky cube, and filters it the same way. Each face draws the opaque objects of `RenderView::probeDrawItems` and the sky, without shadows, transparent objects or skinned meshes. Inside the box, lit PBR surfaces take their ambient light and reflections from the probe, with the reflection ray projected onto the box so near walls line up; past the box the light fades back to the sky cube over the blend distance. The probe is drawn again only when its position, box or revision changes or the sky changes, and the backend keeps its own copy of the draw list, so a view gives `probeDrawItems` only on those frames; a game raises `revision` when the scene inside the box changes. `Culling::CollectProbeDrawItems` fills that list from a `RenderWorld` without a camera, so objects behind the camera are kept, and returns the bounds of what it found; `Culling::FitReflectionProbe` turns those bounds into a probe at their centre with the bounds as its box. `RenderFrameDiagnostics::reflectionProbeUpdates` counts the frames that drew the probe and `reflectionProbeDrawCalls` its draws, which are not counted in `mainPassDrawCalls`. Only one probe is supported.

Anti-aliasing is `RenderQualitySettings::antiAliasing`: a mode (`Off`, `Smaa` or `Taa`) and an SMAA preset (`Low` to `Ultra`, the thresholds and search lengths of the SMAA reference code), used only in `Smaa` mode. Medium uses SMAA and High and Ultra temporal anti-aliasing; a mode out of range is clamped to `Off`. A game or the editor turns it off by setting the mode to `Off`, whatever the preset. SMAA 1x runs after tone mapping, on the graph, as three passes named `SmaaEdges`, `SmaaWeights` and `SmaaBlend`: the tone-map pass writes into an SMAA input target instead of the back buffer, edges are found on luma, blend weights come from SMAA's area and search tables, and the blend pass writes the back buffer with the same alpha blend the tone-map pass uses. Like render scale, it only applies when a tone mapper is set. The shader is the SMAA reference HLSL from the `Vendor/SMAA` submodule (MIT), embedded at configure time; its two lookup tables are uploaded once as textures. Turning it off frees its targets, and a frame that cannot set SMAA up is tone mapped as before. A pipeline that draws without depth names `ResourceFormat::Unknown` as its depth format and may then neither test nor write depth (`IsValidPipelineDepth`).

Temporal anti-aliasing (`Taa`) runs before bloom and tone mapping, on the HDR scene, and only with a tone mapper. Each frame the camera's projection is moved by less than a pixel, along the first eight points of the Halton (2, 3) sequence; the draw list, the shadow cascades and world debug draws keep the camera as given. The opaque draws then also write a motion vector per pixel into an `Rgba16Float` target: where the surface was last frame, from last frame's view-projection without its jitter, last frame's model matrix of the draw's `DrawItem::entity` and, for skinned draws, last frame's bone palette. A draw without an entity, or one that was not drawn last frame, moves with the camera alone, as do pixels no opaque draw covers, such as the sky. After `Transparent`, the `TemporalAA` pass resolves in one compute dispatch: each pixel takes the motion of the nearest surface around it, reads the history there with a Catmull-Rom filter, clips it to the spread of this frame's colours around the pixel in YCoCg (1.25 deviations), and blends a tenth of this frame into it, all in a tone-mapped space so one bright pixel cannot dominate. History that lies off screen, or that a nearer surface covered last frame (the history keeps each pixel's view depth), is dropped. A light contrast-adaptive sharpening then writes the result back into the scene colour, coverage included. The history is two `Rgba16Float` targets and two `R32Float` depths that take turns. Only the first `Submit` of a frame is anti-aliased this way, since a second view would blend into the first one's history. Switching the mode away frees everything and forgets the history, the motion and the jitter, so switching back draws the same frames again. SMAA does not run in this mode. `RenderFrameDiagnostics` counts `motionVectorsWritten` and `temporalAAPassExecuted`. GTAO turns its noise each frame under it. Screen-space reflections, contact shadows and volumetric fog keep their steps where they are: moved each frame, their error is too coarse or too strong for the colour clip to let the history average it, and it showed as speckle and blotches.

Ambient occlusion is `RenderQualitySettings::ambientOcclusion`: on or off, the XeGTAO level (`Low` to `Ultra`, the slices and steps each pixel searches), whether it searches at half the scene's size in each direction, the edge-aware blurs after the search (1 to 3) and the radius in metres around each pixel that can block light (0.05 to 5, 0.5 at every preset). Values out of range are clamped and reported with `kAmbientOcclusionClamped`. It runs only with a tone mapper, since it reads the offscreen depth. With it on, the scene graph first draws the opaque depth (`DepthPrepass`) with the scene's own vertex shaders, so `Opaque` lands on exactly that depth and tests it with `LessEqual` without writing it. `AmbientOcclusion` then runs as compute dispatches: the depth becomes five mips of view-space depth, the search writes an occlusion term and the depth edges, normals come from the depth, and the blurs write the visibility as an `R8Uint` texture. The opaque draws read it and darken only the light from the sky: diffuse ambient light directly and ambient reflections through Lagarde's specular occlusion, both multiplied with the material's own occlusion. The sun and local lights, transparent draws and the reflection probe's faces are left as they are. The shader is Intel's XeGTAO (MIT), copied unmodified into `Vendor/XeGTAO` and embedded at configure time; its integer swizzles get parentheses at run time, because glslang reads `2.xx` as a float. Under temporal anti-aliasing XeGTAO's noise index is the frame since the history started (0 to 63), so the pattern turns each frame and the resolve averages the grain out; without it the index stays 0, so some grain can remain close up. With it off the graph is the one that ran before, and the scene binds a 1x1 `R8Uint` texture holding 255 in its place, so the frame is the same byte for byte. `RenderFrameDiagnostics` counts `depthPrepassDrawCalls` and `ambientOcclusionPassExecuted` and gives the searched size. A sampled texture with initial data may be `Rgba8Unorm` (with its mips built from the first) or one mip of a single-channel format (`IsSingleChannelFormat`).

Bloom is `RenderQualitySettings::bloom`: on or off and the number of levels (1 to 8; values out of range are clamped and reported with `kBloomClamped`). How strong it is belongs to the scene: `PostProcessData::bloomIntensity`, the share of the blurred scene mixed into the light before exposure, from 0 (off, the default) to 1. It runs only with a tone mapper and a positive intensity, as one graph pass named `Bloom` before `ToneMap`. It follows Jimenez's method from Call of Duty: Advanced Warfare: the HDR scene is halved once per level with a 13-tap filter, starting at half its size, and the first halving weights each group of taps with Karis' average so a single very bright pixel cannot flicker; the levels are then added back up from the smallest with a 3x3 tent. There is no threshold: the tone-map pass mixes the result into the light with `bloomIntensity`, so bright areas spread while dark ones barely change. Each level is a texture of its own, because reading one mip while writing another of the same texture would move the whole texture between states. With it off, or at intensity 0, the graph is the one that ran before and the tone-map pass binds a 1x1 black texture in its place, so the frame is the same byte for byte. `RenderFrameDiagnostics` reports `bloomPassExecuted` and `bloomLevels`.

Exposure is `PostProcessData::exposureMode`. `Manual`, the default, multiplies the light by `exposure`. `Auto` measures the scene on the GPU every frame and needs a tone mapper. A graph pass named `AutoExposure` runs before `ToneMap` as two compute dispatches: the first counts the HDR scene's pixels into 256 bins of log luminance, one row per 64 x 64 tile, using group-shared counters; the second adds the rows up, leaves out the darkest half of the pixels and the brightest 5 % (Unreal's defaults, so a dark corner or the sun does not move it) and averages the rest. The average is clamped to `autoExposureMinEv`..`autoExposureMaxEv` (EV100, -4 to 16 by default) and exposed as middle grey (0.18), times two to the power of `exposureCompensation`. The brightness it adapted to stays in a 1x1 texture that the tone-map pass reads, so nothing is read back to the CPU. It eases towards the new average at `adaptationSpeedDarker` (1 EV a second) when the scene gets darker and `adaptationSpeedBrighter` (3 EV a second) when it gets brighter, using `RenderView::frameSeconds`; a frame with 0 seconds, the first auto frame and the first after a manual one take the average at once. The game and SagaSandbox pass the time since their last frame; the editor viewport passes 0, since it draws only when asked. With the exposure manual the graph is the one that ran before, and the tone-map pass binds a 1x1 texture in its place that the shader does not read, so the frame is the same byte for byte. `RenderFrameDiagnostics::autoExposurePassExecuted` counts the measuring passes.

Screen-space reflections are `RenderQualitySettings::screenSpaceReflections`: on or off, whether they trace at half the scene's size in each direction, and the most steps a ray takes (8 to 128; values out of range are clamped and reported with `kScreenSpaceReflectionClamped`). They run only with a tone mapper. With them on, the opaque draws write three more targets beside the HDR colour, all `Rgba16Float` at the scene's size: the world normal with the roughness, the share of the ambient reflection that shows (the specular term with the material's and GTAO's occlusion and the fog already applied), and that ambient reflection from the probe or the sky. Surfaces without PBR shading and pixels no opaque draw covers write a share of 0. The opaque pipelines use a variant of the scene shader that writes the four targets; transparent draws and the sky keep writing the colour alone, so the colour is the same byte for byte. The targets are made while the quality turns the reflections on and freed when it turns them off. `RenderFrameDiagnostics::reflectionInputsWritten` counts the opaque passes that wrote them. The `ScreenSpaceReflections` pass reads them after the sky and before transparent draws. It builds a min-depth pyramid (Hi-Z, `R32Float`, up to 8 mips) from the depth with two compute shaders and copies the scene color into a target with mips. Then it traces one mirror ray per pixel through the pyramid at the preset's size and step count, and reads the colour it hits from the copy's mips, blurrier for rougher surfaces and farther hits. Each hit is weighted by a confidence that fades near the screen's edges, for rays that face the camera, near the end of the ray's 100 m reach and for roughness from 0.4 to 0.6, beyond which the reflections stop. Rays that leave the screen, pass behind what they would hit or land on the surface's own back or plane find nothing, and keep the probe's or sky's reflection. The composite then swaps the ambient reflection for the traced one by that confidence, scaled by the share the opaque draws wrote: `scene + share × (traced − confidence × ambient)`. `RenderFrameDiagnostics::screenSpaceReflectionPassExecuted` counts the passes that ran, and `screenSpaceReflectionWidth` and `screenSpaceReflectionHeight` give the trace's size.

Contact shadows are `RenderQualitySettings::contactShadows`: on or off, whether they trace at half the scene's size in each direction, and the steps each ray takes (4 to 64; values out of range are clamped and reported with `kContactShadowClamped`). They run only with a tone mapper and while the sun casts a shadow. After the depth prepass, which then runs even with ambient occlusion off, the `ContactShadows` compute pass walks each pixel 0.3 m towards the sun through the depth. The first step that lands behind a surface it takes to be at most 0.05 m thick shadows the pixel; the shadow fades over the second half of the ray so it blends into the shadow map. A margin that grows with the distance from the camera keeps surfaces from shadowing themselves. It writes the sun's visibility into an `R8Unorm` texture, and the opaque draws of surfaces that receive shadows take the darker of it and the shadow map. Without them the draws bind a 1x1 fallback holding 1. `RenderFrameDiagnostics::contactShadowPassExecuted` counts the passes that ran, and `contactShadowWidth` and `contactShadowHeight` give the trace's size.

Volumetric fog is `RenderQualitySettings::volumetricFog`: on or off, and the cells of a grid that follows the view, across (16 to 256), up (9 to 256) and into it (16 to 256; values out of range are clamped and reported with `kVolumetricFogClamped`). It runs only with a tone mapper and while the view's `FogData` is enabled. The grid reaches 100 m of view depth, with slice boundary `w` (0 to 1) at 100 m times `w` squared, so the cells are thinnest near the camera. The `VolumetricFog` compute pass runs first in the scene graph, after the shadow map is drawn. It gives each cell the height fog's density at its centre (`FogData` density, height falloff, base height and start distance) and the light it sends towards the camera: the fog's colour, 40% from the sky and 60% from the sun when a directional light shines. The sun's part is blocked by the shadow map, so shadows carve shafts through the fog, and aimed by a Henyey-Greenstein phase of `FogData::anisotropy` (0 to 0.9, 0.6 by default), held back towards its peak so that looking at the sun does not wash the view out. A phase of 0 lights every cell evenly, and with nothing in the sun's way the fog then looks like the height fog. A second dispatch gathers each column of cells into the light added and the share of the background still seen at each slice, integrating within each cell (Hillaire 2015). Both grids are `Rgba16Float` volumes. The opaque and transparent draws and the sky read the gathered grid in place of the height fog, with the fog's opacity held to `FogData::maxOpacity`; past 100 m the height fog adds the rest. The screen-space reflection weight uses the same share. Without it, or when the fog does not run, the draws bind a 1x1x1 fallback and keep the height fog. `RenderFrameDiagnostics::volumetricFogPassExecuted` counts the passes that ran, and `volumetricFogWidth`, `volumetricFogHeight` and `volumetricFogSlices` give the grid's cells.

The directional shadow always follows the camera: its cascades cover the view out to the shadow reach. The earlier fixed box around the origin is gone. The map size is per cascade, from 1 to 4 cascades (`RenderQualitySettings::shadows.cascades`). All cascades together may take at most 256 MiB (`kMaxShadowMapBytes`), one 8192 map or four 4096 ones; a larger request is cut to the largest size that fits (`MaxShadowResolutionForCascades`) and reported with `kShadowMemoryBudgetClamped`.

The local shadow map is `RenderQualitySettings::localShadows`: on or off, the size of each layer (256 to 2048 texels) and the layers (6 to 36, so at least one point light fits). The whole map may take at most 256 MiB (`kMaxLocalShadowMapBytes`); a larger request keeps its layers and gets the largest size that fits (`MaxShadowSideForLayers`). Values out of range, or past the device's largest texture, are clamped and reported with `kLocalShadowClamped`. The map is made the first frame a light needs it and freed when the setting is switched off.

Indirect light is `RenderQualitySettings::indirectLight`: on or off, the probes along the irradiance volume's longest side (2 to 32; the other sides get as many as keep them about as far apart, two at least) and the probes drawn again each frame while the volume is redrawn (1 to 64). Values out of range are clamped and reported with `kIndirectLightClamped`. Switching it off frees the volume's textures.

Values outside the supported range, or above what the device allows (such as its largest texture), are clamped. `QualityReport()` returns what was requested, what is applied, a flag for each clamp, the adapter class and a recommended preset (Ultra on a discrete GPU, Medium on an integrated one, Low on a software driver). The recommendation is a starting point for a settings menu, never a cap: the engine applies whatever the game asks for, within the device's real limits. A backend that ignores quality settings reports `supported == false`.

### Default look

The game, the editor viewport and SagaSandbox start every frame from the same environment, `Render::Scene::MakeOutdoorEnvironment()`: a gradient sky, light height fog from 15 m out tinted to the horizon, hemisphere ambient, ACES tone mapping, auto exposure with a compensation of 1.5 EV (close to the fixed exposure of 1 it replaced) and a light bloom (`bloomIntensity` 0.04). What the editor shows is therefore what the player sees, before any per-scene changes.

The ACES tone mapper is Stephen Hill's fitted curve: the color is moved into the ACES working space, the RRT and ODT fit is applied, and the result is moved back. It keeps midtones where they were authored instead of lifting them, so a lit scene keeps its contrast.

When a scene has no directional light, the editor and SagaSandbox light it with a preview sun (`ApplyPreviewSunIfUnlit`, with shadows on) so a new scene is not black. The preview sun is never saved into the scene and the game never adds it. In the editor it is the checkable View > Preview Sun command; a scene's own sun always wins, and its `castsShadows` property is honored. SagaSandbox switches between the Low, Medium, High and Ultra presets with keys 1 to 4 and shows the active preset in its title.

Color space is likewise explicit. A procedural fixture using linear-valued RGBA bytes does not prove asset-driven sRGB decode or a full color-managed pipeline. Swapchain sRGB format and source texture decode are separate decisions; shaders must not accidentally apply a second gamma conversion.

## Render graph boundary

The render graph can describe resource uses, passes, dependencies, compilation order, and deterministic dumps. Validation detects duplicate declarations, invalid resource references, incompatible uses, cycles, missing writers/readers where required, and execution of dirty/uncompiled state.

Each pass callback receives an `RGPassContext` that lives only for that callback. It carries the pass name, the execution index and the frame's `GraphicsCommandList` through `Commands()`. Each named pass runs inside a timing scope with its own name, so every graph pass shows up in the GPU timings; a pass that leaves a render pass open keeps its scope open and the list fails to close as before. `Texture(id)` returns the real `TextureHandle` behind a graph resource, but only for a resource the pass declared as an input or output; any other id returns an invalid handle and counts as a rejected access in the execution snapshot. The context deliberately exposes no backend object, so a pass can record work but cannot submit it.

### Graph textures

A graph texture is a render pass target: `RGTextureDesc::usage` is `RenderTarget` with a color format or `DepthStencil` with a depth format. Its size is either `Fixed`, with nonzero width and height, or `MatchSwapchain`, with width and height left at zero; any other combination is an `InvalidTextureDesc` diagnostic. The deterministic dump (`RenderGraphDump v2`) prints each texture's size, format, usage, lifetime and sizing.

`ImportSwapchain()` adds the frame's swapchain image as a graph resource. It exists before any pass, so a pass may read it without a producer; it still has at most one writer. Calling it again returns the same id. While the backend has no swapchain it resolves to an invalid handle.

`ImportTexture(name, handle)` adds a texture that something outside the graph created and owns. Like the swapchain, it exists before any pass and has at most one writer. Importing the same handle again returns the same id, the swapchain handle is routed to `ImportSwapchain()`, and an invalid handle returns `kInvalid`. The dump prints it as `imported=texture`.

Graphics accepts render pass targets as textures, created without initial data: a 2D image with one layer, a square cube with six (+X, -X, +Y, -Y, +Z, -Z), each with up to a full mip chain, or a 2D array (`TextureDimension::Texture2DArray`) of 1 to 64 layers (`kMaxGraphicsTextureArrayLayers`), with one mip when it is a depth target. A render pass draws into one mip of one layer, named by the color attachment's `mipLevel` and `arrayLayer`; a depth attachment names its layer with `arrayLayer`, which must be a layer the texture has and is 0 for the swapchain's depth. `GenerateMips(texture)` fills every mip of every layer from the first one; it is recorded outside render passes and needs a color target with more than one mip. A color target may also be `Sampled`, and so may a `Depth32Float` depth target, as the shadow map is; a `Depth24Stencil8` target cannot be sampled. `IGraphicsBackend::GetSwapchainExtent()` reports the swapchain size, and is 0 x 0 when there is no swapchain.

The private frame executor owns one command list per frame. It first gives every texture a compiled pass uses a real texture, then begins the backend frame, resets the list, runs the graph, closes the list, submits it once, and ends the frame. A list that cannot close because a pass left a render pass open is not submitted, and a submit failure is reported as a skipped frame with its typed reason. A texture that cannot be created, or a `MatchSwapchain` texture without a swapchain, skips the frame as `TextureCreateFailed` before the frame opens.

When `RGFrameExecutionDesc::frameAlreadyOpen` is set, the caller has already begun the backend frame and will end it, so the executor only resets, records, closes and submits the list. An imported texture is handed to passes as it is and never enters the pool.

Textures come from a pool owned by the executor. A color texture that a pass reads is created with `Sampled` added; a depth texture a pass reads stays a depth target. A later frame reuses a pooled texture with the same size, format and usage; a `Persistent` texture also needs the same name, so its contents carry over. Two textures of one frame never share a pooled texture, so there is no transient aliasing yet. A pooled texture unused for three frames is destroyed, and a swapchain size change destroys every `MatchSwapchain` texture at once; the backend defers the native destroy until the GPU is done with it. The owner calls `ReleasePooledTextures` before shutting the backend down. A pass that samples a graph texture builds its binding set itself and can cache it by texture handle, because the pool hands the same handle back each frame.

### Scene passes on the graph

Every scene pass draws through the graph. The Diligent render backend builds its own `DiligentGraphicsBackend` over the runtime it already owns, opens the frame itself and runs three graphs in open-frame mode, one after another, after a graph of its own for `LocalShadows` when lights cast shadows, one for `LocalLights` when the view has local lights, and, while an irradiance volume is being drawn, one for its sun shadow and one with `IrradianceProbes` and `IrradianceProject`. The first draws the `Shadow` pass into the shadow map, a `Depth32Float` Graphics 2D array with one layer per cascade that is also `Sampled`; the pass opens one render pass per cascade on its layer. It has four pipelines (static or skinned, with or without alpha testing), each culling as its material asks, and binds the cascade's light view-projection at constants slot 0, the caster's model matrix and alpha at slot 1, the bone palette at slot 2 for skinned casters, and for alpha-tested casters the albedo at texture slot 3 with its sampler at slot 4. If that run fails, the frame draws without shadows. The second draws the scene: `Opaque` writes the HDR scene color and depth, clearing them, with screen-space reflections on also the three reflection targets, and with temporal anti-aliasing on also the motion vectors, and `Sky` and `Transparent` draw over them, taking them as inputs. With temporal anti-aliasing on, `TemporalAA` runs last: it reads the color, depth and motion vectors and last frame's history, writes this frame's, and draws the result back into the color. With the reflections on, `ScreenSpaceReflections` runs between `Sky` and `Transparent`: it reads the depth and the three reflection targets and writes the traced reflections into the scene color, so glass and other transparent draws stay in front of them. With volumetric fog on, `VolumetricFog` fills its grid first, and `Opaque`, `Sky` and `Transparent` read it. With ambient occlusion or contact shadows on, `DepthPrepass` writes and clears the depth and `AmbientOcclusion` and `ContactShadows` read it before `Opaque`, which then clears only the color and reads the depth and the visibilities. Without a tone mapper the same passes draw into the back buffer and its depth, which the frame cleared when it began. The third runs `Bloom` and `AutoExposure` when they are on, then `ToneMap` and, in SMAA mode, its three SMAA passes. World debug draws still use the device context, between the scene graph and the tone map graph.

The scene shaders bind the frame constants at constants slot 0, the object's at slot 1 and the bone palette at slot 2 for skinned draws, then nine textures, each at slot 3 + 2i with its sampler in the next slot: the material's albedo, normal, MRA and emissive maps, which read the adapter's white texture when missing, the shadow map, read as a depth array, which is a 1x1 one-layer array cleared to the far plane when there is none, and the sky's and the probe's specular and irradiance cubes, which are a black cube when there are none. A material keeps one binding set for static and one for skinned draws, and makes it again when any of the nine textures changes. The reflection probe draws its six faces the same way, in one `ReflectionProbe` pass of a graph of its own, before its maps are filtered. Every pass is timed by the graph under its name.

Both graphics backends on one runtime draw resource creation serials from the runtime, so their shared binding cache cannot mistake one backend's resource for the other's.

`ResourceFormat::Bgra8UnormSrgb` names the BGRA sRGB back buffer that many swapchains use, so a pipeline drawing to the swapchain can match it. `IsKnownFormat` and `BytesPerPixel` live next to the format enum and are the one place a new format is added.

The tested bridge on the Diligent/Vulkan configuration covers an offscreen color and depth pass, sampling that color onto the swapchain, the depth test against a cleared depth target, reuse across frames, rebuild on resize and pixel readback. Constant updates per pass, transient aliasing, multiple writers per resource and compute or storage textures are not part of it.

CPU graph compilation and callback order do not by themselves prove native GPU execution, transient aliasing, framebuffer creation, descriptor binding, or synchronization. Private executors bridge graph output to command recording only where implemented and tested. Built-in G-buffer, lighting, shadow, and post-process implementation types remain private even if their configuration is public.

A graph mutation invalidates compiled state. Execution uses an immutable compilation snapshot or refuses until recompiled. Diagnostic dumps are derived evidence; editing a dump does not edit the graph.

## Resource handles and destruction

Every submission validates that mesh, material, texture, buffer, shader, and pipeline handles are live and compatible. Generation-aware identity prevents use-after-destroy when a slot is reused. Destruction observes in-flight frame ownership; a native resource is not freed while an earlier submitted frame may still reference it.

Frame-slot tracking and GPU timeline/fence logic are private. The public promise is that a successful destroy request follows the documented lifetime and that later stale submissions are rejected. A shutdown leak summary can report registered resources that outlived expected ownership without exposing vendor objects.

### Binding contracts

A binding layout declares required/optional slots, stage visibility, and expected resource kind. A binding set supplies handles. Validation rejects missing required resources, wrong kind/usage, destroyed or stale generation, layout/pipeline incompatibility, and unsupported slots.

Optional missing texture/buffer/sampler can resolve to a canonical fallback where policy defines one. An explicitly supplied stale handle must not be replaced silently by fallback; that would hide use-after-destroy. Cache keys include pipeline/layout/resource generations so a reused numeric slot cannot reuse an old native binding record.

CPU binding validation and fallback planning are separate from native descriptor/SRB creation and draw binding. GPU tests are required for the latter claim.

## Diagnostic frame capture

Frame capture is a private diagnostic/testing path. It copies the current color target to CPU-readable staging at the defined point after submission and before presentation, waits only as required for that capture, maps supported formats, and normalizes output for comparison.

Capture is not part of the general installed render interface. Its blocking behavior is not acceptable as a normal frame synchronization strategy. A capture test proves the configured pixel path under its GPU/driver/backend environment, not identical results on all backends.

## Evidence levels

Rendering evidence has distinct levels:

- compile/public-header evidence proves vendor-neutral headers can be consumed;
- architecture evidence proves dependency, private backend, target, and install boundaries;
- CPU unit evidence proves math, graph validation, culling, LOD, handles, and deterministic reports;
- null-backend evidence proves lifecycle/state handling without native pixels;
- GPU integration evidence proves native creation, upload, draw, depth, texture, resize, lighting, shadow, or capture for a stated backend/environment;
- interactive evidence proves a human-observed scenario and controls, not an automated pixel invariant;
- performance evidence requires measured workload and environment; ordinary correctness tests do not establish it.

Pixel tests should compare robust properties: non-clear coverage, relative luminance, expected occlusion, texture quadrant mapping, or movement of a shadow. Exact byte equality across GPUs is appropriate only where the contract genuinely requires it.

### Current GPU evidence map

The current Diligent tests contain focused evidence for lifecycle/reinitialize/resize, native buffers/textures/samplers/shaders/pipelines, constant/texture/sampler bindings, inline constants per draw (two draws in one pass, a spilled chunk, frame reset and frame overflow) and cache invalidation, stale/destroyed handle rejection, coordinate/depth/winding/UV behavior, overlay draw/scissor/alpha/order/lifetime/thread rejection, directional lighting, shadow behavior, and shadow quality (contact at a caster's base, a thin caster near the ground in a deep camera-fitted box, edge falloff on a coarse map, and no self-shadowing on a flat receiver at grazing light), shadow cascades (the practical split, each cascade covering its slice and the band before it, casters drawn only into the cascades they reach, a near shadow sharper than one map gives, and a long shadow unbroken across the cascade boundaries), shadow casters (an alpha-tested caster drops its clipped texels from the shadow, by albedo or by base colour, a skinned caster casts where its bones put it, and a skinned draw before a static one keeps the shadow and scene passes), tone mapping as a graph pass (each tone mapper's output matches the same curve worked out on the CPU), clustered local lights (a hundred lights each light their own patch of floor evenly, a light whose reach is off screen changes nothing, an orthographic view without clusters still sees every light, and without lights the pass does not run), local shadows (a spot light's box shades the floor below it, a point light shades the floor on every side and below, an open floor keeps its light at grazing and steep angles, the lights nearest the camera get the layers when there are too few, a light the view cannot see takes none, and with the view's or the quality's shadows off the frame is the same), the irradiance volume (a red floor in the sun tints the wall beside it and the underside of a block above it more than its front, a roof's shadow cuts the light bounced under it, the probes are drawn a few each frame and the new set is read only once done, while a new revision or light draws them again behind the finished set, and past the box or with the quality off the frame is the same), compute passes (a dispatch writes the mip its binding set names, a later dispatch reads what an earlier one wrote, a byte integer texture keeps the value a compute shader stores, and a volume is written whole and sampled between its slices), cube render targets (each face sampled in its own direction, a pass drawing into the mip it names, generated mips following the first mip, and the environment passes facing each texel where the cube is read), sky reflections (maps drawn again only when the sky changes, none without a sky, a mirror showing the same sky with and without the maps, the zenith above and the ground below, the sun's glow, and rough surfaces reading blurred light), the reflection probe (a mirror shows the wall behind the camera the right way round, the sky without the probe, the probe drawn again only after a change, and the sky past the blend distance), SMAA (Medium runs it and High and Ultra temporal anti-aliasing instead, it softens a tilted edge, leaves flat areas alone, can be switched off and back on to the same frame, and is skipped without tone mapping), temporal anti-aliasing (only its mode runs it, a still scene settles closer to the true edge coverage than SMAA, a moving quad leaves no trail and keeps soft edges whether its model or its bone moves it, what it uncovers is not tinted by it where the colour clip alone would let it through, a turning camera reveals the scene cleanly and keeps the sun's disc its size, it can be switched off and back on to the same frames, and nothing runs without tone mapping), GTAO ambient occlusion (it runs on every preset but Low at its size, darkens a wall's foot but not the open wall or floor, also at half size, never changes sunlight, leaves no holes behind the depth prepass, cut-out ones included, can be switched off and back on to the same frame, averages its grain out under temporal anti-aliasing, and is skipped without tone mapping), bloom (it runs on every preset but Low with its levels, spreads a bright emitter's light around it while a far corner changes much less, keeps an even image's brightness, leaves the frame the same byte for byte at intensity 0, can be switched off and back on to the same frame, and is skipped without tone mapping), auto exposure (it runs only in auto mode with a tone mapper, brings a dark and a bright scene to the same grey, gives exactly the exposure of its limits with one EV of compensation doubling it, eases at three EV a second towards bright and one towards dark, starts from the scene after manual frames, and leaves manual frames unchanged), contact shadows (every preset but Low traces at its size, a small box darkens the floor at its foot where the shadow map is too coarse, an open floor and faces turned to the sun keep their light, they can be switched off and back on to the same frame, and nothing runs without tone mapping or the sun's shadow), volumetric fog (every preset but Low fills its grid, with nothing in the sun's way it looks like the height fog, a roof's shadow darkens the fog under it, glass is fogged like everything else, it can be switched off and back on to the same frame, and nothing runs without tone mapping or fog), screen-space reflections (every preset but Low traces at its size, a mirror floor shows the cube where its mirrored image belongs, a floor rougher than the limit keeps its frame, rays that find nothing keep the sky's reflection, they can be switched off and back on to the same frame, and nothing runs without tone mapping), quality presets (each preset's shadow pass, map size, cascade count and scene target size, switching presets at run time, clamping to the device and keeping the framing at a lower render scale), and GPU timings (every pass of a game frame timed in order, passes that do not run left out, and timings that keep coming over many frames without a stall). StarterArena graphical evidence is environment-bound and must record the backend, GPU, display, capture hashes, and pixel statistics; an unexecuted graphical record is not a pixel pass.

Render also owns vendor-neutral schema-version-1 cooked mesh and material
loaders. They populate the existing `MeshAsset` and `MaterialRuntime` values,
validate schema/type/identity/hash syntax, recompute the canonical payload
content hash, reject non-finite geometry/material values and invalid indices,
and require the existing `renderer.solid` shader dependency. A
`renderer.solid` material is shaded as PBR: its optional `metallic` and
`roughness` values must be numbers from 0 to 1 and default to 0 and 0.5, and a
value outside that range fails as `RenderArtifact.MaterialSurfaceInvalid`.
They do not contain a StarterArena branch or backend API.

Each test proves its asserted fixture on the executing GPU environment. A skipped no-display/no-device test remains unavailable evidence. A multi-frame stress-named GPU test remains GPU integration behavior and should not be conflated with the repository's separate StressTests acceptance.

## Current non-claims

The current contracts do not establish a stable external graphics SDK, public native backend API, arbitrary custom pass/plugin API, complete PBR stack, all light and shadow types, complete post-processing, HDR/tonemapping, virtual texturing, full terrain/character/VFX rendering, universal backend parity, device-loss recovery, dedicated render thread, or production performance certification.

They also do not establish that every public Render header is final. Transitional public-internal types should be narrowed through deliberate consumer and install review rather than preserved with compatibility aliases solely because the hard cutover moved them.

## Change checklist

Before changing graphics/render behavior:

- identify RHI versus Render ownership;
- keep Diligent/native objects private;
- preserve the singular device lifecycle;
- state whether the change is registration, CPU validation, native allocation, binding, draw, or pixel evidence;
- apply coordinate/backend adjustment exactly once;
- keep network, world, render, and residency relevance distinct;
- define handle and in-flight destruction behavior;
- add focused CPU, architecture, installed-consumer, or GPU evidence at the correct level;
- update non-claims when a new slice becomes real, without advertising adjacent unfinished work.
