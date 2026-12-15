pragma ComponentBehavior: Bound
import QtQuick

// The shortcut recorder (STANDARD §5.1, SPEC §8.5). Shows `sequence`
// ("Ctrl+Alt+S") as key chips; click or Enter records ("Press keys…"); Esc
// cancels; Backspace or Delete clears when `allowEmpty`. A modifier other than
// Shift is required except for standalone keys (F1–F24, Print, Pause, Insert,
// Menu, media keys). `captured(sequence)` fires with a valid canonical chord:
// check conflicts with `ArcadeLink::Hotkeys::check()`, then set `conflict`,
// `canOverwrite` and `overwriteLabel` ("Take it from Find" or "Use anyway").
// The overwrite button appears only when `canOverwrite` is true; clicking it
// emits `overwrite()` (and `useAnyway()`). `note` is the desktop note from Link.
Column {
    id: root
    property string sequence: ""
    property string defaultSequence: ""
    property bool allowEmpty: false
    property string conflict: ""
    property bool canOverwrite: true
    property string overwriteLabel: "Use anyway"
    property string error: ""
    property string held: ""
    property string note: ""
    property bool recording: false
    readonly property bool mac: Qt.platform.os === "osx" || Qt.platform.os === "macos"
    readonly property bool win: Qt.platform.os === "windows"
    signal captured(string sequence)
    signal cleared()
    signal resetRequested()
    signal overwrite()
    signal useAnyway()
    signal chooseAnother()
    spacing: Theme.space8
    width: parent ? parent.width : 360

    onRecordingChanged: if (recording) error = ""

    // "Ctrl+Alt+Slash" → display keys, in platform order and names.
    function displayKeys(seq) {
        if (!seq) return [];
        const parts = seq.split("+");
        const friendly = {
            "Slash": "/", "Minus": "-", "Equal": "=", "Comma": ",", "Period": ".",
            "Semicolon": ";", "Quote": "'", "Backquote": "`",
            "BracketLeft": "[", "BracketRight": "]", "Backslash": "\\",
            "Up": "↑", "Down": "↓", "Left": "←", "Right": "→"
        };
        if (mac) {
            const map = {
                "Ctrl": "⌃", "Alt": "⌥", "Shift": "⇧", "Super": "⌘", "Meta": "⌘", "Cmd": "⌘",
                "Enter": "↩", "Tab": "⇥", "Escape": "⎋", "Backspace": "⌫", "Delete": "⌦"
            };
            return parts.map(p => map[p] || friendly[p] || p);
        }
        if (win) {
            return parts.map(p => (p === "Super" || p === "Meta") ? "Win" : (friendly[p] || p));
        }
        return parts.map(p => p === "Meta" ? "Super" : (friendly[p] || p));
    }
    function displayHeld(h) {
        const parts = displayKeys(h);
        if (!parts.length) return "Press keys…";
        return mac ? parts.join("") + "…" : parts.join("+") + "+…";
    }
    function isModifierKey(k) {
        return k === Qt.Key_Control || k === Qt.Key_Shift || k === Qt.Key_Alt ||
               k === Qt.Key_Meta || k === Qt.Key_AltGr || k === Qt.Key_Super_L ||
               k === Qt.Key_Super_R || k === Qt.Key_Hyper_L || k === Qt.Key_Hyper_R;
    }
    function isStandaloneKey(name) {
        if (/^F\d+$/.test(name)) return true;
        const allowed = [
            "Print", "Pause", "ScrollLock", "Insert", "Menu",
            "VolumeUp", "VolumeDown", "VolumeMute", "MicMute",
            "MediaPlayPause", "MediaNext", "MediaPrevious", "MediaStop"
        ];
        return allowed.indexOf(name) >= 0;
    }
    function keyName(event) {
        const k = event.key;
        if (k >= Qt.Key_F1 && k <= Qt.Key_F24) return "F" + (k - Qt.Key_F1 + 1);
        if (k >= Qt.Key_A && k <= Qt.Key_Z) return String.fromCharCode(k);
        if (k >= Qt.Key_0 && k <= Qt.Key_9) return String.fromCharCode(k);
        const named = {};
        named[Qt.Key_Space] = "Space"; named[Qt.Key_Tab] = "Tab"; named[Qt.Key_Backtab] = "Tab";
        named[Qt.Key_Return] = "Enter"; named[Qt.Key_Enter] = "Enter";
        named[Qt.Key_Left] = "Left"; named[Qt.Key_Right] = "Right"; named[Qt.Key_Up] = "Up"; named[Qt.Key_Down] = "Down";
        named[Qt.Key_Home] = "Home"; named[Qt.Key_End] = "End"; named[Qt.Key_PageUp] = "PageUp"; named[Qt.Key_PageDown] = "PageDown";
        named[Qt.Key_Insert] = "Insert"; named[Qt.Key_Delete] = "Delete";
        named[Qt.Key_Print] = "Print"; named[Qt.Key_Pause] = "Pause"; named[Qt.Key_ScrollLock] = "ScrollLock";
        named[Qt.Key_Menu] = "Menu";
        named[Qt.Key_VolumeUp] = "VolumeUp"; named[Qt.Key_VolumeDown] = "VolumeDown"; named[Qt.Key_VolumeMute] = "VolumeMute";
        named[Qt.Key_MicMute] = "MicMute";
        named[Qt.Key_MediaTogglePlayPause] = "MediaPlayPause"; named[Qt.Key_MediaPlay] = "MediaPlayPause";
        named[Qt.Key_MediaNext] = "MediaNext"; named[Qt.Key_MediaPrevious] = "MediaPrevious"; named[Qt.Key_MediaStop] = "MediaStop";
        named[Qt.Key_Comma] = "Comma"; named[Qt.Key_Less] = "Comma";
        named[Qt.Key_Period] = "Period"; named[Qt.Key_Greater] = "Period";
        named[Qt.Key_Slash] = "Slash"; named[Qt.Key_Question] = "Slash";
        named[Qt.Key_Semicolon] = "Semicolon"; named[Qt.Key_Colon] = "Semicolon";
        named[Qt.Key_Apostrophe] = "Quote"; named[Qt.Key_QuoteDbl] = "Quote";
        named[Qt.Key_BracketLeft] = "BracketLeft"; named[Qt.Key_BraceLeft] = "BracketLeft";
        named[Qt.Key_BracketRight] = "BracketRight"; named[Qt.Key_BraceRight] = "BracketRight";
        named[Qt.Key_Minus] = "Minus"; named[Qt.Key_Underscore] = "Minus";
        named[Qt.Key_Equal] = "Equal"; named[Qt.Key_Plus] = "Equal";
        named[Qt.Key_QuoteLeft] = "Backquote"; named[Qt.Key_AsciiTilde] = "Backquote";
        named[Qt.Key_Backslash] = "Backslash"; named[Qt.Key_Bar] = "Backslash";
        named[Qt.Key_Exclam] = "1"; named[Qt.Key_At] = "2"; named[Qt.Key_NumberSign] = "3";
        named[Qt.Key_Dollar] = "4"; named[Qt.Key_Percent] = "5"; named[Qt.Key_AsciiCircum] = "6";
        named[Qt.Key_Ampersand] = "7"; named[Qt.Key_Asterisk] = "8";
        named[Qt.Key_ParenLeft] = "9"; named[Qt.Key_ParenRight] = "0";
        return named[k] || "";
    }
    function sequenceFor(event) {
        const name = keyName(event);
        if (!name) return "";
        const m = event.modifiers;
        // Qt swaps Control and Meta on macOS: ControlModifier is ⌘ there.
        const ctrl = mac ? (m & Qt.MetaModifier) : (m & Qt.ControlModifier);
        const sup = mac ? (m & Qt.ControlModifier) : (m & Qt.MetaModifier);
        const parts = [];
        if (ctrl) parts.push("Ctrl");
        if (m & Qt.AltModifier) parts.push("Alt");
        if (m & Qt.ShiftModifier) parts.push("Shift");
        if (sup) parts.push("Super");
        const strong = parts.some(p => p !== "Shift");
        if (!strong && !isStandaloneKey(name)) return "";
        parts.push(name);
        return parts.join("+");
    }
    function missingModifierHint() {
        if (mac) return "Include Control, Option or Command, or use a function key.";
        if (win) return "Include Ctrl, Alt or Win, or use a function key.";
        return "Include Ctrl, Alt or Super, or use a function key.";
    }

    Row {
        spacing: Theme.space10
        Rectangle {
            id: field
            width: Math.max(140, chips.implicitWidth + Theme.space8 * 2)
            height: Math.max(Theme.control, chips.implicitHeight + Theme.space2 * 2)
            radius: Theme.radiusSm
            color: Theme.panel
            border.color: root.recording ? Theme.accent : Theme.lineStrong
            activeFocusOnTab: true
            Accessible.role: Accessible.Button
            Accessible.name: root.recording ? "Press keys" : "Shortcut " + (root.sequence || "none")
            Accessible.onPressAction: root.recording = true
            Rectangle {
                visible: root.recording
                anchors.fill: parent
                anchors.margins: -3
                radius: parent.radius + 3
                color: "transparent"
                border.width: 3
                border.color: Theme.accentSoft
                z: -1
            }
            FocusRing { visible: field.activeFocus && !root.recording; controlRadius: Theme.radiusSm }
            Row {
                id: chips
                x: Theme.space8
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space6
                KeyCombo {
                    visible: !root.recording && root.sequence !== ""
                    keys: root.displayKeys(root.sequence)
                    anchors.verticalCenter: parent.verticalCenter
                }
                Label {
                    visible: root.recording || root.sequence === ""
                    text: root.recording ? root.displayHeld(root.held) : "No shortcut"
                    kind: "control"
                    font.weight: 400
                    color: Theme.muted
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: { field.forceActiveFocus(); root.recording = true } }
            Keys.onPressed: function(event) {
                if (!root.recording) {
                    if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) { root.recording = true; event.accepted = true }
                    return;
                }
                event.accepted = true;
                if (root.isModifierKey(event.key)) return;
                if (event.key === Qt.Key_Escape && event.modifiers === Qt.NoModifier) { root.error = ""; root.recording = false; return }
                if ((event.key === Qt.Key_Backspace || event.key === Qt.Key_Delete) && event.modifiers === Qt.NoModifier) {
                    if (root.allowEmpty) { root.error = ""; root.recording = false; root.cleared() }
                    return;
                }
                const seq = root.sequenceFor(event);
                if (!seq) {
                    root.error = root.keyName(event) ? root.missingModifierHint() : "That key can't be a shortcut. Choose another.";
                    return;
                }
                root.error = "";
                root.recording = false;
                root.captured(seq);
            }
            onActiveFocusChanged: if (!activeFocus) root.recording = false
        }
        LinkButton {
            visible: root.defaultSequence !== "" && root.sequence !== root.defaultSequence
            text: "Reset to default"
            anchors.verticalCenter: parent.verticalCenter
            onClicked: root.resetRequested()
        }
    }
    Notice {
        id: conflictNotice
        objectName: "conflictNotice"
        visible: root.conflict !== ""
        tone: root.canOverwrite ? "warn" : "danger"
        text: root.conflict
        Button {
            objectName: "overwriteButton"
            visible: root.canOverwrite
            text: root.overwriteLabel || "Use anyway"
            small: true
            onClicked: {
                root.overwrite();
                root.useAnyway();
            }
        }
        Button {
            objectName: "chooseAnotherButton"
            text: "Choose another"
            variant: "ghost"
            small: true
            onClicked: {
                root.chooseAnother();
                field.forceActiveFocus();
                root.recording = true;
            }
        }
    }
    Notice {
        id: errorNotice
        objectName: "errorNotice"
        visible: root.error !== ""
        tone: "warn"
        text: root.error
    }
    Label {
        visible: root.note !== ""
        width: parent.width
        text: root.note
        kind: "small"
        color: Theme.muted
        wrapMode: Text.Wrap
    }
}
