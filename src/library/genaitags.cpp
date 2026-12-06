#include "genaitags.h"

#include "tagcategories.h"

#include <QRegularExpression>

#include <algorithm>

namespace GenAiTags {
namespace {

QString baseName(QString name) {
    name = name.trimmed();
    const qsizetype slash = qMax(name.lastIndexOf(u'/'), name.lastIndexOf(u'\\'));
    if (slash >= 0)
        name = name.mid(slash + 1);
    static const QStringList exts = {
        QStringLiteral(".safetensors"), QStringLiteral(".ckpt"),
        QStringLiteral(".pt"),          QStringLiteral(".pth"),
        QStringLiteral(".bin"),         QStringLiteral(".gguf")};
    for (const QString &ext : exts) {
        if (name.endsWith(ext, Qt::CaseInsensitive)) {
            name.chop(ext.size());
            break;
        }
    }
    return name;
}

// Remove A1111/ComfyUI LoRA tags from prompt text before tag extraction.
QString stripLoraTags(QString prompt) {
    static const QRegularExpression re(
        QStringLiteral("<\\s*(?:lora|lyco)\\s*:[^>]*>"),
        QRegularExpression::CaseInsensitiveOption);
    prompt.replace(re, QStringLiteral(" "));
    return prompt;
}

// Strip attention wrappers and per-tag weights: (tag:1.2), [tag], {tag},
// ((tag)), and escaped booru parentheses.
QString stripAttention(QString s) {
    s = s.trimmed();
    s.replace(QStringLiteral("\\("), QStringLiteral("("));
    s.replace(QStringLiteral("\\)"), QStringLiteral(")"));
    s.replace(QStringLiteral("\\["), QStringLiteral("["));
    s.replace(QStringLiteral("\\]"), QStringLiteral("]"));
    s.replace(QStringLiteral("\\{"), QStringLiteral("{"));
    s.replace(QStringLiteral("\\}"), QStringLiteral("}"));

    while (s.size() >= 2) {
        const QChar first = s.front();
        const QChar last = s.back();
        if (!((first == u'(' && last == u')') ||
              (first == u'[' && last == u']') ||
              (first == u'{' && last == u'}')))
            break;
        int depth = 0;
        bool encloses = true;
        for (qsizetype i = 0; i < s.size(); ++i) {
            const QChar c = s[i];
            if (c == first) {
                ++depth;
            } else if (c == last) {
                --depth;
                if (depth == 0 && i != s.size() - 1) {
                    encloses = false;
                    break;
                }
            }
        }
        if (!encloses || depth != 0)
            break;
        s = s.mid(1, s.size() - 2).trimmed();
    }
    static const QRegularExpression weight(
        QStringLiteral(":\\s*[-+]?\\d+(?:\\.\\d+)?\\s*$"));
    s.replace(weight, QString());
    return s.trimmed();
}

QStringList splitClauses(const QString &prompt) {
    QString text = prompt;
    static const QRegularExpression breakRe(QStringLiteral("\\bBREAK\\b"));
    text.replace(breakRe, QStringLiteral(","));
    QStringList out;
    QString current;
    int depth = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c == u'\\' && i + 1 < text.size()) {
            current += c;
            current += text[++i];
            continue;
        }
        if (c == u'(' || c == u'[' || c == u'{') {
            ++depth;
            current += c;
            continue;
        }
        if (c == u')' || c == u']' || c == u'}') {
            if (depth > 0)
                --depth;
            current += c;
            continue;
        }
        if (depth == 0 &&
            (c == u',' || c == u';' || c == u'\n' || c == u'\r' ||
             c == u'|')) {
            const QString cl = current.trimmed();
            if (!cl.isEmpty())
                out << cl;
            current.clear();
            continue;
        }
        current += c;
    }
    const QString tail = current.trimmed();
    if (!tail.isEmpty())
        out << tail;
    return out;
}

QString bucketForNamespace(const QString &ns) {
    const QString n = TagCategories::normalizeKey(ns);
    if (n == QStringLiteral("model"))
        return QStringLiteral("model");
    if (n == QStringLiteral("lora") || n == QStringLiteral("lyco"))
        return QStringLiteral("lora");
    return TagCategories::classicBucket(n);
}

bool namespaceLike(const QString &ns) {
    static const QRegularExpression re(QStringLiteral("^[a-z][a-z0-9_-]{0,23}$"));
    return re.match(ns.trimmed().toLower()).hasMatch();
}

