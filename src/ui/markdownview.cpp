#include "ui/markdownview.h"

#include "core/i18n.h"
#include "core/markdown.h"
#include "ui/imageviewer.h"
#include "ui/remoteimages.h"
#include "ui/theme.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QFontMetricsF>
#include <QFrame>
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStyle>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocumentFragment>
#include <QTextFrame>
#include <QTextLayout>
#include <QTextTable>
#include <algorithm>
#include <cmath>

namespace {

// Draws a rounded pill/underline segment across the lines of a block for
// [startRel, startRel + len).
QList<QRectF> blockSpanRects(const QTextBlock &b, const QRectF &br, int startRel, int len, qreal padY, const QFont &fallbackFont) {
    QList<QRectF> out;
    const QTextLayout *tl = b.layout();
    if (!tl || len <= 0) return out;
    const int endRel = startRel + len;

    // Resolve the actual font of the text inside the span (skipping any
    // leading ObjectReplacementCharacter spacer) so the pill height hugs the
    // text rather than stretching to the full line-height box.
    QFont spanFont = fallbackFont;
    const int absStart = b.position() + startRel;
    const int absEnd = b.position() + endRel;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QTextFragment frag = it.fragment();
        if (frag.position() + frag.length() <= absStart) continue;
        if (frag.position() >= absEnd) break;
        if (frag.charFormat().objectType() != QTextFormat::NoObject) continue;
        spanFont = frag.charFormat().font().resolve(fallbackFont);
        break;
    }
    const QFontMetricsF fm(spanFont);

    for (int i = 0; i < tl->lineCount(); ++i) {
        const QTextLine line = tl->lineAt(i);
        const int ls = line.textStart();
        const int le = ls + line.textLength();
        const int a = std::max(startRel, ls);
        const int z = std::min(endRel, le);
        if (a >= z) continue;
        const qreal x1 = line.cursorToX(a);
        const qreal x2 = line.cursorToX(z);
        const qreal left = br.left() + std::min(x1, x2);
        const qreal width = std::abs(x2 - x1);
        if (width <= 0.0) continue;
        const qreal baseline = br.top() + line.y() + line.ascent();
        out.append(QRectF(left, baseline - fm.ascent() - padY, width, fm.ascent() + fm.descent() + 2.0 * padY));
    }
    return out;
}

} // namespace

MarkdownView::MarkdownView(QWidget *parent) : QTextBrowser(parent) {
    setOpenLinks(false);
    setOpenExternalLinks(false);
    setFrameShape(QFrame::NoFrame);
    document()->setDocumentMargin(28);
    document()->setIndentWidth(render_tokens::kProse.list.indent.px(render_tokens::kProse.base.size));
    setFont(proseFontForRole(render_tokens::kProse.base.font, render_tokens::kProse.base.size));
    m_scaledCache.setMaxCost(64 * 1024);

    m_resizeTimer.setSingleShot(true);
    m_resizeTimer.setInterval(80);
    connect(&m_resizeTimer, &QTimer::timeout, this, [this] {
        if (m_hasMarkdown) rebuildDocument();
    });
    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(16);
    connect(&m_refreshTimer, &QTimer::timeout, this, &MarkdownView::flushPendingAttachments);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        loadVisibleImages();
        if (m_hasMarkdown && !m_scene.themedSpans.isEmpty()) {
            const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
            const QRectF visible = QRectF(viewport()->rect()).translated(-off);
            int firstVis = 0, lastVis = 0;
            const QTextBlock first = firstVisibleBlock(visible, &firstVis, &lastVis);
            syncVisibleThemeSelections(first, lastVis);
        }
    });

    m_zoomButton = new ImageZoomButton(viewport());
    connect(m_zoomButton, &ImageZoomButton::zoomRequested, this, &MarkdownView::imageZoomRequested);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (m_zoomButton->isVisible()) updateZoomButton(viewport()->mapFromGlobal(QCursor::pos()));
    });
    viewport()->setMouseTracking(true);

    applyPalette();
    connect(Theme::instance(), &Theme::changed, this, [this] {
        if (m_darkOverride >= 0) return;
        applyThemeInPlace();
    });
    connect(RemoteImages::instance(), &RemoteImages::ready, this, [this](const QString &url) {
        const auto it = m_waiting.constFind(url);
        if (it == m_waiting.constEnd()) return;
        const QUrl name = *it;
        const QImage raw = RemoteImages::instance()->cachedImage(url);
        const qreal dpr = devicePixelRatioF();
        if (!raw.isNull()) {
            const QSize want = scaledImageSize(raw.deviceIndependentSize().toSize(), effectiveColumnWidth(), effectiveMaxImageHeight());
            const QImage rounded = roundedImageFor(url, raw, want, dpr);
            document()->addResource(QTextDocument::ImageResource, name, rounded);
            if (m_scene.imageSizes.value(url) != want) {
                m_scene.imageSizes.insert(url, want);
                updateImageFormatSize(url, want);
            } else {
                viewport()->update();
            }
        } else {
            const QSize sz = m_scene.imageSizes.value(url, QSize(std::min(effectiveColumnWidth(), 320), 180));
            document()->addResource(QTextDocument::ImageResource, name, makePlaceholder(sz, RemoteImages::instance()->failed(url), dpr));
            viewport()->update();
        }
    });
}

bool MarkdownView::effectiveDark() const {
    return m_darkOverride >= 0 ? (m_darkOverride != 0) : Theme::dark();
}

bool MarkdownView::effectiveZh() const {
    return m_zhOverride >= 0 ? (m_zhOverride != 0) : i18n::isZh();
}

QDate MarkdownView::effectiveToday() const {
    return m_todayOverride.isValid() ? m_todayOverride : QDate::currentDate();
}

qreal MarkdownView::effectiveBasePx() const {
    return m_px > 0 ? qreal(m_px) : render_tokens::specFor(m_variant).base.size;
}

int MarkdownView::effectiveColumnWidth() const {
    if (m_maxColumn > 0 && m_padH < 0) {
        const int avail = viewport()->width() - 2 * int(document()->documentMargin());
        return std::max(120, avail > 0 ? std::min(m_maxColumn, avail) : m_maxColumn);
    }
    if (m_padH >= 0) {
        const int w = width() > 0 ? width() - 2 * m_padH : 680;
        return std::max(120, w);
    }
    int w = viewport()->width() - 2 * int(document()->documentMargin()) - 4;
    if (!verticalScrollBar()->isVisible() && width() > 0)
        w -= style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this);
    return std::max(120, w > 0 ? w : 680);
}

int MarkdownView::effectiveMaxImageHeight() const {
    const int vh = m_viewportHeightHint > 0 ? m_viewportHeightHint : (viewport()->height() > 0 ? viewport()->height() : 800);
    const auto &spec = render_tokens::specFor(m_variant);
    return std::max(120, int(std::floor(spec.image.maxHeight.px(effectiveBasePx(), vh))));
}

void MarkdownView::setBaseSize(int px) {
    const int nextPx = std::clamp(px, 12, 24);
    if (m_px == nextPx) return;
    m_px = nextPx;
    applyTypographyInPlace();
}

