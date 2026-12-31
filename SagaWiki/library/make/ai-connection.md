# AI Connection

AI Connection lets a coding agent on your computer, such as Claude Code or
Codex, work in the project you have open in Saga Studio. The agent connects
over the Model Context Protocol (MCP) and can read your scenes, add objects
and ready-made parts, change components, write C# scripts and start Play.
You watch every change appear in the editor as it happens.

## What an agent can and can't do

An agent works on the open project only, through the same steps your own
clicks use:

- Every scene change is an ordinary editor step. **Undo** takes it back, one
  change at a time.
- Scripts go in the project's `Scripts` folder, named like `Door.cs`. The
  agent never gives a path, so it can't reach Saga's own files, the editor's
  files or anything outside the project.
- Changes stay unsaved until the agent or you save, the same as your own
  edits.
- Nothing changes while the game plays. The agent stops Play first.
- A call that doesn't make sense gets an error the agent can read. It never
  leaves a half-made change behind.

**Look only** lets an agent read the project and change nothing, for when
you want advice without edits.

## Turn it on

1. Open a project and choose **View > AI Connection…**.
2. Tick **Let coding agents connect**. The window says the address it
   listens on, `127.0.0.1:47615` unless you pick another port.
3. Copy the setup line for your agent from the same window. It carries the
   connection's token.

The connection answers this computer only. Other machines on your network
can't reach it, and web pages open in your browser are refused. Saga
remembers whether you left it on.

## Claude Code

Run the line from the window once in a terminal. It looks like this, with
your own token:

```
claude mcp add --transport http --scope user saga http://127.0.0.1:47615/mcp --header "Authorization: Bearer <token>"
```

Then start Claude Code in any folder and ask it to work in your Saga scene,
for example "add five coins in a row in front of the player".

## Codex

Add the lines from the window to `.codex/config.toml` in your home folder
(`%USERPROFILE%\.codex\config.toml` on Windows):

```toml
[mcp_servers.saga]
url = "http://127.0.0.1:47615/mcp"
http_headers = { "Authorization" = "Bearer <token>" }
```

Restart Codex so it reads the file.

## Other agents

Any MCP client that speaks Streamable HTTP can connect. Point it at
`http://127.0.0.1:<port>/mcp` and send the header
`Authorization: Bearer <token>`. Saga answers every request in its reply
and doesn't open an event stream.

## The token

The token works like a password: anyone on this computer who has it can
change your open project while Saga runs. Keep it out of files you share,
such as a project's `.mcp.json`. **New token** in the window makes a fresh
one, and every earlier setup stops working until you copy the new line.

## What the agent sees

The agent gets these tools, all named `saga_…`:

| Reads | Changes |
| --- | --- |
| `saga_get_project`, `saga_get_scene`, `saga_get_object` | `saga_create_object`, `saga_add_part`, `saga_update_object` |
| `saga_list_catalog` (parts, presets, components, kinds) | `saga_delete_objects`, `saga_duplicate_object` |
| `saga_list_scripts`, `saga_read_script` | `saga_add_component`, `saga_remove_component`, `saga_set_property` |
| `saga_get_problems`, `saga_get_play_state` | `saga_add_behavior`, `saga_write_script` |
| `saga_select_object`, `saga_open_scene` | `saga_create_scene`, `saga_save`, `saga_play`, `saga_stop` |

Scripts an agent writes show as [visual blocks](../scripting/visual-blocks.md) in the Code
Box like any other C#, so you can keep working on them by hand. The window
lists what agents changed, and the status bar names each change as it
happens.
