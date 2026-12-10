# Plugin-Vim contributor notes

- This is an independent desktop FreeIDE native plugin. Depend only on the published/exported FreeIDE plugin SDK and matching HuxerUI SDK. Never include or link FreeIDE core, CodeEditor implementation, or private host headers in plugin build configuration.
- The required editor-extension v3, status-bar item, and settings-page contracts are in the unpublished next FreeIDE SDK. Released SDK 0.1.0 and earlier v1/v2 editor-extension preview builds are insufficient. Keep compatibility claims and build instructions honest.
- Publish the Vim mode through EditorSession::PublishStatus using local id `mode`. Keep status callbacks mount-scoped and inert after detach/re-attach/destruction. Remove live registrations on detach; the host clears invalidated sessions before unloading.
- Keep Vim state per editor mount. Share only the configuration store by plugin data directory. All façade calls happen on the UI thread; detach must release state safely.
- Use UTF-16 coordinates for the editor façade and UTF-8 strings for text. Preserve complete scalar boundaries and supported combining clusters.
- Keep each Vim delete/paste/open command to one Replace call so host undo groups it into one step. Native Insert mode uses the host input and undo behavior.
- Validate bindings before saving. Save atomically under PluginContext::DataDirectory, then publish the shared config revision and notify weak UI-thread observers so every live editor immediately updates typing and menu checks. Copy observers before iteration, unsubscribe on detach, and reject recursive persistence during notification. Never persist plugin preferences in workspace files.
- Keep Windows x64 as the only initial package target. Do not generate Android artifacts. Enable future desktop targets only after FreeIDE enables their host support.
- Run the fake-session tests for meaningful engine changes and compile the actual Windows plugin/settings UI against the exact SDK export. Do not claim interactive verification unless performed.
- Do not create commits, remotes, pushes, or releases without the user's explicit request.
