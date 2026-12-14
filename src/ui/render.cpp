#include "ui/render.h"

#include "core/codesyntax.h"
#include "core/i18n.h"
#include "core/markdown.h"
#include "core/tasks.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextList>
#include <QTextOption>
#include <QTextTable>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace {

bool isCjkFontName(const QString &name) {
    return name.contains(QLatin1String("CJK"), Qt::CaseInsensitive) ||
           name.contains(QLatin1String(" SC"), Qt::CaseInsensitive) ||
           name.contains(QLatin1String(" GB"), Qt::CaseInsensitive) ||
           name.contains(QLatin1String("Song"), Qt::CaseInsensitive) ||
           name.contains(QLatin1String("YaHei"), Qt::CaseInsensitive) ||
           name.contains(QLatin1String("PingFang"), Qt::CaseInsensitive) ||
           name.contains(QLatin1String("Hiragino"), Qt::CaseInsensitive);
}

// Preserves the full fallback chain from tokens.json so Qt + fontconfig match
// both Latin and CJK faces per family (spec §4.3).
// When `preferLatinBeforeCjk` is true (serif), Latin serif faces (including
// Georgia and Noto Serif) stay ahead of CJK serif faces so CJK faces with light
// embedded Latin strokes / no true italic do not hijack Latin headings.
template <size_t N>
QStringList fullFontStack(const std::array<const char *, N> &stack, bool preferLatinBeforeCjk = false,
                          const QString &linuxLatinFallback = {}) {
    QStringList latin, cjk, generic;
    for (const char *raw : stack) {
        const QString name = QString::fromUtf8(raw);
        if (name == QLatin1String("-apple-system") || name == QLatin1String("BlinkMacSystemFont") ||
            name == QLatin1String("ui-monospace")) {
            continue;
        }
        if (!preferLatinBeforeCjk) {
            latin << name;
            continue;
        }
        if (name == QLatin1String("serif") || name == QLatin1String("sans-serif") || name == QLatin1String("monospace")) {
            generic << name;
        } else if (isCjkFontName(name)) {
            cjk << name;
        } else {
            if (!linuxLatinFallback.isEmpty() && name == QLatin1String("Georgia") && !latin.contains(linuxLatinFallback)) {
                latin << linuxLatinFallback;
            }
            latin << name;
        }
    }
    if (preferLatinBeforeCjk && !linuxLatinFallback.isEmpty() && !latin.contains(linuxLatinFallback)) {
        latin << linuxLatinFallback;
    }
    return latin + cjk + generic;
}

class InlineObjectHandler : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    explicit InlineObjectHandler(QObject *parent = nullptr) : QObject(parent) {}

    QSizeF intrinsicSize(QTextDocument *doc, int, const QTextFormat &format) override {
        using namespace render_objects;
        const int type = format.objectType();
        const auto variant = render_tokens::Variant(format.intProperty(kPropVariant));
        const auto &spec = render_tokens::specFor(variant);
        const qreal basePx = doc && doc->property("ivyBasePx").toDouble() > 0.0
                                 ? doc->property("ivyBasePx").toDouble()
                                 : spec.base.size;
        if (type == kSpacer) {
            const auto kind = render_roles::SpacerKind(format.intProperty(kPropSpacerKind));
            const qreal scale = format.doubleProperty(kPropSpacerScale);
            const qreal px = basePx * (scale > 0.0 ? scale : 1.0);
            const qreal w = kind == render_roles::SpacerKind::InlineCode
                                ? spec.inlineCode.padX.px(spec.inlineCode.size.px(px))
                                : spec.mark.padX.px(px);
            return QSizeF(w, 1.0);
        }
        if (type == kDueChip) {
            const auto &D = spec.due;
            const qreal px = D.size.px(basePx);
            const QFont font = proseFontForRole(spec.base.font, px, QFont::Normal, 0.0);
            const QString text = format.stringProperty(kPropText);
            const qreal padX = D.padX.px(px);
            const qreal marginLeft = D.marginLeft.px(px);
            const QFontMetricsF fm(font);
            const qreal h = std::max(fm.height(), px * D.lineHeight);
            const qreal w = 2.0 * padX + fm.horizontalAdvance(text);
            return QSizeF(marginLeft + w, h);
        }
        if (type == kFileCard) {
            const auto &F = spec.fileCard;
            const qreal px = F.size.px(basePx);
            const QFont font = proseFontForRole(spec.base.font, px, QFont::Normal, 0.0);
            const QString icon = format.stringProperty(kPropIcon);
            const QString text = format.stringProperty(kPropText);
            const qreal padX = F.padX.px(px);
            const qreal padY = F.padY.px(px);
            const qreal gap = F.gap.px(px);
            const QFontMetricsF fm(font);
            const qreal iconW = icon.isEmpty() ? 0.0 : fm.horizontalAdvance(icon) + gap;
            const qreal w = 2.0 * padX + iconW + fm.horizontalAdvance(text);
            const qreal h = 2.0 * padY + fm.height();
            return QSizeF(w, h);
        }
        return {};
    }

    void drawObject(QPainter *painter, const QRectF &rect, QTextDocument *doc, int, const QTextFormat &format) override {
        using namespace render_objects;
        const int type = format.objectType();
        if (type == kSpacer) return;
        const auto variant = render_tokens::Variant(format.intProperty(kPropVariant));
        const auto &spec = render_tokens::specFor(variant);
        const bool dark = doc ? doc->property("ivyDark").toBool() : false;
        const auto &pal = dark ? render_tokens::kDark : render_tokens::kLight;
        const qreal basePx = doc && doc->property("ivyBasePx").toDouble() > 0.0
                                 ? doc->property("ivyBasePx").toDouble()
                                 : spec.base.size;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        if (type == kDueChip) {
            const auto &D = spec.due;
            const qreal px = D.size.px(basePx);
            const QFont font = proseFontForRole(spec.base.font, px, QFont::Normal, 0.0);
            const QString text = format.stringProperty(kPropText);
            const auto state = render_roles::DueState(format.intProperty(kPropDueState));
            render_tokens::DueStyle ds = D.normal;
            switch (state) {
            case render_roles::DueState::Today: ds = D.today; break;
            case render_roles::DueState::Over: ds = D.over; break;
            case render_roles::DueState::Repeat: ds = D.repeat; break;
            case render_roles::DueState::Done: ds = D.done; break;
            case render_roles::DueState::Normal: ds = D.normal; break;
            }
            const QColor fg = ds.color.resolve(pal);
            const QColor bg = ds.background.resolve(pal);
            const qreal marginLeft = D.marginLeft.px(px);
            const qreal radius = D.radius.px(px);
            const qreal yNudge = basePx * 0.16;
            const QRectF pill(rect.left() + marginLeft, rect.top() + yNudge, rect.width() - marginLeft, rect.height());
            const qreal r = std::min(radius, pill.height() / 2.0);
            if (bg.alpha() > 0) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(bg);
                painter->drawRoundedRect(pill, r, r);
            }
            painter->setFont(font);
            painter->setPen(fg);
            painter->drawText(pill, Qt::AlignCenter, text);
        } else if (type == kFileCard) {
            const auto &F = spec.fileCard;
            const qreal px = F.size.px(basePx);
            const QFont font = proseFontForRole(spec.base.font, px, QFont::Normal, 0.0);
            const QString icon = format.stringProperty(kPropIcon);
            const QString text = format.stringProperty(kPropText);
            const QColor fg = F.color.resolve(pal);
            const QColor bg = F.background.resolve(pal);
            const qreal padX = F.padX.px(px);
            const qreal gap = F.gap.px(px);
            const qreal radius = F.radius.px(px);
            const QFontMetricsF fm(font);
            const qreal r = std::min(radius, rect.height() / 2.0);
            if (bg.alpha() > 0) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(bg);
                painter->drawRoundedRect(rect, r, r);
            }
            painter->setFont(font);
            painter->setPen(fg);
            qreal x = rect.left() + padX;
            if (!icon.isEmpty()) {
                const qreal iw = fm.horizontalAdvance(icon);
                painter->drawText(QRectF(x, rect.top(), iw + 2.0, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, icon);
                x += iw + gap;
            }
            painter->drawText(QRectF(x, rect.top(), std::max<qreal>(0.0, rect.right() - padX - x + 2.0), rect.height()),
                              Qt::AlignVCenter | Qt::AlignLeft, text);
        }
        painter->restore();
    }
};

bool isBrTag(const QString &html) {
    static const QRegularExpression re(QStringLiteral(R"(^<br\s*/?>$)"), QRegularExpression::CaseInsensitiveOption);
    return re.match(html.trimmed()).hasMatch();
}

render_roles::ColorRole syntaxColorRole(code::Token tok) {
    switch (tok) {
    case code::Keyword: return render_roles::ColorRole::SynKeyword;
    case code::Type: return render_roles::ColorRole::SynType;
    case code::String: return render_roles::ColorRole::SynString;
    case code::Number: return render_roles::ColorRole::SynNumber;
    case code::Comment: return render_roles::ColorRole::SynComment;
    case code::Function: return render_roles::ColorRole::SynFunction;
    case code::Plain: return render_roles::ColorRole::Default;
    }
    return render_roles::ColorRole::Default;
}

QString wikiTargetHref(const ast::Inline &w) {
    return w.heading.isEmpty() ? w.target : (w.target + u'#' + w.heading);
}

QString formatDueText(const ast::Inline &due, const QDate &today, bool zh) {
    switch (due.dueKind) {
    case ast::DueKind::Date: {
        const QDate d = QDate::fromString(due.date, Qt::ISODate);
        QTime t;
        if (!due.time.isEmpty()) {
            const auto parts = due.time.split(u':');
            if (parts.size() == 2) t = QTime(parts[0].toInt(), parts[1].toInt());
        }
        const QString desc = d.isValid() ? tasks::describeDue(tasks::Due{d, t}, today, zh)
                                         : (due.time.isEmpty() ? due.date : due.date + u' ' + due.time);
        return QStringLiteral("📅 ") + desc;
    }
    case ast::DueKind::Repeat: {
        if (const auto r = tasks::parseRepeat(due.rule))
            return QStringLiteral("🔁 ") + tasks::describeRepeat(*r, zh);
        return QStringLiteral("🔁 ") + due.rule;
    }
    case ast::DueKind::Done: {
        const QDate d = QDate::fromString(due.date, Qt::ISODate);
        const QString desc = d.isValid() ? tasks::describeDue(tasks::Due{d, {}}, today, zh) : due.date;
        return QStringLiteral("✅ ") + desc;
    }
    }
    return {};
}