void MarkdownView::setTypography(int px, qreal lineHeight, qreal letterSpacing) {
    const int nextPx = std::clamp(px, 12, 24);
    const qreal nextLh = lineHeight > 0.0 ? std::round(std::clamp(lineHeight, 1.20, 2.20) * 100.0) / 100.0 : 0.0;
    const qreal nextLs = std::round(std::clamp(letterSpacing, -1.0, 4.0) * 10.0) / 10.0;
    if (m_px == nextPx && qFuzzyCompare(m_lineHeight + 1.0, nextLh + 1.0) &&
        qFuzzyCompare(m_letterSpacing + 10.0, nextLs + 10.0))
        return;
    m_px = nextPx;
    m_lineHeight = nextLh;
    m_letterSpacing = nextLs;
    applyTypographyInPlace();
}

void MarkdownView::setVariant(render_tokens::Variant variant) {
    if (m_variant == variant) return;
    m_variant = variant;
    if (m_hasMarkdown) rebuildDocument();
}

void MarkdownView::setColumnWidth(int maxWidth) {
    if (m_maxColumn == maxWidth) return;
    m_maxColumn = maxWidth;
    if (m_padH < 0) document()->setDocumentMargin(m_maxColumn > 0 ? 2 : 28);
    applyFrameMargins();
    updateMargins();
    if (m_hasMarkdown) rebuildDocument();
}

void MarkdownView::setPadding(int horizontal, int vertical) {
    m_padH = horizontal;
    m_padV = vertical;
    applyFrameMargins();
    if (m_hasMarkdown) rebuildDocument();
}

void MarkdownView::setDarkOverride(int darkState) {
    if (m_darkOverride == darkState) return;
    m_darkOverride = darkState;
    applyThemeInPlace();
}

void MarkdownView::setClockOverride(const QDate &today) {
    if (m_todayOverride == today) return;
    m_todayOverride = today;
    if (m_hasMarkdown) rebuildDocument();
}

void MarkdownView::setLanguageOverride(int zhState) {
    if (m_zhOverride == zhState) return;
    m_zhOverride = zhState;
    if (m_hasMarkdown) rebuildDocument();
}

void MarkdownView::updateMargins() {
    if (m_padH >= 0) return;
    const int side = m_maxColumn > 0 ? std::max(24, (width() - m_maxColumn) / 2) : 0;
    const QMargins want(side, 0, side, 0);
    if (viewportMargins() != want) {
        setViewportMargins(want);
        QResizeEvent relayout(size(), QSize(-1, -1));
        QTextBrowser::resizeEvent(&relayout);
    }
    emit columnChanged();
}

void MarkdownView::setTopInset(int px) {
    px = std::max(0, px);
    if (m_topInset == px) return;
    const int delta = px - m_topInset;
    m_topInset = px;
    const int value = verticalScrollBar()->value();
    applyFrameMargins();
    if (value > 0) verticalScrollBar()->setValue(value + delta);
}

void MarkdownView::applyFrameMargins() {
    QTextFrameFormat ff = document()->rootFrame()->frameFormat();
    const qreal docM = document()->documentMargin();
    const qreal left = m_padH >= 0 ? qreal(m_padH) : docM;
    const qreal right = m_padH >= 0 ? qreal(m_padH) : docM;
    const qreal top = (m_padV >= 0 ? qreal(m_padV) : docM) + m_topInset;
    const qreal bottom = m_padV >= 0 ? qreal(m_padV) : docM;
    if (ff.leftMargin() == left && ff.rightMargin() == right && ff.topMargin() == top && ff.bottomMargin() == bottom)
        return;
    ff.setLeftMargin(left);
    ff.setRightMargin(right);
    ff.setTopMargin(top);
    ff.setBottomMargin(bottom);
    document()->rootFrame()->setFrameFormat(ff);
}

QRect MarkdownView::textColumn() const {
    if (m_padH >= 0) return {m_padH, 0, std::max(0, width() - 2 * m_padH), height()};
    if (m_maxColumn > 0) {
        const int side = viewportMargins().left();
        return {side, 0, std::max(0, width() - 2 * side), height()};
    }
    const int margin = int(document()->documentMargin());
    return {margin, 0, std::max(0, width() - 2 * margin), height()};
}

void MarkdownView::applyPalette() {
    const bool dark = effectiveDark();
    const render_tokens::Palette &pal = dark ? render_tokens::kDark : render_tokens::kLight;
    const render_tokens::ProseSpec &spec = render_tokens::specFor(m_variant);
    QPalette p = palette();
    p.setColor(QPalette::Base, pal.surface.color());
    p.setColor(QPalette::Window, pal.surface.color());
    p.setColor(QPalette::Text, pal.ink.color());
    p.setColor(QPalette::Highlight, spec.selection.resolve(pal));
    p.setColor(QPalette::HighlightedText, pal.ink.color());
    setPalette(p);
    viewport()->setPalette(p);
}

QList<QAbstractTextDocumentLayout::Selection> MarkdownView::buildThemeSelections(const QTextBlock &first, int lastBlockNum) const {
    QList<QAbstractTextDocumentLayout::Selection> out;
    if (!first.isValid() || m_scene.themedSpans.isEmpty()) return out;
    const bool dark = effectiveDark();
    const render_tokens::ProseSpec &spec = render_tokens::specFor(m_variant);
    QTextDocument *doc = document();
    for (QTextBlock b = first; b.isValid() && b.blockNumber() <= lastBlockNum; b = b.next()) {
        const auto sit = m_scene.themedSpans.constFind(b.blockNumber());
        if (sit == m_scene.themedSpans.constEnd()) continue;
        const int blkPos = b.position();
        const int blkEnd = blkPos + b.length() - 1;
        for (const RenderScene::ThemedSpan &sp : *sit) {
            const int s = blkPos + sp.startPos;
            const int e = std::min(blkEnd, s + sp.length);
            if (e <= s) continue;
            QAbstractTextDocumentLayout::Selection sel;
            sel.cursor = QTextCursor(doc);
            sel.cursor.setPosition(s);
            sel.cursor.setPosition(e, QTextCursor::KeepAnchor);
            sel.format.setForeground(resolveColorRole(sp.role, spec, dark));
            out.append(sel);
        }
    }
    return out;
}

void MarkdownView::syncVisibleThemeSelections(const QTextBlock &first, int lastBlockNum) {
    if (!first.isValid()) return;
    const int firstNum = first.blockNumber();
    if (m_themedEpoch == m_themeEpoch && m_themedFirst == firstNum && m_themedLast == lastBlockNum) return;
    m_themedEpoch = m_themeEpoch;
    m_themedFirst = firstNum;
    m_themedLast = lastBlockNum;
    const auto sels = buildThemeSelections(first, lastBlockNum);
    QList<QTextEdit::ExtraSelection> extra;
    extra.reserve(sels.size());
    for (const auto &s : sels) {
        QTextEdit::ExtraSelection es;
        es.cursor = s.cursor;
        es.format = s.format;
        extra.append(es);
    }
    setExtraSelections(extra);
}

