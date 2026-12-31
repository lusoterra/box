# GLOSSARY - spoken term -> code concept

- booru tab = browse tab: `BrowserTab.isRemote` (`src/ui/mainwindow.h:47`);
  remote search tab over one or more configured sites.
- sort box = `m_sortBox` sort combo (`src/ui/mainwindow.h:274`); native tag
  via `sortSearchTag()`, rest client-side `sortPosts()`
  (`src/ui/mainwindow.cpp:2205`).
- rating box = `m_ratingBox` rating filter (`src/ui/mainwindow.h:272`);
  values `all/general/sensitive/questionable/explicit`; shown on browse,
  favourites and both downloads views (server-side on remote tabs,
  client-side on local/favourites).
- media picker = downloads-only `m_mediaBox` combo (`src/ui/mainwindow.h`);
  values `all/images/gifs/animated/videos` (`All media`/`Images`/`GIFs`/
  `Anything animated`/`Videos`), filtered by file extension
  (`mediaFilterMatchesExt`, `src/post.h`) for rows under the download root;
  shown on the `Downloads` source and the local `Browse Downloads` tab.
- pills = filter pills in `m_pillBar`/`FlowLayout` (`src/ui/mainwindow.h:281`,
  `src/ui/flowlayout.h`); removable active-filter chips. cards = grid cells
  painted by `GalleryDelegate` (`src/ui/mainwindow.h:67`). Entering a query
  turns each token into a pill (`QueryOr::mergeActiveTokens`): a negated
  token replaces the matching positive pill, an existing pill is a no-op.
- spoiler = mature-content blur/dim (`blur/*` settings, Preferences →
  General). Applies to any enabled rating among General/Sensitive/
  Questionable/Explicit; native blur radius (px) and dim alpha (0-255),
  optional single-reveal, animation, auto re-blur after leaving posts or
  unfocusing the window, instant re-blur on clicking off a post, and
  trail reveal (multiple cards re-blur on their own timer). Grid cards
  reveal on click or hover (Ctrl/Shift-click selects instead); viewer
  navigation blurs a new mature post
  until it is clicked. It is display-only, never a file/metadata change.
- tag override = `box_tags_override` sidecar JSON written by `Override
  tags from Hydrus`; `MetaParser` applies it over native sidecar tags;
  `Redownload tags from booru` refreshes the source sidecar and clears it.
- rating override = manual content rating (`box_rating_override` in
  sidecars, `rating_overridden` in `store.db`) set from the `Override
  rating` submenu; syncs between matching Favourites and Downloads rows
  and survives Hydrus tag overrides and booru refetches unless the user
  opts to replace it.
- favourite tags = starred tags (`fav/tags`, managed in Preferences →
  General or by right-clicking any tag). They lead every suggestion list and
  fill the omnibar dropdown when the box is empty.
- language = `AppSettings.language` (`src/settings.h:62`), the `app/language`
  pin behind Preferences → General: `en_US`/`en_GB`/`fr`/`pt_BR`/`pt_PT`,
  empty = system locale; the first catalogue that exists as
  `:/i18n/box_<locale>.qm` is installed (`src/main.cpp:163-176`), everything
  else falls back to the British English `tr()` source text.
- tag cache = `tags.db` (`TagCountCache`, data dir): tag + bucket + post
  count learned from tag-API answers and the archive; instant, popularity
  ranked omnibar answers before the network replies.
- network gate = `NetworkPolicy` (`src/remote/netpolicy.h`): default
  closed for every launch. Opportunistic traffic (site favicons, the
  Chromium capture profile) and `prefetchFavicons()` check `allowed()`;
  `allow()` is called only by explicit browse/search/download/Hydrus/
  classifier actions. A fresh profile therefore makes zero requests.
- classifier backend = `classify/backend` (`off` default, `hydrus`,
  `danbooru`, `gelbooru`, `safebooru`, `yandere`, `custom`), plus
  `classify/auto` and the custom URL/format. One backend at a time, no
  hidden fallback. `hydrus` uses `HydrusStore::Db::namespaceBuckets()`
  (local, offline); `custom` is a base URL or `{tag}` template.
- tag namespace dictionary = `hydrus.db` tags split at `:` and folded to
  classic buckets (`TagCategories::hydrusBucket`: creator/artist/person →
  artist, character → character, series/copyright/studio/franchise →
  copyright, meta/title → meta). Used by the offline classifier.
- viewer = `ViewerPage`, same-window post view (`src/ui/viewerpage.h:170`);
  toolbar globe `Open...` dropdown carries `Open post` (not for GenAI),
  `Open file`, `Copy file URL`;
  stills `ImageView`, GIFs `GifView`, mp4/webm `VideoView`/`VideoPane`.
  Double-click / right-click / F11 toggles fullscreen (`MainWindow::
  setViewerFullscreen` + `ViewerPage::setImmersive`); Esc leaves fullscreen
  first, arrows keep stepping.