qreal lineHeightForBlockKind(render_roles::BlockScaleKind kind, const render_tokens::ProseSpec &spec, qreal basePx, qreal baseLh) {
    switch (kind) {
    case render_roles::BlockScaleKind::Body: return basePx * baseLh;
    case render_roles::BlockScaleKind::Heading1:
    case render_roles::BlockScaleKind::Heading2:
    case render_roles::BlockScaleKind::Heading3:
    case render_roles::BlockScaleKind::Heading4:
    case render_roles::BlockScaleKind::Heading5:
    case render_roles::BlockScaleKind::Heading6: {
        const int idx = int(kind) - int(render_roles::BlockScaleKind::Heading1);
        const auto &hs = spec.heading[size_t(idx)];
        const qreal px = hs.size.set ? hs.size.px(basePx) : basePx;
        const qreal lh = hs.lineHeight > 0.0 ? hs.lineHeight : baseLh;
        return px * lh;
    }
    case render_roles::BlockScaleKind::TableCell:
        return spec.table.size.px(basePx) * spec.table.lineHeight;
    case render_roles::BlockScaleKind::PropsCell:
        return spec.properties.size.px(basePx) * baseLh;
    case render_roles::BlockScaleKind::Notice:
        return spec.notice.size.px(basePx) * baseLh;
    }
    return basePx * baseLh;
}

// --- Native QTextDocument builder ---

struct DocBuilder {
    QTextDocument *doc = nullptr;
    const DocBuildOptions &opts;
    const render_tokens::ProseSpec &spec;
    const render_tokens::Palette &pal;
    RenderScene *scene = nullptr;

    qreal basePx = 16.0;
    qreal baseLh = 1.85;
    QFont baseFont;
    QFont quoteFont;
    QFont codeBlockFont;
    QFont tableFont;
    QFont tableHeadFont;
    QFont propsFont;
    QFont noticeFont;
    QFont headingFonts[6];
    qreal headingPx[6]{};
    qreal headingEm[6]{};
    qreal headingLh[6]{};
    mutable QHash<quint64, QFont> fontCache;

    QFont cachedFont(render_tokens::FontRole role, qreal px, int weight) const {
        const quint64 key = (quint64(int(role)) << 32) | (quint64(qRound(px * 10.0)) << 16) | quint64(weight);
        const auto it = fontCache.constFind(key);
        if (it != fontCache.constEnd()) return *it;
        const QFont f = proseFontForRole(role, px, weight, role == render_tokens::FontRole::Mono ? 0.0 : opts.letterSpacing);
        fontCache.insert(key, f);
        return f;
    }

    QTextCursor cur;
    bool atFreshBlock = true;
    bool hasEmitted = false;
    qreal pendingAfter = 0.0;
    qreal pendingBefore = 0.0;
    QTextFrame *lastFrame = nullptr; // Qt ignores nextBlock.topMargin after a child frame/table

    struct Context {
        qreal baseLeft = 0.0;
        render_tokens::FontRole fontRole = render_tokens::FontRole::Sans;
        render_roles::ColorRole textColorRole = render_roles::ColorRole::Default;
        int listDepth = 0;
        bool inList = false;
        bool listTight = true;
        bool inDoneTask = false;
        Qt::Alignment align = Qt::AlignLeft;
    };

    struct InlineStyle {
        render_tokens::FontRole fontRole = render_tokens::FontRole::Sans;
        qreal emFactor = 1.0; // relative to basePx
        int weight = QFont::Normal;
        bool italic = false;
        bool strike = false;
        render_roles::ColorRole colorRole = render_roles::ColorRole::Default;
        QString anchorHref;
        QString anchorTitle;
        bool isLink = false;
        bool linkMissing = false;
        bool inheritBodyFont = true; // true for default sans 1.0em weight 400 (fast setDefaultFont scaling)
    };

    DocBuilder(QTextDocument *d, const DocBuildOptions &o, RenderScene *s)
        : doc(d),
          opts(o),
          spec(render_tokens::specFor(o.variant)),
          pal(o.dark ? render_tokens::kDark : render_tokens::kLight),
          scene(s),
          cur(d) {
        basePx = o.baseSizePx > 0.0 ? o.baseSizePx : spec.base.size;
        baseLh = o.lineHeightOverride > 0.0 ? o.lineHeightOverride : spec.base.lineHeight;
        baseFont = proseFontForRole(spec.base.font, basePx, QFont::Normal, o.letterSpacing);
        quoteFont = proseFontForRole(spec.blockquote.font, basePx, QFont::Normal, o.letterSpacing);
        codeBlockFont = proseFontForRole(spec.codeBlock.font, spec.codeBlock.size.px(basePx), QFont::Normal, 0.0);
        const qreal tblPx = spec.table.size.px(basePx);
        tableFont = proseFontForRole(spec.base.font, tblPx, QFont::Normal, o.letterSpacing);
        tableHeadFont = proseFontForRole(spec.base.font, tblPx, spec.table.headWeight, o.letterSpacing);
        propsFont = proseFontForRole(spec.base.font, spec.properties.size.px(basePx), QFont::Normal, o.letterSpacing);
        noticeFont = proseFontForRole(spec.base.font, spec.notice.size.px(basePx), QFont::Normal, o.letterSpacing);
        for (int i = 0; i < 6; ++i) {
            const auto &hs = spec.heading[size_t(i)];
            headingEm[i] = hs.size.set ? hs.size.px(1.0) : 1.0;
            headingPx[i] = hs.size.set ? hs.size.px(basePx) : basePx;
            headingLh[i] = hs.lineHeight > 0.0 ? hs.lineHeight : baseLh;
            const auto role = hs.font == render_tokens::FontRole::Inherit ? spec.base.font : hs.font;
            headingFonts[i] = proseFontForRole(role, headingPx[i], hs.weight ? hs.weight : QFont::Normal, o.letterSpacing);
        }
    }

    qreal consumeTopMargin(qreal ownBefore) {
        const qreal before = std::max(pendingBefore, ownBefore);
        const qreal gap = hasEmitted ? std::max(pendingAfter, before) : 0.0;
        hasEmitted = true;
        pendingAfter = 0.0;
        pendingBefore = 0.0;
        if (lastFrame) {
            if (gap > 0.0) {
                QTextFrameFormat ff = lastFrame->frameFormat();
                ff.setBottomMargin(gap);
                lastFrame->setFrameFormat(ff);
            }
            lastFrame = nullptr;
            return 0.0;
        }
        return gap;
    }

    void pushBefore(qreal b) { pendingBefore = std::max(pendingBefore, b); }
    void pushAfter(qreal a) {
        if (hasEmitted) pendingAfter = std::max(pendingAfter, a);
    }

    void collapseCurrentEmptyBlock() {
        QTextBlockFormat zero;
        zero.setTopMargin(0);
        zero.setBottomMargin(0);
        zero.setLineHeight(0.01, QTextBlockFormat::FixedHeight);
        QTextCharFormat cf;
        cf.setProperty(QTextFormat::FontPixelSize, 1);
        cur.setBlockFormat(zero);
        cur.setBlockCharFormat(cf);
        if (scene) scene->collapsedBlocks.append(cur.block().blockNumber());
        atFreshBlock = false;
    }

    QTextBlock openTextBlock(const QTextBlockFormat &bf, const QTextCharFormat &bcf) {
        if (atFreshBlock) {
            cur.setBlockFormat(bf);
            cur.setBlockCharFormat(bcf);
            atFreshBlock = false;
        } else {
            cur.insertBlock(bf, bcf);
        }
        return cur.block();
    }

    bool usesDefaultBodyFont(const InlineStyle &st) const {
        return st.inheritBodyFont && st.fontRole == spec.base.font && qFuzzyCompare(st.emFactor, 1.0);
    }

    QTextCharFormat makeCharFormat(const InlineStyle &st) const {
        QTextCharFormat cf;
        if (!usesDefaultBodyFont(st)) {
            cf.setFont(cachedFont(st.fontRole, basePx * st.emFactor, st.weight), QTextCharFormat::FontPropertiesAll);
        } else if (st.weight != QFont::Normal) {
            cf.setFontWeight(st.weight);
        }
        if (st.italic) cf.setFontItalic(true);
        if (st.strike) cf.setFontStrikeOut(true);
        // Text foreground colors are applied at paint time via QTextLayout::setFormats()
        // so theme switches never mutate the document or trigger QTextDocumentLayout relayout.
        cf.setFontUnderline(false);
        if (st.isLink && !st.anchorHref.isEmpty()) {
            cf.setAnchor(true);
            cf.setAnchorHref(st.anchorHref);
            if (!st.anchorTitle.isEmpty()) cf.setToolTip(st.anchorTitle);
        }
        return cf;
    }

    void insertStyledText(const QString &txt, const InlineStyle &st) {
        if (txt.isEmpty()) return;
        const int blkNum = cur.block().blockNumber();
        const int startRel = cur.position() - cur.block().position();
        cur.insertText(txt, makeCharFormat(st));
        if (scene) {
            if (st.colorRole != render_roles::ColorRole::Default) {
                scene->themedSpans[blkNum].append(RenderScene::ThemedSpan{startRel, int(txt.size()), st.colorRole});
            }
            if (!usesDefaultBodyFont(st)) {
                scene->scaledSpans.append(RenderScene::ScaledSpan{blkNum, startRel, int(txt.size()), st.fontRole, st.emFactor, st.weight});
            }
        }
    }

