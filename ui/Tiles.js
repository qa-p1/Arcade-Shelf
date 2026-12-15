.pragma library

// What a tile says about its item, and how the grid's model follows the
// controller's list. Pure functions, so tests can call them without a window.

// The first line of a snippet that has any text on it, trimmed.
function firstLine(text) {
    const lines = String(text || "").split("\n");
    for (let i = 0; i < lines.length; i++) {
        const line = lines[i].trim();
        if (line.length) return line;
    }
    return "";
}

// Everything after that first line, without the blank lines between. Empty
// for a one-line snippet.
function remainder(text) {
    const lines = String(text || "").split("\n");
    let i = 0;
    while (i < lines.length && !lines[i].trim().length) i++;
    return lines.slice(i + 1).join("\n").replace(/^\s*\n/, "").trim();
}

// "github.com", "/qa-p1/Arcade-Shelf" from a link; mailto and other links
// without a host give their address as the host.
function splitUrl(text) {
    const url = String(text || "").trim();
    const match = /^([a-zA-Z][a-zA-Z0-9+.-]*):(\/\/)?([^/?#]*)([^?#]*)/.exec(url);
    if (!match) return { scheme: "", host: url, path: "" };
    let host = match[3];
    if (match[2]) host = host.replace(/^[^@]*@/, "").replace(/^www\./i, "");
    let path = match[4] || "";
    if (path === "/") path = "";
    try { path = decodeURIComponent(path); } catch (e) { /* keep it encoded */ }
    return { scheme: match[1].toLowerCase(), host: host, path: path };
}

function extension(name) {
    const base = String(name || "");
    const dot = base.lastIndexOf(".");
    if (dot <= 0 || dot === base.length - 1) return "";
    const ext = base.slice(dot + 1);
    return ext.length <= 5 && /^[A-Za-z0-9]+$/.test(ext) ? ext : "";
}

const KIND_NAMES = {
    "svg": "SVG", "csv": "CSV", "json": "JSON", "html": "HTML", "markdown": "Markdown", "ebook": "E-book",
    "subtitle": "Subtitles", "image": "Image", "video": "Video", "audio": "Audio", "pdf": "PDF",
    "document": "Document", "spreadsheet": "Spreadsheet", "presentation": "Presentation", "archive": "Archive",
    "text": "Text", "code": "Code", "font": "Font", "model": "3D model"
};

// The short kind shown before the size: the file's extension where it has a
// plain one ("PNG", "PDF"), else the kind's name.
function kindLabel(item) {
    const type = String(item.type || "");
    if (type === "folder/reference") return "Folder";
    if (type === "text/url") return "Link";
    if (type === "text/rich") return "Rich text";
    if (type.indexOf("text/") === 0) return "Text";
    const ext = extension(item.name || item.path);
    if (ext.length) return ext.toUpperCase();
    return KIND_NAMES[type.replace("file/", "")] || "File";
}

function isUrl(item) { return item.type === "text/url"; }
function isText(item) { return item.type === "text/plain" || item.type === "text/rich"; }

// A name a peer gave a link (its page title), as opposed to the link itself.
function hasOwnName(item) {
    const name = String(item.name || "").trim();
    return name.length > 0 && name !== String(item.text || "").trim() && name !== firstLine(item.text);
}

// The tile's title: a snippet's first line, a link's page title or its site,
// a file's name.
function title(item) {
    if (isText(item)) return hasOwnName(item) ? String(item.name) : (firstLine(item.text) || "Text");
    if (isUrl(item)) {
        if (hasOwnName(item)) return String(item.name);
        const parts = splitUrl(item.text);
        return parts.host || firstLine(item.text) || "Link";
    }
    return String(item.name || item.path || "");
}

// The line under the title: what kind of thing it is and how big, never the
// title's text again. formatSize is the kit's Format.formatSize.
function subtitle(item, formatSize) {
    if (item.available === false) return "Original unavailable";
    const type = String(item.type || "");
    if (type === "folder/reference") return "Folder";
    if (isUrl(item)) {
        const parts = splitUrl(item.text);
        if (hasOwnName(item)) return parts.host.length ? "Link · " + parts.host : "Link";
        return parts.path.length ? "Link · " + parts.path : "Link";
    }
    const size = Number(item.size || 0);
    return kindLabel(item) + " · " + formatSize(size);
}

// The body under a snippet's title: the rest of its text, or the whole line
// when the title had to shorten it. Empty when the title says it all.
function previewText(item, titleTruncated) {
    if (!isText(item)) return "";
    const rest = remainder(item.text);
    if (rest.length) return rest;
    return titleTruncated || hasOwnName(item) ? String(item.text || "").trim() : "";
}

// A link's address without its scheme, for the preview area.
function shortUrl(item) {
    return String(item.text || "").trim().replace(/^[a-zA-Z][a-zA-Z0-9+.-]*:(\/\/)?/, "");
}

// How to turn the grid's keys into the new list with few enough model edits
// to animate: [{ op: "remove", index }, { op: "insert", index, key },
// { op: "move", from, to }], applied in order. null means start over without
// motion (a new collection, a filter, or too many changes at once).
function planSync(oldKeys, newKeys, maxOps) {
    const limit = maxOps === undefined ? 24 : maxOps;
    const ops = [];
    const keys = oldKeys.slice();
    const wanted = {};
    for (let i = 0; i < newKeys.length; i++) {
        if (wanted[newKeys[i]] === true) return null; // duplicate ids: never guess
        wanted[newKeys[i]] = true;
    }
    for (let i = keys.length - 1; i >= 0; i--) {
        if (wanted[keys[i]] !== true) {
            ops.push({ op: "remove", index: i });
            keys.splice(i, 1);
            if (ops.length > limit) return null;
        }
    }
    const present = {};
    for (let i = 0; i < keys.length; i++) present[keys[i]] = true;
    for (let i = 0; i < newKeys.length; i++) {
        const key = newKeys[i];
        if (keys[i] === key) continue;
        if (present[key] !== true) {
            ops.push({ op: "insert", index: i, key: key });
            keys.splice(i, 0, key);
            present[key] = true;
        } else {
            const from = keys.indexOf(key, i + 1);
            if (from < 0) return null;
            ops.push({ op: "move", from: from, to: i });
            keys.splice(from, 1);
            keys.splice(i, 0, key);
        }
        if (ops.length > limit) return null;
    }
    return ops;
}
