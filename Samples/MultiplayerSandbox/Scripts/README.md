# Scripts

The C# behaviors of the Multiplayer Sandbox:

- `Explorer.cs`: the character in the Player Template. Every player who joins
  walks their own copy with W A S D and jumps with Space.
- `SandboxKey.cs`: the key. The first explorer to touch it takes it for
  everyone through the game number `sandbox.key`.
- `SandboxDoor.cs`: the door. It opens for every player once the key is found.
