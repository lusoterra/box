# ARCHITECTURE - box (booru client, Qt6 C++)

Native C++/Qt6 client for local image archives, online boorus and a
local Hydrus library. Local archives are read-only; downloads + favourites
feed back into offline browsing. The Hydrus tab is a separate, isolated
library (`hydrus.db` + a Hydrus media folder) that never touches the
booru favourites/downloads/scan caches. Entry: `src/main.cpp:40` (`box`,
single-instance via `session.lock`; a second launch hands its root
path over a per-user `QLocalServer` and raises/activates the live window
instead of just exiting).

- Process/thread model: one GUI-thread process (second copy hands off,
  `src/main.cpp`). Close is instant: `closeEvent` (`mainwindow.cpp`)
  hides + blanks the stage first, cancels scans/downloads/fetchers/thumb
  work, then persists - teardown waits never hold the event open.
  - `Scanner::scan` is blocking, run via `QtConcurrent::run`
    (`src/library/scanner.h:26`); progress via signals on owner.
  - `ThumbLoader` owns a `QThreadPool` (`src/remote/thumbloader.cpp:26`);
    each worker thread keeps one persistent QNAM (connection reuse for
    the whole grid), and per-card `thumbnailQueued/Started/Progress/
    Failed` signals drive the grid's muted spinner/progress veil. Plain
    GETs report `downloadProgress` (needs Content-Length); browser-backed
    thumbnails forward Chromium's byte counts through
    `WebDownloadBackend::fetchBlocking`. Very small previews can still
    land before a bar frame paints, so they show only a spinner flash.
    viewer decode via `QtConcurrent::run` (`src/ui/viewerpage.cpp:996`);
    tag-suggest web fetch via `QtConcurrent::run`
    (`src/remote/tagsuggest.cpp:311`); prefs probe/test via
    `QtConcurrent::run` + `QFutureWatcher` (`src/ui/prefsdlg.cpp:1315,1358`).
  - First launch is offline: `NetworkPolicy` starts closed, so favicon
    prefetch and the Chromium profile are skipped until the first explicit
    browse/download/Hydrus action or a Prefs probe/refresh button. The
    opt-in `app/autoFavicons` setting (Preferences → General, off by
    default) opens the gate ~2.5 s after launch and prefetches missing
    site icons; cached icons never need it.
    Chromium also runs with background networking, component updates,
    safe-browsing pings, sync and DNS prefetch disabled (`src/main.cpp`).
  - Network is async QNAM: `RemoteSource::searchFinished`,
    `DownloadManager` (`kMaxFlight = 3`, `src/remote/downloadmanager.h:109`),
    `TagTypeFetcher` (`kMaxFlight = 4`, `src/library/tagtypes.h:171`),
    `SidecarBatch` (`kFlights = 3`, `src/library/sidecarrefresh.h:53`).
  - SQLite connections are per-thread, never shared (`src/library/cache.h:14`,
    `src/library/tagtypes.h:82`).

## Module map

- `src/engines/` - per-engine API shapes behind `BooruEngineOps`
  (`src/engines/booruengine.h:99`: `searchUrl`/`parseSearch`/`refreshUrl`/
  `parseSingle`/`applyAuth`; `engineOps()` at `:146`).
  - Pure shared helpers in `RemotePosts`: `translateSearchTags`,
    `sortSearchTag`, `isTransientSearchError`, `fromDanbooru/Gelbooru/Moebooru/
    Szuru/Shimmie/Hybooru/Nuuru/E621/AnimePictures/EShuushuu`,
    `fromPhilomenaFamily`, `parseShimmieXml`
    (`src/engines/booruengine.h:25-95`). `engine_philomena.cpp`: the
    Philomena family, one implementation with two `PhilomenaShape` rows -
    Philomena (Elixir; Derpibooru v1 `/api/v1/json/search/images|images/:id`,
    `{images}`/`{image}`) and Booru-on-Rails (Ruby; Twibooru v3
    `/api/v3/search/posts|posts/:id`, `{posts}`/`{post}`). Shared fields:
    `representations`, ratings from `safe`/`suggestive`/`questionable`/
    `explicit` tags, namespaced `artist:`/`character:`/`oc:` buckets,
    Markdown `description`. Helpers: `isPhilomenaFamily`,
    `philomenaApiRoot/ListKey/ItemKey/ItemPath`. Engine keys are
    `philomena`/`booru-on-rails`; legacy `derpibooru`/`twibooru` still load.
    Nuuru notes: plain fetches hit HTTP 449 `{"error":"pow_required"}`
    (or `captcha_required`: hCaptcha via `/api/captcha/*`); PoW is a WASM
    worker (`/api/pow/challenge` → `/api/pow/verify`). The token embeds
    the solving egress IP, so the app solves PoW natively on the searching
    QNAM (`PowSolver`: same proxy/egress/jar, one retry, tokens merged back
    into the entry) instead of relying on browser-harvested cookies that die
    on any IP change. Only captchas still need the human browser path.
    Traffic rides the browser-backed stack (`powWall` quirk on
    `soybooru.com`). Cloudflare Turnstile instances (`browserApi` quirk on
    `danbooru.donmai.us`/`safebooru.donmai.us`/`cdn.donmai.us`) never let a
    harvested `cf_clearance` authorize QNAM, so searches, refreshes, tag
    suggestions, media and thumbnails go through the capture profile. If that browser fallback passes Cloudflare but the
    origin still answers `pow_required`, `RemoteSource::beginPowRetry`
    solves natively and retries the search automatically
    (`remotesource.cpp:879`);
    ATF notes: the wall is an `atf-anti-bot` cookie (minted by the checkbox
    verification page; rotates, so re-capture is routine) plus per-endpoint
    captchas. Media/file hosts challenge independently of `/`, so capture
    and re-solve target the failing URL (`PendingSite::failUrl`,
    `DownloadSummary::wallTargets`), never just the homepage.
    files at `/api/booru/posts/<id>/file`, thumbs at `…/thumbnail`, native
    Flag/Media/Meta/Series/Subvariant/Trend/Variant/Uncategorized taxonomy
    in `customTags`.
    HyBooru notes: summaries are tagless (viewer lazy-fetches detail on
    open); `rating` is a star score (all posts read `general`, server
    `rating:`/`sort:` tokens stripped); files at `/files/f{sha}{ext}`,
    thumbs at `/files/t{sha}.thumbnail`, posts at `/posts/<id>`.
    e621 notes (Danbooru fork; e926 is the SFW mirror, same DB): search is
    a bare `/posts.json` array, detail `/posts/<id>.json`; tags arrive
    flat (buckets via the shared classifier, species/lore stay native-
    capable); `s/q/e` ratings, `order:score` server-side; descriptive
    UA required, 2 req/s hard limit, auth (`login`+`api_key`) only for
    private actions. AnimePictures notes: `/api/v3/posts` on the `api.`
    subdomain (0-based pages, `search_tag`/`denied_tags`); summaries are
    tagless (HyBooru-style hydration via refresh), detail carries numeric
    tag types (1 character, 4 author, 3/5/6 copyright, else general);
    media URLs reconstructed from md5 (`opreviews`/`oimages`); all-SFW
    (`erotics` level folds to general/sensitive/questionable).
    e-shuushuu notes (custom FastAPI board): image search takes tag IDs,
    so `RemoteSource::resolvesTagIds` first resolves each query name via
    `/api/v1/tags?search=` (`tagLookupUrl`/`parseTagId`, aliases use
    `alias_of`), then calls `/api/v1/images?tags=<ids>&tags_mode=all&
    status=1`; detail and refresh use `/api/v1/images/<id>/`. Tags are
    title + type (1 Theme, 2 Source, 3 Artist, 4 Character); all-SFW.
  - `enginedetect.h` (`src/engines/`): pure base-URL engine probes behind
    an injected fetch callback. An embedded hostname table (Danbooru,
    Gelbooru family, Moebooru, e621/e926, AnimePictures, e-shuushuu,
    Philomena, BooruOnRails, Shimmie, Szurubooru, Nuuru) resolves common
    public hosts without any request; unknown hosts then probe
    e-shuushuu, Shimmie, Szurubooru (base and `/booru`), e621, Danbooru,
    AnimePictures, HyBooru, Philomena, Booru-on-Rails, Moebooru, Nuuru
    and Gelbooru. The prefs dialog supplies a 5s-timeout fetch and adopts
    a discovered subpath. Unit-tested without network.
  - `sitequirks.h` = per-host quirks (api subdomain, cookies, PoW and
    Cloudflare browser-only API walls).
  - `boorutypes.h` = `BooruEngine` enum, `BooruSite`, `SiteCreds`,
    `SearchResult`.
