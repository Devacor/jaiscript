# JaiScript Intro

A demo of 3 minutes 48 seconds, drawn in the terminal it starts in, about what two lines of code can turn on. It is
written in JaiScript and nothing else: no host program, no picture, no sample and no font file is in this folder, and
nothing has to be installed.

```bash
jaiscript jaiscript_intro.jai
```

Or drop the file on the runner. It runs in the default terminal of Windows, macOS and Linux, and looks best in one of
120x40 cells or more. Sound is optional.

## The idea

A prompt. Somebody types `jaiscript.exe`, and then a small harness:

```jai
var config = {"intensity": 0, "vibrancy": false, "groove": 3};
begin_demo(config);
```

The cursor is the light everything after it is lit by. It runs along the line, falls into the text and through the source
of this program, and comes up in a file open in an editor over the running intro: the same two lines. Three times it
changes them and saves, and each time the world becomes what the config says.

The two lines are not a picture of code. They are `world/live.jai`; the intro works on a copy in the application cache
folder, and at each save it writes the edited text there and calls `import(file, jai::force)`. The file calls
`begin_demo` again, and that function is the only place in the intro that sets the three values:

- `intensity` is how hard the picture glows and beats;
- `vibrancy` is colour: without it the intro has two inks, amber and steel;
- `groove` is the number of mirrors the last act is folded between.

## The shots

100 beats a minute until the last edit and 120 after it. Every cut falls on a bar.

| | Shot | At | What it is |
|---|---|---|---|
| 1 | the prompt | 0:00 | the terminal's own text; the wall behind it is cut with this program's source, lit from the cursor |
| 2 | the line | 0:12 | the two lines as a plate of letters with light behind it, and the beams that come through |
| 3 | the well | 0:19.2 | the fall: a shaft papered with source, twisting and bending |
| 4 | the splash | 0:28.8 | a crown of water, ray-marched, in which time all but stands |
| 5 | the first edit | 0:36 | `"intensity": 7`: the drops do not come down again |
| 6 | the figures | 0:45.6 | thousands of lights as a standing wave on a ball, a knotted rope, a cube in four dimensions, the fibres of a sphere in four |
| 7 | the city | 1:07.2 | into the figure: a city on the inside of a tube, flown down its streets, from blocks to needles of cold light to terraces, and through its gates, each of which opens in a way of its own. Its current fails; it comes back window by window, and the street is wrung into a whirlpool |
| 8 | the second edit | 1:24 | over a storm without colour: `"vibrancy": true`, and the colour runs out from the word |
| 9 | the clouds | 1:33.6 | clouds that boil, volumes and not a surface, under a world with rings |
| 10 | the tree | 1:50.4 | the summit breaks, and out of what it throws a tree grows and flowers, and the wind plays with it |
| 11 | the third edit | 2:14.4 | `"intensity": 11`, `"groove": 8`: the picture itself is folded, a pair of mirrors at a time |
| 12 | the fold | 2:24 | what is bright in the folded picture stands up and what is dark lies low; the camera goes down between the petals, round, and into the middle |
| 13 | the cave | 2:32 | a dive behind the cursor's lamp, through dark rock and dripstone. A call goes out over the rock and comes back, twice; where the second has passed, lines of light stay, dance to the beat and grow more; through a crack, over an edge, and up out of a hall with a lake |
| 14 | the strip | 2:48 | the shutter: one scene fills the screen, then it is one picture on a strip of film that slides by, every picture on it a shot of this intro, running |
| 15 | the spiral | 3:00 | the strip wound up, all of it at once |
| 16 | the hole | 3:08 | the middle grows heavy, light bends round it, the strip is wrung into its disc, faster the nearer it lies, through every colour until it is white; then it takes everything |
| 17 | the name | 3:18 | it lets go, and what it let go of is a word. Vines climb the letters |
| 18 | the growth | 3:26 | straight up with them: they twist into a trunk, and at the end of every branch stands what one class of `shots/growth.jai` builds, and over it the name of something the language has: for hot reload the flower is edited while it blooms, for rollback the orbits run back; through the canopy, through the edge of the air, and out among the stars |
| 19 | exit() | 3:42 | the console again, afloat. One more line is typed, and the picture is switched off the way a tube is |

