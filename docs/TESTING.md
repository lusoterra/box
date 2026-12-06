# TESTING - box

## Build / test

- Configure + compile: `cmake -B build -DCMAKE_BUILD_TYPE=Release` then
  `cmake --build build -j"$(nproc)"` -> `build/box`.
- Tests: `ctest --test-dir build --output-on-failure`; single case:
  `ctest --test-dir build -R <name>`.
- Run from the build tree: `./build/box [ROOT]`.
- Install: `cmake --install build` (prefix set at configure time);
  uninstall by removing the paths listed in `build/install_manifest.txt`.
- Do NOT build in doc-writing sessions unless asked (read-only + docs).

## Fast dev builds

- `scripts/dev-build.sh` configures `build-dev/` as Debug with
  `-O0 -g1`, Ninja + `ld.lld` when installed, `BUILD_TESTING=OFF`, and
  builds only the `box` target. No optimisation flags leak into the
  release/PKGBUILD build.
- Rebuild after a source edit:
  `cmake --build build-dev --target box -j"$(( $(nproc) / 2 ))"` (or
  `ninja -C build-dev -j4 box`). A no-op build is instant; a single
  `mainwindow.cpp` rebuild is ~20 s instead of ~38 s at `-O3`.
- `JOBS=8 scripts/dev-build.sh` uses all cores for one run if you do not
  need the half-core default.
- Install `ccache` and rerun the script to enable the compiler launcher;
  clean rebuilds and branch switches then reuse object files. The cache
  lives in `<repo>/.ccache` (gitignored) through
  `scripts/ccache-local.sh`, never in the global `~/.cache/ccache`: both
  `scripts/dev-build.sh` and `scripts/install-latest.sh` configure the
  wrapper as `CMAKE_C/CXX_COMPILER_LAUNCHER`. A manually configured
  build tree can do the same with
  `-DCMAKE_CXX_COMPILER_LAUNCHER="$PWD/scripts/ccache-local.sh"`.
  The wrapper also sets
  `sloppiness = include_file_mtime,time_macros`: AUTOMOC touches headers on
  every build, and without it every "hit" is a preprocessed hit that still
  parses all the Qt headers (~10 s per TU instead of ~0.1 s).
- `scripts/install-latest.sh` defaults to `build/` + CMake `Release` and
  builds only the `box` target (tests are not needed to install). Override
  with `BOX_BUILD_TYPE=Debug`, `BOX_BUILD_DIR=build-dev`, `BOX_PREFIX=…`.
- Fatal signals write a crash report to `box-crash.log` next to `box.log`
  (`~/.local/share/box/box-crash.log` by default), then re-raise so
  `coredumpctl` still captures a core. The report includes the signal,
  fault address, PID/TID/thread name, registers, a libunwind stack walk
  from the saved signal frame (when libunwind is available) plus a
  frame-pointer/raw-stack fallback, and a short pointer to
  `box-crash-maps.log` (the full `maps`, kept separate so the main
  report stays readable); every frame is printed as `module+0xoffset`,
  so `scripts/symbolize-crash.py <log>` resolves it (or use
  `addr2line -C -f -i -p -e <module> 0x<offset>`). Attach the log to
  crash reports.
- Tests live in the normal `build/` tree. To use tests in the dev tree,
  reconfigure it without `-DBUILD_TESTING=OFF` (or run
  `cmake --build build-dev --target test_favdb` after re-enabling).
- App code is compiled once into the `box_core` static library
  (top-level `CMakeLists.txt`); `box` and every `tests/test_*` executable
  just link it. Each test source list therefore has only its own
  `tests/*.cpp` - never add `../src/...` entries to `tests/CMakeLists.txt`,
  that recompiles the app once per test (the reason a full test build used
  to take ~10x longer than the app build).

`test_dedup` covers the pHash/JPEG tolerance, family/type grouping,
`dedup.db` caching/pruning and a real archive scan; the GUI suite opens
the dialog, scans exact copies, and exercises archive + Hydrus deletion
(trash, sidecars, hydrus.db row).

