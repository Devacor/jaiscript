// The Demos page's sandbox tab: a program beside the picture it draws, both alive.
// A program that declares bool frame() runs live: sandbox/live.jai calls it frame after frame on a canvas, the editor's
// text is saved as the file it reloads, and its news (a reload that landed, a mistake) comes back as the window title.
// Any other program prints into a scrolling terminal in the picture's place.
"use strict";

const JaiSandbox = (() => {
	const BUDGET_SECONDS = 20;
	const SAMPLES = [
		{ id: "silk", name: "Silk: folded light", file: "sandbox/silk.jai" },
		{ id: "lava", name: "Lava: classes that boil and melt together", file: "sandbox/lava.jai" },
		{ id: "flight", name: "Dawn flight: steer with the arrow keys", file: "sandbox/flight.jai" },
		{ id: "stardust", name: "Stardust: thousands of sparks on every core", file: "sandbox/stardust.jai" },
		{ id: "gator", name: "Gator and Cake: the old front page", file: "sandbox/gator.jai" },
		{ id: "cakewalk", name: "Cakewalk: a whole game", file: "sandbox/cakewalk.jai" },
		{ id: "hello", name: "Hello", source: "// Edit me, then press Run (or Ctrl+Enter)\nstring greet(string name) {\n\treturn `Hello, ${name}!`;\n}\n\narray<string> names = [\"gator\", \"cake\", \"world\"];\nfor (auto name : names) {\n\tprint(greet(name));\n}\nprint(`${names.size()} greetings, all checked before anything ran`);\n" },
		{ id: "values", name: "Copies and references", source: "// Assignment copies, as in C++: a T& or a shared_ptr<T> shares\nclass Gator {\n\tstring name;\n\tint cakes = 0;\n\tstring to_string() { return `${name} has ${cakes}`; }\n}\n\nGator a = Gator(\"Al\", 1);\nGator b = a;            // a copy\nb.cakes = 10;\nprint(`a: ${a}, b: ${b}`);\n\nGator& alias = a;       // a reference\nalias.cakes = 20;\nprint(`a: ${a}, after writing through the reference`);\n\nshared_ptr<Gator> shared = make_shared<Gator>(\"Sue\", 3);\nshared_ptr<Gator> same = shared;\nsame.cakes = 30;\nprint(`shared: ${shared}, one object behind two handles`);\n" },
		{ id: "coroutines", name: "Coroutines", source: "// A coroutine yields values one at a time and keeps its place between them\ncoroutine int countdown(int from) {\n\tfor (int i = from; i > 0; --i) {\n\t\tyield i;\n\t}\n}\n\nfor (auto n : countdown(5)) {\n\tprint(\"{}...\", n);\n\tsleep(0.3);\n}\nprint(\"liftoff\");\n" },
		{ id: "strict", name: "The strict checker", source: "// The checker reads the whole program before anything runs:\n// this one never prints, because line 6 cannot work\nprint(\"you will not see this\");\n\nint count = 3;\nstring label = count;   // int is not a string\nprint(label);\n" },
	];
	const editor = document.getElementById("sandbox-editor");
	const paint = document.getElementById("sandbox-paint");
	const wrong = document.getElementById("sandbox-wrong");
	const news = document.getElementById("sandbox-news");
	const hint = document.getElementById("sandbox-hint");
	const picker = document.getElementById("sandbox-sample");
	const panel = document.getElementById("sandbox");
	const views = { picture: document.getElementById("sandbox-picture"), text: document.getElementById("sandbox-term") };
	const stage = views.picture.parentElement;
	const sessions = {};
	const launcher = JaiPlay.load("sandbox/live.jai").then((reply) => reply.ok ? reply.text() : "print(\"sandbox/live.jai did not load\");\n");
	const declaresFrame = (text) => /\bbool\s+frame\s*\(\s*\)/.test(text);
	let session = null;
	let pendingEdit = 0;
	let onStatus = () => {};

	for (const sample of SAMPLES) { picker.add(new Option(sample.name, sample.id)); }

	function say(text, line) {
		news.textContent = text;
		news.classList.toggle("sandbox-mistake", line !== undefined);
		wrong.hidden = !line;
		wrong.style.setProperty("--line", line || 1);
	}
	// live.jai's titles: "reloaded in 3.1 ms at frame 90, ...", or a mistake, whose listing starts with file:line:column
	function hear(title) {
		const mistake = title.match(/:(\d+):\d+: error: (.*)/);
		if (mistake) { say("line " + mistake[1] + ": " + mistake[2], mistake[1]); return; }
		const landed = /^reloaded in/.test(title);
		say(title, landed ? undefined : 0);
		if (landed) { stage.animate([{ boxShadow: "0 0 0 3px var(--accent)" }, { boxShadow: "0 0 0 3px transparent" }], 600); }
	}

	// The highlighted text under the editor's own, which is transparent; it also gives the editor its size
	function show() {
		if (window.JaiDocs) { paint.innerHTML = window.JaiDocs.highlight(editor.value) + "\n"; }
		hint.textContent = declaresFrame(editor.value) ? "drag a number, or type over it" : "Ctrl+Enter runs it";
	}
	async function load(id) {
		const sample = SAMPLES.find((s) => s.id === id);
		if (sample.source === undefined) {
			const reply = await JaiPlay.load(sample.file).catch(() => null);
			sample.source = reply && reply.ok ? await reply.text() : "// " + sample.file + " did not load\n";
		}
		if (picker.value !== id) { return; }
		editor.value = sample.source;
		editor.setSelectionRange(0, 0);
		editor.parentElement.scrollTop = 0;
		show();
	}

	// xterm.js measures its cells when it opens, so each view opens the first time it shows
	function view(kind) {
		for (const name in views) { views[name].hidden = name !== kind; }
		sessions[kind] ??= new JaiPlay.Session(views[kind], {
			...(kind === "picture" ? { cols: 120, rows: 45, canvas: true, crop: true, onTitle: hear, onPicture: () => say("") }
				: { cols: 60, rows: 20, scrollback: 2000, fitHeight: false }),
			onStatus: (text) => onStatus(text),
			onExit: (code) => say(code === 0 ? "finished" : "exit code " + code),
		});
		return sessions[kind];
	}
	// Starts the editor's program, in place of the one that is running
	async function start(attended) {
		const text = editor.value;
		const live = declaresFrame(text);
		if (session) { session.stop(); }
		session = view(live ? "picture" : "text");
		say("starting");
		session.start({ source: live ? await launcher : text, live: live ? text : undefined, budget: BUDGET_SECONDS, attended });
	}
	function open(a_onStatus) {
		onStatus = a_onStatus;
		firstSample.then(() => { if (!panel.hidden) { start(false); } });
	}
	function stop(reason) {
		if (!session || !session.running) { return; }
		session.stop();
		say(reason);
	}

	function save() { if (session && session.running) { session.edit(editor.value); } }
	picker.addEventListener("change", () => load(picker.value).then(() => start(false)));
	document.getElementById("sandbox-run").addEventListener("click", () => start(true));
	editor.addEventListener("input", () => {
		show();
		clearTimeout(pendingEdit);
		pendingEdit = setTimeout(save, held ? 0 : 250);
	});
	// execCommand, so that Undo takes back a Tab and a drag as it does typing
	const type = (text) => document.execCommand("insertText", false, text);
	editor.addEventListener("keydown", (event) => {
		if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
			event.preventDefault();
			start(true);
		} else if (event.key === "Tab" && !event.shiftKey) {
			event.preventDefault();
			type("\t");
		}
	});

	// A number is a handle: dragging it sideways types its new value over the old one, a whole drag as one Undo
	let held = null;
	function numberAt({ clientX, clientY }) {
		const span = document.elementsFromPoint(clientX, clientY).find((e) => e.className === "tk-num" && paint.contains(e));
		if (!span || !/^\d+(\.\d+)?$/.test(span.textContent)) { return null; }
		const range = document.createRange();
		range.selectNodeContents(paint);
		range.setEndBefore(span);
		const before = range.toString();
		const sign = /(?:[=(,[{?:<>]|return)\s*-$/.test(before) ? "-" : "";
		const text = sign + span.textContent;
		const size = Math.abs(Number(text));
		const digits = text.includes(".") ? Math.max(1, 2 - Math.ceil(Math.log10(size || 1))) : 0;
		const box = span.getBoundingClientRect();
		return { all: editor.value, start: before.length - sign.length, text, digits, x: clientX,
			letter: Math.round((clientX - box.left) / box.width * span.textContent.length) + sign.length,
			step: digits ? (size || 1) / 200 : Math.max(size / 200, 1 / 24),
			least: sign || /(?:[=(,[{?:<>]|return)\s*$/.test(before) ? -Infinity : 0 };
	}
	editor.addEventListener("pointerdown", (event) => {
		held = event.button === 0 ? numberAt(event) : null;
		if (held) { editor.setPointerCapture(event.pointerId); }
	});
	editor.addEventListener("mousedown", (event) => {
		if (event.detail > 1) { held = null; }
		if (held) { event.preventDefault(); }
	});
	editor.addEventListener("touchstart", (event) => { if (numberAt(event.touches[0])) { event.preventDefault(); } }, { passive: false });
	editor.addEventListener("pointermove", (event) => {
		if (!held) { editor.style.cursor = numberAt(event) ? "ew-resize" : ""; return; }
		const value = Math.max(held.least, Number(held.text) + (event.clientX - held.x) * held.step);
		const text = (Number(value.toFixed(held.digits)) + 0).toFixed(held.digits);
		if (text === (held.typed || held.text)) { return; }
		editor.focus({ preventScroll: true });
		if (held.typed) { document.execCommand("undo"); }
		if (editor.value !== held.all) { editor.value = held.all; }
		editor.setSelectionRange(held.start, held.start + held.text.length);
		type(text);
		held.typed = text;
	});
	editor.addEventListener("pointerup", () => {
		if (held && !held.typed) {
			editor.focus({ preventScroll: true });
			editor.setSelectionRange(held.start + held.letter, held.start + held.letter);
		}
		held = null;
	});
	editor.addEventListener("pointercancel", () => { held = null; });

	window.addEventListener("DOMContentLoaded", show);
	const firstSample = load(SAMPLES[0].id);
	return { open, stop, keys: "Ctrl+Enter starts the program over; click the picture and it takes your keys" };
})();
