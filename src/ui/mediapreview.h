#pragma once

// Small local-media preview for import/edit dialogs: stills and animated
// pictures decode their first frame, videos ask the GUI-thread frame
// grabber. Never touches the network and never writes cache files.
#include <QImage>
#include <QWidget>

class QLabel;
class VideoThumbGrabber;

class MediaPreview : public QWidget {
    Q_OBJECT
public:
    explicit MediaPreview(QWidget *parent = nullptr);
    ~MediaPreview() override;

    void setFile(const QString &path);
    void clear();
    QString file() const { return m_path; }

protected:
    void resizeEvent(QResizeEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    void setImage(const QImage &image);
    void updatePixmap();
    void showPlaceholder(const QString &text);

    QLabel *m_label = nullptr;
    QString m_path;
    QString m_requestKey;
    QImage m_image;
    VideoThumbGrabber *m_video = nullptr;
};
