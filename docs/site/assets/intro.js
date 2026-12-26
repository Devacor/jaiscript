/* JaiScript Intro on the front page: the script runs in this page (play/play-host.js), and its video is the other tab. A
   machine whose pictures come at ten a second or fewer for five seconds is offered the video. */
"use strict";
(function () {
  var element = function (id) { return document.getElementById(id); };
  var hero = document.querySelector(".hero");
  var tabs = [element("intro-tab-live"), element("intro-tab-video")];
  var live = element("intro-live"), video = element("intro-video"), recording = element("intro-recording");
  var stage = live.querySelector(".play-stage"), picture = live.querySelector("img");
  var play = element("intro-play"), slow = element("intro-slow"), tools = element("intro-tools"), more = element("intro-more"), size = element("intro-size"), says = element("intro-says");
  var idle = says.textContent;
  var session = null;

  function setPlaying(on) {
    stage.hidden = tools.hidden = !on;
    play.hidden = on;
    more.hidden = on;
    live.classList.toggle("starting", on);
    slow.hidden = true;
  }

  function stop(text) {
    if (session) session.stop();
    setPlaying(false);
    says.textContent = text || idle;
  }

  function start() {
    setPlaying(true);
    says.textContent = "Arrows change the shot, P pauses, H hides the numbers, Q quits";
    if (!session) {
      session = new JaiPlay.Session(element("intro-term"), {
        cols: 160, rows: 45, canvas: true, crop: true,
        room: function () { return { width: live.clientWidth, height: live.clientHeight }; },
        onPicture: function () { live.classList.remove("starting"); },
        onSlow: function () { slow.hidden = false; },
        onExit: function (code) { stop(code === 0 ? "" : "The demo ended early here. The video shows all of it."); }
      });
      JaiAudio.controls(element("intro-audio"));
    }
    session.fit();
    session.start({ game: "games/jaiscript_intro.json" });
  }

  function setExpanded(on) {
    hero.classList.toggle("expanded", on);
    size.setAttribute("aria-expanded", on ? "true" : "false");
    size.textContent = on ? "Shrink" : "Expand";
    if (session) session.fit();
    element("intro").scrollIntoView({ block: "nearest" });
    if (!stage.hidden) element("intro-term").focus({ preventScroll: true });
  }

  // the video starts by itself where a press of a button asked for it
  function show(tab, asked) {
    tabs.forEach(function (each) {
      each.setAttribute("aria-selected", each === tab ? "true" : "false");
      each.tabIndex = each === tab ? 0 : -1;
    });
    var isVideo = tab === tabs[1];
    if (isVideo) stop(); else recording.pause();
    live.hidden = isVideo;
    video.hidden = !isVideo;
    if (isVideo && asked) recording.play().catch(function () {});
  }

  tabs.forEach(function (tab, i) {
    tab.addEventListener("click", function () { show(tab, true); });
    tab.addEventListener("keydown", function (event) {
      if (event.key !== "ArrowLeft" && event.key !== "ArrowRight") return;
      event.preventDefault();
      show(tabs[1 - i], false);
      tabs[1 - i].focus();
    });
  });
  play.addEventListener("click", start);
  // on the way to the button the download begins
  play.addEventListener("pointerenter", function () { JaiPlay.load("engine/jaiscript_web_worker.wasm").catch(function () {}); }, { once: true });
  picture.addEventListener("click", start);
  element("intro-stop").addEventListener("click", function () { stop(); });
  size.addEventListener("click", function () { setExpanded(size.getAttribute("aria-expanded") !== "true"); });
  // Escape would end the script: while the demo is expanded, it shrinks it
  element("intro").addEventListener("keydown", function (event) {
    if (event.key !== "Escape" || size.getAttribute("aria-expanded") !== "true") return;
    event.preventDefault();
    event.stopPropagation();
    setExpanded(false);
  }, true);
  element("intro-stay").addEventListener("click", function () { slow.hidden = true; element("intro-term").focus(); });
  element("intro-to-video").addEventListener("click", function () { show(tabs[1], true); });
}());
