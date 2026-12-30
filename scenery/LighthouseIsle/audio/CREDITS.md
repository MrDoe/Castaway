# Where Castaway's audio comes from

`tools/make_sounds.py` builds `sfx/` and `music/` from the sources below;
`tools/make_field_sounds.py` cuts the sounds of beach, water, tools, fire and food;
`voice/` is spoken from `lines.json` by CosyVoice (`tools/voices/cosy_lines.py`,
`tools/make_voices.py`) or [Suno](https://suno.com) (`tools/voices/suno_lines.py`), on
the project owner's paid account; `tools/voices/choices.json` says which, line by line. All downloaded sounds
are released under CC0 (public domain).

## Sound effects

| Files | Source | By | Licence |
|---|---|---|---|
| `step_grass_*`, `step_wood_*`, `step_stone_*`, `land_*`, `cog_fit` | [Impact Sounds](https://kenney.nl/assets/impact-sounds) | Kenney | CC0 |
| `pickup_*`, `key`, `unlock`, `door`, `creak_*` | [RPG Audio](https://kenney.nl/assets/rpg-audio) | Kenney | CC0 |
| `barn_open`, `barn_shut` | slowed and mixed from `creak_1`, `land_1` and `click` | Kenney | CC0 |
| `knock_*` | mixed from `step_wood_*` and `log_*` | Kenney; BigSoundBank (Joseph Sardin) | CC0 |
| `rattle` | mixed from `log_*` and `click` | BigSoundBank (Joseph Sardin); Kenney | CC0 |
| `click` | [Interface Sounds](https://kenney.nl/assets/interface-sounds) | Kenney | CC0 |
| `step_sand_*` | [Water Splash and sand footsteps](https://opengameart.org/content/water-splash-and-sand-footsteps) | Peludo | CC0 |
| `step_water_*` | [Shoes in the Water](https://bigsoundbank.com/shoes-in-the-water-s0690.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `swim_*`, `swim_under_*` | [Rowing slowly](https://bigsoundbank.com/rowing-slowly-s1514.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `dive_*`, `surface_*` | [Splash, Small #1](https://bigsoundbank.com/splash-small-1-s1529.html), [Splash, small #3](https://bigsoundbank.com/splash-small-3-s1531.html), [Splash, Big #1](https://bigsoundbank.com/splash-big-1-s1519.html), [Swirl in the water](https://bigsoundbank.com/sound-0192-swirl-in-the-water.html) | BigSoundBank (Joseph Sardin) | CC0 |
| bubbles in `dive_*` and `underwater` | [Bubble Sound Effects](https://opengameart.org/content/bubble-sound-effects) | BMacZero (Brian MacIntosh) | CC0 |
| the rest of `underwater` | `waves` below, dulled | jasinski | CC0 |
| `fill_*` | [Cold water in mug #1](https://bigsoundbank.com/cold-water-in-mug-1-s1156.html), [Cold Water in a Mug #2](https://bigsoundbank.com/cold-water-in-a-mug-2-s3314.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `pour` | [Cold water in mug #1](https://bigsoundbank.com/cold-water-in-mug-1-s1156.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `well_fill` | [Sliding rope #1](https://bigsoundbank.com/sliding-rope-1-s1818.html), [Splash, Small #1](https://bigsoundbank.com/splash-small-1-s1529.html), [Cold Water in a Mug #2](https://bigsoundbank.com/cold-water-in-a-mug-2-s3314.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `drink` | [Drink from the gourd #1](https://bigsoundbank.com/drink-from-the-gourd-1-s3247.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `eat_*` | [Raw carrot crunched #1](https://bigsoundbank.com/raw-carrot-crunched-1-s1594.html), [Raw carrot crunched #4](https://bigsoundbank.com/raw-carrot-crunched-4-s1597.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `lighter` | [Lighter](https://bigsoundbank.com/lighter-s0049.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `light_fire` | [Lighter](https://bigsoundbank.com/lighter-s0049.html), [Cigarette, Ignition](https://bigsoundbank.com/cigarette-ignition-s2131.html), [Fire, Foley](https://bigsoundbank.com/fire-foley-s3322.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `crackle` | [Fire, Foley](https://bigsoundbank.com/fire-foley-s3322.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `frying` | [Frying pan #2](https://bigsoundbank.com/frying-pan-2-s0144.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `pot` | [Metal bucket](https://bigsoundbank.com/metal-bucket-s0543.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `chop_*` | [Ax on Wood](https://bigsoundbank.com/ax-on-wood-s0536.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `log_*` | [Ax on log](https://bigsoundbank.com/ax-on-log-s0705.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `saw_*` | [Saw](https://bigsoundbank.com/saw-s0016.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `nail_*` | [Nail and Hammer #1](https://bigsoundbank.com/detail-0005-nail-and-hammer-1.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `milk_*` | made from noise (`tools/make_milk_sounds.py`) | the project | project licence |
| `tree_fall` | [Chainsaw and falling tree](https://bigsoundbank.com/chainsaw-and-falling-tree-s2750.html), with the creaks and thuds above and below | BigSoundBank (Joseph Sardin) | CC0 |
| `stone_*` | [Fall of Stone](https://bigsoundbank.com/fall-of-stone-s1022.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `dig_grass_*`, `dig_sand_*`, `dig_gravel_*`, `dig_blocked_*` | [Dig With a Shovel](https://bigsoundbank.com/dig-with-a-shovel-s1305.html), [Wheelbarrow of Limestone, Filling](https://bigsoundbank.com/wheelbarrow-of-limestone-filling-s1635.html), [Shot of shovel](https://bigsoundbank.com/shot-shovel-s1084.html), `step_sand` above, thuds from the pack below | BigSoundBank (Joseph Sardin); Peludo; rubberduck | CC0 |
| `pick_stone_*`, `pick_grass_*` | [75 CC0 breaking / falling / hit sfx](https://opengameart.org/content/75-cc0-breaking-falling-hit-sfx), [Fall of Stone](https://bigsoundbank.com/fall-of-stone-s1022.html), [Dig With a Shovel](https://bigsoundbank.com/dig-with-a-shovel-s1305.html) | rubberduck; BigSoundBank (Joseph Sardin) | CC0 |
| `step_gravel_*` | [Footsteps on Gravels #4](https://bigsoundbank.com/footsteps-on-gravels-4-s3216.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `page_*` | [Pages that turn #3](https://bigsoundbank.com/pages-that-turn-3-s2210.html), [Pages that Turn #5](https://bigsoundbank.com/pages-that-turn-5-s2212.html), [Pages that turn #7](https://bigsoundbank.com/pages-that-turn-7-s2214.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `drawer` | [Wooden drawer, opening](https://bigsoundbank.com/wooden-drawer-opening-s1499.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `cupboard` | [Cupboard](https://bigsoundbank.com/cupboard-s0046.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `bag` | [Zip #1](https://bigsoundbank.com/zip-1-s0014.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `locked` | [Lock and big key](https://bigsoundbank.com/lock-and-big-key-s0378.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `generator` | [Generator 1 kW](https://bigsoundbank.com/generator-1-kw-s0115.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `horn` | [Ocean Liner Horn #1](https://bigsoundbank.com/ocean-liner-horn-1-s0261.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `lamp_out` | [Flashing light bulb #3](https://bigsoundbank.com/flashing-light-bulb-3-s2145.html) | BigSoundBank (Joseph Sardin) | CC0 |
| `simmer` | [Bubble Sound Effects](https://opengameart.org/content/bubble-sound-effects) | BMacZero (Brian MacIntosh) | CC0 |
| `waves` | [Beach Ocean Waves](https://opengameart.org/content/beach-ocean-waves) | jasinski | CC0 |
| `gull_*` | [Solo Seagull Sound Effects](https://opengameart.org/content/solo-seagull-sound-effects) | OpenGameArt | CC0 |
| `sheep_*` | [Sheep Baa](https://opengameart.org/node/132779) | recorded by mikewest | CC0 |
| `goat_*` | [Goat #2](https://bigsoundbank.com/goat-2-s1381.html) | BigSoundBank (Joseph Sardin) | CC0 |

The wind, radio crackle and jump are
synthesised by the game (`src/audio/synth.cpp`).

## Music

Three instrumental pieces generated with [Suno](https://suno.com) (model v6) on
the project owner's paid account:

| File | Title | Clip |
|---|---|---|
| `music/title.mp3` | Castaway - Shore (menu theme) | `c41aa885-fac1-46fc-a6cc-1adabe6e2194` |
| `music/explore.mp3` | Castaway - Evening on the Island | `c6f04578-6266-4adc-bd61-b60320e7ecaa` |
| `music/win.mp3` | Castaway - The Light (ending) | `6a47787a-820c-4215-8cb6-4d3dee51796d` |

## Voices

The spoken lines are synthetic speech, made with
[Breeze TTS 2](https://huggingface.co/BreezeBlue/Breeze-TTS-2) by BreezeBlue on the
project owner's computer; a few older files (such as `gasp` and `radio`) come from
[CosyVoice 3](https://github.com/FunAudioLLM/CosyVoice). The reference clips
("Jax" for the player, "Mara" for Sophia) were supplied by the project owner and are not
part of the repository.

What Breeze TTS 2 speaks may be used for research and non-commercial purposes only
([licence](https://huggingface.co/BreezeBlue/Breeze-TTS-2/blob/main/LICENSE)).