void MarkdownView::applyThemeInPlace() {
    applyPalette();
    if (!m_hasMarkdown) return;
    ++m_themeEpoch;
    document()->setProperty("ivyDark", effectiveDark());
    const qreal dpr = devicePixelRatioF();
    for (auto it = m_waiting.cbegin(); it != m_waiting.cend(); ++it) {
        const QSize sz = m_scene.imageSizes.value(it.key(), QSize(std::min(effectiveColumnWidth(), 320), 180));
        document()->addResource(QTextDocument::ImageResource, it.value(),
                                makePlaceholder(sz, RemoteImages::instance()->failed(it.key()), dpr));
    }
    for (auto it = m_waitingAttachments.cbegin(); it != m_waitingAttachments.cend(); ++it) {
        const QSize sz = m_scene.imageSizes.value(it.key(), QSize(std::min(effectiveColumnWidth(), 320), 180));
        document()->addResource(QTextDocument::ImageResource, it.value(), makePlaceholder(sz, false, dpr));
    }
    const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
    const QRectF visible = QRectF(viewport()->rect()).translated(-off);
    int firstVis = 0, lastVis = 0;
    const QTextBlock first = firstVisibleBlock(visible, &firstVis, &lastVis);
    syncVisibleThemeSelections(first, lastVis);
    viewport()->update();
}

void MarkdownView::applyTypographyInPlace() {
    const QFont f = proseFontForRole(render_tokens::specFor(m_variant).base.font, effectiveBasePx(), QFont::Normal, m_letterSpacing);
    if (!m_hasMarkdown) {
        document()->setDefaultFont(f);
        setFont(f);
        return;
    }
    const int scroll = verticalScrollBar()->value();
    const bool wasUpdates = viewport()->updatesEnabled();
    viewport()->setUpdatesEnabled(false);

    relayoutTypographyInPlace(document(), m_scene, m_variant, effectiveBasePx(), m_lineHeight, m_letterSpacing);
    ++m_themeEpoch;
    setFont(document()->defaultFont());
    verticalScrollBar()->setValue(scroll);

    const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
    const QRectF visible = QRectF(viewport()->rect()).translated(-off);
    int firstVis = 0, lastVis = 0;
    const QTextBlock first = firstVisibleBlock(visible, &firstVis, &lastVis);
    syncVisibleThemeSelections(first, lastVis);

    viewport()->setUpdatesEnabled(wasUpdates);
    viewport()->update();
}

void MarkdownView::setMarkdown(const QString &markdown, RenderOptions opts, const QString &title) {
    const bool textChanged = !m_hasMarkdown || markdown != m_markdown;
    m_markdown = markdown;
    m_options = std::move(opts);
    m_title = title;
    m_hasMarkdown = true;
    if (textChanged) {
        const QString display = markdown.contains(QLatin1String("](http"), Qt::CaseInsensitive) ||
                                        markdown.contains(QLatin1String("](<http"), Qt::CaseInsensitive)
                                    ? md::displayMarkdown(markdown)
                                    : markdown;
        m_ast = ast::parseNote(display);
        ++m_parseCount;
    }
    rebuildDocument();
}

void MarkdownView::setAst(const ast::Doc &doc, RenderOptions opts, const QString &title) {
    m_ast = doc;
    m_options = std::move(opts);
    m_title = title;
    m_hasMarkdown = true;
    rebuildDocument();
}

void MarkdownView::rebuildDocument() {
    const int scroll = verticalScrollBar()->value();
    const bool wasUpdates = viewport()->updatesEnabled();
    viewport()->setUpdatesEnabled(false);

    m_resizeTimer.stop();
    m_refreshTimer.stop();
    m_pendingAttachments.clear();
    m_waiting.clear();
    m_waitingAttachments.clear();
    m_hoveredAnchor.clear();
    m_hoveredTaskBlock = -1;
    ++m_themeEpoch;
    m_themedEpoch = -1;
    m_themedFirst = -1;
    m_themedLast = -1;
    setExtraSelections({});

    DocBuildOptions bo;
    bo.render = m_options;
    bo.variant = m_variant;
    bo.dark = effectiveDark();
    bo.baseSizePx = m_px > 0 ? qreal(m_px) : 0.0;
    bo.lineHeightOverride = m_lineHeight;
    bo.letterSpacing = m_letterSpacing;
    bo.columnWidth = effectiveColumnWidth();
    bo.viewportHeight = m_viewportHeightHint > 0 ? m_viewportHeightHint : (viewport()->height() > 0 ? viewport()->height() : 800);
    bo.today = effectiveToday();
    bo.zh = effectiveZh();
    bo.title = m_title;
    bo.imageNaturalSize = [this](const QString &key) -> QSize {
        if (RemoteImages::isRemote(key)) {
            const QImage img = RemoteImages::instance()->cachedImage(key);
            if (!img.isNull()) return img.deviceIndependentSize().toSize();
        }
        const QImage img = cachedImageFor(key);
        if (!img.isNull()) return img.deviceIndependentSize().toSize();
        if (imageMeta) return imageMeta(key);
        return {};
    };
    bo.imageLoaded = [this](const QString &key) -> bool {
        if (RemoteImages::isRemote(key) && !RemoteImages::instance()->cachedImage(key).isNull()) return true;
        return !cachedImageFor(key).isNull();
    };

    buildMarkdownDocument(document(), m_ast, bo, &m_scene);
    applyFrameMargins();
    setFont(document()->defaultFont());
    verticalScrollBar()->setValue(scroll);

    if (!m_scene.themedSpans.isEmpty()) {
        const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
        const QRectF visible = QRectF(viewport()->rect()).translated(-off);
        int firstVis = 0, lastVis = 0;
        const QTextBlock first = firstVisibleBlock(visible, &firstVis, &lastVis);
        syncVisibleThemeSelections(first, lastVis);
    }

    viewport()->setUpdatesEnabled(wasUpdates);
    viewport()->update();

    if (!m_waitingAttachments.isEmpty() || !m_waiting.isEmpty())
        QTimer::singleShot(0, this, &MarkdownView::loadVisibleImages);
}

void MarkdownView::clearImageCache() {
    m_scaledCache.clear();
    m_pendingAttachments.clear();
    m_resizeTimer.stop();
    m_refreshTimer.stop();
}

void MarkdownView::refreshAttachment(const QString &id) {
    if (id.isEmpty() || !m_waitingAttachments.contains(id)) return;
    m_pendingAttachments.insert(id);
    if (!m_refreshTimer.isActive()) m_refreshTimer.start();
}

QImage MarkdownView::cachedImageFor(const QString &id) const {
    if (cachedImage) return cachedImage(id);
    return image ? image(id) : QImage();
}

