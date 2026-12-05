#pragma once

// VS Code-style welcome page: resume last session, recent archives,
// open-folder picker, and the "always load last session" toggle
// (mirrored in Preferences, either side can disable it).
#include <QPointF>
#include <QSet>
#include <QWidget>

#include <QPixmap>

class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;
class QGraphicsOpacityEffect;
class QTimer;

class WelcomePage : public QWidget {
    Q_OBJECT
public:
    explicit WelcomePage(QWidget *parent = nullptr);

    // history: most-recent-first archive roots; lastRoot highlighted.
    // Missing directories are skipped.
    void setRestore(bool on);
    // "Back to last tab" button: empty label hides it (nothing to resume).
    void setLastPlace(const QString &label);
    // Hide quick-action buttons the user turned off (Preferences → General
    // → Home page) and gate the Hydrus button on Preferences → Hydrus.
    // Keys: resume, browse, favourites, downloads, hydrus, archive,
    // settings, statistics, about.
    void setHomeButtons(const QSet<QString> &hidden, bool hydrusEnabled,
                        bool genaiEnabled = false);
    // Custom background mascot (home page only); empty path hides it.
    // Animated pictures (GIF/WebP/APNG) play via QMovie.
    void setMascot(const QString &path);
    // Pictures only: videos (and unreadable files) are rejected.
    static bool isMascotFile(const QString &path);
    // Translucency (0.1-1.0) and size: height fraction of the page
    // (0.1-0.65), 1.0 = max height (full window height), 2.0 = full
    // width (window width, aspect kept, overflow cropped top).
    void setMascotOpacity(double opacity);
    void setMascotScale(double scale);
    // Right/bottom margin in px (few-px window-edge padding).
    void setMascotMargin(int px);

signals:
    void openDialogRequested();
    void browseTabRequested();
    void favTabRequested();
    void downloadsRequested();
    void hydrusTabRequested();
    void genaiTabRequested();
    void settingsRequested();
    void statisticsRequested();
    void aboutRequested();
    void resumeRequested();
    // Double-clicked the mascot: size cycled, persist it.
    void mascotScaleChanged(double scale);
    void restoreToggled(bool on);

protected:
    void resizeEvent(QResizeEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    void layoutMascot();
    // Idle easter egg: after a long pause on the home page the mascot
    // detaches from its corner and bounces around the page like a DVD
    // logo. Shift+left click starts it on demand. Any real activity
    // (click/key/wheel/resize) snaps it back.
    void noteActivity();
    void startMascotBounce();
    void stopMascotBounce();
    void stepMascotBounce();

    QCheckBox *m_always;
    QPushButton *m_resume = nullptr;
    QPushButton *m_browseBtn = nullptr;
    QPushButton *m_favBtn = nullptr;
    QPushButton *m_dlBtn = nullptr;
    QPushButton *m_hydrusBtn = nullptr;
    QPushButton *m_genaiBtn = nullptr;
    QPushButton *m_archiveBtn = nullptr;
    QPushButton *m_settingsBtn = nullptr;
    QPushButton *m_statsBtn = nullptr;
    QPushButton *m_aboutBtn = nullptr;
    QSet<QString> m_hiddenButtons;
    bool m_hydrusEnabled = false;
    bool m_genaiEnabled = false;
    QString m_lastPlaceLabel;
    void updateHomeButtons();
    QLabel *m_mascot = nullptr;
    QGraphicsOpacityEffect *m_mascotDim = nullptr;
    QPixmap m_mascotFull;
    QMovie *m_mascotMovie = nullptr; // animated mascot (null = still)
    QSize m_mascotSource;            // intrinsic frame size
    bool hasMascot() const;
    double m_mascotScale = 0.45; // height fraction (0.1-0.65), 1.0 = max
                                 // height, 2.0 = full width; cycles them
    int m_mascotMargin = 0;      // right/bottom padding in px
    QTimer *m_mascotIdle = nullptr;
    QTimer *m_mascotBounce = nullptr;
    bool m_mascotBouncing = false;
    QPointF m_mascotPos;
    QPointF m_mascotVel;
};