- `src/remote/` - QNAM plumbing + batch jobs.
  - `remotesource.h:18` `RemoteSource`: registry (`presetBoorus`,
    `knownBoorus` for shipped non-starter instances like soybooru,
    `siteFor`, `setConfiguredBoorus`), async `search()` (`:48`), credential
    `probeCredentials`/`testCredentials` (`:52-66`), cookie attach
    `applyCookies`, browser fallback `WebFetchFn` for PoW walls (`:72-79`).
  - `remotesource.h:120` `RemotePosts`: `fsTagForPost` (host-based folder
    tag, `:130`), `hostKeys`, `entryForPost` (engine label/sidecar hint
    first - a favourite stores `Nuuru`, and old builds could poison the
    page/folder with glegle.gallery - then page/post/folder host, strays
    and library folders null),
    `postPageUrlFor` (engine-shaped post links), `mediaReferer(For)`, `engineForSiteKey`,
    `skipAutoClassify` (`:147`), `foldedBucketFor`, `proxyForUrl/FromSpec`,
    `redactSecrets`, `probeReportText`/`showProbeDialog` (`:170-172`);
    `RefreshTarget` (`:176`) + `resolveRefreshTarget` + `PostRefresher`
    (`:193`, single-post tag refresh).
  - `downloadmanager.h:45` `DownloadManager`: `plan()` (`:51`),
    `completeJob()` (`:95`), `DownloadsDialog` (`:113`). Media accepted by
    header OR magic bytes (`looksLikeMediaBytes`, `src/remote/remotesource.
    cpp`), so empty/misleading types (Shimmie2) download fine while wall
    pages still fail named; failed rows are clickable to their reason.
  - Also: `imagecache` (full-image fetch for viewer), `thumbloader`
    (grid thumbs), `tagsuggest` (per-engine autocomplete: favourites ->
    cached by post count -> remote, merged into one ranked list;
    zero-post rows are dropped at parse for count-reporting engines and
    pruned from the cache on open, so stale aliases/empties never crowd
    out ranked tags), `faviconcache`
    (site icons), `cookiegrab` (WebEngine cookie capture for walled hosts;
    a Cloudflare-cleared API answer naming `pow_required` /
    `captcha_required` automatically reloads the capture browser at the
    entry root, then collects and closes once the site's PoW token cookie
    arrives),
    `postmeta` (notes + comments + artist commentary for viewer; rows are
    scoped by `post_id` so an unscoped endpoint can never paint another
    post's notes/comments). Notes sources: Danbooru/e621 `/notes.json`,
    Moebooru `/note.json`, dapi XML (`<note>` table) as fallback, Gelbooru/
    Safebooru public post-page HTML (`<article data-x…>` / `note-box`
    divs; dapi `s=note` answers 401 + empty body anonymously, so the page
    is ALWAYS used there), HyBooru `/api/post/<id>` (`notes[].rect` are
    percentages of the detail `width`/`height`), Szurubooru
    `/api/post/<id>` (`notes[].polygon` is a fractional-canvas point list;
    the overlay is its bounding box, old pixel-valued instances kept);
    no notes endpoint on Shimmie/Nuuru/Philomena/BooruOnRails/
    AnimePictures (a 404 there would fail the whole fetch).
    Comments: Danbooru/e621 `/comments.json`, Gelbooru dapi `s=comment`,
    Moebooru `/comment.json`, Szurubooru `/api/comments/?query=post:<id>`,
    Nuuru `/api/booru/posts/<id>/comments`, Philomena
    `/api/v1/json/search/comments?q=image_id:<id>`, Booru-on-Rails
    `/api/v3/posts/<id>/comments`. Artist commentary: Danbooru
    `/artist_commentaries.json` (PLURAL - the singular endpoint 404s for
    every post), Philomena/v3 post `description`, HyBooru rect-null notes.
    The viewer's tag panel shows a `Loading notes and comments…`
    indeterminate strip under TAGS while the per-post fetch is
    outstanding (`ViewerPage::m_metaBusy`), cleared by `done`.
    Downloaded files: origin resolves from the recorded post page first,
    then the site folder - NEVER from the media URL (shared CDNs made a
    soybooru video resolve to another configured host, with its own post
    id). `FavDb::list` also collapses rows that share one canonical
    local path, so a remote favourite and a local/hash favourite of the
    same downloaded file show one card. `MetaParser` reads `box_notes` into
    `Post::cachedNotes` (`notesCached` also for a confirmed-empty array),
    so the viewer paints notes from the sidecar offline and fetches only
    the comment thread. A sidecar without the key fetches notes+comments
    once and persists the notes (never comments). Favourites linked to a
    local copy resolve through `ViewerPage::setLocalPathIndex`.
    Parse failures on 2xx bodies report "Unparseable response" (never a
    blank reason). Parts are independent: `finishPart` reports success
    when any requested part answered, so a failed comments leg can never
    discard parsed notes. Plain QNAM goes first even on `browserApi`
    hosts (the meta endpoints answer anonymously where search is
    challenged) and those requests are sent COOKIELESS: a Turnstile
    `cf_clearance` is fingerprint-bound, so presenting it from QNAM can
    trigger the challenge it should avoid. Each part then falls back once
    to the capture profile via `retryPartInBrowser`. On `browserApi` hosts (Donmai/CDN) all three parts
    ride the capture profile via `QtConcurrent` + `webFetcher`, since QNAM
    cannot use a browser-bound `cf_clearance`. Commentary = Danbooru
    `artist_commentary`, Philomena `description` (Philomena/Booru-on-Rails
    detail), HyBooru rect-null Hydrus notes.
- `src/library/` - local data + classification.
  - `scanner.h:19` `Scanner`: recursive scan, both sidecar layouts, emits
    `progress`/`cacheStats`; impl `src/library/scanner.cpp:156`.
  - `metaparser` (`metaparser.h`): sidecar JSON -> `Post` (gallery-dl native/
    flat, LOSN), explicit-rating healing at parse time. Nuuru sidecars
    fold native categories like the live engine (`variant/subvariant` ->
    character, `creator` -> artist, `series` -> copyright,
    `media/medium/title` -> meta; unknown groups stay native + General),
    so Favourites and Downloads list the same buckets.
  - `cache.h:18` `ScanCache`: per-root SQLite keyed by (path, mtime,
    size, sidecar stamp). The stamp covers both sidecar layouts' mtime
    and size, so a bulk sidecar refresh or hand edit reparses even though
    the media file is untouched. Stored Posts keep provenance fields
    (`engineHint`, `md5`, URLs, cached notes); the parser version wipes
    rows written by older layouts;
    `dbPathFor()` at `:26`.
  - `index.h:30` `Index`: in-memory posts + tag counts; `query()` (`:38`),
    `suggest()` buckets for colored autocomplete (favourites, then prefix
    matches by post count; substring hits only fill leftover slots),
    `topTags()` seeds the persistent cache, `collectUntyped()` (`:53`),
    `applyTagTypes()` (`:64`); `applyTagBuckets()` (`:91`) = same core for
    browse vectors.
  - `tagcountcache.h` `TagCountCache` (`<data>/tags.db`): tag + bucket +
    post count + `updated` (last tag-API confirmation) learned from every
    tag-API answer (and from the archive after a scan); prefix query
    ordered by count, favourites lifted. The prefix is bucketed by its
    first two characters (`substr(name,1,2), count DESC` index), so a
    broad prefix walks rows already sorted by popularity instead of
    sorting every match (200k-row vocabulary: ~0.5 ms vs ~300 ms).
    Feeds the omnibar instantly, before the network answers:
    `TagSuggester::suggestLocal` emits `localReady` on the keystroke
    itself, while the 150 ms timer only debounces the network request.
    Rows a host has not re-confirmed in a
    week (`TagSuggester::kFreshSeconds`) are not used as instant answers;
    the network refills them, so popularity never ages silently. The
    popup paints the count right-aligned (`500`, `7k`, `1.5M`); a merge
    dup keeps the higher count and the richer bucket, so a count-less
    rebuild of the visible rows cannot erase popularity.
  - `queryor.h:16` `QueryOr`: `~(...)` OR-groups - `parse()` (`:28`),
    `expand()` cartesian cap `kMaxCombos = 12` (`:36`), `groupsMatch()`
    (`:40`), `suggestBare()` (`:45`), `mergeActiveTokens()` (`:50`) = the
    Enter/pill commit (negation flips a pill, duplicates ignored).
  - `favdb.h:12` `FavDb` (`store.db`): identity `pidFor`/`siteFor` (`:24`),
    `open/add/addMany/remove/list` (`:33-52`), `unlinked()` (`:61`),
    `setTagSplits()` (`:68`); schema + identity upgrades live in
    `src/migrations/` (`m_favdb_schema`, `m_favdb_hash_ids`).
  - `settingsexport.h` (`src/library/`): JSON backup/restore of
    portable settings + favourites (`exportJson`/`importJson`;
    boorus merge by key, favourites addMany skips duplicates).
  - `tagtypes.h`: `bucketForType/typeForBucket` (`:31`),
    `parseSafebooruXml/parseYandereJson/parseDanbooruTagsJson` (`:36-38`),
    `TagTypeCache` verdict store, `TagTypeFetcher` (one selected backend;
    no silent fallback). Backend keys and the `classify/` settings live in
    `settings.h`.
  - `hydrusstore.h` also exposes `Db::namespaceBuckets()`: the local
    offline dictionary (`stripped tag -> classic bucket`) built from the
    namespaced tags in `hydrus.db`.
  - `netpolicy.h` (`src/remote/`): default-deny gate for opportunistic
    traffic. `allowed()` is false for a fresh profile; favicons and the
    Chromium capture profile check it. `allow()` is called only from
    explicit actions (browse tab/search/download, Hydrus tab, manual
    classifier run, prefs Test/Refresh) or from the opt-in
    `app/autoFavicons` startup prefetch. Session-only; every launch
    starts closed.
  - `explicittags.h`: built-in set (`:20`), `explicitTagsHash()` cache-buster
    (`:110`), `inferExplicit()` (`:122`).
  - `sidecarrefresh.h`: `SidecarRefresh::collect()` (`:24`), `SidecarBatch`
    bulk re-fetch (`:29`).
  - `tagoverride.h/.cpp`: box-owned sidecar keys `box_tags_override`
    (Hydrus tag replacement) and `box_rating_override` (manual rating);
    `MetaParser` applies both after native parsing; `writeRefreshedSidecar`
    preserves them unless a redownload clears the tag override (or the user
    chooses to replace a rating override); `SidecarRefresh::mergePreserved`
    keeps both. `postSyncKeys()` (path/url/md5/site+id) keeps matching
    Favourites and Downloads rows in sync across overrides, and deletes
    through `refreshAfterDelete()` verify/prune cached rows and reload the
    active view. Download completion links favourites at the manager's
    recorded final path (md5 renames/suffixes included).
  - Drag/drop import: `MainWindow::eventFilter` intercepts local-URL
    drops anywhere in the window (`handleDroppedLocalPaths`,
    `mainwindow_stray.cpp`), expands folders, then offers stray vs Hydrus
    vs abort. `importcheck.h` classifies gallery media / document / audio
    / binary; audio and binary get a warning but stay importable.
    Unsupported extensions render as stub cards (`isGalleryDisplayableExt`
    in `post.h`): grid badge + tooltip, viewer note with Open externally.
  - Dialog titles: `dialogtitle.h` installs an app-level filter in
    `main.cpp`; on Show/WindowTitleChange every `QDialog` (custom dialogs,
    QMessageBox, QProgressDialog, QInputDialog) gets a minimum width of
    bold-title text + 96 px frame allowance, floored at 360 px and capped
    to the screen width.
  - `stray.h:14` `Stray`: `_Stray` folder convention; `strayresolve.h`
    `StrayResolver` + pure `parseBooruPostUrl`/`parseBooruPageHtml`/
    `postFromRaw` (Download/Add Stray link resolution: public API first,
    post-page HTML fallback, generic e621-style shapes); `losnimport`
    (LOSN `store.db` import + the CSV backup row mapping);
    `mediasize` (header-only pixel dimensions of files already on disk,
    used by the CSV export - videos deliberately skipped);
    `cachejanitor` (10 GB cap enforcement +
    per-entry rating/site tracking so "delete NSFW cache" can keep SFW
    files); `cachepolicy` (global + per-booru disk-cache mode, applied to
    thumbnails and full-image cache).
  - `hydrus.h` / `hydrusdialog.h`: read-only Hydrus tag lookup. Hash a
    local file once with `fileContentHashes` (SHA-256 + SHA-1 + MD5),
    `GET <base>/get_files/file_metadata?hash=…` (optional
    `Hydrus-Client-API-Access-Key`), parse `metadata[].tags` storage
    tags, fold `creator:`/`character:`/`series:`/`studio:`/`meta:`
    namespaces into the five buckets. `HydrusFetch` drives the
    hash -> SHA-256 -> legacy SHA-1/MD5 fallback with Ask/Silent policy;
    `HydrusTagsDialog` is the read-only chip view. `tagCounts()` uses the
    hydd-only `/hyd/tag_counts` extension (network-wide mapping counts;
    absent on the official client/PTR) and degrades to all-kept tags on
    404/501/503. Settings `hydrus/tagLookups|url|accessKey|proxy`; no write
    endpoints exist. The option is independent from `hydrus/tab`.
  - `sharecatalog.h` (`src/library/`): pure read-only catalog behind the
    LAN server. `ShareItem` = Post + local/remote media target + stable
    numeric id; `add()` merges duplicate rows by site+id, media URL,
    md5/sha256 or canonical path; `search()` implements the Danbooru
    query subset (AND, `-`, `~()` groups, `rating:`, `filetype:`, `id:`,
    `md5:`, `sha256:`), `postJson()`/`tagsJson()`/`count()` emit the
    Danbooru shape. No DB or network access.
  - `shareserver.h` (`src/remote/`): read-only `QTcpServer` Danbooru API
    (`/posts.json`, `/posts/<id>.json`, `/tags.json`,
    `/counts/posts.json`, `/share/file/<id>`, `/share/thumb/<id>`).
    `/` and `/index.html` serve the embedded single-file Box Share
    Svelte UI (`web/dist/index.html` as `:/share/index.html`) unless
    `setWebUiEnabled(false)` selects API-only mode; a build without the
    resource (or API-only) renders a plain API index. `webUiAvailable()` /
    `hasWebUi()` drive the dialog/badge labels. Binds 0.0.0.0:7071 by
    default; media is streamed
    with Range support. Local files are served directly; remote-only
    favourites resolve through a callback (ImageCache when enabled,
    otherwise a live proxy) and videos proxy with cookies/referer. Local
    thumbnails are generated and cached under `<cache>/share-thumbs`;
    remote-only previews use the booru preview URL. Nothing is writable.
  - `phash.h` + `dedupdb.h` + `dedupgroups.h` + `dedupscanner.h`
    (`src/library/`): duplicate detection. `phash` decodes a still (or the
    first frame of an animation) to 32x32 grayscale, runs a 2D DCT and
    emits a 64-bit pHash; `phashDistance` is the Hamming distance. The
    SHA-256 of the file bytes is stored alongside for exact copies.
    `dedup.db` (in the data dir) caches `(scope, root, path, size, mtime,
    kind, sha256, phash, dimensions)`; unchanged files are skipped and
    vanished rows pruned. Scopes (`archive`, `download`, `hydrus`) and
    kinds (`image`, `animated`, `video`) never mix. `buildDedupGroups`
    matches exact SHAs and pHashes within the threshold, using
    representative linkage (no transitive chaining). `DedupScanTask`
    walks a source in a worker, reuses Hydrus SHA/dimensions, hashes only
    new or changed files and writes in batched transactions.
  - `hydrusstore.h` (`src/library/`): the Hydrus tab's isolated SQLite
    store (`hydrus.db`) - SHA-256 keyed rows with native namespace tags,
    hydrus file id, `hydrus_found` and `manual_override` flags. Pure
    helpers: `normalizeTag(s)` (lowercase, whitespace -> `_`, sort),
    `splitTag`, `groupByNamespace`, `fileNameForHash`, `maskTagsByCounts`;
    `Record::toPost` builds the grid/viewer row (namespaced + stripped
    search tokens, `customTags` per namespace). No foreign store is read.
  - `genaimetadata.h/.cpp`: embedded generation metadata readers/parsers
    for the GenAI tab. PNG tEXt/zTXt/iTXt/eXIf, JPEG COM/EXIF, WebP EXIF;
    A1111 text family, NovelAI JSON, ComfyUI graph, HuggingFace Space JSON,
    InvokeAI, SwarmUI, TensorArt, Stability Matrix, Fooocus/Ruined Fooocus
    JSON, Easy Diffusion, Draw Things (XMP), KusArt and Dezgo. Independent C++
    implementation of the formats documented by sd-metadata (MIT, reference
    only). `Result` keeps the raw entries/JSON even when unrecognised.
  - `genaitags.h/.cpp`: prompt -> tags heuristics. Attention/weight
    stripping, explicit `artist:`/`character:`/`series:`/`meta:` namespaces,
    longest n-gram matching against `tags.db` + `hydrus.db` namespace
    dictionary + manual tag overrides. `TagSet` splits model/lora/classic/
    custom groups and emits search-only prompt words + `software:`,
    `model:`, `sampler:`, `steps:`, `cfg:`, `seed:` tokens.
  - `genaistore.h/.cpp`: GenAI tab's isolated `genai.db` + `<sha256>.json`
    sidecars. SHA-256-keyed rows with parsed metadata, tags, search tokens,
    `manual_override`; orphan scan/filename helpers and `Record::toPost`.
- `tagcategories.h`: per-booru category merge/rename rules
  (`TagCategoryMerge`, source aliases + classic/custom target); consumed
  by the browse sidebar, filter pills and viewer tag groups.
- `src/migrations/`: one-time schema/config/layout upgrades, one file
  per migration (`migrations.h` contract, `runner.h`
  `MigrationRunner::runPending`). Run at boot with a `Running
  migrations…` dialog only when work is pending; applied ids (+ schema
  generation) persist in `settings.ini` (`migrations/done`,
  `migrations/version`), so later boots skip them. Details in
  `docs/MIGRATIONS.md`.
- `src/ui/` - `mainwindow.h:105` `MainWindow` (all tabs, all searches);
  `mainwindow_tagoverride.cpp`: bulk Hydrus tag override + booru tag
  redownload (`PostRefresher` flights) and the Rating override submenu
  (`FavDb::setRatingStates` + sidecar keys);
  `tabbar` right-click signal -> `showTabContextMenu` /
  `duplicateTab` (`RemotePosts::browserFrontUrl` / `browserSearchUrl`);
  `BrowserTab` session state (`:47-61`); `PendingSite` OR fan-out (`:342-350`).
  - Hydrus tab: `BrowserTab::isHydrus|hydrusOnlyMissing`, activation and
    import pipeline in `mainwindow_hydrus.cpp` (files/folder/gallery-dl
    URL/drag-drop, SHA-256 staging, sequential `Hydrus::Client` lookups,
    orphan indexing, native namespace sidebar, Refresh/Force refresh,
    "Not on Hydrus" filter). Per-file editor `hydrustagdialog`; the viewer
    hides favourite/download/comment/refresh buttons through
    `ViewerPage::setHydrusMode`. Hydrus thumbnails are session-memory only
    (`requestVisibleThumbs` passes `persistToDisk=false`). Delete removes
    Box's `<hydrus>/<sha256>.<ext>` copy plus the `hydrus.db` row (path-
    checked to the Hydrus media folder); the Hydrus client library is
    untouched.
  - GenAI tab: `BrowserTab::isGenAi`, activation/import pipeline in
    `mainwindow_genai.cpp` (files/folder/drag-drop, SHA-256 staging,
    per-file tag review before copying, `genai.db` + `<data>/genai/`,
    sidecars, Refresh metadata, No metadata filter, Delete). Local paging,
    own sidebar (MODEL/LORA/classic buckets), suggestions, no network, no
    favourites/downloads/comments. `GenAiTagDialog` reviews/edits tags;
    `GenAiMetadataDialog` shows parameters, prompts, tags and raw JSON.
    Viewer `setGenAiMode` hides booru actions and shows MODEL/LORA groups.
  - LAN sharing: `Tools → Share library on LAN (API only)…` / `… (browser
    gallery + API)…` opens `sharedialog` (source checkboxes, web toggle,
    bind/port, copy URL, open in browser, Start/Restart/Refresh/Stop);
    `mainwindow_share.cpp` builds the
    snapshot (FavDb, HydrusStore, `Scanner` in a worker) and owns
    `ShareServer`. The built `web/dist/index.html` is committed and
    embedded via `qt_add_resources` (`PREFIX /share`), so the package
    needs no Node or runtime asset folder; rebuild it with
    `npm ci && npm run build` in `web/` and commit the single file. The
    bottom-right red `LIVE` badge appears only while the server listens;
    its tooltip has the web/API URLs and it reopens the dialog. The
    listener stops on quit.
  - Duplicate media: `Tools → Find duplicate media…` opens `dedupdialog`
    (`src/ui/`, `mainwindow_dedup.cpp`). It picks sources (archive roots,
    downloads, Hydrus), scans in `DedupScanTask`, shows one group per
    keeper plus copies, tag counts and a details pane, and deletes the
    selected copies. Deletion is path-checked; archives require
    `dedup/allowArchiveDelete` (default off). Media goes to the trash,
    `<stem>.json`/`<media>.json` sidecars are removed, and Hydrus rows are
    deleted from `hydrus.db`. The shell then invalidates the download
    index, marks archive roots dirty and reloads a live Hydrus tab.
  - `ViewerPage` toolbar hides a standalone Open post button: the globe
    `Open...` dropdown holds Open post (hidden in GenAI mode), Open file and
    Copy file URL (`viewerOpenButton`, `viewerOpenPostAction`).
  - `viewerpage.h:170` `ViewerPage` (same-window viewer; member defs split across `src/ui/viewerpage.cpp`, `viewerpage_mediaviews.cpp` (`ImageView`/`GifView`/`VideoView`), `viewerpage_nav.cpp` navigation/prefetch, `viewerpage_meta.cpp` metadata/notes/comments/commentary popups+reload, `viewerpage_tags.cpp` tag rendering, `viewerpage_load.cpp` notes/cache/web load, `viewerpage_setters.cpp` state/setters/badges, `viewerpage_detail.cpp` Hybooru detail fetch; `ImageView` `:33`,
    `GifView` `:65`, `VideoView` `:93`); software video decoding forced in
    `main.cpp` (`QT_FFMPEG_DECODING_HW_DEVICE_TYPES=,`, user-overridable;
    the VAAPI/hardware path segfaulted on broken surfaces) and
    `VideoFrameItem::setFrame` never maps non-readable frames; zoom changes
    from all three views emit `zoomChanged` to the viewer toolbar's live
    percentage button (click = reset to 100%), and `VideoPane`'s buffering
    label/bar are mounted in that toolbar next to `Fit`, not in the video
    control row. The
    sink's YUV420P/YV12/NV12/NV21/YUYV/UYVY, YUV422P and 10-bit
    YUV420P10/P010/P016 frames go through `VideoConvert::toArgbImage`
    (`src/ui/videoconvert.h`, optional libyuv SIMD + BT.601/709/2020
    matrix selection) instead of Qt's slow scalar
    `QVideoFrame::toImage()`, then rotated/unsupported formats fall back
    to the Qt path. libyuv is optional at configure time (the fallback
    works but cannot hold 24 fps for 1080p on many CPUs);
    fullscreen via `MainWindow::setViewerFullscreen` + `setImmersive`;
    video ghost-audio killed by a wanted-source gate (`VideoPane::
    m_wanted`) + mute-on-stop; buffering/downloads report a percentage
    and byte bar, and browser-backed temp downloads start playing
    progressively when `VideoProgress::canStreamPartial` finds WebM/
    Matroska or an MP4 whose complete `moov` precedes `mdat`, resuming at
    the same position once complete; audio output follows the desktop's default
    sink (`followDefaultAudioDevice`, re-resolved on
    `QMediaDevices::audioOutputsChanged` and on every `setUrl`, so a
    Plasma headphone/speaker switch is honoured mid-session); note click
    opens `showNotePopup`;
    `GifView::setUgoiraZip` plays Danbooru/Pixiv ugoira originals by
    listing `animation.json` frames (`Ugoira::listFrames`) and decoding
    one at a time (`Ugoira::decodeFrame`), so raw zips are not sent to
    an image decoder and huge archives stay memory-light; a zip without
    `animation.json` falls back to sorted numbered frames at 83 ms
    (12 fps, 24 fps on twos);
    `welcomepage` (home + mascot);
    `metatext` (untrusted DText/BBCode/Markdown -> escaped Qt rich text
    with http(s)/mailto-only links, relative targets resolved per entry;
    used by the commentary popup and comment bodies);
    `prefsdlg` (tabbed preferences; booru editor/detect/probe + swatches/`harvestInto` split to `src/ui/prefsdlg_booru.cpp`); `straydialog` (Download/Add Stray + stray tag editors); `bulktagedit` (multi-post tag edit choice: every post vs one by one, plus shared-tag intersection); `hydrusdialog` (Hydrus fetch flow + read-only tag view); `hydrustagdialog` (Hydrus tab manual namespace editor + force-refresh preview);
    `statsdialog` (Info -> Statistics: favourites/download sizes, cache
    tree, tag vocabulary and ranked tags/artists/characters/series/boorus;
    DB side read on the UI thread, download/cache walk on a worker via
    `QFutureWatcher` in `mainwindow_stats.cpp`);
    `flowlayout` (filter pills), `tabbar` (marquee tabs, browser-style
    drag-reorder: opaque grab shown in a raised overlay child of the
    window, sliding horizontally only, with welcome pinned first),
    `theme`, `uicons`,
    `progressbar`.
