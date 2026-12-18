// Preferences of this device and the open vault.
#pragma once

#include <QDialog>
#include <QObject>
#include <QPointer>

class Session;
class QLabel;
class QPushButton;
class QTabWidget;

enum class OpenMode { Live = 0, Source = 1, Split = 2, Read = 3 };

// Device-wide preferences, kept in QSettings.
class Prefs : public QObject {
    Q_OBJECT
public:
    static constexpr int kDefaultFontSize = 15;
    static constexpr double kDefaultLineHeight = 1.65;
    static constexpr double kDefaultLetterSpacing = 0.0;
    static constexpr int kDefaultEditorWidth = 720;

    static Prefs *instance();
    int theme() const;          // Theme::Mode
    int lang() const;           // i18n::Lang
    int fontSize() const;       // 12-24 px (local-only)
    double lineHeight() const;  // 1.20-2.20 em (local-only)
    double letterSpacing() const; // -1.0..4.0 px (local-only)
    int editorWidth() const;    // 560-1080 px (local-only)
    bool fullWidth() const;     // text fills the window, ignoring editorWidth (local-only)
    int editorMode() const;     // OpenMode (0=Live, 1=Source, 2=Split, 3=Read)
    bool reduceMotion() const;
    QString defaultNoteFolder() const;
    QString defaultNoteTitle() const;
    bool attachmentCacheLocalFirst() const;
    qint64 attachmentCacheMaxBytes() const;
    bool anonymousStats() const;
    // Closing the main window keeps the app running in the system tray (macOS:
    // the menu bar) instead of quitting. On by default; falls back to quitting
    // when the desktop has no tray.
    bool closeToTray() const;
    void setTheme(int v);
    void setLang(int v);
    void setFontSize(int v);
    void setLineHeight(double v);
    void setLetterSpacing(double v);
    void setEditorWidth(int v);
    void setFullWidth(bool v);
    void resetTypography();
    void setEditorMode(int v);
    void setReduceMotion(bool v);
    void setDefaultNoteFolder(const QString &v);
    void setDefaultNoteTitle(const QString &v);
    void setAttachmentCacheLocalFirst(bool v);
    void setAttachmentCacheMaxBytes(qint64 v);
    void setAnonymousStats(bool v);
    void setCloseToTray(bool v);

signals:
    void changed();

private:
    using QObject::QObject;
};

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(Session *session, QWidget *parent = nullptr);
    void showVaultTab();
    void showAboutTab();
    void setUpdateStatus(bool checking, const QString &message = {});

signals:
    void importMarkdown();
    void importVault();
    void exportMarkdown();
    void manageBackup();
    void backupNow();
    void checkUpdates();
    void removeVault();
    void vaultRenamed();
    void prefsSynced();

private:
    QWidget *generalTab();
    QWidget *vaultTab();
    QWidget *accountTab();
    QWidget *aboutTab();

    QPointer<Session> m_session;
    QTabWidget *m_tabs;
    QWidget *m_vault = nullptr;
    QWidget *m_about = nullptr;
    QPushButton *m_checkUpdate = nullptr;
    QLabel *m_updateStatus = nullptr;
};