class Builder {
public:
    Builder(TagSet &out, bool dropArtist) : t(out), m_dropArtist(dropArtist) {}

    void place(const QString &bucket, const QString &rawValue) {
        const QString v = normalizeValue(rawValue);
        if (v.isEmpty() || seen.contains(v))
            return;
        seen.insert(v);
        if (bucket == QStringLiteral("model"))
            t.model << v;
        else if (bucket == QStringLiteral("lora"))
            t.lora << v;
        else if (bucket == QStringLiteral("artist"))
            (m_dropArtist ? t.general : t.artist) << v;
        else if (bucket == QStringLiteral("character"))
            t.character << v;
        else if (bucket == QStringLiteral("copyright"))
            t.copyright << v;
        else if (bucket == QStringLiteral("meta"))
            t.meta << v;
        else if (bucket == QStringLiteral("general") || bucket.isEmpty())
            t.general << v;
        else
            t.custom[bucket] << v;
    }

    void searchWord(const QString &raw, int minLength) {
        const QString v = normalizeValue(raw);
        if (v.size() >= minLength)
            searchSeen.insert(v);
    }
    void searchToken(const QString &token) {
        const QString v = normalizeTag(token);
        if (!v.isEmpty())
            searchSeen.insert(v);
    }

    void finishSearch() {
        t.search = QStringList(searchSeen.begin(), searchSeen.end());
        std::sort(t.search.begin(), t.search.end());
    }

private:
    TagSet &t;
    bool m_dropArtist = false;
    QSet<QString> seen;
    QSet<QString> searchSeen;
};

} // namespace

QString normalizeValue(const QString &raw) {
    QString s = raw.trimmed().toLower();
    if (s.isEmpty())
        return {};
    // Whitespace folds to underscores so the space-separated search model
    // treats a multiword tag as one token.
    s.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral("_"));
    QString out;
    out.reserve(s.size());
    for (const QChar c : s) {
        const ushort u = c.unicode();
        if (c.isSpace() || c.category() == QChar::Other_Control)
            continue;
        if (c == u'\'' || c == u'"' || c == u',' || c == u';' ||
            c == u'`' || c == u'<' || c == u'>' || c == u'=' || c == u'|' ||
            c == u'\\' || c == u':')
            continue;
        if (u == 0xFFFD)
            continue;
        out += c;
    }
    out.replace(QRegularExpression(QStringLiteral("_+")), QStringLiteral("_"));
    while (out.startsWith(u'_'))
        out.remove(0, 1);
    while (out.endsWith(u'_'))
        out.chop(1);
    // Booru qualifiers use balanced parentheses (name_(series)); an
    // unbalanced wrapper is a split artifact and must not enter a token.
    int depth = 0;
    bool balanced = true;
    for (const QChar c : out) {
        if (c == u'(') {
            ++depth;
        } else if (c == u')') {
            --depth;
            if (depth < 0) {
                balanced = false;
                break;
            }
        }
    }
    if (depth != 0)
        balanced = false;
    if (!balanced) {
        out.remove(u'(');
        out.remove(u')');
        out.replace(QRegularExpression(QStringLiteral("_+")),
                    QStringLiteral("_"));
        while (out.startsWith(u'_'))
            out.remove(0, 1);
        while (out.endsWith(u'_'))
            out.chop(1);
    }
    if (out.size() > 128)
        out.truncate(128);
    return out;
}

QString normalizeTag(const QString &raw) {
    const QString t = raw.trimmed();
    const qsizetype colon = t.indexOf(u':');
    if (colon > 0) {
        const QString ns = normalizeValue(t.left(colon));
        const QString value = normalizeValue(t.mid(colon + 1));
        if (!ns.isEmpty() && !value.isEmpty())
            return ns + u':' + value;
    }
    return normalizeValue(t);
}

QString displayTag(const QString &tag) {
    QString s = tag;
    s.replace(u'_', u' ');
    return s;
}

Vocabulary buildVocabulary(const QHash<QString, QString> &cached,
                           const QHash<QString, QString> &hydrus,
                           const QHash<QString, QString> &manual) {
    Vocabulary v;
    const auto add = [&v](const QHash<QString, QString> &map) {
        for (auto it = map.begin(); it != map.end(); ++it) {
            const QString tag = normalizeValue(it.key());
            if (tag.isEmpty())
                continue;
            QString bucket = TagCategories::classicBucket(it.value());
            if (bucket.isEmpty())
                bucket = QStringLiteral("general");
            v.bucketByTag.insert(tag, bucket);
            v.known.insert(tag);
        }
    };
    add(cached);
    add(hydrus);
    add(manual);
    return v;
}