- annotation note popup = left-click a note marker opens `Annotation note`
  (`ViewerPage::showNotePopup`, `src/ui/viewerpage.cpp`), a larger
  selectable-text dialog replacing the hover tooltip.
- artist commentary = the post's commentary/description text
  (`PostMeta::commentaryUrl/parseCommentary`, `src/remote/postmeta.cpp`):
  Danbooru `artist_commentary` (translation preferred), Philomena
  `description` (Philomena/Booru-on-Rails hosts), HyBooru rect-null Hydrus
  notes.
  Rendered as a small clickable ARTIST COMMENTARY preview at the bottom of
  the viewer's meta tail; click opens the large formatted popup
  (`ViewerPage::showCommentaryPopup`, rich text via `MetaText`).
- clickable media errors = red video label, viewer error note and failed
  Downloads rows all open the redacted-URL probe dialog
  (`VideoPane::errorDetailsRequested`, `ViewerPage::showErrorNote`,
  `DownloadsDialog`).
- scoped cookie = `host!name=value` entry in `BooruSite.cookies`
  (`RemotePosts::harvestScopedCookies`/`cookieHeaderValueForHost`):
  media-host clearances (e.g. `cdn.donmai.us!cf_clearance=…`) only apply
  to their own host, so site and CDN challenges coexist instead of
  overwriting one `cf_clearance`.
- grid snap/stagger = `grid/snap` fills the viewport with whole columns
  (`MainWindow::applyGridSnap`); `grid/staggered` offsets odd columns half
  a card (`GalleryDelegate::m_staggered`). Videos never drag out.
- stray = Booru Explorer feature (not a LoliSnatcher mode) for random
  URLs and paid/exclusive uploads that never reach a booru (Patreon etc.):
  hand-tagged file in `<downloadDir>/_Stray/` as `_Stray_<md5>.<ext>`
  (`src/library/stray.h:14`); via File -> Download/Add Stray
  (`straydialog`). Pasted booru post links are resolved through the public
  API/HTML (`src/remote/strayresolve.h`) so the sidecar keeps the real tags,
  and `Favourite only` stores the link without downloading the media.
- hydrus = read-only Hydrus tag lookup (`src/remote/hydrus.h`,
  `src/ui/hydrusdialog.h`): hash a file (SHA-256, legacy SHA-1/MD5),
  `GET /get_files/file_metadata`, merge tags into stray editors or show
  them in the read-only `Hydrus tags…` popup. `hydd` = the standalone
  read-only Public Tag Repository mirror daemon used here (default
  `http://127.0.0.1:45869`); these lookups fold hydrus namespaces
  (`creator:`, `series:`, …) into the five app buckets.
- hydrus tab = the isolated local Hydrus library (`BrowserTab.isHydrus`,
  `src/library/hydrusstore.h`, `src/ui/mainwindow_hydrus.cpp`): its own
  `hydrus.db` + media folder, SHA-256 file names, native Hydrus namespace
  groups (no booru classifier), no favourites/download concepts. Import
  stages `<sha256>.<ext>`, looks the hash up read-only, masks automatic
  tags below the configured count through hydd's `/hyd/tag_counts`
  extension, and stores native tags. `manual override` = a hand-edited
  tag set protected from `Refresh Hydrus tags` and never masked (only
  `Force refresh` re-queries it, with a before/after preview). `not on
  Hydrus` = rows whose last lookup found nothing, reselectable for a
  later refresh. Without hydd's counts extension, tags are kept and the
  tab explains why.
- genai tab = isolated local AI-generated image library (`BrowserTab.isGenAi`,
  `src/library/genaistore.h`, `src/ui/mainwindow_genai.cpp`): its own
  `genai.db` + `<data>/genai/` media folder, SHA-256 names, imported copies,
  `<sha256>.json` sidecars, parsed embedded generation metadata (A1111,
  NovelAI, ComfyUI, HuggingFace Space, InvokeAI, SwarmUI, TensorArt,
  Stability Matrix, Fooocus/Ruined Fooocus, Easy Diffusion, Draw Things,
  KusArt, Dezgo), prompt tags and manual overrides. Prompt-tag
  classification uses the Taxonomy backend on import (cache first); Artist
  verdicts go to General and the import editor has no ARTIST box
  (`artist:foo` can be typed in General). Ratings are inferred from tags
  (explicit/questionable/sensitive/general). No browsing or
  download network, favourites, downloads, comments or Hydrus concepts.
  `MODEL`/`LORA` groups are its special categories; `manual_override`
  protects tags from `Refresh AI metadata`. Editing AI tags only changes
  the Box sidecar/database, never the embedded image metadata. `No
  metadata` = rows whose parse did not recognise
  a generation format. `review import` = the per-file tag dialog shown
  before approved files are copied.