    void insertSpacer(render_roles::SpacerKind kind, qreal scale) {
        using namespace render_objects;
        QTextCharFormat cf;
        cf.setObjectType(kSpacer);
        cf.setProperty(kPropVariant, int(opts.variant));
        cf.setProperty(kPropSpacerKind, int(kind));
        cf.setProperty(kPropSpacerScale, scale);
        const int pos = cur.position();
        cur.insertText(QString(QChar::ObjectReplacementCharacter), cf);
        if (scene) scene->objectPlainText.insert(pos, QString());
    }

    void insertDueChip(const ast::Inline &due, bool inDoneTask) {
        using namespace render_objects;
        render_roles::DueState state = render_roles::DueState::Normal;
        switch (due.dueKind) {
        case ast::DueKind::Date: {
            if (inDoneTask) {
                state = render_roles::DueState::Done;
            } else {
                const QDate d = QDate::fromString(due.date, Qt::ISODate);
                if (d.isValid() && d < opts.today) state = render_roles::DueState::Over;
                else if (d.isValid() && d == opts.today) state = render_roles::DueState::Today;
            }
            break;
        }
        case ast::DueKind::Repeat:
            state = render_roles::DueState::Repeat;
            break;
        case ast::DueKind::Done:
            state = render_roles::DueState::Done;
            break;
        }
        const QString label = formatDueText(due, opts.today, opts.zh);
        QTextCharFormat cf;
        cf.setObjectType(kDueChip);
        cf.setProperty(kPropVariant, int(opts.variant));
        cf.setProperty(kPropText, label);
        cf.setProperty(kPropDueState, int(state));
        cf.setVerticalAlignment(QTextCharFormat::AlignBaseline);
        const int pos = cur.position();
        cur.insertText(QString(QChar::ObjectReplacementCharacter), cf);
        if (scene) scene->objectPlainText.insert(pos, label);
    }

    void insertFileCard(const QString &resId, const QString &icon, const QString &label, const QString &title) {
        using namespace render_objects;
        QString text = label;
        if (text.isEmpty() && opts.render.resourceName) text = opts.render.resourceName(resId);
        if (text.isEmpty()) text = QStringLiteral("file");
        QTextCharFormat cf;
        cf.setObjectType(kFileCard);
        cf.setProperty(kPropVariant, int(opts.variant));
        cf.setProperty(kPropIcon, icon);
        cf.setProperty(kPropText, text);
        cf.setVerticalAlignment(QTextCharFormat::AlignMiddle);
        cf.setAnchor(true);
        cf.setAnchorHref(QStringLiteral("ivy://res/") + resId);
        if (!title.isEmpty()) cf.setToolTip(title);
        const int pos = cur.position();
        cur.insertText(QString(QChar::ObjectReplacementCharacter), cf);
        if (scene) scene->objectPlainText.insert(pos, icon + u' ' + text);
    }

    QSize computeImageBox(const QString &key, qreal availWidth) const {
        const int maxW = std::max(64, int(std::floor(availWidth)));
        const qreal vh = opts.viewportHeight > 0 ? qreal(opts.viewportHeight) : 800.0;
        const int maxH = std::max(120, int(std::floor(spec.image.maxHeight.px(basePx, vh))));
        if (opts.imageNaturalSize) {
            const QSize nat = opts.imageNaturalSize(key);
            if (nat.isValid() && !nat.isEmpty()) return scaledImageSize(nat, maxW, maxH);
        }
        const int phH = std::max(60, int(std::round(spec.image.placeholderHeight.px(basePx))));
        return QSize(maxW, phH);
    }

    bool isImageRenderedAsImage(const ast::Inline &img, QString *keyOut = nullptr) const {
        if (!img.res.isEmpty()) {
            const QString kind = opts.render.resourceKind ? opts.render.resourceKind(img.res) : QString();
            if (kind == QLatin1String("file") || kind == QLatin1String("video") || kind == QLatin1String("audio")) return false;
            if (keyOut) *keyOut = img.res;
            return true;
        }
        if (img.src.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
            if (keyOut) *keyOut = img.src;
            return true;
        }
        return false;
    }

    void insertImageInline(const ast::Inline &img, const InlineStyle &st, qreal availWidth) {
        if (!img.res.isEmpty()) {
            const QString kind = opts.render.resourceKind ? opts.render.resourceKind(img.res) : QString();
            if (kind == QLatin1String("file") || kind == QLatin1String("video") || kind == QLatin1String("audio")) {
                const QString icon = kind == QLatin1String("video") ? QStringLiteral("🎬")
                                     : kind == QLatin1String("audio") ? QStringLiteral("🎵")
                                                                      : QStringLiteral("📎");
                insertFileCard(img.res, icon, img.alt, img.title);
                return;
            }
            const QSize box = computeImageBox(img.res, availWidth);
            QTextImageFormat imf;
            imf.setName(QStringLiteral("ivy://res/") + img.res);
            imf.setWidth(box.width());
            imf.setHeight(box.height());
            if (!img.title.isEmpty()) imf.setToolTip(img.title);
            const int pos = cur.position();
            cur.insertImage(imf);
            if (scene) {
                scene->imageSizes.insert(img.res, box);
                scene->objectPlainText.insert(pos, img.alt);
            }
            return;
        }
        if (img.src.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
            const QSize box = computeImageBox(img.src, availWidth);
            QTextImageFormat imf;
            imf.setName(img.src);
            imf.setWidth(box.width());
            imf.setHeight(box.height());
            if (!img.title.isEmpty()) imf.setToolTip(img.title);
            const int pos = cur.position();
            cur.insertImage(imf);
            if (scene) {
                scene->imageSizes.insert(img.src, box);
                scene->objectPlainText.insert(pos, img.alt);
            }
            return;
        }
        if (isSafeExternalUrl(img.src)) {
            InlineStyle lst = st;
            lst.colorRole = render_roles::ColorRole::Link;
            lst.isLink = true;
            lst.anchorHref = img.src;
            lst.anchorTitle = img.title;
            const QString label = img.alt.isEmpty() ? img.src : img.alt;
            const int startRel = cur.position() - cur.block().position();
            insertStyledText(label, lst);
            if (scene) {
                scene->linkUnderlines[cur.block().blockNumber()].append(RenderScene::LinkUnderline{
                    startRel, int(label.size()), img.src, false,
                });
            }
            return;
        }
        if (!img.alt.isEmpty()) insertStyledText(img.alt, st);
    }

    void emitInlines(const QList<ast::Inline> &nodes, const InlineStyle &st, bool inDoneTask, qreal availWidth) {
        for (const ast::Inline &n : nodes) {
            switch (n.type) {
            case ast::Inline::Type::Text: {
                QString txt = n.text;
                txt.replace(u'\n', u' '); // soft break drawn as space (spec §2.4 rule 2)
                if (!txt.isEmpty()) insertStyledText(txt, st);
                break;
            }
            case ast::Inline::Type::Strong: {
                InlineStyle sub = st;
                sub.weight = spec.strong.weight;
                emitInlines(n.children, sub, inDoneTask, availWidth);
                break;
            }
            case ast::Inline::Type::Em: {
                InlineStyle sub = st;
                sub.italic = true;
                emitInlines(n.children, sub, inDoneTask, availWidth);
                break;
            }
            case ast::Inline::Type::Del: {
                InlineStyle sub = st;
                sub.strike = true;
                emitInlines(n.children, sub, inDoneTask, availWidth);
                break;
            }
            case ast::Inline::Type::Code: {
                const auto &IC = spec.inlineCode;
                InlineStyle sub = st;
                sub.fontRole = IC.font;
                sub.emFactor = st.emFactor * IC.size.px(1.0);
                sub.inheritBodyFont = false;
                const int blockStart = cur.block().position();
                const int startRel = cur.position() - blockStart;
                insertSpacer(render_roles::SpacerKind::InlineCode, st.emFactor);
                insertStyledText(n.text, sub);
                insertSpacer(render_roles::SpacerKind::InlineCode, st.emFactor);
                const int endRel = cur.position() - blockStart;
                if (scene) {
                    scene->inlinePills[cur.block().blockNumber()].append(RenderScene::InlinePill{
                        startRel, endRel - startRel, true,
                    });
                }
                break;
            }
            case ast::Inline::Type::Mark: {
                const int blockStart = cur.block().position();
                const int startRel = cur.position() - blockStart;
                insertSpacer(render_roles::SpacerKind::Mark, st.emFactor);
                insertStyledText(n.text, st);
                insertSpacer(render_roles::SpacerKind::Mark, st.emFactor);
                const int endRel = cur.position() - blockStart;
                if (scene) {
                    scene->inlinePills[cur.block().blockNumber()].append(RenderScene::InlinePill{
                        startRel, endRel - startRel, false,
                    });
                }
                break;
            }
            case ast::Inline::Type::Break:
                insertStyledText(QString(QChar::LineSeparator), st);
                break;
            case ast::Inline::Type::Html: {
                if (isBrTag(n.text)) {
                    insertStyledText(QString(QChar::LineSeparator), st);
                } else {
                    InlineStyle sub = st;
                    sub.colorRole = render_roles::ColorRole::Muted;
                    insertStyledText(n.text, sub);
                }
                break;
            }
            case ast::Inline::Type::Link: {
                if (n.linkKind == ast::LinkKind::Unsafe) {
                    // Spec §2.3: unsafe scheme drawn as plain body text, not clickable.
                    emitInlines(n.children, st, inDoneTask, availWidth);
                    break;
                }
                if (n.linkKind == ast::LinkKind::Res) {
                    insertFileCard(n.id, QStringLiteral("📎"), ast::plainText(n.children), n.title);
                    break;
                }
                InlineStyle sub = st;
                sub.colorRole = render_roles::ColorRole::Link;
                sub.isLink = true;
                sub.anchorHref = n.href;
                sub.anchorTitle = n.title;
                const int blockStart = cur.block().position();
                const int startRel = cur.position() - blockStart;
                emitInlines(n.children, sub, inDoneTask, availWidth);
                const int endRel = cur.position() - blockStart;
                if (scene && endRel > startRel) {
                    scene->linkUnderlines[cur.block().blockNumber()].append(RenderScene::LinkUnderline{
                        startRel, endRel - startRel, n.href, false,
                    });
                }
                break;
            }
            case ast::Inline::Type::Wiki: {
                const QString label = n.alias.isEmpty() ? n.target : n.alias;
                const bool exists = !opts.render.resolveTitle || !opts.render.resolveTitle(n.target).isEmpty();
                const QString href = QStringLiteral("ivy-wiki:") + QString::fromLatin1(QUrl::toPercentEncoding(wikiTargetHref(n)));
                InlineStyle sub = st;
                sub.colorRole = exists ? render_roles::ColorRole::Link : render_roles::ColorRole::WikiMissing;
                sub.isLink = true;
                sub.linkMissing = !exists;
                sub.anchorHref = href;
                const int blockStart = cur.block().position();
                const int startRel = cur.position() - blockStart;
                insertStyledText(label, sub);
                const int endRel = cur.position() - blockStart;
                if (scene && endRel > startRel) {
                    scene->linkUnderlines[cur.block().blockNumber()].append(RenderScene::LinkUnderline{
                        startRel, endRel - startRel, href, !exists,
                    });
                }
                break;
            }
            case ast::Inline::Type::Image:
                insertImageInline(n, st, availWidth);
                break;
            case ast::Inline::Type::Due:
                insertDueChip(n, inDoneTask);
                break;
            }
        }
    }

