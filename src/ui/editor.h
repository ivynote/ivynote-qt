// The Markdown editor: plain text in, plain text out. Live and source modes
// share it; the split view pairs it (source) with a rendered preview.
#pragma once

#include "ui/highlighter.h"

#include <QCache>
#include <QHash>
#include <QSet>
#include <QImage>
#include <QPixmap>
#include <QTimer>
#include <QVariantAnimation>
#include <QTextBlockFormat>
#include <QTextEdit>
#include <functional>

class QCompleter;
class QFrame;
class QListWidget;
class QListWidgetItem;
class QPainter;
class QLineEdit;
class QStringListModel;

class MarkdownEditor : public QTextEdit {
    Q_OBJECT
public:
    explicit MarkdownEditor(QWidget *parent = nullptr);
    ~MarkdownEditor() override;

    void setMarkdown(const QString &text); // loads a note; resets undo
    // Undo and redo step over layout-only changes along with their edit.
    void undo();
    void redo();
    QString markdown() const { return toPlainText(); }
    // Replaces the text with the smallest edit, keeping the cursor in place.
    void applyRemote(const QString &text);

    void setMode(MarkdownHighlighter::Mode m);
    MarkdownHighlighter::Mode mode() const { return m_hl->mode(); }
    void setFontSize(int px);
    void setTypography(int px, qreal lineHeight, qreal letterSpacing);
    int fontSize() const { return m_px; }
    qreal lineHeight() const { return m_lineHeight; }
    qreal letterSpacing() const { return m_letterSpacing; }
    void setColumnWidth(int maxWidth);
    int columnWidth() const { return m_maxColumn; }
    // The text column inside the editor, in its own coordinates.
    QRect textColumn() const;
    // Room above the first line, for the note's title riding on the text.
    void setTopInset(int px);
    int topInset() const { return m_topInset; }
    int appliedTopInset() const; // what the document has now (see restoreTopInset)
    void setWikiTitles(const QStringList &titles);
    void refreshAttachment(const QString &id);
    void clearImageCache();
    void insertBlockText(const QString &markdown); // on its own line at the cursor
    // Inserts attachment Markdown at the latest cursor (or end if untouched),
    // leaving cursor on the line after the attachment without forcing focus.
    void insertAttachmentMarkdown(const QString &markdown);
    // Replaces `ivy://res/<localId>` with `ivy://res/<remoteId>` in place while
    // keeping cursor, selection, scroll position and focus untouched.
    bool replaceResourceId(const QString &localId, const QString &remoteId);
    void scrollToLine(int line);
    void showInsertMenu();
    void openDuePicker();
    bool inlinePopupVisible() const;
    QStringList inlinePopupItemIds() const;
    bool editTableCell(int row, int column); // table at the current cursor
    bool tableAction(const QString &action); // row/column actions on the active cell
    void commitPendingCell();
    void insertElement(const QString &id);
    void toggleFormat(const QString &mark);
    void setHeading(int level);
    void toggleList(const QString &kind); // "1." / "-" / "- [ ]"

