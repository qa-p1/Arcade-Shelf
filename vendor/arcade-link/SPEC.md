# Arcade Link specification

**Protocol version 1 (frozen) · manifest schema 1**

Arcade Link is how the seven independent apps (Box, Lens, Look, Wheel,
Clipboard, Find and Shelf) and the optional host, Tools, recognize each other and work together. It is a
protocol and a small library, not a process: there is no broker. Apps find
each other through a file-based registry and talk directly over a local
socket. Nothing has to run except the two apps in a conversation.

Implementations: the Rust crate in `crates/arcade-link` (Box, Lens, Look,
Clipboard's core, Find, Tools) and the Qt module in `qt/` (Wheel and Shelf).
Both implementations share the original and additive v0.3 conformance
vectors. Protocol and manifest schema remain 1.

## 1. Principles

1. **Standalone first.** Every app works exactly as it does alone. Every
   integration is additive and hidden when the peer is missing.
2. **Never show a broken entry.** An entry is shown only if the peer is
   installed, its Link is enabled, the action supports this input and this
   OS, and the manifest reports it `available`.
3. **No idle discovery polling.** Link targets no idle timers or polling and
   at most one thread blocked in `accept`. Whole-app idle cost includes the
   UI toolkit and other features; measure it separately from Link overhead.
4. **Never block a UI thread** on discovery, IPC or launching a peer.
5. **Each app keeps its safety model.** A request arriving over the Link goes
   through the same checks as the app's own UI (Lens's secret guard, Box's
   grants and never-overwrite rule, Clipboard's Private mode and "receiving
   never writes your clipboard", Look's no-execution sandbox, Wheel's "never
   run shell strings").
6. **Delegate to the owner.** If a peer owns a verb, use it when present and
   use your own fallback when not.
7. **Content moves by reference.** Files travel as paths; in-memory content is
   written once to a handoff file. Bulk data never goes inline.
8. **The user confirms persistence and outbound actions** in the owner's UI,
   or the caller marks them ↗ with a payload preview.

## 2. Locations

`ARCADE_HOME`, if set, replaces every root: `$ARCADE_HOME/apps`,
`$ARCADE_HOME/run`, `$ARCADE_HOME/handoff`.

Receipts live beside `apps/`, in `installs/`: Linux
`${XDG_DATA_HOME:-~/.local/share}/arcade/installs/`, macOS
`~/Library/Application Support/Arcade/installs/`, Windows
`%LOCALAPPDATA%\Arcade\installs\`, or `$ARCADE_HOME/installs/`.
Install operations take an explicit environment. `ARCADE_HOME` also isolates
application, launcher, icon and CLI paths; it never adds temporary paths to
the real user Path or a shell profile. XDG overrides are honored on Linux.

| | Registry (manifests) | Runtime (endpoints, sockets) | Handoff |
|---|---|---|---|
| Linux | `${XDG_DATA_HOME:-~/.local/share}/arcade/apps/` | `${XDG_RUNTIME_DIR}/arcade/` (fallback `${XDG_CACHE_HOME:-~/.cache}/arcade/run/`) | `${XDG_CACHE_HOME:-~/.cache}/arcade/handoff/` |
| macOS | `~/Library/Application Support/Arcade/apps/` | `$TMPDIR/arcade/` | `~/Library/Caches/Arcade/handoff/` |
| Windows | `%LOCALAPPDATA%\Arcade\apps\` | `%LOCALAPPDATA%\Arcade\run\` (endpoint files only) | `%LOCALAPPDATA%\Arcade\handoff\` |

The runtime and handoff directories are created with mode 0700 and must be
owned by the current user; an implementation refuses a runtime directory that
is a symlink or belongs to someone else.

**Engines.** Helper programs the apps use but never ship (today only
Tesseract) live beside the registry, in `engines/` under the registry's parent
(`${XDG_DATA_HOME:-~/.local/share}/arcade/engines/`,
`~/Library/Application Support/Arcade/engines/`, `%LOCALAPPDATA%\Arcade\engines\`,
or `$ARCADE_HOME/engines`). Launchers go in `engines/bin/`, which every app
searches after `PATH` and the platform's usual install folders, so a copy one
app downloads serves all of them. A download is per user, pinned and
SHA-256-checked before it runs; the user's own install always wins. The Rust
crate implements this behind the `engines` feature.

## 3. Manifests

One file per app: `<registry>/<arcade-id>.json`. Canonical IDs:
`arcade.box`, `arcade.lens`, `arcade.look`, `arcade.wheel`,
`arcade.clipboard`, `arcade.tools`, `arcade.shelf`, `arcade.find`, `arcade.control`. They are separate from platform bundle
IDs, which never change.

```jsonc
{
  "schema": 1,
  "id": "arcade.look",
  "name": "Arcade Look",
  "version": "0.4.0",
  "link": { "protocol": [1] },
  "executable": "/home/u/Applications/Arcade-Look.AppImage", // $APPIMAGE, never the mount
  "launch": { "background": ["--background"], "invoke": ["--arcade-invoke"] }, // invoke: only with headless actions
  "icon": "/…/arcade.look.png",                              // optional
  "shortcuts": [{ "id": "preview-selection", "accelerator": "Ctrl+Alt+Space" }],
  "settings": { "linkEnabled": true },
  "actions": [ /* Action, below */ ],
  "writtenAt": "2026-10-05T10:00:00Z"
}
```

**Action**

| Field | Type | Default | Meaning |
|---|---|---|---|
| `id` | string | required | `look.preview`, `box:arcade.image.convert#webp` (`#preset` for Box presets) |
| `version` | int | 1 | Bumped on incompatible change; stored by callers (Wheel slots, Box pipelines) |
| `title` | string | required | The verb as the user wants it: "Quick Look", "Compress for sharing" |
| `verb` | string | "" | `preview`, `convert`, `send`, … |
| `accepts` | [type] | [] | Accept patterns (§5.2). Empty: takes no input |
| `produces` | [type] | [] | Output types |
| `effects` | [effect] | [] | §4.3 |
| `interactive` | bool | false | Opens UI; never runs one-shot |
| `privacy` | string | "local" | `local`, `network`, `cloud` |
| `platforms` | [os] | [] | `linux`, `windows`, `macos`; empty means all |
| `available` | bool | true | From cached probes; readers never run probes |
| `reason` | string | — | Why unavailable ("FFmpeg isn't installed") |
| `preset` | string | — | Box: the preset this action runs |
| `featuredFor` | [type] | — | Box: types for which peers show it inline (3–5 per type) |
| `maxBytes` | int | — | Largest accepted input; callers disable the entry above it, with the reason |
| `group` | string | — | Grouping label in long lists |
| `options` | Form | — | Link 1.1: the options form, so any caller can ask for them (below) |
| `surfaces` | [surface] | derived | Link 1.1: where it's offered (below). Empty: derived from `accepts` |
| `rank` | {pattern: 0–100} | — | Link 1.1: how strongly the app suggests it per accepted type; supersedes `featuredFor` |
| `keywords` | [string] | [] | Link 1.1: search words beyond the title ("join", "combine") |
| `job` | string | — | Link 1.1: a shared name for what it does (`image.read-text`), so two apps doing the same job are recognized without a central list |
| `oneClick` | bool | false | Link 1.1: safe to run with the form's defaults straight from a menu (below) |
| `maxItems` | int | — | Link 1.1: most inputs per run; callers disable the entry above it, with the reason |
| `requires` | [string] | [] | Link 1.1: `engine:<name>` or `app:<arcade-id>` it needs; callers offer the install |
| `output` | string | — | Link 1.1: where results go by default: `beside` (next to the input, never overwriting), `downloads`, `ask`, `none` |
| `live` | bool | false | Link 1.1.3: a quick answer on short text (below) |

**Link 1.1 action fields.** Every one is optional, and an app writes only the
ones it uses, so older cards are unchanged. A reader treats a malformed value
(wrong JSON type, a rank above 255) as absent rather than dropping the card.
Apps built on Link 1.0 ignore them.

- *Surfaces*: `file-menu`, `folder-menu`, `browser-image`, `browser-link`,
  `browser-video`, `browser-audio`, `browser-selection`, `browser-page`,
  `browser-pdf`, `browser-download`, `palette`, `screen`. Without a list,
  callers derive one: `folder/reference` → folder menu; `text/url` → browser
  link and page; other `text/*` → selection; `*` → file menu and selection;
  `file/*` patterns → file menu, browser download, and each browser media menu
  whose kind the pattern takes or refines (`file/svg` reaches
  `browser-image`); `screen/*` → screen; always `palette`. Unknown surface
  names are ignored.
- *Live*: an action with `live` answers short text ("5 mi", "12 USD", "2+2")
  in well under 100 ms with a one-line `message` ("5 mi = 8.05 km"), or fails
  when the text isn't for it. A caller may run it while a menu opens, such as
  the browser's menu on selected text, and shows the message as the entry's
  title. Callers run only `live` actions that take `text/plain`, are not
  `interactive` and have no effects, and give up after their own budget
  (the browser extension's is 150 ms).
- *One click*: an action runs from a menu with its form's defaults only when
  it sets `oneClick`, is not `interactive`, and has none of the effects
  `overwrites-files`, `deletes-files`, `uploads-content`, `executes-commands`.
  Otherwise callers show its form or the app's own window first.
- *Rank* for an offered type is the highest `rank` value whose pattern takes
  it, capped at 100; a card without `rank` counts 60 where `featuredFor` takes
  the type, else 0.
- *Options form* (`options`) is Arcade Box's tool form: `{version, input?,
  controls}`. `input` is `{kind: file|files|folder|text|url|none, label,
  minItems?, maxItems?, sortable?}`. Each control is `{key, label, type,
  default?, choices?:[{value,label}], minimum?, maximum?, step?, placeholder?,
  help?, showWhen?:{key, equals | oneOf}, advanced?}` with `type` one of
  `text`, `number`, `select`, `toggle`, `password`, `directory`, `file`,
  `color`. Callers skip controls of unknown types (the app's default applies),
  send only the keys of visible controls, and the app still validates every
  request (§1).

`spec/vectors/actions.json` pins surfaces, one click and rank.

Rules:

- Optional schema-1 additions are `menu` (cached app-specific `MenuItem`
  extras, §4.3), `events` (the `app.event`s the app announces, §4.3:
  `[{id, title, gives?}]`, e.g. `{"id":"text.captured","title":"Lens captures
  text","gives":"text/plain"}`), `logs` (log-directory path), `docs: {version}`
  (bundled user documentation version), and `install` (the receipt method,
  §8.6, or `dev`). They never imply an action or grant permission.
- Tools may publish `settings.trayHost: {enabled, excluded:[arcade-id]}`.
  Missing or disabled means every app owns its icon. Hosting requires a
  running Tools endpoint and its live `tray.host` answer, not just this cache.

- Apps write their manifest on start (off the startup path) and when their
  capabilities change, atomically (temporary file + rename) and only if the
  content changed apart from `writtenAt`.
- With the app's "Connect with other Arcade apps" switch off, the manifest is
  still written (the app shows as installed) with `settings.linkEnabled:
  false` and no actions, and nothing listens.
- Readers ignore unknown fields, ignore files that don't parse, and ignore a
  manifest whose `executable` doesn't exist. Uninstallers and Arcade Tools
  remove the manifest.
- Readers cache manifests by modification time and refresh on a directory
  watch (inotify / FSEvents / ReadDirectoryChangesW, or
  `QFileSystemWatcher`) or on demand, off the UI thread. Opening a menu that
  shows peer entries does no disk or IPC work.

### 3.1 The shared app list

Arcade Tools stores the `catalog.json` it downloads from Arcade-catalog next to
the registry folder (`<registry>/../catalog.json`; never inside it, so it is
never read as a card), replacing it atomically and only with a document that
has an `apps` array with at least one app. Every app reads that copy for
other apps' display name (`name`), one-line `tagline`, release page (`repo`,
`owner/name` on GitHub) and the "what these two do together" sentence
(`pairs: {peer-id: sentence}`). Arcade Tools' own entry is the top-level
`tools` object. The Connected apps page lists the apps the catalog lists
(never Arcade Tools): the ones Link knows in their usual order, then the others
in catalog order. A catalog entry with the wrong shape,
or an id that isn't `arcade.<name>`, is skipped. Without a readable copy, the
values compiled into Link apply, so each app still works alone. A new Arcade
app therefore needs its card and a catalog entry, not a Link release. Vectors:
`spec/vectors/catalog.json`.

## 4. Transport and wire protocol

### 4.1 Endpoint

The resident instance listens on a local socket and writes
`<runtime>/<arcade-id>.endpoint` (mode 0600, atomic rename):

```json
{ "protocol": [1], "transport": "unix", "address": "/run/user/1000/arcade/arcade.look.sock",
  "pid": 4242, "startedAt": "2026-10-05T10:00:00Z", "token": "<64 hex chars>" }
```

- Unix: a domain socket `<runtime>/<arcade-id>.sock` (mode 0600). If that path
  exceeds 100 bytes (`sun_path` is 104 bytes on macOS), the socket goes in a
  private `arcade-<uid>/` folder (0700, owned by the user) under a hashed name,
  inside the first of `$XDG_RUNTIME_DIR`, `$TMPDIR` and `/tmp` (absolute values
  only) that keeps the full path within 100 bytes. Isolated runs that set
  `XDG_RUNTIME_DIR` or `TMPDIR` therefore keep their sockets inside their own
  root. Clients always read the address from the endpoint file.
- Windows: a named pipe `\\.\pipe\arcade-<hash>-<arcade-id>`, where the hash
  covers the user name and the runtime directory, with a DACL granting only
  the owner and SYSTEM (`D:P(A;;GA;;;SY)(A;;GA;;;OW)`).
- The token is 32 bytes from the OS random generator, sent in `hello`,
  compared in constant time. It is defense in depth on top of the directory
  and pipe permissions.
- An endpoint is dead if connecting fails or `hello` doesn't answer within
  150 ms. A starting app replaces a dead endpoint; it refuses to start a
  second server when a live one answers.
- Existing single-instance channels (Lens's TCP, Wheel's command socket,
  Look's single-instance plugin, Clipboard's D-Bus) stay; the Link endpoint
  is added alongside them.

### 4.2 Messages

One UTF-8 JSON object per line, at most 1 MiB including the newline. Every
message has `v` (the sender's protocol version, ≥ 1).

| Kind | Fields |
|---|---|
| Request | `v`, `id` (u64), `method`, `params` |
| Notification | `v`, `method`, `params` (no `id`) |
| Response | `v`, `id`, and exactly one of `result` / `error` |

`error` is `{ "code", "message", "reason"?, "limit"? }` (§6). Unknown fields
are ignored and never given authority.

```jsonc
→ {"v":1,"id":1,"method":"hello","params":{"token":"…","client":{"id":"arcade.lens","version":"0.2.0"},"protocol":[1]}}
← {"v":1,"id":1,"result":{"server":{"id":"arcade.box","version":"0.2.0"},"protocol":1}}
→ {"v":1,"id":2,"method":"invoke","params":{"action":"box:arcade.image.convert","preset":"webp",
     "inputs":[{"type":"file/image","path":"/…/handoff/7f3c…/region.png","owner":"arcade.lens"}],
     "options":{},"context":{"source":"arcade.lens","interactive":true,"reason":"user-click"}}}
← {"v":1,"id":2,"result":{"job":"j-41"}}
← {"v":1,"method":"job.progress","params":{"job":"j-41","fraction":0.4,"message":"Encoding"}}
← {"v":1,"method":"job.done","params":{"job":"j-41","status":"success",
     "outputs":[{"type":"file/image","path":"/home/u/Pictures/region.webp"}],"message":"Converted to WebP"}}
```

### 4.3 Methods

| Method | Params → result |
|---|---|
| `hello` | `{token, client:{id,version}, protocol:[…]}` → `{server:{id,version}, protocol}`. Must be the first request, within 2 s; anything else, or a wrong token, is answered `denied` and the connection closed. No common version → `version_mismatch` |
| `describe` | `{}` → `{actions:[Action], methods:[string]?}`, the live list and implemented optional methods |
| `invoke` | `{action, version?, preset?, inputs:[Content], options, context:{source, interactive, reason}}` → an `InvokeResult` `{outputs:[Content], message?, data?}` or `{job}` |
| `job.cancel` | `{job}` → `{cancelled: bool}`. Partial outputs are removed by the owner |
| `subscribe` | `{topics:["app.changed", "job.*"]}` → `{topics}`. Job notifications always go to the connection that started the job |
| `app.status` | `{}` → `{id, version, pid, protocol, busy, jobs, status}`. `status` is an app-defined object; it should include `mode`: `"background"` (started with `--background`, no window) or `"foreground"`, so a manager can relaunch the app the same way after an update |
| `app.activate` | `{}` → `{activated: true}` (bring the main window forward) |
| `app.quit` | `{force?}` → `{quitting: true}`, or `busy` while jobs run unless `force` |
| `app.settings` | `{}` → `{opened:true}`. Same behavior as `--settings` |
| `app.restart` | `{mode?}` → `{restarting:true}`. `mode` is `normal` (default) or `force`; `busy` while jobs run unless force. A successor waits for the old process to exit |
| `app.menu` | `{}` → `{items:[MenuItem]}`. App-specific tray extras only; Open, Open Settings, Restart and Quit are implied |
| `app.menu.invoke` | `{id}` → `{done:true}`. Uses the same validation and behavior as the app's own tray item |
| `app.shortcuts.set` | `{id, accelerator}` → `{applied:bool, via, hint?}`. Validates, applies live, persists and rewrites the manifest. `via` is `native`, `portal`, `hyprland-runtime` or `manual`; manual includes a helpful command/binding hint. Invalid or reserved: `denied`; cannot apply: `unavailable` |
| `app.settings.export` | `{}` → `{outputs:[{type:"file/any",path}]}`. Portable settings in a handoff file, excluding secrets and device identity |
| `app.settings.import` | `{inputs:[Content]}` → `{imported:bool,restartRequired:bool}`. Nonempty `file/any` inputs; validate, back up current settings, then apply |
| `search.query` | Link 1.4. `{query, limit?, context:{source}}` → `{items:[SearchItem]}`, best first, at most `limit` (default 8, at most 20). `query` must be a string (empty: recent rows); otherwise `denied` `invalid_params`. §4.5 |
| `search.run` | Link 1.4. `{item, action, context:{source, interactive, reason}}` → `{done:true}` or an `InvokeResult`. `item` is the item (or its id); the provider looks it up again by id. Unknown item or action: `not_found`. §4.5 |

These additions are optional in protocol 1. Feature-detect through
`describe.methods` or an `unsupported` error. An absent list advertises no
optional methods. An older server may instead answer `internal` with
`unknown method …`; Rust's `LinkError::is_unsupported()` recognizes that
legacy response. Existing methods and their result fields remain unchanged.

`MenuItem` is `{id,title,kind:"action"|"toggle"|"separator",checked?,enabled,
effects?}`. `enabled` is required; `checked` belongs to toggles; `effects`
uses the action vocabulary below. IDs are stable within an app. Examples:
Clipboard Private mode and Pause sync; Find Rescan index; Lens Capture text
and Pick color; Shelf New shelf; Box Open pipelines; Wheel Show wheel.
After a change send `app.changed {app,menu:true}` and refresh the manifest
cache. Cached items do not replace live invocation validation.

**Events.** `app.event {app, event, data}` tells subscribers that something
happened in `app` that another app may act on: Box's Flows start on them.
Link 1.4 adds one standard event, `shortcut.used`, sent when one of the
app's own global shortcuts fires, with `data.text` set to the shortcut's id
from the manifest's `shortcuts` (Rust `Server::publish_shortcut_used`, Qt
`Server::publishShortcutUsed`); Tools' first-run tour listens for it. List
it in `events` like any other.
`event` is an id from the app's manifest `events`; `data` holds what it made,
as `{text?, files?:[path], url?}`. An app sends it only to connections that
subscribed to `app.event` (or `*`), and only for things a person did or asked
for. A receiver treats `data` like any other input: it never grants
permission, and files are read only through the receiver's own checks.

Notifications: `app.event {app, event, data}`, `job.progress {job, fraction?, message}`, `job.done {job,
status: "success"|"error"|"cancelled", outputs, message?, data?, error?}`,
`app.changed {app,menu?:true}`, `tray.host {hosted:bool,restarting?:bool}`.
The `tray.host` topic sends an initial answer when subscribed and subsequent
changes, including a per-app `hosted:false` for exclusions (§8.3).

`app.status.status.tray` is `"own"`, `"hosted"` or `"none"` (no tray).
The app supplies it along with its other diagnostic status. Handler calls
run on connection workers, never the UI thread; dispatch UI changes through
the app's toolkit. Restart is acknowledged after readiness validation and
before the process may exit; apps perform all refusal checks in readiness.

A server sends `{job}` before any notification for that job. If the caller
disconnects, its running jobs are cancelled. A job that ends without a result
reports `internal`.

**Effects** (Lens's names, adopted by every app): `clipboard`, `writes-files`,
`overwrites-files`, `deletes-files`, `network`, `uploads-content`,
`sends-to-device`, `launch-apps`, `opens-ui`, `persists`,
`executes-commands`, `window-control`. **Privacy classes** (Box's):
`local`, `network`, `cloud`.

### 4.4 One-shot mode

`<exe> --arcade-invoke` reads one `invoke` request line from stdin (no
`hello`; the caller spawned it directly), writes `job.progress` lines and
then one response line with the same `id` to stdout, and exits (0 on
success). It must not start any UI, tray, shortcut, listener or manifest
write. Box (tools), Lens (`lens.recognize`) and Look (`look.inspect`)
implement it. Callers use it only for non-interactive actions of an app that
isn't running and whose manifest has `launch.invoke`.

### 4.5 Search providers

Link 1.4. An app may offer rows to a caller's search (Arcade Find's root
search) without a central runtime: each app still owns its verb and answers
for its own rows; the caller only lists and routes. Everything here is
optional, and a caller works the same with no providers.

**Declaring.** The manifest's `search` field is `{mode, title, kinds?}`:
`mode` is `live` (the app answers `search.query` while it runs) or
`snapshot` (the app keeps a file callers match themselves), `title` is the
section heading callers show ("Apps", "Tools"), `kinds` lists the item kinds
it returns. A missing or malformed field means no provider.

**SearchItem** is `{id, title, subtitle?, kind, icon?, keywords?, aliases?,
mergeKey?, score?, actions:[SearchAction]}`. `id` is stable within the app;
`kind` is `app`, `tool`, `clip`, `shelf-item`, `file` or another kebab-case
word; `icon` is an absolute path to a PNG or SVG; `score` is the provider's
own ranking, 0–100, its frecency included; `mergeKey` names the thing across
apps (`app:org.mozilla.firefox`, `file:/abs/path`). `SearchAction` is
`{id, title, default?, effects?}`: Enter runs the `default` action (else the
first), Ctrl+K lists all of them; `effects` uses the vocabulary of §4.3 so
callers can mark outbound or destructive actions. Readers are lenient: an
item without an id, title, kind or a usable action is dropped, and a
malformed optional field reads as absent, so one app's mistake never hides
another app's rows.

**Live.** A caller connects, sends `search.query` and gives up after 120 ms
(`CALLER_BUDGET`); the provider should answer within 80 ms
(`PROVIDER_BUDGET`). A live provider is never started for a query: a caller
asks only running apps. Callers never wait to paint; rows are added as they
come.

**Snapshot.** The app writes `<registry>/../search/<arcade-id>.json`
(`{schema:1, app, writtenAt, items}`), atomically and only when its items
changed, off the UI thread, at most 2000 items and 512 KB (items beyond the
caps are left out). It removes the file when Link is switched off or the
app is uninstalled. A reader ignores a file that is missing, too large,
malformed or written for another app, and ranks the items itself (§5.7).

**Running.** Picking a row sends `search.run` with the item's id and the
action; `context.reason` is `user-pick`. The provider looks the item up
again and applies the same checks as its own UI; it never trusts the
caller's copy. An item it no longer has answers `not_found`, and the caller
drops the row.

**Merging.** Rows from several providers with the same `mergeKey` become one
row. Its owner is the row with the higher `score` (missing counts 0; a tie
keeps the earlier row); the other providers' actions are added after the
owner's own on Ctrl+K and run with `search.run` on their app. Rows without a
`mergeKey` never merge. The merged list keeps the order in which each row
first appeared.

**Privacy.** A provider returns only what its own UI would show at that
moment: Clipboard leaves out clips from private mode and items marked
sensitive; nothing a provider returns is logged by the caller. Rust
`search`, Qt `ArcadeLink::Search`; `spec/vectors/search.json` pins parsing,
caps and merging.

## 5. Content

### 5.1 Types

| Type | Transport |
|---|---|
| `text/plain`, `text/url`, `text/rich` | `text` inline up to 256 KiB, else a handoff file in `path`. `text/rich` carries `html` plus `text` as the plain fallback; when the text goes in `path`, the HTML goes in a second handoff file in `htmlPath` |
| `file/<kind>`, `file/<kind>[]` | `path` (single) or `paths` (array) of existing files. Kinds: `image`, `video`, `audio`, `pdf`, `document`, `spreadsheet`, `presentation`, `archive`, `text`, `code`, `font`, `model`, `subtitle`, `any`, and the refined kinds below |
| `folder/reference` | `path` of a directory |
| `structured/<name>` | `data` (inline JSON): `color`, `barcode`, `findings`, `devices`, `table`, `file-info`, `pipelines`, `arcade-action` |
| `screen/region` | `data: {rect:{x,y,width,height}, monitor}` in physical pixels of the virtual desktop |

Other fields: `hints` (semantic detail the type loses, e.g. `["command"]`),
`owner` (the app that created a handoff file), `name` (display or suggested
file name), `size` (bytes).

The kind of a file comes from its extension (`spec/vectors/content.json`).

**Refined types** (Link 1.1) are narrower names for a type that already
existed. Each has a parent, and is also that parent:

| Refined | Parent | Extensions |
|---|---|---|
| `file/svg` | `file/image` | svg, svgz |
| `file/csv` | `file/spreadsheet` | csv, tsv |
| `file/json` | `file/code` | json, jsonl, ndjson, geojson |
| `file/html` | `file/code` | html, htm, xhtml |
| `file/markdown` | `file/text` | md, markdown, mdown, mkd |
| `file/ebook` | `file/document` | epub, mobi, azw3, fb2, djvu |
| `text/markdown` | `text/plain` | — |

`file/subtitle` (srt, vtt, ass, ssa, sub, sbv, lrc) is new and has no parent:
those files were `file/any` before.

### 5.2 Matching

An action's `accepts` holds patterns; a value matches if any pattern does:

- `*` matches anything; `text/*`, `file/*`, `structured/*`, `screen/*` match
  their family; `file/any` matches any single file.
- `text/url` and `text/rich` also satisfy `text/plain`.
- An array pattern (`file/image[]`, `file/*[]`) also matches a single file
  (a batch of one). A single pattern never matches an array.
- `type;hint=name` additionally requires `name` in `hints`
  (`text/plain;hint=command`).
- A refined type matches its parent's patterns (`file/spreadsheet` takes
  `file/csv`); a parent never matches a refined pattern.

**Sending.** A caller sends each input as the closest type the target's
`accepts` names: the type itself when a pattern names it or a wildcard
(`*`, `file/*`, `file/any`) takes it, else its parent, and so on. So a `.csv`
reaches an app whose card says only `file/spreadsheet` as `file/spreadsheet`,
and an app built before a kind was refined never receives a type it doesn't
know. The vectors' `sendAs` cases pin this.

### 5.3 Handoff files

- The creator writes `<handoff>/<random hex>/<name>` (file 0600, directory
  0700) and sets `owner`.
- The receiver treats it as read-only, never moves or deletes it, and writes
  outputs to its own output location.
- The creator deletes the directory when the job finishes. Every app removes
  handoff directories older than 24 hours at startup (one directory listing,
  off the startup path).
- Existing user files are never copied; only their path travels.

### 5.4 Structured data

The `data` of each `structured/<name>` value. Readers ignore unknown fields;
writers never remove a field within protocol version 1.

| Name | `data` |
|---|---|
| `findings` | array of `{capability, text, summary, confidence, recognizer, details:[{label, value}]}`; `capability` is Lens's (`text`, `url`, `path`, `command`, `color`, `qr`, `email`, …) |
| `file-info` | `{path, name, type, kind, format, mime, size, modified, width?, height?, durationMs?, tags?, family?}` (`type` is the Link content type) |
| `devices` | array of `{name, platform, online}`; `platform` lower-case (`linux`, `windows`, `macos`, `android`, `ios`, `device`). Never keys, IDs or addresses |
| `pipelines` | array of `{id, name, version, accepts:[type], produces:[type], effects:[effect], interactive}`: `accepts` is the first node's input types (empty for a pipeline that takes no input), `interactive` is true when the first node is interactive |
| `arcade-action` | `{app, action, version, title, preset?, options?, input?}`: a runnable reference to another app's action, e.g. for "Add to Wheel". `options` are passed as the invoke's `options` (a pipeline: `{pipeline: id}`); `input` is a suggested input mode (`none`, `clipboard`, `lens-selection`, `file-selection`) |
| `region` | `{rect:{x,y,width,height}, monitor}` (the same as `screen/region`'s `data`) |
| `color` | `{hex, rgb:[r,g,b]}` |
| `barcode` | `{format, text}` |
| `table` | `{columns:[string], rows:[[string]]}` |

`box.pipeline.run` takes the pipeline as `options.pipeline` (its `id`) and the
first node's input in `inputs`; its effects are the union of its nodes'
effects. A pipeline's `{app:"arcade.box", action:"box.pipeline.run",
options.pipeline}` is what Wheel slots and Lens/Look entries store.

### 5.5 Offers

"What can I do with this?" has one answer, computed by Link (Rust
`offers::offers`, Qt `offers`) from the installed cards, the catalog's `rules`
and the user's choices. Every caller (apps, the file manager menus, the
browser extension) shows that answer instead of keeping its own list of other
apps' actions; a caller may add its own actions beside it.

- **Input:** the selected items (`{type, size?, hints?}`) and a surface
  (§3; empty means any). One item is offered as its type, with its hints;
  several files as the array of the narrowest type they all are
  (`file/csv` + `file/spreadsheet` → `file/spreadsheet[]`, otherwise
  `file/any[]`); nothing selected matches actions with empty `accepts`. Text
  mixed with files, or several folders, has no shared type and gets no offers.
- **Included:** every action of a card with Link on, on this OS, offered on
  the surface, taking the input, and neither hidden by `rules.hide` nor by the
  user. An unavailable action appears only when it names `requires`, as a
  disabled entry with `install` set to the first requirement; otherwise it is
  left out (§1: never a broken entry). More items than `maxItems`, or a file
  larger than `maxBytes`, gives a disabled entry with the reason ("Takes at
  most 50 items", "Takes files up to 16 MB").
- **Rank:** the action's rank for the kind (§3; arrays rank as their base
  kind) plus the largest matching `rules.boost` value.
- **Jobs:** an offer's job is `rules.jobs[ref]`, else the card's `job`. When
  actions of two or more apps share a job: with no default for it, all get
  `choose` (callers show them all and offer "Always use …"); with a default
  (`defaults[job]`, an offered reference), that one is `preferred` and the rest
  are `other` (callers put them under "Other apps").
- **Order:** pinned first, then enabled before disabled, then not-`other`
  before `other`, then higher rank, then title (case-insensitive), app id and
  action id.

References are `<app-id>/<action-id>`. `rules` (in `catalog.json`):
`{hide:[ref], rename:{ref:title}, boost:{ref:{pattern:points}},
jobs:{ref:job}}`. The user's choices live in `offers.json` next to the
registry folder: `{defaults:{job:ref}, hidden:[ref], pinned:[ref],
outputFolder?, askWhere?}`; a malformed file reads as no choices. Vectors:
`spec/vectors/offers.json`.

### 5.6 The helper

The file manager menus and the browser extension reach apps through one
small program, `arcade-helper` (crate `crates/arcade-helper`), which Arcade
Tools installs and starts at login. It is a Link app like any other
(`arcade.helper`, a card with only internal actions, so it never appears in
offers): `helper.run`, `helper.jobs`, `helper.cancel`, `helper.answer`,
`helper.dismiss` and `helper.integrate`, all accepting
`structured/arcade-helper` on surface `internal`. The running helper owns
every job, so closing the progress window or the browser never cancels work.
Its status says `busy` while a job is unfinished, and Arcade Tools replaces the
helper only when it isn't (`quit` itself always quits, so removing Tools can
stop it). Menus must call a path that stays put:
Tools installs the helper next to itself, and on Linux copies it out of its
AppImage to a per-user folder (the helper names `$APPIMAGE` only when it runs
from that AppImage's own mount).

- **Menus:** the helper writes per-user file manager entries (Linux: Open
  With, Nautilus/Caja scripts, Dolphin, Nemo, Thunar; Windows: a cascading
  "Arcade" entry under HKCU; macOS: one Finder Quick Action per entry in
  `~/Library/Services`) for "Arcade…" (the picker) and the user's pins,
  and rewrites them when cards, the catalog copy or `offers.json` change.
  The helper stops when its own card is removed. What it wrote is
  listed in `<registry>/../helper/integrations.json`, so `arcade-helper
  integrate --remove` takes away exactly that.
- **Results:** files an action returns are copied, never overwriting
  (`name (1).ext`), next to the input (file menus) or to the output folder
  (`outputFolder`, else Downloads; browser), or the user is asked when
  `askWhere` is set. Clicks on one action within 400 ms run as one job. A
  run needs an input, except for an action whose `accepts` is empty (a
  password generator, a timer), which runs once with none. Jobs started from
  the browser are announced by the extension, not by the helper's own
  system notification.
- **Browser:** the extension talks native messaging to host
  `dev.arcade.helper` (a u32 length in native byte order, then UTF-8 JSON;
  at most 1 MiB out and 64 MiB in). Only the Arcade extension's ID is let in:
  the host manifest lists it and the helper checks it again. Requests are
  `{id, method, params}`, answers `{id, result}` or `{id, error:{code,
  message}}`; the methods are documented in the crate's `bridge` module.
- **Installing:** `client::request_install` asks Arcade Tools to install an
  app (`tools.install`, §11); without Tools the caller opens the app's release
  page from the catalog.

### 5.7 Ranking and aliases

Link 1.4. Every searchable list in the suite (Box tools, Control apps,
Clipboard clips, Shelf items, Wheel's picker, Find) uses one order. Queries,
titles, keywords and aliases compare after `normalize` (lower case, trimmed,
inner whitespace collapsed). A candidate's tier is the first that holds:

1. `alias`: the query is one of its aliases (the user's or the provider's);
2. `title`: the query is its title;
3. `prefix`: its title starts with the query;
4. `word`: a word of its title starts with the query;
5. `keyword`: a keyword or alias starts with the query;
6. `contains`: its title contains the query;
7. `all`: the query is empty.

Within a tier: higher frecency first, then the provider's score, then the
normalized title, then input order. A candidate in no tier is not shown.

**Frecency** is local, per profile, clearable and never synced, even in an
app that syncs its content. Each pick adds 1; the total halves every 14
days; one key holds at most 100, and a store at most 512 keys (the least
used are forgotten first). Rows from peers are keyed `<app>/<id>`. **Aliases**
are the user's words for an item ("Assign alias" in each action panel); an
alias names one item. Apps keep both stores in their own data folder
(`arcade/<app>/`), written atomically. Rust `rank`, Qt `ArcadeLink::Rank`;
`spec/vectors/rank.json` pins the order and the decay for every toolkit.

## 6. Errors

| Code | Meaning |
|---|---|
| `not_installed` | No manifest, or its executable is gone |
| `not_running` | No live endpoint; also "stopped while working" when a peer dies mid-job |
| `launch_failed` | Started the app but its endpoint didn't answer within 3 s |
| `timeout` | No answer in time |
| `unsupported_input` | The action doesn't take this input |
| `unsupported` | This server does not implement the optional method |
| `unavailable` | The action can't run here now; `reason` says why |
| `too_large` | `limit` gives the limit in bytes |
| `denied` | `reason`: `private_mode`, `secret`, `user_cancelled`, `disabled`, `token` |
| `busy` | Jobs are running |
| `cancelled` | The job was cancelled |
| `version_mismatch` | No common protocol or action version |
| `internal` | Anything else, including codes unknown to this version |

Standard messages, used verbatim (`{app}` is the failing app's name):

| Code | Message |
|---|---|
| `not_installed` | `{app} isn't installed.` |
| `not_running` | `{app} isn't running.` |
| `launch_failed` | `{app} didn't start.` |
| `timeout` | `{app} didn't respond in time.` |
| `unsupported_input` | `{app} can't open this kind of content.` |
| `unsupported` | `{app} doesn't support this method.` |
| `unavailable` | `{app} can't do this yet: {reason}.` / `{app} can't do this right now.` |
| `too_large` | Clipboard: `Too large to send to your devices (limit {N MB}).` Others: `Too large for {app} (limit {N MB}).` |
| `denied` | `private_mode`: `{app} is in Private mode.` · `secret`: `Not sent: this looks like a password or key.` · `user_cancelled`: `Cancelled.` · `disabled`: `{app} has connections to other Arcade apps turned off.` · other: `{app} declined this request.` |
| `busy` | `{app} is busy. Try again when its current job finishes.` |
| `cancelled` | `Cancelled.` |
| `version_mismatch` | `{app} needs an update to work with this app.` |
| `internal` | `{app} ran into a problem: {reason}.` / `{app} ran into a problem.` |

Limits are written `16 MB`, `1.5 MB`, `32 KB`, `512 bytes` (binary units).

## 7. Lifecycle

```
caller wants action A from app P
 ├─ P's manifest missing, executable missing, Link off, A unavailable,
 │  A not for this OS, or input not accepted       → don't show the entry
 ├─ endpoint alive → connect + hello (≤ 20 ms)     → invoke
 ├─ not running, A headless, P has launch.invoke   → one-shot process
 └─ not running, A interactive                     → spawn `P launch.background…`,
                                                     wait for the endpoint
      (spinner in the caller after 150 ms; give up after 3 s with launch_failed)
```

Connections are cheap enough to open per call. A caller may keep one open
while subscribed (a settings page, an open preview window).

Link overhead targets (the whole-app regression runner in `benchmarks/`
checks only part of these; it does not isolate Link allocations or prove
zero wakeups):

| Measure | Budget |
|---|---|
| Startup time added to an app | ≤ 5 ms on the critical path (manifest and listener after the first frame) |
| Idle cost | 0 timers, 0 polling, ≤ 1 accept thread blocked, ≤ 1 MB RSS |
| Registry read (5 apps) | ≤ 2 ms warm, ≤ 10 ms cold, never on a UI thread |
| connect + hello | ≤ 20 ms p95 |
| Headless invoke overhead | ≤ 30 ms p95 resident, ≤ 300 ms one-shot |

### 7.1 Instant surfaces (PERF-3)

Link 1.4. Every overlay should paint its first frame within 100 ms (p95) of
its global shortcut. The pattern that makes this possible:

- **Warm surface.** Create the window ahead, keep it hidden, and show it
  only after its first frame is painted, so nothing flickers. A resident app
  keeps its overlay hidden between uses; trim memory after each hide (RT-5).
- **Grace period.** An on-demand app keeps its hidden surface, and its
  process, for 60 s after a hide (`perf::WARM_GRACE`), then exits; a show in
  that window is warm. This keeps the background budget (PERF-1 is measured
  at idle) and removes the cold start from a burst of use.
- **Measure.** Record one sample per show, from the moment the shortcut
  reached the app to the first frame the compositor got, and report the last
  20 as `status.firstFrameMs: {last, p95, samples}` in `app.status` and in
  `--status` (`last` and `p95` are null before the first show). Rust
  `perf::FirstFrameStats`, Qt `ArcadeLink::FirstFrameStats`;
  `spec/vectors/first-frame.json` pins the percentile.
- **One animation.** If the user's Hyprland animates layers or windows, an
  app's own entrance stacks on top of it. An app that animates its own entry
  reads `hyprctl -j getoption animations:enabled` off the UI thread at start
  and skips its own entrance while Hyprland animates (an unknown answer
  counts as animating), so only one animation plays. Where an app needs its
  own motion instead, it may set a runtime rule for its own surface
  (`hyprctl keyword`) and drop it at exit. The user's configuration files are
  never edited.

CI measures this under Xvfb as a regression guard only; the budget is judged
on a real desktop. PERF-3 is advisory (ARCADE_APP.md).

## 8. Consistency

### 8.1 Standard CLI

| Flag | Meaning |
|---|---|
| `--version` | Print the version |
| `--background` | Start resident without a window |
| `--settings` | Open settings |
| `--quit` | Quit the running instance |
| `--restart` | Restart the running instance; successor waits for its exit |
| `--install [--silent] [--no-launch] [--channel C]` | Install this Linux AppImage or macOS bundle; silent has the same defaults, no-launch suppresses starting it |
| `--uninstall [--silent] [--remove-data]` | Remove receipt-listed installation/integration; remove data only when requested |
| `--repair` | Rewrite launcher, CLI and recorded autostart from the receipt |
| `--integration-status` | JSON receipt, entries present, PATH status and hint; no side effects |
| `--arcade-manifest` | Print the manifest JSON; no side effects |
| `--arcade-invoke` | One-shot mode (§4.4), apps with headless actions |

Existing flags keep working. Apps implement the new flags; the library
provides the logic. Install dialogs and explicit install/uninstall operations
belong to the owning app or Tools, with the same silent-mode behavior.

### 8.2 Connected apps page

Every app has the same page:

- A master switch, **Connect with other Arcade apps**. Off: no listener, no
  manifest actions (§3).
- One row per Arcade app: glyph, name, state (*Running · v0.2.0* /
  *Installed* / *Not installed*) and a toggle **Use with <this app's full
  name>** ("Use with Arcade Lens"); off hides that peer's entries in this
  app only.
- For an app that isn't installed: one line on what it would add here, and
  **Get** (opens Arcade Tools if installed, otherwise the releases page).
  Promotion appears only on this page, never in palettes, menus or results.
- A diagnostics expander: registry path, endpoint state, last error.

### 8.3 Tray hosting and menu

Every app that stays resident has the same tray (menu bar) icon. A click opens
Settings (on macOS the click opens the menu). The menu is:

**Open <App>** · **Open Settings** · **Troubleshooting ▸** · separator ·
**Quit Arcade <App>**

Link 1.4: Restart moved into the **Troubleshooting** submenu
(**Restart Arcade <App>** · **About Arcade <App>**, plus the app's own
diagnostics), so the main menu shows what the app does, not its process.

"Open <App>" does the app's main thing (Lens: a capture; Wheel: the wheel;
Look, Box, Clipboard: their window). Extras use `app.menu` (§4.3).
Restart starts a successor that waits for
the old instance to exit. Start at login is a Settings switch, not a tray
item.

