# Plugin-Vim

An independent native FreeIDE plugin with per-editor Normal, Insert, and character Visual modes, plus a registered HuxerUI settings page. Vim is enabled by default. This is a focused MVP, not a full Vim implementation.

**Requires the unpublished next FreeIDE plugin SDK with editor-extension contract v3, `freeide_status_bar.h`, and the corresponding updated desktop host. The released FreeIDE SDK 0.1.0 lacks the editor/settings contracts, and earlier v1/v2 editor-extension preview builds lack the current status popup ABI; neither can build or run this plugin. Rebuild earlier preview packages against the updated SDK.** There is no compatible released SDK version to download yet. No host or CodeEditor implementation is linked into this project.

The initial native package target is **Windows x64 with the MSVC C++ ABI**, using shared HuxerUI 0.5.5 and the matching FreeIDE SDK build/configuration. Linux and macOS packages await explicit FreeIDE desktop host enablement and validation. Android is unsupported and no Android artifact is produced.

## Feature matrix

Bindings below are defaults. All normal actions have editable fields in Settings → Vim.

| Area | Implemented behavior |
| --- | --- |
| Modes | Normal on attachment, `i/a/I/A/o/O` enter Insert, `v` toggles character Visual, Escape returns to Normal |
| Status bar | Per-editor `NORMAL` / `INSERT` / `VISUAL` item, left side at priority 100; click opens checked **Enable Vim mode** / **Disable Vim mode** actions. `Vim: OFF` remains clickable so Vim can be enabled again |
| Character/line motions | `h/j/k/l`, arrows, `0`, `^`, `$`, Home/End; logical lines, no soft-wrap navigation |
| Word motions | `w/b/e`; ASCII word/punctuation classes, non-ASCII characters treated as word characters |
| Document motions | `gg`, `G`, `Ngg`, `NG` |
| Counts | Motions, delete/yank operators and operator motions multiply (`2d3w`), `x`, `dd`, `yy`, `p`, undo/redo; capped at 10,000 |
| Operators | `d` and `y` with supported motions; repeated operator (`dd`, `yy`) handles logical lines; final `w` on a line's last word preserves the line break |
| Editing | `x`, `dd`, `dw`, internal character/line registers, `p` after cursor/current line, `u`, Ctrl+R |
| Visual | Inclusive character selection, supported motions, `d` and `y`, forward/backward selections |
| Input | Unknown unmodified printable and editing keys are consumed in Normal/Visual; mode-entry keys never insert themselves. Insert delegates native input except Escape |
| IME | Normal disables native text input. Escape cancels composition through the façade before leaving Insert |
| Host shortcuts | Ctrl+S and Meta shortcuts pass through; Ctrl+R belongs to Vim in Normal/Visual by default |
| Undo | Each Vim delete/paste/open command calls Replace once, giving one host undo step. Native Insert undo grouping belongs to the editor |
| Unicode | UTF-8 text, UTF-16 coordinates; no surrogate splitting; common combining mark blocks, variation selectors, emoji modifiers, ZWJ sequences and regional-indicator pairs kept together; CR, LF and CRLF recognized as logical line breaks, including mixed documents |
| Safety/lifetime | Read-only edit attempts reject; detached façades are inert; separate modes, pending counts and registers per mount |
| Settings | Enable toggle, all action fields, validation, reset draft, save/reload errors, atomic private persistence; every mounted editor receives changes immediately |

Not implemented: `:` commands, search, macros, registers selected by name, system clipboard integration, dot repeat, text objects, change/replace operators, block/line Visual, full Unicode word/grapheme segmentation, preferred vertical columns, Vim indentation, or full Vim compatibility. Counts before Insert/open/Visual entry are consumed but do not repeat insertion. Paste is limited to 16 MiB. Registers are private per editor and do not alter the clipboard.

## Settings and persistence

The registered page uses real HuxerUI TextField, Switch and Button components inside a ScrollView. Edit a draft and press **Save** to validate, atomically replace the private configuration, and publish it to all editor instances. **Reset defaults** changes the draft; press Save to persist. **Reload saved** reloads the private file and reports malformed or inaccessible data without replacing the current valid configuration.