    struct Range {
        int first = -1;
        int last = -1;
    };

    void recordRange(Range &r, int blockNum) {
        if (r.first < 0) r.first = blockNum;
        r.last = std::max(r.last, blockNum);
    }

    bool paragraphHasImage(const QList<ast::Inline> &nodes) const {
        for (const ast::Inline &n : nodes) {
            if (n.type == ast::Inline::Type::Image && isImageRenderedAsImage(n)) return true;
        }
        return false;
    }

    void emitHeading(const ast::Block &b, const Context &ctx, Range *range, const RenderScene::ListMarker *marker) {
        const int idx = std::clamp(b.level, 1, 6) - 1;
        const auto &hs = spec.heading[size_t(idx)];
        const qreal px = headingPx[idx];
        const qreal lh = headingLh[idx];
        QTextBlockFormat bf;
        bf.setHeadingLevel(b.level);
        bf.setTopMargin(consumeTopMargin(hs.before.px(px)));
        bf.setBottomMargin(0);
        bf.setLeftMargin(ctx.baseLeft);
        bf.setAlignment(ctx.align);
        bf.setLineHeight(px * lh, QTextBlockFormat::MinimumHeight);

        QTextCharFormat bcf;
        bcf.setFont(headingFonts[idx], QTextCharFormat::FontPropertiesAll);
        const QTextBlock blk = openTextBlock(bf, bcf);
        if (range) recordRange(*range, blk.blockNumber());
        if (scene) {
            const auto kind = render_roles::BlockScaleKind(int(render_roles::BlockScaleKind::Heading1) + idx);
            scene->sizedBlocks.append(RenderScene::SizedBlock{blk.blockNumber(), kind, ctx.baseLeft, false});
            if (marker) {
                RenderScene::ListMarker m = *marker;
                m.blockNumber = blk.blockNumber();
                scene->listMarkers.insert(blk.blockNumber(), m);
            }
        }

        InlineStyle st;
        st.fontRole = hs.font == render_tokens::FontRole::Inherit ? ctx.fontRole : hs.font;
        st.emFactor = headingEm[idx];
        st.weight = hs.weight ? hs.weight : QFont::Normal;
        st.colorRole = ctx.textColorRole;
        st.inheritBodyFont = false;
        const int startPos = cur.position();
        emitInlines(b.inlines, st, false, std::max<qreal>(80.0, opts.columnWidth - ctx.baseLeft));
        if (!b.slug.isEmpty()) {
            if (scene) scene->headingAnchors.insert(b.slug, blk.blockNumber());
            if (cur.position() > startPos) {
                QTextCursor ac(doc);
                ac.setPosition(startPos);
                ac.setPosition(startPos + 1, QTextCursor::KeepAnchor);
                QTextCharFormat af;
                af.setAnchor(true);
                af.setAnchorNames({b.slug});
                ac.mergeCharFormat(af);
            }
        }
        pushAfter(hs.after.px(px));
    }

    void emitParagraph(const ast::Block &b, const Context &ctx, Range *range,
                       const RenderScene::ListMarker *marker, const RenderScene::TaskBox *taskBox) {
        const qreal paraBefore = ctx.inList ? (ctx.listTight ? 0.0 : spec.list.itemGap.px(basePx)) : spec.paragraph.before.px(basePx);
        const qreal paraAfter = ctx.inList ? (ctx.listTight ? 0.0 : spec.list.itemGap.px(basePx)) : spec.paragraph.after.px(basePx);
        const qreal availW = std::max<qreal>(80.0, opts.columnWidth - ctx.baseLeft);

        auto emitTextSegment = [&](const QList<ast::Inline> &inlines,
                                   const RenderScene::ListMarker *lm, const RenderScene::TaskBox *tb) {
            QTextBlockFormat bf;
            bf.setTopMargin(consumeTopMargin(paraBefore));
            bf.setBottomMargin(0);
            bf.setLeftMargin(ctx.baseLeft);
            bf.setAlignment(ctx.align);
            bf.setLineHeight(basePx * baseLh, QTextBlockFormat::MinimumHeight);

            QTextCharFormat bcf;
            if (ctx.fontRole != spec.base.font) {
                bcf.setFont(ctx.fontRole == render_tokens::FontRole::Serif ? quoteFont : baseFont, QTextCharFormat::FontPropertiesAll);
            }
            const QTextBlock blk = openTextBlock(bf, bcf);
            if (range) recordRange(*range, blk.blockNumber());
            if (scene) {
                const qreal taskOrigin = tb ? tb->x : ctx.baseLeft;
                scene->sizedBlocks.append(RenderScene::SizedBlock{blk.blockNumber(), render_roles::BlockScaleKind::Body, taskOrigin, tb != nullptr});
                if (lm) {
                    RenderScene::ListMarker copy = *lm;
                    copy.blockNumber = blk.blockNumber();
                    scene->listMarkers.insert(blk.blockNumber(), copy);
                }
                if (tb) {
                    RenderScene::TaskBox copy = *tb;
                    copy.blockNumber = blk.blockNumber();
                    scene->taskBoxes.insert(blk.blockNumber(), copy);
                }
            }

            InlineStyle st;
            st.fontRole = ctx.fontRole;
            st.emFactor = 1.0;
            st.inheritBodyFont = (ctx.fontRole == spec.base.font);
            st.colorRole = ctx.inDoneTask ? render_roles::ColorRole::DoneTask : ctx.textColorRole;
            st.strike = ctx.inDoneTask && spec.task.doneStrike;
            emitInlines(inlines, st, ctx.inDoneTask, availW);
            pushAfter(paraAfter);
        };

        // Spec §5.8: images are block-level — each image occupies its own
        // left-aligned block with image.before / image.after margin collapse,
        // and text before or after an image gets its own line.
        if (!paragraphHasImage(b.inlines)) {
            emitTextSegment(b.inlines, marker, taskBox);
            return;
        }

        const qreal imgBefore = spec.image.before.px(basePx);
        const qreal imgAfter = spec.image.after.px(basePx);
        auto hasNonSpace = [](const QList<ast::Inline> &nodes) {
            for (const ast::Inline &n : nodes) {
                if (n.type != ast::Inline::Type::Text || !n.text.trimmed().isEmpty()) return true;
            }
            return false;
        };

        bool firstPart = true;
        QList<ast::Inline> textRun;
        auto flushTextRun = [&] {
            if (!hasNonSpace(textRun)) {
                textRun.clear();
                return;
            }
            while (!textRun.isEmpty() && textRun.front().type == ast::Inline::Type::Text) {
                QString t = textRun.front().text;
                while (!t.isEmpty() && t.front().isSpace()) t.remove(0, 1);
                if (t.isEmpty()) textRun.removeFirst();
                else {
                    textRun.front().text = t;
                    break;
                }
            }
            while (!textRun.isEmpty() && textRun.back().type == ast::Inline::Type::Text) {
                QString t = textRun.back().text;
                while (!t.isEmpty() && t.back().isSpace()) t.chop(1);
                if (t.isEmpty()) textRun.removeLast();
                else {
                    textRun.back().text = t;
                    break;
                }
            }
            if (!textRun.isEmpty()) {
                emitTextSegment(textRun, firstPart ? marker : nullptr, firstPart ? taskBox : nullptr);
                firstPart = false;
            }
            textRun.clear();
        };

        InlineStyle imgSt;
        imgSt.fontRole = ctx.fontRole;
        imgSt.colorRole = ctx.textColorRole;

        for (const ast::Inline &n : b.inlines) {
            if (n.type == ast::Inline::Type::Image && isImageRenderedAsImage(n)) {
                flushTextRun();
                QTextBlockFormat bf;
                bf.setTopMargin(consumeTopMargin(imgBefore));
                bf.setBottomMargin(0);
                bf.setLeftMargin(ctx.baseLeft);
                bf.setAlignment(Qt::AlignLeft);
                bf.setLineHeight(100, QTextBlockFormat::ProportionalHeight);
                QTextCharFormat bcf;
                const QTextBlock blk = openTextBlock(bf, bcf);
                if (range) recordRange(*range, blk.blockNumber());
                if (scene) {
                    if (firstPart && marker) {
                        RenderScene::ListMarker copy = *marker;
                        copy.blockNumber = blk.blockNumber();
                        scene->listMarkers.insert(blk.blockNumber(), copy);
                    }
                    if (firstPart && taskBox) {
                        RenderScene::TaskBox copy = *taskBox;
                        copy.blockNumber = blk.blockNumber();
                        scene->taskBoxes.insert(blk.blockNumber(), copy);
                    }
                }
                insertImageInline(n, imgSt, availW);
                pushAfter(imgAfter);
                firstPart = false;
            } else {
                textRun.append(n);
            }
        }
        flushTextRun();
    }

