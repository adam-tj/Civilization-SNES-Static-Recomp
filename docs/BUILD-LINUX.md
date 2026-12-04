# Civilization 1.3.0 Linux build, launcher and static gate

The Civilization ROM is external and must match `ROM-REQUIREMENTS.txt`.

## NixOS / Nix (flake)

```sh
nix run github:adam-tj/Civilization-SNES-Static-Recomp -- /path/to/Civilization-USA.sfc
# or, from a checkout:
nix run . -- /path/to/Civilization-USA.sfc
nix build            # ./result/bin/civilization-snes-recomp
```

`nix build` compiles the static core and the launcher, then runs the ROM-free
CTest suite (including a headless launcher UI smoke test) in the sandbox. To
install it permanently, add the flake as an input and put
`inputs.civilization-snes-recomp.packages.${system}.default` in
`environment.systemPackages` or `home.packages`; a desktop entry is included.

Development shells provide CMake, Ninja, SDL3, Python and a pinned Dear ImGui:

```sh
nix develop            # GCC
nix develop .#clang    # Clang
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCIVILIZATION_TEST_ROM=/path/to/Civilization-USA.sfc
cmake --build build
ctest --test-dir build --output-on-failure
./build/civilization-snes-recomp
```

The flake must see new files through git: `git add` (or `git add -N`) files
before `nix build` picks them up.

## Other distributions

