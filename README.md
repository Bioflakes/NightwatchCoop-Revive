> **Unofficial fork.** This is a test build of [Nightwatch Co-op](https://github.com/vladtepes22/NightwatchCoop)
> by vladtepes22 with one added feature, **Down and Revive**. It is not the official release and is not
> supported by the Nightwatch team. For the real thing, use the
> [official releases](https://github.com/vladtepes22/NightwatchCoop/releases). Everything below the
> Down and Revive section is the original README.

# Down and Revive

When a hunter takes a killing blow, they go **down** instead of dying. Their teammates can strike their
body to bring them back, the way it works in Elden Ring Nightreign.

**It is off by default, and only the host can turn it on:** *System > Party rules: Rot > Down and revive*
in the game, or *Play > Rules > Death and revival* in the launcher. Everyone in the party plays with the
host's setting, so everyone needs this same build.

## What it does

- **You go down, you don't die.** A lethal hit leaves you lying on the ground. You can't attack, use items
  or move, but you can still look around. Nothing can hit you while you fall or get back up.
- **A ring shows the revive.** A ring over your body (and on your own screen) shows how much revive is
  left: crimson segments, grey for the rest, and a thin ring that shrinks as your time runs out.
- **Teammates revive you by hitting you.** Walk up and strike your downed teammate. Each hit fills the
  ring; heavier weapons revive faster (light weapons less, great weapons the most, guns the least), and
  R2 hits count extra. Locking on to a downed teammate works too, which helps you aim.
- **You get up with half your health**, with a moment of safety while you stand.
- **You have 15 seconds.** The timer pauses while someone is hitting you, and **it does not run during boss
  fights**. If it runs out, you die as normal. You can also hold Circle for 2 seconds to give up.
- **Going down again gets harder.** The first time the ring has one segment, then two, then three. It
  eases off by one step for every 3 minutes you stay on your feet, and resets when you rest at a lamp,
  visit the Hunter's Dream, or die.
- **Enemies leave you alone** while you are down and go for a hunter who is still standing. Your body
  glows red so teammates can find it.
- **If nobody is left standing, it is a wipe**, and the party respawns together in one loading screen.

It never happens during an invasion, when a teammate kills you with friendly fire, or when you fall off
the world. Those are deaths as usual.

**Works with [Nocturne](https://www.nexusmods.com/bloodborne/mods/747).** Its weapons revive by the kind of
weapon they handle like; one the game has no class for counts as a medium weapon.

## Trying this build

Install it like Nightwatch Co-op (see the original README below). You need your own copy of Bloodborne
(update 1.09). The host turns the rule on, then everyone joins as usual.

The technical details (the numbers, what the engine hooks do and how it was tested) are in
[`engine/docs/party/down_revive.md`](https://github.com/Bioflakes/NightwatchCoop-Revive/blob/feature/down-and-revive/engine/docs/party/down_revive.md).

---

# Nightwatch Co-op

**Play the whole of Bloodborne, Chalice Dungeons included, together with friends on PC.** Seamless co-op
for up to 6 hunters: no bells, no summon signs, no fog walls, and deaths, boss kills and lamp travel
don't end the session.

Free and open source. You need your own game dump (update 1.09); no game files are included.

[Download a release](https://github.com/vladtepes22/NightwatchCoop/releases) · [Install](#install) ·
[Watch gameplay](https://www.youtube.com/watch?v=bYavrI0ca94) · [Report a problem](#reporting-a-bug) ·
[Discord](https://discord.gg/sBK9FKKeup)

## Features

- **Seamless co-op for up to 6 hunters**, through the whole game, NG+ and beyond. Everyone's save keeps
  the progress.
- **Easy to connect.** Host online and friends join from the lobby or the friends list. No account, and
  usually no router set-up. A local network works too.
- **Your party, your rules.** Enemy health scaling by party size, voting on lamp travel, shared or
  personal lamps and more.
- **Made for PC.** 120 FPS and beyond, ultrawide, DLSS and FSR upscaling, frame generation, full key and
  gamepad remapping, popular community patches, and cheats you can switch on or off.
- **Optional lighting.** Ten extra effects, all off until you switch them on, from better ambient
  occlusion and shadows to experimental ray traced lighting.
- **Chalice Dungeons together**, with about 200 community glyphs to pick right at the Ritual Altar.
- **An in-game map**, made from your own game files.
- **Faster loading.** Shorter loading screens and fades, and an optional one-time conversion of your
  game files that loads them faster still.
- **A built-in Randomizer** with more than 30 options. It works in co-op.
- **[Nocturne](https://www.nexusmods.com/bloodborne/mods/747) included.** A mod that adds many new
  weapons, hunter tools and more. It is optional, like every mod.
- **Save editor** for single-player and party saves, with automatic backups.
- **Splitscreen** on one PC through Nucleus Co-op.

## What you need

- **Windows 10 or 11, 64-bit**, or **Linux / Steam Deck through Proton**.
- A GPU that supports **Vulkan 1.3**, with current drivers, and a CPU with AVX (every Steam Deck has
  it). Vulkan support alone does not guarantee playable performance.
- **Your own decrypted Bloodborne dump**: the `CUSA03173` folder (or another retail release) with
  **update 1.09 copied over the base game**.
- **The clean `eboot.bin` from that 1.09 update**, exactly as dumped. A pre-patched eboot (a "60 FPS"
  package, or one patched by another tool) is not supported: the game then runs at 30 FPS and a co-op
  party is held at 30. Nightwatch makes the 60 FPS and resolution changes itself.
- For co-op: **everyone on the same Nightwatch release** with the same gameplay mods.

## Install

1. Download `NightwatchCoop-v0.3.4-win64.zip` from
   [Releases](https://github.com/vladtepes22/NightwatchCoop/releases).
2. Right-click the zip → **Extract All…** → choose a normal folder, for example `C:\Games`.
   Not `Program Files` or OneDrive.
3. Open the extracted `NightwatchCoop` folder and run **`Nightwatch Co-op.exe`**.
   If Windows shows "Windows protected your PC", click **More info → Run anyway**. The files are not
   code-signed, so only run a zip from this repository's Releases page.
4. Choose your game folder: the one with `eboot.bin` in it.

`Bloodborne.exe` in the same folder starts the game straight away with your launcher settings, for
example from Steam.

On Linux or a Steam Deck: [Linux and Steam Deck](docs/linux.md).

## Play co-op

Everything is on the launcher's **Play page**. The switch at the top has **Solo**, **Host** and **Join**.

1. **Everyone** installs the same release and starts `Nightwatch Co-op.exe`.
2. **The host** picks **Host**, sets **Party type** to **Online**, picks the **Player limit** and
   presses **Host**.
3. **Friends** pick **Join**, then choose the host's party in the **Lobby**, or press **Join** beside
   the host in the friends list.
4. Continue a character and you appear next to the host. A new character plays its own prologue first,
   then joins by itself.

Good to know:

- **No official servers.** Co-op connects the players' PCs directly, peer to peer.
- **Who can join.** An Online party is listed in the lobby for everyone. Set a **Password** to lock
  it; players you invite skip it. As in any peer-to-peer game, players in your party can see your IP
  address.
- **Solo and co-op saves are separate.** See [Saves](#saves) before copying characters.
- **Local parties.** Set **Party type** to **Local** and send your friends the party code. Your own VPN
  (Radmin, ZeroTier and similar) counts as local.

More: [Hosting and joining](docs/hosting.md) (friends, passwords, Local parties, party rules).

### If friends can't connect

Only the **host** needs a reachable port; guests never do.

1. Read the **Network line** on the host's Play page while the game runs. It says whether the port is
   open, and why not.
2. Press **Fix firewall issues** on the host's Play page.
3. Let someone else host. A player whose port is open can host for everyone.

A join that cannot connect directly goes through the Nightwatch relay by itself.

The full list, with router steps: [If friends can't connect](docs/hosting.md#if-friends-cant-connect).

## The map

In the game, **hold Options / Start** or press **M**. It shows where you are, lit lamps, ladders, gates,
NPCs and your party. Controls and options: [The map](docs/map.md).

## Saves

In your `NightwatchCoop` folder:

| What | Folder |
|---|---|
| Single-player saves | `user\savedata\` |
| Co-op (party) saves | `user\savedata_party\` |
| Automatic party save backups | `user\save_backups\` |

To keep playing a character from another install, copy its `user\savedata` folder into this one's
`user\`. The Play page can copy your single-player saves into the party saves (the old party saves are
backed up first), check the party saves after a session, and undo the last session.

## Reporting a bug

In the launcher's title bar, open the logs menu and press **Copy last 2 logs**. It puts both log files
on the clipboard with addresses, your user folder, player names and passwords hidden. Paste them into
our [Discord](https://discord.gg/sBK9FKKeup): a bot files the bug report and deletes the logs from the
channel.

### Help us cut shader stutter

Areas nobody has sent us shaders for still stutter the first time. After playing a good while, open the
launcher's **Launcher** page → **Shader catalog** → **Export catalog** and post the zip in our Discord.
It holds only which shaders the game used and your graphics card's model. We merge them into the next
release, so everyone with the same kind of card stutters less. Steam Deck, Intel and AMD catalogs help
the most.

## Guides

- [Hosting and joining](docs/hosting.md): friends, the lobby, passwords, Local parties, connection problems
- [Online features and your data](docs/online-privacy.md): what the server sees and stores
- [The map](docs/map.md)
- [Linux and Steam Deck](docs/linux.md)
- [My party settings](engine/docs/party/my_party_settings.md)
- [Making mods](docs/modding/README.md)

## Credits

| | |
|---|---|
| Seamless co-op | [visy/bloodborne_pc_windows_port](https://github.com/visy/bloodborne_pc_windows_port), v0.8.3 |
| **Lantern Engine by Awaken (https://github.com/Awakenchan/LanternEngine)** | the engine and launcher this project started from. Nightwatch Co-op is a modified version, not an official Lantern Engine release |
| Optional lighting | [fromsoftserve/BBFSS](https://github.com/fromsoftserve/BBFSS), by way of Lantern Engine |
| Save editor | [Noxde/Bloodborne-save-editor](https://github.com/Noxde/Bloodborne-save-editor) |
| The map | [Hunter's Atlas](https://github.com/MikeTat1988/HuntersAtlas) by MikeTat1988 |
| Engine starting point | [DarkIzuku/bloodborne_pc](https://github.com/DarkIzuku/bloodborne_pc), built on [bbport](https://github.com/deadinside28/bloodborne_pc) and [shadPS4](https://github.com/shadps4-emu/shadPS4) |
| Party hardening | CLS_AMG (BBSC), in visy's 0.8.3 |
| The host's cheat watch (idea) | the Yharnam Together team |
| Out-of-memory recovery for textures | [Mrsuss60](https://github.com/Mrsuss60/bloodborne_pc_windows_port) |
| Older CPU support | [Supermedo](https://github.com/Supermedo/bloodborne_pc) and T0ug, as integrated by visy |
| Renderer crash fixes | [AwesomeObserver](https://github.com/AwesomeObserver/bloodborne_pc), [deadinside28](https://github.com/deadinside28/bloodborne_pc) |
| Game patches | Kyo, yogesh1239, Lance McDonald, illusion, emoose, auser1337 |
| Server for the game's original online mode (not used here) | [droogie/bbhost](https://github.com/droogie/bbhost) |
| Upscalers | [FireBurn/FSR-Vulkan](https://github.com/FireBurn/FSR-Vulkan), AMD FidelityFX SDK, [fsr4vk](https://github.com/dvj5411/fsr4vk), NVIDIA DLSS SDK |
| In-game Settings screen | [zarok-lazarus](https://github.com/zarok-lazarus) |
| Libraries | [LibAtrac9](https://github.com/Thealexbarney/LibAtrac9), [Dear ImGui](https://github.com/ocornut/imgui), [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB), [WPF-UI](https://github.com/lepoco/wpfui) |
| Playtesting | yorochi, Mal1216, Zarok, Banana U Pidžami and visy: thank you! |
| Video | Zarok, for helping make the [YouTube video](https://www.youtube.com/watch?v=bYavrI0ca94) |

What each part is, with versions and licenses: [CREDITS.md](CREDITS.md).

## License

The combined package is GPL-3.0-or-later (see [LICENSE](LICENSE)). Lantern Engine's own code is under the GPL v3 or later with additional terms
(GPL-3.0 section 7, see [NOTICE](NOTICE)): its attribution "Lantern Engine by Awaken
(https://github.com/Awakenchan/LanternEngine)" stays with every copy, and Nightwatch Co-op is a
modified version of it, not an official Lantern Engine release. visy's co-op is GPL-3.0-or-later;
code from shadPS4, bbport and bloodborne_pc keeps its GPL-2.0-or-later notices (a copy of that
license is in [engine/licenses/GPL-2.0.txt](engine/licenses/GPL-2.0.txt)). Third-party components
retain their own licenses in the package's `licenses/` folder.
