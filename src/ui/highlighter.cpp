#include "ui/highlighter.h"

#include "core/codesyntax.h"
#include "core/markdown.h"
#include "core/tasks.h"
#include "ui/remoteimages.h"
#include "ui/theme.h"
#include "ui/render.h"
#include "core/i18n.h"
#include <QCache>
#include <QCoreApplication>
#include <QPainter>

#include <QDate>
#include <QFontMetricsF>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <cmath>
#include <QUrl>

namespace {

const QRegularExpression &re(const char *pattern) {
    // Small cache: patterns are compiled once.
    static QHash<const char *, QRegularExpression> cache;
    auto it = cache.find(pattern);
    if (it == cache.end()) it = cache.insert(pattern, QRegularExpression(QString::fromUtf8(pattern)));
    return *it;
}

QTextCharFormat fontFormat(const QFont &f) {
    QTextCharFormat fmt;
    fmt.setFont(f, QTextCharFormat::FontPropertiesAll);
    return fmt;
}

} // namespace

namespace {
QImage sunkenFillPlaceholder() {
    static QColor cachedColor;
    static QImage cached;
    const QColor c = Theme::t().sunken;
    if (cached.isNull() || cachedColor != c) {
        cachedColor = c;
        cached = QImage(16, 16, QImage::Format_ARGB32_Premultiplied);
        cached.fill(c);
    }
    return cached;
}

QImage textPlaceholder(int width, bool failed) {
    QImage image(std::min(320, std::max(64, width)), 120, QImage::Format_ARGB32_Premultiplied);
    image.fill(Theme::t().sunken);
    QPainter painter(&image);
    painter.setPen(Theme::t().muted);
    painter.setFont(Theme::uiFont(12));
    painter.drawText(image.rect().adjusted(6, 6, -6, -6), Qt::AlignCenter | Qt::TextWordWrap,
                     failed ? T("图片加载失败，右键可重试") : T("图片加载中…"));
    return image;
}

// A read-only layout painted over an inactive source block. QTextDocument
// handles inline image positioning/wrapping; the actual editor stays plain text.
class ImageParagraphDocument : public QTextDocument {
public:
    std::function<QImage(const QString &, int)> loader;
    QSet<QString> sizedPlaceholders;
    int imageWidth = 320;
protected:
    QVariant loadResource(int type, const QUrl &url) override {
        if (type != QTextDocument::ImageResource || !loader) return {};
        QString key;
        if (RemoteImages::isRemote(url.toString())) key = url.toString();
        else if (url.scheme() == QLatin1String("ivy") && url.host() == QLatin1String("res")) key = url.path().mid(1);
        if (key.isEmpty()) return {};
        QImage image = loader(key, imageWidth);
        if (image.isNull()) {
            const bool failed = RemoteImages::isRemote(key) && RemoteImages::instance()->failed(key);
            if (!failed && sizedPlaceholders.contains(key)) return sunkenFillPlaceholder();
            return textPlaceholder(imageWidth, failed);
        }
        if (image.width() > imageWidth) image = image.scaledToWidth(imageWidth, Qt::SmoothTransformation);
        return image;
    }
};
} // namespace

QTextDocument *MarkdownHighlighter::tableCellDocument(const QString &cell, int px, bool header, qreal letterSpacing) {
    // Emptied before QApplication goes: documents must not outlive it.
    static QCache<QString, QTextDocument> *cache = [] {
        auto *c = new QCache<QString, QTextDocument>(4000);
        if (QCoreApplication *app = QCoreApplication::instance()) QObject::connect(app, &QObject::destroyed, [c] { c->clear(); });
        return c;
    }();
    const QString key = QStringLiteral("%1|%2|%3|%4|").arg(Theme::dark()).arg(px).arg(header).arg(letterSpacing) + cell;
    if (QTextDocument *doc = cache->object(key)) return doc;
    const Tokens &k = Theme::t();
    auto *doc = new QTextDocument;
    doc->setDocumentMargin(0);
    doc->setUndoRedoEnabled(false);
    QFont f = Theme::proseFont(render_tokens::kProse.base.font, px, header ? render_tokens::kProse.table.headWeight : QFont::Normal);
    if (!qFuzzyIsNull(letterSpacing)) f.setLetterSpacing(QFont::AbsoluteSpacing, letterSpacing);
    doc->setDefaultFont(f);
    doc->setDefaultStyleSheet(QStringLiteral("body{color:%1;} p{margin:0px;} a{color:%2;text-decoration:none;} s{color:%3;}"
                                             "code{font-family:'%4';font-size:%5px;background-color:%6;} .mark{background-color:%7;}")
                                  .arg(k.ink.name(), k.ivy.name(), k.muted.name(), Theme::mono(px).families().value(0),
                                       QString::number(codePx(px)), k.codeInline.name(QColor::HexArgb), k.mark.name(QColor::HexArgb)));
    // Cells hold inline Markdown only: anything md4c reads as a block (a
    // leading "1." or "#") stays plain text.
    QString html = renderMarkdown(cell);
    const QString trimmed = html.trimmed();
    if (!trimmed.startsWith(QLatin1String("<p>")) || trimmed.count(QLatin1String("<p>")) != 1) html = cell.toHtmlEscaped();
    html.replace(QLatin1String("<del>"), QLatin1String("<s>")).replace(QLatin1String("</del>"), QLatin1String("</s>"));
    doc->setHtml(html);
    QTextOption option = doc->defaultTextOption();
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    doc->setDefaultTextOption(option);
    cache->insert(key, doc);
    return doc;
}

QFont MarkdownHighlighter::withSpacing(QFont f) const {
    if (!qFuzzyIsNull(m_letterSpacing)) f.setLetterSpacing(QFont::AbsoluteSpacing, m_letterSpacing);
    return f;
}