    void emitRule(const Context &ctx, Range *range) {
        const auto &R = spec.rule;
        const qreal h = std::max(1.0, R.height.px(basePx));
        QTextBlockFormat bf;
        bf.setTopMargin(consumeTopMargin(R.before.px(basePx)));
        bf.setBottomMargin(0);
        bf.setLeftMargin(ctx.baseLeft);
        bf.setLineHeight(h, QTextBlockFormat::FixedHeight);
        QTextCharFormat bcf;
        bcf.setProperty(QTextFormat::FontPixelSize, 1);
        const QTextBlock blk = openTextBlock(bf, bcf);
        if (range) recordRange(*range, blk.blockNumber());
        if (scene) scene->rules.insert(blk.blockNumber(), RenderScene::RuleLine{blk.blockNumber(), h, R.color});
        pushAfter(R.after.px(basePx));
    }

    void emitNotice(const QString &text, const Context &ctx, Range *range, qreal beforeMargin, qreal afterMargin) {
        const qreal px = spec.notice.size.px(basePx);
        QTextBlockFormat bf;
        bf.setTopMargin(consumeTopMargin(beforeMargin));
        bf.setBottomMargin(0);
        bf.setLeftMargin(ctx.baseLeft);
        bf.setLineHeight(px * baseLh, QTextBlockFormat::MinimumHeight);
        QTextCharFormat bcf;
        bcf.setFont(noticeFont, QTextCharFormat::FontPropertiesAll);
        const QTextBlock blk = openTextBlock(bf, bcf);
        if (range) recordRange(*range, blk.blockNumber());
        if (scene) scene->sizedBlocks.append(RenderScene::SizedBlock{blk.blockNumber(), render_roles::BlockScaleKind::Notice, ctx.baseLeft, false});
        InlineStyle st;
        st.fontRole = spec.base.font;
        st.emFactor = spec.notice.size.px(1.0);
        st.colorRole = render_roles::ColorRole::Notice;
        st.inheritBodyFont = false;
        insertStyledText(text, st);
        pushAfter(afterMargin);
    }

    void emitCodeBlock(const ast::Block &b, const Context &ctx, Range *range) {
        if (b.lang.compare(QLatin1String("ivy-query"), Qt::CaseInsensitive) == 0) {
            const QString msg = opts.zh ? QStringLiteral("笔记查询：在常青笔记中查看结果。")
                                        : QStringLiteral("Note query: open it in ivyNote to see its results.");
            emitNotice(msg, ctx, range, spec.paragraph.before.px(basePx), spec.paragraph.after.px(basePx));
            return;
        }
        const auto &CB = spec.codeBlock;
        const qreal codePx = CB.size.px(basePx); // fixed 13px per spec §5.5
        const qreal padX = CB.padX.px(codePx);
        const qreal padY = CB.padY.px(codePx);
        const qreal topGap = consumeTopMargin(CB.before.px(codePx));

        if (atFreshBlock) collapseCurrentEmptyBlock();
        QTextFrameFormat ff;
        ff.setTopMargin(topGap);
        ff.setBottomMargin(0);
        ff.setLeftMargin(ctx.baseLeft);
        ff.setRightMargin(0);
        ff.setPadding(padY);
        ff.setBorder(0);
        ff.setBackground(Qt::NoBrush);
        QTextFrame *frame = cur.insertFrame(ff);
        const int frameFirstBlock = cur.block().blockNumber();

        const qreal extraSide = std::max(0.0, padX - padY);
        const QStringList lines = b.text.split(u'\n');
        const bool highlight = opts.render.syntaxHighlight && !b.lang.isEmpty() &&
                               b.lang.compare(QLatin1String("mermaid"), Qt::CaseInsensitive) != 0;
        const QString normLang = highlight ? code::fenceLanguage(QStringLiteral("```") + b.lang) : QString();

        QTextBlockFormat lineBf;
        lineBf.setTopMargin(0);
        lineBf.setBottomMargin(0);
        lineBf.setLeftMargin(extraSide);
        lineBf.setRightMargin(extraSide);
        lineBf.setLineHeight(codePx * CB.lineHeight, QTextBlockFormat::MinimumHeight);

        QTextCharFormat baseCf;
        baseCf.setFont(codeBlockFont, QTextCharFormat::FontPropertiesAll);

        for (qsizetype i = 0; i < lines.size(); ++i) {
            if (i == 0) {
                cur.setBlockFormat(lineBf);
                cur.setBlockCharFormat(baseCf);
            } else {
                cur.insertBlock(lineBf, baseCf);
            }
            const int blkNum = cur.block().blockNumber();
            if (range) recordRange(*range, blkNum);
            const QString &line = lines[i];
            if (line.isEmpty()) continue;
            if (!highlight) {
                cur.insertText(line, baseCf);
            } else {
                const QList<code::Span> spans = code::tokenize(line, normLang);
                int pos = 0;
                for (const code::Span &sp : spans) {
                    if (sp.start > pos) cur.insertText(line.mid(pos, sp.start - pos), baseCf);
                    const auto role = syntaxColorRole(sp.token);
                    QTextCharFormat tc = baseCf;
                    if (sp.token == code::Comment) tc.setFontItalic(true);
                    const int rel = cur.position() - cur.block().position();
                    cur.insertText(line.mid(sp.start, sp.length), tc);
                    if (scene && role != render_roles::ColorRole::Default)
                        scene->themedSpans[blkNum].append(RenderScene::ThemedSpan{rel, sp.length, role});
                    pos = sp.start + sp.length;
                }
                if (pos < line.size()) cur.insertText(line.mid(pos), baseCf);
            }
        }

        const int frameLastBlock = cur.block().blockNumber();
        if (scene) {
            scene->frameCards.append(RenderScene::FrameCard{
                frame, frameFirstBlock, frameLastBlock, CB.radius.px(codePx), CB.background,
            });
        }
        cur.setPosition(frame->lastPosition() + 1);
        atFreshBlock = true;
        lastFrame = frame;
        pushAfter(CB.after.px(codePx));
    }

    void emitTable(const ast::Block &b, const Context &ctx, Range *range) {
        const int cols = std::max<int>(int(b.head.size()), int(b.align.size()));
        if (cols <= 0) return;
        const auto &TB = spec.table;
        const qreal tblPx = TB.size.px(basePx);
        const qreal padX = TB.padX.px(tblPx);
        const qreal padY = TB.padY.px(tblPx);
        const qreal topGap = consumeTopMargin(TB.before.px(tblPx));

        if (atFreshBlock) collapseCurrentEmptyBlock();
        QTextTableFormat tf;
        tf.setTopMargin(topGap);
        tf.setBottomMargin(0);
        tf.setLeftMargin(ctx.baseLeft);
        tf.setRightMargin(0);
        tf.setBorderCollapse(true);
        tf.setBorder(TB.border.px(tblPx));
        tf.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
        // Reserve border geometry via transparent brush; actual border and header
        // background are painted in MarkdownView::paintUnderText so theme switches
        // never mutate QTextTable formats.
        tf.setBorderBrush(Qt::transparent);
        tf.setCellSpacing(0);
        tf.setCellPadding(padY);
        tf.setAlignment(Qt::AlignLeft);

        const int totalRows = 1 + int(b.rows.size());
        QTextTable *tbl = cur.insertTable(totalRows, cols, tf);
        const qreal extraSidePad = std::max(0.0, padX - padY);
        const qreal cellAvail = std::max<qreal>(40.0, (opts.columnWidth - ctx.baseLeft) / cols - 2.0 * padX);
        int tblFirstBlock = -1, tblLastBlock = -1;

        auto cellAlignment = [&](int col) -> Qt::Alignment {
            if (col < 0 || col >= b.align.size()) return Qt::AlignLeft;
            switch (b.align[col]) {
            case ast::Align::Center: return Qt::AlignHCenter;
            case ast::Align::Right: return Qt::AlignRight;
            case ast::Align::Left:
            case ast::Align::None: return Qt::AlignLeft;
            }
            return Qt::AlignLeft;
        };

        auto populateCell = [&](int r, int c, const QList<ast::Inline> &inlines, bool isHead) {
            QTextTableCell cell = tbl->cellAt(r, c);
            QTextTableCellFormat cf = cell.format().toTableCellFormat();
            cf.setVerticalAlignment(QTextCharFormat::AlignTop);
            cell.setFormat(cf);

            cur = cell.firstCursorPosition();
            QTextBlockFormat bf;
            bf.setTopMargin(0);
            bf.setBottomMargin(0);
            bf.setLeftMargin(extraSidePad);
            bf.setRightMargin(extraSidePad);
            bf.setAlignment(cellAlignment(c));
            bf.setLineHeight(tblPx * TB.lineHeight, QTextBlockFormat::MinimumHeight);
            QTextCharFormat bcf;
            bcf.setFont(isHead ? tableHeadFont : tableFont, QTextCharFormat::FontPropertiesAll);
            cur.setBlockFormat(bf);
            cur.setBlockCharFormat(bcf);
            const int blkNum = cur.block().blockNumber();
            if (tblFirstBlock < 0) tblFirstBlock = blkNum;
            tblLastBlock = std::max(tblLastBlock, blkNum);
            if (range) recordRange(*range, blkNum);
            if (scene) scene->sizedBlocks.append(RenderScene::SizedBlock{blkNum, render_roles::BlockScaleKind::TableCell, 0.0, false});

            InlineStyle st;
            st.fontRole = spec.base.font;
            st.emFactor = TB.size.px(1.0);
            st.weight = isHead ? TB.headWeight : QFont::Normal;
            st.colorRole = isHead ? render_roles::ColorRole::TableHead : render_roles::ColorRole::Default;
            st.inheritBodyFont = false;
            emitInlines(inlines, st, false, cellAvail);
        };

        for (int c = 0; c < cols; ++c)
            populateCell(0, c, c < b.head.size() ? b.head[c] : QList<ast::Inline>{}, true);
        for (int r = 0; r < b.rows.size(); ++r) {
            for (int c = 0; c < cols; ++c)
                populateCell(r + 1, c, c < b.rows[r].size() ? b.rows[r][c] : QList<ast::Inline>{}, false);
        }

        if (scene && tblFirstBlock >= 0) {
            scene->tables.append(RenderScene::ThemedTable{tbl, tblFirstBlock, tblLastBlock, totalRows, cols, TB.border.px(tblPx), true});
        }
        cur.setPosition(tbl->lastPosition() + 1);
        atFreshBlock = true;
        lastFrame = tbl;
        pushAfter(TB.after.px(tblPx));
    }