- view-only folder = the read-only archive reader (`openFolder` +
  `addLocalTab`), always available as `Open view-only folder…` in the ＋
  menu; it never writes sidecars or touches the library. `saved archive` =
  a named entry in Preferences → Library (`library/archives`) listed
  directly in the ＋ menu; each opens its own read-only tab and the entries
  never merge with each other, Downloads or favourites. `Downloads` itself
  is the online-booru downloaded-media view, not a local archive tab.
- duplicate family = one dedup `scope`: `archive` (all local archive
  roots together), `download` (the download folder, including downloaded
  favourites) or `hydrus` (the Hydrus media folder). `kind` further splits
  image/animated/video. Groups never cross either boundary.
- pHash = 64-bit perceptual DCT hash of the decoded first frame/picture
  (`src/library/phash.h`); Hamming distance <= the dialog tolerance means
  "visually the same". Exact file bytes group by SHA-256 regardless.
- dedup.db = derived hash cache in the data dir
  (`dedup/allowArchiveDelete` only stores the archive-delete opt-in). Safe
  to delete; the next scan rebuilds it.
- LAN sharing / share server = the read-only Box Share gallery + Danbooru
  API started from `File → Share library on LAN…`
  (`src/remote/shareserver.h`, `src/library/sharecatalog.h`,
  `src/ui/sharedialog.h`). It merges any mix of Hydrus tab, downloads,
  favourites and one or more read-only local archive folders into one
  snapshot (`share/bind`, `share/port`, `share/folders`, default
  `0.0.0.0:7071`); after a fresh start a picker lists the LAN, Tailscale,
  VPN and `127.0.0.1` URLs to copy; IDs are stable hash numbers,
  media is `/share/file/<id>` and previews are `/share/thumb/<id>`.
  `/` serves the embedded single-file Svelte UI; `/posts.json` etc. are
  the Danbooru API. Local media serves directly; remote-only favourites
  use ImageCache or a temporary proxy. A red `LIVE` badge in the
  bottom-right status bar opens the picker while it runs. No auth, no
  writes, stopped on quit.
- mascot = home-page image (`home/mascot*`, `src/settings.h`); shipped
  default is `マニフェスト.jpg` (empty path), Remove hides it, Reset
  restores the default; any grid file can replace it, rendered by
  `WelcomePage`. After 180 s idle on the home tab it shrinks to the small
  preset and bounces around the page (DVD-logo style); shift+left click
  triggers it, activity resets it to the corner at the chosen size.
- multibooru = one browse tab over several `sites` (`BrowserTab.sites`);
  results merged client-side; `Favourites` + `Downloads` join as virtual
  sources (`src/ui/mainwindow.cpp:221`).
- sidecar = `<media>.json` next to a file: gallery-dl native/flat object or
  LOSN `<stem>.json`; parsed by `MetaParser`. Download sidecars =
  pretty-printed raw API objects written by `completeJob`.
- orphan sidecar = valid sidecar JSON with no media file in either layout
  (media deleted outside the app). Startup offers redownload / delete /
  keep (`SidecarIntegrity`, `src/library/sidecarintegrity.h`).
- sidecar regen = automatic rebuild for media with no sidecar from the
  favourite row, the scan cache's last parse, or filename md5 + extension
  (stem layout; never overwrites).
- drag mode = `DragLinkMode` (`src/engines/boorutypes.h`): direct media
  URL vs post page for post drags; global `dragLinkMode`, per-booru
  `BooruSite.dragLinkMode` (Inherit follows global).
- search history = removed (whole-query replay + clock button). Recent
  search tokens still feed suggestions (`historyTokens`,
  `src/settings.h:50`); the omnibar has no extra buttons (the empty-box
  dropdown lists favourite tags instead).
- sort orders = `id-desc/id-asc/score/rating/added/...` (`BrowserTab.sort`,
  `src/ui/mainwindow.h:57`); `added` has no server spellings (client-side).
- OR-groups = `~(...)` query syntax (`src/library/queryor.h:1-9`); one search
  per alternative on engines without native OR, unioned client-side.
- explicit-rating healing = `inferExplicit()` upgrades under-tagged posts to
  `explicit` + sets `ratingInferred` (`src/library/explicittags.h:122`,
  `src/post.h:19`); baked into scan cache via `explicitTagsHash()`.
- skipAutoClassify = per-entry opt-out of tag categorization
  (`RemotePosts::skipAutoClassify`, `src/remote/remotesource.h:147`).
- custom tag categories = `customTagCategories` + `tagCustomCategories`
  (Preferences → Taxonomies): named groups with manual `tag -> group`
  assignments; assigned tags render in their own sidebar/viewer group.