QImage MarkdownView::roundedImageFor(const QString &key, const QImage &raw, const QSize &logicalSize, qreal dpr) const {
    if (raw.isNull() || logicalSize.isEmpty()) return {};
    const qreal scale = std::max<qreal>(1.0, dpr);
    const qreal radius = render_tokens::specFor(m_variant).image.radius.px(effectiveBasePx());
    const QString cacheKey = QStringLiteral("%1@%2x%3@%4@%5")
                                 .arg(key)
                                 .arg(logicalSize.width())
                                 .arg(logicalSize.height())
                                 .arg(qRound(scale * 100))
                                 .arg(qRound(radius));
    if (const QImage *hit = m_scaledCache.object(cacheKey)) return *hit;

    const QSize phys(std::max(1, int(std::round(logicalSize.width() * scale))),
                     std::max(1, int(std::round(logicalSize.height() * scale))));
    QImage out(phys, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    QPainterPath clip;
    const qreal r = std::min({radius * scale, phys.width() / 2.0, phys.height() / 2.0});
    clip.addRoundedRect(QRectF(0, 0, phys.width(), phys.height()), r, r);
    p.setClipPath(clip);
    p.drawImage(QRectF(0, 0, phys.width(), phys.height()), raw);
    p.end();
    out.setDevicePixelRatio(scale);

    m_scaledCache.insert(cacheKey, new QImage(out), std::max<qsizetype>(1, out.sizeInBytes() / 1024));
    return out;
}

QImage MarkdownView::makePlaceholder(const QSize &logicalSize, bool failed, qreal dpr) const {
    const qreal scale = std::max<qreal>(1.0, dpr);
    const QSize sz(std::max(32, logicalSize.width()), std::max(32, logicalSize.height()));
    const QSize phys(int(std::round(sz.width() * scale)), int(std::round(sz.height() * scale)));
    const render_tokens::Palette &pal = effectiveDark() ? render_tokens::kDark : render_tokens::kLight;
    const auto &I = render_tokens::specFor(m_variant).image;
    const qreal radius = I.radius.px(effectiveBasePx());

    QImage img(phys, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    img.setDevicePixelRatio(scale);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(I.placeholder.resolve(pal));
    const qreal r = std::min({radius, sz.width() / 2.0, sz.height() / 2.0});
    p.drawRoundedRect(QRectF(0, 0, sz.width(), sz.height()), r, r);
    if (failed) {
        p.setPen(pal.muted.color());
        p.setFont(proseFontForRole(render_tokens::FontRole::Sans, 13));
        p.drawText(QRectF(12, 8, sz.width() - 24, sz.height() - 16), Qt::AlignCenter | Qt::TextWordWrap,
                   effectiveZh() ? QStringLiteral("图片加载失败，点击或右键重试") : QStringLiteral("Failed to load image. Click to retry."));
    }
    p.end();
    return img;
}

void MarkdownView::updateImageFormatSize(const QString &urlName, const QSize &newSize) {
    if (newSize.isEmpty()) return;
    const int scroll = verticalScrollBar()->value();
    QTextCursor c(document());
    c.beginEditBlock();
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.charFormat().isImageFormat()) continue;
            QTextImageFormat imf = frag.charFormat().toImageFormat();
            if (imf.name() != urlName) continue;
            imf.setWidth(newSize.width());
            imf.setHeight(newSize.height());
            c.setPosition(frag.position());
            c.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
            c.setCharFormat(imf);
        }
    }
    c.endEditBlock();
    verticalScrollBar()->setValue(scroll);
}

void MarkdownView::flushPendingAttachments() {
    if (m_pendingAttachments.isEmpty()) return;
    const QSet<QString> ids = std::move(m_pendingAttachments);
    m_pendingAttachments.clear();
    const int maxW = effectiveColumnWidth();
    const int maxH = effectiveMaxImageHeight();
    const qreal dpr = devicePixelRatioF();
    bool updated = false;
    for (const QString &id : ids) {
        const auto it = m_waitingAttachments.constFind(id);
        if (it == m_waitingAttachments.constEnd()) continue;
        const QImage raw = cachedImageFor(id);
        if (raw.isNull()) continue;
        const QSize want = scaledImageSize(raw.deviceIndependentSize().toSize(), maxW, maxH);
        const QImage rounded = roundedImageFor(id, raw, want, dpr);
        document()->addResource(QTextDocument::ImageResource, *it, rounded);
        m_waitingAttachments.remove(id);
        if (m_scene.imageSizes.value(id) != want) {
            m_scene.imageSizes.insert(id, want);
            updateImageFormatSize(QStringLiteral("ivy://res/") + id, want);
        }
        updated = true;
    }
    if (updated) viewport()->update();
}

void MarkdownView::loadVisibleImages() {
    if (m_waitingAttachments.isEmpty() && m_waiting.isEmpty()) return;
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
    const QRectF visible = QRectF(viewport()->rect()).translated(-off);
    const qreal vh = std::max<qreal>(200.0, viewport()->height());
    const qreal topBound = visible.top() - vh * 0.5;
    const qreal bottomBound = visible.bottom() + vh;

    QTextBlock first = cursorForPosition(QPoint(0, 0)).block();
    while (first.isValid() && first.previous().isValid() && layout->blockBoundingRect(first).top() > topBound)
        first = first.previous();

    int budget = 12;
    for (QTextBlock b = first; b.isValid() && budget > 0; b = b.next()) {
        const QRectF br = layout->blockBoundingRect(b);
        if (br.top() > bottomBound) break;
        if (br.bottom() < topBound) continue;
        for (auto it = b.begin(); !it.atEnd() && budget > 0; ++it) {
            const QTextCharFormat cf = it.fragment().charFormat();
            if (!cf.isImageFormat()) continue;
            const QString name = cf.toImageFormat().name();
            if (name.startsWith(QLatin1String("ivy://res/"))) {
                const QString id = name.mid(10);
                if (m_waitingAttachments.contains(id) && image) {
                    const QImage img = image(id);
                    if (!img.isNull()) refreshAttachment(id);
                    --budget;
                }
            } else if (m_waiting.contains(name)) {
                RemoteImages::instance()->image(name);
                --budget;
            }
        }
    }
}

QRectF MarkdownView::taskBoxRect(const QTextBlock &b, const RenderScene::TaskBox &tb, const QPointF &off) const {
    const QAbstractTextDocumentLayout *layout = document()->documentLayout();
    const QRectF br = layout->blockBoundingRect(b);
    const qreal rootLeft = document()->rootFrame()->frameFormat().leftMargin();
    const qreal basePx = effectiveBasePx();
    const auto &T = render_tokens::specFor(m_variant).task;
    const qreal size = T.box.px(basePx);
    qreal boxTop = br.top() + T.boxTop.px(basePx);
    if (const QTextLayout *tl = b.layout(); tl && tl->lineCount() > 0) {
        const QTextLine line0 = tl->lineAt(0);
        // Align optically with the first line's text (center on x-height).
        const QFontMetricsF fm(b.charFormat().font().resolve(document()->defaultFont()));
        const qreal baseline = br.top() + line0.y() + line0.ascent();
        boxTop = baseline - fm.xHeight() * 0.52 - size / 2.0;
    }
    return QRectF(rootLeft + tb.x + off.x(), boxTop + off.y(), size, size);
}

int MarkdownView::taskBoxAt(const QPoint &pos, int *blockNumOut) const {
    if (m_scene.taskBoxes.isEmpty()) return -1;
    const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
    const QRectF visible = QRectF(viewport()->rect()).translated(-off);
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    QTextBlock first = cursorForPosition(QPoint(0, 0)).block();
    while (first.isValid() && first.previous().isValid() && layout->blockBoundingRect(first).top() > visible.top())
        first = first.previous();
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        if (layout->blockBoundingRect(b).top() > visible.bottom()) break;
        const auto it = m_scene.taskBoxes.constFind(b.blockNumber());
        if (it == m_scene.taskBoxes.constEnd()) continue;
        if (!it->interactive) continue;
        const QRectF r = taskBoxRect(b, *it, off).adjusted(-3, -3, 3, 3);
        if (r.contains(pos)) {
            if (blockNumOut) *blockNumOut = b.blockNumber();
            return it->taskIndex;
        }
    }
    return -1;
}