- `src/post.h:11` `Post`: shared record (local + remote + fav rows);
  `tagTokenOk/cleanTagTokens` hygiene (`:110-128`), `isAiPost` (`:87`).

## Data flows

- Browse search (`src/ui/mainwindow.cpp`):
  - Favourites and pure Downloads/local-download tabs page locally through
    `m_allPosts`: `m_current` is the mounted 120-row window, scrolling
    appends and trims far pages (480-row cap), and the page label reads
    `Showing A-B of N`. `GridView::selectAllRequested` feeds
    `MainWindow::selectAllPosts`: pure local paged lists mark a logical
    all-selected set over `m_allPosts`, so Ctrl+A and bulk actions cover
    unmounted posts; any online booru in the tab falls back to mounted
    model rows (online paging). `selectedPosts()` is the shared target
    list for Ctrl+D, the download button and the grid context menu.
  - `commitSearch()` parses query -> AND tokens + OR groups (`QueryOr`);
    `doBrowseSearch()` (`:1831`) fans out per site x per OR-alternative;
    `pumpSiteSearch` queues alternatives; each `RemoteSource::search()` gets
    `translateSearchTags(tokens, engine)` (`:1827`) +
    `sortSearchTag(sort, engine)` (`:1866`); user `sort:/order:` tokens win.
  - Merge: completions accumulate in `PendingSite.posts`, deduped, stamped
    with `siteKey`/`siteShort` badge; `applyBrowseFilter()` (`:2181`) applies
    rating/category/blacklist/OR-group match; `sortPosts()` (`:2205`) for
    client-side sorts.
  - Infinite scroll: near-bottom in browse tab calls `loadNextPage()`
    (`:960-966,1799`); append path skips dupes (`:2113`), throttled vs 429s.
    The `Downloads` virtual source is a dedicated tab; browse tabs are
    booru-only and `realBooruSites()` strips virtual keys, so mixed
    Favourites/Downloads sessions cannot be created or restored.
  - Downloads media picker (`m_mediaBox`, `onMediaChanged`): All /
    Images / GIFs / Animated / Videos, extension-only. Shown on the
    `Downloads` source and the local `Browse Downloads` tab
    (`MainWindow::isDownloadsTab`); filters download-root rows in
    `applyBrowseFilter`/`applyFilter` (`mediaFilterMatchesExt`,
    `src/post.h`). Rating + sort are shown on browse, favourites and both
    downloads views; local tabs enable every sort order (client-side).
