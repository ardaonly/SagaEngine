# JSON

Choose **Packages → JSON → Add to project** to enable `json.highlevel`.
You can use it on its own to read data and write text. Add
[Save & Load](saving-progress.md#files-by-name) to keep a JSON document in a file.

## Build an inventory

Inside a behavior, `Json.Create()` makes an object with named values.
`Json.Array()` makes an ordered list. Both give you a separate document.

```csharp
var player = Json.Create();
player.Set("name", "Ada");
player.Set("level", 7);
player.Set("active", true);
var bag = Json.Array();
bag.Add("Sword");
bag.Add("Shield");
player.Set("items", bag);
Say(player.ToText());
```

The result is ordinary JSON. Use `player.ToText(true)` to put it on several lines.

```json
{
  "name": "Ada",
  "level": 7,
  "active": true,
  "items": ["Sword", "Shield"]
}
```

`Set` and `Add` copy a document into its new home. Changing `bag` later
leaves the player's items alone. To change the inventory itself, use
`player.Get("items")?.Add("Key")`. Both `Get` and `At` let you work with
the nested value. Array positions in C# start at zero.

## Read a document

```csharp
var player = Json.Parse(text);
if (player is null || !player.IsObject) return;
int level = player.GetInt("level", 1);
string first = player.Get("items")?.At(0)?.AsString() ?? "";
```

- `Json.Parse` returns null for invalid JSON, including repeated keys.
  The JSON literal `null` is a valid document with `IsNull` set.
- `Has` tests for a key. `Keys()` lists keys. `Count` gives the number of
  keys in an object or elements in an array.
- `GetString`, `GetNumber`, `GetInt` and `GetBool` take a fallback for a
  missing or incompatible value. `GetInt` also rejects fractional numbers.
- `SetNull` and `AddNull` store a JSON null. `Remove("name")` and
  `RemoveAt(0)` remove a key or an item. Changes return false for a wrong
  container type or an invalid index.

## Save and load a file

With both packages added, `Save.WriteJson` writes the document directly.
It uses the game's own folder. The file holds exactly the JSON values.

```csharp
if (!Save.WriteJson("player.json", player)) Say("Could not save");
var loaded = Save.ReadJson("player.json");
if (loaded is not null) Say(loaded.GetString("name", "Player"));
```

## Use blocks

Each behavior has a working document called `Json`. It starts as an empty
object. In **Variables**, use **start a new JSON object**, **set JSON**
and **put game number in JSON** to build a document. The same blocks let
you start an array and add numbers, text or yes or no values.

In **Game**, use **write JSON to file** and give it the name `player.json`.
Next time the game starts, use **load file into JSON**, then **restore game
number from JSON**. These blocks write the following calls.

```csharp
Json.NewObject();
StoreJsonNumber("coins");
Save.WriteJson("player.json", Json);
```

```csharp
if (Save.LoadJson("player.json", Json))
    RestoreJsonNumber("coins");
```

A failed `Save.LoadJson` or `Json.Read(text)` leaves the working document
unchanged. Use `Json.Parse` for a separate document.

## More control

Add `json.lowlevel` under **More control** for `JsonCodec`. The block
**if text is valid JSON** checks text without changing the working document.
`TryParse` and `ReadUtf8` leave a diagnostic in `LastError` on failure.
`WriteUtf8` produces a byte array.

```csharp
if (JsonCodec.TryParse(text, out var data))
{
    byte[] bytes = JsonCodec.WriteUtf8(data!);
    var copy = JsonCodec.ReadUtf8(bytes);
}
else Log.Warn(JsonCodec.LastError);
```

For custom formats, `ReadValue(ref reader)` and `WriteValue(writer, data)`
handle a single value inside a larger stream using the .NET
`Utf8JsonReader` and `Utf8JsonWriter`. The caller manages the stream and
handles reader or writer exceptions.
