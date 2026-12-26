/* The performance page: the name of a table's row opens the program's source on both sides in a dialog, with a copy button and
   a download, and with Run where the page's engine can take it. Without this script the name is a link to the source. */
(function () {
  "use strict";
  var SIDES = [["jai", "JaiScript"], ["untyped", "JaiScript with var"], ["lua", "Lua"]];
  var LARGE = 60000;   // characters: a longer source is a download only
  var stops = [];

  var dialog = document.createElement("dialog");
  dialog.className = "perf-source";
  dialog.setAttribute("aria-labelledby", "perf-source-name");
  document.body.appendChild(dialog);
  dialog.addEventListener("click", function (event) { if (event.target === dialog) dialog.close(); });   // the backdrop
  dialog.addEventListener("close", function () {
    stops.forEach(function (stop) { stop(); });
    stops = [];
    dialog.textContent = "";
  });

  function element(name, className, text) {
    var result = document.createElement(name);
    if (className) result.className = className;
    if (text) result.textContent = text;
    return result;
  }

  function download(address) {
    var file = address.split("/").pop().replace(/\.txt$/, "");
    var result = element("a", "", "Download " + file);
    result.href = address;
    result.download = file;
    var paragraph = element("p");
    paragraph.appendChild(result);
    return paragraph;
  }

  function show(panel, side, address) {
    fetch(address).then(function (reply) {
      if (!reply.ok) throw new Error(reply.status);
      return reply.text();
    }).then(function (source) {
      if (source.length <= LARGE) {
        var block = element("div", "codeblock " + (side === "lua" ? "cb-plain" : "cb-jai"));
        var pre = element("pre"), code = element("code", side === "lua" ? "" : "lang-jai");
        if (side === "lua") code.textContent = source;
        else code.innerHTML = window.JaiDocs.highlight(source);
        block.appendChild(element("span", "cb-label", side === "lua" ? "lua" : "jaiscript"));
        pre.appendChild(code);
        block.appendChild(pre);
        panel.appendChild(block);
        window.JaiDocs.gutter(code);
        window.JaiDocs.copyButton(block);
        if (side !== "lua" && window.JaiDocs.runnable) {
          block.setAttribute("data-run", "main.jai");
          stops.push(window.JaiDocs.runnable(block));
        }
      } else {
        panel.appendChild(element("p", "", Math.round(source.length / 1000) + " KB of source, too long to show here."));
      }
      panel.appendChild(download(address));
    }).catch(function () { panel.appendChild(download(address)); });
  }

  function open(link) {
    var sides = SIDES.filter(function (side) { return link.hasAttribute("data-" + side[0]); });
    var close = element("button", "perf-close", "×");
    close.type = "button";
    close.setAttribute("aria-label", "Close");
    close.addEventListener("click", function () { dialog.close(); });
    var title = element("h2", "", link.textContent);
    title.id = "perf-source-name";
    dialog.appendChild(title);
    dialog.appendChild(element("p", "", document.getElementById(link.getAttribute("aria-describedby")).textContent));

    var tabs = element("div", "tabs"), strip = element("div", "tab-list");
    strip.setAttribute("role", "tablist");
    strip.setAttribute("aria-label", "The source in both languages");
    sides.forEach(function (side) {
      var address = link.getAttribute("data-" + side[0]);
      if (/^https:/.test(address)) {   // too many files for a dialog: the folder they are in
        var away = element("a", "", "The " + side[1] + " source on GitHub"), line = element("p");
        away.href = address;
        line.appendChild(away);
        dialog.appendChild(line);
        return;
      }
      var tab = element("button", "", side[1]), panel = element("div", "tab-panel");
      tab.type = "button";
      tab.id = "perf-tab-" + side[0];
      tab.setAttribute("role", "tab");
      tab.setAttribute("aria-controls", "perf-panel-" + side[0]);
      panel.id = "perf-panel-" + side[0];
      panel.tabIndex = 0;
      panel.setAttribute("role", "tabpanel");
      panel.setAttribute("aria-labelledby", tab.id);
      strip.appendChild(tab);
      tabs.appendChild(panel);
      show(panel, side[0], address);
    });
    if (strip.childNodes.length) {
      tabs.insertBefore(strip, tabs.firstChild);
      dialog.appendChild(tabs);
      window.JaiDocs.tabs(tabs);
    }
    dialog.appendChild(close);
    dialog.showModal();
  }

  document.addEventListener("click", function (event) {
    var link = event.target.closest(".perf-name");
    if (!link || event.button || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    open(link);
  });
}());