- Downloads (`src/remote/downloadmanager.cpp:115` `plan`,
  `:385` `completeJob`):
  - `plan(posts, destDir)` -> one `DownloadJob` per post
    (`downloadmanager.h:28`): `dest/<host>/<host>_<md5>.<ext>` + `.json`;
    host folder via `fsTagForPost` (`mainwindow.cpp:884,3261`).
  - Media bytes are staged as `<dest>.part` and renamed onto the final
    name only after the content sniff; abort/crash can therefore never
    leave a half-written image under a real filename. The viewer's
    full-res cache is *moved* into the download folder (`QFile::rename`,
    copy fallback). When the viewer is still buffering the exact URL the
    job is parked and the cache fetch pinned (`ImageCache::pin`), so the
    bytes land once and stepping to another post cannot abort them.
  - Every accepted job is journaled in `download_queue.db`
    (`downloadqueue.*`); completion/skip/failure deletes the row. The DB
    uses SQLite `auto_vacuum=FULL` (existing files are VACUUMed on open)
    so an emptied journal shrinks back to a few pages instead of keeping
    the high-water mark of the last batch. A later launch offers Continue
    / Remove history / Close Box for the leftovers. Enqueues while a batch
    runs append instead of cancelling it. Each lifecycle signal is also
    recorded in memory (`DownloadManager::LogEvent`), so a
    `DownloadsDialog` opened late replays the files already handled
    instead of starting empty.
  - Closing the app mid-download asks Abort and quit / Finish current,
    then quit / Finish all, then quit / Keep downloading. Abort deletes
    `.part` files + journal; finish-current leaves the rest of the queue
    in the journal for the next launch, finish-all drains it.
  - `completeJob`: content sniff, md5 hash-and-rename for nameless files,
    pretty-printed raw-API sidecar write (backfilled from the parsed post
    to a full gallery-dl-style record: urls, buckets, dims, ids);
    summary carries `downloaded` for auto-favourite (`downloadmanager.h:35`).
    Posts flagged `hasNotes` also queue a notes-only meta fetch whose
    result merges into the sidecar as `box_notes`/`box_notes_at`
    (`writeSidecarNotes`, one fetch at a time). Comments are never
    cached: they change too often and stay online for every row.
  - Gallery links (Pixiv/Fanbox/Pawchive/…) bypass `DownloadManager`:
    `GalleryDlRunner` (`src/remote/gallerydl.{h,cpp}`) shells out to the
    system gallery-dl (transport only) with `-D _Stray/` so every file
    lands flat regardless of the user's folder templates, while its
    config still supplies credentials/cookies/proxy.
    `--no-postprocessors` drops the user's metadata/rename/exec hooks and
    a `--filter` refuses archives and layered editor files
    (zip/7z/rar/psd/psb/…). Pixiv ugoira is the exception: gallery-dl is
    forced to fetch the original ugoira zip (`-o ugoira=true`), which
    passes the filter, and box converts it to animated WebP using the
    zip's own `animation.json` per-frame delays (`Ugoira::unzipFrames`);
    a zip that fails to convert is kept for a retry. Afterwards box
    flattens every new media file
    to the normal stray naming (`_Stray_<md5>.<ext>`) and writes its own
    `_Stray_<md5>.json` (tags empty for the user, `post_url`/`source` =
    pasted page, useful gallery-dl metadata carried over:
    `file_url`/`title`/`artist`, plus `origin_dir` for the pruned
    per-site folder; never overwrites existing sidecars). Ignored
    leftovers are deleted and every emptied per-site folder pruned, so
    the browser only sees flat strays. One flight per URL via
    `MainWindow::runGalleryDl` / `startGalleryFlight`
    (`src/ui/mainwindow_downloads.cpp`), progress view `GalleryDlDialog`
    in `src/ui/straydialog.{h,cpp}`. No auto-favourite on gallery flights
    (bulk, Favourites is not a bulk
    inbox); Pixiv/Pawchive string-array tags parse as general + untyped
    (`metaparser.cpp:161`).
    LoliSnatcher imports reuse the same folder/name shape via
    `LosnImport::targetPaths` and skip media already on disk by md5
    anywhere below the download root (`LosnImport::diskIndex`) or by the
    file/post URLs recorded in existing sidecars (rows the backup cannot
    hash, hashed-renamed imports), migrating old app-made `<Label>/` files
    once.
    Grid/viewer download marks are filesystem-only (`mainwindow_heal.cpp:102`
    `downloadDiskIndex` + `isPostDownloaded`, md5 then planned filename).
  - Download/Add Stray (`strayresolve.h`): direct media passes through;
    recognised post pages probe their API (`parseBooruPostUrl` ->
    `engineOps()->refreshUrl`), then fall back to page HTML (`og:image` +
    `li.tag-type-*`). Posts are stamped `_Stray` with id 0 (URL-hash
    identity) and carry the API object + `tags_*` buckets in the sidecar;
    `Favourite only` writes the same row to `FavDb` without a media job.
