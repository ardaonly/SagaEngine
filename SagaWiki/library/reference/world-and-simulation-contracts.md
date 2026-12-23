---
title: World and simulation contracts
status: bounded
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# World and simulation contracts

The World module owns world organization and a narrow facade; Simulation and ECS own behavioral state and deterministic updates. This reference preserves the durable public-facade and source-truth rules without presenting planned large-world behavior as shipped persistent-world capability.

## Public facade

`SagaEngine/World/WorldFacade.h` is the current public entry boundary. It exposes small configuration, lifecycle/tick, status/stat, and command-shaped values while private partitioning and streaming details remain behind the owner. The facade is transitional and deliberately narrow.

A public facade should let a consumer ask the world owner to initialize, advance, inspect bounded status, submit supported commands, and shut down. It should not return mutable references to private cell maps, partition trees, streaming queues, persistence sessions, replication internals, or native resources.

Adding a public method requires a stable semantic question. “Give me the internal manager so I can call it” is not a semantic contract. Prefer copied configuration, command, result, event, status, and snapshot values with explicit ownership.

## Truth layers

Several representations coexist:

| Representation | Role |
| --- | --- |
| Scene/entity source files | Authoring truth for declared project content |
| Validated scene/entity model | Parsed source with schema and reference checks |
| ECS/simulation state | Live behavioral truth for an active runtime |
| World partition/cell state | Spatial organization and streaming bookkeeping |
| Replication snapshot/client state | Network-derived representation bounded by authority rules |
| Render world/frame snapshot | Derived presentation input |
| Persistence records/events | Durable storage representation where implemented |

No derived view silently writes back to another authority. The renderer does not delete an ECS entity because it is culled. A client interpolation buffer does not become server truth. A persistence record does not overwrite live state without an explicit load/reconciliation transaction.

## Scene activation

Runtime scene activation begins with validated project and scene inputs. The loader verifies schema, entity identifiers, component shapes, asset references, and project-relative paths. It resolves supported assets through manifests/registries rather than directory guesses. Only then does an owner construct or update runtime entities.

Activation should be transactional for required content. If entity `N` fails schema/reference validation, the runtime does not present a partially loaded scene as complete unless the mode explicitly supports partial diagnostic inspection. Diagnostics identify the scene, entity, field/reference, and failure class.

Generated scene artifacts are derived. Their source fingerprint and schema/tool contract are checked before use. The runtime never silently edits scene source to fit a generated artifact.

## ECS and simulation

ECS owns entity/component storage and access rules. Simulation owns systems and time-step policy that mutate behavioral state. World organizes which parts are active/relevant and conveys supported events or commands. These owners may be composed tightly, but their contracts remain distinct.

Fixed-step simulation should advance with a declared tick duration and bounded catch-up policy. Variable presentation frames can interpolate between authoritative/simulated states. Large elapsed-time spikes do not justify an unbounded loop that freezes the process; the owner reports dropped/clamped work according to policy.

Systems execute in a deterministic declared order where behavior depends on order. Cross-thread mutation occurs through queues/snapshots or an explicit scheduler contract, not through unsynchronized component references.

### Recording ECS worlds

`SagaEngine::Replay::WorldRecording` stores full `WorldState::Serialize()` images at selected absolute simulation ticks. Capture after writers have finished for the tick. Register the same component types before loading. Snapshot bytes use the current ECS memory layout and belong to trusted, compatible builds.

```cpp
#include "SagaEngine/Replay/WorldRecording.h"

bool RecordTick(const SagaEngine::ECS::WorldState& world)
{
    using namespace SagaEngine::Replay;
    WorldRecording recording{60};
    if (recording.Capture(120, world) != WorldRecordResult::Ok) return false;
    if (recording.Save("session.sagaworld") != WorldRecordResult::Ok) return false;
    WorldRecording loaded;
    if (loaded.Load("session.sagaworld") != WorldRecordResult::Ok) return false;
    auto restored = loaded.Restore(120);
    return restored && restored->Serialize() == world.Serialize();
}
```

