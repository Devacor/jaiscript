// The Demos page: the game tabs and the sandbox tab, one bar of keys, sound and Stop under whichever shows, and below it what
// the page says about that one
"use strict";

(() => {
	const GAMES = {
		jaiscript_intro: { name: "JaiScript Intro", cols: 160, rows: 45, crop: true, poster: "intro-tree.jpg",
			keys: "space and the arrows change the shot, P pauses, H hides the numbers, F full size, U uncaps the frame rate, Q quits" },
		jaidoom: { name: "JaiDoom", cols: 160, rows: 50, poster: "jaidoom-fight.png",
			keys: "W S move, A D strafe, arrows turn, F fires (not Ctrl: Ctrl+W closes the tab), E or space uses, shift runs, 1 to 5 weapons, tab map, esc menu" },
		gloom: { name: "GLOOM", cols: 120, rows: 45, poster: "gloom-fight.png",
			keys: "W S move, A D strafe, arrows turn, space fires, E uses, shift runs, 1 2 3 weapons, M map, esc quits" },
		grubwell: { name: "GRUBWELL", cols: 135, rows: 40, poster: "grubwell-fight.png",
			keys: "W S step, A D turn, Q E sidestep, Z skill, G pick up, I pack, tab descends, ? all keys, esc pauses" },
		rollback_duel: { name: "Rollback Duel", cols: 132, rows: 45, poster: "rollback-duel.png",
			keys: "A D move, W jump, S guard, J jab, K kick, space pauses, hold [ to rewind, ] steps, R late input, enter new round, Q quits" },
		gatorquest: { name: "Gator Quest", cols: 150, rows: 44, poster: "gatorquest-town.png",
			keys: "arrows or WASD move, bump to fight or talk, space uses, F target, G grab, 1 to 9 spells, I pack, M map, ? help, esc menu" },
		old_reel: { name: "Old Reel", cols: 100, rows: 40, poster: "old-reel-chrome.png", keys: "N and P change the scene, H shows the numbers, esc quits" },
	};
	// What a touch screen shows under the game: the pad's keys (up, down, left, right) and the buttons
	const ARROWS = ["ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight"];
	const TOUCH = {
		jaiscript_intro: { buttons: { "◀": "ArrowLeft", "▶": "ArrowRight", Pause: "p", Numbers: "h" } },
		jaidoom: { pad: ARROWS, buttons: { Fire: "f", Use: " ", Run: "r", Map: "Tab", Enter: "Enter", Menu: "Escape", 1: "1", 2: "2", 3: "3", 4: "4", 5: "5" } },
		rollback_duel: { pad: ["w", "s", "a", "d"], buttons: { Jab: "j", Kick: "k", Rewind: "[", Pause: " ", "New round": "Enter" } },
		gloom: { pad: ["w", "s", "ArrowLeft", "ArrowRight"], buttons: { Fire: " ", Use: "e", Map: "m", 1: "1", 2: "2", 3: "3", Quit: "Escape" } },
		grubwell: { pad: ["w", "s", "a", "d"], buttons: { Skill: "z", "Pick up": "g", Pack: "i", Down: "Tab", "◀": "q", "▶": "e", Enter: "Enter", Menu: "Escape" } },
		gatorquest: { pad: ARROWS, buttons: { Use: " ", Target: "f", Grab: "g", Heal: "h", Pack: "i", Enter: "Enter", Menu: "Escape", 1: "1", 2: "2", 3: "3", 4: "4", 5: "5" } },
		old_reel: { buttons: { "◀": "p", "▶": "n", Numbers: "h", Quit: "Escape" } },
	};
	const TABS = ["sandbox", ...Object.keys(GAMES)];
	const FIRST = "jaiscript_intro";
	const sandboxPanel = document.getElementById("sandbox");
	const gamePanel = document.getElementById("game");
	const term = document.getElementById("play-term");
	const cover = document.getElementById("play-cover");
	const run = document.getElementById("play-run");
	const stop = document.getElementById("play-stop");
	const keys = document.getElementById("play-keys");
	const touch = document.getElementById("play-touch");
	const note = document.getElementById("play-note");
	const status = document.getElementById("play-status");
	const showStatus = (text) => { status.textContent = text; };
	let tab = "";
	let session = null;

	// #gloom and the description's own #about-gloom name one tab
	const tabOf = (hash) => {
		const id = hash.replace(/^#(about-)?/, "");
		return TABS.includes(id) ? id : null;
	};

	function showCover(text) {
		run.textContent = "Play " + GAMES[tab].name;
		note.textContent = text || "";
		cover.hidden = false;
	}

	function stopAll() {
		JaiSandbox.stop("stopped");
		if (session) { session.stop(); session = null; }
	}

	// One finger may roll over the pad: the keys held are those of the direction it lies in
	function touchPad(keysOfPad) {
		const pad = document.createElement("div");
		pad.className = "touch-pad";
		let held = [];
		const hold = (wanted) => {
			for (const key of held) { if (!wanted.includes(key)) { session.press(key, false); } }
			for (const key of wanted) { if (!held.includes(key)) { session.press(key, true); } }
			held = wanted;
		};
		const follow = (event) => {
			const box = pad.getBoundingClientRect();
			const x = (event.clientX - box.left) / box.width - 0.5;
			const y = (event.clientY - box.top) / box.height - 0.5;
			const far = Math.max(0.1, Math.hypot(x, y) * 0.45);
			hold([y < -far && keysOfPad[0], y > far && keysOfPad[1], x < -far && keysOfPad[2], x > far && keysOfPad[3]].filter(Boolean));
		};
		pad.addEventListener("pointerdown", (event) => { pad.setPointerCapture(event.pointerId); follow(event); });
		pad.addEventListener("pointermove", (event) => { if (pad.hasPointerCapture(event.pointerId)) { follow(event); } });
		pad.addEventListener("lostpointercapture", () => hold([]));
		return pad;
	}

	function touchButton(label, key) {
		const button = document.createElement("button");
		button.type = "button";
		button.className = "btn";
		button.textContent = label;
		button.addEventListener("pointerdown", (event) => { button.setPointerCapture(event.pointerId); session.press(key, true); });
		button.addEventListener("lostpointercapture", () => session.press(key, false));
		return button;
	}

	function showTouch({ pad, buttons }) {
		const box = document.createElement("div");
		box.className = "touch-buttons";
		const numbers = document.createElement("div");
		numbers.className = "touch-numbers";
		for (const [label, key] of Object.entries(buttons)) { (/^\d/.test(label) ? numbers : box).append(touchButton(label, key)); }
		box.append(numbers);
		touch.replaceChildren(...(pad ? [touchPad(pad)] : []), box);
	}

	function pick(id, remember) {
		stopAll();
		tab = id;
		for (const button of document.querySelectorAll(".play-pick")) {
			button.setAttribute("aria-pressed", button.dataset.game === id ? "true" : "false");
		}
		for (const about of document.querySelectorAll(".demo-about")) { about.hidden = about.dataset.about !== id; }
		if (remember) { history.replaceState(null, "", "#" + id); }
		sandboxPanel.hidden = id !== "sandbox";
		gamePanel.hidden = id === "sandbox";
		if (id === "sandbox") {
			keys.textContent = JaiSandbox.keys;
			JaiSandbox.open(showStatus);
			return;
		}
		keys.textContent = GAMES[id].keys;
		cover.style.setProperty("--poster", 'url("' + new URL("img/" + GAMES[id].poster, location.href) + '")');
		showTouch(TOUCH[id]);
		term.replaceChildren();
		session = new JaiPlay.Session(term, {
			cols: GAMES[id].cols, rows: GAMES[id].rows, canvas: true, crop: GAMES[id].crop,
			onStatus: showStatus,
			onExit: (code) => showCover(code === 0 ? "" : "The game ended with exit code " + code + "."),
		});
		showCover();
	}

	for (const button of document.querySelectorAll(".play-pick")) {
		button.addEventListener("click", () => pick(button.dataset.game, true));
	}
	touch.addEventListener("contextmenu", (event) => event.preventDefault());
	run.addEventListener("click", () => {
		cover.hidden = true;
		session.start({ game: "games/" + tab + ".json" });
		term.scrollIntoView({ block: "center", behavior: "smooth" });
	});
	stop.addEventListener("click", () => {
		if (tab === "sandbox") {
			JaiSandbox.stop("stopped");
			return;
		}
		session.stop();
		showCover("Stopped.");
	});
	window.addEventListener("hashchange", () => {
		const id = tabOf(location.hash);
		if (id && id !== tab) { pick(id, false); }
	});
	JaiAudio.controls(document.getElementById("play-audio"));
	pick(tabOf(location.hash) || FIRST, false);
	if (location.hash.startsWith("#about-")) { document.querySelector(location.hash)?.scrollIntoView(); }
})();
