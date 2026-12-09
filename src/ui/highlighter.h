// Live rendering for the Markdown editor (guide 11.3). The document stays
// plain Markdown: only character formats change. On lines without the cursor
// syntax is shrunk to nothing and drawn over (checkboxes, bullets, rules,
// images); the cursor's line shows its source.
#pragma once

#include <QFont>
#include <QHash>
#include <QImage>
#include <QSharedPointer>
#include <QTimer>
#include <QSet>
#include <QSize>
#include <QSyntaxHighlighter>
#include <QTextBlockUserData>
#include <algorithm>
#include <functional>

struct LinkSpan {
    int start = 0; // within the block
    int end = 0;
    QString target; // URL, "ivy://..." or wiki inner text
    bool wiki = false;
};

struct TaskMarkerSpan {
    enum Kind { Due, Repeat, Done };
    int start = 0; // within the block
    int end = 0;
    Kind kind = Due;
};

class BlockInfo : public QTextBlockUserData {
public:
    enum Kind { Text, Fence, Code, Heading, Quote, Rule, Image, ImageParagraph, ReferenceDefinition, Table, Blank };
    Kind kind = Text;
    int level = 0;
    int tableRow = -1; // 0 header, 1 delimiter, 2… body
    bool active = false;
    QList<QPair<int, bool>> tasks; // position of '[' and whether done
    QList<int> taskBoxes;          // where each task's checkbox is drawn
    QList<int> bullets;            // position of the list marker
    QList<int> bulletDepth;        // nesting level of each bullet (0 = top)
    int listIndent = -1;           // list items: leading whitespace, in columns
    int listDepth = 0;             // list items: nesting level
    qreal hang = 0;                // hanging indent of wrapped lines (lists, quotes)
    qreal outdent = 0;             // heading markers hang left of the text by this much
    struct Span {
        int start = 0, end = 0; // [start, end) including the marks
        int px = 0;             // the span's font size
    };
    QList<Span> codeSpans;          // inline code, drawn on a pill
    QList<Span> markSpans;          // ==highlight==
    QString lang;                  // fenced code: the block's language
    bool fenceOpen = false;        // fence line that opens a block
    QList<LinkSpan> links;
    QList<TaskMarkerSpan> taskMarkers;
    QString imageId;
    QSet<QString> imageIds;
    bool imageParagraphMissing = false;
    QSharedPointer<QTextDocument> imageDocument;
    QSize imageSize; // reserved display size
};

class MarkdownHighlighter : public QSyntaxHighlighter {
    Q_OBJECT
public:
    enum Mode { Live, Source };
    explicit MarkdownHighlighter(QTextDocument *doc);

    void setMode(Mode m);
    Mode mode() const { return m_mode; }
    void setFontSize(int px);
    void setTypography(int px, qreal letterSpacing, qreal bodyLineFactor, qreal codeLineFactor);
    int fontSize() const { return m_px; }
    qreal letterSpacing() const { return m_letterSpacing; }
    // Typography shared with the preview: heading sizes relative to the body.
    static qreal headingScale(int level);
    static QFont headingFont(qreal bodyPx, int level);
    static int tablePx(int bodyPx) { return std::max(11, bodyPx - 1); }
    // A table cell's inline Markdown, laid out (bold, code, links…). Cached;
    // the pointer is valid until the next call.
    static QTextDocument *tableCellDocument(const QString &cell, int px, bool header, qreal letterSpacing);
    static int codePx(int bodyPx) { return std::max(12, qRound(bodyPx * 0.88)); }
    // Which blocks show their source (the cursor's lines).
    void setActive(int first, int last);
    int activeFirst() const { return m_first; }
    int activeLast() const { return m_last; }
    void setColumnWidth(int w) { m_columnWidth = w; }
    void setViewportHeight(int h) { m_viewportHeight = h; }

    struct TableGeometry {
        int start = -1;            // block number of the header
        int cols = 0;
        QList<qreal> x;            // column edges from the table's left, cols + 1
        QList<int> align;          // per column
        QList<qreal> rowHeight;    // per row, delimiter included
    };
    TableGeometry tableGeometry(const QTextBlock &row) const;
    int columnWidth() const { return m_columnWidth; }
    QSize displaySize(const QString &id) const;
    // Blocks whose kind or hanging indent changed since the last call.
    QList<int> takeChanged() { QList<int> l(m_changed.begin(), m_changed.end()); m_changed.clear(); return l; }

    std::function<bool(const QString &title)> wikiExists;
    // Non-triggering cached image loader (already scaled to <= maxWidth).
    std::function<QImage(const QString &id, int maxWidth)> imageLoader;
    std::function<QSize(const QString &id)> imageSize; // natural size or invalid
    std::function<QString(const QString &id)> attachmentKind;

protected:
    void highlightBlock(const QString &text) override;

private:
    void rebuildFonts();
    QFont withSpacing(QFont f) const;
    void hide(int start, int len);
    qreal advance(const QTextCharFormat &f, const QString &text) const;
    QTextCharFormat tallChar(qreal height, qreal lineFactor = -1.0) const;
    bool tableBlock(const QString &text, BlockInfo *info, bool live, bool active, const QFont &mono);
    void inlineSpans(const QString &text, int from, BlockInfo *info, bool live, const QTextCharFormat &base);
    const QString &referenceDefinitions() const;

    QTimer m_referenceTimer;
    mutable QString m_referenceDefinitions;
    mutable int m_refRevision = -1;
    QString m_lastRefDefinitions;
    mutable qreal m_tallRatio = 0;
    Mode m_mode = Live;
    int m_px = 15;
    qreal m_letterSpacing = 0.0;
    qreal m_bodyLineFactor = 1.25;
    qreal m_codeLineFactor = 1.15;
    QFont m_monoLiveFont;
    QFont m_monoSourceFont;
    QFont m_inlineCodeFont;
    QFont m_headingMarkFont;
    QFont m_headingFonts[6];
    int m_first = -1, m_last = -1;
    int m_columnWidth = 720;
    int m_viewportHeight = 800;
    mutable QHash<int, TableGeometry> m_tables;
    QSet<int> m_changed;
    mutable int m_tableRevision = -1, m_tablePx = 0, m_tableWidth = 0;
    mutable qreal m_tableLetterSpacing = 0.0;
};