    void emitProperties(const QList<ast::Property> &props) {
        if (props.isEmpty()) return;
        const auto &PR = spec.properties;
        const qreal px = PR.size.px(basePx);
        const qreal padX = PR.padX.px(px);
        const qreal padY = PR.padY.px(px);
        const qreal rowGap = PR.rowGap.px(px);
        const qreal keyGap = PR.keyGap.px(px);
        const qreal keyMinW = PR.keyMinWidth.px(px);
        const QFontMetricsF fm(propsFont);
        qreal maxKeyW = keyMinW;
        for (const auto &p : props) maxKeyW = std::max(maxKeyW, std::ceil(fm.horizontalAdvance(p.key)));
        const qreal extraSide = std::max(0.0, padX - padY);
        const qreal col0W = extraSide + maxKeyW + keyGap;

        const qreal topGap = consumeTopMargin(PR.before.px(px));
        if (atFreshBlock) collapseCurrentEmptyBlock();
        QTextFrameFormat ff;
        ff.setTopMargin(topGap);
        ff.setBottomMargin(0);
        ff.setLeftMargin(0);
        ff.setRightMargin(0);
        ff.setPadding(padY);
        ff.setBorder(0);
        ff.setBackground(Qt::NoBrush);
        QTextFrame *outer = cur.insertFrame(ff);
        const int propsFirstBlock = cur.block().blockNumber();
        collapseCurrentEmptyBlock();

        QTextTableFormat tf;
        tf.setTopMargin(0);
        tf.setBottomMargin(0);
        tf.setLeftMargin(0);
        tf.setRightMargin(0);
        tf.setPadding(0);
        tf.setBorder(0);
        tf.setCellSpacing(0);
        tf.setCellPadding(0);
        tf.setWidth(QTextLength(QTextLength::PercentageLength, 100));
        tf.setColumnWidthConstraints({
            QTextLength(QTextLength::FixedLength, col0W),
            QTextLength(QTextLength::VariableLength, 0),
        });
        QTextTable *tbl = cur.insertTable(int(props.size()), 2, tf);
        const qreal lh = px * baseLh;

        for (int r = 0; r < props.size(); ++r) {
            for (int c = 0; c < 2; ++c) {
                QTextTableCell cell = tbl->cellAt(r, c);
                cur = cell.firstCursorPosition();
                QTextBlockFormat bf;
                bf.setTopMargin(r == 0 ? 0.0 : rowGap);
                bf.setBottomMargin(0.0);
                bf.setLeftMargin(c == 0 ? extraSide : 0.0);
                bf.setRightMargin(c == 0 ? keyGap : extraSide);
                bf.setLineHeight(lh, QTextBlockFormat::MinimumHeight);
                QTextCharFormat bcf;
                bcf.setFont(propsFont, QTextCharFormat::FontPropertiesAll);
                cur.setBlockFormat(bf);
                cur.setBlockCharFormat(bcf);
                const int blkNum = cur.block().blockNumber();
                if (scene) scene->sizedBlocks.append(RenderScene::SizedBlock{blkNum, render_roles::BlockScaleKind::PropsCell, 0.0, false});

                InlineStyle st;
                st.fontRole = spec.base.font;
                st.emFactor = PR.size.px(1.0);
                st.colorRole = c == 0 ? render_roles::ColorRole::PropsKey : render_roles::ColorRole::Default;
                st.inheritBodyFont = false;
                insertStyledText(c == 0 ? props[r].key : props[r].value, st);
            }
        }

        cur.setPosition(tbl->lastPosition() + 1);
        const int propsLastBlock = cur.block().blockNumber();
        collapseCurrentEmptyBlock();
        if (scene) {
            scene->frameCards.append(RenderScene::FrameCard{
                outer, propsFirstBlock, propsLastBlock, PR.radius.px(px), PR.background,
            });
        }

        cur.setPosition(outer->lastPosition() + 1);
        atFreshBlock = true;
        lastFrame = outer;
        pushAfter(PR.after.px(px));
    }

    void emitBlockquote(const ast::Block &b, const Context &ctx, Range *parentRange) {
        const auto &Q = spec.blockquote;
        pushBefore(Q.before.px(basePx));
        const qreal barX = ctx.baseLeft;
        Context sub = ctx;
        sub.baseLeft = ctx.baseLeft + Q.padLeft.px(basePx);
        sub.fontRole = Q.font;
        sub.textColorRole = render_roles::ColorRole::Ink2;
        sub.inList = false;

        Range qr;
        for (const ast::Block &child : b.children) emitBlock(child, sub, &qr, nullptr, nullptr);
        if (qr.first >= 0) {
            if (parentRange) {
                recordRange(*parentRange, qr.first);
                recordRange(*parentRange, qr.last);
            }
            if (scene) {
                scene->quotes.append(RenderScene::QuoteBar{
                    qr.first, qr.last, barX, Q.bar.px(basePx), Q.barColor,
                });
            }
        }
        pushAfter(Q.after.px(basePx));
    }

    void emitList(const ast::Block &b, const Context &ctx, Range *parentRange) {
        const auto &L = spec.list;
        const auto &T = spec.task;
        const bool nested = ctx.listDepth > 0;
        pushBefore(nested ? L.nestedBefore.px(basePx) : L.before.px(basePx));

        const qreal listIndent = L.indent.px(basePx);
        const qreal itemGap = L.itemGap.px(basePx);

        for (int i = 0; i < b.items.size(); ++i) {
            const ast::Item &it = b.items[i];
            pushBefore(itemGap);
            if (it.isTask) {
                const qreal boxSize = T.box.px(basePx);
                const qreal taskGap = T.gap.px(basePx);
                const qreal boxX = ctx.baseLeft;
                const qreal textLeft = boxX + boxSize + taskGap;

                RenderScene::TaskBox tb;
                tb.taskIndex = it.taskIndex;
                tb.checked = it.checked;
                tb.interactive = opts.render.interactiveTasks;
                tb.x = boxX;

                bool boxPlaced = false;
                for (const ast::Block &child : it.children) {
                    Context sub = ctx;
                    sub.baseLeft = textLeft;
                    sub.listDepth = ctx.listDepth + 1;
                    sub.inList = true;
                    sub.listTight = b.tight;
                    sub.inDoneTask = it.checked && child.type != ast::Block::Type::List;
                    const RenderScene::TaskBox *passBox = (!boxPlaced && child.type == ast::Block::Type::Paragraph) ? &tb : nullptr;
                    if (passBox) boxPlaced = true;
                    emitBlock(child, sub, parentRange, nullptr, passBox);
                }
                if (!boxPlaced) {
                    ast::Block emptyP{.type = ast::Block::Type::Paragraph};
                    Context sub = ctx;
                    sub.baseLeft = textLeft;
                    sub.listDepth = ctx.listDepth + 1;
                    sub.inList = true;
                    sub.listTight = b.tight;
                    sub.inDoneTask = it.checked;
                    emitParagraph(emptyP, sub, parentRange, nullptr, &tb);
                }
            } else {
                // Custom-drawn markers (unordered dots centered on first-line x-height,
                // ordered decimals baseline-aligned) avoid QTextList vertical-offset
                // quirks, eliminate QTextList object overhead, and recolor in place.
                RenderScene::ListMarker lm;
                lm.x = b.ordered ? (ctx.baseLeft + listIndent - 7.0) : (ctx.baseLeft + listIndent - 13.0);
                lm.depth = ctx.listDepth;
                if (b.ordered) lm.orderedText = QString::number(b.start + i) + u'.';
                lm.color = L.marker;
                bool markerPlaced = false;
                for (const ast::Block &child : it.children) {
                    Context sub = ctx;
                    sub.baseLeft = ctx.baseLeft + listIndent;
                    sub.listDepth = ctx.listDepth + 1;
                    sub.inList = true;
                    sub.listTight = b.tight;
                    sub.inDoneTask = false;
                    const bool canMark = !markerPlaced && (child.type == ast::Block::Type::Paragraph || child.type == ast::Block::Type::Heading);
                    emitBlock(child, sub, parentRange, canMark ? &lm : nullptr, nullptr);
                    if (canMark) markerPlaced = true;
                }
            }
            pushAfter(itemGap);
        }
        pushAfter(nested ? L.nestedAfter.px(basePx) : L.after.px(basePx));
    }

    void emitHtmlBlock(const ast::Block &b, const Context &ctx, Range *range) {
        QTextBlockFormat bf;
        bf.setTopMargin(consumeTopMargin(spec.paragraph.before.px(basePx)));
        bf.setBottomMargin(0);
        bf.setLeftMargin(ctx.baseLeft);
        bf.setLineHeight(basePx * baseLh, QTextBlockFormat::MinimumHeight);
        QTextCharFormat bcf;
        const QTextBlock blk = openTextBlock(bf, bcf);
        if (range) recordRange(*range, blk.blockNumber());
        if (scene) scene->sizedBlocks.append(RenderScene::SizedBlock{blk.blockNumber(), render_roles::BlockScaleKind::Body, ctx.baseLeft, false});
        QString literal = b.text;
        literal.replace(u'\n', QChar::LineSeparator);
        InlineStyle st;
        st.fontRole = spec.base.font;
        st.colorRole = render_roles::ColorRole::Muted;
        insertStyledText(literal, st);
        pushAfter(spec.paragraph.after.px(basePx));
    }