Requirements: CMake 3.20+, a C11/C++17 compiler, Python 3 (tests only) and
SDL 3.2 or later with its CMake package (`libsdl3-dev`, `sdl3-devel`, ...).
Dear ImGui v1.92.5 is downloaded at configure time (pinned by SHA-256) unless
`-DCIVILIZATION_IMGUI_SOURCE_DIR=/path/to/imgui` points at a local copy.
`-DCIVILIZATION_UI_FONT=/path/to/font.ttf` selects a TTF font for the menus
(ImGui's built-in font otherwise; `CIVILIZATION_SNES_RECOMP_FONT` overrides it
at run time). `-DCIVILIZATION_BUILD_LINUX_FRONTEND=OFF` builds only the core,
headless frontend and tests.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build      # optional
```

## Linux launcher

`civilization-snes-recomp [ROM.sfc]` opens an SDL3 window (Wayland or X11) with
the same commands and shortcuts as the Windows launcher; menus are shown while
the game is paused:

| Key | Action |
| --- | --- |
| Escape | Switch between the game and the launcher menus |
| F1 | Welcome and shortcut guide |
| F2 / F3 | Save / Load Snapshot window (five slots; 1-5 pick a slot) |
| 1 / 2 | Save / load the current snapshot slot |
| F4 / F5 / F6 | Settings / Controller bindings / Audio settings |
| F7 | Run the selected ROM |
| F8 | Capture the current game frame (full screen captures the screen) |
| F11, Alt+Enter | Toggle full screen (stays on while paused) |
| Tab (hold) | Fast-forward (200-800%, sound muted) |

Controller (defaults, rebindable under Controls → Launcher actions):
Guide or Back+Start pauses and shows the pause panel, holding the right
trigger fast-forwards, left trigger + D-pad Up/Down saves/loads the current
snapshot slot. In all launcher menus the D-pad or left stick moves, A selects
and B goes back (B on the pause panel resumes). Controls held for a launcher
action are not passed to the game. The launcher follows the device you used
last: after a controller press it shows the pause panel (every command as
large buttons) instead of the menu bar; a key press or mouse use brings the
menu bar back.
| Ctrl+O / Ctrl+Q | Open a ROM / Quit |

Default SNES keys: arrows, D = B, F = A, A = Y, S = X, E = L, R = R, G = Start,
T = Select ("Classic" preset: Z/X, Enter, Space). SDL gamepads are supported
with the bundled SDL_GameControllerDB mappings.

A ROM given on the command line starts immediately; otherwise the last opened
ROM, or the first `*.sfc` in the Rom folder, is selected. Files live in XDG
locations because the program itself may be read-only (Nix store):

| What | Where |
| --- | --- |
| Settings | `$XDG_CONFIG_HOME/civilization-snes-recomp/settings.ini` (`~/.config/...`) |
| Rom folder | `$XDG_DATA_HOME/civilization-snes-recomp/Rom/` (`~/.local/share/...`) |
| Battery SRAM (in-game saves) | `.../Saves/Civilization.srm`, flushed every 2 s while dirty and on exit/reset |
| Snapshots | `.../Saves/snapshot-slot-N.scsnap` |
| Screenshots | `.../Screenshots/` |
| Static-core failure logs | `.../Logs/` |

Set `CIVILIZATION_SNES_RECOMP_HOME=/some/dir` to keep all of them in one
directory instead.

Display backend (Settings, F4; applies after a restart): **Auto** uses X11
through XWayland on a GNOME Wayland session, because GNOME leaves faint
outlines of the native-Wayland window's client-side decorations on screen
after full-screen changes; elsewhere SDL picks (usually native Wayland).
**Wayland** and **X11** force one or the other. `SDL_VIDEO_DRIVER` in the
environment overrides the setting.

Game speed (Settings, F4): 100% is the real console rate (60.0988 Hz);
150%, 200% and 300% run the whole game 1.5x, 2x or 3x faster (90, 120 or
180 frames per second). The game's logic, animations and music are all
counted in frames, so a higher frame rate is a faster game, not a smoother
one: the sound plays correspondingly faster and higher. Keep the NTSC frame
lock on to see every frame; with it off, presentation stays near 60 Hz while
the game still runs at the chosen speed. Holding Tab fast-forwards at the
"Fast-forward" speed (default 400%) with sound muted.

Audio: the core's native 32,040 Hz stereo PCM goes to an SDL audio stream
(PipeWire, PulseAudio or ALSA), which resamples it for the device. Frame pacing
follows the exact NTSC rate (39,375,000 / 655,171 Hz) rather than the display
refresh, and the stream's playback ratio is adjusted by at most 0.6% to absorb
clock drift without dropping or repeating samples.

## Release gate

The 1.3.0 release gate contains **53 tests**. It retains the target-bounded
machine, CPU, PPU, DMA/HDMA, controller, ROM-identity, lifecycle, bus-surface,
Full Static audio and finite-state checks and adds the current proof/persistence
acceptance gates:

- `v33-legacy-indirect-second-method` independently recertifies all 17 finite
  sites that remained on the older proof-method inventory in Version 32;
- `v33-generalized-indirect-domains` structurally re-decodes all 69 finite
  indexed-indirect sites from the exact ROM and records producer/value-set
  completeness where source producers are independently closed;
- `v33-special-return-reentry` independently checks the three NMI saved-frame
  re-entry edges, all three threaded-RTS dispatchers and native IRQ/NMI width
  roots;
- `v33-earth-city-lifecycle-clusters` proves ownership of the setup/EARTH,
  tribe/leader, city/menu, production/view/end-turn/research clusters without
  using gameplay PCs as generation authority;
- `v33-sram-persistence` verifies battery SRAM survives console reset and the
  exact 32 KiB image can be copied/loaded independently of snapshots;
- `v33-persistent-snapshot` verifies a numbered snapshot can be saved, the
  headless process exited, a fresh process started, and the same CPU/frame/
  master-clock/framebuffer/Full-Static-audio state restored; corrupt snapshots
  are rejected.

The Linux launcher adds two ROM-free tests: `linux-settings-round-trip` and
`linux-launcher-ui-smoke` (the real launcher under SDL's offscreen video and
dummy audio drivers). `arch-v36-source-generated-provenance` and
`v33-closed-authority` scan the whole source tree; run them from a clean
checkout with an out-of-tree build directory (the Nix build skips them because
its build directory is inside the source tree, as the Windows CI does).

Both GCC and Clang Release builds must pass the gate before source freeze. A
release source ZIP is then certified by clean extraction of that exact archive,
internal source-hash verification, fresh GCC configure/build against the
external ROM and another full CTest pass.

Build directories, binaries, object files, ROM/save/snapshot files, nested
archives, Python caches and working-machine absolute paths are forbidden from
the source ZIP. Natural gameplay testing happens only after the source ZIP is
frozen; a post-freeze failure is evidence for the next version, never
permission to alter the frozen static proof.