- Post drag/copy (`MainWindow::showGridMenu`, `showViewerContextMenu`,
  `RemotePosts::dragUrlFor`): grid cards carry their drag URL in a model
  role; viewer media starts a `QDrag` at fit zoom. Copy actions cover
  post page, media URL, resolved local path and file-for-clipboard for
  stills/GIFs/videos. `copyPostFilesToClipboard` uses disk/cache copies
  first and pulls remote/favourite-only media into `TempMedia`
  (`/tmp/box-ext`) before setting file URLs on the clipboard.
- Keyboard: window `QShortcut`s (`Ctrl+T/W/Shift+T/D/L/O/Shift+O`,
  `F5`/`Ctrl+R`, F1) live in `MainWindow` (`mainwindow.cpp`); closed tabs
  pile up in `m_closedTabs` for browser-style reopen. Grid `Space`
  toggles selection in `GridView::keyPressEvent`; Enter opens only a
  single selection (`onGridActivated`).
- Fullscreen viewer (`MainWindow::setViewerFullscreen`): hides shell
  chrome and the viewer toolbar/sidebar; on the normal viewer the left
  global tag sidebar follows `viewer/hideSidebar` (default on), so an open
  post shows only the right-hand post metadata; the media/metadata split
  is a `QSplitter` state persisted in `viewer/panelSplitter`;
  F11/Esc/double-click/right-click
  toggle it while arrow navigation keeps working. The exit restores the
  captured `windowState()`; KWin (Wayland) answers an unfullscreen by
  restoring the normal geometry and dropping the maximize flag, so
  `changeEvent` re-issues `showMaximized()` after the compositor's
  configure (an 800 ms timer is the backstop) - without that a
  maximized window came back filling the workspace with a normal frame.