Each capture tick must exceed the previous one. The clock accepts 1 to 1000 ticks per second. A recording holds up to 4096 full snapshots and its encoded size is capped at 64 MiB. Choose a capture interval for the scene size. A rejected capture leaves earlier frames available. `Duration()` includes gaps. With snapshots at 120 and 123 it returns four ticks, and `Restore(121)` returns an empty optional.

Each restore produces an independent ECS world. Resolve entity IDs again to get handles for that world. The ECS image preserves hierarchy, component bytes, entity generations and the reuse order of freed IDs. Script fields outside ECS, physics solver state, queued events, change cursors, observers and network connections remain outside the recording.

The versioned `SAGAWREC` envelope stores the tick rate, frame count, tick and byte length per frame, and a CRC-32 for accidental corruption. Loading validates every frame before replacing the previous recording. Input commands use the separate `SAGAINPT` format described in [Input and platform contracts](input-and-platform-contracts.md).

### Playing a world recording

`WorldPlayback` owns a recording and exposes a read-only ECS world. Open a recording by value or move it in to avoid copying snapshot bytes. Each full snapshot serves as a checkpoint, so existing `.sagaworld` files need no conversion.

```cpp
#include "SagaEngine/Replay/WorldPlayback.h"
#include <utility>

bool Preview(SagaEngine::Replay::WorldRecording recording)
{
    using namespace SagaEngine::Replay;
    WorldPlayback player;
    if (player.Open(std::move(recording)) != PlaybackResult::Ok) return false;
    if (player.SeekCheckpoint(0) != PlaybackResult::Ok) return false;
    if (player.Play() != PlaybackResult::Ok) return false;
    if (player.Mode() == PlaybackMode::Playing &&
        player.Advance(std::chrono::milliseconds{50}) != PlaybackResult::Ok) return false;
    player.Pause();
    return player.World() != nullptr;
}
```

- `Seek(tick)` takes an absolute tick. `SeekCheckpoint(index)` takes a zero-based frame index. Both reject positions outside the recording. `Step(delta)` moves by signed ticks and pauses playback.
- `AdvanceTicks(count)` and `Advance(elapsed)` run while playing and stop at the last tick. Pausing preserves fractional time. Seeking resets it. `Stop()` returns to the first checkpoint. Playing again after completion restarts the recording.
- With checkpoints at 120 and 123, seeking to 122 displays the state from 120. `Tick()` reports 122 and `CheckpointTick()` reports 120. `WorldRecording::Restore(122)` still requires an exact snapshot.
- To fill gaps, pass a deterministic simulation callback to `Open`. For the seek above it receives a draft world and ticks 121 and 122 in order. Forward progress within one interval can reuse the current state. A jump to another checkpoint loads its stored state directly. Reacquire entity handles from the current world after each move.
- The optional third argument to `Open` limits simulation steps per move (default 4096). A failed callback or an exceeded limit leaves the displayed world, clock and cursor unchanged. Keep effects inside the draft. Replay cannot undo external writes or reconstruct inputs the caller never supplied.

### Racing against a recorded ghost

Use `SagaEngine/Replay/Ghost.h` to follow one recorded entity in a separate presentation world. Keep this world out of live simulation and replication. The caller supplies the visual asset and submits it for rendering. The actor starts hidden with only a transform, entity state and a translucent cyan tint. No recorded physics or scripts are copied.

```cpp
using namespace SagaEngine::Replay;

// Once before the race. car is the recorded entity, including its generation.
GhostTrack track;
if (track.Extract(run, {car.id, car.version}, 8.f) != GhostResult::Ok)
    return;
const auto ghost = GhostActor::Spawn(presentation);
// Attach the car visual to ghost.Handle() in presentation.

// Each frame. elapsed is time since the race started.
const bool updated = ghost.Present(presentation, track.SampleElapsed(elapsed));

// At teardown.
const bool removed = ghost.Despawn(presentation);
```

