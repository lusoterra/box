#pragma once

// Drop-import classification: what Box can display itself, what is a
// document we deliberately only stub (PDF/EPUB/text/...), and what is
// audio or unrecognised binary data worth warning about. Pure enough for
// unit tests; no UI.
#include "post.h"

#include <QFileInfo>
#include <QMimeDatabase>
#include <QString>

enum class DropImportKind {
    GalleryMedia, // image/gif/video that Box renders
    Document,     // pdf/epub/text/office/archive: accepted, shown as a stub
    Audio,        // never played here; warned, still importable
    Binary,       // unrecognised binary/executable: warned, still importable
};

inline DropImportKind classifyDroppedFile(const QString &path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    // Extension is the app's own truth for media (extensionless remote
    // endpoints are a different path, not a drop).
    if (isVideoExt(ext) || gifLikeExts().contains(ext) ||
        stillImageExts().contains(ext))
        return DropImportKind::GalleryMedia;
    static const QStringList audioExts = {
        QStringLiteral("mp3"),  QStringLiteral("wav"),
        QStringLiteral("flac"), QStringLiteral("ogg"),
        QStringLiteral("oga"),  QStringLiteral("opus"),
        QStringLiteral("m4a"),  QStringLiteral("aac"),
        QStringLiteral("wma"),  QStringLiteral("aiff"),
        QStringLiteral("alac"), QStringLiteral("mka")};
    if (audioExts.contains(ext))
        return DropImportKind::Audio;
    if (ext == QStringLiteral("zip") || ext == QStringLiteral("cbz") ||
        ext == QStringLiteral("cbr"))
        return DropImportKind::Document; // archive/ugoira: stub, no warning
    // MatchContent catches a .bin that is really audio, and a PDF with a
    // misleading suffix. Only runs for the drop action, not per keystroke.
    const QString mime =
        QMimeDatabase()
            .mimeTypeForFile(path, QMimeDatabase::MatchContent)
            .name()
            .toLower();
    if (mime.startsWith(QStringLiteral("image/")) ||
        mime.startsWith(QStringLiteral("video/")))
        return DropImportKind::GalleryMedia;
    if (mime.startsWith(QStringLiteral("audio/")))
        return DropImportKind::Audio;
    if (mime == QStringLiteral("application/pdf") ||
        mime == QStringLiteral("application/epub+zip") ||
        mime == QStringLiteral("application/msword") ||
        mime == QStringLiteral("application/rtf") ||
        mime.startsWith(QStringLiteral("text/")) ||
        mime.startsWith(QStringLiteral("application/vnd.")) ||
        mime.startsWith(QStringLiteral("application/x-fictionbook")) ||
        mime.startsWith(QStringLiteral("application/x-mobipocket")))
        return DropImportKind::Document;
    // Executables, fonts, databases, empty/unreadable files and plain
    // octet-stream all land here: import them if asked, but warn first.
    return DropImportKind::Binary;
}

inline bool dropImportNeedsWarning(DropImportKind kind) {
    return kind == DropImportKind::Audio || kind == DropImportKind::Binary;
}