The last line is code as well: `exit()` is the function of `film/show.jai` that stops the music and puts the terminal back,
and it is what runs when the intro is over.

## The terminal

Every cell is a character with a foreground and a background colour, and there is nothing else: six pixels a cell with the
Unicode sextants. The intro chooses for the terminal it is in:

- half blocks instead of sextants where the terminal's letters are known not to have them: the old Windows console window,
  macOS Terminal, xterm and the Linux console;
- 24-bit colour where the terminal says it has it (`COLORTERM`) and on Windows, and 256 colours elsewhere, each colour
  of the picture a mix of sixteen of them that has its light.

`pix` and `color`, below, overrule it. The picture is the largest that fits, up to the area of 132x44 cells, in the
middle of the terminal; it follows the terminal when its size changes. While
the first shot types, the script draws the two heaviest shots a few times unseen; a machine that cannot draw them in time
gets a smaller picture from the next cut on. A shot it falls behind in makes the next one a step smaller, and three seconds
with time for more than forty frames each bring a step back. `f` overrules all that. Without a sound device, or with `music 0`, the intro is silent.

`q` or `esc` quits, `n`, `right` or `space` goes to the next shot, `left` to the one before, a digit to that shot
(`0` is the tenth), `p` pauses. The terminal is put back on the way out.

`f` makes the picture as large as the window allows, with no limit to its area, and keeps it so however long a frame takes;
when the window changes its size, the picture goes along. `f` again gives it back the size the intro had chosen. While it is
on, the stats say `full`. `w` and `h` go before it.

`h` turns the stats in the top left corner off and on: the frames that reached the screen in a second, averaged over half of
one, how many there could be at most (a second divided by what a frame costs, drawn and handed to the terminal), that cost,
`full` if it is, and the shot. The intro keeps to 30 frames a second, or 60 where they are cheap, because an even pace looks best; `u` lifts
that, and draws as many as there is time for. They are there from the start, unless `stats 0` says otherwise, and only
when the intro plays live: no still, no video and no hash has them.

## Modes

Everything after `--` is pairs of a name and a value.

| | |
|---|---|
| `shot 5`, `from 105.6` | start there |
| `loop 1` | begin again at the end |
| `music 0` | silent |
| `stats 0` | start without the stats |
| `uncapped 1` | start without the pace of 30 or 60 frames a second |
| `sync 40` | how many milliseconds later than the clock the picture is shown, to meet the sound |
| `pix sext`, `quad` or `half` | what a cell is made of |
| `color 24` or `256` | what a colour is |
| `most 180` | allow a picture of up to 180x60 cells; `w` and `h` set the size outright, in every mode |
| `frames 600`, with `from` and `every` | headless: draws that many frames and prints the hash of all their text |
| `bench 40` | what each shot costs, over that many of its frames |
| `still 63.5 dump out` | one frame as text, in `out.txt` |
| `video DIR` | every frame as text, and `song.wav` |
| `wav song.wav` | the soundtrack |

`frames 48 every 137` crosses all of it; its hash is the same on both backends and with any number of threads. The walls of
the first shots are papered with these sources, so it changes with them.

## The music

The script plays it too. `sound/score.jai` is the score, 9,000 notes; `sound/synth.jai` is the orchestra: struck strings,
bells, sustained voices, breath and glides, in one hall. The score asks the intro when its keys go down and its files are
saved. The song takes a few seconds to make the first time, while the prompt says `LOADING`, and is kept in the application cache
folder afterwards. In a browser that takes half a minute, so the site has the song made
(`docs/site_tools/build_play.py --runner`), and the page streams it.

## How it is made

`film/` is the machine: `screen.jai` turns light into text, `film.jai` puts the shots on the music's clock, `live.jai`
reloads the two lines, `show.jai` plays it. A shot in `shots/` is a function of its own time and of nothing before it,
so any frame can be asked for alone and at any size: that is how the keys jump, and how the strip plays the intro inside
the intro. Pictures are painted in linear light, a strip of cells at a time with `parallel_for`; then a glow spreads from
what is bright, a film curve rolls the highlights off, and each cell keeps the two colours that tell its pixels apart best.
