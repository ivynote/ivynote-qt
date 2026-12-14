// Native Markdown rendering from the shared AST v1 (spec/render/README.md)
// and generated tokens (render_tokens.h).
//
// Two outputs share the same AST:
//  - buildMarkdownDocument(): populates a QTextDocument directly for MarkdownView,
//    collecting custom-painted decorations in RenderScene.
//  - renderMarkdown(): produces sanitized plain HTML for the clipboard and
//    inline editor helpers.
#pragma once

#include "core/markdownast.h"
#include "render_tokens.h"

#include <QColor>
#include <QDate>
#include <QFont>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSize>
#include <QString>
#include <QTextObjectInterface>
#include <functional>

class QTextDocument;
class QTextFrame;

struct RenderOptions {
    std::function<QString(const QString &title)> resolveTitle; // note id or ""
    std::function<QString(const QString &id)> resourceKind;    // image/video/audio/file or ""
    std::function<QString(const QString &id)> resourceName;
    bool interactiveTasks = false;
    // Keep https images as <img> in clipboard/inline HTML; otherwise links.
    bool remoteImages = false;
    // Render front matter properties card when present.
    bool showProperties = true;
    // Syntax highlight fenced code blocks (L1).
    bool syntaxHighlight = true;
};

struct DocBuildOptions {
    RenderOptions render;
    render_tokens::Variant variant = render_tokens::Variant::Prose;
    bool dark = false;
    qreal baseSizePx = 0.0;        // 0 = use variant's base.size
    qreal lineHeightOverride = 0.0; // 0 = use variant's base.lineHeight
    qreal letterSpacing = 0.0;
    int columnWidth = 680;
    int viewportHeight = 800;
    QDate today = QDate::currentDate();
    bool zh = true;
    QString title; // optional H1 prepended (e.g. history dialog)

    // Optional image size oracle so placeholders reserve exact aspect ratio
    // and loaded images scale down (never up) capped at maxHeight.
    std::function<QSize(const QString &key)> imageNaturalSize;
    std::function<bool(const QString &key)> imageLoaded;
};

struct RenderScene {
    struct QuoteBar {
        int firstBlock = 0;
        int lastBlock = 0;
        qreal x = 0.0;
        qreal width = 2.0;
        QColor color;
    };

    struct FrameCard {
        QTextFrame *frame = nullptr;
        int firstBlock = 0;
        int lastBlock = 0;
        qreal radius = 0.0;
        QColor background;
    };

    struct RuleLine {
        int blockNumber = 0;
        qreal height = 1.0;
        QColor color;
    };

    struct TaskBox {
        int blockNumber = 0;
        int taskIndex = 0;
        bool checked = false;
        bool interactive = false;
        qreal x = 0.0;
        qreal topOffset = 0.0;
        qreal size = 16.0;
        qreal radius = 4.0;
        qreal border = 1.5;
        QColor borderColor;
        QColor checkedColor;
        QColor checkColor;
        QColor surfaceColor;
    };

    struct InlinePill {
        int startPos = 0; // block-relative character offset (inclusive)
        int length = 0;
        qreal padX = 0.0;
        qreal padY = 0.0;
        qreal radius = 0.0;
        QColor background;
    };

    struct LinkUnderline {
        int startPos = 0; // block-relative character offset
        int length = 0;
        QString href;
        bool missing = false;
        QColor color;
        QColor hoverColor;
        qreal thickness = 1.0;
        qreal offset = 3.0;
    };

    QList<QuoteBar> quotes;
    QList<FrameCard> frameCards;
    QHash<int, RuleLine> rules;
    QHash<int, TaskBox> taskBoxes;
    QHash<int, QList<InlinePill>> inlinePills;
    QHash<int, QList<LinkUnderline>> linkUnderlines;
    QHash<QString, int> headingAnchors;  // slug -> blockNumber
    QHash<int, QString> objectPlainText; // doc position -> plain text for copy
    QHash<QString, QSize> imageSizes;    // image key -> reserved logical size
    QList<int> collapsedBlocks;          // zero-height helper blocks around frames/tables

    void clear() {
        quotes.clear();
        frameCards.clear();
        rules.clear();
        taskBoxes.clear();
        inlinePills.clear();
        linkUnderlines.clear();
        headingAnchors.clear();
        objectPlainText.clear();
        imageSizes.clear();
        collapsedBlocks.clear();
    }
};

// Custom QTextObjectInterface types for inline spacing, due chips and file cards.
namespace render_objects {
inline constexpr int kSpacer = QTextFormat::UserObject + 1;
inline constexpr int kDueChip = QTextFormat::UserObject + 2;
inline constexpr int kFileCard = QTextFormat::UserObject + 3;

inline constexpr int kPropSpacerWidth = QTextFormat::UserProperty + 10;
inline constexpr int kPropText = QTextFormat::UserProperty + 11;
inline constexpr int kPropFg = QTextFormat::UserProperty + 12;
inline constexpr int kPropBg = QTextFormat::UserProperty + 13;
inline constexpr int kPropFont = QTextFormat::UserProperty + 14;
inline constexpr int kPropPadX = QTextFormat::UserProperty + 15;
inline constexpr int kPropPadY = QTextFormat::UserProperty + 16;
inline constexpr int kPropMarginLeft = QTextFormat::UserProperty + 17;
inline constexpr int kPropRadius = QTextFormat::UserProperty + 18;
inline constexpr int kPropLineHeight = QTextFormat::UserProperty + 19;
inline constexpr int kPropIcon = QTextFormat::UserProperty + 20;
inline constexpr int kPropGap = QTextFormat::UserProperty + 21;
inline constexpr int kPropBasePx = QTextFormat::UserProperty + 22;
} // namespace render_objects

// Installs the inline object handler on `doc`'s layout (idempotent per document).
void ensureInlineObjectHandler(QTextDocument *doc);

// Resolves a font role from tokens.json's fallback chain.
QFont proseFontForRole(render_tokens::FontRole role, qreal px, int weight = QFont::Normal, qreal letterSpacing = 0.0);

// Computes scaled image size: scales down to fit (maxW, maxH), never up.
QSize scaledImageSize(const QSize &natural, int maxW, int maxH);

// Builds `doc` directly from `astDoc` using the generated tokens and fills `scene`.
void buildMarkdownDocument(QTextDocument *doc, const ast::Doc &astDoc, const DocBuildOptions &opts, RenderScene *scene);

// Plain, sanitized HTML from the AST (for clipboard rich copy and editor helpers).
QString renderMarkdown(const QString &markdown, const RenderOptions &opts = {});

// Internal link schemes used in rendered documents:
//   ivy-wiki:<percent-encoded target[#heading]>
//   ivy://note/<id>, ivy://res/<id>
//   ivy-task:<n>
bool isSafeExternalUrl(const QString &url);