QTextBlock MarkdownView::firstVisibleBlock(const QRectF &visible, int *firstNum, int *lastNum) const {
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    QTextBlock first = cursorForPosition(QPoint(0, 0)).block();
    while (first.isValid() && first.previous().isValid() && layout->blockBoundingRect(first).top() > visible.top())
        first = first.previous();
    if (first.isValid() && first.previous().isValid()) first = first.previous();
    const int fn = first.isValid() ? first.blockNumber() : 0;
    int ln = fn;
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        ln = b.blockNumber();
        if (layout->blockBoundingRect(b).top() > visible.bottom()) break;
    }
    if (firstNum) *firstNum = fn;
    if (lastNum) *lastNum = ln;
    return first;
}

void MarkdownView::paintUnderText(QPainter *p, const QPointF &off, const QRectF &visible, const QTextBlock &first, int firstVis, int lastVis) const {
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    const qreal rootLeft = document()->rootFrame()->frameFormat().leftMargin();
    const QFont defFont = document()->defaultFont();
    const render_tokens::Palette &pal = effectiveDark() ? render_tokens::kDark : render_tokens::kLight;
    const render_tokens::ProseSpec &spec = render_tokens::specFor(m_variant);
    const qreal basePx = effectiveBasePx();

    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);

    // 1. Rounded cards for code blocks and front-matter properties.
    // Subtract the frame's outer margins so the card sits tightly around its padding.
    auto fcIt = std::lower_bound(m_scene.frameCards.cbegin(), m_scene.frameCards.cend(), firstVis,
                                 [](const RenderScene::FrameCard &fc, int blk) { return fc.lastBlock < blk; });
    for (; fcIt != m_scene.frameCards.cend(); ++fcIt) {
        const RenderScene::FrameCard &fc = *fcIt;
        if (fc.firstBlock > lastVis) break;
        if (!fc.frame) continue;
        const QTextFrameFormat ff = fc.frame->frameFormat();
        const QRectF fr = layout->frameBoundingRect(fc.frame).adjusted(
            ff.leftMargin(), ff.topMargin(), -ff.rightMargin(), -ff.bottomMargin());
        if (fr.bottom() < visible.top() || fr.top() > visible.bottom()) continue;
        p->setPen(Qt::NoPen);
        p->setBrush(fc.background.resolve(pal));
        const qreal r = std::min({fc.radius, fr.width() / 2.0, fr.height() / 2.0});
        p->drawRoundedRect(fr.translated(off), r, r);
    }

    // 1b. Table header backgrounds and borders (theme-independent in QTextTable).
    if (!m_scene.tables.isEmpty()) {
        const QColor borderCol = spec.table.borderColor.resolve(pal);
        const QColor headBg = spec.table.headBackground.resolve(pal);
        auto tbIt = std::lower_bound(m_scene.tables.cbegin(), m_scene.tables.cend(), firstVis,
                                     [](const RenderScene::ThemedTable &t, int blk) { return t.lastBlock < blk; });
        for (; tbIt != m_scene.tables.cend(); ++tbIt) {
            const RenderScene::ThemedTable &tt = *tbIt;
            if (tt.firstBlock > lastVis) break;
            if (!tt.table || tt.rows <= 0 || tt.cols <= 0) continue;
            const QTextFrameFormat ff = tt.table->frameFormat();
            const QRectF tr = layout->frameBoundingRect(tt.table).adjusted(
                ff.leftMargin(), ff.topMargin(), -ff.rightMargin(), -ff.bottomMargin());
            if (tr.bottom() < visible.top() || tr.top() > visible.bottom()) continue;

            QList<qreal> xs(tt.cols + 1);
            xs[0] = tr.left();
            xs[tt.cols] = tr.right();
            for (int c = 1; c < tt.cols; ++c) {
                const QRectF leftBr = layout->blockBoundingRect(tt.table->cellAt(0, c - 1).firstCursorPosition().block());
                const QRectF rightBr = layout->blockBoundingRect(tt.table->cellAt(0, c).firstCursorPosition().block());
                xs[c] = (leftBr.right() + rightBr.left()) * 0.5;
            }
            QList<qreal> ys(tt.rows + 1);
            ys[0] = tr.top();
            ys[tt.rows] = tr.bottom();
            for (int r = 1; r < tt.rows; ++r) {
                qreal prevBot = ys[r - 1];
                qreal nextTop = ys[tt.rows];
                for (int c = 0; c < tt.cols; ++c) {
                    const QRectF pb = layout->blockBoundingRect(tt.table->cellAt(r - 1, c).lastCursorPosition().block());
                    const QRectF nb = layout->blockBoundingRect(tt.table->cellAt(r, c).firstCursorPosition().block());
                    prevBot = std::max(prevBot, pb.bottom());
                    nextTop = std::min(nextTop, nb.top());
                }
                ys[r] = (prevBot + nextTop) * 0.5;
            }

            if (tt.hasHeader && tt.rows >= 1) {
                const QRectF headRect(xs[0], ys[0], xs[tt.cols] - xs[0], ys[1] - ys[0]);
                p->fillRect(headRect.translated(off), headBg);
            }
            const qreal bw = std::max<qreal>(1.0, tt.border);
            p->setPen(Qt::NoPen);
            p->setBrush(borderCol);
            for (int r = 0; r <= tt.rows; ++r) {
                const qreal y = (r == tt.rows) ? (ys[r] - bw) : (r == 0 ? ys[0] : (ys[r] - bw * 0.5));
                p->drawRect(QRectF(xs[0] + off.x(), y + off.y(), xs[tt.cols] - xs[0], bw));
            }
            for (int c = 0; c <= tt.cols; ++c) {
                const qreal x = (c == tt.cols) ? (xs[c] - bw) : (c == 0 ? xs[0] : (xs[c] - bw * 0.5));
                p->drawRect(QRectF(x + off.x(), ys[0] + off.y(), bw, ys[tt.rows] - ys[0]));
            }
        }
    }

    // 2. Quote bars spanning full blockquote height (nested bars stack cleanly).
    // With MinimumHeight line height, Qt offsets line0.y() downward inside the block;
    // compute exact visual top/bottom from the block's first and last QTextLine.
    auto blockVisualY = [&](const QTextBlock &b) -> QPair<qreal, qreal> {
        QRectF br = layout->blockBoundingRect(b);
        qreal top = br.top();
        qreal bot = br.bottom();
        if (const QTextLayout *tl = b.layout(); tl && tl->lineCount() > 0) {
            const QTextLine l0 = tl->lineAt(0);
            const QTextLine ln = tl->lineAt(tl->lineCount() - 1);
            top = std::max(br.top(), br.top() + l0.y() - 4.0);
            bot = br.top() + ln.y() + ln.height() + 4.0;
        }
        if (QTextFrame *cf = QTextCursor(b).currentFrame(); cf && cf != document()->rootFrame()) {
            const QTextFrameFormat ff = cf->frameFormat();
            const QRectF fr = layout->frameBoundingRect(cf).adjusted(
                ff.leftMargin(), ff.topMargin(), -ff.rightMargin(), -ff.bottomMargin());
            top = std::min(top, fr.top());
            bot = std::max(bot, fr.bottom());
        }
        return {top, bot};
    };
    for (const RenderScene::QuoteBar &qb : m_scene.quotes) {
        if (qb.firstBlock > lastVis) break;
        if (qb.lastBlock < firstVis) continue;
        const QTextBlock fb = document()->findBlockByNumber(qb.firstBlock);
        const QTextBlock lb = document()->findBlockByNumber(qb.lastBlock);
        if (!fb.isValid() || !lb.isValid()) continue;
        const auto [top, firstBot] = blockVisualY(fb);
        const auto [lastTop, bottom] = blockVisualY(lb);
        Q_UNUSED(firstBot);
        Q_UNUSED(lastTop);
        if (bottom < visible.top() || top > visible.bottom()) continue;
        p->setPen(Qt::NoPen);
        p->setBrush(qb.color.resolve(pal));
        p->drawRect(QRectF(rootLeft + qb.x + off.x(), top + off.y(), qb.width, std::max<qreal>(1.0, bottom - top)));
    }

    // 3. Inline code and ==mark== rounded pills (only visible blocks).
    if (!m_scene.inlinePills.isEmpty()) {
        const QColor codeBg = spec.inlineCode.background.resolve(pal);
        const QColor markBg = spec.mark.background.resolve(pal);
        const qreal codePadY = spec.inlineCode.padY.px(basePx);
        const qreal codeRad = spec.inlineCode.radius.px(basePx);
        const qreal markRad = spec.mark.radius.px(basePx);
        for (QTextBlock b = first; b.isValid(); b = b.next()) {
            const QRectF br = layout->blockBoundingRect(b);
            if (br.top() > visible.bottom()) break;
            const auto it = m_scene.inlinePills.constFind(b.blockNumber());
            if (it == m_scene.inlinePills.constEnd()) continue;
            for (const RenderScene::InlinePill &pill : *it) {
                p->setPen(Qt::NoPen);
                p->setBrush(pill.isCode ? codeBg : markBg);
                const qreal padY = pill.isCode ? codePadY : 0.0;
                const qreal radius = pill.isCode ? codeRad : markRad;
                for (const QRectF &r : blockSpanRects(b, br, pill.startPos, pill.length, padY, defFont)) {
                    const qreal rad = std::min({radius, r.height() / 2.0, r.width() / 2.0});
                    p->drawRoundedRect(r.translated(off), rad, rad);
                }
            }
        }
    }

    p->restore();
}

