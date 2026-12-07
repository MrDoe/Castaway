# Castaway

A small first-person adventure: you are washed ashore on an island with a dark
lighthouse. It runs on the Voxelforge engine (Vulkan, voxels drawn as surfels).

![The island seen from the sea](docs/images/castaway_evening.jpg)

![Sheep grazing between the trees](docs/images/castaway_animals.jpg)

| Main menu | Sound options |
|---|---|
| ![Main menu](docs/images/castaway_title.jpg) | ![Sound options](docs/images/castaway_options.jpg) |

![The whole island from above](docs/images/isle_day.jpg)

| The screen while you play | The backpack | The mission book |
|---|---|---|
| ![Quest scroll, needs, tool bar](docs/images/castaway_hud.jpg) | ![Tools, satchel and actions](docs/images/castaway_bag.jpg) | ![Missions with their steps](docs/images/castaway_book.jpg) |

## Download (Linux x86_64)

Get the archive from the [releases page](https://github.com/MrDoe/Castaway/releases),
unpack it and run `./castaway.sh` (`--windowed` stays in a window,
`--new-game` starts over).

You need a GPU with Vulkan 1.3 and these libraries (Ubuntu names):

```sh
sudo apt install libvulkan1 libopenblas0 liblapacke
```

It was built and tested on one machine: Ubuntu with an NVIDIA RTX 4090 Laptop
GPU. The first start compiles the shaders and takes longer than later ones.

## Build from source

Needs CMake 3.24+, Ninja, a C++20 compiler, `glslangValidator`, Python 3, the
Vulkan headers and loader, GLFW's X11/Wayland build packages, and for 3D audio
OpenBLAS and LAPACKE. Other libraries are downloaded by CMake.

```sh
./play.sh
```

## Controls

| Input | What it does |
|---|---|
| `W` `A` `S` `D` or arrows | walk |
| mouse | look |
| `Shift` | run |
| `Space` | jump; swim up in water |
| `C` or `Ctrl` (held) | dive in deep water |
| `E` or `Enter` | use: pick up, operate, cook at the fire |
| left mouse button (held) | use the tool in your hand: dig, break rock, chop wood |
| `1`-`9`, mouse wheel | take a tool in hand (the same number again puts it away) |
| `I` or `Tab` | the backpack: tools, what you carry, drink, eat, the torch |
| `J` | the mission book |
| `L` | torch, once you have one |
| `Q` | drink from a full bottle |
| `F` | break open a coconut, or grill corn at a burning fire |
| `Esc` | pause menu and options |
| `F11` | fullscreen on or off |

An Xbox-style gamepad works too: left stick walk, right stick look, `A` jump, `B` dive,
`X` use, `Y` backpack, right trigger work the tool, left trigger run, bumpers change
tools, `Start` pause, `Back` mission book; on the d-pad the torch (up), a drink (down)
and a meal (left).

There are three saved games, chosen under **Saved games** on the main menu.

## Licence

Free for private and other noncommercial use, **no commercial use**:
[PolyForm Noncommercial 1.0.0](LICENSE.md). Third-party parts have their own
licences, see [THIRD_PARTY.md](THIRD_PARTY.md) and the
[audio credits](scenery/LighthouseIsle/audio/CREDITS.md).
