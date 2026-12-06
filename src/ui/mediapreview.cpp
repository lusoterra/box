#include "mediapreview.h"

#include "post.h"
#include "thumbloader.h"

#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QResizeEvent>
#include <QShowEvent>
#include <QVBoxLayout>

MediaPreview::MediaPreview(QWidget *parent) : QWidget(parent) {
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    m_label = new QLabel(this);
    m_label->setAlignment(Qt::AlignCenter);
    m_label->setWordWrap(true);
    m_label->setMinimumHeight(150);
    m_label->setStyleSheet(QStringLiteral(
        "background:#0d0f14;color:#7880a0;border:1px solid #2a2f3a;"
        "border-radius:4px;"));
    lay->addWidget(m_label, 1);
    setMinimumHeight(150);
    showPlaceholder(tr("No preview"));
}

MediaPreview::~MediaPreview() {
    if (m_video)
        m_video->cancel();
}

void MediaPreview::clear() {
    if (m_video) {
        m_video->cancel();
        m_video->deleteLater();
        m_video = nullptr;
    }
    m_requestKey.clear();
    m_path.clear();
    m_image = QImage();
    showPlaceholder(tr("No preview"));
}

void MediaPreview::setFile(const QString &path) {
    clear();
    if (path.isEmpty())
        return;
    const QFileInfo fi(path);
    if (!fi.isFile() || !fi.isReadable()) {
        showPlaceholder(tr("No preview"));
        return;
    }
    m_path = path;
    const QString ext = fi.suffix().toLower();
    if (isVideoExt(ext)) {
        showPlaceholder(tr("Loading video preview…"));
        m_video = new VideoThumbGrabber(this);
        m_video->setAspect(16, 9);
        m_video->setCacheDir(QString()); // preview only, no disk litter
        m_requestKey = path;
        connect(m_video, &VideoThumbGrabber::thumbnailReady, this,
                [this](const QString &key, const QImage &image) {
                    if (key == m_requestKey && !image.isNull())
                        setImage(image);
                });
        m_video->request(m_requestKey, path,
                         fi.lastModified().toMSecsSinceEpoch(), fi.size(), 360,
                         false);
        return;
    }
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (size.isValid())
        reader.setScaledSize(size.scaled(QSize(640, 480),
                                         Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull()) {
        showPlaceholder(tr("No preview"));
        return;
    }
    setImage(image);
}

void MediaPreview::setImage(const QImage &image) {
    m_image = image;
    updatePixmap();
}

void MediaPreview::updatePixmap() {
    if (m_image.isNull() || !m_label)
        return;
    QSize target = m_label->size();
    if (target.width() < 16 || target.height() < 16)
        target = QSize(320, 180);
    m_label->setPixmap(QPixmap::fromImage(m_image).scaled(
        target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_label->setText(QString());
}

void MediaPreview::showPlaceholder(const QString &text) {
    if (!m_label)
        return;
    m_label->setPixmap(QPixmap());
    m_label->setText(text);
}

void MediaPreview::resizeEvent(QResizeEvent *e) {
    QWidget::resizeEvent(e);
    updatePixmap();
}

void MediaPreview::showEvent(QShowEvent *e) {
    QWidget::showEvent(e);
    updatePixmap();
}
