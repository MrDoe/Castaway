# Castaway

A small first-person adventure: you are washed ashore on an island with a dark
lighthouse. It runs on the Voxelforge engine (Vulkan, voxels drawn as surfels).

![The island seen from the sea](docs/images/castaway_evening.png)

![Sheep grazing between the trees](docs/images/castaway_animals.png)

| Main menu | Sound options |
|---|---|
| ![Main menu](docs/images/castaway_title.png) | ![Sound options](docs/images/castaway_options.png) |

![The whole island from above](docs/images/isle_day.png)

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
| `E` or `Enter` | use: pick up, operate |
| left mouse button (held) | dig, once you have the tool for it |
| `L` | torch, once you have one |
| `Esc` | pause menu and options |
| `F11` | fullscreen on or off |

## Licence

Free for private and other noncommercial use, **no commercial use**:
[PolyForm Noncommercial 1.0.0](LICENSE.md). Third-party parts have their own
licences, see [THIRD_PARTY.md](THIRD_PARTY.md) and the
[audio credits](scenery/LighthouseIsle/audio/CREDITS.md).