Tools hosts the apps' trays when running and enabled. Apps remain fully
functional without it. An app watches the registry using OS notifications;
when Tools is running with `settings.trayHost.enabled` and the app is not
excluded, it connects, authenticates with `hello`, and subscribes to
`tray.host`. Tools answers now and on every change, considering the peer's
Arcade ID. An excluded peer receives `hosted:false`.

- `hosted:true`: hide the app's icon, keeping the object constructed so it
  can be shown instantly. At startup defer creation until the first answer,
  for at most 300 ms; if Tools never answers show the icon at that deadline.
- `hosted:false` or EOF/crash: show the app's icon immediately, within 1 s
  (target ≤200 ms). No wait for registry cleanup or endpoint expiry.
- `restarting:true`: retain the hosted state for at most 5 s across Tools'
  restart. If a replacement host answers within the window no icon flashes;
  otherwise show the icon at the deadline. A false answer, exclusion, or
  Link-off always shows it immediately, overriding restart grace.
- With Connect with other Arcade apps off, always show the app's own tray.
  Apps with no tray report `none` and never hide a non-existent icon.

Tools quits by sending `hosted:false` to every subscriber before closing
the connections. Restart/self-update sends `restarting:true` first. Hosting
is not application lifecycle management: apps are independent processes.
The Rust watcher callback runs on a background thread; marshal it to the UI.
Qt's `ArcadeTrayHost` performs registry/socket work on a background thread
and delivers `startupReady` and `stateChanged` through queued signals on the
object's owning thread. Neither watcher's startup waits on the GUI thread.
Tools must attach its hosting helper before accepting subscriptions and
publishing an enabled manifest. After a failed subscription, a registry or
manifest change allows another attempt, including an identical manifest rewrite.
Idle uses blocked reads and OS watchers only, with no polling or timers.
The only hosting deadlines are startup 300 ms and restart 5 s.