Extraction restores each checkpoint once and retains only the selected poses and timing. A failed extraction preserves the previous track. World transforms containing shear cannot be represented by the actor and cause `InvalidTransform`.

- `SampleElapsed` starts at the first checkpoint. `Sample(tick)` accepts fractional absolute ticks. `Sample(player)` follows pauses, seeks and sub-tick time on the same timeline. The caller must match the recording origin. A rate mismatch produces no pose.
- Position, rotation and scale interpolate between visible samples. The example holds the previous pose until the next checkpoint for jumps over eight world units. By default the distance is unlimited.
- A missing, inactive or hidden source yields no pose at that checkpoint. Reusing the same entity ID with a different generation does not resume the track. Passing an empty pose to `Present` hides the actor, including outside the recorded interval.

### Motion replay from C# and Visual Blocks

A `SagaBehavior` can keep one motion recording in memory. Create a hidden visual object with the stable scene ID `Ghost` under the same parent as the runner. Leave physics, triggers and behaviors off the ghost. Give each recording its own target. The target stays in the scene and its transform changes are visible to normal scene systems.

```csharp
using SagaEngine.Scripting;

public sealed class Lap : SagaBehavior
{
    public override void OnStart() => Replay.StartRecording();

    public override void OnUpdate(float deltaTime)
    {
        if (Replay.IsRecording && Replay.Duration >= 3f)
        {
            Replay.StopRecording();
            Replay.Play("Ghost");
        }
        else if (Replay.AtEnd())
        {
            Replay.Stop();
        }
    }
}
```

The **Game** palette exposes eight commands. The **Control** palette adds an `if replay has ended` block. Each block round-trips to a call on the same `Replay` object.

| Call | Effect |
| --- | --- |
| `StartRecording()` | Replace the previous take with the current local position, quaternion and scale. |
| `StopRecording()` | Keep the take and stop appending samples. |
| `Play("Ghost")` | Start at time zero. Use a constant scene ID. The target must be distinct from the source and have no player owner. |
| `Pause()`, `Resume()` | Hold the displayed pose or continue from it. |
| `Seek(seconds)` | Show a fractional time between zero and `Duration`. A backward seek from the end pauses the ghost. |
| `AtEnd()` | Stay true while holding the final pose. |
| `Stop()` | Restore the target's previous pose and visibility if still available. Retain the take. |
| `Clear()` | Stop and discard the take. |

Read `Time` and `Duration` in seconds. `HasRecording`, `IsRecording`, `IsPlaying` and `IsPaused` report the current state. The native ghost track samples after updates at millisecond precision and stores up to 18,000 poses. A full track or a change of source parent ends capture. Scene playback runs offline or on the server. A client cannot drive another object through this API.

The runtime bridge and native host must both use callback table version 14. Rebuild the managed bridge, editor and runtime together and regenerate older Play artifacts. This API records transforms only. It does not load multiplayer files, run a second simulation or rewind live game state.

### Multiplayer recordings

Add `--record-net server.saganet` to a normal `--play-envelope ... --net-server 27015` launch, or `--record-net client.saganet` to a `--play-envelope ... --net-join 127.0.0.1:27015` launch. Use a different new file per process on a local filesystem supporting hard links. The runtime publishes the capture when the session finishes. Forced termination before shutdown loses the in-memory recording.

Each process records its own view. Tick zero is the ready world after script startup. It includes join events observed during connection. Subsequent ticks run at 60 Hz. The recorder snapshots the world after every sixth completed simulation tick and flushes the last partial interval. Player IDs, live player-owned scene handles and their ECS keys, and typed shared state accompany each checkpoint. Player zero identifies the server. Two recordings can have different tick origins. Always compare the game identities and align observations before comparing ticks.