## First-launch offline check

- `test_gridwindow::firstLaunchStaysOffline` builds a `MainWindow` with
  fresh `XDG_*` temp dirs, waits, and asserts `NetworkPolicy::allowed()`
  is still false, no `webprofile` exists and no favicon was cached.
- For an end-to-end check, preload a tiny `connect()`/`getaddrinfo()`
  logger and run an offscreen build with empty XDG dirs for ~10 s: the
  log must stay empty. Example probe source lives in
  `/tmp/opencode/netprobe/probe.c` during a manual session; rebuild with
  `gcc -shared -fPIC -o probe.so probe.c -ldl` and set
  `LD_PRELOAD=$PWD/probe.so CONNLOG=$PWD/conn.log`.
- `test_settings` covers the `classify/backend|auto|custom*` round-trip
  and the `hydrus/tagLookups|tab` split with its legacy `hydrus/enabled`
  migration;
  `test_tagtypes` proves off/hydrus never fetch and that
  gelbooru-without-credentials and a bad custom URL report an error
  instead of falling back; `test_hydrusstore` checks the local
  namespace dictionary; `test_gridwindow::tagsPreferencesBuild` opens
  the Tags page and the backend combo.

## e-shuushuu + engine detection

- `test_shuushuu` covers the image mapper (tag types, md5, URLs), the
  tag-ID search URL, tag-name/alias resolution and a full two-step
  preflight against a local HTTP server (`/api/v1/tags` then
  `/api/v1/images`).
- `test_enginedetect` feeds fake probe bodies for every engine and checks
  the order/signatures (e-shuushuu, e621, Danbooru, AnimePictures,
  HyBooru, Philomena, Booru-on-Rails, Shimmie, Szurubooru, Moebooru,
  Gelbooru, Nuuru), the known-hostname fast path (zero fetches, scheme-
  less input, Szuru `/booru` subpath) plus the unknown-host case.

## GenAI metadata + tags

- `test_genaimetadata` builds synthetic PNG tEXt/zTXt/iTXt, JPEG
  COM/EXIF and WebP EXIF files in memory and checks A1111, NovelAI,
  ComfyUI, HuggingFace Space, InvokeAI, SwarmUI, TensorArt, Stability
  Matrix, Fooocus/Ruined Fooocus, Easy Diffusion, Draw Things, KusArt and
  Dezgo parsing, dimensions, LoRAs, upscalers, character prompts,
  empty/unrecognised and corrupt inputs.
- `test_genaitags` covers attention/weight stripping, explicit
  `artist:`/`character:` namespaces, multiword vocabulary matching,
  model/lora tokens, negative-prompt exclusion, dedupe, the GenAI
  `dropArtist` demotion, `promptCandidates` phrase recovery and
  search-only prompt words.
- `test_genaistore` covers `genai.db` insert/update/remove, manual tag
  preservation, `Record::toPost` buckets/search tokens, tag-derived
  ratings and the
  `<sha256>.json` sidecar round-trip.
- `test_gridwindow::genaiTabStaysIsolated` seeds `genai.db` + media,
  opens the tab, checks the MODEL/CHARACTER/GENERAL sidebar, icon, No
  metadata filter and that no favourite row is created.
  `genaiImportCopiesApprovedFile` imports a synthetic A1111 PNG with
  review off, then checks the copied media, sidecar, DB metadata and tags.
  `gallerySpoilerPaint` and `viewerSpoilerBlur` prove the blur/dim paint
  differs from the normal render and that revealing restores it.
  `downloadsClassifyLocalPosts` scans a real Downloads sidecar, applies
  seeded classifier verdicts and checks the viewer's post buckets.
  `homeButtonsAppliedAtBoot` checks the welcome hidden-button list at
  startup.

