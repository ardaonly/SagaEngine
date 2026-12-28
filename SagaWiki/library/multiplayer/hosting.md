# Hosting and joining

An exported game can carry its own server, so the person who made the game,
or any player, can host it on their own computer. There is no account and no
company server in between.

## Choose what to export

In **File > Export Game…**, the **Distribution** choice on the General tab
decides what the export contains:

| Distribution | Folder | What it is for |
| --- | --- | --- |
| **Game Only** | `My game` | A single-player game, or players who join someone else. |
| **Game + Server** | `My game (Host)` | The game, a join window and the server tools, for the person who hosts. |
| **Dedicated Server** | `My game (Server)` | Only the server, for a computer that runs it all day. |
| **Join Server (Client)** | `My game (Client)` | The game, opening straight into the join window. |

All four use the same runtime; the choice decides how the game starts and
which tools ship. Keep each export folder together.

## Server settings

The **Server** tab sets the defaults, which are written to
`Data/Server/server-settings.txt` in the export. The host can edit that file
and restart the server.

| Setting | Default | What it does |
| --- | --- | --- |
| Port | `27015` | The UDP port the server listens on, 1 to 65535. |
| Player limit | `8` | Players the server lets in, 1 to 64. |
| Player range | `0` | Send each player only the objects this many meters from their character. 0 sends everything. |
| `open-port` | `no` | Ask the router to forward the port with UPnP and show a join code. |

## Hosting

On Windows, start `Data/Server/Start Server.exe`. On Linux, run
`./Data/Server/start-server.sh`, or `./start-server` in a dedicated server
export. The server runs without a window, owns the rules and the score, and
prints its address. `Stop Server.exe` or `stop-server.sh` asks it to stop
cleanly.

Players on the same network can join with the host's local address and port,
such as `192.168.1.20:27015`.

### Join codes

To let friends join over the internet, turn on **Request automatic port
forwarding (UPnP)** on the Server tab, or set `open-port=yes`. The server asks
the router to forward its UDP port and prints a join code such as
`K7Q2-9XMB`. The code is the router's public address and the port, written
short with a check letter. It is stored nowhere and needs no service. The
server removes the forwarding when it stops.

> [!WARNING]
> Forwarding a port makes the server reachable from the internet. There is no
> password or encryption yet, so anyone with the code can join. Share it with
> people you know.

When the router has UPnP switched off, already forwards the port to another
computer, or sits behind an address the provider shares between many homes,
the server says so. Players outside the host's network then need the port
forwarded by hand in the router. Leave `open-port=no` on a rented server,
which has no router to ask.

## Joining

On Windows, start `Data/Join.exe` (in a Client export, the game's own
executable) and type the join code or the server's address, and a player
name. On Linux, run `./Data/join` or `./run` and give the address and name.

For scripts and shortcuts the address can go on the command line:

```sh
"My game.exe" --net-join K7Q2-9XMB --player-name Ada
./run 192.168.1.20:27015 Ada
```

The port defaults to 27015 when an address leaves it out.

## Console output

On Windows the server and the game open a console window when the
**Game console** setting is **On demand** (with `--console`) or **Always
open**. Choose **Disabled** to keep it hidden. See
[Exporting a game](../ship/export.md#windows-console).
