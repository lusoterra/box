#pragma once

// Remote booru client: registry, async search, credential probing and
// single-post refresh. Per-engine request/response shapes live behind
// BooruEngineOps (booruengine.h: engine_danbooru.cpp and friends) and
// per-host quirks in sitequirks.h; this file owns the QNAM plumbing.
// The includes below keep this header a drop-in umbrella: existing
// users of engine/quirks helpers keep compiling unchanged.
#include <QNetworkProxy>
#include <QObject>

#include <functional>

#include "boorutypes.h"
#include "booruengine.h"
#include "sitequirks.h"

class RemoteSource : public QObject {    Q_OBJECT
public:
    // Shipped presets for brand-new users (Safebooru only: SFW by
    // default; anything else is one Add away in the Booru manager).
    // User-configured boorus live in AppSettings::boorus and are pushed
    // here at startup / prefs apply.
    static QList<BooruSite> presetBoorus();
    // Look up by key: configured boorus first, then presets.
    static const BooruSite *siteFor(const QString &key);
    // Full label -> key map (presets first, configured entries win).
    // Used to resolve download-folder names back to sites.
    static QMap<QString, QString> labelKeys();
    static void setConfiguredBoorus(const QList<BooruSite> &boorus);

    explicit RemoteSource(const BooruSite &site, QObject *parent = nullptr);
    void setCreds(const SiteCreds &creds) { m_creds = creds; }
    // Self-hosted engines (Szurubooru, Shimmie): override the empty base URL.
    void setBaseUrl(const QString &url) { m_baseUrl = url; }
    const QString &siteKey() const { return m_site.key; }
    const QVector<Post> &lastPosts() const { return m_lastPosts; }
    const QString &lastError() const { return m_lastError; }
    // True when the last search failed on a captcha/PoW challenge wall
    // (HTTP 403 challenge, HTTP 200 verification page or HTTP 449
    // pow/captcha JSON). Drives the solve-in-browser menu; plain auth
    // errors stay false. lastWallKind is "pow", "captcha" or "challenge".
    bool lastWall() const { return m_lastWall; }
    QString lastWallKind() const { return m_lastWallKind; }
    // Fresh name=value cookies minted mid-search (native PoW solve):
    // the app merges them into the entry so downloads/thumbs/refreshes
    // (separate NAMs) and restarts share the clearance.
    const QStringList &lastFreshCookies() const { return m_lastFreshCookies; }
    int lastHttp() const { return m_lastHttp; }
    const QByteArray &lastBody() const { return m_lastBody; }
    QUrl lastUrl() const { return m_lastUrl; }
    // Cookie NAMES (never values) on the last request: proves in the
    // Test viewer whether a clearance rode along at all.
    const QStringList &lastCookieNames() const { return m_lastCookieNames; }

    // Async page search. Tags use each API's native syntax (space-separated,
    // '-' exclusion works on all three families).
    void search(const QStringList &tags, int page, int limit);
    void cancel();

