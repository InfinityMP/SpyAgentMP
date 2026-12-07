# GoldeneyeMP

This is a video game about Jimothy's presumed-dead best friend Jarvis turns out to be alive, and in possession of a space laser he intends to point at a city - so Jimothy goes to the Cuban jungle and drops Jarvis off a satellite dish.

GoldeneyeMP is a work-in-progress PC port of GE, built from the N64 decompilation. It runs on Windows and Linux and reads its game data from your own copy of the US cart.

Part of [Infinity](https://github.com/InfinityMP): find players, get help and hear about releases first on the **[GoldeneyeMP Discord](https://discord.gg/RSKcUhEQvj)**. Don't ask for or share ROMs there.

<p align="center">
  <img src="docs/screenshots/dam.jpg" width="49%" alt="Dam, in widescreen at 1680x1050">
  <img src="docs/screenshots/online-match.jpg" width="49%" alt="An online match in Temple">
</p>
<p align="center">
  <img src="docs/screenshots/overlay-room.jpg" width="49%" alt="The overlay: an online room, its roster, the match settings and the chat">
  <img src="docs/screenshots/overlay-settings.jpg" width="49%" alt="The overlay: SETTINGS">
</p>

## AI Disclaimer

Claude was used in the making of this project. If you don't agree with this, please do not download either the executables or the source.

## Getting started

1. Download `GoldeneyeMP-windows-x86.zip` from the [latest release](https://github.com/InfinityMP/GoldeneyeMP/releases/latest) and unzip it anywhere.
2. Put your GE (USA) cart image (`.z64`, `.v64` or `.n64`, any file name) in the `Data` folder next to `GEMP.exe`. You can also drop it onto `GEMP.exe`, or name it in `gemp.ini` (`[data] rom=`). The game brings no game data of its own: everything is read from your cart.
3. Run `GEMP.exe`.

Linux has no release download yet; build it from source (below).

From then on the game keeps itself up to date (see [Updates](#updates)).

## The overlay

Almost everything the port adds lives in one overlay, drawn over the game as an MI6 dossier:

| Open / close it | |
| --- | --- |
| Keyboard | `F1` |
| Controller | `L3 + R3` (both sticks pressed), or the GUIDE button. SETTINGS > CONTROLS > Overlay Button changes it to `BACK + START` or GUIDE only. |

A toast in the corner shows the shortcut, in your device's buttons, a few seconds after the game starts. Inside the overlay:

- **LB / RB** (`Q` / `E`) change tab: **ONLINE**, **PLAYER**, **SETTINGS**.
- **LT / RT** (`Z` / `C`) change page in SETTINGS, and column in an online room.
- **A** (`Enter`) selects, **B** (`Esc`) goes back or closes. A mouse works everywhere too.

| Tab | What's there |
| --- | --- |
| ONLINE | Find, host and join online and LAN games; the room, its match settings and chat. The DISCORD button invites you to the community server. |
| PLAYER | Your agent name, character, and how you aim and look. Profiles. |
| SETTINGS | DISPLAY, GRAPHICS, AUDIO, CONTROLS, GAMEPLAY, HUD, UPDATES, BUTTONS (rebind keys and pad buttons) and CREDITS. Every row explains itself at the bottom of the page. QUIT GAME is at the bottom left. |

Settings are saved as you change them, in `gemp.ini`.

## Playing

<img src="docs/screenshots/menu.jpg" width="420" align="right" alt="The mode select">

**Missions.** SELECT MISSION plays the campaign as on the cart, with the port's options (widescreen, field of view, mouse aim, high frame rates) in SETTINGS.

**Multiplayer on one screen.** MULTIPLAYER > LOCAL is the cart's split-screen multiplayer, for up to four controllers.

**Multiplayer online.** MULTIPLAYER > INTERNET opens the overlay's ONLINE tab:

- **FIND** lists the open games: online rooms from everywhere, and games on your own network. Pick one to join, or type a host's address (`192.168.1.20`, or `host:port`) under DIRECT LINE.
- **HOST** opens a room. Name it, and tick LIST IT ON THE ONLINE ROOM BOARD to let anyone find it. Without that, players on your network still see it, and anyone with your address can join.

In a room, the roster is on the left, the match settings in the middle and the chat (COMMS) below. The host sets the scenario, arena, time and kill limits, weapons, teams and the rest, and everyone sees them change. Guests press **READY**; once everyone is ready, the host presses **START MISSION** (two to four agents).

<br clear="right">

How online play works:

- **No server and no port forwarding.** Games connect directly to each other. For rooms on the online board, [Beholder](https://beholder.anarqz.dev) introduces the players to each other; after that the game traffic goes straight between them (through a relay only when two networks can't reach each other). LAN and direct-address games don't use Beholder at all. A direct-address host needs UDP port 27077 reachable (27077-27080 when several hosts share a machine).
- **Same version only.** Players must run the same release; the board only lists rooms of your version. Keep the game updated.
- **Everyone plays every tick together** (lockstep). If one player's connection stalls, the game waits for them and shows WAITING FOR *name* at the top of the screen.
- **When anyone leaves or drops, the match ends for everyone** and all go back to the room, which stays open. The host can start a new match with whoever is left. LEAVE MATCH (SETTINGS, during a match) does the same on purpose.
- **Leaving.** LEAVE (or CLOSE ROOM, for the host) leaves the room; backing out of MULTIPLAYER or quitting the game does too, with a notice. If the host's game crashes or loses its connection, the guests are told and the room disappears from the board within about 30 seconds.
- Online rooms never show the host's address; a player who joins learns it, as in any peer-to-peer game.

Online rooms need `beholder.dll` next to `GEMP.exe` (the release includes it). Without it, or with the environment variable `GE_BEHOLDER=0`, the game is LAN and direct address only.

## Updates

SETTINGS > UPDATES shows the version you have and the newest release. The game asks GitHub for new releases each time it starts; when one is out, a toast says so. INSTALL downloads it, checks it against the SHA-256 checksum GitHub publishes for it, and asks to restart: `GEMP-Updater.exe` then swaps the files and starts the game again. Your `gemp.ini`, saves and profiles are never touched.

The Release Channel row picks **Stable** (`vX.Y.Z` releases) or **Alpha** (release candidates `vX.Y.Z-rcN` too, earlier and less tested). Updating installs itself on Windows only; elsewhere, download the release by hand.

## Files

| Path | What it is |
| --- | --- |
| `gemp.ini` | Settings. Written on first run; delete it to restore the defaults. See `gemp_ini_help.txt`. |
| `Data/` | Your cart image goes here. |
| `Data/Saves/eeprom.bin` | Save file. |
| `Data/Profiles/` | Player profiles (`.geprofile`) and lifetime multiplayer stats (`.gestats`). |
| `Data/WeaponSets/` | Custom multiplayer weapon sets (`.gewset`). |
| `Data/MatchSettings/` | Saved multiplayer settings (`.gemp`), from Load / Save Settings. |
| `Data/Devices/` | Per-device settings (`.gedevice`). Keyboard and mouse binds are in `kbm.gedevice`. |
| `gamecontrollerdb.txt` | SDL controller mappings. |
| `gamecontrollerdefault.txt` | Built-in controller layouts. |
| `gamecontrolleruser.txt` | Your saved controller layouts. |
| `Data/Logs/ge_direct.log` | The run log on Windows (the game opens no console window). |
| `Data/Logs/crash.log` | Written if the game crashes. |
| `Mods/` | Reserved for modded carts. This build loads the stock cart only. |
| `beholder.dll` | Optional (Windows). Online rooms through [Beholder](https://beholder.anarqz.dev). Keeps its key in `Data/beholder.key`. |
| `GEMP-Updater.exe` | Windows. Installs updates: the game checks GitHub's releases at start (SETTINGS > UPDATES, Stable or Alpha channel), downloads the new zip, checks its SHA-256 against GitHub's, and this small program swaps the files in once the game closes, then starts it again. `gemp.ini` and `Data/` are never touched. Its log is `Data/Logs/updater.log`. |

An older `midas.ini` (or `ge.ini`) is renamed to `gemp.ini` automatically on first run.

## Building

The build runs in Docker, which has every tool and library both builds need. The repository contains no game data and the build needs none: the game reads everything (levels, models, text, textures, music, animation) from your own cart at runtime. You only need the GE (USA) cart to play:

```
baserom.u.z64  sha1: abe01e4aeb033b6c0836819f549c791b26cfde83
```

### On Windows: use WSL

The commands below are for a Linux shell. On Windows, run them in WSL:

1. Install WSL with Ubuntu (`wsl --install` in PowerShell), and turn on WSL integration in Docker Desktop (Settings > Resources > WSL integration).
2. Open the Ubuntu terminal and clone the repository inside WSL, not under `/mnt/c` (much faster):
   ```
   cd ~
   git clone https://github.com/InfinityMP/GoldeneyeMP.git
   cd GoldeneyeMP
   ```

### Build steps

1. Build the image (once):
   ```
   docker build --network=host --build-arg HOST_UID=$(id -u) --build-arg HOST_GID=$(id -g) -t goldeneye .
   ```
2. Start a container in the repository:
   ```
   docker run --rm -it -v $(pwd):/home/dev/project goldeneye
   ```
3. Build for Windows (x86):
   ```
   cmake -B build_win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=Debug -DGE_VIDEO=ON -DSDL2_MINGW_ROOT=$HOME/sdl2-mingw/SDL2-2.30.11/i686-w64-mingw32
   cmake --build build_win -j$(nproc)
   ```
4. Build for Linux:
   ```
   cmake -B build_pc -DCMAKE_BUILD_TYPE=Debug -DGE_VIDEO=ON -DSDL2_LINUX_ROOT=$HOME/sdl2-linux-i686
   cmake --build build_pc -j$(nproc)
   ```

| Build | Game | Next to it |
| --- | --- | --- |
| Windows | `build_win/GEMP.exe` | `SDL2.dll`, the controller files, `Data/` |
| Linux | `build_pc/GEMP` | the controller files, `Data/` |

To play, put your copy of `baserom.u.z64` in that build's `Data/` folder. On Windows, copy the whole `build_win` folder somewhere in Windows (from WSL: `explorer.exe build_win`) and run `GEMP.exe` there. The Linux build needs 32-bit SDL2 and OpenGL on the machine that runs it. On Ubuntu or Debian:

```
sudo dpkg --add-architecture i386
sudo apt update
sudo apt install libsdl2-2.0-0:i386 libgl1:i386
```

### Browser build

`deploy/web/build.sh` builds the WebAssembly version into `build_web/` with Docker only (Emscripten); see `deploy/web/HANDOFF.md` for hosting it. Players pick their own cart in the page.

### Extracted assets (optional)

Only the N64 ROM build (`make`) and the developer option `-DGE_ROMDATA_FALLBACK=ON` (compiled-in copies of the game data) need the assets extracted from your cart into `assets/`. Never commit them; `.gitignore` keeps them out:

```
cp /path/to/baserom.u.z64 .
./scripts/extract_baserom.u.sh
make convert_props convert_chrs convert_guns combine_images
```

Some compiled-in copies (level, setup, text and briefing C sources, animation tables, fonts, the Rareware logo) have no generator in this repository, so those two builds need a local asset tree from elsewhere.

## Known issues

- On some Linux systems, levels draw as a few large blank triangles. Starting the game with these environment variables works around it:
  ```
  GE_FULLHEIGHT=0 GE_EDGEINSET=1 ./GEMP
  ```

## Contributing

Co-op, netplay and mod loading are already in progress. Please contribute here rather than forking; see [CONTRIBUTING.md](CONTRIBUTING.md) for what a good pull request looks like, including the rules for AI-assisted changes.

## License

The GoldeneyeMP port code is MIT licensed; see [LICENSE](LICENSE). The license does not cover the decompiled game code, GE itself or its assets. Bundled third-party code keeps its own license; see `tools/THIRD_PARTY_NOTICES.txt`.

## Credits

GoldeneyeMP is based on [Project Midas](https://github.com/murkantor/Project-Midas), the PC port of GE by murkantor and contributors, which is built on the [GoldenEye decompilation](https://github.com/n64decomp/007) by KholdFuzion and contributors.

## Acknowledgements

GoldeneyeMP builds on the work of many people and projects.

### Projects and references

- [GoldenEye decompilation](https://github.com/n64decomp/007) by KholdFuzion and contributors
- [GoldenEye docs](https://github.com/kholdfuzion/goldeneye_docs) by KholdFuzion and contributors
- [Perfect Dark decompilation](https://github.com/n64decomp/perfect_dark) by Ryan Dwyer and contributors
- [Perfect Dark PC port](https://github.com/fgsfdsfgs/perfect_dark) by fgsfds and contributors
- [Perfect Dark netplay](https://github.com/murkantor/perfect_dark_netplay) by murkantor, a fork of fgsfds' `port-net`
- [GE Plus](https://github.com/Joshua-1248/GoldenEye-007-Plus) by Joshua
- [The DOOM III Network Architecture](https://mrelusive.com/publications/papers/The-DOOM-III-Network-Architecture.pdf) by J.M.P. van Waveren (id Software, 2006)
- [ENet](https://github.com/lsalzman/enet) by Lee Salzman
- [xdelta3](https://github.com/jmacd/xdelta) by Josh MacDonald
- [qemu-irix](https://github.com/n64decomp/qemu-irix) by the n64decomp contributors
- [pj64raphnetraw](https://github.com/raphnet/pj64raphnetraw) by Raphael Assenat ([raphnet-tech](https://www.raphnet-tech.com)), the reference for the raphnet adapter protocol
- The 1964 emulator and its GE/Perfect Dark mouse injector

### Bundled third-party code

Each keeps its own license. The full license texts are in [`tools/THIRD_PARTY_NOTICES.txt`](tools/THIRD_PARTY_NOTICES.txt).

- [Fast3D renderer](https://github.com/Emill/n64-fast3d-engine) by Emill and MaikelChan (MIT), in `port/fast3d`
- [glad](https://github.com/Dav1dde/glad) by David Herberth, with the Khronos platform header by The Khronos Group (MIT-style), in `port/fast3d/glad`
- [SDL2](https://github.com/libsdl-org/SDL) by Sam Lantinga and contributors (zlib), linked at runtime
- [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) by Gabriel Jacobo and contributors (zlib), in `tools/gamecontrollerdb.txt`
- [SpectNetIDE](https://github.com/Dotneteer/spectnetide) by Istvan Novak (MIT), Z80 opcode comments in `src/game/spectrum_hw.h`
- [inflate.c](https://www.gnu.org/software/gzip/) by Mark Adler (public domain), in `src/inflate` and `src/game/zlib.c`
- [gzip 1.2.4](https://www.gnu.org/software/gzip/) by Jean-loup Gailly (GPL-2.0+), build tool in `tools/gzipsrc`
- [puff](https://github.com/madler/zlib/tree/develop/contrib/puff) by Mark Adler (zlib), build tool in `tools/extractor`
- [armips](https://github.com/Kingcom/armips) by Kingcom (MIT), build tool in `tools/armips.cpp`
- [rabbitizer](https://github.com/Decompollaborate/rabbitizer) by Decompollaborate (MIT), build tool in `tools/ido5.3_recomp/rabbitizer`
- [ido-static-recomp](https://github.com/decompals/ido-static-recomp) by Emill and decompals (no license published), build tool in `tools/ido5.3_recomp`

GE is owned by Rare, Nintendo and the Bond rights holders. This project contains no game assets.
