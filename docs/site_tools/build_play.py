"""Builds what the site's demos load and git does not track: the engine as WebAssembly (tools/jaiscript_web, built
with Emscripten) and one bundle per example game (its .jai files and arguments as JSON).

    python docs/site_tools/build_play.py [--emsdk DIR] [--site DIR] [--build DIR] [--games-only]
                                         [--runner JAISCRIPT] [--freedoom WAD]

--emsdk defaults to $EMSDK, --site to docs/site, --build to out/build/wasm-site (the threaded worker builds in
<build>-threads). Writes <site>/play/engine/ (the docs' runnable samples load engine/plain/) and <site>/play/games/, then
<site>/play/engine/build.json: the build's id, which the pages put on every address their engine workers load.

--runner makes JaiScript Intro's song with the native runner and ffmpeg (<site>/play/games/jaiscript_intro.m4a), which the page
streams. Without that file the script makes the song in the page before it starts, which takes half a minute.

--freedoom names Freedoom Phase 1's freedoom1.wad, JaiDoom's levels, art and sound, by default the one the game's own
bootstrap fetched into examples/jaidoom/wads. It goes packed into <site>/play/games/ (its license: play/freedoom-license.txt).
"""
import argparse
import glob
import gzip
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys

PACKAGE = pathlib.Path(__file__).resolve().parent.parent.parent

# id: (folder under examples/, entry script relative to it, globs of the files it loads, its args)
GAMES = {
    "gloom": ("gloom", "gloom.jai", ["gloom.jai", "scripts/*.jai"], []),
    "grubwell": ("crawler", "scripts/crawler.jai", ["scripts/*.jai"], []),
    "jaiscript_intro": ("jaiscript_intro", "jaiscript_intro.jai", ["*.jai", "film/*.jai", "shots/*.jai", "sound/*.jai", "world/*.jai"], []),
    "jaidoom": ("jaidoom", "scripts/jaidoom.jai", ["scripts/*.jai"], ["freedoom1.wad"]),
    "rollback_duel": ("rollback_duel", "rollback_duel.jai", ["rollback_duel.jai", "scripts/*.jai"], []),
    "gatorquest": ("gatorquest", "browser.jai", ["browser.jai", "scripts/*.jai"], ["noreload"]),
    "old_reel": ("old_reel", "old_reel.jai", ["old_reel.jai", "scenes/**/*.jai"], []),
}

FREEDOOM_WAD = PACKAGE / "examples" / "jaidoom" / "wads" / "freedoom1.wad"
FREEDOOM_WAD_SHA = "7323bcc168c5a45ff10749b339960e98314740a734c30d4b9f3337001f9e703d"   # 0.13.0, as boot.jai pins it

# The pages' engine workers and everything they load, relative to the site: a change to any of it is another build
BUILD_FILES = ["play/play-worker.js", "assets/sample-worker.js", "play/engine/**/*", "play/games/*", "play/sandbox/*"]


def emscripten_environment(emsdk):
    root = pathlib.Path(emsdk).resolve()
    emscripten = root / "upstream" / "emscripten"
    toolchain = emscripten / "cmake" / "Modules" / "Platform" / "Emscripten.cmake"
    if not toolchain.exists():
        sys.exit("build_play: no Emscripten toolchain under %s (pass --emsdk or set EMSDK)" % root)
    env = dict(os.environ)
    env["EMSDK"] = str(root)
    env["EM_CONFIG"] = str(root / ".emscripten")
    paths = [str(emscripten)] + sorted(glob.glob(str(root / "node" / "*" / "bin")))
    env["PATH"] = os.pathsep.join(paths + [env.get("PATH", "")])
    return env, toolchain


def build_engine(emsdk, build, engine_dir):
    """The worker engine on threads (JAISCRIPT_WASM_THREADS), and in a tree without them the Asyncify fallback and the
    plain worker build the docs' runnable samples load."""
    env, toolchain = emscripten_environment(emsdk)
    threaded = build.with_name(build.name + "-threads")
    for tree, threads, target, folder in [(threaded, "ON", "jaiscript_web_worker", engine_dir),
                                          (build, "OFF", "jaiscript_web", engine_dir),
                                          (build, "OFF", "jaiscript_web_worker", engine_dir / "plain")]:
        configure = ["cmake", "-S", str(PACKAGE), "-B", str(tree), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                     "-DCMAKE_TOOLCHAIN_FILE=%s" % toolchain, "-DJAISCRIPT_WASM_THREADS=%s" % threads]
        for option in ["TESTS", "EXAMPLES", "RUNNER", "SPIDER", "LSP"]:
            configure.append("-DJAISCRIPT_BUILD_%s=OFF" % option)
        configure += ["-DJAISCRIPT_INTERPRETER=OFF", "-DJAISCRIPT_INSTALL=OFF"]
        subprocess.run(configure, check=True, env=env, stdout=subprocess.DEVNULL)
        subprocess.run(["cmake", "--build", str(tree), "--target", target], check=True, env=env)
        folder.mkdir(parents=True, exist_ok=True)
        for suffix in (".js", ".wasm"):
            shutil.copy2(tree / "bin" / (target + suffix), folder / (target + suffix))


