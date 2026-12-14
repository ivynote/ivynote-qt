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

template <size_t N>
QStringList resolveFontStack(const std::array<const char *, N> &stack, const QString &genericFallback) {
    const QStringList have = QFontDatabase::families();
    QStringList out;
    for (const char *raw : stack) {
        const QString name = QString::fromUtf8(raw);
        if (name == QLatin1String("sans-serif") || name == QLatin1String("serif") || name == QLatin1String("monospace") ||
            name == QLatin1String("-apple-system") || name == QLatin1String("BlinkMacSystemFont") ||
            name == QLatin1String("ui-monospace")) {
            continue;
        }
        if (have.contains(name, Qt::CaseInsensitive)) out << name;
    }
    if (!genericFallback.isEmpty()) out << genericFallback;
    return out;
}

class InlineObjectHandler : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    explicit InlineObjectHandler(QObject *parent = nullptr) : QObject(parent) {}

    QSizeF intrinsicSize(QTextDocument *, int, const QTextFormat &format) override {
        using namespace render_objects;
        const int type = format.objectType();
        if (type == kSpacer) {
            return QSizeF(format.doubleProperty(kPropSpacerWidth), 1.0);
        }
        if (type == kDueChip) {
            const QFont font = format.property(kPropFont).value<QFont>();
            const QString text = format.stringProperty(kPropText);
            const qreal padX = format.doubleProperty(kPropPadX);
            const qreal marginLeft = format.doubleProperty(kPropMarginLeft);
            const qreal lh = format.doubleProperty(kPropLineHeight);
            const QFontMetricsF fm(font);
            const qreal px = font.pixelSize() > 0 ? qreal(font.pixelSize()) : 12.0;
            const qreal h = std::max(fm.height(), px * lh);
            const qreal w = 2.0 * padX + fm.horizontalAdvance(text);
            return QSizeF(marginLeft + w, h);
        }
        if (type == kFileCard) {
            const QFont font = format.property(kPropFont).value<QFont>();
            const QString icon = format.stringProperty(kPropIcon);
            const QString text = format.stringProperty(kPropText);
            const qreal padX = format.doubleProperty(kPropPadX);
            const qreal padY = format.doubleProperty(kPropPadY);
            const qreal gap = format.doubleProperty(kPropGap);
            const QFontMetricsF fm(font);
            const qreal iconW = icon.isEmpty() ? 0.0 : fm.horizontalAdvance(icon) + gap;
            const qreal w = 2.0 * padX + iconW + fm.horizontalAdvance(text);
            const qreal h = 2.0 * padY + fm.height();
            return QSizeF(w, h);
        }
        return {};
    }

    void drawObject(QPainter *painter, const QRectF &rect, QTextDocument *, int, const QTextFormat &format) override {
        using namespace render_objects;
        const int type = format.objectType();
        if (type == kSpacer) return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        if (type == kDueChip) {
            const QFont font = format.property(kPropFont).value<QFont>();
            const QString text = format.stringProperty(kPropText);
            const QColor fg = format.property(kPropFg).value<QColor>();
            const QColor bg = format.property(kPropBg).value<QColor>();
            const qreal marginLeft = format.doubleProperty(kPropMarginLeft);
            const qreal radius = format.doubleProperty(kPropRadius);
            const qreal basePx = format.doubleProperty(kPropBasePx);
            // AlignBaseline places rect.bottom() at baseline; nudge slightly
            // downward so the capsule centers optically with surrounding text.
            const qreal yNudge = basePx > 0.0 ? basePx * 0.16 : 2.5;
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
            const QFont font = format.property(kPropFont).value<QFont>();
            const QString icon = format.stringProperty(kPropIcon);
            const QString text = format.stringProperty(kPropText);
            const QColor fg = format.property(kPropFg).value<QColor>();
            const QColor bg = format.property(kPropBg).value<QColor>();
            const qreal padX = format.doubleProperty(kPropPadX);
            const qreal gap = format.doubleProperty(kPropGap);
            const qreal radius = format.doubleProperty(kPropRadius);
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

QColor syntaxColor(code::Token tok, bool dark) {
    if (dark) {
        switch (tok) {
        case code::Keyword: return QColor(198, 160, 246);
        case code::Type: return QColor(130, 190, 236);
        case code::String: return QColor(152, 204, 150);
        case code::Number: return QColor(232, 180, 120);
        case code::Comment: return QColor(118, 125, 133);
        case code::Function: return QColor(122, 206, 214);
        case code::Plain: break;
        }
    } else {
        switch (tok) {
        case code::Keyword: return QColor(138, 63, 168);
        case code::Type: return QColor(30, 100, 168);
        case code::String: return QColor(36, 122, 66);
        case code::Number: return QColor(176, 92, 20);
        case code::Comment: return QColor(140, 147, 154);
        case code::Function: return QColor(22, 110, 128);
        case code::Plain: break;
        }
    }
    return {};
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
    QFont fileCardFont;
    QFont dueFont;
    QFont headingFonts[6];
    qreal headingPx[6]{};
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
        QColor textColor;
        int listDepth = 0;
        bool inList = false;
        bool listTight = true;
        bool inDoneTask = false;
        bool inTableCell = false;
        Qt::Alignment align = Qt::AlignLeft;
    };

    struct InlineStyle {
        render_tokens::FontRole fontRole = render_tokens::FontRole::Sans;
        qreal px = 16.0;
        int weight = QFont::Normal;
        bool italic = false;
        bool strike = false;
        QColor color;
        QString anchorHref;
        QString anchorTitle;
        bool isLink = false;
        bool linkMissing = false;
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
        fileCardFont = proseFontForRole(spec.base.font, spec.fileCard.size.px(basePx), QFont::Normal, 0.0);
        dueFont = proseFontForRole(spec.base.font, spec.due.size.px(basePx), QFont::Normal, 0.0);
        for (int i = 0; i < 6; ++i) {
            const auto &hs = spec.heading[size_t(i)];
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

    QTextCharFormat makeCharFormat(const InlineStyle &st) const {
        QTextCharFormat cf;
        cf.setFont(cachedFont(st.fontRole, st.px, st.weight), QTextCharFormat::FontPropertiesAll);
        if (st.italic) cf.setFontItalic(true);
        if (st.strike) cf.setFontStrikeOut(true);
        cf.setForeground(st.color);
        cf.setFontUnderline(false);
        if (st.isLink && !st.anchorHref.isEmpty()) {
            cf.setAnchor(true);
            cf.setAnchorHref(st.anchorHref);
            if (!st.anchorTitle.isEmpty()) cf.setToolTip(st.anchorTitle);
        }
        return cf;
    }

    void insertSpacer(qreal width) {
        using namespace render_objects;
        QTextCharFormat cf;
        cf.setObjectType(kSpacer);
        cf.setProperty(kPropSpacerWidth, width);
        const int pos = cur.position();
        cur.insertText(QString(QChar::ObjectReplacementCharacter), cf);
        if (scene) scene->objectPlainText.insert(pos, QString());
    }

    void insertDueChip(const ast::Inline &due, bool inDoneTask) {
        using namespace render_objects;
        const auto &D = spec.due;
        render_tokens::DueStyle ds = D.normal;
        switch (due.dueKind) {
        case ast::DueKind::Date: {
            if (inDoneTask) {
                ds = D.done;
            } else {
                const QDate d = QDate::fromString(due.date, Qt::ISODate);
                if (d.isValid() && d < opts.today) ds = D.over;
                else if (d.isValid() && d == opts.today) ds = D.today;
                else ds = D.normal;
            }
            break;
        }
        case ast::DueKind::Repeat:
            ds = D.repeat;
            break;
        case ast::DueKind::Done:
            ds = D.done;
            break;
        }
        const QString label = formatDueText(due, opts.today, opts.zh);
        QTextCharFormat cf;
        cf.setObjectType(kDueChip);
        cf.setProperty(kPropText, label);
        cf.setProperty(kPropFg, ds.color.resolve(pal));
        cf.setProperty(kPropBg, ds.background.resolve(pal));
        cf.setProperty(kPropFont, dueFont);
        cf.setProperty(kPropPadX, D.padX.px(basePx));
        cf.setProperty(kPropMarginLeft, D.marginLeft.px(basePx));
        cf.setProperty(kPropRadius, D.radius.px(basePx));
        cf.setProperty(kPropLineHeight, D.lineHeight);
        cf.setProperty(kPropBasePx, basePx);
        cf.setVerticalAlignment(QTextCharFormat::AlignBaseline);
        const int pos = cur.position();
        cur.insertText(QString(QChar::ObjectReplacementCharacter), cf);
        if (scene) scene->objectPlainText.insert(pos, label);
    }

    void insertFileCard(const QString &resId, const QString &icon, const QString &label, const QString &title) {
        using namespace render_objects;
        const auto &F = spec.fileCard;
        QString text = label;
        if (text.isEmpty() && opts.render.resourceName) text = opts.render.resourceName(resId);
        if (text.isEmpty()) text = QStringLiteral("file");
        QTextCharFormat cf;
        cf.setObjectType(kFileCard);
        cf.setProperty(kPropIcon, icon);
        cf.setProperty(kPropText, text);
        cf.setProperty(kPropFg, F.color.resolve(pal));
        cf.setProperty(kPropBg, F.background.resolve(pal));
        cf.setProperty(kPropFont, fileCardFont);
        cf.setProperty(kPropPadX, F.padX.px(basePx));
        cf.setProperty(kPropPadY, F.padY.px(basePx));
        cf.setProperty(kPropGap, F.gap.px(basePx));
        cf.setProperty(kPropRadius, F.radius.px(basePx));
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
            lst.color = spec.link.color.resolve(pal);
            lst.isLink = true;
            lst.anchorHref = img.src;
            lst.anchorTitle = img.title;
            const QString label = img.alt.isEmpty() ? img.src : img.alt;
            const int blockStart = cur.block().position();
            const int startRel = cur.position() - blockStart;
            cur.insertText(label, makeCharFormat(lst));
            if (scene) {
                scene->linkUnderlines[cur.block().blockNumber()].append(RenderScene::LinkUnderline{
                    startRel, int(label.size()), img.src, false,
                    spec.link.underline.resolve(pal), spec.link.hoverUnderline.resolve(pal),
                    spec.link.thickness.px(basePx), spec.link.offset.px(basePx),
                });
            }
            return;
        }
        if (!img.alt.isEmpty()) cur.insertText(img.alt, makeCharFormat(st));
    }

    void emitInlines(const QList<ast::Inline> &nodes, const InlineStyle &st, bool inDoneTask, qreal availWidth) {
        const QColor mutedColor = pal.muted.color();
        for (const ast::Inline &n : nodes) {
            switch (n.type) {
            case ast::Inline::Type::Text: {
                QString txt = n.text;
                txt.replace(u'\n', u' '); // soft break drawn as space (spec §2.4 rule 2)
                if (!txt.isEmpty()) cur.insertText(txt, makeCharFormat(st));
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
                sub.px = IC.size.px(st.px);
                const qreal padX = IC.padX.px(sub.px);
                const qreal padY = IC.padY.px(sub.px);
                const int blockStart = cur.block().position();
                const int startRel = cur.position() - blockStart;
                insertSpacer(padX);
                cur.insertText(n.text, makeCharFormat(sub));
                insertSpacer(padX);
                const int endRel = cur.position() - blockStart;
                if (scene) {
                    scene->inlinePills[cur.block().blockNumber()].append(RenderScene::InlinePill{
                        startRel, endRel - startRel, 0.0, padY, IC.radius.px(sub.px), IC.background.resolve(pal),
                    });
                }
                break;
            }
            case ast::Inline::Type::Mark: {
                const auto &M = spec.mark;
                const qreal padX = M.padX.px(st.px);
                const int blockStart = cur.block().position();
                const int startRel = cur.position() - blockStart;
                insertSpacer(padX);
                cur.insertText(n.text, makeCharFormat(st));
                insertSpacer(padX);
                const int endRel = cur.position() - blockStart;
                if (scene) {
                    scene->inlinePills[cur.block().blockNumber()].append(RenderScene::InlinePill{
                        startRel, endRel - startRel, 0.0, 1.0, M.radius.px(st.px), M.background.resolve(pal),
                    });
                }
                break;
            }
            case ast::Inline::Type::Break:
                cur.insertText(QString(QChar::LineSeparator), makeCharFormat(st));
                break;
            case ast::Inline::Type::Html: {
                if (isBrTag(n.text)) {
                    cur.insertText(QString(QChar::LineSeparator), makeCharFormat(st));
                } else {
                    // L1 fallback: raw inline HTML shown literally in muted color.
                    InlineStyle sub = st;
                    sub.color = mutedColor;
                    cur.insertText(n.text, makeCharFormat(sub));
                }
                break;
            }
            case ast::Inline::Type::Link: {
                if (n.linkKind == ast::LinkKind::Unsafe) {
                    // Spec §2.3: unsafe scheme drawn as plain text, not clickable.
                    emitInlines(n.children, st, inDoneTask, availWidth);
                    break;
                }
                if (n.linkKind == ast::LinkKind::Res) {
                    insertFileCard(n.id, QStringLiteral("📎"), ast::plainText(n.children), n.title);
                    break;
                }
                InlineStyle sub = st;
                sub.color = spec.link.color.resolve(pal);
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
                        spec.link.underline.resolve(pal), spec.link.hoverUnderline.resolve(pal),
                        spec.link.thickness.px(basePx), spec.link.offset.px(basePx),
                    });
                }
                break;
            }
            case ast::Inline::Type::Wiki: {
                const QString label = n.alias.isEmpty() ? n.target : n.alias;
                const bool exists = !opts.render.resolveTitle || !opts.render.resolveTitle(n.target).isEmpty();
                const QString href = QStringLiteral("ivy-wiki:") + QString::fromLatin1(QUrl::toPercentEncoding(wikiTargetHref(n)));
                InlineStyle sub = st;
                sub.color = exists ? spec.link.color.resolve(pal) : spec.wikiMissing.color.resolve(pal);
                sub.isLink = true;
                sub.linkMissing = !exists;
                sub.anchorHref = href;
                const int blockStart = cur.block().position();
                const int startRel = cur.position() - blockStart;
                cur.insertText(label, makeCharFormat(sub));
                const int endRel = cur.position() - blockStart;
                if (scene && endRel > startRel) {
                    const QColor uColor = exists ? spec.link.underline.resolve(pal) : spec.wikiMissing.color.resolve(pal);
                    const QColor hColor = exists ? spec.link.hoverUnderline.resolve(pal) : spec.wikiMissing.color.resolve(pal);
                    scene->linkUnderlines[cur.block().blockNumber()].append(RenderScene::LinkUnderline{
                        startRel, endRel - startRel, href, !exists,
                        uColor, hColor, spec.link.thickness.px(basePx), spec.link.offset.px(basePx),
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

    // Tracks block range emitted while executing `fn` (used by blockquotes).
    struct Range {
        int first = -1;
        int last = -1;
    };

    void recordRange(Range &r, int blockNum) {
        if (r.first < 0) r.first = blockNum;
        r.last = std::max(r.last, blockNum);
    }

    bool paragraphHasImage(const QList<ast::Inline> &nodes, bool *onlyImagesAndSpace = nullptr, int *imageCount = nullptr) const {
        bool anyImg = false;
        bool otherContent = false;
        int count = 0;
        for (const ast::Inline &n : nodes) {
            if (n.type == ast::Inline::Type::Image && isImageRenderedAsImage(n)) {
                anyImg = true;
                ++count;
            } else if (n.type == ast::Inline::Type::Text && n.text.trimmed().isEmpty()) {
                continue;
            } else {
                otherContent = true;
            }
        }
        if (onlyImagesAndSpace) *onlyImagesAndSpace = anyImg && !otherContent;
        if (imageCount) *imageCount = count;
        return anyImg;
    }

    void emitHeading(const ast::Block &b, const Context &ctx, Range *range, QTextList *attachList, const QColor *markerColor) {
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
        bcf.setForeground(markerColor ? *markerColor : ctx.textColor);
        const QTextBlock blk = openTextBlock(bf, bcf);
        if (attachList) attachList->add(blk);
        if (range) recordRange(*range, blk.blockNumber());

        if (!b.slug.isEmpty()) {
            if (scene) scene->headingAnchors.insert(b.slug, blk.blockNumber());
            QTextCharFormat anchor;
            anchor.setAnchor(true);
            anchor.setAnchorNames({b.slug});
            cur.setBlockCharFormat(anchor);
            // Also stamp anchor on the first character via a zero-width anchor or after insert.
        }

        InlineStyle st;
        st.fontRole = hs.font == render_tokens::FontRole::Inherit ? ctx.fontRole : hs.font;
        st.px = px;
        st.weight = hs.weight ? hs.weight : QFont::Normal;
        st.color = ctx.textColor;
        const int startPos = cur.position();
        emitInlines(b.inlines, st, false, std::max<qreal>(80.0, opts.columnWidth - ctx.baseLeft));
        if (!b.slug.isEmpty() && cur.position() > startPos) {
            QTextCursor ac(doc);
            ac.setPosition(startPos);
            ac.setPosition(startPos + 1, QTextCursor::KeepAnchor);
            QTextCharFormat af;
            af.setAnchor(true);
            af.setAnchorNames({b.slug});
            ac.mergeCharFormat(af);
        }
        pushAfter(hs.after.px(px));
    }

    void emitParagraph(const ast::Block &b, const Context &ctx, Range *range, QTextList *attachList, const QColor *markerColor,
                       const RenderScene::TaskBox *taskBox) {
        const qreal paraBefore = ctx.inList ? (ctx.listTight ? 0.0 : spec.list.itemGap.px(basePx)) : spec.paragraph.before.px(basePx);
        const qreal paraAfter = ctx.inList ? (ctx.listTight ? 0.0 : spec.list.itemGap.px(basePx)) : spec.paragraph.after.px(basePx);
        const qreal availW = std::max<qreal>(80.0, opts.columnWidth - ctx.baseLeft);

        auto emitTextSegment = [&](const QList<ast::Inline> &inlines, QTextList *listToAttach, const QColor *mColor,
                                   const RenderScene::TaskBox *tb) {
            QTextBlockFormat bf;
            bf.setTopMargin(consumeTopMargin(paraBefore));
            bf.setBottomMargin(0);
            bf.setLeftMargin(ctx.baseLeft);
            bf.setAlignment(ctx.align);
            bf.setLineHeight(basePx * baseLh, QTextBlockFormat::MinimumHeight);

            QTextCharFormat bcf;
            const QFont blockFont = ctx.fontRole == render_tokens::FontRole::Serif ? quoteFont : baseFont;
            bcf.setFont(blockFont, QTextCharFormat::FontPropertiesAll);
            bcf.setForeground(mColor ? *mColor : ctx.textColor);
            const QTextBlock blk = openTextBlock(bf, bcf);
            if (listToAttach) listToAttach->add(blk);
            if (range) recordRange(*range, blk.blockNumber());
            if (tb && scene) {
                RenderScene::TaskBox copy = *tb;
                copy.blockNumber = blk.blockNumber();
                scene->taskBoxes.insert(blk.blockNumber(), copy);
            }

            InlineStyle st;
            st.fontRole = ctx.fontRole;
            st.px = basePx;
            st.color = ctx.inDoneTask ? spec.task.doneColor.resolve(pal) : ctx.textColor;
            st.strike = ctx.inDoneTask && spec.task.doneStrike;
            emitInlines(inlines, st, ctx.inDoneTask, availW);
            pushAfter(paraAfter);
        };

        // Spec §5.8: images are block-level — each image occupies its own
        // left-aligned block with image.before / image.after margin collapse,
        // and text before or after an image gets its own line.
        const bool hasImg = paragraphHasImage(b.inlines);
        if (!hasImg) {
            emitTextSegment(b.inlines, attachList, markerColor, taskBox);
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
            // Trim whitespace adjacent to a split block image.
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
                emitTextSegment(textRun, firstPart ? attachList : nullptr, firstPart ? markerColor : nullptr, firstPart ? taskBox : nullptr);
                firstPart = false;
            }
            textRun.clear();
        };

        InlineStyle imgSt;
        imgSt.fontRole = ctx.fontRole;
        imgSt.px = basePx;
        imgSt.color = ctx.textColor;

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
                bcf.setFont(baseFont, QTextCharFormat::FontPropertiesAll);
                bcf.setForeground(firstPart && markerColor ? *markerColor : ctx.textColor);
                const QTextBlock blk = openTextBlock(bf, bcf);
                if (firstPart && attachList) attachList->add(blk);
                if (range) recordRange(*range, blk.blockNumber());
                if (firstPart && taskBox && scene) {
                    RenderScene::TaskBox copy = *taskBox;
                    copy.blockNumber = blk.blockNumber();
                    scene->taskBoxes.insert(blk.blockNumber(), copy);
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
        if (scene) scene->rules.insert(blk.blockNumber(), RenderScene::RuleLine{blk.blockNumber(), h, R.color.resolve(pal)});
        pushAfter(R.after.px(basePx));
    }

    void emitNotice(const QString &text, const Context &ctx, Range *range, qreal beforeMargin, qreal afterMargin) {
        const qreal px = spec.notice.size.px(basePx);
        QTextBlockFormat bf;
        bf.setTopMargin(consumeTopMargin(beforeMargin));
        bf.setBottomMargin(0);
        bf.setLeftMargin(ctx.baseLeft);
        bf.setLineHeight(px * baseLh, QTextBlockFormat::MinimumHeight);
        QTextCharFormat cf;
        cf.setFont(noticeFont, QTextCharFormat::FontPropertiesAll);
        cf.setForeground(spec.notice.color.resolve(pal));
        const QTextBlock blk = openTextBlock(bf, cf);
        if (range) recordRange(*range, blk.blockNumber());
        cur.insertText(text, cf);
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
        const QColor ink = pal.ink.color();

        QTextBlockFormat lineBf;
        lineBf.setTopMargin(0);
        lineBf.setBottomMargin(0);
        lineBf.setLeftMargin(extraSide);
        lineBf.setRightMargin(extraSide);
        lineBf.setLineHeight(codePx * CB.lineHeight, QTextBlockFormat::MinimumHeight);

        QTextCharFormat baseCf;
        baseCf.setFont(codeBlockFont, QTextCharFormat::FontPropertiesAll);
        baseCf.setForeground(ink);

        for (qsizetype i = 0; i < lines.size(); ++i) {
            if (i == 0) {
                cur.setBlockFormat(lineBf);
                cur.setBlockCharFormat(baseCf);
            } else {
                cur.insertBlock(lineBf, baseCf);
            }
            if (range) recordRange(*range, cur.block().blockNumber());
            const QString &line = lines[i];
            if (line.isEmpty()) continue;
            if (!highlight) {
                cur.insertText(line, baseCf);
            } else {
                const QList<code::Span> spans = code::tokenize(line, normLang);
                int pos = 0;
                for (const code::Span &sp : spans) {
                    if (sp.start > pos) cur.insertText(line.mid(pos, sp.start - pos), baseCf);
                    QTextCharFormat tc = baseCf;
                    const QColor sc = syntaxColor(sp.token, opts.dark);
                    if (sc.isValid()) tc.setForeground(sc);
                    if (sp.token == code::Comment) tc.setFontItalic(true);
                    cur.insertText(line.mid(sp.start, sp.length), tc);
                    pos = sp.start + sp.length;
                }
                if (pos < line.size()) cur.insertText(line.mid(pos), baseCf);
            }
        }

        const int frameLastBlock = cur.block().blockNumber();
        if (scene) {
            scene->frameCards.append(RenderScene::FrameCard{
                frame, frameFirstBlock, frameLastBlock, CB.radius.px(codePx), CB.background.resolve(pal),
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
        tf.setBorderBrush(TB.borderColor.resolve(pal));
        tf.setCellSpacing(0);
        tf.setCellPadding(padY);
        tf.setAlignment(Qt::AlignLeft);

        const int totalRows = 1 + int(b.rows.size());
        QTextTable *tbl = cur.insertTable(totalRows, cols, tf);
        const QColor headBg = TB.headBackground.resolve(pal);
        const QColor headFg = TB.headColor.resolve(pal);
        const QColor bodyFg = pal.ink.color();
        const qreal extraSidePad = std::max(0.0, padX - padY);
        const qreal cellAvail = std::max<qreal>(40.0, (opts.columnWidth - ctx.baseLeft) / cols - 2.0 * padX);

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
            if (isHead) cf.setBackground(headBg);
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
            bcf.setForeground(isHead ? headFg : bodyFg);
            cur.setBlockFormat(bf);
            cur.setBlockCharFormat(bcf);
            if (range) recordRange(*range, cur.block().blockNumber());

            InlineStyle st;
            st.fontRole = spec.base.font;
            st.px = tblPx;
            st.weight = isHead ? TB.headWeight : QFont::Normal;
            st.color = isHead ? headFg : bodyFg;
            emitInlines(inlines, st, false, cellAvail);
        };

        for (int c = 0; c < cols; ++c)
            populateCell(0, c, c < b.head.size() ? b.head[c] : QList<ast::Inline>{}, true);
        for (int r = 0; r < b.rows.size(); ++r) {
            for (int c = 0; c < cols; ++c)
                populateCell(r + 1, c, c < b.rows[r].size() ? b.rows[r][c] : QList<ast::Inline>{}, false);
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

        const QColor keyColor = PR.keyColor.resolve(pal);
        const QColor valColor = pal.ink.color();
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
                QTextCharFormat tcf;
                tcf.setFont(propsFont, QTextCharFormat::FontPropertiesAll);
                tcf.setForeground(c == 0 ? keyColor : valColor);
                cur.setBlockFormat(bf);
                cur.setBlockCharFormat(tcf);
                cur.insertText(c == 0 ? props[r].key : props[r].value, tcf);
            }
        }

        // Collapse the trailing empty block Qt inserts inside `outer` after `tbl`.
        cur.setPosition(tbl->lastPosition() + 1);
        const int propsLastBlock = cur.block().blockNumber();
        collapseCurrentEmptyBlock();
        if (scene) {
            scene->frameCards.append(RenderScene::FrameCard{
                outer, propsFirstBlock, propsLastBlock, PR.radius.px(px), PR.background.resolve(pal),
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
        sub.textColor = Q.color.resolve(pal);
        sub.inList = false;

        Range qr;
        for (const ast::Block &child : b.children) emitBlock(child, sub, &qr, nullptr, nullptr, nullptr);
        if (qr.first >= 0) {
            if (parentRange) {
                recordRange(*parentRange, qr.first);
                recordRange(*parentRange, qr.last);
            }
            if (scene) {
                scene->quotes.append(RenderScene::QuoteBar{
                    qr.first, qr.last, barX, Q.bar.px(basePx), Q.barColor.resolve(pal),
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
        const QColor markerColor = L.marker.resolve(pal);

        QTextList *activeList = nullptr;
        for (int i = 0; i < b.items.size(); ++i) {
            const ast::Item &it = b.items[i];
            pushBefore(itemGap);
            if (it.isTask) {
                activeList = nullptr; // ordered list resumes with start = b.start + nextIdx
                const qreal boxSize = T.box.px(basePx);
                const qreal taskGap = T.gap.px(basePx);
                const qreal boxX = ctx.baseLeft;
                const qreal textLeft = boxX + boxSize + taskGap;

                RenderScene::TaskBox tb;
                tb.taskIndex = it.taskIndex;
                tb.checked = it.checked;
                tb.interactive = opts.render.interactiveTasks;
                tb.x = boxX;
                tb.topOffset = T.boxTop.px(basePx);
                tb.size = boxSize;
                tb.radius = T.radius.px(basePx);
                tb.border = T.border.px(basePx);
                tb.borderColor = T.borderColor.resolve(pal);
                tb.checkedColor = T.checked.resolve(pal);
                tb.checkColor = T.check.resolve(pal);
                tb.surfaceColor = pal.surface.color();

                bool boxPlaced = false;
                for (const ast::Block &child : it.children) {
                    Context sub = ctx;
                    sub.baseLeft = textLeft;
                    sub.listDepth = ctx.listDepth + 1;
                    sub.inList = true;
                    sub.listTight = b.tight;
                    // Done styling applies ONLY to the task's own blocks, not nested lists (spec §5.3).
                    sub.inDoneTask = it.checked && child.type != ast::Block::Type::List;
                    const RenderScene::TaskBox *passBox = (!boxPlaced && child.type == ast::Block::Type::Paragraph) ? &tb : nullptr;
                    if (passBox) boxPlaced = true;
                    emitBlock(child, sub, parentRange, nullptr, nullptr, passBox);
                }
                if (!boxPlaced) {
                    // Empty task item still shows its checkbox.
                    ast::Block emptyP{.type = ast::Block::Type::Paragraph};
                    Context sub = ctx;
                    sub.baseLeft = textLeft;
                    sub.listDepth = ctx.listDepth + 1;
                    sub.inList = true;
                    sub.listTight = b.tight;
                    sub.inDoneTask = it.checked;
                    emitParagraph(emptyP, sub, parentRange, nullptr, nullptr, &tb);
                }
            } else {
                // Regular list item. First block joins activeList (with QTextList indent=1
                // on top of ctx.baseLeft so bullet/number sits inside [baseLeft, baseLeft+indent));
                // continuation blocks and nested lists align at ctx.baseLeft + listIndent.
                bool firstBlock = true;
                for (const ast::Block &child : it.children) {
                    const bool canAttach = firstBlock && (child.type == ast::Block::Type::Paragraph || child.type == ast::Block::Type::Heading);
                    if (canAttach) {
                        if (!activeList) {
                            QTextListFormat lf;
                            lf.setStyle(b.ordered ? QTextListFormat::ListDecimal : QTextListFormat::ListDisc);
                            lf.setIndent(1);
                            if (b.ordered) lf.setStart(b.start + i);
                            // Create the list on the emitted block below.
                            Context sub = ctx;
                            sub.baseLeft = ctx.baseLeft;
                            sub.listDepth = ctx.listDepth + 1;
                            sub.inList = true;
                            sub.listTight = b.tight;
                            sub.inDoneTask = false;
                            emitBlock(child, sub, parentRange, nullptr, &markerColor, nullptr);
                            activeList = cur.createList(lf);
                        } else {
                            Context sub = ctx;
                            sub.baseLeft = ctx.baseLeft;
                            sub.listDepth = ctx.listDepth + 1;
                            sub.inList = true;
                            sub.listTight = b.tight;
                            sub.inDoneTask = false;
                            emitBlock(child, sub, parentRange, activeList, &markerColor, nullptr);
                        }
                        firstBlock = false;
                    } else {
                        Context sub = ctx;
                        sub.baseLeft = ctx.baseLeft + listIndent;
                        sub.listDepth = ctx.listDepth + 1;
                        sub.inList = true;
                        sub.listTight = b.tight;
                        sub.inDoneTask = false;
                        emitBlock(child, sub, parentRange, nullptr, nullptr, nullptr);
                        firstBlock = false;
                    }
                }
            }
            pushAfter(itemGap);
        }
        pushAfter(nested ? L.nestedAfter.px(basePx) : L.after.px(basePx));
    }

    void emitHtmlBlock(const ast::Block &b, const Context &ctx, Range *range) {
        // L1 fallback: raw HTML block shown literally in muted color (spec §6).
        QTextBlockFormat bf;
        bf.setTopMargin(consumeTopMargin(spec.paragraph.before.px(basePx)));
        bf.setBottomMargin(0);
        bf.setLeftMargin(ctx.baseLeft);
        bf.setLineHeight(basePx * baseLh, QTextBlockFormat::MinimumHeight);
        QTextCharFormat cf;
        cf.setFont(baseFont, QTextCharFormat::FontPropertiesAll);
        cf.setForeground(pal.muted.color());
        const QTextBlock blk = openTextBlock(bf, cf);
        if (range) recordRange(*range, blk.blockNumber());
        QString literal = b.text;
        literal.replace(u'\n', QChar::LineSeparator);
        cur.insertText(literal, cf);
        pushAfter(spec.paragraph.after.px(basePx));
    }

    void emitBlock(const ast::Block &b, const Context &ctx, Range *range, QTextList *attachList, const QColor *markerColor,
                   const RenderScene::TaskBox *taskBox) {
        switch (b.type) {
        case ast::Block::Type::Heading:
            emitHeading(b, ctx, range, attachList, markerColor);
            break;
        case ast::Block::Type::Paragraph:
            emitParagraph(b, ctx, range, attachList, markerColor, taskBox);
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
        root.textColor = spec.base.color.resolve(pal);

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
                emitHeading(h, root, nullptr, nullptr, nullptr);
            }
            if (opts.render.showProperties && !astDoc.properties.isEmpty()) {
                emitProperties(astDoc.properties);
            }
            for (const ast::Block &b : astDoc.children) {
                emitBlock(b, root, nullptr, nullptr, nullptr, nullptr);
            }
        }

        if (atFreshBlock && hasEmitted) collapseCurrentEmptyBlock();
        if (scene) {
            std::sort(scene->quotes.begin(), scene->quotes.end(),
                      [](const RenderScene::QuoteBar &a, const RenderScene::QuoteBar &b) { return a.firstBlock < b.firstBlock; });
            std::sort(scene->frameCards.begin(), scene->frameCards.end(),
                      [](const RenderScene::FrameCard &a, const RenderScene::FrameCard &b) { return a.firstBlock < b.firstBlock; });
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

void ensureInlineObjectHandler(QTextDocument *doc) {
    if (!doc || !doc->documentLayout()) return;
    if (doc->documentLayout()->handlerForObject(render_objects::kDueChip)) return;
    auto *handler = new InlineObjectHandler(doc);
    doc->documentLayout()->registerHandler(render_objects::kSpacer, handler);
    doc->documentLayout()->registerHandler(render_objects::kDueChip, handler);
    doc->documentLayout()->registerHandler(render_objects::kFileCard, handler);
}

QFont proseFontForRole(render_tokens::FontRole role, qreal px, int weight, qreal letterSpacing) {
    static const QStringList sansFamilies = [] {
        QStringList l = resolveFontStack(render_tokens::kFontSans, QStringLiteral("sans-serif"));
        if (l.size() <= 1) {
            if (QCoreApplication::instance()) {
                const QString appFam = QApplication::font().family();
                if (!appFam.isEmpty()) l.prepend(appFam);
            }
        }
        return l;
    }();
    static const QStringList serifFamilies = [] {
        return resolveFontStack(render_tokens::kFontSerif, QStringLiteral("serif"));
    }();
    static const QStringList monoFamilies = [] {
        QStringList l = resolveFontStack(render_tokens::kFontMono, QString());
        const QString sysFixed = QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        if (!sysFixed.isEmpty() && !l.contains(sysFixed, Qt::CaseInsensitive)) l << sysFixed;
        l << QStringLiteral("monospace");
        return l;
    }();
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
