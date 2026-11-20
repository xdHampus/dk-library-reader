"use strict";

const el = id => document.getElementById(id);
const panel = el("panel");
const chapters = [];
const buttons = ["back", "contents", "settings", "previous", "next", "dismiss", "smaller", "larger"];
let book;
let rendition;
let labels;
let preferences;
let draftSize;
let saving = false;

const choices = {
    font: ["publisher", "serif", "sans"],
    margins: ["narrow", "normal", "wide"],
    lineSpacing: ["compact", "normal", "relaxed"],
    alignment: ["publisher", "start", "justify"]
};
const marginWidths = {
    narrow: "clamp(.65rem, 3vw, 1.75rem)",
    normal: "clamp(1.2rem, 6vw, 3.25rem)",
    wide: "clamp(1.75rem, 10vw, 5rem)"
};
const lineHeights = { compact: "1.25", normal: "1.5", relaxed: "1.8" };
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
    if (!contents) {
        for (const id of Object.keys(choices)) el(id).value = preferences[id];
        draftSize = preferences.textSize;
        changeSize(0);
        el("settings-error").hidden = true;
    }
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

function changeSize(delta) {
    draftSize = Math.max(75, Math.min(180, draftSize + delta));
    el("font-size").value = `${draftSize}%`;
    el("smaller").disabled = draftSize <= 75;
    el("larger").disabled = draftSize >= 180;
}

function configureSettings() {
    for (const [id, values] of Object.entries(choices)) {
        el(`${id}-label`).textContent = labels[id];
        for (const value of values) {
            const option = document.createElement("option");
            option.value = value;
            option.textContent = labels[value];
            el(id).append(option);
        }
    }
    el("text-size-label").textContent = labels.textSize;
    el("apply").textContent = labels.apply;
    el("options").onsubmit = saveSettings;
    el("smaller").onclick = () => changeSize(-10);
    el("larger").onclick = () => changeSize(10);
}

function applyMargins() {
    el("reader").style.setProperty("--reader-margin", marginWidths[preferences.margins]);
}

function applyTypography(contents) {
    if (book.packaging.metadata.layout === "pre-paginated") return;
    const prose = { "line-height": `${lineHeights[preferences.lineSpacing]} !important` };
    if (preferences.font !== "publisher")
        prose["font-family"] = `${preferences.font === "serif" ? "serif" : "sans-serif"} !important`;
    if (preferences.alignment !== "publisher") prose["text-align"] = `${preferences.alignment} !important`;
    contents.addStylesheetRules({
        html: { "font-size": `${preferences.textSize}% !important` },
        "body, p, li, blockquote, dd": prose
    }, "biblo-defaults");
}

async function saveSettings(event) {
    event.preventDefault();
    if (saving || moving) return;
    saving = true;
    el("apply").disabled = true;
    el("settings-error").hidden = true;
    const updated = { textSize: draftSize };
    for (const id of Object.keys(choices)) updated[id] = el(id).value;
    try {
        const response = await fetch("/preferences", {
            method: "POST", body: JSON.stringify(updated), cache: "no-store"
        });
        if (!response.ok) throw new Error();
        const marginsChanged = updated.margins !== preferences.margins;
        const location = rendition.currentLocation();
        const cfi = location?.start?.cfi;
        preferences = updated;
        panel.close();
        await move(async () => {
            applyMargins();
            if (marginsChanged) {
                // EPUB.js recalculates the page before restoring the anchor.
                rendition.resize(undefined, undefined, cfi);
            } else {
                rendition.clear();
                await rendition.display(cfi || currentHref || undefined);
            }
        });
    } catch {
        el("settings-error").textContent = labels.settingsError;
        el("settings-error").hidden = false;
    } finally {
        saving = false;
        el("apply").disabled = false;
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
    preferences = session.preferences;
    document.documentElement.lang = labels.lang;
    el("message").textContent = labels.loading;
    el("title").textContent = session.title;
    for (const id of buttons) setLabel(id);
    configureSettings();
    applyMargins();
    el("contents").onclick = () => showPanel(true);
    el("settings").onclick = () => showPanel(false);
    el("previous").onclick = () => turn(-1);
    el("next").onclick = () => turn(1);
    document.addEventListener("keydown", event => {
        if (event.key === "Escape" && !panel.open) closeReader();
        else if (rendition) onKey(event);
    });

    book = ePub(new URL(session.package, location.href).href, { openAs: "opf", replacements: "none" });
    rendition = book.renderTo("reader", {
        width: "100%", height: "100%", spread: "none", flow: "paginated", allowScriptedContent: false
    });
    rendition.themes.default({ body: { "background-color": "#fff" } });
    rendition.hooks.content.register(applyTypography);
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
