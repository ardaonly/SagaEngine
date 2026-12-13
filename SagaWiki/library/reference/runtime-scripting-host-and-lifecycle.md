---
title: Runtime scripting host and lifecycle
status: bounded
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# Runtime scripting host and lifecycle

The Runtime Scripting module owns the controlled path from validated script artifacts to managed instances and lifecycle callbacks. SagaScript owns source analysis and compilation workflows; VisualBlocksEditor owns an authoring projection; the runtime host consumes produced artifacts. C# source remains behavior truth throughout that chain.

## Current layers

The checked-in public surface has three distinguishable layers:

| Layer | Responsibility |
| --- | --- |
| Shared descriptors | Script identity, artifact references, binding descriptions, requested capabilities, authority, generated-code origin, and diagnostic payloads. |
| Low-level host contracts | Host and world interfaces, handles, lifecycle requests/results, package validation, and deterministic diagnostic values. |
| Runtime services | Manifest loading, binding orchestration, C# host integration, lifecycle ordering, and the `WorldState` adapter. |

Compatibility forwarding headers currently expose some types through more than one include path. Their presence records transitional source compatibility inside the current tree; it is not permission to create another scripting implementation or to treat every forwarding header as an independently versioned API.

## Validation precedes host loading

A runtime package is not accepted because an assembly file exists. Before reaching the managed host, the lifecycle path validates the manifest and its relationship to the selected package. Focused tests cover missing manifests and assemblies, paths escaping the package boundary, destination mismatch, unsupported target frameworks, absent or malformed SHA-256 values, changed assembly bytes, missing authority, authority/destination mismatch, and malformed capability metadata.

The important ordering rule is that rejected metadata does not reach the host. This prevents a permissive host fallback from turning a package error into execution. Validation diagnostics must be deterministic enough for tests and tools to classify, while retaining bounded context for a human reader.

Artifact hashes establish freshness and identity for the checked bytes. They do not establish trust in the source author, sandbox arbitrary managed code, or replace capability and authority checks.

## Binding and instance creation

Binding manifests connect generated script identifiers to classes, artifacts, entity policy, authority, and capabilities. `ScriptBindingManifestLoader` parses that contract; `ScriptBindingRuntime` plans instance creation and applies it through the selected host/world boundary.

Entity policy is explicit. An existing-self binding must resolve the declared entity before host load. A create-self binding creates the named entity through the world interface before instance construction. Duplicate generated binding identifiers, missing script identifiers, missing entity keys, create-name conflicts, and capability denial fail rather than producing a partially believable binding set.

Binding startup is transactional at the bounded runtime level. Focused tests verify that a partial instance-creation failure destroys already created instances and that normal shutdown runs in reverse creation order.

## Lifecycle order

The current lifecycle vocabulary includes creation, start, update, and destruction. The service orders callbacks deterministically for its registered instances and passes the update delta explicitly. Invalid handles and managed exceptions become diagnostics rather than unchecked native behavior.

`CSharpScriptHost` provides the current managed hosting implementation while retaining its public header as the stable boundary. Its private implementation is divided by ownership: `CSharpScriptHostSupport.cpp` owns diagnostics and data helpers, `CSharpScriptHostCoreClr.cpp` owns runtime discovery and lifetime, `CSharpScriptHostVerifiedGeneration.cpp` owns verified package publication, `CSharpScriptHostInvocation.cpp` owns managed calls, `CSharpScriptHostCallbacks.cpp` owns capability-checked native callbacks, and `CSharpScriptHostInstances.cpp` owns packages, contexts, identities, and instances. `CSharpScriptHostImpl.hpp` is declaration-only shared private state; these owners must remain a complete set in the production module and focused host targets.

An active managed instance is unique by `(self entity, resolved script or behavior identifier)`. Duplicate creation fails before a managed or native context handle is allocated. Successful destruction keeps callbacks valid during managed `OnDestroy`, then removes the identity, context, and instance atomically so stale handles fail through the existing invalid-instance diagnostic. Failed creation and failed verified-generation loading publish no partial host state.

Tests demonstrate a minimal managed script lifecycle, script context access, bounded logging, world entity creation and position mutation, self-entity access, UI named-action invocation, missing class/config/assembly failures, invalid signatures, false-return handling, duplicate-identity rejection, stale-handle cleanup, and managed exceptions. Each is focused evidence for that path; it is not a general compatibility promise for arbitrary assemblies or every .NET feature.