```powershell
SagaRuntime.exe --replay-net server.saganet --net-tick 125
SagaRuntime.exe --replay-net client.saganet
```

Offline inspection opens an independent world and reports the selected tick, checkpoint, role and counts. Omitting `--net-tick` selects the last tick. Between checkpoints the world and session values hold the preceding sample. Network events retain their individual fixed ticks. Event counts in the report are cumulative. Inspection opens no sockets and runs no gameplay callbacks.

In C++, load a `SagaEngine::Replay::MultiplayerRecording` from `SagaEngine/Replay/MultiplayerRecording.h`. On success, pass `Worlds()` to `WorldPlayback::Open`, seek, then use `At(tick)` for the matching session state and `Events(first, last)` for an inclusive range. For a race ghost, pass the selected owner's `key` and `Worlds()` to `GhostTrack::Extract`. Reacquire borrowed views after capture or load.

- The event log tracks joins, departures, ownership changes, client disconnection and game message direction, peer, channel, reliability and byte count. A sent event means a send request was accepted. It does not confirm delivery. Message bodies and network addresses are omitted. The world and script state can still contain sensitive game data.
- Only load trusted, compatible local recordings. Version 1 embeds a world recording and uses a checksum for corruption detection. It inherits the 4,096-checkpoint and 64 MiB world limits and allows up to 16 MiB of metadata and 262,144 events. On exhaustion the runtime stops recording and reports the shortened capture when saving completed checkpoints. At ten checkpoints per second the frame limit is about 409 seconds. Large worlds can reach the byte limit sooner.

## Replay Lab in SagaSandbox

Launch `SagaSandbox replay_lab` or select **Replay Lab** in the scenario picker. Use **F1** to cycle back to the expanded HUD. The demo is a ten-second, 60 Hz recording with two actors. Select the receive event at tick 178. The cursor moves to 178 while the last complete snapshot remains at 174. At tick 420 the first actor changes owner.

- Enter a trusted, same-build `.sagaworld` or `.saganet` path and press **Open**. A failed load leaves the previous session available. **Demo** loads the example again.
- Drag the timeline, step one tick, jump to neighboring snapshots or play at 0.25x to 4x. Amber ticks mark network activity. **Events** preserves the original ordering, including simultaneous messages. **State** shows player IDs, ownership and shared values at the last snapshot.
- Click a dot or an **Actors** row to trace a single entity lifetime. Switch between XZ and XY. The plot shows up to 512 visible transforms and the selected track. Blue dots have a recorded player owner. The cyan ring interpolates the selected ghost between snapshots. Hidden intervals break the trail.
- This is an offline spatial inspection tool. It holds world state between checkpoints, renders no game assets and never dispatches captured messages or runs game scripts. Opening files and building a selected track run synchronously.

## Replay Timeline in Saga Editor

Open **View → Replay Timeline** and choose **Open recording**. Use only trusted `.sagaworld` or `.saganet` files from a compatible build. The panel and the sandbox share `SagaEngine::Replay::ReplayPreview`. They use an isolated world without editing the active scene, running scripts or sending messages.

- The top lane marks network events in amber. The lower lane marks snapshots. Drag to seek or focus the ruler and use Left, Right, Home and End. Enter an absolute tick for exact jumps in a long recording.
- Use **−1** and **+1** for single ticks, or **<<** and **>>** for neighboring snapshots. The playhead can be between snapshots. The summary shows the tick of the last complete world state separately.
- Choose **Network events** or **Snapshots** and select a row to pause at its tick. Simultaneous events retain their capture order. Dense timeline markers may overlap but each event remains in the table.
- Playback runs at 0.25x to 4x. Hiding the dock pauses playback. If a file fails to open, the previous recording stays available. Use Replay Lab for spatial tracks.

### Compare server and client snapshots

In **View → Replay Timeline**, open a trusted `.saganet` as A and choose **Compare** to load B. Pick one server and one client from the same play session. Check the session yourself. The format identifies the game, not a unique match. Game identity and tick rate must agree. Either recording can be A.