    // Synchronous credential check (limit=1 lookup, local event loop).
    static bool testCredentials(const BooruSite &site, const SiteCreds &creds,
                                QString &message);
    // Same check, but with the raw request/response attached for
    // user-visible diagnostics (click the Test result to inspect it).
    struct CredentialProbe {
        bool ok = false;
        QString message;
        QString siteLabel;
        int http = 0;
        QUrl url;
        QByteArray body; // raw response, capped
        QStringList sentCookieNames; // Cookie names on the probe request
    };
    static CredentialProbe probeCredentials(const BooruSite &site,
                                            const SiteCreds &creds);
    // Browser-backed fetch override for proof-of-work-walled hosts
    // (some walls bind clearance to the TLS fingerprint, so no harvested
    // cookie jar authorizes plain requests). Set once by the app to a
    // webview-backed fetcher; empty by default (fallback disabled, e.g.
    // in tests). Input: API URL + timeout ms.
    struct WebFetchResult {
        int http = 0;
        QByteArray body;
        QString error;
    };
    using WebFetchFn = std::function<WebFetchResult(const QUrl &, int)>;
    static void setWebFetcher(WebFetchFn fn);
    static WebFetchFn webFetcher(); // empty when unset
    // Attach the matching configured site's cookies to req (host match,
    // subdomains included, e.g. media CDNs). One line at every request
    // site; silently skips when nothing matches. Covers captcha and
    // Cloudflare-walled instances for API + media alike.
    // Returns true when a Cookie header was attached.
    static bool applyCookies(class QNetworkRequest &req);

signals:
    void searchFinished(const SearchResult &result);

private:
    QUrl buildUrl(const QStringList &tags, int page, int limit) const;
    // Tag-ID engines (e-shuushuu): resolve query names first, then issue
    // the image search. All callbacks are guarded by m_searchGen.
    void beginTagResolution(const QStringList &tags, int page, int limit);
    void resolveNextTag();
    void sendSearchRequest(const QUrl &url);
    SearchResult parse(const QByteArray &body) const;
    // Browser fallback for proof-of-work / fingerprint-walled hosts (see
    // WebApiFetcher): fetches m_lastUrl in the capture profile and emits
    // the parsed result. Emits only on success; otherwise fills note and
    // returns false so the normal wall error (plus note) is shown.
    // `cloudflare` is set when the reply carried `cf-mitigated: challenge`
    // even though the host has no quirk row (custom instances).
    bool tryWebRetry(QString &note, bool cloudflare = false);
    // Run the native PoW solver once against the current search and retry
    // it automatically when a wall answers `pow_required` (HTTP 449, or a
    // browser fallback that passed Cloudflare but still got the JSON wall).
    // False when a solve was already spent this search.
    bool beginPowRetry();
    // 449 wall text shared by the sync path and the async solver-failure
    // path (solverNote appended when an in-app solve just failed).
    QString powWallError(bool captcha, const QString &webNote) const;
    BooruEngineOps::Context opsContext() const {
        return {m_site.engine, m_baseUrl, m_creds};
    }

    BooruSite m_site;
    QString m_baseUrl; // == m_site.baseUrl except self-hosted engines
    SiteCreds m_creds;
    bool m_webRetried = false; // browser fallback already spent this search
    int m_webRetryGen = 0;     // search generation that owns the fetch
    class QNetworkAccessManager *m_nam;
    class QNetworkReply *m_reply = nullptr;
    QVector<Post> m_lastPosts;
    QString m_lastError;
    bool m_lastWall = false; // last search died on a challenge wall
    QString m_lastWallKind;  // pow | captcha | challenge (empty when none)
    QStringList m_lastFreshCookies; // clearance minted by a native PoW solve
    QStringList m_lastTags;  // tags of the in-flight search (PoW retry)
    bool m_powRetried = false; // native PoW solve already spent this search
    QString m_lastPowError;  // why the native solve failed (appended once)
    int m_searchGen = 0;     // bumped per search/cancel: drops stale solves
    int m_lastHttp = 0;
    QByteArray m_lastBody; // raw body of the last search, capped
    QUrl m_lastUrl;        // exact request URL of the last search
    QStringList m_lastCookieNames; // Cookie names on the last request
    int m_pendingPage = 1;
    int m_pendingLimit = 40;
    class QNetworkReply *m_tagReply = nullptr;
    QStringList m_pendingTagNames;
    QVector<bool> m_pendingTagExclude;
    QVector<qint64> m_pendingTagIds;
    int m_tagIndex = 0;
};

Q_DECLARE_METATYPE(RemoteSource::CredentialProbe)