## Ugoira originals
- `test_ugoira` covers detection, `animation.json` delays, eager unzip
  and encode, plus the online viewer's lazy `listFrames`/`decodeFrame`
  path (one frame decoded at a time) and the no-JSON 83 ms fallback
  (12 fps, 24 fps on twos).
- `test_remotesource::zipMediaSniff` keeps ZIP magic (`PK\x03\x04`,
  empty/spanned) accepted as media so `application/zip` ugoira originals
  are not mistaken for wall pages.

## Box Share web UI

- `test_shareserver::rootServesTheSharePage` checks `/` and `/index.html`
  return HTML and that the embedded `:/share/index.html` resource is
  present when `web/dist/index.html` was embedded.
- The file is committed as a single built page; after frontend changes run
  `npm ci && npm run build` in `web/` and commit `web/dist/index.html`.
  CMake prints a status line and falls back to the plain API page when the
  file is missing, so a source tree without it still builds.
- `test_gridwindow` starts the server from the dialog and checks the red
  `LIVE` badge and its web/API tooltip.

## Test layout

- One binary per file: `add_unit_test(name sources...)` in
  `tests/CMakeLists.txt:5-16`; each `add_unit_test(test_X test_X.cpp ...)`
  = one `ctest` case (`tests/CMakeLists.txt:30-70`).
- Conventions (`tests/CMakeLists.txt:1-2`): Qt Test, headless
  (`QCoreApplication` only), temp dirs, no network.
- Remote tests link the split set (`REMOTE_SOURCES`, `:20-28`):
  `sitequirks` + `booruengine` + 6 engine impls + `remotesource.cpp`.
- Files: `test_cachejanitor/downloadplan/explicittags/favdb/favicon/
  filehash/hydrus/hydrusstore/index/losnimport/metaparser/mediafilter/metatext/queryor/
  remotesource/scanner/security/settings/sharecatalog/shareserver/sidecarrefresh/tagsuggest/
  tagtypes/thumbloader` + `check_translations.py` (ctest case,
  `:72-78`). ViewerPage meta tail (notes bodies, comment expand layout,
  commentary preview/popup) lives in `test_metathread`.
- Fixtures: `tests/files/` (wired via `TESTFILES_DIR` for thumbloader,
  `:56-58`); `losn-sample.db` at repo root for LOSN import shapes.

## Headless GUI verification

- `Xvfb` installed: run GUI harnesses under `xvfb-run` (real graphical
  session); or `QT_QPA_PLATFORM=offscreen` for widget logic without painting.
- Wayland-specific harnesses can use a nested headless compositor:
  `XDG_RUNTIME_DIR=/tmp/... kwin_wayland --virtual --socket box-test
  --width 1920 --height 1080`, then run with
  `WAYLAND_DISPLAY=box-test QT_QPA_PLATFORM=wayland`. Windows stay inside
  the virtual compositor. For Xvfb runs force `QT_QPA_PLATFORM=xcb` too:
  Qt otherwise prefers the real Wayland session even when `DISPLAY=:99`
  is set, which pops test windows onto the user's desktop.
- Mini-harness pattern: compile a small `.cpp` with
  `g++ ... $(pkg-config --cflags --libs Qt6Widgets Qt6Test)` + run `moc`
  (`/usr/lib/qt6/moc`) on any `Q_OBJECT` header first; link only the
  needed `src/...` units (mirror the `tests/CMakeLists.txt` source lists).
- `main.cpp:32-36`: message boxes are suppressed on `offscreen` (stderr
  only) - safe to run CLI paths headless.
- Single-instance lock: harnesses that touch `MainWindow`/settings must use
  a temp `XDG_CONFIG_HOME`/`XDG_DATA_HOME`, never the real `~/.config/box`.

## QA scratch

- Use `/tmp/opencode/` for throwaway harnesses, screenshots, logs, test
  `.ini`/DBs (pre-approved temp root). Name runs distinctly; clean up large
  artifacts when done.
- Never write into the library under test; never touch the real
  `~/.config/box`, `~/.local/share/box`, `~/.cache/box` from tests.