qreal MarkdownHighlighter::headingScale(int level) {
    const auto &hs = render_tokens::kProse.heading[size_t(std::clamp(level, 1, 6) - 1)];
    return hs.size.set ? hs.size.px(1.0) : 1.0;
}

QFont MarkdownHighlighter::headingFont(qreal bodyPx, int level) {
    const auto &hs = render_tokens::kProse.heading[size_t(std::clamp(level, 1, 6) - 1)];
    const auto role = hs.font == render_tokens::FontRole::Inherit ? render_tokens::kProse.base.font : hs.font;
    return Theme::proseFont(role, bodyPx * headingScale(level), hs.weight ? hs.weight : QFont::DemiBold);
}

int MarkdownHighlighter::tablePx(int bodyPx) {
    return std::max(11, qRound(render_tokens::kProse.table.size.px(bodyPx)));
}

int MarkdownHighlighter::codePx(int bodyPx) {
    return std::max(11, qRound(render_tokens::kProse.inlineCode.size.px(bodyPx)));
}

void MarkdownHighlighter::rebuildFonts() {
    m_monoLiveFont = withSpacing(Theme::mono(render_tokens::kProse.codeBlock.size.px(m_px)));
    m_monoSourceFont = withSpacing(Theme::mono(std::max(12, m_px - 2)));
    m_inlineCodeFont = withSpacing(Theme::mono(codePx(m_px)));
    for (int i = 0; i < 6; ++i) {
        QFont f = m_mode == Live ? headingFont(m_px, i + 1) : Theme::mono(std::max(12, m_px - 2));
        if (m_mode != Live) f.setBold(true);
        m_headingFonts[i] = withSpacing(f);
    }
}

qreal MarkdownHighlighter::advance(const QTextCharFormat &f, const QString &text) const {
    if (text.isEmpty()) return 0;
    QFont font = f.font().resolve(document()->defaultFont());
    if (!f.hasProperty(QTextFormat::FontFamilies) && !f.hasProperty(QTextFormat::FontPixelSize) && !f.hasProperty(QTextFormat::FontPointSize))
        font = document()->defaultFont();
    if (f.hasProperty(QTextFormat::FontLetterSpacing)) font.setLetterSpacing(QFont::SpacingType(f.fontLetterSpacingType()), f.fontLetterSpacing());
    return QFontMetricsF(font).horizontalAdvance(text);
}

QTextCharFormat MarkdownHighlighter::tallChar(qreal height, qreal lineFactor) const {
    // One invisible, nearly zero-width character sized so its line is
    // `height` tall: images, table rows and code padding use it.
    if (m_tallRatio <= 0) m_tallRatio = QFontMetricsF(Theme::uiFont(100)).height() / 100.0;
    const qreal factor = lineFactor > 0.0 ? lineFactor : m_bodyLineFactor;
    QTextCharFormat tall;
    tall.setForeground(Qt::transparent);
    tall.setProperty(QTextFormat::FontPixelSize, std::max(1, int(std::round(height / (m_tallRatio * std::max(0.5, factor))))));
    tall.setFontLetterSpacingType(QFont::PercentageSpacing);
    tall.setFontLetterSpacing(1);
    return tall;
}

const QString &MarkdownHighlighter::referenceDefinitions() const {
    const int rev = document()->revision();
    if (m_refRevision != rev) {
        m_refRevision = rev;
        m_referenceDefinitions = md::imageDefinitions(document()->toPlainText());
    }
    return m_referenceDefinitions;
}

MarkdownHighlighter::MarkdownHighlighter(QTextDocument *doc) : QSyntaxHighlighter(doc) {
    rebuildFonts();
    connect(Theme::instance(), &Theme::changed, this, [this] {
        m_tallRatio = 0;
        rebuildFonts();
        rehighlight();
    });
    m_referenceTimer.setSingleShot(true);
    m_referenceTimer.setInterval(120);
    connect(doc, &QTextDocument::contentsChange, this, [this](int, int removed, int added) {
        if (removed || added) m_referenceTimer.start();
    });
    connect(&m_referenceTimer, &QTimer::timeout, this, [this] {
        const QString definitions = referenceDefinitions();
        if (definitions == m_lastRefDefinitions) return;
        m_lastRefDefinitions = definitions;
        // A definition can change images in completely different blocks.
        rehighlight();
    });
}

void MarkdownHighlighter::setMode(Mode m) {
    if (m_mode == m) return;
    m_mode = m;
    rebuildFonts();
    rehighlight();
}

void MarkdownHighlighter::setFontSize(int px) {
    setTypography(px, m_letterSpacing, m_bodyLineFactor, m_codeLineFactor);
}

void MarkdownHighlighter::setTypography(int px, qreal letterSpacing, qreal bodyLineFactor, qreal codeLineFactor) {
    const qreal safeBody = std::clamp(bodyLineFactor, 0.85, 2.60);
    const qreal safeCode = std::clamp(codeLineFactor, 0.85, 2.60);
    if (m_px == px && qFuzzyCompare(m_letterSpacing + 10.0, letterSpacing + 10.0) &&
        qFuzzyCompare(m_bodyLineFactor, safeBody) && qFuzzyCompare(m_codeLineFactor, safeCode))
        return;
    m_px = px;
    m_letterSpacing = letterSpacing;
    m_bodyLineFactor = safeBody;
    m_codeLineFactor = safeCode;
    rebuildFonts();
    rehighlight();
}