Bindings accept a printable ASCII character, a repeated character sequence such as `gg`, or `<C-r>`. Delete and yank operators require single-character bindings; repeat that assigned key for line operations. Digits 1–9 remain count prefixes and `0` remains line start. Duplicate bindings, sequence-prefix conflicts and doubled-operator conflicts are rejected. Escape is fixed. Other Ctrl/Alt/Meta shortcuts remain available to the host.

Configuration is stored as `vim.conf` under **PluginContext::DataDirectory**, never the project directory. The stable UTF-8 format starts with `freeide-vim=1`, followed by `enabled=1` or `enabled=0` and sorted action-ID/key pairs. A missing file uses defaults; an invalid file reports an error and retains the current valid configuration. Saves write a sibling temporary file and atomically rename/replace it (Windows uses MoveFileExW with replace/write-through). This provides atomic replacement, not a guarantee against every power-loss scenario. The store is UI-thread-only, shared by normalized absolute data-directory path; settings callbacks retain their model safely while mounted.

The mode status item uses the public editor-scoped status registration API with local identity `mode`. Clicking it opens a popup with checked **Enable Vim mode** and **Disable Vim mode** choices, including when Vim is off. A choice atomically saves the shared preference; failures preserve the previous state and appear in the tooltip. It changes Vim's enabled preference rather than entering Insert. Read-only documents can change this preference without editing text. Callback copies become inert after detach, reattachment, or destruction, and live registrations are removed on detach.

A successful configuration save or reload immediately notifies all mounted editors on the UI thread, clears partial commands/Visual state, updates menu checkmarks, and enters Normal (or restores ordinary native input when disabled). Weak subscriptions expire with their editor mount, and copied notification lists permit safe unsubscription during callbacks. This makes toggling and remapping take effect without reopening documents. Normal/Visual typing suppression is owned by the façade and restored on detach.

## Standalone Windows build

Export the next SDK from the updated host first, then use that exact directory. Do not patch in private host headers or substitute published SDK 0.1.0. The CMake configuration fails early for incomplete exports and unsupported plugin targets.

```sh
cmake -S . -B build-windows -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=/opt/codeeditor-windows/windows-x64.cmake \
  -DHUXERUI_HOME=/opt/huxerui-sdk/0.5.5-windows/huxerui-sdk-0.5.5-windows-x86_64 \
  -DFREEIDE_PLUGIN_SDK=/tmp/freeide-main-win/plugin-sdk/FreeIDE/Release
cmake --build build-windows --target freeide-vim-package
```

Create a local installable archive from the generated package directory:

```sh
mkdir -p dist
python3 /tmp/freeide-main-win/plugin-sdk/FreeIDE/Release/pack_fpk.py \
  build-windows/packages/freeide-vim/Release \
  dist/vim-0.1.1-windows-x86_64.fpk
```

The toolchain path is an example of the local cross-build environment, not a project dependency; on Windows configure with the matching MSVC x64 toolchain. PluginKit packages the schema-1 manifest with `windows-x86_64-msvc` and the selected SDK C++ ABI. The build embeds an exact C++ ABI assertion and includes MIT and PluginKit notices. No FreeIDE host build, FetchContent, core libraries or private include paths are part of this plugin build.

## Tests

The engine is pure C++ over the public EditorSession façade and HuxerUI key-event types. Fake-session tests exercise UTF-8/UTF-16 astral and combining motions, emoji sequences, word/line/document motions, counts and multiplied operators, internal linewise registers, one-step undo, native Insert delegation, Escape/composition, Visual selections, read-only rejection, separate mounts, detached façades, mode status updates/clicks/stale callbacks, duplicate/conflicting keys, toggle/live remapping, save/reload and error paths.

Use a native desktop compiler and matching public SDK headers:

```sh
cmake -S . -B build-tests -G Ninja \
  -DVIM_BUILD_PLUGIN=OFF -DVIM_BUILD_TESTS=ON \
  -DHUXERUI_HOME=/path/to/native/huxerui-sdk \
  -DFREEIDE_PLUGIN_SDK=/path/to/exported/next/freeide-sdk
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

Tests do not link the host, CodeEditor, or HuxerUI runtime; HuxerUI is used only to locate public headers. A Windows cross-build validates compilation/package generation, not interactive behavior. Interactive FreeIDE editor/IME and settings-page verification must be performed in the matching updated Windows host.

## License

MIT. The license text is copied unchanged from FreeIDE's actual MIT license, retaining its HuxerUI copyright. PluginKit's license is included in the native package from the selected SDK.