namespace RemotePosts {
// Registry-dependent lookups (need RemoteSource::siteFor).
QString keyForLabel(const QString &siteLabel); // "Danbooru" -> "danbooru"
// Configured/preset entry whose base-URL host equals `host` or serves it
// as a subdomain (img3.gelbooru.com -> gelbooru.com). Case-insensitive,
// independent of the display label. Null when nothing matches.
const BooruSite *entryForHost(const QString &host);
                                               // (custom labels via setConfiguredBoorus)
// Filesystem tag for one remote post's download folder + filename
// prefix: the entry's base-URL host (lowercased, "_<port>" suffixed when
// the port is explicit and non-default), so renaming the display label
// never orphans files. "_Stray" stays literal; unconfigured/unknown
// sites fall back to the label (legacy layout). Feed the result straight
// into safeFolderSegment()/downloadFileName().
QString fsTagForPost(const Post &post);
// Sanitized folder segment for a filesystem tag: separators and colons
// flattened, bare dot-names prefixed, "_Stray" and unicode kept. Used by
// the downloader and the LoliSnatcher importer so both land in the same
// host-named folder. Pure.
QString safeFolderSegment(const QString &tag);
// host -> key for every configured + preset entry. Lets sidecar refresh
// resolve host-named folders back to sites.
QMap<QString, QString> hostKeys();
// URL handed to other apps when a post is dragged out: direct media URL
// or its page link, per entry override else the global mode. Empty for
// local posts (the file itself is dragged).
QString dragUrlFor(const Post &post, DragLinkMode globalMode);
// Entry behind any post: remote posts via siteKey/siteName, downloaded
// (locally linked) posts via their folder host or legacy label. Null
// for strays and plain library folders. Backs grid origin badges and
// viewer titles for downloaded posts.
const BooruSite *entryForPost(const Post &post);
// Post page for one entry + id, shaped by the entry engine so custom
// instances map like their family presets. Empty when unresolvable.
QString postPageUrlFor(const BooruSite &site, qint64 id);
// Wall detectors over a fetched body (Cloudflare "Just a moment",
// JS PoW / captcha pages). Media paths use these to name the
// wall and point at cookie capture instead of quoting markup.
bool looksLikeCloudflareWall(const QByteArray &body);
bool looksLikeChallengePage(const QByteArray &body);
// API-wall kind named by a body/page: "pow" for pow_required,
// "captcha" for captcha_required, empty otherwise. Used by the capture
// browser to switch a Cloudflare-cleared API 449 answer to the site's
// main page (bare JSON cannot run the site's PoW/captcha JS). Pure.
QString apiWallKind(const QByteArray &body);
// Magic-byte sniff for media bodies: some hosts (Shimmie among them) serve
// JPEG/PNG/WebP/MP4 with an empty or misleading Content-Type. Accepting
// bytes by signature avoids both wall pages and false "unexpected content
// type" failures. Pure.
bool looksLikeMediaBytes(const QByteArray &head);
QString wallAwareMediaError(const QString &host, const QByteArray &body,
                            const QString &contentType);
// Referer required by hotlink-protected media hosts (Gelbooru-family
// CDNs 302 to hotlink.php without one). Empty when unneeded.
QString mediaReferer(const QString &siteKey);
// Same, but derived from the post itself: the post page is the ideal
// referer (any same-host page passes the check) and needs no registry
// lookup, so renamed/custom/unknown site labels all work. Falls back to
// the configured base URL when the post carries no page link.
QString mediaRefererFor(const Post &post);
// Engine for a configured/preset key (Danbooru fallback when unknown).
// Lets refresh/notes/tag-refresh switches work for custom instances too.
BooruEngine engineForSiteKey(const QString &key);
// True when the post's entry opts out of automatic tag categorization
// (meme hosts: tags stay as they arrive). Local posts never skip.
bool skipAutoClassify(const Post &post);
// Effective bucket for one verdict/tag on this post: "general" when the
// bucket is disabled for the post's entry (per-host set) or its engine
// family (legacy grid). Identity otherwise ("general" never folds).
QString foldedBucketFor(const Post &post, const QString &bucket);
// The user agent of the cookie-capture browser ONLY (never sent by API,
// media or metadata requests - those identify honestly, since a browser
// UA over QNAM's OpenSSL stack is exactly the mismatch walls flag).
// The browser reports the engine's real default UA (see the setter);
// requests carry harvested clearance in the Cookie header instead.
QString captureUserAgent();
void setCaptureUserAgent(const QString &ua);
// True when this post's media must ride the browser stack
// (fingerprint-walled hosts fail plain requests with wall pages).
// Resolved through the entry behind the post: media CDNs live next
// door to the walled host, so matching the file URL alone misses them.
// Unknown sites fall back to the file host (same as before).
bool needsWebDownload(const Post &post);
// Proxy for one request URL: the matching configured entry's proxy
// spec (empty = direct). Host match mirrors applyCookies (subdomains and
// known same-operator media CDNs included).
QString proxyForUrl(const QString &url);
// Global fallback for every proxy consumer below (QNAM stacks,
// tag suggest, post meta, favicons, thumbs, downloads, refreshes).
// Empty = direct everywhere. A non-empty per-booru spec always wins;
// the literal "direct"/"none" forces one entry back to direct.
void setGlobalProxy(const QString &spec);
// Empty when no global proxy is configured.
QString globalProxySpec();
// Parse a proxy spec (http://[user:pass@]host:port, socks5://...).
// Default-constructed (direct) when empty or unparseable.
QNetworkProxy proxyFromSpec(const QString &spec);
// True when the effective proxy (spec, else global) is a local Tor
// SOCKS port (9050/9150): exits rotate, which kills IP-bound clearances
// (soybooru pow_token). Pure (unit-tested).
bool proxyLooksLikeTor(const QString &spec);
// Chromium --proxy-server value for one box proxy spec ("" / "direct" ->
// ""). socks5h normalizes to Chromium's socks5 (same remote-DNS behavior).
QString chromiumProxyServer(const QString &spec);
// Stamp --proxy-server=... into QTWEBENGINE_CHROMIUM_FLAGS before the first
// WebEngine object exists, so the capture browser, PoW fetches and media
// downloads ride the proxy too (QNetworkProxy never reaches Chromium's
// stack - without this, .onion hosts fail in WebEngine views with
// ERR_NAME_NOT_RESOLVED). No-op when a --proxy-server flag is already set
// (explicit user flags win) or when no proxy parses. Global wins;
// otherwise the first usable per-entry proxy is used (process-global flag).
void applyWebEngineProxy(const QString &globalProxy,
                         const QList<BooruSite> &boorus);
// Redact credential values from a request URL for display
// (api_key=SECRET -> api_key=<redacted>). The request itself is untouched.
QString redactSecrets(const QString &url);
// Render one request/response block for the inspector dialog.
QString probeReportText(const QString &url, int http, const QByteArray &body);
// Modal read-only inspector for a (possibly multi-section) report.
void showProbeDialog(QWidget *parent, const QString &title, const QString &text);
} // namespace RemotePosts