TagSet extract(const GenAi::Metadata &metadata, const Vocabulary &vocab,
               const Options &options) {
    TagSet t;
    Builder b(t, options.dropArtist);

    const QString model = normalizeValue(baseName(metadata.modelName));
    if (!model.isEmpty())
        b.place(QStringLiteral("model"), model);
    for (const GenAi::Lora &l : metadata.loras) {
        const QString name = normalizeValue(baseName(l.name));
        if (!name.isEmpty())
            b.place(QStringLiteral("lora"), name);
    }

    QString prompt = stripLoraTags(metadata.prompt);
    for (const GenAi::CharacterPrompt &cp : metadata.characterPrompts) {
        if (cp.prompt.trimmed().isEmpty())
            continue;
        if (!prompt.contains(cp.prompt))
            prompt += QStringLiteral(", ") + cp.prompt;
    }

    if (options.extractPromptTags)
    for (const QString &rawClause : splitClauses(prompt)) {
        const QString clause = stripAttention(rawClause);
        if (clause.isEmpty())
            continue;

        // Explicit prompt namespaces (`artist:foo`, `character:bar`) win
        // over the local vocabulary.
        const qsizetype colon = clause.indexOf(u':');
        if (colon > 0) {
            const QString ns = clause.left(colon).trimmed().toLower();
            const QString value = clause.mid(colon + 1).trimmed();
            if (!value.isEmpty() && namespaceLike(ns)) {
                const QString bucket = bucketForNamespace(ns);
                if (!bucket.isEmpty())
                    b.place(bucket, value);
                else
                    b.place(ns, value);
                b.searchWord(value, options.minWordLength);
                for (const QString &word :
                     value.split(QRegularExpression(QStringLiteral("[_\\s]+")),
                                 Qt::SkipEmptyParts))
                    b.searchWord(word, options.minWordLength);
                continue;
            }
        }

        const QString whole = normalizeValue(clause);
        if (whole.isEmpty())
            continue;

        if (options.includePromptWords)
            b.searchWord(whole, options.minWordLength);

        const QStringList words =
            clause.split(QRegularExpression(QStringLiteral("\\s+")),
                         Qt::SkipEmptyParts);
        if (words.size() <= 1) {
            if (options.useVocabulary && vocab.known.contains(whole))
                b.place(vocab.bucketByTag.value(whole,
                                                QStringLiteral("general")),
                        whole);
            else
                b.place(QStringLiteral("general"), whole);
            continue;
        }

        if (options.useVocabulary && vocab.known.contains(whole)) {
            b.place(vocab.bucketByTag.value(whole, QStringLiteral("general")),
                    whole);
            for (const QString &w : words)
                b.searchWord(w, options.minWordLength);
            continue;
        }

        int runStart = -1;
        int i = 0;
        auto flushRun = [&](int end) {
            if (runStart < 0 || end <= runStart)
                return;
            const QStringList run = words.mid(runStart, end - runStart);
            for (const QString &w : run)
                b.searchWord(w, options.minWordLength);
            b.place(QStringLiteral("general"),
                    run.join(QStringLiteral("_")));
            runStart = -1;
        };

        while (i < words.size()) {
            int bestLen = 0;
            QString bestTag;
            QString bestBucket;
            if (options.useVocabulary) {
                const int maxLen =
                    qMin(options.maxPhraseWords, int(words.size()) - i);
                for (int len = maxLen; len >= 1; --len) {
                    const QString candidate = normalizeValue(
                        words.mid(i, len).join(QStringLiteral("_")));
                    if (candidate.isEmpty() ||
                        !vocab.known.contains(candidate))
                        continue;
                    bestLen = len;
                    bestTag = candidate;
                    bestBucket = vocab.bucketByTag.value(
                        candidate, QStringLiteral("general"));
                    break;
                }
            }
            if (bestLen > 0) {
                flushRun(i);
                b.place(bestBucket, bestTag);
                for (int j = i; j < i + bestLen; ++j)
                    b.searchWord(words.at(j), options.minWordLength);
                i += bestLen;
            } else {
                if (runStart < 0)
                    runStart = i;
                ++i;
            }
        }
        flushRun(static_cast<int>(words.size()));
    }

    // Structured search operators mirror the booru query model.
    const auto addToken = [&b](const QString &key, const QString &value) {
        const QString v = normalizeValue(value);
        if (!v.isEmpty())
            b.searchToken(key + u':' + v);
    };
    addToken(QStringLiteral("software"), metadata.software);
    if (!model.isEmpty())
        b.searchToken(QStringLiteral("model:") + model);
    for (const GenAi::Lora &l : metadata.loras) {
        const QString name = normalizeValue(baseName(l.name));
        if (!name.isEmpty())
            b.searchToken(QStringLiteral("lora:") + name);
    }
    addToken(QStringLiteral("sampler"), metadata.sampler);
    addToken(QStringLiteral("scheduler"), metadata.scheduler);
    if (metadata.steps > 0)
        b.searchToken(QStringLiteral("steps:") + QString::number(metadata.steps));
    if (metadata.cfg > 0)
        b.searchToken(QStringLiteral("cfg:") +
                      QString::number(metadata.cfg, 'g', 6));
    if (!metadata.seed.isEmpty())
        addToken(QStringLiteral("seed"), metadata.seed);
    if (metadata.width > 0 && metadata.height > 0)
        b.searchToken(QStringLiteral("size:%1x%2")
                          .arg(metadata.width)
                          .arg(metadata.height));
    if (metadata.denoise > 0)
        b.searchToken(QStringLiteral("denoise:") +
                      QString::number(metadata.denoise, 'g', 4));

    b.finishSearch();
    return t;
}

