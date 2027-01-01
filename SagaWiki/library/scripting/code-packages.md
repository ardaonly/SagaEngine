# Code packages

A code package is C# you can add to any project from the Packages panel. It
lives in the project's `Packages` folder, next to its `package.json`, and
your scripts call it like any other Saga API. It is how you make a package
of your own and share it with other projects.

## What a package holds

```text
Packages/org.example.dialog/
  package.json
  HighLevel/Talk.cs
  LowLevel/Lines.cs
```

```json
{
  "schemaVersion": 2,
  "kind": "code",
  "packageId": "org.example.dialog",
  "version": "1.0.0",
  "displayName": "Dialog",
  "description": "Show conversations with choices.",
  "license": "MIT",
  "origin": "Example Studio",
  "permissions": [],
  "modules": {
    "dialog.highlevel": {
      "level": "high",
      "namespace": "Dialog",
      "sources": "HighLevel",
      "example": "Talk.Greet(\"Sam\")"
    },
    "dialog.lowlevel": {
      "level": "low",
      "namespace": "Dialog.Lines",
      "sources": "LowLevel"
    }
  }
}
```

Each module is one folder of `.cs` files and one C# namespace. A package
needs at least one **high level** module: the easy way in, with commands
that read like sentences. **Low level** modules are optional and give more
control; in Packages they sit under **More control**, and adding one needs
the package's high level too.

Every type in a module's folder belongs in that module's namespace or one
below it. Two packages in a project cannot share a namespace.

## Using it from a script

```csharp
using SagaEngine.Scripting;

public sealed class Greeter : SagaBehavior
{
    public override void OnStart() => Say(Dialog.Talk.Greet("Sam"));
}
```

A script sees a module only while that module is in the project. Using a
low level type without adding the low level stops the build with
`Script.PackageVisibility.DisabledModule`, and removing a module lists the
scripts that still use it.

## What package code may do

Package code runs in Saga's restricted C# profile, so adding someone
else's package is safe by default:

- It can use Saga's scripting API and ordinary .NET: collections, text,
  maths, LINQ, tasks.
- It cannot use native code, unsafe code, processes or the environment, and
  it cannot reach into the project's own scripts or another package.
- Files, the network and reflection are closed unless the package asks for
  them in `permissions` (`files`, `network`, `reflection`).

When you add a package that asks for a permission, the review in Packages
shows what it asks for, and adding it records your answer in the project:

```json
{
  "packageId": "org.example.dialog",
  "version": "1.0.0",
  "source": "local:Packages/org.example.dialog",
  "modules": ["dialog.highlevel"],
  "permissions": ["files"]
}
```

A package that uses something it did not ask for fails with
`Script.PackageCode.PermissionRequired`, pointing at the line.

## Changing a package

The project's lock pins every file of the package. After you edit one,
Packages shows the change for review before the new code is used, the same
as a changed data library. Game basics is always part of a game, so it is not
listed among the packages you add or remove.
