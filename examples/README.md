# Examples

Every example runs from the JaiScript source root. Build the runner once:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target jaiscript_runner
```

Then each game is one command (on Windows the runner is `build\bin\jaiscript.exe`, and dragging the file onto it does the same):

| example | what it is | run it |
|---|---|---|
| [jaiscript_intro](jaiscript_intro/README.md) | JaiScript Intro, four minutes of pictures and music in one script | `build/bin/jaiscript examples/jaiscript_intro/jaiscript_intro.jai` |
| [crawler](crawler/README.md) | GRUBWELL, a first-person step dungeon crawler | `build/bin/jaiscript examples/crawler/scripts/crawler.jai` |
| [gloom](gloom/README.md) | GLOOM, a real-time terminal raycast shooter | `build/bin/jaiscript examples/gloom/gloom.jai` |
| [gatorquest](gatorquest/README.md) | Gator Quest, a terminal RPG with netplay | `build/bin/jaiscript examples/gatorquest/scripts/gatorquest.jai` |
| [jaidoom](jaidoom/README.md) | JaiDoom, a DOOM-format engine in script (the first run fetches Freedoom; a fan project, not affiliated with or endorsed by id Software) | `build/bin/jaiscript examples/jaidoom/scripts/jaidoom.jai` |
| [rollback_duel](rollback_duel/README.md) | Rollback Duel, a deterministic fighting game that winds back through its last 300 frames with `snapshot()` | `build/bin/jaiscript examples/rollback_duel/rollback_duel.jai` |
| [old_reel](old_reel/README.md) | Old Reel, twelve demoscene scenes with live reload | `build/bin/jaiscript examples/old_reel/old_reel.jai` |
| [embed_quickstart](embed_quickstart/README.md) | a minimal C++ host: bindings, calls, signals, hot reload | see its README (a C++ build) |

The crawler, Old Reel and GLOOM also have native hosts (`jai_crawler`, `jai_old_reel`, `jai_gloom`), built the
same way and run from `build/bin`. Use a terminal with 24-bit color and UTF-8 (Windows Terminal on Windows), and
play the Release builds.