- tag category pin = `tagtypes/manual` (`mainwindow_tagmenu.cpp`
  `categorizeTagManually`): the checkable `Categorize tag as` submenu in
  sidebar/viewer tag menus; checked bucket is pinned, clicking it clears the
  pin (natural/cached bucket returns) and the view refreshes immediately.
- disabled booru = `BooruSite::enabled=false`: config/credentials and
  old tabs/favourites keep resolving, but every picker/menu hides it.
- variants = viewer `Variants` button: builds a parent/child/id OR group
  and returns to the grid, so only the post family is searched.
- merge tag categories = `TagCategoryMerge` rows (`src/library/tagcategories.h`,
  Preferences → Taxonomies): `source1, source2 → Target`, scoped to one booru
  or all; a classic target joins/renames that bucket, anything else is
  one custom group. `*` matches every category.
- themes = `Theme::availableThemes/colorsFor` (`src/ui/theme.cpp`): INI
  files in `assets/themes/` (embedded) or `~/.config/box/themes/` (drop-in),
  plus native. See `docs/UI-TOUR.md` for the key list.
- media cache / cache nothing = on-disk thumbnails + full-quality browsing
  files controlled by `MediaCache` (`src/library/cachepolicy.h`): global
  `cache/mode` (`all/sfw/none`) narrowed per `BooruSite::cacheMode`.
  Explicit downloads are never affected; in SFW mode, downloaded NSFW
  media is cacheable (`Post::downloaded`) while a favourites-only row is
  not; favourites DB/scan index stay.
- delete cached media = `CacheJanitor::purgeMedia()`: SFW mode removes
  NSFW + unknown/legacy entries and keeps provably SFW files; Nothing mode
  removes all `thumbs/` + `full/` media. SFW-only caching treats an
  empty/unknown rating as NSFW, requires a safe/general rating or
  `rating:g`/`safety:safe`-style tag, and refuses blacklisted posts
  (blacklist beats the downloaded exception).
- localBlacklist = per-entry flag: skip server-side `-blacklist`
  exclusions, filter locally (`BooruSite::localBlacklist`).
- closed-tab stack = `MainWindow::m_closedTabs` (`src/ui/mainwindow.h`):
  LIFO copies of closed `BrowserTab`s for `Ctrl+Shift+T`, capped at 20,
  result rows dropped so reopen rescans/re-searches.
- copy file (clipboard) = `MainWindow::copyPostFilesToClipboard`: local
  paths are pasted directly; remote/favourite-only rows download into
  `TempMedia` (`/tmp/box-ext`) first, then the clipboard gets file URLs.
- relink = `relinkFavourites()`: match unlinked fav rows to files on disk
  (`src/ui/mainwindow.cpp:2642`).
- migration = one-time schema/config/layout upgrade in
  `src/migrations/` (one file per migration, run once at boot with a
  `Running migrations…` dialog when work is pending); see
  `docs/MIGRATIONS.md`.
- refresh-tags / update sidecars = `PostRefresher` single-post re-fetch
  (`src/remote/remotesource.h:193`); bulk = `SidecarBatch`
  (`src/library/sidecarrefresh.h:29`).
- tag buckets = artist/character/copyright/general/meta (+ Szurubooru native
  `customTags`, `src/post.h:29`); waterfall = streaming `resolved()`
  verdicts filling the sidebar (`src/ui/mainwindow.h:130`).
- safe-search defaults = fresh installs ship Safebooru-only `browseSites`
  (`src/settings.h:64`); booru manager = prefs registry editor
  (`boorus/order` + `boorus/<key>`, `src/settings.cpp:265`).
- e621 = furry booru (explicit; the engine also serves the e926 SFW
  mirror, same database): flat tags, `order:score` server-side,
  descriptive UA + 2 req/s limit. No account needed for search.
- AnimePictures = SFW anime booru (`anime-pictures.net`, API on the `api.`
  subdomain): tagless summaries hydrate through detail refresh
  (HyBooru-style queue); detail tags carry numeric types mapped onto the
  classic buckets. No account needed.
- e-shuushuu = SFW custom anime board (`e-shuushuu.net`, FastAPI):
  image search needs tag IDs, so `RemoteSource` resolves query names via
  `/api/v1/tags?search=` first; detail `/api/v1/images/<id>/`. Tag types
  1 Theme -> general, 2 Source -> copyright, 3 Artist, 4 Character.
- engine detect = `EngineDetect::detect` (`src/engines/enginedetect.h`):
  pure base-URL probes for every engine, called by the Booru manager
  `Detect` button; the fetch callback is injected and unit-tested.
- paranoia mode = retired (ini key removed on save, `src/settings.cpp:246`).