The managed bridge also exposes the high-level `SagaBehavior` lifecycle,
`SagaAction` logical-action marker, and `GameObject` (`Self`, `World.Find`)
used by StarterArena source compilation. `Self.Position` reuses the existing
self-entity position callbacks; it is not a second runtime or sample-specific
native path.
Compilation and deterministic artifact evidence alone does not prove interactive
door execution.

## Capabilities and authority

Capabilities make native access opt-in. A script package declares requested capabilities, the hosting workflow supplies grants, and validation rejects missing, unexpected, duplicate, malformed, authority-incompatible, or destination-incompatible entries. Empty grants remain distinct from a missing or malformed capability manifest.

Authority describes where behavior is permitted to run, such as client, server, or shared destinations where the current contract allows them. Authority metadata is not network authentication or process isolation. It constrains host admission and API access; it does not make untrusted managed code safe to execute.

The world interface is deliberately narrower than direct access to internal state. `WorldStateScriptWorld` is the engine's one script world: it adapts the Simulation `WorldState` into script-facing operations, and every value a script reads or changes on an entity (transform, active and visible state, tint, light values) is a component in that `WorldState`. Play builds its world from the scene artifact, which stays the immutable definition of each entity, and physics, triggers and drawing read the live state from the same `WorldState`. Physics calls reach the physics session through `ISagaScriptPhysicsPort`. Touches are answered there too: the first time a script asks what an entity touches, the physics session starts keeping a `ContactTracker` (the Gameplay module), which tests every pair of root colliders grown by a small skin after each step, so resting bodies, triggers and two static colliders all count, and the managed `SagaScript` turns the difference from one frame to the next into `OnTouch` and `OnTouchEnd` calls before `OnUpdate`. A behavior that overrides neither never asks. `CloneEntity` copies a live entity and its live children with every component the world keeps; the copy sits under the same parent and its id is `<original id>-copy-<handle>`. The runtime gives the copy its original's scene definition (mesh, collider, body, triggers and behavior attachment, without scene bindings that name the original), and before the next update it creates and starts a behavior instance for each copy and ends (OnDestroy, then release) the instance of every entity that was removed, so a removed object's behavior never runs against it. `MoveCharacter` walks a root entity: the physics session moves its collider (or a person-sized capsule) with the Gameplay module's `CharacterMotor`, which uses the physics world's shape casts and penetration queries to slide along solid colliders, keep the feet on walkable ground and ignore triggers and the entity's own body, and the entity takes the position it reached. Destroying an entity removes it and all of its children from the `WorldState`; after that its stable id no longer finds it. Adding a script capability should therefore add a narrow interface operation, a validation rule, deterministic diagnostics, and focused tests rather than exposing a subsystem singleton.

## UI and other integrations

Named UI actions can route through `CSharpUiNamedActionHandler` to a managed method while preserving the script context. UI owns event collection and action dispatch; Scripting owns host invocation. Neither module should parse the other's implementation details.

The same rule applies to future audio, networking, persistence, or editor integrations. A public script API is a capability contract, not a direct include bridge to the native implementation. Low-level and unsafe access must remain explicit and reviewable.

## Contextual state publication

Managed behavior receives a contextual state port bound by the host to the active entity, behavior identity, and instance token. `TrySetBool` publishes a named boolean only while that exact instance is active. The native callback table and RuntimeBridge ABI remain unchanged; the host-side adapter supplies context before forwarding to the existing callback.

State records carry a monotonically increasing revision and active instance token. A failed instance creation cannot publish. Successful `OnDestroy` removes the record, so a later instance cannot inherit or overwrite state through a stale token. StarterArena's door behavior publishes `door.target-open` during `OnStart` and `Interact`; runtime UI consumes only a verified snapshot and never reflects over the managed object.

## Relationship to authoring

Visual Blocks can project supported C# and propose source patches. It does not submit a graph to this runtime. SagaScript can compile/analyze source and emit binding/artifact metadata. The runtime does not silently rewrite source, regenerate stale artifacts, or decide that a graph is newer than C#.

The durable flow is:

```text
C# source
  -> SagaScript analysis/compile
  -> binding and artifact manifests plus assembly
  -> package/path/hash/capability/authority validation
  -> binding plan and managed instances
  -> ordered lifecycle through narrow native ports
```

## Non-claims

The current host and tests do not establish a security sandbox, stable binary compatibility for third-party scripts, arbitrary NuGet/package support, production hot reload, remote code distribution, or a second graph runtime. A test fixture loading a managed assembly is evidence for that fixture and host environment only.

For authoring and source patch rules, see [C# and Visual Blocks contracts](csharp-and-visual-blocks-contracts.md). For project and artifact authority, see [Source, artifact, and project contracts](source-artifact-and-project-contracts.md).
