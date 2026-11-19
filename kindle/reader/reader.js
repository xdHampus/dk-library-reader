"use strict";

const el = id => document.getElementById(id);
const panel = el("panel");
const chapters = [];
const buttons = ["back", "contents", "settings", "previous", "next", "dismiss", "smaller", "larger"];
let book;
let rendition;
let labels;
let fontSize = 100;
let moving = false;
let currentHref = "";

function setLabel(id) {
    el(id).setAttribute("aria-label", labels[id]);
    el(id).title = labels[id];
}

function pathOf(reference) {
    return (reference || "").split("#")[0];
}

function markChapter() {
    const active = chapters.find(chapter => pathOf(chapter.href) === currentHref);
    for (const { button } of chapters) {
        if (active && button === active.button) button.setAttribute("aria-current", "location");
        else button.removeAttribute("aria-current");
    }
}

function addChapters(items, depth = 0) {
    for (const item of items) {
        const button = document.createElement("button");
        button.type = "button";
        button.textContent = item.label.trim();
        button.style.setProperty("--indent", `${Math.min(depth, 4)}rem`);
        button.onclick = () => {
            panel.close();
            move(() => rendition.display(item.href));
        };
        el("chapter-list").append(button);
        chapters.push({ href: item.href, button });
        if (item.subitems) addChapters(item.subitems, depth + 1);
    }
}

function showPanel(contents) {
    el("panel-title").textContent = contents ? labels.contents : labels.settings;
    el("chapter-list").hidden = !contents;
    el("options").hidden = contents;
    panel.showModal();
}

async function move(action) {
    if (moving) return;
    moving = true;
    try {
        await action();
        el("message").textContent = "";
    } catch {
        el("message").textContent = labels.error;
    } finally {
        moving = false;
    }
}

function turn(direction) {
    return move(() => direction < 0 ? rendition.prev() : rendition.next());
}

function onKey(event) {
    if (panel.open || event.altKey || event.ctrlKey || event.metaKey ||
        /^(INPUT|SELECT|BUTTON|TEXTAREA)$/.test(event.target.tagName)) return;
    if (event.key === "ArrowLeft" || event.key === "PageUp") turn(-1);
    else if (event.key === "ArrowRight" || event.key === "PageDown") turn(1);
    else return;
    event.preventDefault();
}

function changeFont(delta) {
    fontSize = Math.max(75, Math.min(180, fontSize + delta));
    rendition.themes.fontSize(`${fontSize}%`);
    el("font-size").value = `${fontSize}%`;
    el("smaller").disabled = fontSize <= 75;
    el("larger").disabled = fontSize >= 180;
}

async function saveOffline() {
    const save = el("save");
    save.disabled = true;
    el("save-status").textContent = labels.saving;
    try {
        const response = await fetch("/save", { method: "POST", cache: "no-store" });
        if (!response.ok) throw new Error();
        el("save-status").textContent = labels.saved;
    } catch {
        el("save-status").textContent = labels.saveError;
        save.disabled = false;
    }
}

function closeReader() {
    window.location.href = "/close";
}

el("back").onclick = closeReader;
el("dismiss").onclick = () => panel.close();

(async () => {
    const response = await fetch("/session", { cache: "no-store" });
    if (!response.ok) throw new Error();
    const session = await response.json();
    labels = session.labels;
    document.documentElement.lang = labels.lang;
    el("message").textContent = labels.loading;
    el("title").textContent = session.title;
    for (const id of buttons) setLabel(id);
    el("font-label").textContent = labels.font;
    el("font-size").value = "100%";
    el("save").hidden = !session.canSave;
    el("save").textContent = labels.save;
    el("save").onclick = saveOffline;
    el("contents").onclick = () => showPanel(true);
    el("settings").onclick = () => showPanel(false);
    el("previous").onclick = () => turn(-1);
    el("next").onclick = () => turn(1);
    el("smaller").onclick = () => changeFont(-10);
    el("larger").onclick = () => changeFont(10);
    document.addEventListener("keydown", event => {
        if (event.key === "Escape" && !panel.open) closeReader();
        else if (rendition) onKey(event);
    });

    book = ePub(new URL(session.package, location.href).href, { openAs: "opf", replacements: "none" });
    rendition = book.renderTo("reader", {
        width: "100%", height: "100%", spread: "none", flow: "paginated", allowScriptedContent: false
    });
    rendition.themes.default({ body: { "background-color": "#fff" } });
    rendition.on("keydown", onKey);
    rendition.on("click", (event, contents) => {
        if (event.defaultPrevented || event.target.closest?.("a, button, input") ||
            contents.window.getSelection()?.toString()) return;
        const width = contents.window.innerWidth;
        if (event.clientX < width * .19 && !el("previous").disabled) turn(-1);
        else if (event.clientX > width * .81 && !el("next").disabled) turn(1);
    });
    rendition.on("relocated", location => {
        currentHref = pathOf(location.start.href);
        const { page, total } = location.start.displayed;
        el("position").textContent = labels.page.replace("%1", page).replace("%2", total);
        el("previous").disabled = location.atStart === true;
        el("next").disabled = location.atEnd === true;
        markChapter();
    });
    await rendition.display();
    el("message").textContent = "";
    el("settings").disabled = false;
    await fetch("/ready", { method: "POST", cache: "no-store" });
    const navigation = await book.loaded.navigation;
    addChapters(navigation.toc);
    markChapter();
    el("contents").disabled = chapters.length === 0;
})().catch(() => {
    el("message").textContent = labels ? labels.error : "Could not open the e-book.";
});