    void emitBlock(const ast::Block &b, const Context &ctx, Range *range,
                   const RenderScene::ListMarker *marker, const RenderScene::TaskBox *taskBox) {
        switch (b.type) {
        case ast::Block::Type::Heading:
            emitHeading(b, ctx, range, marker);
            break;
        case ast::Block::Type::Paragraph:
            emitParagraph(b, ctx, range, marker, taskBox);
            break;
        case ast::Block::Type::Blockquote:
            emitBlockquote(b, ctx, range);
            break;
        case ast::Block::Type::List:
            emitList(b, ctx, range);
            break;
        case ast::Block::Type::Code:
            emitCodeBlock(b, ctx, range);
            break;
        case ast::Block::Type::Table:
            emitTable(b, ctx, range);
            break;
        case ast::Block::Type::Rule:
            emitRule(ctx, range);
            break;
        case ast::Block::Type::Html:
            emitHtmlBlock(b, ctx, range);
            break;
        }
    }

    void build(const ast::Doc &astDoc) {
        doc->setUndoRedoEnabled(false);
        doc->clear();
        doc->setProperty("ivyDark", opts.dark);
        doc->setProperty("ivyBasePx", basePx);
        doc->setIndentWidth(spec.list.indent.px(basePx));
        doc->setDefaultFont(baseFont);
        QTextOption opt = doc->defaultTextOption();
        opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        doc->setDefaultTextOption(opt);
        ensureInlineObjectHandler(doc);

        cur = QTextCursor(doc);
        cur.beginEditBlock();

        Context root;
        root.baseLeft = 0.0;
        root.fontRole = spec.base.font;
        root.textColorRole = render_roles::ColorRole::Default;

        if (astDoc.locked) {
            const QString msg = opts.zh ? QStringLiteral("🔒 这篇笔记已用密码保护。")
                                        : QStringLiteral("🔒 This note is password protected.");
            emitNotice(msg, root, nullptr, 0.0, 0.0);
        } else {
            if (!opts.title.isNull()) {
                ast::Block h;
                h.type = ast::Block::Type::Heading;
                h.level = 1;
                h.slug = ast::slug(opts.title);
                h.inlines.append(ast::Inline{.type = ast::Inline::Type::Text, .text = opts.title});
                emitHeading(h, root, nullptr, nullptr);
            }
            if (opts.render.showProperties && !astDoc.properties.isEmpty()) {
                emitProperties(astDoc.properties);
            }
            for (const ast::Block &b : astDoc.children) {
                emitBlock(b, root, nullptr, nullptr, nullptr);
            }
        }

        if (atFreshBlock && hasEmitted) collapseCurrentEmptyBlock();
        if (scene) {
            std::sort(scene->quotes.begin(), scene->quotes.end(),
                      [](const RenderScene::QuoteBar &a, const RenderScene::QuoteBar &b) { return a.firstBlock < b.firstBlock; });
            std::sort(scene->frameCards.begin(), scene->frameCards.end(),
                      [](const RenderScene::FrameCard &a, const RenderScene::FrameCard &b) { return a.firstBlock < b.firstBlock; });
            std::sort(scene->tables.begin(), scene->tables.end(),
                      [](const RenderScene::ThemedTable &a, const RenderScene::ThemedTable &b) { return a.firstBlock < b.firstBlock; });
        }
        cur.endEditBlock();
    }
};

// --- Plain sanitized HTML from AST (for clipboard copy and editor helpers) ---

QString escHtml(const QString &s) { return s.toHtmlEscaped(); }

QString inlinesToHtml(const QList<ast::Inline> &nodes, const RenderOptions &opts) {
    QString out;
    for (const ast::Inline &n : nodes) {
        switch (n.type) {
        case ast::Inline::Type::Text:
            out += escHtml(n.text);
            break;
        case ast::Inline::Type::Strong:
            out += QStringLiteral("<strong>") + inlinesToHtml(n.children, opts) + QStringLiteral("</strong>");
            break;
        case ast::Inline::Type::Em:
            out += QStringLiteral("<em>") + inlinesToHtml(n.children, opts) + QStringLiteral("</em>");
            break;
        case ast::Inline::Type::Del:
            out += QStringLiteral("<del>") + inlinesToHtml(n.children, opts) + QStringLiteral("</del>");
            break;
        case ast::Inline::Type::Mark:
            out += QStringLiteral("<span class=\"mark\">") + escHtml(n.text) + QStringLiteral("</span>");
            break;
        case ast::Inline::Type::Code:
            out += QStringLiteral("<code>") + escHtml(n.text) + QStringLiteral("</code>");
            break;
        case ast::Inline::Type::Break:
            out += QStringLiteral("<br>");
            break;
        case ast::Inline::Type::Html:
            out += isBrTag(n.text) ? QStringLiteral("<br>") : escHtml(n.text);
            break;
        case ast::Inline::Type::Link: {
            const QString inner = inlinesToHtml(n.children, opts);
            if (n.linkKind == ast::LinkKind::Unsafe) {
                out += inner;
            } else if (n.linkKind == ast::LinkKind::Res) {
                out += QStringLiteral("<a href=\"ivy://res/%1\" class=\"file\">📎 %2</a>").arg(escHtml(n.id), inner);
            } else {
                out += QStringLiteral("<a href=\"%1\">%2</a>").arg(escHtml(n.href), inner);
            }
            break;
        }
        case ast::Inline::Type::Wiki: {
            const QString label = escHtml(n.alias.isEmpty() ? n.target : n.alias);
            const bool exists = !opts.resolveTitle || !opts.resolveTitle(n.target).isEmpty();
            const QString href = QStringLiteral("ivy-wiki:") + QString::fromLatin1(QUrl::toPercentEncoding(wikiTargetHref(n)));
            out += QStringLiteral("<a href=\"%1\" class=\"%2\">%3</a>").arg(href, exists ? QStringLiteral("wiki") : QStringLiteral("wiki missing"), label);
            break;
        }
        case ast::Inline::Type::Image: {
            if (!n.res.isEmpty()) {
                const QString kind = opts.resourceKind ? opts.resourceKind(n.res) : QString();
                if (kind.isEmpty() || kind == QLatin1String("image")) {
                    out += QStringLiteral("<img src=\"ivy://res/%1\" alt=\"%2\">").arg(escHtml(n.res), escHtml(n.alt));
                } else {
                    const QString icon = kind == QLatin1String("video") ? QStringLiteral("🎬")
                                         : kind == QLatin1String("audio") ? QStringLiteral("🎵")
                                                                          : QStringLiteral("📎");
                    QString name = n.alt;
                    if (name.isEmpty() && opts.resourceName) name = opts.resourceName(n.res);
                    out += QStringLiteral("<a href=\"ivy://res/%1\" class=\"file\">%2 %3</a>").arg(escHtml(n.res), icon, escHtml(name));
                }
            } else if (opts.remoteImages && n.src.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
                out += QStringLiteral("<img src=\"%1\" alt=\"%2\">").arg(escHtml(n.src), escHtml(n.alt));
            } else if (isSafeExternalUrl(n.src)) {
                out += QStringLiteral("<a href=\"%1\">🖼 %2</a>").arg(escHtml(n.src), escHtml(n.alt.isEmpty() ? n.src : n.alt));
            } else {
                out += escHtml(n.alt);
            }
            break;
        }
        case ast::Inline::Type::Due:
            out += escHtml(formatDueText(n, QDate::currentDate(), i18n::isZh()));
            break;
        }
    }
    return out;
}

QString blocksToHtml(const QList<ast::Block> &blocks, const RenderOptions &opts) {
    QString out;
    for (const ast::Block &b : blocks) {
        switch (b.type) {
        case ast::Block::Type::Heading:
            out += QStringLiteral("<h%1><a name=\"%2\"></a>%3</h%1>\n")
                       .arg(b.level)
                       .arg(escHtml(b.slug), inlinesToHtml(b.inlines, opts));
            break;
        case ast::Block::Type::Paragraph:
            out += QStringLiteral("<p>%1</p>\n").arg(inlinesToHtml(b.inlines, opts));
            break;
        case ast::Block::Type::Blockquote:
            out += QStringLiteral("<blockquote>\n%1</blockquote>\n").arg(blocksToHtml(b.children, opts));
            break;
        case ast::Block::Type::List: {
            const QString tag = b.ordered ? QStringLiteral("ol") : QStringLiteral("ul");
            const QString startAttr = (b.ordered && b.start != 1) ? QStringLiteral(" start=\"%1\"").arg(b.start) : QString();
            out += QStringLiteral("<%1%2>\n").arg(tag, startAttr);
            for (const ast::Item &it : b.items) {
                out += QStringLiteral("<li>");
                if (it.isTask) {
                    const QString box = it.checked ? QStringLiteral("☑") : QStringLiteral("☐");
                    if (opts.interactiveTasks)
                        out += QStringLiteral("<a href=\"ivy-task:%1\" class=\"task\">%2</a> ").arg(it.taskIndex).arg(box);
                    else
                        out += box + u' ';
                }
                if (b.tight && it.children.size() == 1 && it.children[0].type == ast::Block::Type::Paragraph)
                    out += inlinesToHtml(it.children[0].inlines, opts);
                else
                    out += blocksToHtml(it.children, opts);
                out += QStringLiteral("</li>\n");
            }
            out += QStringLiteral("</%1>\n").arg(tag);
            break;
        }
        case ast::Block::Type::Code:
            out += QStringLiteral("<pre><code>%1</code></pre>\n").arg(escHtml(b.text));
            break;
        case ast::Block::Type::Table: {
            out += QStringLiteral("<table>\n<thead><tr>");
            auto alignAttr = [&](int c) -> QString {
                if (c < 0 || c >= b.align.size()) return {};
                switch (b.align[c]) {
                case ast::Align::Left: return QStringLiteral(" align=\"left\"");
                case ast::Align::Center: return QStringLiteral(" align=\"center\"");
                case ast::Align::Right: return QStringLiteral(" align=\"right\"");
                case ast::Align::None: return {};
                }
                return {};
            };
            for (int c = 0; c < b.head.size(); ++c)
                out += QStringLiteral("<th%1>%2</th>").arg(alignAttr(c), inlinesToHtml(b.head[c], opts));
            out += QStringLiteral("</tr></thead>\n<tbody>\n");
            for (const auto &row : b.rows) {
                out += QStringLiteral("<tr>");
                for (int c = 0; c < row.size(); ++c)
                    out += QStringLiteral("<td%1>%2</td>").arg(alignAttr(c), inlinesToHtml(row[c], opts));
                out += QStringLiteral("</tr>\n");
            }
            out += QStringLiteral("</tbody></table>\n");
            break;
        }
        case ast::Block::Type::Rule:
            out += QStringLiteral("<hr>\n");
            break;
        case ast::Block::Type::Html:
            out += QStringLiteral("<p>%1</p>\n").arg(escHtml(b.text));
            break;
        }
    }
    return out;
}

} // namespace