void MarkdownHighlighter::setActive(int first, int last) {
    if (first == m_first && last == m_last) return;
    const int oldFirst = m_first, oldLast = m_last;
    m_first = first;
    m_last = last;
    if (m_mode != Live) return;
    QTextDocument *doc = document();
    auto redo = [&](int a, int b) {
        if (a < 0) return;
        for (int i = a; i <= b; ++i) {
            const QTextBlock blk = doc->findBlockByNumber(i);
            if (blk.isValid()) rehighlightBlock(blk);
        }
    };
    redo(oldFirst, oldLast);
    redo(first, last);
}

void MarkdownHighlighter::hide(int start, int len) {
    if (len <= 0) return;
    QTextCharFormat f;
    f.setForeground(Qt::transparent);
    f.setProperty(QTextFormat::FontPixelSize, 1);
    f.setFontLetterSpacingType(QFont::PercentageSpacing);
    f.setFontLetterSpacing(1);
    setFormat(start, len, f);
}

QSize MarkdownHighlighter::displaySize(const QString &id) const {
    QSize natural = imageSize ? imageSize(id) : QSize();
    const int maxW = std::max(120, m_columnWidth - 8);
    const int maxH = std::max(160, int(m_viewportHeight * 0.6));
    if (!natural.isValid() || natural.isEmpty()) return QSize(std::min(maxW, 320), 140); // placeholder
    return natural.scaled(std::min(maxW, natural.width()), std::min(maxH, natural.height()), Qt::KeepAspectRatio);
}

