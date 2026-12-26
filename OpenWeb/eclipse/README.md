# OpenWeb Eclipse / Blink boundary

This directory is the host-side integration surface for the Chromium/Blink
engine used by OpenWeb. Eclipse owns the Chromium process/event loop (e.g.
`chromium-launcher` running headless Chromium with a CDP bridge) and installs
its script evaluator, page loader, event pump, and shutdown callback with
`openweb_blink_adapter_install()`.

After installation, OpenWeb uses `openweb_blink_adapter_start()` for page
loads and `openweb_blink_adapter_pump()` from the host event loop. Script
execution is routed into Jengine's Blink/Chromium backend (Jengine delegates
to the registered host bridge; the native evaluator is the in-kernel fallback).

The CodeOS kernel and the small Jengine native evaluator do not embed
Chromium/Blink. Until a verified Chromium/Blink host is installed, selecting
the Blink backend returns `JENGINE_BACKEND_UNAVAILABLE` and OpenWeb remains on
its litehtml/text path.

`openweb_gecko_adapter.*` are legacy compatibility names that map to the
Blink adapter.
