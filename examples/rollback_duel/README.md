# Rollback Duel

Jai, a jackodile, against Devacor, a spectacular dragon: a deterministic fighting game written entirely in JaiScript that
checkpoints its own state with `snapshot()` every frame and winds it back with `rollback()`.

- `scripts/duel.jai` is the whole game: its state (`p1`, `p2`, `sparks`, `frame_num`, `round_winner`) lives in program
  globals, 20 frames a second.
- `rollback_duel.jai` is the replay: the ring of the last 300 checkpoints (`array<snapshot_scope>`), the recorded inputs and
  the keys live as function locals inside `run_duel()`, so rolling back a scope rewinds only the game world and leaves the
  replay intact.
- `scripts/view.jai` draws a frame of the game up to 60 times a second: the arena (`arena.jai`), the two fighters
  (`fighters.jai`) and the pixels under them (`canvas.jai`). What it shows follows from the game's state, so winding the
  state back plays the picture backwards.

A round stops by itself when the loser lies still. The ring stops with it, so the fight before the last blow is there to be
wound back and changed.

## Run it

From the JaiScript source root, after building `jaiscript_runner`:

```bash
build/bin/jaiscript examples/rollback_duel/rollback_duel.jai
```

It wants a terminal with 24-bit color and a font with sextants (Windows Terminal has both), 72x28 cells or more; it fills up
to 132x44.

Headless rollback determinism check (runs a full match to KO with four 6-frame misprediction rollbacks and compares the whole serialized world state via `to_json()` against a clean run):

```bash
build/bin/jaiscript examples/rollback_duel/rollback_duel.jai -- --smoke
```

## Controls

- `A` / `D`: move left / right
- `W`: jump
- `S`: guard
- `J`: jab
- `K`: kick
- `Space`: pause / play on from here
- `[`: rewind 1 frame via `snapshot_scope.rollback()`; hold it to keep going
- `]`: step forward 1 frame with a fresh `snapshot()` checkpoint
- `R`: an input of Devacor's that arrives 6 frames late: roll back and resimulate
- `Enter`: a new round
- `Q` / `Esc`: quit
