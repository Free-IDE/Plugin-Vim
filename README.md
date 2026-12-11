# Plugin-Vim

Plugin-Vim **0.2.0** adds per-editor Normal, Insert, and character Visual modes to FreeIDE, with an editable HuxerUI settings page and a clickable mode status item. Vim is enabled by default. This is a focused MVP, not full Vim compatibility.

This release requires the matching **FreeIDE 0.2.0 host and SDK export**, editor-extension contract v3, status-bar and settings-page contracts, and shared HuxerUI 0.5.5 with the same build configuration and C++ ABI. Until that SDK is exported, there is no supported older SDK substitute. The native editor contract remains v3; the distribution change does not introduce an editor ABI revision.

Distribution uses upstream PluginKit **`.hpk` bundles only**. Old `.fpk` packages and earlier FreeIDE hosts are unsupported. Rebuild from source against the new SDK; there is no old-package fallback or conversion path. Existing historical release artifacts are not modified.

The initial distribution target is **Windows x64, MSVC C++ ABI**. Linux and macOS packages await explicit desktop host enablement and validation. Android is unsupported. Production builds depend only on the exported FreeIDE plugin SDK and matching HuxerUI SDK, with no host, CodeEditor, private headers, or archive libraries linked into the plugin.

## Implemented behavior

All normal actions have editable bindings in Settings → Vim. These are the defaults:

| Area | Behavior |
| --- | --- |
| Modes | Normal on attachment; `i/a/I/A/o/O` enter Insert; `v` toggles character Visual; Escape returns to Normal |
| Status | Per-editor `NORMAL` / `INSERT` / `VISUAL`, left side at priority 100; click for checked Enable/Disable Vim mode actions; `Vim: OFF` stays clickable |
| Motions | `h/j/k/l`, arrows, `0`, `^`, `$`, Home/End; `w/b/e`; `gg`, `G`, `Ngg`, `NG`; logical lines without soft-wrap navigation |
| Counts | Motions, delete/yank operators and operator motions multiply (`2d3w`); `x`, `dd`, `yy`, `p`, undo/redo; capped at 10,000 |
| Operators | `d`/`y` with supported motions; doubled operator handles logical lines; final `w` on a line's last word preserves the line break |
| Editing | `x`, `dd`, `dw`, private character/line registers, `p` after cursor/current line, `u`, Ctrl+R |
| Visual | Inclusive character selection, supported motions, `d`/`y`, forward and backward selections |
| Input and IME | Normal/Visual consume unknown unmodified printable and editing keys; Insert delegates native input except Escape; Normal disables native text input; Escape cancels composition through the façade |
| Host shortcuts | Ctrl+S and Meta shortcuts pass through; Ctrl+R belongs to Vim in Normal/Visual by default |
| Undo | One Replace call per Vim delete/paste/open command; native Insert undo grouping belongs to the host |
| Unicode | UTF-8 strings and UTF-16 coordinates; scalar-safe movement; supported combining marks, variation selectors, emoji modifiers, ZWJ sequences and regional-indicator pairs; CR/LF/CRLF logical breaks |
| Lifetime | Read-only edits reject; detached façades and stale status callbacks are inert; mode, pending counts and registers are isolated per mount |
| Settings | Enable toggle, action fields, validation, reset draft, save/reload errors, atomic private persistence and immediate updates to all mounted editors |

Word motions use ASCII word/punctuation classes and treat non-ASCII characters as word characters. Full Unicode word/grapheme segmentation is not implemented. Other omissions include `:` commands, search, macros, named registers, clipboard integration, dot repeat, text objects, change/replace operators, block/line Visual mode, preferred vertical columns and Vim indentation. Counts before Insert/open/Visual entry are consumed without repeating insertion. Paste is limited to 16 MiB. Registers do not change the system clipboard.

## Settings and persistence

Settings → Vim uses actual HuxerUI TextField, Switch and Button components in a ScrollView. Edit the draft and press **Save** to validate, atomically replace the private configuration, and publish it to every editor instance. **Reset defaults** changes the draft until saved. **Reload saved** discards draft changes and reports malformed/inaccessible data while retaining the last valid configuration.

Bindings accept a printable ASCII character, a repeated sequence such as `gg`, or `<C-r>`. Delete/yank require single-character bindings; doubling that key performs the line operation. Digits 1–9 remain counts, `0` remains line start, and Escape is fixed. Duplicate bindings, sequence-prefix conflicts and doubled-operator conflicts are rejected. Other Ctrl/Alt/Meta shortcuts remain available to the host.

The private `vim.conf` lives under `PluginContext::DataDirectory`, never the workspace. Its stable UTF-8 format starts with `freeide-vim=1`, then `enabled=1` or `enabled=0` and sorted action-ID/key pairs. A missing file uses defaults. Saves write a sibling temporary file and atomically replace the destination (MoveFileExW with replace/write-through on Windows); this does not guarantee durability through every power-loss scenario.

The UI-thread-only store is shared by normalized absolute data-directory path. Save/reload notifies weak editor subscriptions, clears partial commands and Visual state, updates menu checks, and enters Normal or restores native input when disabled. Observers are copied before iteration and unsubscribed on detach. Recursive persistence during notification is rejected.

