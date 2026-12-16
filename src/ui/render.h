// Native Markdown rendering from the shared AST v1 (spec/render/README.md)
// and generated tokens (render_tokens.h).
//
// Two outputs share the same AST:
//  - buildMarkdownDocument(): populates a QTextDocument directly for MarkdownView,
//    collecting custom-painted decorations and lightweight theme/font metadata in
//    RenderScene so theme and typography switches update in place.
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
#include <cstdint>
#include <functional>

class QTextDocument;
class QTextFrame;
class QTextTable;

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
    qreal baseSizePx = 0.0;         // 0 = use variant's base.size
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

namespace render_roles {
enum class ColorRole : uint8_t {
    Default, // inherits QPalette::Text (ink)
    Ink2,
    Muted,
    Faint,
    Link,
    WikiMissing,
    DoneTask,
    TableHead,
    Notice,
    PropsKey,
    SynKeyword,
    SynType,
    SynString,
    SynNumber,
    SynComment,
    SynFunction,
};

enum class DueState : uint8_t { Normal = 0, Today = 1, Over = 2, Repeat = 3, Done = 4 };
enum class SpacerKind : uint8_t { InlineCode = 0, Mark = 1 };

enum class BlockScaleKind : uint8_t {
    Body,
    Heading1,
    Heading2,
    Heading3,
    Heading4,
    Heading5,
    Heading6,
    TableCell,
    PropsCell,
    Notice,
};
} // namespace render_roles

QColor resolveColorRole(render_roles::ColorRole role, const render_tokens::ProseSpec &spec, bool dark);

struct RenderScene {
    struct QuoteBar {
        int firstBlock = 0;
        int lastBlock = 0;
        qreal x = 0.0;
        qreal width = 2.0;
        render_tokens::ColorRef color;
    };

    struct FrameCard {
        QTextFrame *frame = nullptr;
        int firstBlock = 0;
        int lastBlock = 0;
        qreal radius = 0.0;
        render_tokens::ColorRef background;
    };

    struct RuleLine {
        int blockNumber = 0;
        qreal height = 1.0;
        render_tokens::ColorRef color;
    };

    struct ListMarker {
        int blockNumber = 0;
        qreal x = 0.0;       // bullet center (unordered) or right edge (ordered)
        int depth = 0;       // nesting depth for unordered bullets
        QString orderedText; // empty for unordered bullets; e.g. "1." for ordered
        render_tokens::ColorRef color;
    };

    struct TaskBox {
        int blockNumber = 0;
        int taskIndex = 0;
        bool checked = false;
        bool interactive = false;
        qreal x = 0.0;
    };

    struct InlinePill {
        int startPos = 0; // block-relative character offset (inclusive)
        int length = 0;
        bool isCode = true;
    };

    struct LinkUnderline {
        int startPos = 0; // block-relative character offset
        int length = 0;
        QString href;
        bool missing = false;
    };

    // Non-default colored spans per block, used for O(visible) in-place theme switches.
    struct ThemedSpan {
        int startPos = 0;
        int length = 0;
        render_roles::ColorRole role = render_roles::ColorRole::Default;
    };

    struct ThemedTable {
        QTextTable *table = nullptr;
        int firstBlock = 0;
        int lastBlock = 0;
        int rows = 0;
        int cols = 0;
        qreal border = 1.0;
        bool hasHeader = false;
    };

    // Per-block / per-span typography metadata for in-place font-size relayout.
    struct SizedBlock {
        int blockNumber = 0;
        render_roles::BlockScaleKind kind = render_roles::BlockScaleKind::Body;
        qreal baseLeft = 0.0; // task checkbox x, used to recompute task leftMargin
        bool isTask = false;
    };

    struct ScaledSpan {
        int blockNumber = 0;
        int startPos = 0;
        int length = 0;
        render_tokens::FontRole role = render_tokens::FontRole::Sans;
        qreal emFactor = 1.0; // relative to basePx
        int weight = QFont::Normal;
    };

    QList<QuoteBar> quotes;
    QList<FrameCard> frameCards;
    QHash<int, RuleLine> rules;
    QHash<int, ListMarker> listMarkers;
    QHash<int, TaskBox> taskBoxes;
    QHash<int, QList<InlinePill>> inlinePills;
    QHash<int, QList<LinkUnderline>> linkUnderlines;
    QHash<int, QList<ThemedSpan>> themedSpans;
    QList<ThemedTable> tables;
    QList<SizedBlock> sizedBlocks;
    QList<ScaledSpan> scaledSpans;
    QHash<QString, int> headingAnchors;  // slug -> blockNumber
    QHash<int, QString> objectPlainText; // doc position -> plain text for copy
    QHash<QString, QSize> imageSizes;    // image key -> reserved logical size
    QList<int> collapsedBlocks;          // zero-height helper blocks around frames/tables

    void clear() {
        quotes.clear();
        frameCards.clear();
        rules.clear();
        listMarkers.clear();
        taskBoxes.clear();
        inlinePills.clear();
        linkUnderlines.clear();
        themedSpans.clear();
        tables.clear();
        sizedBlocks.clear();
        scaledSpans.clear();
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

inline constexpr int kPropSpacerKind = QTextFormat::UserProperty + 10;
inline constexpr int kPropSpacerScale = QTextFormat::UserProperty + 11;
inline constexpr int kPropText = QTextFormat::UserProperty + 12;
inline constexpr int kPropDueState = QTextFormat::UserProperty + 13;
inline constexpr int kPropVariant = QTextFormat::UserProperty + 14;
inline constexpr int kPropIcon = QTextFormat::UserProperty + 15;
} // namespace render_objects

// Installs the inline object handler on `doc`'s layout (idempotent per document).
void ensureInlineObjectHandler(QTextDocument *doc);

// Resolves a font role from tokens.json's full fallback chain with matching StyleHint.
QFont proseFontForRole(render_tokens::FontRole role, qreal px, int weight = QFont::Normal, qreal letterSpacing = 0.0);

// Computes scaled image size: scales down to fit (maxW, maxH), never up.
QSize scaledImageSize(const QSize &natural, int maxW, int maxH);

// Builds `doc` directly from `astDoc` using the generated tokens and fills `scene`.
void buildMarkdownDocument(QTextDocument *doc, const ast::Doc &astDoc, const DocBuildOptions &opts, RenderScene *scene);

// Updates font sizes and line heights on `doc` in place without rebuilding frames/tables.
void relayoutTypographyInPlace(QTextDocument *doc, const RenderScene &scene, render_tokens::Variant variant,
                               qreal basePx, qreal lineHeightOverride, qreal letterSpacing);

// Plain, sanitized HTML from the AST (for clipboard rich copy and editor helpers).
QString renderMarkdown(const QString &markdown, const RenderOptions &opts = {});

// Internal link schemes used in rendered documents:
//   ivy-wiki:<percent-encoded target[#heading]>
//   ivy://note/<id>, ivy://res/<id>
//   ivy-task:<n>
bool isSafeExternalUrl(const QString &url);