void MarkdownHighlighter::highlightBlock(const QString &text) {
    const Tokens &k = Theme::t();
    const int num = currentBlock().blockNumber();
    const bool live = m_mode == Live;
    const bool active = !live || (num >= m_first && num <= m_last);
    const int prev = previousBlockState() < 0 ? 0 : previousBlockState();
    // Note what the line was, to tell the editor when its layout must change.
    struct Watch {
        MarkdownHighlighter *h;
        int num;
        int kind;
        int level;
        qreal hang;
        BlockInfo *info = nullptr;
        ~Watch() {
            if (info && (int(info->kind) != kind || info->level != level || info->hang != hang))
                h->m_changed.insert(num);
        }
    };
    const auto *old = static_cast<BlockInfo *>(currentBlockUserData());
    Watch watch{this, num, old ? int(old->kind) : int(BlockInfo::Text), old ? old->level : 0, old ? old->hang : 0.0};
    const bool oldFence = old && old->kind == BlockInfo::Fence;
    const QString oldLang = old ? old->lang : QString();
    auto *info = new BlockInfo;
    info->active = active;
    setCurrentBlockUserData(info);
    watch.info = info;
    const QFont &mono = live ? m_monoLiveFont : m_monoSourceFont;

    QTextCharFormat faint;
    faint.setForeground(k.faint);

    // Fenced code.
    int fence = prev >= 6 ? prev : 0;
    const bool opening = fence == 0;
    const QTextBlock prevBlock = currentBlock().previous();
    const auto *prevInfo = prevBlock.isValid() ? static_cast<BlockInfo *>(prevBlock.userData()) : nullptr;
    if (md::advanceFence(text, fence)) {
        setCurrentBlockState(fence);
        info->kind = BlockInfo::Fence;
        info->fenceOpen = opening;
        if (opening) {
            info->lang = code::fenceLanguage(text);
            // The language colors every line of the block: when it changes,
            // the lines below must be colored again even if no state did.
            if (oldFence && oldLang != info->lang) {
                QMetaObject::invokeMethod(this, [this, n = num + 1] {
                    for (QTextBlock b = document()->findBlockByNumber(n); b.isValid(); b = b.next()) {
                        const auto *bi = static_cast<BlockInfo *>(b.userData());
                        if (!bi || bi->kind != BlockInfo::Code) break;
                        rehighlightBlock(b);
                    }
                }, Qt::QueuedConnection);
            }
        }
        QTextCharFormat f = fontFormat(mono);
        f.setForeground(k.faint);
        setFormat(0, int(text.size()), f);
        if (!active && live) {
            // The fence vanishes but keeps a little height: the panel's padding.
            hide(0, int(text.size()));
            if (!text.isEmpty()) setFormat(0, 1, tallChar(m_px * 0.55, m_codeLineFactor));
        }
        return;
    }
    if (fence) {
        setCurrentBlockState(fence);
        info->kind = BlockInfo::Code;
        info->lang = prevInfo ? prevInfo->lang : QString();
        QTextCharFormat f = fontFormat(mono);
        f.setForeground(k.ink);
        setFormat(0, int(text.size()), f);
        // Colored the same in every mode and in the preview.
        for (const code::Span &sp : code::tokenize(text, info->lang)) {
            QTextCharFormat t = f;
            switch (sp.token) {
            case code::Keyword: t.setForeground(k.synKeyword); break;
            case code::Type: t.setForeground(k.synType); break;
            case code::String: t.setForeground(k.synString); break;
            case code::Number: t.setForeground(k.synNumber); break;
            case code::Comment: t.setForeground(k.synComment); t.setFontItalic(true); break;
            case code::Function: t.setForeground(k.synFunction); break;
            case code::Plain: break;
            }
            setFormat(sp.start, sp.length, t);
        }
        return;
    }
    setCurrentBlockState(0);
    if (tableBlock(text, info, live, active, mono)) return;
    if (live && text.trimmed().isEmpty()) {
        // Blank lines separate blocks: a full, empty body line.
        info->kind = BlockInfo::Blank;
        return;
    }

    QTextCharFormat base;
    int from = 0;

    // Reference targets are metadata, not body text. Reveal them on edit.
    if (re(R"(^ {0,3}\[[^\]\n]+\]:\s*\S)").match(text).hasMatch()) {
        info->kind = BlockInfo::ReferenceDefinition;
        if (live && !active) hide(0, int(text.size()));
        else { QTextCharFormat f = fontFormat(mono); f.setForeground(k.muted); setFormat(0, int(text.size()), f); }
        return;
    }

    const QString definitions = text.contains(QLatin1String("![")) && !text.contains(QLatin1String("](")) ? referenceDefinitions() : QString();
    // Resolve complete image syntax through md4c: empty alt, angle URLs,
    // balanced parentheses, titles, and self-labelled legacy image links.
    if (const md::ImageLink img = md::standaloneImage(text, definitions); !img.url.isEmpty()) {
        const bool remote = RemoteImages::isRemote(img.url);
        const QUrl url(img.url);
        const QString id = remote ? img.url : url.scheme() == QLatin1String("ivy") && url.host() == QLatin1String("res") ? url.path().mid(1) : QString();
        const QString kind = !remote && attachmentKind ? attachmentKind(id) : QString();
        if (!id.isEmpty() && (remote || kind.isEmpty() || kind == QLatin1String("image"))) {
            info->kind = BlockInfo::Image;
            info->imageId = id;
            if (live && !active) {
                info->imageSize = displaySize(id);
                hide(0, int(text.size()));
                if (!text.isEmpty()) setFormat(0, 1, tallChar(info->imageSize.height() + 14));
                return;
            }
        }
    }

    // Images embedded in a paragraph or wrapped in a link must be drawn as
    // images too, rather than leaving their Markdown URL visible.
    if (live && !active && text.contains(QLatin1String("![")) && info->kind != BlockInfo::Image) {
        RenderOptions opts;
        opts.remoteImages = true;
        opts.resourceKind = attachmentKind;
        const QString html = renderMarkdown(text + QStringLiteral("\n\n") + definitions, opts);
        if (html.contains(QLatin1String("<img "))) {
            auto doc = QSharedPointer<ImageParagraphDocument>::create();
            doc->loader = imageLoader;
            doc->imageWidth = std::max(1, m_columnWidth - 8);
            doc->setDocumentMargin(0);
            doc->setDefaultFont(withSpacing(Theme::uiFont(m_px)));
            doc->setDefaultStyleSheet(QStringLiteral("p{margin:0;color:%1;}a{color:%2;}code{background:%3;}").arg(k.ink.name(), k.ivy.name(), k.codeBg.name()));
            // Give paragraph images their own visual line; a full-width
            // photo must not leave one orphaned character beside it.
            // Also record image keys and reserve exact sizes for unloaded placeholders.
            static const QRegularExpression imageTag(QStringLiteral(R"RE((<img [^>]*src="([^"]*)"[^>]*>))RE"));
            QString flow;
            qsizetype last = 0;
            for (auto it = imageTag.globalMatch(html); it.hasNext();) {
                const auto m = it.next();
                flow += html.mid(last, m.capturedStart() - last);
                QString tag = m.captured(1);
                QString src = m.captured(2);
                src.replace(QLatin1String("&amp;"), QLatin1String("&")).replace(QLatin1String("&quot;"), QLatin1String("\""));
                QString key;
                const QUrl u(src);
                if (RemoteImages::isRemote(src)) key = src;
                else if (u.scheme() == QLatin1String("ivy") && u.host() == QLatin1String("res")) key = u.path().mid(1);
                if (!key.isEmpty()) {
                    info->imageIds.insert(key);
                    const QImage cached = imageLoader ? imageLoader(key, doc->imageWidth) : QImage();
                    if (cached.isNull()) {
                        info->imageParagraphMissing = true;
                        const bool failed = RemoteImages::isRemote(key) && RemoteImages::instance()->failed(key);
                        if (!failed && imageSize) {
                            QSize sz = imageSize(key);
                            if (sz.isValid() && !sz.isEmpty()) {
                                if (sz.width() > doc->imageWidth) sz = sz.scaled(doc->imageWidth, 100000, Qt::KeepAspectRatio);
                                doc->sizedPlaceholders.insert(key);
                                tag.chop(1);
                                tag += QStringLiteral(" width=\"%1\" height=\"%2\">").arg(sz.width()).arg(sz.height());
                            }
                        }
                    }
                }
                flow += QStringLiteral("<br>") + tag + QStringLiteral("<br>");
                last = m.capturedEnd();
            }
            flow += html.mid(last);
            doc->setHtml(flow);
            doc->setTextWidth(doc->imageWidth);
            info->kind = BlockInfo::ImageParagraph;
            info->imageDocument = doc;
            info->imageSize = doc->size().toSize();
            hide(0, int(text.size()));
            if (!text.isEmpty()) setFormat(0, 1, tallChar(info->imageSize.height() + 14));
            return;
        }
    }

    // Headings.
    if (auto m = re(R"(^(#{1,6})(\s+))").match(text); m.hasMatch()) {
        if (info->kind != BlockInfo::Image) info->kind = BlockInfo::Heading;
        info->level = int(m.capturedLength(1));
        base = fontFormat(m_headingFonts[info->level - 1]);
        base.setForeground(k.ink);
        setFormat(0, int(text.size()), base);
        from = int(m.capturedEnd());
        if (live && !active) {
            // Rendered, the heading is its text alone.
            hide(0, from);
        } else {
            // Being edited, "## " is source at the heading's own size.
            QTextCharFormat mk = base;
            mk.setForeground(k.faint);
            setFormat(0, from, mk);
        }
        inlineSpans(text, from, info, live, base);
        return;
    }
    if (!live) {
        base = fontFormat(mono);
        setFormat(0, int(text.size()), base);
    }

    // Thematic break.
    if (re(R"(^\s{0,3}([-*_])(\s*\1){2,}\s*$)").match(text).hasMatch()) {
        info->kind = BlockInfo::Rule;
        QTextCharFormat f = base;
        f.setForeground(active ? k.faint : QColor(Qt::transparent));
        setFormat(0, int(text.size()), f);
        return;
    }

    // Block quote.
    if (auto m = re(R"(^(\s{0,3}>\s?))").match(text); m.hasMatch()) {
        info->kind = BlockInfo::Quote;
        if (live) {
            base = fontFormat(withSpacing(Theme::proseFont(render_tokens::kProse.blockquote.font, m_px)));
            base.setForeground(k.ink2);
            setFormat(0, int(text.size()), base);
        }
        from = int(m.capturedEnd());
        // The marker keeps the same width shown or hidden (the bar is drawn
        // in it), so revealing the source never shifts the text; wrapped
        // lines hang under the text, not under the bar.
        QTextCharFormat mark = live ? base : fontFormat(m_monoSourceFont);
        mark.setForeground(live && !active ? QColor(Qt::transparent) : k.faint);
        if (live) {
            // The same 18 px the preview leaves between bar and text.
            const QString marker = text.left(from);
            QTextCharFormat plain = mark;
            plain.setFontLetterSpacing(0);
            const qreal natural = advance(plain, marker);
            mark.setFontLetterSpacingType(QFont::AbsoluteSpacing);
            mark.setFontLetterSpacing(std::max<qreal>(0, (18 - natural) / std::max<qsizetype>(1, marker.size())));
        }
        setFormat(0, from, mark);
        info->hang = advance(mark, text.left(from));
    }

    // Lists and tasks.
    // Anchored where the quote marker ends, so lists inside quotes count.
    if (auto m = re(R"((\s*)([-*+]|\d+[.)])(\s+)(\[[ xX]\]\s+)?)").match(text, from, QRegularExpression::NormalMatch,
                                                                         QRegularExpression::AnchorAtOffsetMatchOption);
        m.hasMatch() && m.capturedStart() == from) {
        const bool ordered = m.captured(2).front().isDigit();
        QTextCharFormat faint = base; // markers keep the line's font, so widths match
        faint.setForeground(k.faint);
        const int markStart = int(m.capturedStart(2));
        const int markLen = int(m.capturedLength(2));
        const int markEnd = int(m.capturedEnd());
        int indent = 0;
        for (QChar ch : m.captured(1)) indent += ch == u'\t' ? 4 : 1;
        info->listIndent = indent;
        info->listDepth = 0;
        // Depth from the items above: deeper than the nearest shallower one.
        int scanned = 0;
        for (QTextBlock b = currentBlock().previous(); b.isValid() && scanned < 200; b = b.previous(), ++scanned) {
            const auto *bi = static_cast<BlockInfo *>(b.userData());
            if (!bi) break;
            if (bi->listIndent < 0) {
                if (bi->kind == BlockInfo::Blank || bi->hang > 0) continue; // loose lists, wrapped text
                break;
            }
            if (bi->listIndent < indent) {
                info->listDepth = bi->listDepth + 1;
                break;
            }
            if (bi->listIndent == indent) {
                info->listDepth = bi->listDepth;
                break;
            }
        }
        // The marker and the space after it take a fixed width, shown or
        // hidden, matching the preview's marker column.
        const QString markerText = text.mid(markStart, markEnd - markStart);
        auto fit = [&](QTextCharFormat f, qreal target) {
            if (!live) return f;
            QTextCharFormat plain = f;
            plain.setFontLetterSpacingType(QFont::AbsoluteSpacing);
            plain.setFontLetterSpacing(0);
            QString sample = markerText;
            // "[ ]" and "[x]" take the same width, so ticking never moves text.
            if (!m.captured(4).isEmpty()) sample.replace(int(m.capturedStart(4)) - markStart + 1, 1, u'x');
            target = std::max(target, std::ceil(advance(plain, sample)));
            const qreal natural = advance(plain, markerText);
            f.setFontLetterSpacingType(QFont::AbsoluteSpacing);
            f.setFontLetterSpacing(std::max<qreal>(0, (target - natural) / std::max<qsizetype>(1, markerText.size())));
            return f;
        };
        if (!m.captured(4).isEmpty()) {
            const int box = int(m.capturedStart(4));
            const bool done = m.captured(4).at(1) != u' ';
            if (live && !active) {
                // "- [ ]" turns invisible at its own width; the checkbox is
                // drawn over it (where the bullet was, for "- [ ]").
                QTextCharFormat clear = base;
                clear.setForeground(Qt::transparent);
                setFormat(markStart, markEnd - markStart, fit(clear, ordered ? 48 : 30));
                info->tasks.append({box, done});
                info->taskBoxes.append(ordered ? box : markStart);
                if (done) {
                    QTextCharFormat d = base;
                    d.setForeground(k.muted);
                    d.setFontStrikeOut(true);
                    setFormat(markEnd, int(text.size() - markEnd), d);
                }
            } else {
                setFormat(markStart, markEnd - markStart, fit(faint, ordered ? 48 : 30));
            }
        } else if (!ordered) {
            QTextCharFormat mark = live && !active ? base : faint;
            if (live && !active) mark.setForeground(Qt::transparent);
            setFormat(markStart, markEnd - markStart, fit(mark, 22));
            if (live && !active) {
                info->bullets << markStart;
                info->bulletDepth << info->listDepth;
            }
        } else {
            QTextCharFormat num = base;
            num.setForeground(k.faint);
            setFormat(markStart, markEnd - markStart, fit(num, 22));
        }
        for (int i = from; i < markEnd; ++i) info->hang += advance(format(i), text.mid(i, 1));
        from = int(m.capturedEnd());
    }

    inlineSpans(text, from, info, live, base);
}

bool MarkdownHighlighter::tableBlock(const QString &text, BlockInfo *info, bool live, bool active, const QFont &mono) {
    const Tokens &k = Theme::t();
    const QTextBlock cur = currentBlock();
    const QTextBlock before = cur.previous();
    const auto *prevInfo = before.isValid() ? static_cast<BlockInfo *>(before.userData()) : nullptr;
    const bool prevInTable = previousBlockState() == 2 && prevInfo && prevInfo->kind == BlockInfo::Table;
    // The header is known only by the delimiter under it, so a change to the
    // delimiter line re-reads the line above.
    auto recheckAbove = [this, n = cur.blockNumber() - 1] {
        QMetaObject::invokeMethod(this, [this, n] {
            const QTextBlock b = document()->findBlockByNumber(n);
            if (b.isValid()) rehighlightBlock(b);
        }, Qt::QueuedConnection);
    };
    const bool delimiter = md::isTableDelimiter(text);
    const bool prevIsHeader = prevInTable && prevInfo->tableRow == 0;
    if (prevIsHeader && !delimiter) {
        recheckAbove();
        return false;
    }
    if (delimiter && !prevIsHeader && before.isValid() && md::isTableRow(before.text()) && !md::isTableDelimiter(before.text()) && !prevInTable) recheckAbove();
    const bool row = prevInTable && md::isTableRow(text);
    const QTextBlock after = cur.next();
    const bool header = !row && md::isTableRow(text) && !delimiter && after.isValid() && md::isTableDelimiter(after.text());
    if (!row && !header) return false;

    setCurrentBlockState(2);
    info->kind = BlockInfo::Table;
    info->tableRow = header ? 0 : prevInfo->tableRow + 1;
    if (live && !active) {
        // The source vanishes and the editor paints the grid over it. One
        // invisible character sets the row height (as images do); the
        // delimiter row shrinks to a hairline under the header.
        hide(0, int(text.size()));
        if (info->tableRow != 1 && !text.isEmpty()) {
            // Tall enough for the row's most wrapped cell.
            const TableGeometry g = tableGeometry(cur);
            const int i = cur.blockNumber() - g.start;
            setFormat(0, 1, tallChar(i >= 0 && i < g.rowHeight.size() ? g.rowHeight[i] : m_px * 2.1));
        }
        return true;
    }
    // Source: monospace so the columns line up, pipes and dashes quiet.
    QTextCharFormat base = fontFormat(live ? mono : m_monoSourceFont);
    base.setForeground(k.ink2);
    if (info->tableRow == 0) base.setFontWeight(QFont::DemiBold);
    setFormat(0, int(text.size()), base);
    QTextCharFormat faint = base;
    faint.setForeground(k.faint);
    faint.setFontWeight(QFont::Normal);
    if (delimiter) {
        setFormat(0, int(text.size()), faint);
        return true;
    }
    inlineSpans(text, 0, info, live, base);
    for (int i = 0; i < text.size(); ++i)
        if (text[i] == u'|' && (i == 0 || text[i - 1] != u'\\')) setFormat(i, 1, faint);
    return true;
}

MarkdownHighlighter::TableGeometry MarkdownHighlighter::tableGeometry(const QTextBlock &row) const {
    auto isHeader = [](const QTextBlock &b) {
        return md::isTableRow(b.text()) && !md::isTableDelimiter(b.text()) && b.next().isValid() && md::isTableDelimiter(b.next().text());
    };
    QTextBlock start = row;
    while (!isHeader(start) && start.previous().isValid() && md::isTableRow(start.previous().text())) start = start.previous();
    if (!isHeader(start)) return {};
    // One pass per table and edit, shared by every row.
    const int rev = document()->revision();
    if (m_tableRevision != rev || m_tablePx != m_px || m_tableWidth != m_columnWidth ||
        !qFuzzyCompare(m_tableLetterSpacing + 10.0, m_letterSpacing + 10.0)) {
        m_tables.clear();
        m_tableRevision = rev;
        m_tablePx = m_px;
        m_tableWidth = m_columnWidth;
        m_tableLetterSpacing = m_letterSpacing;
    }
    if (auto it = m_tables.constFind(start.blockNumber()); it != m_tables.constEnd()) return *it;

    TableGeometry g;
    g.start = start.blockNumber();
    QList<QStringList> rows;
    for (QTextBlock b = start; b.isValid() && md::isTableRow(b.text()); b = b.next()) {
        if (b != start && rows.size() != 1 && isHeader(b)) break;
        rows << md::tableCells(b.text());
    }
    g.cols = int(std::max<qsizetype>(1, rows.value(0).size()));
    g.align = md::tableAlignments(start.next().text());
    while (g.align.size() < g.cols) g.align << int(Qt::AlignLeft);
    const int cellPx = tablePx(m_px);
    auto cellDoc = [&](int row, int col) { return tableCellDocument(rows[row][col], cellPx, row == 0, m_letterSpacing); };
    const qreal pad = 12;
    // Widths: natural when they fit; otherwise narrow columns keep theirs
    // and the wide ones share what is left, in proportion.
    QList<qreal> natural(g.cols, 48);
    for (int i = 0; i < rows.size(); ++i) {
        if (i == 1) continue;
        for (int c = 0; c < g.cols && c < rows[i].size(); ++c)
            if (QTextDocument *d = cellDoc(i, c)) {
                d->setTextWidth(-1);
                natural[c] = std::max(natural[c], std::ceil(d->idealWidth()) + 2 * pad + 1);
            }
    }
    const qreal avail = std::max(120, m_columnWidth - 2);
    QList<qreal> w = natural;
    qreal sum = 0;
    for (qreal x : natural) sum += x;
    if (sum > avail) {
        QList<bool> fixed(g.cols, false);
        qreal room = avail;
        for (bool changed = true; changed;) {
            changed = false;
            int open = 0;
            for (int c = 0; c < g.cols; ++c) open += !fixed[c];
            if (!open) break;
            for (int c = 0; c < g.cols; ++c)
                if (!fixed[c] && natural[c] <= room / open) {
                    fixed[c] = true;
                    room -= natural[c];
                    changed = true;
                }
        }
        qreal rest = 0;
        for (int c = 0; c < g.cols; ++c)
            if (!fixed[c]) rest += natural[c];
        for (int c = 0; c < g.cols; ++c)
            if (!fixed[c]) w[c] = std::max<qreal>(56, room * natural[c] / std::max<qreal>(1, rest));
    }
    g.x << 0;
    for (qreal x : w) g.x << g.x.last() + std::round(x);
    // Row heights: the tallest wrapped cell plus padding.
    for (int i = 0; i < rows.size(); ++i) {
        if (i == 1) {
            g.rowHeight << 2;
            continue;
        }
        qreal h = QFontMetricsF(withSpacing(Theme::uiFont(cellPx))).height();
        for (int c = 0; c < g.cols && c < rows[i].size(); ++c) {
            if (QTextDocument *d = cellDoc(i, c)) {
                d->setTextWidth(std::max<qreal>(1, w[c] - 2 * pad));
                h = std::max(h, d->size().height());
            }
        }
        g.rowHeight << std::ceil(h + 16);
    }
    m_tables.insert(g.start, g);
    return g;
}

void MarkdownHighlighter::inlineSpans(const QString &text, int from, BlockInfo *info, bool live, const QTextCharFormat &base) {
    const Tokens &k = Theme::t();
    const bool hideMarks = live && !info->active;
    QTextCharFormat faint = base;
    faint.setForeground(k.faint);
    auto marker = [&](int s, int l) {
        if (hideMarks) hide(s, l);
        else setFormat(s, l, faint);
    };
    // Ranges already claimed (code spans, links) are skipped by later rules.
    QList<QPair<int, int>> taken;
    auto free = [&](int s, int e) {
        for (const auto &[a, b] : taken)
            if (s < b && e > a) return false;
        return true;
    };
    auto merge = [&](int s, int l, const std::function<void(QTextCharFormat &)> &f) {
        for (int i = s; i < s + l; ++i) {
            QTextCharFormat cf = format(i);
            f(cf);
            setFormat(i, 1, cf);
        }
    };

    // Sizes follow the line: code in a heading is heading-sized.
    const int basePx = base.hasProperty(QTextFormat::FontPixelSize) ? base.intProperty(QTextFormat::FontPixelSize) : m_px;
    const QFont codeFont = basePx == m_px ? m_inlineCodeFont : withSpacing(Theme::mono(std::max(11, codePx(basePx))));
    // Inline code.
    for (auto it = re(R"((?<!`)(`+)(?!`)(.+?)(?<!`)\1(?!`))").globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        const int s = int(m.capturedStart()), e = int(m.capturedEnd());
        if (!free(s, e)) continue;
        taken.append({s, e});
        const int ticks = int(m.capturedLength(1));
        QTextCharFormat c = fontFormat(codeFont);
        c.setForeground(k.ink);
        if (!live) c.setBackground(k.codeInline);
        setFormat(s + ticks, e - s - 2 * ticks, c);
        if (live) {
            info->codeSpans.append({s, e, codePx(basePx)});
            if (hideMarks) {
                // The backticks turn into the pill's inner padding.
                QTextCharFormat pad;
                pad.setForeground(Qt::transparent);
                pad.setProperty(QTextFormat::FontPixelSize, 1);
                pad.setFontLetterSpacingType(QFont::AbsoluteSpacing);
                pad.setFontLetterSpacing(std::max(2.0, 5.0 / ticks));
                setFormat(s, ticks, pad);
                setFormat(e - ticks, ticks, pad);
            } else {
                setFormat(s, ticks, faint);
                setFormat(e - ticks, ticks, faint);
            }
        } else {
            marker(s, ticks);
            marker(e - ticks, ticks);
        }
    }
    // Wiki links.
    for (auto it = re(R"(\[\[([^\[\]\n]+?)\]\])").globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        const int s = int(m.capturedStart()), e = int(m.capturedEnd());
        if (!free(s, e)) continue;
        taken.append({s, e});
        const QString inner = m.captured(1);
        const md::WikiLink w = md::parseWiki(inner);
        const bool exists = !wikiExists || wikiExists(w.target);
        info->links.append({s, e, inner, true});
        const int bar = int(inner.indexOf(u'|'));
        merge(s + 2, e - s - 4, [&](QTextCharFormat &f) {
            f.setForeground(exists ? k.ivy : k.muted);
            if (!exists) {
                f.setUnderlineStyle(QTextCharFormat::DashUnderline);
                f.setUnderlineColor(k.faint);
            }
        });
        marker(s, 2);
        marker(e - 2, 2);
        if (hideMarks && bar >= 0) hide(s + 2, bar + 1);
    }
    // Links [text](url); images inline in text stay as source.
    for (auto it = re(R"((!?)\[([^\]\n]+)\]\(([^)\s]+)(\s+"[^"\n]*")?\))").globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        const int s = int(m.capturedStart()), e = int(m.capturedEnd());
        if (!free(s, e)) continue;
        taken.append({s, e});
        if (!m.captured(1).isEmpty()) {
            merge(s, e - s, [&](QTextCharFormat &f) { f.setForeground(k.muted); });
            info->links.append({s, e, m.captured(3), false});
            continue;
        }
        info->links.append({s, e, m.captured(3), false});
        const int textStart = int(m.capturedStart(2)), textEnd = int(m.capturedEnd(2));
        merge(textStart, textEnd - textStart, [&](QTextCharFormat &f) { f.setForeground(k.ivy); });
        marker(s, 1);
        marker(textEnd, e - textEnd);
    }
    // Bare URLs.
    for (auto it = re(R"(https?://[^\s<>()\[\]]+[^\s<>()\[\].,;:!?'"])").globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        const int s = int(m.capturedStart()), e = int(m.capturedEnd());
        if (!free(s, e)) continue;
        taken.append({s, e});
        info->links.append({s, e, m.captured(0), false});
        merge(s, e - s, [&](QTextCharFormat &f) { f.setForeground(k.ivy); });
    }
    // Task metadata markers (📅 due, 🔁 repeat, ✅ done) on task lines.
    if (tasks::isTaskLine(text)) {
        const auto parsed = tasks::parseTaskLine(text);
        const bool taskDone = parsed && parsed->done;
        const QDate today = QDate::currentDate();
        const auto &D = render_tokens::kProse.due;
        const render_tokens::Palette &pal = Theme::dark() ? render_tokens::kDark : render_tokens::kLight;
        const int duePx = std::max(11, qRound(D.size.px(m_px)));
        for (auto it = re(R"(📅️?\s*(\d{4}-\d{2}-\d{2})(?:[ T](\d{1,2}:\d{2}))?)").globalMatch(text, from); it.hasNext();) {
            const auto m = it.next();
            const int s = int(m.capturedStart()), e = int(m.capturedEnd());
            if (!free(s, e)) continue;
            taken.append({s, e});
            info->taskMarkers.append({s, e, TaskMarkerSpan::Due});
            const QDate d = QDate::fromString(m.captured(1), Qt::ISODate);
            render_tokens::DueStyle ds = D.normal;
            if (taskDone) {
                ds = D.done;
            } else if (d.isValid()) {
                if (d < today) ds = D.over;
                else if (d == today) ds = D.today;
            }
            const QColor fg = ds.color.resolve(pal);
            const QColor bg = ds.background.resolve(pal);
            merge(s, e - s, [&](QTextCharFormat &f) {
                f.setForeground(fg);
                if (bg.alpha() > 0) f.setBackground(bg);
                f.setFontStrikeOut(false);
                if (live) f.setProperty(QTextFormat::FontPixelSize, duePx);
            });
        }
        for (auto it = re(R"(🔁️?\s*([^📅✅⏳🛫➕⏫🔼🔽🔺⏬\n]+?)(?=\s*(?:📅|✅|⏳|🛫|➕|⏫|🔼|🔽|🔺|⏬|$)))").globalMatch(text, from); it.hasNext();) {
            const auto m = it.next();
            const int s = int(m.capturedStart()), e = int(m.capturedEnd());
            if (!free(s, e)) continue;
            taken.append({s, e});
            info->taskMarkers.append({s, e, TaskMarkerSpan::Repeat});
            const QColor fg = D.repeat.color.resolve(pal);
            const QColor bg = D.repeat.background.resolve(pal);
            merge(s, e - s, [&](QTextCharFormat &f) {
                f.setForeground(fg);
                if (bg.alpha() > 0) f.setBackground(bg);
                f.setFontStrikeOut(false);
                if (live) f.setProperty(QTextFormat::FontPixelSize, duePx);
            });
        }
        for (auto it = re(R"(✅️?\s*(\d{4}-\d{2}-\d{2}))").globalMatch(text, from); it.hasNext();) {
            const auto m = it.next();
            const int s = int(m.capturedStart()), e = int(m.capturedEnd());
            if (!free(s, e)) continue;
            taken.append({s, e});
            info->taskMarkers.append({s, e, TaskMarkerSpan::Done});
            merge(s, e - s, [&](QTextCharFormat &f) {
                f.setForeground(D.done.color.resolve(pal));
                f.setFontStrikeOut(false);
                if (live) f.setProperty(QTextFormat::FontPixelSize, duePx);
            });
        }
    }
    // Emphasis.
    struct Rule {
        const char *pattern;
        int mark;
        std::function<void(QTextCharFormat &)> apply;
    };
    const QList<Rule> rules{
        {R"(\*\*(?=\S)(.+?)(?<=\S)\*\*)", 2, [](QTextCharFormat &f) { f.setFontWeight(QFont::Bold); }},
        {R"((?<![\w_])__(?=\S)(.+?)(?<=\S)__(?![\w_]))", 2, [](QTextCharFormat &f) { f.setFontWeight(QFont::Bold); }},
        {R"((?<![*\w])\*(?=[^\s*])(.+?)(?<=[^\s*])\*(?![*\w]))", 1, [](QTextCharFormat &f) { f.setFontItalic(true); }},
        {R"((?<![_\w])_(?=[^\s_])(.+?)(?<=[^\s_])_(?![_\w]))", 1, [](QTextCharFormat &f) { f.setFontItalic(true); }},
        {R"(~~(?=\S)(.+?)(?<=\S)~~)", 2, [&k](QTextCharFormat &f) { f.setFontStrikeOut(true); f.setForeground(k.muted); }},
        {R"(==(?=\S)(.+?)(?<=\S)==)", 2, [&k, live](QTextCharFormat &f) { if (!live) f.setBackground(k.mark); }},
    };
    for (const Rule &rule : rules) {
        for (auto it = re(rule.pattern).globalMatch(text, from); it.hasNext();) {
            const auto m = it.next();
            const int s = int(m.capturedStart()), e = int(m.capturedEnd());
            if (!free(s, e)) continue;
            merge(s + rule.mark, e - s - 2 * rule.mark, rule.apply);
            if (live && rule.pattern[0] == '=') info->markSpans.append({s, e, basePx});
            marker(s, rule.mark);
            marker(e - rule.mark, rule.mark);
        }
    }
}
