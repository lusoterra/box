#pragma once

// Small local-media preview for import/edit dialogs: stills and animated
// pictures decode their first frame, videos ask the GUI-thread frame
// grabber. Never touches the network and never writes cache files.
// Clicking the picture opens a larger popup; double-clicking the popup
// toggles fullscreen.
#include <QImage>
#include <QWidget>

class QBoxLayout;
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
    bool isPortrait() const { return m_portrait; }

signals:
    void orientationChanged(bool portrait);

protected:
    void resizeEvent(QResizeEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;

private:
    void setImage(const QImage &image);
    void setPortrait(bool portrait);
    void updatePixmap();
    void showPlaceholder(const QString &text);
    void openPopup();

    QLabel *m_label = nullptr;
    QString m_path;
    QString m_requestKey;
    QImage m_image;
    bool m_portrait = false;
    VideoThumbGrabber *m_video = nullptr;
};

// Lays `preview` above `content` the historical way for landscape/square
// media, and beside it (preview left, editor boxes right) for portrait
// media. Re-evaluates when a video frame arrives with a portrait shape.
void installResponsivePreviewLayout(MediaPreview *preview, QBoxLayout *body,
                                    QWidget *content,
                                    int portraitWidth = 220,
                                    int landscapeHeight = 180);