void MarkdownView::paintOverText(QPainter *p, const QPointF &off, const QRectF &visible, const QTextBlock &first) const {
    if (m_scene.rules.isEmpty() && m_scene.listMarkers.isEmpty() && m_scene.taskBoxes.isEmpty() && m_scene.linkUnderlines.isEmpty()) return;
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    const qreal rootLeft = document()->rootFrame()->frameFormat().leftMargin();
    const qreal rootRight = document()->textWidth() - document()->rootFrame()->frameFormat().rightMargin();
    const QFont defFont = document()->defaultFont();
    const render_tokens::Palette &pal = effectiveDark() ? render_tokens::kDark : render_tokens::kLight;
    const render_tokens::ProseSpec &spec = render_tokens::specFor(m_variant);
    const qreal basePx = effectiveBasePx();

    const qreal taskRadius = spec.task.radius.px(basePx);
    const qreal taskBorder = spec.task.border.px(basePx);
    const QColor taskBorderCol = spec.task.borderColor.resolve(pal);
    const QColor taskCheckedCol = spec.task.checked.resolve(pal);
    const QColor taskCheckCol = spec.task.check.resolve(pal);
    const QColor surfaceCol = pal.surface.color();

    const qreal linkThickness = spec.link.thickness.px(basePx);
    const qreal linkOffset = spec.link.offset.px(basePx);
    const QColor linkUlCol = spec.link.underline.resolve(pal);
    const QColor linkHoverCol = spec.link.hoverUnderline.resolve(pal);
    const QColor wikiMissingCol = spec.wikiMissing.color.resolve(pal);

    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);

    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        const QRectF br = layout->blockBoundingRect(b);
        if (br.top() > visible.bottom()) break;
        const int num = b.blockNumber();

        if (const auto rit = m_scene.rules.constFind(num); rit != m_scene.rules.constEnd()) {
            p->setPen(Qt::NoPen);
            p->setBrush(rit->color.resolve(pal));
            const qreal left = br.left() + off.x();
            const qreal right = std::max(br.right(), rootRight) + off.x();
            const qreal y = br.center().y() - rit->height / 2.0 + off.y();
            p->drawRect(QRectF(left, y, std::max<qreal>(0.0, right - left), rit->height));
        }

        if (const auto mit = m_scene.listMarkers.constFind(num); mit != m_scene.listMarkers.constEnd()) {
            if (const QTextLayout *tl = b.layout(); tl && tl->lineCount() > 0) {
                const RenderScene::ListMarker &lm = *mit;
                const QTextLine line0 = tl->lineAt(0);
                const QFont markerFont = b.blockFormat().headingLevel() > 0 ? b.charFormat().font().resolve(defFont) : defFont;
                const QFontMetricsF fm(markerFont);
                const qreal baseline = br.top() + line0.y() + line0.ascent();
                const QColor col = lm.color.resolve(pal);
                if (!lm.orderedText.isEmpty()) {
                    p->setFont(markerFont);
                    p->setPen(col);
                    const qreal adv = fm.horizontalAdvance(lm.orderedText);
                    p->drawText(QPointF(rootLeft + lm.x - adv + off.x(), baseline + off.y()), lm.orderedText);
                } else {
                    const qreal cx = rootLeft + lm.x + off.x();
                    const qreal cy = baseline - fm.xHeight() * 0.5 + off.y();
                    if (lm.depth == 0) {
                        const qreal r = std::max<qreal>(2.0, basePx * 0.16);
                        p->setPen(Qt::NoPen);
                        p->setBrush(col);
                        p->drawEllipse(QPointF(cx, cy), r, r);
                    } else if (lm.depth == 1) {
                        const qreal r = std::max<qreal>(1.9, basePx * 0.15);
                        p->setPen(QPen(col, 1.2));
                        p->setBrush(Qt::NoBrush);
                        p->drawEllipse(QPointF(cx, cy), r, r);
                    } else {
                        const qreal half = std::max<qreal>(1.9, basePx * 0.145);
                        p->setPen(Qt::NoPen);
                        p->setBrush(col);
                        p->drawRect(QRectF(cx - half, cy - half, half * 2.0, half * 2.0));
                    }
                }
            }
        }

        if (const auto tit = m_scene.taskBoxes.constFind(num); tit != m_scene.taskBoxes.constEnd()) {
            const RenderScene::TaskBox &tb = *tit;
            const QRectF box = taskBoxRect(b, tb, off);
            const qreal inset = taskBorder / 2.0;
            const QRectF drawRect = box.adjusted(inset, inset, -inset, -inset);
            const qreal r = std::min(taskRadius, drawRect.height() / 2.0);
            if (tb.checked) {
                p->setPen(QPen(taskCheckedCol, taskBorder));
                p->setBrush(taskCheckedCol);
                p->drawRoundedRect(drawRect, r, r);
                // Matches the web SVG path: M3.5 8.5 l3 3 l6 -7 in 16x16 viewBox.
                const qreal s = box.width();
                QPainterPath tick;
                tick.moveTo(box.left() + s * (3.5 / 16.0), box.top() + s * (8.5 / 16.0));
                tick.lineTo(box.left() + s * (6.5 / 16.0), box.top() + s * (11.5 / 16.0));
                tick.lineTo(box.left() + s * (12.5 / 16.0), box.top() + s * (4.5 / 16.0));
                p->setPen(QPen(taskCheckCol, std::max(1.4, s * (2.2 / 16.0)), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p->setBrush(Qt::NoBrush);
                p->drawPath(tick);
            } else {
                p->setPen(QPen(taskBorderCol, taskBorder));
                p->setBrush(surfaceCol);
                p->drawRoundedRect(drawRect, r, r);
            }
        }

        if (const auto lit = m_scene.linkUnderlines.constFind(num); lit != m_scene.linkUnderlines.constEnd()) {
            const QTextLayout *tl = b.layout();
            if (!tl) continue;
            for (const RenderScene::LinkUnderline &lu : *lit) {
                const bool hovered = !m_hoveredAnchor.isEmpty() && m_hoveredAnchor == lu.href;
                QPen pen(lu.missing ? wikiMissingCol : (hovered ? linkHoverCol : linkUlCol), linkThickness);
                if (lu.missing) {
                    pen.setStyle(Qt::CustomDashLine);
                    pen.setDashPattern({3.0, 2.5});
                }
                p->setPen(pen);
                const int endRel = lu.startPos + lu.length;
                for (int i = 0; i < tl->lineCount(); ++i) {
                    const QTextLine line = tl->lineAt(i);
                    const int ls = line.textStart();
                    const int le = ls + line.textLength();
                    const int a = std::max(lu.startPos, ls);
                    const int z = std::min(endRel, le);
                    if (a >= z) continue;
                    const qreal x1 = line.cursorToX(a);
                    const qreal x2 = line.cursorToX(z);
                    const qreal y = br.top() + line.y() + line.ascent() + linkOffset + off.y();
                    p->drawLine(QPointF(br.left() + std::min(x1, x2) + off.x(), y),
                                QPointF(br.left() + std::max(x1, x2) + off.x(), y));
                }
            }
        }
    }

    p->restore();
}

