---
title: Input and platform contracts
status: bounded
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# Input and platform contracts

The Input module owns device state, action mapping, input commands, and the narrow platform abstractions currently used by runtime programs. Concrete SDL window and input behavior is an implementation selected behind those contracts. Input collection, gameplay intent, prediction, and authoritative processing are related stages, not one mutable global state.

## From devices to gameplay intent

The current public surface separates the pipeline:

1. A platform backend observes native events and updates registered devices.
2. Keyboard, mouse, and gamepad devices contribute a `RawInputFrame`.
3. An `InputActionMap` interprets raw controls as named actions.
4. A `GameplayInputFrame` records the bounded intent used by gameplay.
5. An `InputCommand` and serializer provide a transportable representation where a networked workflow needs one.
6. Client prediction may apply local commands while authoritative processing validates and orders received commands.

This separation matters for replay and evidence. Native key codes and window events are not a stable gameplay protocol. A gameplay action can be fed by a keyboard, deterministic synthetic input, replay data, or a focused test without changing the simulation command contract.

## Device and frame ownership

`DeviceRegistry` owns the set of active input devices; `InputManager` coordinates per-frame collection and exposes input state. A device has an explicit type and lifetime. Disconnect, reconnect, focus loss, and the absence of input must not be inferred from an arbitrary zeroed memory block.

A raw frame records what the input layer observed during a bounded update. A gameplay frame records interpreted intent. Consumers should not retain mutable references into the device backend after the frame boundary. If a subsystem needs history, it owns a copy or a documented ring buffer.

Action maps turn physical controls into semantic names. Duplicate or missing mappings and unsupported input values should produce deterministic outcomes. UI capture is a separate decision described in [UI and audio contracts](ui-and-audio-contracts.md): it can block selected gameplay categories without rewriting device truth.

Mouse motion and the wheel are analog bindings (`Mouse`/`Motion` for `Axis2D`, `Mouse`/`Wheel` for `Axis1D`). The resolver sums one poll's relative motion with up positive and reports zero when the mouse did not move; it never carries motion into the next frame. A behavior may ask to lock the cursor; the runtime applies the lock only while the window has focus and releases it on focus loss and shutdown.

## Commands and serialization

`InputCommandBuffer` orders commands for simulation or transport. `InputCommandSerializer` converts the command vocabulary to and from bytes. Serialization must validate sizes, identifiers, sequence/tick values, and malformed input before a command reaches gameplay state.

The serialized command is an input request, not proof that the requested action occurred. Server or authority code decides whether it is timely, allowed, and applicable. A client-supplied position or success flag must not become authoritative merely because it was carried in an input packet.

`InputCommandInbox`, `InputPacketHandler`, and `ServerInputProcessor` currently connect input to networking/authority workflows. They belong to Input because they process the command vocabulary, but transport connection ownership belongs to Networking and server decisions belong to ServerAuthority/Simulation. This is a boundary to review if those types begin to absorb connection or world ownership.

## Replay timing and ownership

`Runtime/Replay` provides a borrowed `SparseTimeline` over records with strictly increasing 32-bit ticks. The track starts at offset zero. Samples at ticks 100 and 103 span four ticks. Seeking to offset 1 leaves two empty ticks before the second command. Gaps count toward the capture limit. A counter wrap requires a new recording.

`InputReplay` owns commands, layout checks, sequence validation, playback state and the existing `SAGAINPT` file format. Capture and decode use the same append rules. The local zone uses the same offsets for scheduling, outcome hashes and `SAGAZON1` comparisons. A seek changes the input cursor only.

The following boundaries matter when interpreting a recording.

- The ECS component serializer registry maps types to codecs. Replication captures wire-visible component values and caches network baselines. Those images can omit local state, script fields and physics state.
- Persistence's event log has no replay reader in its current database contract. Input playback works independently of a database.
- A local zone verification replays one input stream. The runtime rejects combining input capture or playback with `--net-server` or `--net-join`.

The `ReplayModuleTests` and `InputModuleTests` CTest targets exercise sparse timing, ordering, stream compatibility and playback.

## Prediction

`ClientPrediction` can apply local intent before an authoritative result arrives. Prediction is derived client state. It needs sequence/tick identity, retained commands, reconciliation, and a bounded correction policy. Prediction must not mutate server truth or suppress a detected mismatch.

Focused replication or sample evidence can show that one command path is deterministic or reconciles in a fixture. It does not prove production latency handling, anti-cheat protection, packet security, or behavior under every loss/reorder condition.

## Platform abstraction

The same module currently exposes `IWindow`, `IFileSystem`, `IHighPrecisionTimer`, `IDebugRenderer2D`, and `PlatformFactory`. These interfaces give programs a vendor-neutral construction and usage boundary. They do not make Input the owner of general asset I/O, rendering, or diagnostics.

`IFileSystem` at this layer supports platform access required by the host. Asset identity, VFS policy, package mounts, and resource streaming remain Assets/Resources concerns. `IDebugRenderer2D` is a narrow diagnostic/platform port, not an alternate Render API.

## SDL boundary

SDL implementation files live under the Input private tree and the build exposes them through the platform target selected by composition. Runtime and editor public contracts should not require SDL event, window, renderer, or controller types. A program may select the SDL implementation without acquiring ownership of it.

When adding a platform feature:

- add or extend a vendor-neutral contract only if more than the SDL implementation needs it;
- keep SDL headers and event translation private;
- convert native values at the adapter boundary;
- preserve a testable null, synthetic, or interface-driven path where practical;
- do not expose a native handle unless its ownership and lifetime are explicit.

## Evidence limits

Automated evidence does not claim a physical key press unless a manual report observes a real device and a resulting state change. Headless tests can prove mapping, serialization, buffering, and command behavior without proving native window focus or device hot-plug behavior. StarterArena's strict source and compiled artifact separate logical `Interact` from physical `Keyboard E`; this is tooling evidence, not a runtime input workflow claim.

The current Wiki therefore treats input as implemented foundations with bounded sample paths, not as a finished cross-platform input product or production network-input security layer.