- HyBooru hydration (`MainWindow::scheduleHybooruHydration`): summaries
  carry no tags, so every loaded row is refreshed through a dedicated
  `PostRefresher` queue and merged into the grid/sidebar/viewer.
- Media cache (`src/remote/imagecache.*`): persistent mode writes under
  `baseDir`; "cache nothing" (and browsing without full cache) keeps a
  bounded 512 MB session RAM cache, staged only in `box-ram-<pid>/` and
  destroyed on unload. `prefetchRange` warms adjacent videos with a 2 MB
  Range GET without caching the stream. A URL an explicit download is
  waiting on is pinned against navigation-time `cancelUrl()`.
- Favourites (`src/library/favdb.h`):
  - Identity = site+id (`pidFor`, `:24`); id-less strays key by URL hash,
    pure-local rows by path hash; the `favdb-hash-ids` boot migration
    (`src/migrations/`) heals unstable rows once, `FavDb::open()` keeps a
    cheap probe as a safety net.
  - `relinkFavourites()` (`mainwindow.cpp:2642`, once per launch at `:1485`)
    matches `unlinked()` rows to files on disk via `setLocalPaths`;
    `rowToPost` serves favs as local posts when the file exists
    (keeping the http post URL; strays keep the file), `localPaths`
    feeds the grid/viewer downloaded+favourite marks (downloaded always
    implies the file exists). Grid drops local rows whose file is gone
    instead of carding blanks; the DB rows stay for relink.
    `redownloadMissingFiles()` (File menu) re-pulls missing files that
    still have a source URL - previously-downloaded rows only,
    never-downloaded favourites are never fetched unasked
    (same gate on stray regen).
  - Explicit-rating healing on fav list (`favdb.cpp:467,505`,
    `ratingInferred` flag).
  - Favourites run the same cached classifier as browse tabs
    (`maybeClassifyBrowse`, `mainwindow_classify.cpp:87`): cached verdicts
    apply on tab open, misses fetch once, splits persist via
    `setTagSplits`. `applyTagBuckets` removes a moved tag from every
    bucket first (`index.cpp:338`), so imported duplicate rows cannot
    leave one tag counted in two sections.
  - Sidecar links heal: a `local_path` ending in `.json` is never served
    as media (`FavDb::isSidecarPath` / `mediaPathForSidecar` resolve the
    sibling image/video, stem or flat layout). Startup relink skips
    `.json` files when indexing md5 stems, so the old first-wins bug
    (JSON sorted before PNG, cards black, open-externally launched the
    text editor) cannot recreate itself.
  - `View metadata…` (`mainwindow_metadata.cpp`, `metadatadialog.cpp`)
    reads the sidecar (or in-memory API object) into a summary/tag page
    plus a raw JSON tree; `Show in folder` uses FileManager1 D-Bus with
    per-file-manager `--select` fallbacks (`desktopfiles.h`).
  - Startup sidecar hygiene (`src/library/sidecarintegrity.{h,cpp}`,
    `mainwindow_integrity.cpp`): the download root is walked once after
    relink. Orphan JSONs (validated sidecar keys, neither `<stem>.json`
    nor `<media>.json` has a parent) prompt Redownload posts / Delete
    sidecars / Keep. Sidecar-less media are rebuilt automatically from
    the favourite row, `ScanCache::lookupAny` (last stored parse), or
    filename md5 + extension; stem layout, never overwriting an existing
    sidecar. App-side deletes use
    `DownloadManager::removeMediaAndSidecars` so unfavouriting with
    "delete file" on cannot create new orphans; the startup pass remains
    the fallback for external deletions.
  - Tab switches re-use the rows already held by the tab; only
    `refreshFavTabs()` re-lists `store.db` (every fav/download/import
    path calls it), and `relinkFavourites()` runs once per launch
    (`m_favRelinked`). `keyForLabel` memoises normalised labels per
    configured-registry generation, and `fillModel` caches entry/badge
    pixmap per fill, so a 2000-row favourites tab switches in ~120ms.
  - Activation is skeleton-first (`activateTab`,
    `mainwindow_tabs.cpp:474`): the tab bar/title/stage switch and a
    `GridLoadingOverlay` busy bar paint synchronously, while the DB
    decode, scan or search runs on the next event-loop turn
    (`finishActivateTab`). Favourites decode and pure Downloads scans run
    through `QtConcurrent` (`startFavouritesLoad`, `startVirtualSearch`),
    so the indeterminate bar keeps animating instead of freezing on a
    synchronous folder/DB walk. Long UI-thread filter and sidebar passes
    call `pumpBusyUi()`, which feeds only timer/update events to the loop
    (no queued slots or input) while the veil is up. `hideTabLoading`
    waits until the target grid/sidebar is built and only drops the veil
    for the owning tab, so a stale scan/search finishing after the user
    left cannot clear the new tab's busy state.
  - Per-tab post identity is `BrowserTab::viewerKey` (site#id or file);
    `finishActivateTab` reopens that post on return. `showViewer`/post
    stepping write it, `backToGrid(false)` (Back, Esc, omnibar, heal)
    clears it so the tab is a grid tab again, and `activateTab` calls
    `backToGrid(true)` to keep the outgoing tab's state. Persisted in
    `tabs/saved*` so an app restart restores the same page.
  - Origin badges resolve favourite labels case-insensitively
    (`keyForLabel`, `remotesource.cpp:940`) and fall back to the post/file
    URL host (`entryForHost`), so a renamed entry keeps its favicon and
    short name.
- Hydrus tab (`mainwindow_hydrus.cpp`):
  - The plus menu opens it only when `hydrus/tab` is on. It uses
    `hydrus.db` (default `<data>/hydrus.db`) and a media folder (default
    `<data>/hydrus`); neither is `store.db`, `downloads/`, `roots/` nor
    `tag_types.db`.
  - Import: files/folders, gallery-dl URLs (system binary, temp staging)
    or file/folder drops from the global drop chooser (drag/drop accepts
    unusual formats too, stored as Hydrus rows with stub cards). Each
    source is SHA-256 hashed
    (`fileContentSha256`) and copied as `<sha256>.<ext>` (`.part` ->
    rename); an existing hash is skipped. Pixiv ugoira zips are converted
    like downloads, other archives are reported.
  - After a copy, one `GET /get_files/file_metadata?hash=<sha256>` per
    file (sequential `Hydrus::Client`). Storage tags are normalized with
    their native namespaces (creator/character/series/species/rating/…),
    never the booru classifier. When `hydrus/minTagPosts` > 0 and hydd has
    its `/hyd/tag_counts` extension, one count request per file masks
    automatic tags below the threshold (`maskTagsByCounts`; undefined tags
    only when `hydrus/dropUnknownTags`). The official client/PTR cannot
    answer network-wide counts, so a 404/501/503 keeps every tag and the
    status bar/import summary says masking was skipped. Misses are stored
    as `hydrus_found=0` with no tags and prompt the per-file
    `HydrusTagDialog`; manual saves set `manual_override` and are never
    masked.
  - Native namespace groups drive the sidebar (`rebuildHydrusSidebar`) and
    the viewer (tags land in `Post::customTags`; unnamespaced in General).
    Search tokens carry both `creator:alice` and `alice`; OR-groups ride
    `QueryOr`. Favourite/download marks and toolbar actions are suppressed.
    `Record::toPost` infers explicit/questionable/sensitive from content
    tags when no `rating:` namespace is present.
  - `Refresh Hydrus tags` re-queries the selection (manual overrides are
    skipped). `Force refresh` includes them and shows a before/after
    preview per overridden post; accepting the refreshed set clears the
    override. "Not on Hydrus" filters `hydrus_found=0` rows (manual tags
    or not) so they can be retried later. Files already in the media
    folder without a row are indexed in a worker (hash-trusting
    `<sha256>.<ext>` names) and appear untagged.
- GenAI tab (`mainwindow_genai.cpp`):
  - The plus menu/welcome/default-source open it only when `genai/tab` is
    on. It uses `genai.db` (default `<data>/genai.db`) and a media folder
    (default `<data>/genai`); neither is `store.db`, `hydrus.db`,
    `downloads/` nor the scan cache. No browsing/download network;
    prompt-tag classification uses the Taxonomy backend on import when it
    is online (cache first, only misses fetched).
  - Import stages SHA-256 + parsed metadata + extracted tags first; every
    new file is reviewed in `GenAiTagDialog` before any bytes are copied
    (`Save all remaining automatically` skips the rest). Approved files
    copy as `<sha256>.<ext>` (`.part` -> rename) and write
    `<sha256>.json`; orphans in the media folder are indexed in a worker.
  - Parsing: `GenAi::parseFile` (PNG tEXt/zTXt/iTXt/eXIf, JPEG COM/EXIF,
    WebP EXIF; A1111 family, NovelAI, ComfyUI, HuggingFace Space, InvokeAI,
    SwarmUI, TensorArt, Stability Matrix, Fooocus/Ruined Fooocus, Easy
    Diffusion, Draw Things, KusArt, Dezgo). Unknown tools stay as raw
    metadata. Tags: `GenAiTags::extract` with local vocabulary (tags.db,
    hydrus namespace dictionary, manual overrides, `tag_types.db`), the
    selected online backend for cache misses, explicit prompt namespaces,
    model/lora groups and search-only prompt words. `promptCandidates`
    sends whole clauses (`hatsune miku` -> `hatsune_miku`) even when the
    local vocabulary split them into known single words. Artist verdicts
    are demoted to General (`Options::dropArtist`), so GenAI has no artist
    bucket or dialog field; `artist:foo` can still be typed in General.
    `Record::toPost` infers explicit/questionable/sensitive from tags.
    GenAI tag pins use the same checkable menu; `recategorizeGenAiTag`
    rewrites the stored namespaced tag on unpin/change and the viewer
    refreshes through `refreshViewerTags`.
  - `genai.db` rows drive the local-paged grid, MODEL/LORA/classic sidebar,
    suggestions and viewer groups. `Refresh AI metadata` re-reads the file
    and regenerates automatic tags but keeps `manual_override` tags.
    `Edit AI tags (sidecar)…` writes manual tags to the sidecar +
    genai.db; the embedded metadata inside the image is never rewritten.
    `No metadata` filters rows without a successful parse. Delete removes
    only Box's copy, sidecar and DB row.
- Mature-content spoiler (`blur/*` settings, Preferences → General):
  `GalleryDelegate` renders a cached true Gaussian blur
  (`QGraphicsBlurEffect`) plus a separate dim overlay on cards matching
  any enabled rating checkbox (General/Sensitive/Questionable/Explicit,
  normalized from Gelbooru/Danbooru/Szuru levels) until their key is
  revealed (click/hover, optional single-reveal, animated progress). The
  blur cache is keyed by card key + source `QPixmap::cacheKey()` + size +
  radius, so a card painted with the placeholder recomputes once its
  thumbnail lands. Blur is stored as the native pixel radius and dim as
  native 0-255 alpha; `blur/revealDelay` is the auto re-blur delay for
  leaving posts/window unfocus and the per-card `blur/trail` lifetime
  (`m_spoilerTrailTimer`), and clicking anywhere in the window off a post
  re-blurs every card instantly; Ctrl/Shift-click selects instead of
  revealing. Card corners follow `grid/cardRadius`
  (0 = square). `ViewerPage` applies a `QGraphicsBlurEffect` + dim
  foreground to the current media item with a 160 ms `QVariantAnimation`;
  opening a post reveals it, `step()` blurs the next mature post
  instantly, a click on the media reveals it with the fade, and losing
  focus re-blurs it after the delay. Display-only, never writes files.
- LAN sharing (`mainwindow_share.cpp`, `shareserver.cpp`):
  - Sources: Hydrus tab rows, the downloads folder, favourites, and/or
    any number of read-only local archive folders. They merge into one
    `ShareCatalog`; duplicate rows collapse by site+id, media URL,
    md5/sha256 or canonical path (local copies and richest tags win).
    Nested scan roots are pruned (an archive plus its subfolder, or the
    downloads folder inside an archive, is scanned once). The picker
    seeds the first run with every open local archive tab. Folder scans
    run in a worker; favourites/Hydrus rows are read on the UI thread. A
    snapshot is refreshed manually; a running server keeps serving the
    old snapshot until the new one is ready.
  - API: Danbooru JSON at `/posts.json` (tags, page, limit),
    `/posts/<id>.json`, `/tags.json` (`search[name_matches]`) and
    `/counts/posts.json`. IDs are stable hash-based numbers. Media is
    `/share/file/<id>` with Range support; previews are
    `/share/thumb/<id>`. The base URL is derived from the request's Host
    (or X-Forwarded-Proto). CORS is open; nothing is writable.
  - Media: local files serve directly. Remote-only favourites use
    `ImageCache` (persistent when media caching is on, session RAM/temp
    otherwise) for images; videos and non-images stream through a QNAM
    proxy with the app's cookies/referer. Local thumbnails are generated
    on demand (first frame for animated images) and cached under
    `<cache>/share-thumbs`; local videos use the booru preview if present,
    otherwise a placeholder. Remote-only previews use the booru
    `preview_file_url` directly.
  - Settings `share/bind`, `share/port` (default 0.0.0.0:7071),
    `share/hydrus`, `share/downloads`, `share/favourites`,
    `share/localFolder`, `share/folders` (`share/folder` is the legacy
    single-folder key and mirrors the first entry). The picker is shown
    on every start; there is no auto-start.
  - `ShareServer::addresses()` (`src/remote/shareserver.cpp`) returns
    every URL the listener answers on with a `ShareAddress::Kind`
    (Bind/LAN/Tailscale/VPN/Virtual/Loopback), most useful first and
    loopback last. `ShareAddressDialog` (`src/ui/sharedialog.cpp`) shows
    that list after a fresh start/restart so the user can copy or open
    the LAN/Tailscale/local URL; `urls()` is the same list as strings.
- `mediapreview` (`src/ui/mediapreview.*`): memory-only first-frame
  preview for GenAI/Hydrus/stray import and tag dialogs. Stills and
  animated pictures use `QImageReader`, videos use `VideoThumbGrabber`;
  never writes a cache file. Portrait media (height > width) reflows the
  tag dialogs left of the editor boxes via `installResponsivePreviewLayout`
  while landscape/square keep the top strip. Clicking a loaded preview
  opens a larger image popup (higher-res still decode); double-clicking
  the popup toggles fullscreen.
- Tag classification (`src/library/tagtypes.h` `TagTypeFetcher`): ONE
  user-selected backend, never a hidden waterfall. Keys:
  `off` (default), `hydrus` (local namespaces), `danbooru`, `gelbooru`,
  `safebooru`, `yandere`, `custom`. `off`/`hydrus` never touch the
  network. `gelbooru` needs the Booru-manager credentials; `custom` takes
  a base URL (or a `{tag}` template) plus a Danbooru-JSON/Gelbooru-XML
  format. A backend that cannot run reports why instead of contacting a
  different host. Misses (type -1) are cached, transient
  (`kTransientFailure = -2`) are not and retry on the next scan. A
  run started while another is active MERGES its tags into the running
  queue instead of cancelling it: pagination used to abort the in-flight
  batch, leaving the first page's tags general forever (`fetch()`).
  `startManualClassify(force)` backs `Update tag categories now` and
  really refetches cached verdicts. Automatic runs are gated by
  `classify/auto` (default off); the `hydrus` backend resolves from the
  local `namespaceBuckets()` dictionary, with manual overrides on top.
  - Manual overrides (`tagtypes/manual` ini, `normalizeTagOverrides`)
    win without network; the right-click `Categorize tag as` submenu is a
    checkable list (`TagCategoryMenu::add`, `pinnedBucket`), clicking the
    checked bucket clears the pin (`categorizeTagManually` with empty
    bucket) and restores the cached/Hydrus/natural bucket
    (`naturalTagBucketFor`), promptly refreshing grid, sidebar and viewer
    (including local/GenAI viewer snapshots via `refreshViewerTags`);
    `skipAutoClassify` per entry
    (`remotesource.h:147`) leaves meme-host tags as-is; disabled buckets
    (`gelbooru:character` form) fold to general via `foldedBucketFor`;
    streaming `resolved()` verdicts paint the sidebar as a waterfall
    (`mainwindow.h:130-132`, `flushClassifyPartials`); fav splits persist
    via `setTagSplits`. Verdicts also re-push into an open viewer
    (`refreshViewerTags` -> `ViewerPage::refreshCurrentPost`), so a post
    opened mid-batch stops showing its tags as general once the batch
    lands (the panel used to keep the snapshot taken at click time).
- Local scan: `Scanner::scan` (`scanner.cpp:156`) walks recursively, matches
  gallery-dl (`<media>.json`) + LOSN (`<stem>.json`) sidecars,
  `MetaParser` -> `Post`, `inferExplicit` upgrades rating
  (`metaparser.cpp:64,189`), untyped tags -> `unknownOut` for optional
  classification; `ScanCache` (path, mtime, size + `explicitTagsHash`)
  makes rescans incremental.

## Settings + XDG paths

`settingsFilePath()` = `~/.config/box/settings.ini` by default, or
`<BOX_CONFIG_DIR>/settings.ini` / the `[app] configDir` pointer stub
(`src/settings.cpp:10`, bootstrap in `src/main.cpp:82`); defaults in
`AppSettings` (`src/settings.h:19`); `loadSettings`/`saveSettings`
(`src/settings.cpp:25,169`); booru registry under `boorus/order` +
`boorus/<key>` groups (`settings.cpp:265,346`). `saveSettings` is
atomic (tmp-file stage + rename) and rotates the replaced file to
`settings.ini.bak`; `loadSettings` heals a missing/truncated ini from
the backup. Tab add/close/move/switch persist synchronously
(`saveTabsNow`; switches used to sit in the coalesce window, so a crash
right after landing on a tab forgot it); filter/tag edits still
coalesce 1500 ms (`saveTabs`). `tabs/saved*` includes local archive
tabs, so a crash/restart restores every open archive tab (dead roots are
skipped on restore), and the welcome resume button is hidden at startup
when the marker is not resumable. `library/archives` entries are filtered
through `ArchiveRoots` (`src/library/archiveroots.h`): a saved archive may
not overlap downloads, Hydrus media/db, data/cache/config, or another
archive (same folder, inside it, or containing it), so a stale or
imported config cannot scan managed media as a plain archive. The
Preferences `Move…` (`src/settings.cpp:36` `moveConfigFiles` +
`writeConfigStub`) copies the ini + `boorus.json` to the target and
leaves only the pointer stub.

| Kind    | Path | Notes |
|---|---|---|
| Config  | `~/.config/box/settings.ini` (+ `.bak` last-good backup, `.tmp` stage) | all keys below; `boorus/*` registry; atomic tmp+rename writes |
| Data    | `~/.local/share/box/` (or `storage/dataDir`) | `store.db` favs, `hydrus.db` + `hydrus/` (isolated Hydrus tab), `genai.db` + `genai/` (isolated AI-generated library + sidecars), `tag_types.db` verdicts, `downloads/`, `download_queue.db` unfinished download journal, `session.lock`, `box.log[.1-.3]` rotating logs + `box-crash.log` signal report and `box-crash-maps.log` (module offsets), (`src/applog.cpp`) (`settings.h:122-167`, `main.cpp:112`) |
| Cache   | `~/.cache/box/` (`appCacheDir`, `settings.cpp:15`) | `roots/` scan index, `thumbs/`, full-image cache, `share-thumbs/`, `cache.db`; `clearIndexCache()` drops `roots/` only. Media deletes go through `CacheJanitor::purgeMedia()` (SFW-only keeps provably SFW entries; everything removes `thumbs/`+`full/`) and never touch favourites, downloads, or the scan index. SFW-only still caches explicitly downloaded media (`Post::downloaded`); a favourite with no downloaded file stays filtered. |

Key `settings.ini` groups: `cache/` (index, mode=all|sfw|none, full, limitMB,
thumbSize), `library/` (root, history), `app/` (restoreSession, language),
`fav/` (autoDownload, autoFav, unfavDeletesFile, deleteUnfavs),
`stray/autoFav`, `filter/blacklist`, `classify/backend`, `classify/auto`,
`classify/customUrl`, `classify/customFormat` (`classify/enabled` is kept
as the legacy boolean),
`tagtypes/` (manual, customBuckets, categoryMerges, customCategories,
 tagCustomCategories, legacy disabledBuckets), `boorus/*/enabled`, `browse/` (mode, sites, limit),
`tabs/saved*` + `last/*` (session restore, cap 25), `downloads/dir`,
Startup safeguard (`main.cpp`): if a configured `storage/dataDir`, `cache/dir`, or `downloads/dir` does not exist (disk not mounted), the app warns and offers Use defaults / Change folders / Quit, and never creates files at that path.

`blur/` (`enabled`, `general`, `sensitive`, `questionable`, `explicit`,
`radius`, `dimAlpha`, `revealDelay`, `animate`, `singleReveal`, `trail`,
`gridMode`), `storage/dataDir`, `startup/defaultTab`, `window/`, `boorus/` (+ per-entry
`cacheMode`), `explicit/tags`, `theme/` (values are `assets/themes/*.ini` keys),
`home/mascot*` (default embedded `マニフェスト.jpg`), `home/hiddenButtons`
(home tab quick-action ids hidden under Preferences → General → Home
page), `grid/`, `viewer/`,
`hydrus/` (`enabled`, `url`, `accessKey`, `proxy`, `mediaDir`, `dbPath`,
`minTagPosts`, `dropUnknownTags`; read-only lookups + the isolated tab),
`genai/` (`tab`, `mediaDir`, `dbPath`, `extractTags`, `useVocabulary`,
`reviewImport`; isolated AI-generated image library + sidecars),
`share/` (`bind`, `port`, `hydrus`, `downloads`, `favourites`,
`localFolder`, `folder`; read-only LAN API), `dedup/allowArchiveDelete`
(default off; archive duplicate cleanup).
Never a group named `General` (QSettings reserves it; see
`src/settings.cpp:39-43`).

## Error handling

- `probe` pattern: raw request/response captured on `RemoteSource`
  (`lastUrl/lastBody/lastHttp/lastCookieNames`, `remotesource.h:37-44`);
  rendered by `probeReportText`, shown in modal inspector
  (`remotesource.h:170-172`); browse failures attach to status bar
  (`m_statusProbeTitle/Text`, `mainwindow.h:327-329`; click opens dialog;
  `mainwindow.cpp:1991,2022-2141`).
- CredentialProbe (`remotesource.h:56-66`) = Test-button diagnostics;
  prefs probe runs on worker thread (`prefsdlg.cpp:1184,1320-1381`).
- Media CDN walls (`cdn.donmai.us` 403 behind Cloudflare,
  `derpicdn.net`): one site captcha unlocks the CDN in a browser, so a
  site clearance stays entry-level and `cookieHeaderValueForHost`
  forwards clearance-only cookies to known same-operator CDNs (never the
  session). CDN-specific captures are host-scoped (`host!name=value`,
  `harvestScopedCookies`) so they cannot clobber the site value; scoped
  entries only apply under their own host, narrower scope wins.
  `mergeCookies` (sitequirks) refreshes captures: same name+scope is
  replaced, a fresh entry-level value clears stale host-scoped copies of
  that name, a scoped fresh value never touches the entry-level one, and
  cf_chl interstitial state is dropped, so repeated captures do not pile
  up old cookie lines. A walled
  viewer image registers the failing URL in `m_mediaWalls`; grid
  thumbnails do the same without being opened (`ThumbLoader::thumbnailWall`)
  and retry a walled plain GET through the browser backend. The first
  thumbnail wall per site opens one capture pass at the site root (not
  the CDN URL, which can serve bytes without minting cookies), then the
  visible grid and open viewer retry. Explicit downloads do the same:
  a QNAM HTML/403 result re-runs the job once via the browser backend
  (`DownloadJob::webTried`). `TempMedia` (open externally/clipboard)
  rejects challenge pages instead of saving them as media. The silent
  clearance refresh loads the failing media URL, not just the site root;
  `proxyForUrl` follows the same CDN matching.
- Transient retry: `isTransientSearchError` = rate-limit/timeout/5xx, never
  auth/wall/bad-filter (`booruengine.h:42`); one delayed auto-retry per fresh
  search (`m_searchRetried`, `mainwindow.h:363`; `mainwindow.cpp:2151-2159`);
  appends never retry; TagType transient failures uncached
  (`tagtypes.h:17-18`); `SidecarBatch` per-file failures silent + counted
  (`sidecarrefresh.h:3-6`).

## i18n

UI strings `tr()`-wrapped (British-English source). `CMakeLists.txt:157-186`:
`update_translations` refreshes the `.ts` files from `src/`; locales live in
`translations/box_<locale>.ts` (`en_US`, `en_GB`, `fr`, `pt_BR`, `pt_PT`; a new
one is a copy of `box.ts` with a `language` attribute). `.qm` embeds under
`:/i18n` and auto-loads (`src/main.cpp:163-176`; prefs `app/language` pin or
system locale). `tests/check_translations.py:1-110` enforces per-locale:
non-empty translations, `%1..%9` + `%n` match, `&` accelerator count,
`<b>`/`<br>` markup match, `language` attribute present, and template coverage
(every `box.ts` context+source exists in every locale, so a locale cannot
silently fall behind the UI). `en_US`/`en_GB` are spelling passes over the
source (favourite/favorite, cancelled/canceled, -ise/-ize); `pt_BR` vs `pt_PT`
differ by vocabulary (arquivo/ficheiro, aba/separador, baixar/transferir,
tela/ecrã) and by the progressive form (gerund vs `a` + infinitive).