void MarkdownView::paintDocumentTo(QPainter *painter, const QRectF &clipRect, qreal dpr) const {
    const render_tokens::Palette &pal = effectiveDark() ? render_tokens::kDark : render_tokens::kLight;
    painter->fillRect(clipRect, pal.surface.color());
    const QTextBlock docFirst = document()->begin();
    const int docLast = document()->blockCount() - 1;
    // Ensure all image resources are loaded at the requested DPR before painting.
    for (QTextBlock b = docFirst; b.isValid(); b = b.next()) {
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            if (!it.fragment().charFormat().isImageFormat()) continue;
            const QTextImageFormat imf = it.fragment().charFormat().toImageFormat();
            const QUrl u(imf.name());
            const QSize sz(qRound(imf.width()), qRound(imf.height()));
            QImage raw;
            QString key;
            if (u.scheme() == QLatin1String("ivy") && u.host() == QLatin1String("res")) {
                key = u.path().mid(1);
                raw = cachedImageFor(key);
            } else if (u.scheme() == QLatin1String("https")) {
                key = u.toString();
                raw = cachedImageFor(key);
                if (raw.isNull()) raw = RemoteImages::instance()->cachedImage(key);
            }
            if (!raw.isNull()) {
                document()->addResource(QTextDocument::ImageResource, u, roundedImageFor(key, raw, sz, dpr));
            } else if (!key.isEmpty()) {
                document()->addResource(QTextDocument::ImageResource, u, makePlaceholder(sz, false, dpr));
            }
        }
    }
    paintUnderText(painter, QPointF(0, 0), clipRect, docFirst, 0, docLast);
    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.clip = clipRect;
    ctx.palette = palette();
    ctx.selections = buildThemeSelections(docFirst, docLast);
    document()->documentLayout()->draw(painter, ctx);
    paintOverText(painter, QPointF(0, 0), clipRect, docFirst);
}

void MarkdownView::paintEvent(QPaintEvent *event) {
    loadVisibleImages();
    const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
    const QRectF visible = QRectF(viewport()->rect()).translated(-off);
    int firstVis = 0, lastVis = 0;
    const QTextBlock first = firstVisibleBlock(visible, &firstVis, &lastVis);
    syncVisibleThemeSelections(first, lastVis);
    {
        QPainter p(viewport());
        paintUnderText(&p, off, visible, first, firstVis, lastVis);
    }
    QTextBrowser::paintEvent(event);
    {
        QPainter p(viewport());
        paintOverText(&p, off, visible, first);
    }
}

void MarkdownView::contextMenuEvent(QContextMenuEvent *event) {
    QMenu *menu = createStandardContextMenu(event->pos());
    menu->addSeparator();
    auto *copyRich = menu->addAction(T("复制为富文本"), this, [this] {
        const auto selection = textCursor().selection();
        auto *mime = new QMimeData;
        mime->setHtml(selection.toHtml());
        mime->setText(createMimeDataFromSelection()->text());
        QApplication::clipboard()->setMimeData(mime);
    });
    copyRich->setEnabled(textCursor().hasSelection());
    const auto cursor = textCursor();
    if (const auto *table = cursor.currentTable(); table && cursor.hasComplexSelection()) {
        int row, rows, column, columns;
        cursor.selectedTableCells(&row, &rows, &column, &columns);
        long double sum = 0;
        int count = 0;
        for (int r = row; r < row + rows; ++r) {
            for (int c = column; c < column + columns; ++c) {
                const auto cell = table->cellAt(r, c);
                if (!cell.isValid() || cell.row() != r || cell.column() != c) continue;
                auto content = cell.firstCursorPosition();
                content.setPosition(cell.lastCursorPosition().position(), QTextCursor::KeepAnchor);
                bool ok = false;
                const double value = content.selectedText().trimmed().toDouble(&ok);
                if (ok && std::isfinite(value)) {
                    sum += value;
                    ++count;
                }
            }
        }
        if (count && std::isfinite(double(sum))) {
            const QLocale locale;
            const QString total = locale.toString(double(sum), 'g', 15);
            const QString average = locale.toString(double(sum / count), 'g', 15);
            menu->addAction(T("复制求和结果（%1）").arg(total), this, [total] { QApplication::clipboard()->setText(total); });
            menu->addAction(T("复制平均值（%1）").arg(average), this, [average] { QApplication::clipboard()->setText(average); });
        }
    }
    menu->addAction(T("重新加载图片"), RemoteImages::instance(), &RemoteImages::retryFailed);
    menu->exec(event->globalPos());
    delete menu;
}

void MarkdownView::resizeEvent(QResizeEvent *event) {
    QTextBrowser::resizeEvent(event);
    if (m_maxColumn > 0 && m_padH < 0) updateMargins();
    if (event->size().width() != event->oldSize().width() && m_hasMarkdown && !m_scene.imageSizes.isEmpty())
        m_resizeTimer.start();
}

QVariant MarkdownView::loadResource(int type, const QUrl &name) {
    if (type != QTextDocument::ImageResource) return {};
    const qreal dpr = devicePixelRatioF();
    const int maxW = effectiveColumnWidth();
    const int maxH = effectiveMaxImageHeight();

    if (name.scheme() == QLatin1String("ivy") && name.host() == QLatin1String("res")) {
        const QString id = name.path().mid(1);
        const QImage raw = cachedImageFor(id);
        if (!raw.isNull()) {
            const QSize want = scaledImageSize(raw.deviceIndependentSize().toSize(), maxW, maxH);
            m_scene.imageSizes.insert(id, want);
            return roundedImageFor(id, raw, want, dpr);
        }
        m_waitingAttachments.insert(id, name);
        const QSize ph = m_scene.imageSizes.value(id, QSize(maxW, int(render_tokens::specFor(m_variant).image.placeholderHeight.px(effectiveBasePx()))));
        return makePlaceholder(ph, false, dpr);
    }
    if (name.scheme() == QLatin1String("https")) {
        const QString url = name.toString();
        const QImage raw = RemoteImages::instance()->cachedImage(url);
        if (!raw.isNull()) {
            const QSize want = scaledImageSize(raw.deviceIndependentSize().toSize(), maxW, maxH);
            m_scene.imageSizes.insert(url, want);
            return roundedImageFor(url, raw, want, dpr);
        }
        m_waiting.insert(url, name);
        const QSize ph = m_scene.imageSizes.value(url, QSize(maxW, int(render_tokens::specFor(m_variant).image.placeholderHeight.px(effectiveBasePx()))));
        return makePlaceholder(ph, RemoteImages::instance()->failed(url), dpr);
    }
    return {};
}

