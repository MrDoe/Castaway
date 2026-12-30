# Castaway

A first-person adventure on a lonely island. A sailing trip for a diving lesson ends in a
storm. You and Sophia, who only wanted to learn to dive, drift ashore in a leaking dinghy.
There is a lighthouse, but it is dark, and nobody answers.

Find water and food, make a fire, look around the houses and find out how to get the great
lamp burning before a ship passes in the night.

![The island from the sea](docs/images/island.jpg)

| The opening film | |
|---|---|
| ![On the way to the island](docs/images/film_boat.jpg) | ![The reef in the storm](docs/images/film_reef.jpg) |

| In the game | | |
|---|---|---|
| ![The lighthouse](docs/images/lighthouse.jpg) | ![The cottage](docs/images/cottage.jpg) | ![The camp fire](docs/images/fire.jpg) |

![Diving at the reef](docs/images/reef.jpg)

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
git clone https://github.com/MrDoe/Castaway.git
cd Castaway
./play.sh
```

The first call builds the game, later ones only start it. `./play.sh --new-game` starts over,
`--windowed` stays in a window.

## How to play

- The scroll at the top left shows the next step; `J` opens the mission book with all of them.
- Look at a thing with the middle of the screen: if you can use it, a prompt with its key appears.
- Water, food and tiredness are shown at the top right. Water comes from a well you dig on low
  grass, food from the garden, the palms and the sea.
- A day on the island lasts half an hour. Towels from the backpack can be spread on the north
  beach to lie in the sun.
- The sea round the island can be dived in, some 250 m out in every direction: coral, fish, rocks
  and a wreck. Keep an eye on your air. Sophia can come along, and wants her first diving lesson.
- The sheep and goats get used to you: stroke them and feed them. With a bucket Sophia can milk
  a tame mother.
- With an axe you can fell the trees of the wood, and with saw, rope, hammer and nails build an
  outhouse from their logs. Sophia lends a hand if she is in the mood.
- With a fire burning you can cook. Corn goes on a stick and is held into the flames; for soup
  you need a pot to hang over them.
- Sophia has her own needs and opinions. Call her with `V`, say something to her with `T`, or
  look at her and press `E`. Be kind to her.
- Under **Options** you find picture quality, sound, 3D audio for headphones, the
  **subtitles** and how much the game helps you on the way.
- Holding any key for a second skips the opening film.

### Talking freely with Sophia (optional)

The game is complete without it. If you run a language model with an OpenAI-compatible server
(for example llama.cpp), Sophia can answer whatever you type. The game looks for it at
`http://127.0.0.1:8080/v1`; address and model can be changed in the chat window. Her answers
then appear as text.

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
| `F` | break open a coconut, or grill corn on a stick at a burning fire |
| `V` | call Sophia |
| `T` | say something to Sophia |
| `Esc` | pause menu and options |
| `F11` | fullscreen on or off |

An Xbox-style gamepad works too: left stick walk, right stick look, `A` jump, `B` dive,
`X` use, `Y` backpack, right trigger work the tool, left trigger run, bumpers change
tools, `Start` pause, `Back` mission book; on the d-pad the torch (up), a drink (down)
and a meal (left).

## Licence

Free for private and other noncommercial use, **no commercial use**:
[PolyForm Noncommercial 1.0.0](LICENSE.md). Third-party parts have their own
licences, see [THIRD_PARTY.md](THIRD_PARTY.md) and the
[audio credits](scenery/LighthouseIsle/audio/CREDITS.md).