QStringList promptCandidates(const GenAi::Metadata &metadata,
                             const Options &options) {
    QStringList out;
    QSet<QString> seen;
    QString prompt = stripLoraTags(metadata.prompt);
    for (const GenAi::CharacterPrompt &cp : metadata.characterPrompts) {
        if (!cp.prompt.trimmed().isEmpty() && !prompt.contains(cp.prompt))
            prompt += QStringLiteral(", ") + cp.prompt;
    }
    for (const QString &rawClause : splitClauses(prompt)) {
        const QString clause = stripAttention(rawClause);
        if (clause.isEmpty())
            continue;
        const qsizetype colon = clause.indexOf(u':');
        if (colon > 0 && namespaceLike(clause.left(colon).trimmed().toLower()))
            continue; // explicit namespace: already bucketed
        const QString whole = normalizeValue(clause);
        if (whole.isEmpty() || seen.contains(whole))
            continue;
        const int words = static_cast<int>(whole.count(u'_')) + 1;
        if (words > options.maxPhraseWords)
            continue;
        seen.insert(whole);
        out << whole;
    }
    return out;
}

QStringList TagSet::flatTags() const {
    QStringList out;
    QSet<QString> seen;
    const auto add = [&out, &seen](const QString &ns,
                                   const QStringList &values) {
        for (const QString &v : values) {
            const QString token = ns.isEmpty() ? v : ns + u':' + v;
            if (v.isEmpty() || seen.contains(token))
                continue;
            seen.insert(token);
            out << token;
        }
    };
    add(QStringLiteral("model"), model);
    add(QStringLiteral("lora"), lora);
    add(QStringLiteral("artist"), artist);
    add(QStringLiteral("character"), character);
    add(QStringLiteral("copyright"), copyright);
    add(QString(), general);
    add(QStringLiteral("meta"), meta);
    for (auto it = custom.begin(); it != custom.end(); ++it) {
        if (!it.key().isEmpty())
            add(it.key(), it.value());
    }
    return out;
}

QStringList TagSet::allSearchTokens() const {
    QStringList out;
    QSet<QString> seen;
    for (const QString &tag : flatTags()) {
        const QString t = normalizeTag(tag);
        if (!t.isEmpty() && !seen.contains(t)) {
            seen.insert(t);
            out << t;
        }
    }
    for (const QString &tag : search) {
        const QString t = normalizeTag(tag);
        if (!t.isEmpty() && !seen.contains(t)) {
            seen.insert(t);
            out << t;
        }
    }
    return out;
}

bool TagSet::isEmpty() const {
    return model.isEmpty() && lora.isEmpty() && artist.isEmpty() &&
           character.isEmpty() && copyright.isEmpty() && general.isEmpty() &&
           meta.isEmpty() && custom.isEmpty();
}

} // namespace GenAiTags
