// The native rendered note view: split preview, read mode, and history view.
// Builds a QTextDocument directly from the shared Ivynote AST v1 and generated
// tokens, custom-painting quote bars, rounded code/properties cards, inline
// pills, task checkboxes, due chips, file cards, and link hover underlines.
#pragma once

#include "core/markdownast.h"
#include "render_tokens.h"
#include "ui/render.h"

#include <QCache>
#include <QDate>
#include <QHash>
#include <QImage>
#include <QSet>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <functional>

class MarkdownView : public QTextBrowser {
    Q_OBJECT
public:
    explicit MarkdownView(QWidget *parent = nullptr);

    void setBaseSize(int px);
    void setTypography(int px, qreal lineHeight, qreal letterSpacing);
    void setVariant(render_tokens::Variant variant);
    render_tokens::Variant variant() const { return m_variant; }
    // 0 = fill viewport (split/history); >0 = centered column (read mode)
    void setColumnWidth(int maxWidth);
    // Explicit padding override (used by offscreen spec snapshot rendering).
    void setPadding(int horizontal, int vertical);
    // Optional overrides for deterministic rendering / tests.
    void setDarkOverride(int darkState); // -1 = follow Theme, 0 = light, 1 = dark
    void setClockOverride(const QDate &today);
    void setLanguageOverride(int zhState); // -1 = follow i18n, 0 = en, 1 = zh
    void setViewportHeightHint(int h) { m_viewportHeightHint = h; }

    QRect textColumn() const;
    // Room above the first line, for the note's title riding on the text.
    void setTopInset(int px);

    // Parses (when text changed) and renders the Markdown; keeps scroll position.
    void setMarkdown(const QString &markdown, RenderOptions opts, const QString &title = QString());
    // Renders an already-parsed AST without re-parsing.
    void setAst(const ast::Doc &doc, RenderOptions opts, const QString &title = QString());

    void refreshAttachment(const QString &id);
    void clearImageCache();
    int parseCount() const { return m_parseCount; }
    const RenderScene &scene() const { return m_scene; }

    // Renders the current document directly onto a QPainter (used by offscreen snapshots).
    void paintDocumentTo(QPainter *painter, const QRectF &clipRect, qreal dpr) const;

    std::function<QImage(const QString &id)> image;
    std::function<QImage(const QString &id)> cachedImage; // non-triggering; falls back to `image`
    std::function<QSize(const QString &id)> imageMeta;    // natural size or invalid

signals:
    void columnChanged();
    void imageZoomRequested(const QString &id); // attachment id or remote URL

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    QVariant loadResource(int type, const QUrl &name) override;
    QMimeData *createMimeDataFromSelection() const override;

private:
    bool effectiveDark() const;
    bool effectiveZh() const;
    QDate effectiveToday() const;
    qreal effectiveBasePx() const;
    int effectiveColumnWidth() const;
    int effectiveMaxImageHeight() const;

    void applyPalette();
    void applyThemeInPlace();
    void applyTypographyInPlace();
    void syncVisibleThemeSelections(const QTextBlock &first, int lastBlockNum);
    QList<QAbstractTextDocumentLayout::Selection> buildThemeSelections(const QTextBlock &first, int lastBlockNum) const;
    void rebuildDocument();
    void updateMargins();
    void applyFrameMargins();
    QImage cachedImageFor(const QString &id) const;
    QImage roundedImageFor(const QString &key, const QImage &raw, const QSize &logicalSize, qreal dpr) const;
    QImage makePlaceholder(const QSize &logicalSize, bool failed, qreal dpr) const;
    void loadVisibleImages();
    void flushPendingAttachments();
    void updateImageFormatSize(const QString &urlName, const QSize &newSize);

    QString imageAt(const QPoint &pos, QRect *rect = nullptr) const;
    void updateZoomButton(const QPoint &pos);
    QRectF taskBoxRect(const QTextBlock &b, const RenderScene::TaskBox &tb, const QPointF &off) const;
    int taskBoxAt(const QPoint &pos, int *blockNumOut = nullptr) const;
    void paintUnderText(QPainter *p, const QPointF &off, const QRectF &visible, const QTextBlock &first, int firstVis, int lastVis) const;
    void paintOverText(QPainter *p, const QPointF &off, const QRectF &visible, const QTextBlock &first) const;
    QTextBlock firstVisibleBlock(const QRectF &visible, int *firstNum, int *lastNum) const;

    class ImageZoomButton *m_zoomButton = nullptr;
    QPoint m_pressPos;
    int m_pressedTaskBlock = -1;
    QString m_hoveredAnchor;
    int m_hoveredTaskBlock = -1;

    render_tokens::Variant m_variant = render_tokens::Variant::Prose;
    int m_px = 0;                 // 0 = spec default
    qreal m_lineHeight = 0.0;     // 0 = spec default
    qreal m_letterSpacing = 0.0;
    int m_maxColumn = 0;
    int m_padH = -1;              // >=0 overrides horizontal padding
    int m_padV = -1;              // >=0 overrides vertical padding
    int m_topInset = 0;
    int m_darkOverride = -1;
    int m_zhOverride = -1;
    QDate m_todayOverride;
    int m_viewportHeightHint = 0;

    bool m_hasMarkdown = false;
    QString m_markdown;
    QString m_title;
    RenderOptions m_options;
    ast::Doc m_ast;
    int m_parseCount = 0;
    RenderScene m_scene;
    int m_themeEpoch = 1;
    int m_themedEpoch = -1;
    int m_themedFirst = -1;
    int m_themedLast = -1;

    QTimer m_resizeTimer;
    QTimer m_refreshTimer;
    QHash<QString, QUrl> m_waiting;            // remote images shown as placeholders
    QHash<QString, QUrl> m_waitingAttachments; // attachment images shown as placeholders
    QSet<QString> m_pendingAttachments;
    mutable QCache<QString, QImage> m_scaledCache;
};
