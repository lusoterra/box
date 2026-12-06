#pragma once

// Prompt -> tags heuristics for the GenAI tab.
//
// AI prompts are usually comma-separated booru-style tags, but some tools
// write natural language and nothing tells the model to keep underscores.
// This module normalizes attention syntax, extracts explicit namespaces
// (`artist:foo`, `character:bar`), and matches known local vocabulary
// (tags.db, Hydrus namespaces, manual overrides) so `lucky star izumi
// konata` lands in Copyright + Character when those tags are known.
//
// Every prompt word is also emitted as a search-only token, so typing
// `konata` finds a post whose prompt only says `izumi konata`.
#include "genaimetadata.h"

#include <QHash>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

namespace GenAiTags {

struct Vocabulary {
    // normalized tag -> classic bucket (artist/character/copyright/meta/general)
    QHash<QString, QString> bucketByTag;
    QSet<QString> known;
    bool isEmpty() const { return known.isEmpty(); }
};

struct Options {
    bool useVocabulary = true;
    bool includePromptWords = true;
    bool extractPromptTags = true;
    // GenAI prompts have no meaningful artist role: an artist verdict
    // (explicit namespace or classifier) lands in General instead.
    bool dropArtist = false;
    int maxPhraseWords = 6;
    int minWordLength = 2;
};

struct TagSet {
    QStringList model;
    QStringList lora;
    QStringList artist;
    QStringList character;
    QStringList copyright;
    QStringList general;
    QStringList meta;
    QMap<QString, QStringList> custom; // unknown prompt namespaces
    QStringList search;                // search-only tokens

    // Namespaced tags for the DB/sidecar (`model:`, `artist:`, plain general).
    QStringList flatTags() const;
    // flatTags() + search-only tokens, instance-normalized and deduped.
    QStringList allSearchTokens() const;
    bool isEmpty() const;
};

// Lowercase, whitespace -> '_', punctuation invalid in a search token removed,
// parentheses kept only when balanced. Never returns a namespaced value.
QString normalizeValue(const QString &raw);
// Normalize a full tag, preserving one leading namespace (`artist:foo`).
QString normalizeTag(const QString &raw);
// Sidebar/display spelling: underscores -> spaces.
QString displayTag(const QString &tag);

// Build the local vocabulary. Later maps win (cached -> hydrus -> manual).
Vocabulary buildVocabulary(const QHash<QString, QString> &cached,
                           const QHash<QString, QString> &hydrus,
                           const QHash<QString, QString> &manual);

TagSet extract(const GenAi::Metadata &metadata, const Vocabulary &vocab,
               const Options &options = {});

// Whole prompt clauses normalized as tags, for a classifier pass. This
// includes phrases the local vocabulary may have split into known single
// words (`hatsune miku` -> `hatsune_miku`), so a common character can still
// be looked up. Explicit namespaces are skipped (already bucketed).
QStringList promptCandidates(const GenAi::Metadata &metadata,
                             const Options &options = {});

} // namespace GenAiTags