Tools renders one submenu for each installed app in catalog order from the
manifest's cached `menu`; opening a menu never synchronously probes a peer.
An excluded app is labeled as keeping its own icon. Selecting an action sends
Link directly to its owner; Tools is never on any other app-to-app action path.
Closing the Tools window keeps its native core resident while hosting or the
cheat-sheet shortcut is enabled and destroys the webview. Clean shutdown sends
`hosted:false`; restart/self-update announces `restarting:true` before shutdown.
Linux uses StatusNotifierItem registration and must recover if the desktop tray
watcher appears late or restarts. OS icon paint and `status.tray` observations
are separate verification boundaries.

### 8.4 Naming

- Entries are named as the verb ("Quick Look", "Compress for sharing", "Send
  to my devices") with the owning app's monochrome glyph
  (`assets/glyphs/*.svg`). No "Powered by".
- Outbound actions carry ↗ and a payload preview.
- Integration surfaces use `assets/tokens.json` (per-app accent, neutrals,
  radius, motion). Existing UIs are not reskinned.

### 8.5 Shortcut data

Defaults change for new installs only; a saved shortcut is never changed.

| App | Linux | Windows | macOS |
|---|---|---|---|
| Box | Ctrl+Alt+Space | Ctrl+Alt+Space | Shift+Super+Space |
| Look | Ctrl+Alt+Shift+Space | Ctrl+Alt+Shift+Space | Alt+Super+Y |
| Lens | Ctrl+Alt+Shift+L | Ctrl+Alt+Shift+L | Alt+Shift+Super+L |
| Clipboard | Ctrl+Alt+V | Ctrl+Alt+V | Alt+Super+V |
| Wheel | F8 | F8 | F8 |
| Shelf | Ctrl+Alt+S | Ctrl+Alt+S | Alt+Super+S |
| Find | Ctrl+Alt+F | Ctrl+Alt+F | Alt+Super+F |
| Control | Super+U | Ctrl+Alt+U | Alt+Super+U |
| Tools (shortcut sheet) | Super+Slash | Super+Slash | Super+Slash |

Link 1.4, the macOS family: new installs on macOS use Option+Command
(`Alt+Super`) with the same letter, which is what Mac utilities use. Look
takes Option+Command+Y because Option+Command+Space opens Finder's search
window, and Box keeps Shift+Command+Space for the same reason. Existing users
keep theirs; Tools offers the new set once. `design/SHORTCUTS.md` has the
reasons and the clash checks.

Apps publish their effective shortcuts in `shortcuts`. A shortcut recorder
warns "Used by <app>" when another app already uses the accelerator,
comparing normalized accelerators (case-insensitive, modifier order ignored,
Control = Ctrl, Option = Alt, Cmd = Super; `spec/vectors/accelerators.json`),
from the registry, without IPC.

**Recording and conflicts (Link 1.4).** A recorder accepts every chord the
canonical notation can express except ones that would take typing away from
every app: a printable key needs a modifier other than Shift (function keys,
Print, Pause, Insert, Menu and media keys may stand alone), and global
shortcuts are single chords. On Windows the recorder reads the chord through
a low-level keyboard hook for the length of one recording (Rust
`hotkeys::record`), so Win combinations, Print Screen and chords another
program already holds can be picked; the hook swallows only what it
records, only while the app is in front, and stops on Escape, on the first
chord or when the app loses the foreground. Windows skips a process's own
low-level hook while its window is in front if the process takes raw
keyboard input, as winit (eframe, Tauri) does, so the recording sets the
process's raw keyboard registrations aside and restores them when it ends.
Elsewhere it reads the toolkit's key events by logical key (the key the
layout produces, as the OS's shortcut APIs see it), with shifted punctuation
named by its key. One conflict is shown, best first:

1. Another Arcade app's published shortcut: "<App> already uses <chord>.",
   with **Take it from <App>**, which saves it here and asks a running peer to
   clear its binding with `app.shortcuts.set` and an empty accelerator (a peer
   that isn't running learns at its next start that the chord is held).
2. A known OS shortcut (catalog `shortcuts/windows-system.json` and
   `macos-system.json`, bundled with Link): **Use anyway** when the OS would
   still hand the chord out; otherwise only **Choose another**.
3. A chord the OS refuses right now (Windows `RegisterHotKey` fails; Rust
   `hotkeys::probe`): another program holds it, so only **Choose another**.

The app's own current bindings are never conflicts with itself. Hyprland apps
add their compositor binds (`hyprctl -j binds`) as a system conflict.

`app.shortcuts.set` with `accelerator: ""` clears that binding (Link 1.4):
the app unregisters it, persists "none" and publishes an empty accelerator,
so other recorders stop reporting it. Any answer but an error means the peer
let go: `applied` and `via` describe how a binding goes live, and a clear binds
nothing, so `applied: false` with `via: manual` is still a release.

**Canonical notation.** Files use modifiers `Ctrl`, `Alt`, `Shift`, `Super`,
always in that order, then one key joined with `+`: `Ctrl+Shift+P`,
`Ctrl+Alt+Shift+L`, `Shift+Super+P`. `Super` means Cmd on macOS; `Alt` means
Option. Chord sequences use one space: `Ctrl+K Ctrl+S`. A single modifier
(`Super`) is a valid tap chord. Shifted symbols use the base key and Shift:
`Ctrl+Shift+Equal`, never `Ctrl++`.

Keys are `A`–`Z`, `0`–`9`, `F1`–`F24`, `Space`, `Enter`, `Tab`, `Escape`,
`Backspace`, `Delete`, `Insert`, `Home`, `End`, `PageUp`, `PageDown`, `Up`,
`Down`, `Left`, `Right`, `Minus`, `Equal`, `BracketLeft`, `BracketRight`,
`Backslash`, `Semicolon`, `Quote`, `Backquote`, `Comma`, `Period`, `Slash`,
`Print`, `Pause`, `ScrollLock`, `CapsLock`, `NumLock`, `Menu`, `Numpad0`–`Numpad9`,
`NumpadAdd`, `NumpadSubtract`, `NumpadMultiply`, `NumpadDivide`, `NumpadDecimal`,
`NumpadEnter`, `VolumeUp`, `VolumeDown`, `VolumeMute`, `MicMute`, `MediaPlayPause`,
`MediaNext`, `MediaPrevious`, `MediaStop`, `BrightnessUp`, `BrightnessDown`,
`MouseLeft`, `MouseRight`, `MouseMiddle`, `MouseBack`, `MouseForward`, `WheelUp`,
`WheelDown`, `WheelLeft`, `WheelRight`, and `Code<N>` (nonnegative decimal,
without leading zeros except `Code0`) for an unnamed raw keycode.

`normalize()` accepts case-insensitive names, any modifier order, and
whitespace around `+`, and returns canonical text or an error. Aliases:

- Control/Ctl → Ctrl; Option/Opt → Alt; Cmd/Command/Win/Windows/Meta/Logo/Mod4
  → Super. XKB Super_L/Super_R, Control_L/Control_R, Alt_L/Alt_R, Shift_L/Shift_R
  map to their modifier. A final modifier keysym may repeat that modifier
  as a tap key: `SUPER + SUPER_L` → `Super`; ordinary repeated modifiers
  and multi-modifier chords without a key are errors.
- `/ - = , . ; ' \` [ ] \\` map to the corresponding named punctuation;
  Plus and Equals → Equal, without an implied Shift; the UI-toolkit names
  OpenBracket/CloseBracket → BracketLeft/BracketRight and Backtick → Backquote (Link 1.4). XKB slash/comma/period/minus/equal,
  grave/apostrophe/bracketleft/bracketright/backslash/semicolon are accepted.
- Return → Enter; Esc → Escape; Del → Delete; Ins → Insert; PgUp/Prior/Page_Up
  → PageUp; PgDn/Next/Page_Down → PageDown; ArrowUp/Down/Left/Right → directions;
  ISO_Left_Tab → Tab (without an implied Shift). KP_0–KP_9 and
  KP_Add/Subtract/Multiply/Divide/Decimal/Enter → Numpad equivalents.
- XF86AudioRaiseVolume/LowerVolume/Mute/MicMute/Play/Next/Prev/Stop →
  VolumeUp/VolumeDown/VolumeMute/MicMute/MediaPlayPause/MediaNext/MediaPrevious/MediaStop;
  XF86MonBrightnessUp/Down → BrightnessUp/Down.
- Hyprland mouse:272/273/274/275/276 → MouseLeft/Right/Middle/Back/Forward;
  mouse_up/down/left/right → WheelUp/Down/Left/Right; code:NN → CodeNN.
  No Hyprland modmask API is required; consumers of bind masks must use
  SHIFT=1, CAPS=2, CTRL=4, ALT=8, MOD2=16, MOD3=32, SUPER=64, MOD5=128.

Display uses macOS `⌃⌥⇧⌘` in modifier order followed by the key (`⇧⌘P`),
Windows `Ctrl+Alt+Shift+Win+P`, Linux `Ctrl+Alt+Shift+Super+P`, with friendly
punctuation and arrow glyphs (Slash `/`, Up `↑`, macOS Enter `↩`). Display
strings never go into files. `conflicts(a,b)` is true for equal normalized
sequences or a strict sequence prefix: `Ctrl+K` vs `Ctrl+K Ctrl+S`.
`Super` and `Super+Slash` alone do not conflict under this sequence rule.

**App documents.** `docs/user/shortcuts.json` uses
[`spec/shortcuts.schema.json`](spec/shortcuts.schema.json), draft 2020-12:

```json
{"schema":1,"app":"arcade.find","version":"0.3.0","groups":[
  {"title":"Global","context":"global","shortcuts":[
    {"id":"toggle","title":"Show or hide Find","keys":{"default":"Ctrl+Alt+F"},"rebindable":true}]},
  {"title":"Results","context":"overlay","shortcuts":[
    {"id":"pin","title":"Pin","keys":{"default":"Ctrl+Shift+P","macos":"Shift+Super+P"},"description":"Optional longer text."}]}]}
```

Schema is 1; shortcut IDs match `^[a-z0-9][a-z0-9.-]*$`, unique throughout
the file. Titles are required, nonempty, at most 80 characters. Context is
`global` or a kebab-case area. Keys may contain default/linux/windows/macos;
each recognized value is a canonical string, a nonempty array of alternatives,
or null (unavailable). At least one non-null binding is required overall.
An OS-specific key, including null, overrides default; otherwise use default.
Unknown fields are ignored; malformed recognized keys are errors.
`rebindable` defaults false and is allowed only in app global contexts;
when a manifest is supplied, true IDs must match its `shortcuts[].id`.
Conflicting bindings (including alternatives) in the same context for the
same OS are errors, across group boundaries as well as within a group.
Alternatives within each keys value must also be distinct and free of
prefix conflicts, even when OS overrides make that value ineffective.
Generate `shortcuts.md` as one Action | Linux | Windows | macOS table per
group, with display strings, `<br>` between alternatives and `—` unavailable.

**Third-party sheets.** Catalog `shortcuts/<id>.json` uses
[`spec/shortcut-sheet.schema.json`](spec/shortcut-sheet.schema.json). It has
the same groups but replaces app/version with kebab-case `id`, `name`,
`checkedVersion`, `sources` (at least one https URL), and `match` (at least
one OS: linux `{class:[…]}`, windows `{exe:[…]}`, macos `{bundle:[…]}`).
Matches are case-insensitive. `rebindable` is forbidden, including false.
In sheets, context `global` is reserved for `windows-system` and
`macos-system`; ordinary app-wide groups use `app`.
The Rust and Qt modules and stdlib-only `tools/validate_shortcuts.py` enforce the
same semantic rules in addition to schema shape validation.

### 8.6 Install standard

An install receipt `<installs>/<arcade-id>.json` is atomic and private
(0600 on Unix; per-user ACLs in the Windows installers). Readers ignore
unknown fields. See [`spec/receipt.schema.json`](spec/receipt.schema.json):

With `ARCADE_HOME` set on Windows, filesystem integration and PATH use an
isolated HKCU `Software\ArcadeLink\Isolated\<hash>` key. Rust, Qt and the
installer helpers use the same identity: convert backslashes to `/`, remove
trailing `/`, lowercase ASCII A–Z only, encode as UTF-8, compute FNV-1a with
offset `0xcbf29ce484222325` and prime `0x100000001b3` modulo 2^64, then format
the low 48 bits as 12 lowercase hexadecimal digits. This identity is not
path validation. Fixed vectors are in `spec/vectors/windows-path-identity.json`.
Native installs use HKCU `Environment` and are unaffected by this test key.

```json
{
  "schema":1,"id":"arcade.find","version":"0.3.0","channel":"stable",
  "method":"appimage","managedBy":"self",
  "path":"/home/u/Applications/Arcade/Arcade-Find.AppImage",
  "integration":{
    "desktopEntry":"/home/u/.local/share/applications/arcade-find.desktop",
    "icons":["/home/u/.local/share/icons/hicolor/256x256/apps/arcade-find.png"],
    "cli":"/home/u/.local/bin/arcade-find",
    "autostart":"/home/u/.config/autostart/arcade-find.desktop","uninstaller":null
  },
  "previous":{"version":"0.2.1","path":"/home/u/Applications/Arcade/.previous/Arcade-Find.AppImage"},
  "installedAt":"2026-10-12T10:00:00Z","updatedAt":"2026-10-12T10:00:00Z"
}
```

Methods: appimage, windows-installer, macos-bundle, tarball, manual, dev;
managedBy: self or tools (update owner). Paths are absolute. `previous` is
optional; timestamps are UTC RFC3339 seconds, updatedAt ≥ installedAt.
Portable parsing accepts absolute paths from other operating systems;
filesystem mutations require natively absolute paths without `..` traversal.
Integration paths must remain inside the explicitly configured roots.
Dev builds never write receipts, and advertise install `dev`: executable
under a `.git` directory/file ancestor, under target/build of a source
tree, or `ARCADE_DEV_BUILD=1`. Install detection reports runningFrom,
isAppImage (APPIMAGE with the running executable inside APPDIR), receipt,
installedPath, and NotInstalled/InstalledHere/InstalledElsewhere{version}/DevBuild.

**Linux.** Self-installing AppImages copy (or move on the same filesystem)
to `~/Applications/Arcade/<Name>.AppImage`, stable name without a version,
mode 0755. Install hicolor 16–512 PNGs and scalable SVG, a `.desktop` entry
with Settings/Quit/Uninstall actions and `X-Arcade-Id=<id>`, and a
`~/.local/bin/arcade-<app>` symlink. Rewrite an existing autostart main Exec;
create it only when requested, preserving other options such as Hidden.
Keep a replaced binary in `.previous/` and record it. Write the receipt
after integration succeeds; on failure restore the prior installation.
Only replace receipt-owned or validated app/legacy entries. Leave foreign
files and links intact and report them in `integration.skipped` as
`{path, reason}`; these diagnostic entries are never owned or removed.
Reuse or remove a previous binary only when the old receipt records it;
otherwise choose an unused path. Rollback restores saved links atomically.
Recheck launcher, autostart and CLI ownership on update, repair and uninstall;
a receipt is not proof that a current entry still belongs to the app. Repair
detaches conflicting entries and records them as skipped. Uninstall refuses
before any deletion when a recorded entry has changed ownership, with a path
in the error; repair can detach it before retrying. Integration status reports
these conflicts without writing. Atomic writes replace the final directory
entry itself and never follow a final symlink.
Desktop/icon cache refresh commands, when available, are non-fatal.
Install, repair and uninstall hold an exclusive advisory lock on
`<installs>/<id>.lock` for their whole duration. Relaunch the installed path
with original args only when launch policy requests it: from an AppImage start
it detached with the user's environment (AppImage runtime variables and mount
paths removed) and exit, elsewhere on Unix exec it. "Remove the downloaded
file" applies only to files in the Downloads folder and never fails a
committed install. Launchers written by pre-installer releases under the app's
own desktop or autostart id, running an AppImage named after the app, are the
app's to replace. Uninstall reverses receipt paths only, plus caller-supplied
app data folders if removeData is requested. Repair uses receipt paths and
an explicit moved path, never guesses. Integration status is read-only and
offers a fish/bash/zsh PATH hint; it never edits shell profiles.

Each caller passes its existing desktop ID: Box `dev.arcadebox.app`, Wheel
`com.arcadewheel.ArcadeWheel`, Shelf `arcade.shelf`, Lens `arcade-lens`, Look
`arcade-look`, Find `arcade-find`, Clipboard `dev.arcade.clipboard`.
Autostart IDs may differ (Wheel `arcade-wheel`). Remove stale duplicate
launchers with X-Arcade-Id or a caller-listed legacy desktop ID that point
at a different executable; preserve unrelated entries.

**First run.** Use shared verbatim strings in
[`assets/strings/install.json`](assets/strings/install.json), with
{app}/{version}/{from}/{to} placeholders:

- NotInstalled: “Install {app}?”; adds it to the app launcher and apps
  folder. Options Start at login and Remove the downloaded file; buttons
  Install, Just run it, Don't ask again for this file.
- InstalledElsewhere, older: “Update {app} {from} → {to}?”; Update or Run
  this copy once.
- InstalledElsewhere, same/newer: “{app} {version} is already installed.”;
  Open installed or Run this copy once.
- Managed by Tools: open Tools to update; InstalledHere: no install prompt.

Never prompt for dev builds or with --background, --arcade-invoke,
--arcade-manifest, --version, ARCADE_NO_INSTALL_PROMPT=1, an explicit
install/uninstall/repair/status request, or a saved dismissal for this file.
The app owns version comparison, saved dismissal and the UI. Installation
I/O runs off the UI thread; toolkit operations are dispatched to it.

**Windows.** Per-user installers use `%LOCALAPPDATA%\Programs\<Name>`;
Start menu entry, optional desktop shortcut and start at login, a shared
`%LOCALAPPDATA%\Arcade\bin\arcade-<app>.cmd` shim, and a receipt. Add the
bin folder once to HKCU user Path, preserving other entries and the registry
string kind, then broadcast WM_SETTINGCHANGE. Remove it when the last shim
is gone. Never write machine Path. Publisher is qa-p1, homepage and Apps &
features metadata are supplied. `/VERYSILENT` (Inno) and `/S` (NSIS) have
interactive install parity; shared includes and sample verification live
in [`packaging/windows`](https://github.com/qa-p1/Arcade-Link/blob/main/packaging/windows/README.md). Their ARCADE_HOME
test override writes an isolated registry key, never the login-critical Path.

**macOS.** Offer move-to-Applications on first run (`~/Applications`, or
`/Applications` when explicitly chosen and writable), detect translocation
and whether already there, write a receipt and offer a CLI symlink. Preserve
bundle attributes and quarantine; never remove quarantine or bypass macOS
security. Native bundle moves and Windows PATH helpers are explicit APIs;
the app/installer owns platform packaging and launch consent.

### 8.7 Catalog install object

Link 1.4 documents what Arcade Tools reads from a catalog entry's optional
`install` object, so a new app installs without a Tools release. Tools keeps
its compiled contract for the apps it knows; for any other app the object is
required to install, and an entry without one (or with an invalid one) is
shown but not installable. Unknown fields are ignored.

| Field | Type | Default | Rule |
|---|---|---|---|
| `contract` | integer | — | Required; Tools reads `1` |
| `executables.linux` | string | `<Name-With-Dashes>.AppImage` | A plain file name ending `.AppImage` |
| `executables.windows` | string | `arcade-<id>.exe` | A plain file name ending `.exe` |
| `executables.macos` | string | `arcade-<id>` | A plain file name inside `<Name>.app/Contents/MacOS` |
| `macosBundleId` | string | `dev.arcade.<Short>` | Letters, digits, `.` and `-` |
| `windowsRunName` | string | `Arcade<Short>` | Letters and digits (the HKCU Run value) |
| `startAtLogin` | bool | `resident` | Whether Tools offers Start at login; never for an on-demand app |
| `dataFolders.{linux,windows,macos}` | `[{root, path}]` | `[]` | At most 8 per OS; `root` is `config`, `data`, `cache` (Linux), `roaming`, `local` (Windows), `support`, `caches`, `preferences` (macOS); `path` is a plain relative path whose first part names Arcade |

A plain file name is 1–64 characters of letters, digits, `-`, `_`, `.` and
space, not starting with `.`, `-` or a space and not ending with a space or
`.`. The entry's `id` must be `arcade.<lowercase letters>` and its `name`
`Arcade <Word>`; `<Short>` is that word. Data folders are what Tools backs
up, shows in diagnostics and deletes on "remove data", which is why each
must name Arcade. The catalog's `schema/catalog.schema.json` and its
validator check the same rules.

### 8.8 Sounds

Link 1.5 gives every app one set of short interface sounds (the Glass voice; Shelf uses a wood set) and one way to
play them, so the suite sounds like one product and never gets in the way. Sounds are optional: an app without them
still conforms. An app that plays any MUST use Link's `sound` module (Rust `arcade_link::sound::Sounds`, Qt
`ArcadeLink::ArcadeSound`) and only the event ids in `spec/sound-events.json` (ARCADE_APP.md SND-1).

**Events.** `spec/sound-events.json` names every event as `<app>.<moment>` with its clip (`assets/sounds/glass/`,
mono 48 kHz 16-bit, rendered by `tools/sounds`), a level (`normal` or `frequent`), a label for people (the Windows
Sound panel shows it), and optionally `variants` (e.g. `wheel.hover` ticks), `min_interval_ms` and `offscreen`.
`arcade-link sound list [--app <id>]` prints them; `arcade-link sound play <event>` plays one.

**Rules** (in the table, pinned by `spec/vectors/sound.json` for both toolkits). An event is dropped when sounds are
off, the volume is 0, the OS turned interface sounds off, it is `frequent` and Frequent sounds are off, it is
`offscreen` and the OS is in Do Not Disturb, it comes within 1500 ms of the app's start, the same event played in the
last 60 ms, its `min_interval_ms` has not passed, or 4 sounds already played in the last 100 ms. Otherwise it plays at
`volume / 100 × level × decay`, where `frequent` is 0.6 and each repeat of the same event within 2 s lowers decay by
0.15 (floor 0.3). Sounds only follow a user action or a genuinely new event: never on start, restore, background
refresh or replayed history, and always on top of a visible change.

**Settings.** `<registry>/../sound.json` (beside the registry, §2) holds the suite value `{schema: 1, enabled: true,
volume: 60, frequent: true}`; Arcade Tools' Sounds switch writes it atomically and unknown fields survive. Each app
keeps its own override under `sound` in its settings, each field optional; a missing field follows the suite. Apps
read the suite file when they play, so a change applies without a restart.

**Following the OS.** Output goes to the default device through the desktop's event-sound path, so system volume
and mute apply with no extra code. Linux: libcanberra (`media.role=event`, the System Sounds slider), else
libpulse-simple, else silent, all loaded at run time; GIO `org.gnome.desktop.sound event-sounds` false turns sounds
off and `org.gnome.desktop.notifications show-banners` false is Do Not Disturb; `input-feedback-sounds` is not read
because GNOME ships it off. Windows: each event is registered under `HKCU\AppEvents\Schemes\Apps\<app id>` (the
Sound panel can change or blank it), the No Sounds scheme turns sounds off, and `SHQueryUserNotificationState` busy,
presentation and quiet-time states are Do Not Disturb. macOS: `com.apple.sound.uiaudio.enabled` false turns sounds off;
Focus is not readable, so `offscreen` events always play. `arcade-link sound status` prints what Link reads.

## 9. Versioning

- The protocol version is negotiated in `hello`. Version 1 is frozen; a
  breaking change becomes version 2 and implementations then support N and
  N−1.
- Each action has its own `version`. Stored references (Wheel slots, Box
  pipelines) keep `{app, action, version}`; an incompatible change marks them
  "needs repair" instead of breaking them.
- Manifests carry `schema: 1`; readers accept later schemas and ignore
  unknown fields.

## 10. Security model

The Link authenticates "the same OS user", not "a genuine Arcade app": the
same trust level as each app's CLI. Directory permissions (0700), socket and
endpoint permissions (0600), the Windows pipe DACL, and the random token
keep other users out. Every app applies its own safety rules to Link
requests exactly as to its own UI (§1.5), and nothing exposes history or
clipboard contents without the user acting in the owner's UI.

## 11. Action catalog

| Action | App | Accepts | Produces | Effects | Interactive | One-shot |
|---|---|---|---|---|---|---|
| `look.preview` | Look | `file/*`, `file/*[]`, `folder/reference`, `text/url` | — | opens-ui | yes | no |
| `look.inspect` | Look | `file/*`, `folder/reference` | `structured/file-info` | — | no | yes |
| `look.preview_selection` | Look | — | `file/*[]` with `options.resolveOnly` (the selection, no UI) | opens-ui | yes | no |
| `lens.capture` | Lens | — | `file/image`, `screen/region` | opens-ui | yes | no |
| `lens.capture_and_act` | Lens | — | — | opens-ui | yes | no |
| `lens.analyze` | Lens | `file/image` | — | opens-ui | yes | no |
| `lens.recognize` | Lens | `file/image`, `text/plain` | `structured/findings`, `text/plain` | — | no | yes |
| `lens.pin` | Lens | `file/image` | — | opens-ui | yes | no |
| `box:<tool-id>` (`#preset`) | Box | per catalog | per catalog | per catalog | no | yes |
| `box.open` | Box | `*` | — | opens-ui | yes | no |
| `box.pipeline.run` | Box | per pipeline | per pipeline | union of nodes | first node may be | if the first node isn't |
| `box.pipelines` | Box | — | `structured/pipelines` | — | no | yes |
| `clipboard.add` | Clipboard | `text/*`, `file/image`, `file/any[]` | — | sends-to-device | no | no |
| `clipboard.pick` | Clipboard | — | `text/*`, `file/*` | opens-ui | yes | no |
| `clipboard.devices` | Clipboard | — | `structured/devices` | — | no | no |
| `wheel.add_action` | Wheel | `text/url`, `text/plain;hint=command`, `file/*`, `structured/arcade-action` | — | persists, opens-ui | yes | no |
| `wheel.show` | Wheel | — | — | opens-ui | yes | no |
| `shelf.add` | Shelf | `file/*`, `file/*[]`, `folder/reference`, `text/plain`, `text/url`, `text/rich` | — | persists | no | no |
| `shelf.show` | Shelf | — | — | opens-ui | yes | no |
| `shelf.pick` | Shelf | — | `file/*[]`, `folder/reference`, `text/plain`, `text/url` | opens-ui | yes | no |
| `find.search` | Find | `text/plain` (the query), or `options.query` | `file/*[]`, `folder/reference` | — | no | yes |
| `find.show` | Find | —, `text/plain`, `file/*`, `folder/reference` | — | opens-ui | yes | no |
| `tools.install` | Tools | `text/plain` (an app ID), or `options.app` | — | opens-ui (the user confirms in Tools) | yes | no |

Each app documents its exposed actions in its own repository. Shelf omits
`launch.invoke`: stopped noninteractive additions use `launch.background` and
are persisted by the resident process. Find's `find.search` answers one-shot
from its saved index (no frecency, no content search); `find.show` opens Find
with a query, a folder scope (`in:`), or one file selected ("Reveal in Find").

## 12. Conformance

`spec/vectors/` holds wire messages and version negotiation (`wire.json`),
content matching and file kinds (`content.json`), standard error messages
(`errors.json`), manifests (`manifest.json`) and accelerator normalization
(`accelerators.json`). Additions cover optional requests/results/errors
(`methods.json`), tray-host crash/restart/startup/exclusion/Link-off sequences
(`trayhost.json`), valid/invalid receipts (`receipts.json`), shortcut documents,
sheets and Markdown (`shortcuts.json`), and Windows isolated PATH identity
(`windows-path-identity.json`). Rust (`cargo test`) and Qt (`qt/tests`) run
all of them; the stdlib Python validator runs the shortcut/accelerator vectors.
Qt also tests native receipt/install helpers, bidirectional optional-method
interop with Rust, and its watcher against the Rust fake Tools host. Installer
CI exercises Inno and NSIS silently, including uninstalling an old copy after
a successor install. These tests use temporary paths and isolated registry keys.
`arcade-link mock` is a scriptable fake app for testing a consumer without
building any other app.