Enter the ticks of the same known moment on the two clocks. For example, A 120 and B 30 pair A 126 with B 36. The comparison scans the full overlap in both directions from that alignment. It pairs exact checkpoints only. It never substitutes the previous snapshot in a gap. An unavailable alignment and zero observed differences are separate results.

- The **Differences** table shows both ticks, the scene handle and field, and both recorded values. The cursor jumps to the first listed difference in A. Select any row to revisit it, or switch back to events and snapshots to inspect the surrounding activity. Red marks identify listed differences.
- Each paired snapshot compares roster membership, scene ownership and typed shared values by scene handle, behavior and key. For actors mapped by ownership on both sides, it also compares local position, rotation, scale, active and visible flags. Each ECS key is resolved inside its own world. Quaternion sign is immaterial. The transform tolerance is absolute per component. Shared values retain their type and use exact equality.
- The report counts every differing field at each paired snapshot and retains the first 1,024 rows. It ignores unowned transforms, process-local IDs and directional traffic. A difference may reflect normal replication delay, client prediction or clock misalignment. The first observed difference bounds the investigation to a snapshot, not an exact cause or intervening simulation tick.

The same comparison is available in C++ through `SagaEngine/Replay/ReplayComparison.h`. Call `CompareRecordings(a, b, {120, 30})` with loaded multiplayer recordings and check `status == ComparisonStatus::Ok` before reading `paired`, `skippedA`, `skippedB`, `differences` and `details`.

### Turn a multiplayer comparison into a regression test

Use **View → Replay Timeline** to compare a trusted server and client capture from a reproducible scenario. Check the alignment, game identity and expected replication delay first. Either file can be A. Confirm that the server shows the behavior you want to keep.

1. Choose **Tests → Export current pair** at a shared snapshot to isolate a particular regression. A tick between snapshots is rejected. **Export all paired snapshots** checks every exact pair in the comparison, including pairs beyond the displayed difference limit.
2. Save to a new `.sagatest` file. The test freezes the server values, client tick mapping, game identity, rate and transform tolerance. It excludes event traffic and unrelated ECS components. Treat it as a trusted, same-build file containing potentially sensitive game state.
3. Reproduce the same scenario after the change, record a fresh client `.saganet` using the same clock origin and choose **Tests → Check client against test** with that recording open. A mismatch moves the cursor to the first failing client tick. Checking the original faulty client is useful for confirming that the test catches the original problem.
4. For automation use the offline runtime command below. It checks the recorded observations without starting a game, connecting to a server or replaying input. The caller supplies a fresh capture.

```powershell
& .\SagaRuntime.exe --replay-net .\client.saganet --check-replay-test .\race.sagatest
exit $LASTEXITCODE
```

Read the line beginning with `REPLAY_TEST ` as JSON. Exit 0 means every required snapshot matched. Exit 1 reports a mismatch with the first server and client ticks, entity, field, expected value and actual value. Exit 2 indicates invalid arguments, an unusable test or recording, or a missing required client checkpoint. Extra client ticks are ignored. Do not combine this mode with `--net-tick`. Avoid publishing reports containing private values.

The C++ API is in `SagaEngine/Replay/ReplayTest.h`. Register the standard components before loading recordings. `ExportReplayTest` accepts the aligned pair and an optional exact tick on A. `CheckReplayTest` returns the coverage and the comparison with the server on side A.

## World cells and partitioning

Private world implementation may map positions/entities to cells, maintain neighbor relationships, evaluate active/loaded sets, and publish transitions. Cell identity is stable within its declared world/project domain. Coordinate-to-cell conversion follows the engine coordinate convention and deterministic boundary rules.

Partitioning is an organization tool, not authority. An entity crossing a cell boundary remains the same entity. Moving between server-authority zones may require a separate transfer protocol; moving between render streaming cells may only affect content residency.

