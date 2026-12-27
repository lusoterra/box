#include "mediapreview.h"

#include "post.h"
#include "thumbloader.h"

#include <QBoxLayout>
#include <QDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QVBoxLayout>

namespace {
class PreviewPopup : public QDialog {
public:
    PreviewPopup(const QImage &image, const QString &title, QWidget *parent)
        : QDialog(parent), m_image(image) {
        setWindowTitle(title);
        setModal(true);
        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(0, 0, 0, 0);
        m_label = new QLabel(this);
        m_label->setAlignment(Qt::AlignCenter);
        m_label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_label->setStyleSheet(QStringLiteral("background:#0d0f14;"));
        lay->addWidget(m_label, 1);

        const QRect avail =
            screen() ? screen()->availableGeometry()
                     : QRect(QPoint(0, 0), QSize(1280, 800));
        const QSize maxSize(qMax(320, avail.width() * 85 / 100),
                            qMax(240, avail.height() * 85 / 100));
        QSize target = m_image.size();
        if (target.width() > maxSize.width() ||
            target.height() > maxSize.height()) {
            target.scale(maxSize, Qt::KeepAspectRatio);
        } else if (qMax(target.width(), target.height()) < 640) {
            const int longSide = qMin(640, qMax(maxSize.width(),
                                                maxSize.height()));
            target.scale(longSide, longSide, Qt::KeepAspectRatio);
        }
        resize(target);
        updatePixmap();
    }

protected:
    void resizeEvent(QResizeEvent *e) override {
        QDialog::resizeEvent(e);
        updatePixmap();
    }

    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton) {
            if (isFullScreen())
                showNormal();
            else
                showFullScreen();
            e->accept();
            return;
        }
        QDialog::mouseDoubleClickEvent(e);
    }

private:
    void updatePixmap() {
        if (m_image.isNull() || !m_label)
            return;
        QSize target = m_label->size();
        if (target.width() < 16 || target.height() < 16)
            target = size();
        m_label->setPixmap(QPixmap::fromImage(m_image).scaled(
            target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }

    QImage m_image;
    QLabel *m_label = nullptr;
};
} // namespace

MediaPreview::MediaPreview(QWidget *parent) : QWidget(parent) {
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    m_label = new QLabel(this);
    m_label->setAlignment(Qt::AlignCenter);
    m_label->setWordWrap(true);
    m_label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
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
    setPortrait(false);
    unsetCursor();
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
                         fi.lastModified().toMSecsSinceEpoch(), fi.size(), 1024,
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
    setPortrait(!image.isNull() && image.height() > image.width());
    setCursor(Qt::PointingHandCursor);
    updatePixmap();
}

void MediaPreview::setPortrait(bool portrait) {
    if (m_portrait == portrait)
        return;
    m_portrait = portrait;
    emit orientationChanged(m_portrait);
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

void MediaPreview::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && !m_image.isNull() &&
        rect().contains(e->position().toPoint())) {
        openPopup();
        e->accept();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}

void MediaPreview::openPopup() {
    if (m_image.isNull())
        return;
    QImage image = m_image;
    if (!m_path.isEmpty() &&
        !isVideoExt(QFileInfo(m_path).suffix().toLower())) {
        QImageReader reader(m_path);
        reader.setAutoTransform(true);
        const QSize src = reader.size();
        const int maxSide = 2560;
        if (src.isValid() &&
            (src.width() > maxSide || src.height() > maxSide)) {
            reader.setScaledSize(
                src.scaled(QSize(maxSide, maxSide), Qt::KeepAspectRatio));
        }
        const QImage large = reader.read();
        if (!large.isNull())
            image = large;
    }
    const QString title =
        m_path.isEmpty() ? tr("Preview") : QFileInfo(m_path).fileName();
    PreviewPopup popup(image, title, this);
    popup.exec();
}

namespace {
void applyPreviewLayout(MediaPreview *preview, QBoxLayout *body,
                        QWidget *content, int portraitWidth,
                        int landscapeHeight, bool portrait) {
    if (portrait) {
        body->setDirection(QBoxLayout::LeftToRight);
        preview->setMinimumWidth(portraitWidth);
        preview->setMaximumWidth(portraitWidth);
        preview->setMinimumHeight(120);
        preview->setMaximumHeight(QWIDGETSIZE_MAX);
        preview->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        body->setStretchFactor(preview, 0);
        body->setStretchFactor(content, 1);
    } else {
        body->setDirection(QBoxLayout::TopToBottom);
        preview->setMinimumWidth(0);
        preview->setMaximumWidth(QWIDGETSIZE_MAX);
        preview->setFixedHeight(landscapeHeight);
        preview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        body->setStretchFactor(preview, 0);
        body->setStretchFactor(content, 1);
    }
}
} // namespace

void installResponsivePreviewLayout(MediaPreview *preview, QBoxLayout *body,
                                    QWidget *content, int portraitWidth,
                                    int landscapeHeight) {
    applyPreviewLayout(preview, body, content, portraitWidth, landscapeHeight,
                       preview->isPortrait());
    QObject::connect(preview, &MediaPreview::orientationChanged, preview,
                     [preview, body, content, portraitWidth, landscapeHeight](
                         bool portrait) {
                         applyPreviewLayout(preview, body, content,
                                            portraitWidth, landscapeHeight,
                                            portrait);
                     });
}