QMimeData *MarkdownView::createMimeDataFromSelection() const {
    const QTextCursor c = textCursor();
    if (!c.hasSelection()) return QTextBrowser::createMimeDataFromSelection();
    const int start = c.selectionStart();
    const int end = c.selectionEnd();
    QString raw = c.selectedText();
    QString clean;
    clean.reserve(raw.size());
    for (int i = 0; i < raw.size(); ++i) {
        const QChar ch = raw[i];
        if (ch == QChar::ParagraphSeparator) {
            clean += u'\n';
        } else if (ch == QChar::LineSeparator) {
            clean += u'\n';
        } else if (ch == QChar::ObjectReplacementCharacter) {
            clean += m_scene.objectPlainText.value(start + i);
        } else {
            clean += ch;
        }
    }
    auto *mime = new QMimeData;
    mime->setText(clean);
    return mime;
}

QString MarkdownView::imageAt(const QPoint &pos, QRect *rect) const {
    const QPointF off(horizontalScrollBar()->value(), verticalScrollBar()->value());
    QString key;
    QRectF area;
    if (!imageview::imageAt(document(), QPointF(pos) + off, &key, &area)) return {};
    if (rect) *rect = area.translated(-off).toAlignedRect();
    return key;
}

void MarkdownView::updateZoomButton(const QPoint &pos) {
    QRect area;
    const QString id = viewport()->rect().contains(pos) ? imageAt(pos, &area) : QString();
    if (!id.isEmpty() && RemoteImages::isRemote(id) && RemoteImages::instance()->failed(id)) {
        m_zoomButton->showFor({}, {});
        return;
    }
    m_zoomButton->showFor(id, area);
}

void MarkdownView::mousePressEvent(QMouseEvent *event) {
    m_pressPos = event->pos();
    m_pressedTaskBlock = -1;
    if (event->button() == Qt::LeftButton) {
        int blk = -1;
        if (taskBoxAt(event->pos(), &blk) >= 0) {
            m_pressedTaskBlock = blk;
            event->accept();
            return;
        }
    }
    QTextBrowser::mousePressEvent(event);
}

void MarkdownView::mouseMoveEvent(QMouseEvent *event) {
    QTextBrowser::mouseMoveEvent(event);
    if (!(event->buttons() & Qt::LeftButton)) {
        const QString anchor = anchorAt(event->pos());
        int taskBlk = -1;
        const bool onTask = taskBoxAt(event->pos(), &taskBlk) >= 0;
        const bool hoverChanged = (anchor != m_hoveredAnchor) || (taskBlk != m_hoveredTaskBlock);
        m_hoveredAnchor = anchor;
        m_hoveredTaskBlock = taskBlk;
        updateZoomButton(event->pos());
        if (onTask || !anchor.isEmpty() || m_zoomButton->isVisible())
            viewport()->setCursor(Qt::PointingHandCursor);
        else
            viewport()->setCursor(Qt::IBeamCursor);
        if (hoverChanged) viewport()->update();
    }
}

void MarkdownView::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && m_pressedTaskBlock >= 0) {
        const int pressedBlk = m_pressedTaskBlock;
        m_pressedTaskBlock = -1;
        int curBlk = -1;
        const int taskIdx = taskBoxAt(event->pos(), &curBlk);
        if (taskIdx >= 0 && curBlk == pressedBlk && (event->pos() - m_pressPos).manhattanLength() < 6) {
            // Optimistic instant visual flip before source writeback.
            if (auto it = m_scene.taskBoxes.find(curBlk); it != m_scene.taskBoxes.end()) {
                it->checked = !it->checked;
                const auto &spec = render_tokens::specFor(m_variant);
                const QTextBlock b = document()->findBlockByNumber(curBlk);
                if (b.isValid()) {
                    QList<RenderScene::ThemedSpan> updatedSpans;
                    if (auto sit = m_scene.themedSpans.constFind(curBlk); sit != m_scene.themedSpans.constEnd()) {
                        for (const auto &sp : *sit) {
                            if (sp.role != render_roles::ColorRole::DoneTask) updatedSpans.append(sp);
                        }
                    }
                    QTextCursor c(document());
                    c.beginEditBlock();
                    for (auto fit = b.begin(); !fit.atEnd(); ++fit) {
                        const QTextFragment frag = fit.fragment();
                        if (frag.charFormat().objectType() != QTextFormat::NoObject) continue;
                        if (frag.charFormat().isAnchor() && !frag.charFormat().anchorHref().isEmpty()) continue;
                        if (it->checked) {
                            updatedSpans.append(RenderScene::ThemedSpan{
                                frag.position() - b.position(), frag.length(), render_roles::ColorRole::DoneTask,
                            });
                        }
                        QTextCharFormat cf = frag.charFormat();
                        cf.setFontStrikeOut(it->checked && spec.task.doneStrike);
                        c.setPosition(frag.position());
                        c.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
                        c.setCharFormat(cf);
                    }
                    c.endEditBlock();
                    if (updatedSpans.isEmpty()) m_scene.themedSpans.remove(curBlk);
                    else m_scene.themedSpans.insert(curBlk, updatedSpans);
                    m_themedEpoch = -1;
                    const QPointF off(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
                    const QRectF visible = QRectF(viewport()->rect()).translated(-off);
                    int firstVis = 0, lastVis = 0;
                    const QTextBlock first = firstVisibleBlock(visible, &firstVis, &lastVis);
                    syncVisibleThemeSelections(first, lastVis);
                }
                viewport()->update();
            }
            emit anchorClicked(QUrl(QStringLiteral("ivy-task:%1").arg(taskIdx)));
            event->accept();
            return;
        }
    }
    QTextBrowser::mouseReleaseEvent(event);
    if (event->button() == Qt::LeftButton && (event->pos() - m_pressPos).manhattanLength() < 4 && !textCursor().hasSelection() &&
        anchorAt(event->pos()).isEmpty()) {
        const QString id = imageAt(event->pos());
        if (!id.isEmpty()) {
            if (RemoteImages::isRemote(id) && RemoteImages::instance()->failed(id)) {
                RemoteImages::instance()->retryFailed();
            } else {
                emit imageZoomRequested(id);
            }
        }
    }
}

bool MarkdownView::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave) {
        m_zoomButton->showFor({}, {});
        if (!m_hoveredAnchor.isEmpty() || m_hoveredTaskBlock >= 0) {
            m_hoveredAnchor.clear();
            m_hoveredTaskBlock = -1;
            viewport()->update();
        }
    }
    return QTextBrowser::viewportEvent(event);
}