Cell activation can request resources and create runtime entities. Deactivation stops new work, releases borrows after consumers quiesce, and preserves any required state through the appropriate authority/persistence owner. A cell is not called persisted merely because its bytes can be reloaded from a package.

## Relevance boundaries

World relevance can inform networking, replication, resource loading, and rendering, but each owner applies its own policy. A world query can provide candidate entities/cells for a location. Replication evaluates what the server sends. Render evaluates view visibility. Resources evaluates byte/device residency.

The data crossing those seams should be copied identifiers and bounded snapshots rather than private container access. This prevents one subsystem from changing the world while another iterates its internal structure.

### Player range in SagaRuntime

A SagaRuntime server started with `--net-interest <metres>` (`RuntimeNetOptions::interestRadius`) sends each player only the objects within that distance of a character the player owns, measured from the character to the object's edge (half the diagonal of a box of its scale), so a wide floor stays in range while the player stands on it. An object already sent stays until it is a tenth further out, so one at the edge does not flicker. When an object leaves a player's range the server sends one short record and the player hides it; when it comes back the server sends it whole, with its visibility, so the player shows it where it now is. The first world still names every object, so a player starts even when the last object is far away. Characters the player owns are always sent, a player who owns no character gets everything, and destroyed objects, owners, shared values and game messages go to every player as before. Without the option, or with 0, every object goes to every player. The network cost report names the records as `out of range`. In the editor, the Play menu's range choices (everything, 50 m or 150 m) set it for a Server + 2 Players Play; an exported game's server reads it from `player-range` in `Server/server-settings.txt`.

## Commands and events

Commands request mutation; events report a committed fact. Both identify their world/project context, target identity, operation kind, and payload schema. A command result distinguishes accepted, rejected, unsupported, stale, or failed. Unsupported commands remain explicit rather than treated as successful no-ops.

World events are ordered according to the owner’s tick/transaction rules. Observers must not assume delivery means durability or network acknowledgement unless those guarantees are part of the event contract.

## Loading, unloading, and cancellation

World streaming work carries a generation or activation token. If a cell is no longer required while its resources load, cancellation prevents late completion from activating it. If cancellation cannot stop underlying I/O, the late result is discarded against the generation and released safely.

Unload waits for or detaches owned work according to the lifetime contract. It does not destroy resources still borrowed by a render frame or active system. Resource handles and snapshot lifetimes provide the handoff.

## Status and diagnostics

World status should answer initialized/running/stopping/failure state plus bounded counts such as active cells, loaded cells, pending transitions, entity totals, rejected commands, and last diagnostic identifier. Detailed dumps are derived diagnostics and must not expose mutable implementation.

Useful diagnostics distinguish source validation failure, missing asset, cell activation failure, cancelled transition, stale completion, simulation overrun, invalid command, and authority rejection. Labels remain bounded; raw entity names or arbitrary paths are included only when safe and useful.

## Evidence

Facade compile/installed-consumer tests prove public usability. Unit tests prove coordinate/cell boundaries, deterministic transition order, command results, cancellation/generation behavior, and status accounting. Integration tests can load a small validated scene and exercise activation/deactivation. Replication and render tests prove their own derived views.

This evidence does not establish infinite worlds, production world persistence, seamless distributed zone transfer, arbitrary scene compatibility, or a complete editor world-authoring product.

## Non-claims

The current World owner is not evidence of shipped persistent community worlds. No SagaServer program or dedicated-server executable is currently provided. ServerAuthority types do not by themselves prove a deployed service. World partition types do not prove production-scale streaming or persistence.

## Change checklist

- Keep the public facade semantic and narrow.
- Keep partition/streaming containers private.
- Identify scene source, live simulation, network, render, and persistence truth separately.
- Make activation, cancellation, and late completion deterministic.
- Preserve entity identity across spatial representation changes.
- Use copied commands/events/status rather than exposing managers.
- Match claims to focused evidence and retain explicit non-claims.