    // Wiring to the vault.
    std::function<QImage(const QString &id)> image;
    std::function<QImage(const QString &id)> cachedImage; // non-triggering cache lookup; falls back to `image`
    std::function<QSize(const QString &id)> imageMeta;
    std::function<QString(const QString &id)> attachmentKind;
    std::function<bool(const QString &title)> wikiExists;

signals:
    void edited();
    void imageZoomRequested(const QString &id); // attachment id or remote URL
    void topInsetApplied();
    void linkActivated(const QString &target, bool wiki);
    void attachmentRequested();
    void filesDropped(const QStringList &paths);
    void imagePasted(const QImage &image);
    void cursorLineChanged(int line);
    void columnChanged();

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void inputMethodEvent(QInputMethodEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    bool canInsertFromMimeData(const QMimeData *source) const override;
    void insertFromMimeData(const QMimeData *source) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void focusInEvent(QFocusEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;

private:
    enum class PopupKind { None, Slash, Date };
    QTextCursor tableRange(const QTextBlock &block) const;
    bool tableCellAt(const QPoint &point, int *row, int *column, QTextBlock *header) const;
    void closeTableCell(bool save);
    void saveTableCell();
    void positionTableCell();
    QLineEdit *m_cellEdit;
    QTextCursor m_cellAnchor;
    int m_cellRow = 0, m_cellColumn = 0;
    bool m_closingCell = false;
    bool m_cellSaveStarted = false;
    int m_cellSaveRevision = -1;
    QImage imageFor(const QString &id) const; // attachment or remote URL (triggers async load)
    QImage cachedImageFor(const QString &id) const; // memory-only lookup
    QImage scaledImageFor(const QString &id, int maxWidth) const;
    QPixmap roundedPixmapFor(const QString &id, const QSize &size, qreal dpr) const;
    void preloadNearbyImages(const QTextBlock &firstVisible, const QRectF &visible) const;
    void flushPendingAttachments();
    void updateActive();
    void updateLineHeightCache();
    void applyLineHeight();
    void applyFrameMargins();
    void finishLayout();
    // The rendered image under `pos` (viewport coordinates) and its rectangle.
    QString imageAt(const QPoint &pos, QRect *rect = nullptr) const;
    bool viewportEvent(QEvent *e) override;
    void updateZoomButton(const QPoint &pos);
    void restoreTopInset();
    void updateMargins();
    int sideMargin() const;
    QList<QRectF> spanRects(const QTextBlock &block, int start, int end, const QFont &font, qreal padY) const;
    void updateCompletion();
    void insertCompletion(const QString &title);
    void updateInlinePopup();
    void hideInlinePopup(bool revertAutoSlash = false);
    void positionInlinePopup();
    void moveInlinePopupSelection(int delta);
    void acceptInlinePopupItem(QListWidgetItem *item);
    void openDuePickerForBlock(const QTextBlock &block);
    void toggleTaskAtBlock(const QTextBlock &block);
    bool continueList();
    const LinkSpan *linkAt(const QPoint &pos, QTextBlock *blockOut) const;
    const TaskMarkerSpan *taskMarkerAt(const QPoint &pos, QTextBlock *blockOut) const;
    int taskAt(const QPoint &pos, QTextBlock *blockOut) const;
    QRectF charRect(const QTextBlock &block, int pos) const;
    void paintTableRow(QPainter &p, const QTextBlock &block, const QRectF &r) const;
    QTextBlockFormat blockFormatFor(const QTextBlock &b) const;
    void relayout(const QList<int> &blocks, bool afterEdit);
    void setActiveLines(int first, int last);
    void paintRendered(QTextBlock first);

    MarkdownHighlighter *m_hl;
    QCompleter *m_completer;
    QStringListModel *m_titles;
    QFrame *m_popup = nullptr;
    QListWidget *m_popupList = nullptr;
    PopupKind m_popupKind = PopupKind::None;
    int m_popupFrom = -1;
    int m_popupTo = -1;
    bool m_slashAutoInserted = false;
    int m_slashAutoStart = -1;
    bool m_loading = false;
    bool m_relayout = false;
    QList<int> m_toRelayout;    // lines of the change being made
    bool m_editPending = false; // the change being made is the user's
    bool m_undoing = false;
    int m_seenRevision = -1;
    QVariantAnimation m_reveal;
    QPixmap m_revealShot;
    int m_maxColumn = 720;
    int m_topInset = 0;
    class ImageZoomButton *m_zoomButton = nullptr;
    bool m_insetStale = false;
    int m_px = 15;
    qreal m_lineHeight = 1.65;
    qreal m_letterSpacing = 0.0;
    bool m_typographyReady = false;
    int m_bodyLhPct = 125;
    int m_codeLhPct = 115;
    int m_headingLhPct[6] = {100, 100, 105, 110, 110, 110};
    int m_lastLine = -1;
    bool m_userPlacedCursor = false;
    mutable QCache<QString, QPixmap> m_pixmapCache;
    mutable QCache<QString, QImage> m_scaledImageCache;
    QSet<QString> m_pendingAttachments;
    QTimer m_refreshTimer;
};