// Refresh target: enough to re-fetch one post's API object.
struct RefreshTarget {
    QString siteKey; // danbooru|gelbooru|safebooru|yandere|konachan|szurubooru
    QString baseUrl;
    qint64 id = 0;
    SiteCreds creds;
    QStringList cookies; // entry's challenge-bypass cookies, like search
    QString proxy;       // entry's proxy spec, empty = direct
    bool valid() const { return !siteKey.isEmpty() && !baseUrl.isEmpty() && id > 0; }
};

// Resolve what (if anything) a post can refresh from (registry-aware):
//   remote posts -> their own site+id (empty base URL = not configured)
//   local LOSN posts -> host+serverId from the sidecar's postURL
//   anything else -> invalid (button disabled with a reason)
RefreshTarget resolveRefreshTarget(const Post &post);

// Single-post re-fetch (tag refresh). Emits the raw API object.
class PostRefresher : public QObject {
    Q_OBJECT
public:
    explicit PostRefresher(QObject *parent = nullptr);
    // reqId echoes in the signals so parallel flights (import) can tell
    // responses apart; single-flight callers ignore it.
    void refresh(const RefreshTarget &target, qint64 reqId = 0);
    void cancel();
    static QJsonObject parseSingle(BooruEngine engine, const QByteArray &body,
                                   bool &ok);

signals:
    void refreshed(qint64 reqId, const QJsonObject &raw);
    void failed(qint64 reqId, const QString &error);

private:
    QNetworkAccessManager *namForProxy(const QString &proxySpec);

    class QNetworkAccessManager *m_nam;
    class QNetworkReply *m_reply = nullptr;
    QMap<QString, class QNetworkAccessManager *> m_proxyNams;
    RefreshTarget m_target;
    qint64 m_reqId = 0;
};
