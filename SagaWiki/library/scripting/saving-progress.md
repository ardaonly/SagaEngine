# Saving progress

Open **Packages**, choose **Save & Load** (`com.saga.save`) and click
**Add to project**. Its blocks appear in **Game**. The high level module
`save.highlevel` gives every behavior a `Save` object. All behaviors in
one game share the same active slot, even across scene changes.

## Files by name

Use named files for a level, settings, a drawing or a player's own notes.
These calls read and write the file immediately. They leave the active
slot alone. A named file called `slot-1.json` and save slot 1 are separate.

```csharp
Save.WriteText("notes.txt", "Look under the bridge");
string notes = Save.ReadText("notes.txt", "");
Save.WriteBytes("tiles.bin", new byte[] { 2, 0, 1 });
byte[]? tiles = Save.ReadBytes("tiles.bin");
```

With the [JSON package](json.md), use `Save.WriteJson("map.json", map)`
and `Save.ReadJson("map.json")` to work with a plain JSON document.
Text and byte files work with Save & Load alone.

| Call | Result |
| --- | --- |
| `Save.Exists("notes.txt")` | Whether the file exists. |
| `Save.ListFiles()` | An array of names in ordinal order. |
| `Save.Copy("notes.txt", "backup.txt")` | Makes a second file. An existing destination stays untouched. |
| `Save.Rename("notes.txt", "clues.txt")` | Changes the name if the destination is free. |
| `Save.Delete("clues.txt")` | Permanently deletes that named file. |

Use a file name without a folder, drive letter or leading dot. Files live in
the game's own `files` folder beside its slots. Names with path separators,
reserved Windows device names and links to other files are rejected. Use
consistent capitalization across platforms. Text uses UTF-8. Failed text
reads return the fallback, which defaults to empty text. Failed binary and
JSON reads return `null`.

Writes return true on success. Each write finishes a temporary file before
replacing the destination. Use `Save.Copy` to keep a separate backup.
The slot size limit, automatic backups and autosave apply to numbered slots.

## Keep a high score

On the Game object, put **restore game number "best"** under **When the game
starts**. When the player beats the record, set the game number `best`,
use **save game number "best"**, then **write save to disk**. Stop Play and
start again to see the record. A missing record leaves the number alone.

The same idea works in C# with a field of your own. Call `Finish` when a
round ends.

```csharp
using SagaEngine.Scripting;

public sealed class RecordKeeper : SagaBehavior
{
    private int best;

    public override void OnStart()
    {
        best = Save.Get("best", 0);
        Say("Best score " + best);
    }

    public void Finish(int score)
    {
        if (score <= best) return;
        if (Save.Set("best", score) && Save.Commit())
        {
            best = score;
            Say("New record!");
        }
        else Say("Could not save your record.");
    }
}
```

## Choose what to save

Only values you put in the slot travel to the next run. A call to
`Save.Set` changes the value in memory. `Save.Commit()` writes the whole
slot to disk and returns true on success. Use it at a checkpoint or at
the end of a round. For regular background writes, call `Save.AutoSave(30)`
once when the game starts. This saves changes every 30 seconds and on
normal shutdown. Autosave starts off. Use `Save.AutoSave(0)` to turn it off.

| Block | C# | What happens |
| --- | --- | --- |
| save number 12 as "coins" | `Save.Set("coins", 12);` | Stores a number. The same block can store text or a yes or no value. |
| save game number "coins" | `Save.StoreNumber("coins");` | Copies the current shared number into the slot. |
| restore game number "coins" | `Save.RestoreNumber("coins");` | Copies a saved number back into the game. |
| if the save has "coins" | `if (Save.Has("coins")) { }` | Tests for a key, including unsaved changes. |
| forget "coins" in the save | `Save.Remove("coins");` | Removes one key. Commit to keep the change. |
| write save to disk | `Save.Commit();` | Writes the active slot. |

In C#, the second argument to `Save.Get` chooses both the type and the
value to use if the key is missing or has the wrong type. Try
`Save.Get("coins", 0)`, `Save.Get("time", 0f)`, `Save.Get("key", false)`
or `Save.Get("name", "Player")`.

## Slots and backups

Slot 1 opens automatically. Slots are numbered 1 to 99. Each one can hold
up to 4,096 keys and 1 MiB of JSON. Keys are case-sensitive, must contain
a non-space character and can be up to 128 characters long. Text and custom
JSON values can be up to 65,536 characters each.

- **If save slot 2 exists** (`Save.Exists(2)`) checks for a file or its backup.
- **Load save slot 2** (`Save.Load(2)`) opens slot 2, discarding any uncommitted
  changes. A new slot opens empty. If the file is damaged, Saga tries its last
  good backup. If loading fails, the active values stay as they were.
- **Write save to slot 2** (`Save.Commit(2)`) copies your current values to
  slot 2 and makes it active on success. `Save.Slot` gives its number.
- **Delete save slot 2** (`Save.Delete(2)`) permanently removes both files.
  Deleting the active slot also clears its values in memory.

Saves live under `SagaEngine/Saves` in the user's configuration folder
(`$XDG_CONFIG_HOME` or `~/.config` on Linux, `%LOCALAPPDATA%` on Windows).
Play and exported builds of the same project use the same saves on that
computer. Use a separate slot for tests. In multiplayer, put save logic
on the **server**. Server saves have a separate folder from solo games.
Clients cannot read or write them. To show restored values to players,
use [game numbers](game-logic.md#game-numbers).

## More control

Add `save.lowlevel` under **More control** to use `SaveData`. Each slot
starts at version 0. Read `SaveData.Version`, convert old keys if needed,
then call `SaveData.SetVersion(1)` and commit. `SaveData.WasRecovered()`
tells you whether the last load used a backup.

`SaveData.SetJson("bag", "[1,2,3]")` stores a custom JSON value.
`SaveData.GetJson("bag", "[]")` reads it back as text.
`SaveData.CommitAsync()` returns a `Task<bool>` for a background write
of the current values. Changes made after the call go into the next save.
A second background write while the first is running returns false.