The public editor-scoped status registration has local identity `mode`. Its checked popup choices change the shared enabled preference, including on read-only documents. Save failure retains the old preference and appears in the tooltip. Callback copies become inert after detach, reattachment, or destruction; live registrations are removed on detach.

## Standalone Windows build and bundle

First obtain the complete matching FreeIDE 0.2.0 SDK export. It must contain the public editor/status/settings headers, `PluginKit.cmake`, `PluginKitHostTool.cmake`, `cpp-abi.txt`, PluginKit license, and SDK-root `hpk.exe` (or native `hpk` for a native non-Windows test SDK). CMake rejects incomplete exports. Do not patch in host headers or use older SDK files.

```sh
cmake -S . -B build-windows -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=/opt/codeeditor-windows/windows-x64.cmake \
  -DHUXERUI_HOME=/opt/huxerui-sdk/0.5.5-windows/huxerui-sdk-0.5.5-windows-x86_64 \
  -DFREEIDE_PLUGIN_SDK=/tmp/freeide-native-win-sdk/plugin-sdk/FreeIDE/Release
cmake --build build-windows --target freeide-vim-package
```

The toolchain path illustrates the local cross-build environment; on Windows use matching MSVC x64 tools. PluginKit stages a schema-1 directory package under `build-windows/packages/freeide-vim/Release`, selecting `windows-x86_64-msvc` and the SDK C++ ABI. The plugin embeds an exact ABI assertion. CMake stages MIT/PluginKit notices alongside the directory package; the upstream bundler currently selects only the manifest, library and supported resources, so distribute those notices as sidecar files with the `.hpk`.

Use the **upstream native hpk tool** from that SDK to create the installable bundle:

```sh
mkdir -p dist
hpk bundle build-windows/packages/freeide-vim/Release \
  --output dist/vim-0.2.0-windows-x86_64.hpk
cmake -E copy_if_different build-windows/packages/freeide-vim/Release/LICENSE dist/LICENSE
cmake -E copy_if_different build-windows/packages/freeide-vim/Release/LICENSE-Lib-PluginKit.txt dist/LICENSE-Lib-PluginKit.txt
```

Here `hpk` means the SDK-root tool: invoke its full `hpk.exe` path on Windows, or through the environment's Windows executable runner when cross-building. Do not substitute a custom archive writer or an older packer. The tool creates the native bundle index and payload; this repository does not implement archive creation. Install the resulting `.hpk` in the matching FreeIDE 0.2.0 host.

## Tests

The engine/config fake-session tests exercise Unicode motions, counts and multiplied operators, registers, one-step undo, native Insert delegation, composition cancellation, Visual selections, read-only rejection, separate mounts, detach safety, mode status callbacks, binding validation, live remapping, persistence and failure paths. Use a native compiler and matching public headers:

```sh
cmake -S . -B build-tests -G Ninja \
  -DVIM_BUILD_PLUGIN=OFF -DVIM_BUILD_TESTS=ON \
  -DHUXERUI_HOME=/path/to/native/huxerui-sdk \
  -DFREEIDE_PLUGIN_SDK=/path/to/exported/freeide-0.2.0-sdk
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

These tests do not link a host, CodeEditor or HuxerUI runtime; HuxerUI only supplies public headers.

Native windowless UI tests load the actual plugin/settings page through the matching public PluginKit runtime and shared HuxerUI testing SDK. They await manager-instance `InspectPackage` and `InstallPackage`, pass the returned `PackageApproval`, mount only after setup completes, and unmount before releasing the extension handle and awaiting shutdown. They cover defaults, editing bindings, toggle, validation failures, reload, reset and profile reopening.

```sh
cmake -S . -B build-ui-tests -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DVIM_BUILD_PLUGIN=OFF -DVIM_BUILD_UI_TESTS=ON \
  -DHUXERUI_HOME=/path/to/native/shared-huxerui-testing-sdk \
  -DFREEIDE_PLUGIN_SDK=/path/to/matching/native/freeide-sdk \
  -DVIM_UI_PLUGINKIT_LIBRARY=/path/to/matching/public/pluginkit-runtime
cmake --build build-ui-tests
ctest --test-dir build-ui-tests --output-on-failure
```

When manually importing a static PluginKit runtime, pass its exact matching archive dependencies as a semicolon-separated `-DVIM_UI_ARCHIVE_LIBRARIES=...` list. This option links only the native UI test runner; production plugin builds do not use those libraries. An existing public `HuxerUI::PluginKit` target should propagate its own dependencies instead.

The native UI fixture does not enable another distribution platform. Windows compilation/bundling and windowless tests do not prove interactive editor, IME, or settings behavior; perform those checks in the matching Windows host before claiming interactive verification.

## License

MIT, retaining FreeIDE's HuxerUI copyright. Distribute the plugin's `LICENSE` and selected SDK's `LICENSE-Lib-PluginKit.txt` as sidecar legal assets with the native bundle. The upstream bundler does not preserve arbitrary package-root notice files.