def pack_freedoom(wad, games_dir):
    """The name ends in .gzip, not .gz: a server that knows .gz would unpack it on the way."""
    if not wad.exists():
        sys.exit("build_play: no %s: run examples/jaidoom/bootstrap, or name freedoom1.wad with --freedoom" % wad)
    data = wad.read_bytes()
    if hashlib.sha256(data).hexdigest() != FREEDOOM_WAD_SHA:
        sys.exit("build_play: %s is not Freedoom 0.13.0's freedoom1.wad" % wad)
    (games_dir / "freedoom1.wad.gzip").write_bytes(gzip.compress(data, 9, mtime=0))
    return {"wads/freedoom1.wad": "games/freedoom1.wad.gzip"}


def bundle_games(games_dir, freedoom):
    games_dir.mkdir(parents=True, exist_ok=True)
    for game, (folder, entry, patterns, args) in GAMES.items():
        root = PACKAGE / "examples" / folder
        files = {}
        for pattern in patterns:
            for path in sorted(root.glob(pattern)):
                files[path.relative_to(root).as_posix()] = path.read_text(encoding="utf-8")
        song = games_dir / (game + ".m4a")
        if song.exists():
            files["song.txt"] = "games/%s?%s" % (song.name, hashlib.sha256(song.read_bytes()).hexdigest()[:12])
        if entry not in files:
            sys.exit("build_play: %s's entry %s is not in its bundle" % (game, entry))
        bundle = {"entry": entry, "args": args, "files": files}
        if game == "jaidoom":
            bundle["packed"] = pack_freedoom(freedoom, games_dir)
        with (games_dir / (game + ".json")).open("w", encoding="utf-8", newline="\n") as handle:
            json.dump(bundle, handle, separators=(",", ":"))
        print("bundled %s: %d files" % (game, len(files)))


def make_song(runner, games_dir, build):
    games_dir.mkdir(parents=True, exist_ok=True)
    build.mkdir(parents=True, exist_ok=True)
    wav = (build / "jaiscript_intro.wav").resolve()
    subprocess.run([str(pathlib.Path(runner).resolve()), "--no-pause", "jaiscript_intro.jai", "--", "wav", str(wav)],
                   cwd=PACKAGE / "examples" / "jaiscript_intro", check=True)
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(wav), "-c:a", "aac", "-b:a", "160k", "-movflags", "+faststart",
                    str(games_dir / "jaiscript_intro.m4a")], check=True)
    wav.unlink()


def name_build(site):
    """Writes play/engine/build.json: the build's id, a hash of BUILD_FILES. A browser keeps a file by its address, so
    an address that carries the id never pairs one build's cached engine with another build's scripts."""
    named = site / "play" / "engine" / "build.json"
    digest = hashlib.sha256()
    for pattern in BUILD_FILES:
        paths = [path for path in sorted(site.glob(pattern)) if path.is_file() and path != named]
        if not paths:
            sys.exit("build_play: no file matches %s under %s" % (pattern, site))
        for path in paths:
            digest.update(path.relative_to(site).as_posix().encode("utf-8") + b"\0" + path.read_bytes())
    named.parent.mkdir(parents=True, exist_ok=True)
    with named.open("w", encoding="utf-8", newline="\n") as handle:
        json.dump({"id": digest.hexdigest()[:12]}, handle)
    print("build %s" % digest.hexdigest()[:12])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--emsdk", default=os.environ.get("EMSDK"))
    parser.add_argument("--site", default=str(PACKAGE / "docs" / "site"))
    parser.add_argument("--build", default=str(PACKAGE / "out" / "build" / "wasm-site"))
    parser.add_argument("--games-only", action="store_true", help="rebundle the games, keep the engine")
    parser.add_argument("--runner", help="the native jaiscript that makes JaiScript Intro's song")
    parser.add_argument("--freedoom", default=str(FREEDOOM_WAD), help="Freedoom Phase 1's freedoom1.wad")
    args = parser.parse_args()
    play = pathlib.Path(args.site) / "play"
    if not args.games_only:
        if not args.emsdk:
            sys.exit("build_play: pass --emsdk or set EMSDK")
        build_engine(args.emsdk, pathlib.Path(args.build), play / "engine")
    if args.runner:
        make_song(args.runner, play / "games", pathlib.Path(args.build))
    bundle_games(play / "games", pathlib.Path(args.freedoom))
    name_build(pathlib.Path(args.site))
    print("play pages ready under %s" % play)
    return 0


if __name__ == "__main__":
    sys.exit(main())