QColor resolveColorRole(render_roles::ColorRole role, const render_tokens::ProseSpec &spec, bool dark) {
    const render_tokens::Palette &pal = dark ? render_tokens::kDark : render_tokens::kLight;
    using render_roles::ColorRole;
    switch (role) {
    case ColorRole::Default: return pal.ink.color();
    case ColorRole::Ink2: return spec.blockquote.color.resolve(pal);
    case ColorRole::Muted: return pal.muted.color();
    case ColorRole::Faint: return spec.list.marker.resolve(pal);
    case ColorRole::Link: return spec.link.color.resolve(pal);
    case ColorRole::WikiMissing: return spec.wikiMissing.color.resolve(pal);
    case ColorRole::DoneTask: return spec.task.doneColor.resolve(pal);
    case ColorRole::TableHead: return spec.table.headColor.resolve(pal);
    case ColorRole::Notice: return spec.notice.color.resolve(pal);
    case ColorRole::PropsKey: return spec.properties.keyColor.resolve(pal);
    case ColorRole::SynKeyword: return dark ? QColor(198, 160, 246) : QColor(138, 63, 168);
    case ColorRole::SynType: return dark ? QColor(130, 190, 236) : QColor(30, 100, 168);
    case ColorRole::SynString: return dark ? QColor(152, 204, 150) : QColor(36, 122, 66);
    case ColorRole::SynNumber: return dark ? QColor(232, 180, 120) : QColor(176, 92, 20);
    case ColorRole::SynComment: return dark ? QColor(118, 125, 133) : QColor(140, 147, 154);
    case ColorRole::SynFunction: return dark ? QColor(122, 206, 214) : QColor(22, 110, 128);
    }
    return pal.ink.color();
}

void ensureInlineObjectHandler(QTextDocument *doc) {
    if (!doc || !doc->documentLayout()) return;
    if (doc->documentLayout()->handlerForObject(render_objects::kDueChip)) return;
    auto *handler = new InlineObjectHandler(doc);
    doc->documentLayout()->registerHandler(render_objects::kSpacer, handler);
    doc->documentLayout()->registerHandler(render_objects::kDueChip, handler);
    doc->documentLayout()->registerHandler(render_objects::kFileCard, handler);
}

QFont proseFontForRole(render_tokens::FontRole role, qreal px, int weight, qreal letterSpacing) {
    static const QStringList sansFamilies = fullFontStack(render_tokens::kFontSans);
    static const QStringList serifFamilies = fullFontStack(render_tokens::kFontSerif, true, QStringLiteral("Noto Serif"));
    static const QStringList monoFamilies = fullFontStack(render_tokens::kFontMono);
    QFont f;
    switch (role) {
    case render_tokens::FontRole::Serif:
        f.setFamilies(serifFamilies);
        f.setStyleHint(QFont::Serif);
        break;
    case render_tokens::FontRole::Mono:
        f.setFamilies(monoFamilies);
        f.setStyleHint(QFont::Monospace);
        f.setFixedPitch(true);
        break;
    case render_tokens::FontRole::Sans:
    case render_tokens::FontRole::Inherit:
    default:
        f.setFamilies(sansFamilies);
        f.setStyleHint(QFont::SansSerif);
        break;
    }
    f.setPixelSize(std::max(1, qRound(px)));
    f.setWeight(QFont::Weight(weight));
    if (!qFuzzyIsNull(letterSpacing)) f.setLetterSpacing(QFont::AbsoluteSpacing, letterSpacing);
    return f;
}

QSize scaledImageSize(const QSize &natural, int maxW, int maxH) {
    if (!natural.isValid() || natural.isEmpty()) return {};
    const qreal rw = maxW > 0 ? qreal(maxW) / natural.width() : 1.0;
    const qreal rh = maxH > 0 ? qreal(maxH) / natural.height() : 1.0;
    const qreal scale = std::min({1.0, rw, rh}); // scale down, never up
    return QSize(std::max(1, int(std::round(natural.width() * scale))),
                 std::max(1, int(std::round(natural.height() * scale))));
}

void buildMarkdownDocument(QTextDocument *doc, const ast::Doc &astDoc, const DocBuildOptions &opts, RenderScene *scene) {
    if (!doc) return;
    if (scene) scene->clear();
    DocBuilder builder(doc, opts, scene);
    builder.build(astDoc);
}

void relayoutTypographyInPlace(QTextDocument *doc, const RenderScene &scene, render_tokens::Variant variant,
                               qreal basePx, qreal lineHeightOverride, qreal letterSpacing) {
    if (!doc) return;
    const auto &spec = render_tokens::specFor(variant);
    const qreal px = basePx > 0.0 ? basePx : spec.base.size;
    const qreal lh = lineHeightOverride > 0.0 ? lineHeightOverride : spec.base.lineHeight;
    const qreal taskTextDelta = spec.task.box.px(px) + spec.task.gap.px(px);

    doc->setProperty("ivyBasePx", px);
    doc->setDefaultFont(proseFontForRole(spec.base.font, px, QFont::Normal, letterSpacing));

    // Pre-build the 10 reusable block formats and walk blocks linearly (O(N))
    // instead of calling findBlockByNumber (O(N log N)) and constructing formats per block.
    std::array<QTextBlockFormat, 10> kindFormats;
    for (int k = 0; k < 10; ++k) {
        kindFormats[size_t(k)].setLineHeight(
            lineHeightForBlockKind(render_roles::BlockScaleKind(k), spec, px, lh),
            QTextBlockFormat::MinimumHeight);
    }

    QHash<quint64, QTextCharFormat> spanFormats;
    auto spanFormatFor = [&](render_tokens::FontRole role, qreal emFactor) -> const QTextCharFormat & {
        const bool isMono = (role == render_tokens::FontRole::Mono);
        const int fpx = std::max(1, qRound(px * emFactor));
        const quint64 key = (quint64(fpx) << 1) | quint64(isMono ? 1 : 0);
        auto it = spanFormats.find(key);
        if (it == spanFormats.end()) {
            QTextCharFormat cf;
            cf.setProperty(QTextFormat::FontPixelSize, fpx);
            if (!isMono) {
                if (qFuzzyIsNull(letterSpacing)) {
                    cf.setFontLetterSpacingType(QFont::PercentageSpacing);
                    cf.setFontLetterSpacing(100.0);
                } else {
                    cf.setFontLetterSpacingType(QFont::AbsoluteSpacing);
                    cf.setFontLetterSpacing(letterSpacing);
                }
            }
            it = spanFormats.insert(key, cf);
        }
        return *it;
    };

    QTextCursor cur(doc);
    cur.beginEditBlock();
    QTextBlock blk = doc->begin();
    int curNum = 0;
    auto advanceTo = [&](int target) -> bool {
        if (target < curNum) {
            blk = doc->findBlockByNumber(target);
            curNum = blk.isValid() ? blk.blockNumber() : -1;
            return blk.isValid();
        }
        while (blk.isValid() && curNum < target) {
            blk = blk.next();
            ++curNum;
        }
        return blk.isValid() && curNum == target;
    };

    for (const RenderScene::SizedBlock &sb : scene.sizedBlocks) {
        if (!advanceTo(sb.blockNumber)) continue;
        cur.setPosition(blk.position());
        if (sb.isTask) {
            QTextBlockFormat bf = kindFormats[size_t(int(sb.kind))];
            bf.setLeftMargin(sb.baseLeft + taskTextDelta);
            cur.mergeBlockFormat(bf);
        } else {
            cur.mergeBlockFormat(kindFormats[size_t(int(sb.kind))]);
        }
    }

    blk = doc->begin();
    curNum = 0;
    for (const RenderScene::ScaledSpan &sp : scene.scaledSpans) {
        if (!advanceTo(sp.blockNumber)) continue;
        const int start = blk.position() + sp.startPos;
        const int end = std::min(blk.position() + blk.length() - 1, start + sp.length);
        if (end <= start) continue;
        cur.setPosition(start);
        cur.setPosition(end, QTextCursor::KeepAnchor);
        cur.mergeCharFormat(spanFormatFor(sp.role, sp.emFactor));
    }
    cur.endEditBlock();
}

bool isSafeExternalUrl(const QString &url) {
    const QString scheme = QUrl(url).scheme().toLower();
    return scheme == QLatin1String("http") || scheme == QLatin1String("https") || scheme == QLatin1String("mailto") ||
           scheme == QLatin1String("tel");
}

QString renderMarkdown(const QString &markdown, const RenderOptions &opts) {
    const QString display = markdown.contains(QLatin1String("](http"), Qt::CaseInsensitive) ||
                                    markdown.contains(QLatin1String("](<http"), Qt::CaseInsensitive)
                                ? md::displayMarkdown(markdown)
                                : markdown;
    const ast::Doc doc = ast::parseNote(display);
    if (doc.locked) {
        return QStringLiteral("<p>%1</p>\n")
            .arg(escHtml(i18n::isZh() ? QStringLiteral("🔒 这篇笔记已用密码保护。")
                                      : QStringLiteral("🔒 This note is password protected.")));
    }
    return blocksToHtml(doc.children, opts);
}

#include "render.moc"
