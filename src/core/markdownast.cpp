#include "core/markdownast.h"

#include "core/markdown.h"
#include "core/notelock.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <md4c.h>
#include <algorithm>
#include <cmath>

namespace ast {

namespace {

QString decodeSingleEntity(const QString &raw) {
    if (raw.size() < 3 || raw.front() != u'&' || raw.back() != u';') return raw;
    const QStringView body = QStringView(raw).mid(1, raw.size() - 2);
    if (body.startsWith(u'#')) {
        bool ok = false;
        uint cp = 0;
        if (body.size() > 1 && (body[1] == u'x' || body[1] == u'X'))
            cp = body.mid(2).toUInt(&ok, 16);
        else
            cp = body.mid(1).toUInt(&ok, 10);
        if (ok && cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF)) {
            char32_t c = char32_t(cp);
            return QString::fromUcs4(&c, 1);
        }
        return QString(QChar(0xFFFD));
    }
    static const QHash<QString, QString> named{
        {QStringLiteral("amp"), QStringLiteral("&")},
        {QStringLiteral("lt"), QStringLiteral("<")},
        {QStringLiteral("gt"), QStringLiteral(">")},
        {QStringLiteral("quot"), QStringLiteral("\"")},
        {QStringLiteral("apos"), QStringLiteral("'")},
        {QStringLiteral("nbsp"), QString(QChar(0x00A0))},
        {QStringLiteral("copy"), QString(QChar(0x00A9))},
        {QStringLiteral("reg"), QString(QChar(0x00AE))},
        {QStringLiteral("hellip"), QString(QChar(0x2026))},
        {QStringLiteral("mdash"), QString(QChar(0x2014))},
        {QStringLiteral("ndash"), QString(QChar(0x2013))},
        {QStringLiteral("middot"), QString(QChar(0x00B7))},
    };
    const auto it = named.constFind(body.toString());
    return it != named.constEnd() ? *it : raw;
}

QString decodeAttr(const MD_ATTRIBUTE &attr) {
    if (!attr.text || attr.size == 0) return {};
    if (!attr.substr_types || !attr.substr_offsets)
        return QString::fromUtf8(attr.text, qsizetype(attr.size));
    QString out;
    for (unsigned i = 0; attr.substr_offsets[i] < attr.size; ++i) {
        const MD_OFFSET start = attr.substr_offsets[i];
        const MD_OFFSET end = attr.substr_offsets[i + 1];
        const QString chunk = QString::fromUtf8(attr.text + start, qsizetype(end - start));
        switch (attr.substr_types[i]) {
        case MD_TEXT_ENTITY:
            out += decodeSingleEntity(chunk);
            break;
        case MD_TEXT_NULLCHAR:
            out += QChar(0xFFFD);
            break;
        default:
            out += chunk;
            break;
        }
    }
    return out;
}

QString scalarProp(const QString &raw) {
    QString v = raw.trimmed();
    if (v.size() >= 2 && ((v.front() == u'"' && v.back() == u'"') || (v.front() == u'\'' && v.back() == u'\'')))
        return v.mid(1, v.size() - 2);
    if (v == QLatin1String("true") || v == QLatin1String("false")) return v;
    static const QRegularExpression numRe(QStringLiteral(R"(^[-+]?\d+(?:\.\d+)?$)"));
    if (v.size() < 16 && numRe.match(v).hasMatch()) {
        bool ok = false;
        const double d = v.toDouble(&ok);
        if (ok && std::isfinite(d)) return QString::number(d, 'g', 15);
    }
    static const QRegularExpression commentRe(QStringLiteral(R"(\s+#.*$)"));
    v.remove(commentRe);
    return v;
}

QStringList listProp(const QString &raw) {
    const QString inner = raw.mid(1, raw.size() - 2);
    QStringList out;
    for (const QString &part : inner.split(u',')) {
        const QString s = scalarProp(part);
        if (!s.isEmpty()) out << s;
    }
    return out;
}

QList<Inline> mergeInlines(const QList<Inline> &nodes) {
    QList<Inline> out;
    out.reserve(nodes.size());
    for (const Inline &n : nodes) {
        if (n.type == Inline::Type::Text) {
            if (n.text.isEmpty()) continue;
            if (!out.isEmpty() && out.back().type == Inline::Type::Text) {
                out.back().text += n.text;
            } else {
                out.append(n);
            }
        } else {
            out.append(n);
        }
    }
    return out;
}

// Splits ==highlight== out of unescaped Text nodes recursively (spec §2.4 rule 1).
// Escaped '=' characters are temporarily tagged with U+E000 during parsing and
// restored after splitting so \== stays literal.
constexpr QChar kEscapedEqSentinel(0xE000);

QList<Inline> expandHighlights(QList<Inline> nodes) {
    bool needsWork = false;
    std::function<void(const QList<Inline> &)> scan = [&](const QList<Inline> &list) {
        for (const Inline &n : list) {
            if (n.type == Inline::Type::Text) {
                if (n.text.contains(QLatin1String("==")) || n.text.contains(kEscapedEqSentinel)) {
                    needsWork = true;
                    return;
                }
            } else {
                if (!n.alt.isEmpty() && n.alt.contains(kEscapedEqSentinel)) {
                    needsWork = true;
                    return;
                }
                if (!n.children.isEmpty()) scan(n.children);
                if (needsWork) return;
            }
        }
    };
    scan(nodes);
    if (!needsWork) return nodes;

    static const QRegularExpression markRe(QStringLiteral(R"(==([^=\n]+)==)"));
    QList<Inline> out;
    out.reserve(nodes.size());
    for (Inline &n : nodes) {
        if (n.type == Inline::Type::Text) {
            if (!n.text.contains(QLatin1String("=="))) {
                n.text.replace(kEscapedEqSentinel, u'=');
                out.append(std::move(n));
                continue;
            }
            qsizetype pos = 0;
            for (auto it = markRe.globalMatch(n.text); it.hasNext();) {
                const auto m = it.next();
                if (m.capturedStart() > pos) {
                    QString before = n.text.mid(pos, m.capturedStart() - pos);
                    before.replace(kEscapedEqSentinel, u'=');
                    if (!before.isEmpty()) out.append(Inline{.type = Inline::Type::Text, .text = std::move(before)});
                }
                QString marked = m.captured(1);
                marked.replace(kEscapedEqSentinel, u'=');
                out.append(Inline{.type = Inline::Type::Mark, .text = std::move(marked)});
                pos = m.capturedEnd();
            }
            if (pos < n.text.size()) {
                QString tail = n.text.mid(pos);
                tail.replace(kEscapedEqSentinel, u'=');
                if (!tail.isEmpty()) out.append(Inline{.type = Inline::Type::Text, .text = std::move(tail)});
            }
        } else {
            if (!n.children.isEmpty()) n.children = expandHighlights(std::move(n.children));
            if (!n.alt.isEmpty()) n.alt.replace(kEscapedEqSentinel, u'=');
            out.append(std::move(n));
        }
    }
    return mergeInlines(out);
}

QList<Inline> extractDues(const QList<Inline> &nodes) {
    static const QRegularExpression dueRe(
        QStringLiteral(R"(📅️?\s*(\d{4}-\d{2}-\d{2})(?:[ T](\d{1,2}:\d{2}))?|🔁️?\s*(every(?:\s+\d{1,3})?\s+(?:weekday|day|week|month|year)s?)|✅️?\s*(\d{4}-\d{2}-\d{2}))"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression wsRe(QStringLiteral(R"(\s+)"));
    QList<Inline> out;
    out.reserve(nodes.size());
    for (const Inline &n : nodes) {
        if (n.type != Inline::Type::Text ||
            (!n.text.contains(QStringLiteral("📅")) && !n.text.contains(QStringLiteral("🔁")) && !n.text.contains(QStringLiteral("✅")))) {
            out.append(n);
            continue;
        }
        qsizetype at = 0;
        for (auto it = dueRe.globalMatch(n.text); it.hasNext();) {
            const auto m = it.next();
            if (m.capturedStart() > at)
                out.append(Inline{.type = Inline::Type::Text, .text = n.text.mid(at, m.capturedStart() - at)});
            if (!m.captured(1).isEmpty()) {
                out.append(Inline{
                    .type = Inline::Type::Due,
                    .dueKind = DueKind::Date,
                    .date = m.captured(1),
                    .time = m.captured(2),
                });
            } else if (!m.captured(3).isEmpty()) {
                QString rule = m.captured(3).toLower();
                rule.replace(wsRe, QStringLiteral(" "));
                out.append(Inline{
                    .type = Inline::Type::Due,
                    .dueKind = DueKind::Repeat,
                    .rule = std::move(rule),
                });
            } else {
                out.append(Inline{
                    .type = Inline::Type::Due,
                    .dueKind = DueKind::Done,
                    .date = m.captured(4),
                });
            }
            at = m.capturedEnd();
        }
        if (at < n.text.size())
            out.append(Inline{.type = Inline::Type::Text, .text = n.text.mid(at)});
    }
    return out;
}

template <typename T>
bool mdSpanIsAutolink(const T *d) {
    if constexpr (requires(const T *p) { p->is_autolink; }) {
        return d && d->is_autolink != 0;
    } else {
        Q_UNUSED(d);
        return false;
    }
}

Align fromMdAlign(MD_ALIGN a) {
    switch (a) {
    case MD_ALIGN_LEFT: return Align::Left;
    case MD_ALIGN_CENTER: return Align::Center;
    case MD_ALIGN_RIGHT: return Align::Right;
    case MD_ALIGN_DEFAULT:
    default: return Align::None;
    }
}

struct Builder {
    const char *srcBuf = nullptr;
    qsizetype srcSize = 0;
    Doc doc;
    int nextTaskIndex = 0;

    // Container stack for blocks.
    enum class ContainerKind { Doc, Blockquote, List, Item, Heading, Paragraph, Code, Html, Table, TableHead, TableBody, TableRow, TableCell };
    struct Frame {
        ContainerKind kind;
        Block block; // used for Blockquote, List, Heading, Paragraph, Code, Html, Table
        Item item;   // used for Item
        QList<Inline> cellInlines; // used for TableCell
        QList<QList<Inline>> rowCells; // used for TableRow
        bool inHead = false;
        bool implicitParaOpen = false; // tight list item auto-wrapped paragraph
    };
    QList<Frame> frames;

    // Inline span stack (inside Heading, Paragraph, TableCell, or implicit tight-item Paragraph).
    enum class SpanKind { Strong, Em, Del, Code, Link, Image, Wiki };
    struct SpanFrame {
        SpanKind kind;
        Inline node;
        QString rawCode;
        QString wikiTarget;
        bool wikiHasPipe = false;
        QString wikiLabel;
        const MD_CHAR *linkHrefPtr = nullptr;
        bool permissiveAutolink = false;
    };
    QList<SpanFrame> spans;

    int linkDepth = 0;
    int codeSpanDepth = 0;

    QList<Inline> *activeInlineList() {
        if (!spans.isEmpty()) {
            // Image collects child inlines to turn into plainText alt on leave.
            return &spans.back().node.children;
        }
        if (frames.isEmpty()) return nullptr;
        Frame &f = frames.back();
        if (f.kind == ContainerKind::Heading || f.kind == ContainerKind::Paragraph)
            return &f.block.inlines;
        if (f.kind == ContainerKind::TableCell)
            return &f.cellInlines;
        if (f.kind == ContainerKind::Item) {
            if (!f.implicitParaOpen) {
                f.item.children.append(Block{.type = Block::Type::Paragraph});
                f.implicitParaOpen = true;
            }
            return &f.item.children.back().inlines;
        }
        return nullptr;
    }

    void closeImplicitParaIfOpen() {
        if (frames.isEmpty()) return;
        Frame &f = frames.back();
        if (f.kind == ContainerKind::Item && f.implicitParaOpen) {
            f.implicitParaOpen = false;
            Block &p = f.item.children.back();
            p.inlines = expandHighlights(mergeInlines(p.inlines));
        }
    }

    void appendBlockToParent(Block b) {
        if (frames.isEmpty()) {
            doc.children.append(std::move(b));
            return;
        }
        Frame &parent = frames.back();
        switch (parent.kind) {
        case ContainerKind::Doc:
            doc.children.append(std::move(b));
            break;
        case ContainerKind::Blockquote:
            parent.block.children.append(std::move(b));
            break;
        case ContainerKind::Item:
            parent.item.children.append(std::move(b));
            break;
        default:
            break;
        }
    }

    int enterBlock(MD_BLOCKTYPE type, void *detail) {
        switch (type) {
        case MD_BLOCK_DOC:
            frames.append(Frame{.kind = ContainerKind::Doc});
            break;
        case MD_BLOCK_QUOTE:
            closeImplicitParaIfOpen();
            frames.append(Frame{.kind = ContainerKind::Blockquote, .block = Block{.type = Block::Type::Blockquote}});
            break;
        case MD_BLOCK_UL: {
            closeImplicitParaIfOpen();
            const auto *d = static_cast<const MD_BLOCK_UL_DETAIL *>(detail);
            Block b;
            b.type = Block::Type::List;
            b.ordered = false;
            b.tight = d && d->is_tight != 0;
            frames.append(Frame{.kind = ContainerKind::List, .block = std::move(b)});
            break;
        }
        case MD_BLOCK_OL: {
            closeImplicitParaIfOpen();
            const auto *d = static_cast<const MD_BLOCK_OL_DETAIL *>(detail);
            Block b;
            b.type = Block::Type::List;
            b.ordered = true;
            b.start = d ? int(d->start) : 1;
            b.tight = d && d->is_tight != 0;
            frames.append(Frame{.kind = ContainerKind::List, .block = std::move(b)});
            break;
        }
        case MD_BLOCK_LI: {
            const auto *d = static_cast<const MD_BLOCK_LI_DETAIL *>(detail);
            Item it;
            if (d && d->is_task) {
                it.isTask = true;
                it.checked = d->task_mark != ' ';
                it.taskIndex = nextTaskIndex++;
            }
            frames.append(Frame{.kind = ContainerKind::Item, .item = std::move(it)});
            break;
        }
        case MD_BLOCK_HR:
            closeImplicitParaIfOpen();
            appendBlockToParent(Block{.type = Block::Type::Rule});
            break;
        case MD_BLOCK_H: {
            closeImplicitParaIfOpen();
            const auto *d = static_cast<const MD_BLOCK_H_DETAIL *>(detail);
            Block b;
            b.type = Block::Type::Heading;
            b.level = d ? std::clamp(int(d->level), 1, 6) : 1;
            frames.append(Frame{.kind = ContainerKind::Heading, .block = std::move(b)});
            break;
        }
        case MD_BLOCK_P:
            closeImplicitParaIfOpen();
            frames.append(Frame{.kind = ContainerKind::Paragraph, .block = Block{.type = Block::Type::Paragraph}});
            break;
        case MD_BLOCK_CODE: {
            closeImplicitParaIfOpen();
            const auto *d = static_cast<const MD_BLOCK_CODE_DETAIL *>(detail);
            Block b;
            b.type = Block::Type::Code;
            if (d) {
                static const QRegularExpression wsRe(QStringLiteral(R"(\s+)"));
                const QString lang = decodeAttr(d->lang).trimmed();
                b.lang = lang.section(wsRe, 0, 0);
            }
            frames.append(Frame{.kind = ContainerKind::Code, .block = std::move(b)});
            break;
        }
        case MD_BLOCK_HTML:
            closeImplicitParaIfOpen();
            frames.append(Frame{.kind = ContainerKind::Html, .block = Block{.type = Block::Type::Html}});
            break;
        case MD_BLOCK_TABLE:
            closeImplicitParaIfOpen();
            frames.append(Frame{.kind = ContainerKind::Table, .block = Block{.type = Block::Type::Table}});
            break;
        case MD_BLOCK_THEAD:
            frames.append(Frame{.kind = ContainerKind::TableHead, .inHead = true});
            break;
        case MD_BLOCK_TBODY:
            frames.append(Frame{.kind = ContainerKind::TableBody, .inHead = false});
            break;
        case MD_BLOCK_TR: {
            const bool inHead = !frames.isEmpty() && frames.back().inHead;
            frames.append(Frame{.kind = ContainerKind::TableRow, .inHead = inHead});
            break;
        }
        case MD_BLOCK_TH:
        case MD_BLOCK_TD: {
            const auto *d = static_cast<const MD_BLOCK_TD_DETAIL *>(detail);
            const bool inHead = !frames.isEmpty() && frames.back().inHead;
            if (type == MD_BLOCK_TH && frames.size() >= 3) {
                // Table frame is 3 levels up (Table -> TableHead -> TableRow).
                for (qsizetype i = frames.size() - 1; i >= 0; --i) {
                    if (frames[i].kind == ContainerKind::Table) {
                        frames[i].block.align.append(d ? fromMdAlign(d->align) : Align::None);
                        break;
                    }
                }
            }
            frames.append(Frame{.kind = ContainerKind::TableCell, .inHead = inHead});
            break;
        }
        default:
            break;
        }
        return 0;
    }

    int leaveBlock(MD_BLOCKTYPE type, void *) {
        if (frames.isEmpty()) return 0;
        switch (type) {
        case MD_BLOCK_DOC:
            frames.pop_back();
            break;
        case MD_BLOCK_QUOTE: {
            Block b = std::move(frames.back().block);
            frames.pop_back();
            appendBlockToParent(std::move(b));
            break;
        }
        case MD_BLOCK_UL:
        case MD_BLOCK_OL: {
            Block b = std::move(frames.back().block);
            frames.pop_back();
            appendBlockToParent(std::move(b));
            break;
        }
        case MD_BLOCK_LI: {
            closeImplicitParaIfOpen();
            Item it = std::move(frames.back().item);
            frames.pop_back();
            if (it.isTask) {
                for (Block &child : it.children) {
                    if (child.type == Block::Type::Paragraph)
                        child.inlines = extractDues(child.inlines);
                }
            }
            if (!frames.isEmpty() && frames.back().kind == ContainerKind::List)
                frames.back().block.items.append(std::move(it));
            break;
        }
        case MD_BLOCK_HR:
            break;
        case MD_BLOCK_H: {
            Block b = std::move(frames.back().block);
            frames.pop_back();
            b.inlines = expandHighlights(mergeInlines(b.inlines));
            b.slug = slug(plainText(b.inlines));
            appendBlockToParent(std::move(b));
            break;
        }
        case MD_BLOCK_P: {
            Block b = std::move(frames.back().block);
            frames.pop_back();
            b.inlines = expandHighlights(mergeInlines(b.inlines));
            appendBlockToParent(std::move(b));
            break;
        }
        case MD_BLOCK_CODE:
        case MD_BLOCK_HTML: {
            Block b = std::move(frames.back().block);
            frames.pop_back();
            while (b.text.endsWith(u'\n')) b.text.chop(1);
            appendBlockToParent(std::move(b));
            break;
        }
        case MD_BLOCK_TABLE: {
            Block b = std::move(frames.back().block);
            frames.pop_back();
            appendBlockToParent(std::move(b));
            break;
        }
        case MD_BLOCK_THEAD:
        case MD_BLOCK_TBODY:
            frames.pop_back();
            break;
        case MD_BLOCK_TR: {
            const bool inHead = frames.back().inHead;
            QList<QList<Inline>> row = std::move(frames.back().rowCells);
            frames.pop_back();
            for (qsizetype i = frames.size() - 1; i >= 0; --i) {
                if (frames[i].kind == ContainerKind::Table) {
                    if (inHead) frames[i].block.head = std::move(row);
                    else frames[i].block.rows.append(std::move(row));
                    break;
                }
            }
            break;
        }
        case MD_BLOCK_TH:
        case MD_BLOCK_TD: {
            QList<Inline> cell = expandHighlights(mergeInlines(frames.back().cellInlines));
            frames.pop_back();
            if (!frames.isEmpty() && frames.back().kind == ContainerKind::TableRow)
                frames.back().rowCells.append(std::move(cell));
            break;
        }
        default:
            break;
        }
        return 0;
    }

    int enterSpan(MD_SPANTYPE type, void *detail) {
        switch (type) {
        case MD_SPAN_EM:
            spans.append(SpanFrame{.kind = SpanKind::Em, .node = Inline{.type = Inline::Type::Em}});
            break;
        case MD_SPAN_STRONG:
            spans.append(SpanFrame{.kind = SpanKind::Strong, .node = Inline{.type = Inline::Type::Strong}});
            break;
        case MD_SPAN_DEL:
            spans.append(SpanFrame{.kind = SpanKind::Del, .node = Inline{.type = Inline::Type::Del}});
            break;
        case MD_SPAN_CODE:
            ++codeSpanDepth;
            spans.append(SpanFrame{.kind = SpanKind::Code, .node = Inline{.type = Inline::Type::Code}});
            break;
        case MD_SPAN_A: {
            ++linkDepth;
            if (linkDepth > 1) return 0; // guard against older md4c nested autolinks
            const auto *d = static_cast<const MD_SPAN_A_DETAIL *>(detail);
            Inline n;
            n.type = Inline::Type::Link;
            bool permissive = false;
            const MD_CHAR *hrefPtr = nullptr;
            if (d) {
                n.href = decodeAttr(d->href);
                n.title = decodeAttr(d->title);
                if (srcBuf && d->href.text >= srcBuf && d->href.text <= srcBuf + srcSize) {
                    hrefPtr = d->href.text;
                    const bool angled = d->href.text > srcBuf && d->href.text[-1] == '<';
                    if (mdSpanIsAutolink(d)) permissive = !angled;
                }
            }
            n.linkKind = classifyLink(n.href, &n.id);
            spans.append(SpanFrame{.kind = SpanKind::Link, .node = std::move(n), .linkHrefPtr = hrefPtr, .permissiveAutolink = permissive});
            break;
        }
        case MD_SPAN_IMG: {
            const auto *d = static_cast<const MD_SPAN_IMG_DETAIL *>(detail);
            Inline n;
            n.type = Inline::Type::Image;
            if (d) {
                n.src = decodeAttr(d->src);
                n.title = decodeAttr(d->title);
            }
            QString resId;
            if (classifyLink(n.src, &resId) == LinkKind::Res) n.res = resId;
            spans.append(SpanFrame{.kind = SpanKind::Image, .node = std::move(n)});
            break;
        }
        case MD_SPAN_WIKILINK: {
            const auto *d = static_cast<const MD_SPAN_WIKILINK_DETAIL *>(detail);
            SpanFrame sf;
            sf.kind = SpanKind::Wiki;
            sf.node.type = Inline::Type::Wiki;
            if (d) {
                sf.wikiTarget = decodeAttr(d->target);
                if (srcBuf && d->target.text >= srcBuf && d->target.text + d->target.size < srcBuf + srcSize) {
                    sf.wikiHasPipe = *(d->target.text + d->target.size) == '|';
                }
            }
            spans.append(std::move(sf));
            break;
        }
        default:
            break;
        }
        return 0;
    }

    int leaveSpan(MD_SPANTYPE type, void *) {
        if (type == MD_SPAN_A) {
            const int prev = linkDepth--;
            if (prev > 1) return 0;
        }
        if (type == MD_SPAN_CODE) codeSpanDepth = std::max(0, codeSpanDepth - 1);
        if (spans.isEmpty()) return 0;
        SpanFrame sf = std::move(spans.back());
        spans.pop_back();
        switch (sf.kind) {
        case SpanKind::Code:
            sf.node.text = std::move(sf.rawCode);
            break;
        case SpanKind::Image:
            sf.node.children = mergeInlines(sf.node.children);
            sf.node.alt = plainText(sf.node.children);
            sf.node.children.clear();
            break;
        case SpanKind::Wiki: {
            const QString inner = sf.wikiHasPipe ? (sf.wikiTarget + u'|' + sf.wikiLabel) : sf.wikiTarget;
            const md::WikiLink w = md::parseWiki(inner);
            sf.node.target = w.target;
            sf.node.heading = w.heading;
            sf.node.alias = w.alias;
            break;
        }
        case SpanKind::Em:
        case SpanKind::Strong:
        case SpanKind::Del:
        case SpanKind::Link:
            sf.node.children = mergeInlines(sf.node.children);
            break;
        }
        // GFM §6.5: extended (bare) autolinks exclude trailing punctuation.
        QString trailingPunct;
        if (sf.kind == SpanKind::Link && sf.permissiveAutolink && sf.node.children.size() == 1 &&
            sf.node.children[0].type == Inline::Type::Text) {
            QString &label = sf.node.children[0].text;
            auto isTrail = [](QChar c) {
                return c == u'?' || c == u'!' || c == u'.' || c == u',' || c == u':' || c == u'*' || c == u'_' || c == u'~';
            };
            while (!label.isEmpty()) {
                const QChar last = label.back();
                bool strip = isTrail(last);
                if (!strip && last == u')') {
                    strip = label.count(u')') > label.count(u'(');
                }
                if (!strip) break;
                trailingPunct.prepend(last);
                label.chop(1);
                if (sf.node.href.endsWith(last)) sf.node.href.chop(1);
            }
            if (!trailingPunct.isEmpty()) sf.node.linkKind = classifyLink(sf.node.href, &sf.node.id);
        }
        if (auto *out = activeInlineList()) {
            out->append(std::move(sf.node));
            if (!trailingPunct.isEmpty()) out->append(Inline{.type = Inline::Type::Text, .text = std::move(trailingPunct)});
        }
        return 0;
    }

    int text(MD_TEXTTYPE type, const MD_CHAR *data, MD_SIZE size) {
        if (!frames.isEmpty() && (frames.back().kind == ContainerKind::Code || frames.back().kind == ContainerKind::Html)) {
            if (type == MD_TEXT_NULLCHAR) frames.back().block.text += QChar(0xFFFD);
            else frames.back().block.text += QString::fromUtf8(data, qsizetype(size));
            return 0;
        }
        if (!spans.isEmpty() && spans.back().kind == SpanKind::Code) {
            if (type == MD_TEXT_SOFTBR) spans.back().rawCode += u' ';
            else if (type == MD_TEXT_NULLCHAR) spans.back().rawCode += QChar(0xFFFD);
            else spans.back().rawCode += QString::fromUtf8(data, qsizetype(size));
            return 0;
        }
        if (!spans.isEmpty() && spans.back().kind == SpanKind::Wiki) {
            if (type == MD_TEXT_ENTITY) spans.back().wikiLabel += decodeSingleEntity(QString::fromUtf8(data, qsizetype(size)));
            else if (type == MD_TEXT_NULLCHAR) spans.back().wikiLabel += QChar(0xFFFD);
            else spans.back().wikiLabel += QString::fromUtf8(data, qsizetype(size));
            return 0;
        }
        auto *out = activeInlineList();
        if (!out) return 0;
        switch (type) {
        case MD_TEXT_NORMAL: {
            if (!spans.isEmpty() && spans.back().kind == SpanKind::Link && !spans.back().permissiveAutolink &&
                spans.back().linkHrefPtr && spans.back().linkHrefPtr == data) {
                const bool angled = srcBuf && data > srcBuf && data[-1] == '<';
                if (!angled) spans.back().permissiveAutolink = true;
            }
            if (size == 1 && data[0] == '=' && srcBuf && data > srcBuf && data < srcBuf + srcSize && data[-1] == '\\') {
                out->append(Inline{.type = Inline::Type::Text, .text = QString(kEscapedEqSentinel)});
            } else {
                out->append(Inline{.type = Inline::Type::Text, .text = QString::fromUtf8(data, qsizetype(size))});
            }
            break;
        }
        case MD_TEXT_NULLCHAR:
            out->append(Inline{.type = Inline::Type::Text, .text = QString(QChar(0xFFFD))});
            break;
        case MD_TEXT_BR:
            out->append(Inline{.type = Inline::Type::Break});
            break;
        case MD_TEXT_SOFTBR:
            out->append(Inline{.type = Inline::Type::Text, .text = QStringLiteral("\n")});
            break;
        case MD_TEXT_ENTITY:
            out->append(Inline{.type = Inline::Type::Text, .text = decodeSingleEntity(QString::fromUtf8(data, qsizetype(size)))});
            break;
        case MD_TEXT_HTML:
            out->append(Inline{.type = Inline::Type::Html, .text = QString::fromUtf8(data, qsizetype(size))});
            break;
        case MD_TEXT_CODE:
        case MD_TEXT_LATEXMATH:
            out->append(Inline{.type = Inline::Type::Text, .text = QString::fromUtf8(data, qsizetype(size))});
            break;
        }
        return 0;
    }
};

QString linkKindStr(LinkKind k) {
    switch (k) {
    case LinkKind::Url: return QStringLiteral("url");
    case LinkKind::Note: return QStringLiteral("note");
    case LinkKind::Res: return QStringLiteral("res");
    case LinkKind::Other: return QStringLiteral("other");
    case LinkKind::Unsafe: return QStringLiteral("unsafe");
    }
    return QStringLiteral("other");
}

QJsonArray inlinesToJson(const QList<Inline> &nodes);
QJsonArray blocksToJson(const QList<Block> &blocks);

QJsonObject inlineToJson(const Inline &n) {
    QJsonObject o;
    switch (n.type) {
    case Inline::Type::Text:
        o.insert(QStringLiteral("type"), QStringLiteral("text"));
        o.insert(QStringLiteral("text"), n.text);
        break;
    case Inline::Type::Strong:
        o.insert(QStringLiteral("type"), QStringLiteral("strong"));
        o.insert(QStringLiteral("children"), inlinesToJson(n.children));
        break;
    case Inline::Type::Em:
        o.insert(QStringLiteral("type"), QStringLiteral("em"));
        o.insert(QStringLiteral("children"), inlinesToJson(n.children));
        break;
    case Inline::Type::Del:
        o.insert(QStringLiteral("type"), QStringLiteral("del"));
        o.insert(QStringLiteral("children"), inlinesToJson(n.children));
        break;
    case Inline::Type::Mark:
        o.insert(QStringLiteral("type"), QStringLiteral("mark"));
        o.insert(QStringLiteral("text"), n.text);
        break;
    case Inline::Type::Code:
        o.insert(QStringLiteral("type"), QStringLiteral("code"));
        o.insert(QStringLiteral("text"), n.text);
        break;
    case Inline::Type::Break:
        o.insert(QStringLiteral("type"), QStringLiteral("break"));
        break;
    case Inline::Type::Html:
        o.insert(QStringLiteral("type"), QStringLiteral("html"));
        o.insert(QStringLiteral("text"), n.text);
        break;
    case Inline::Type::Link:
        o.insert(QStringLiteral("type"), QStringLiteral("link"));
        o.insert(QStringLiteral("kind"), linkKindStr(n.linkKind));
        o.insert(QStringLiteral("href"), n.href);
        if (!n.id.isEmpty()) o.insert(QStringLiteral("id"), n.id);
        if (!n.title.isEmpty()) o.insert(QStringLiteral("title"), n.title);
        o.insert(QStringLiteral("children"), inlinesToJson(n.children));
        break;
    case Inline::Type::Wiki:
        o.insert(QStringLiteral("type"), QStringLiteral("wiki"));
        o.insert(QStringLiteral("target"), n.target);
        if (!n.heading.isEmpty()) o.insert(QStringLiteral("heading"), n.heading);
        if (!n.alias.isEmpty()) o.insert(QStringLiteral("alias"), n.alias);
        break;
    case Inline::Type::Image:
        o.insert(QStringLiteral("type"), QStringLiteral("image"));
        o.insert(QStringLiteral("src"), n.src);
        o.insert(QStringLiteral("alt"), n.alt);
        if (!n.title.isEmpty()) o.insert(QStringLiteral("title"), n.title);
        if (!n.res.isEmpty()) o.insert(QStringLiteral("res"), n.res);
        break;
    case Inline::Type::Due:
        o.insert(QStringLiteral("type"), QStringLiteral("due"));
        switch (n.dueKind) {
        case DueKind::Date:
            o.insert(QStringLiteral("kind"), QStringLiteral("date"));
            o.insert(QStringLiteral("date"), n.date);
            if (!n.time.isEmpty()) o.insert(QStringLiteral("time"), n.time);
            break;
        case DueKind::Repeat:
            o.insert(QStringLiteral("kind"), QStringLiteral("repeat"));
            o.insert(QStringLiteral("rule"), n.rule);
            break;
        case DueKind::Done:
            o.insert(QStringLiteral("kind"), QStringLiteral("done"));
            o.insert(QStringLiteral("date"), n.date);
            break;
        }
        break;
    }
    return o;
}

QJsonArray inlinesToJson(const QList<Inline> &nodes) {
    QJsonArray arr;
    for (const Inline &n : nodes) arr.append(inlineToJson(n));
    return arr;
}

QJsonObject blockToJson(const Block &b) {
    QJsonObject o;
    switch (b.type) {
    case Block::Type::Heading:
        o.insert(QStringLiteral("type"), QStringLiteral("heading"));
        o.insert(QStringLiteral("level"), b.level);
        o.insert(QStringLiteral("slug"), b.slug);
        o.insert(QStringLiteral("children"), inlinesToJson(b.inlines));
        break;
    case Block::Type::Paragraph:
        o.insert(QStringLiteral("type"), QStringLiteral("paragraph"));
        o.insert(QStringLiteral("children"), inlinesToJson(b.inlines));
        break;
    case Block::Type::Blockquote:
        o.insert(QStringLiteral("type"), QStringLiteral("blockquote"));
        o.insert(QStringLiteral("children"), blocksToJson(b.children));
        break;
    case Block::Type::List: {
        o.insert(QStringLiteral("type"), QStringLiteral("list"));
        o.insert(QStringLiteral("ordered"), b.ordered);
        if (b.ordered) o.insert(QStringLiteral("start"), b.start);
        o.insert(QStringLiteral("tight"), b.tight);
        QJsonArray items;
        for (const Item &it : b.items) {
            QJsonObject io;
            io.insert(QStringLiteral("type"), QStringLiteral("item"));
            if (it.isTask) {
                QJsonObject to;
                to.insert(QStringLiteral("checked"), it.checked);
                to.insert(QStringLiteral("index"), it.taskIndex);
                io.insert(QStringLiteral("task"), to);
            }
            io.insert(QStringLiteral("children"), blocksToJson(it.children));
            items.append(io);
        }
        o.insert(QStringLiteral("children"), items);
        break;
    }
    case Block::Type::Code:
        o.insert(QStringLiteral("type"), QStringLiteral("code"));
        o.insert(QStringLiteral("lang"), b.lang);
        o.insert(QStringLiteral("text"), b.text);
        break;
    case Block::Type::Table: {
        o.insert(QStringLiteral("type"), QStringLiteral("table"));
        QJsonArray align;
        for (Align a : b.align) {
            switch (a) {
            case Align::Left: align.append(QStringLiteral("left")); break;
            case Align::Center: align.append(QStringLiteral("center")); break;
            case Align::Right: align.append(QStringLiteral("right")); break;
            case Align::None: align.append(QJsonValue::Null); break;
            }
        }
        o.insert(QStringLiteral("align"), align);
        QJsonArray head;
        for (const auto &cell : b.head) head.append(inlinesToJson(cell));
        o.insert(QStringLiteral("head"), head);
        QJsonArray rows;
        for (const auto &row : b.rows) {
            QJsonArray r;
            for (const auto &cell : row) r.append(inlinesToJson(cell));
            rows.append(r);
        }
        o.insert(QStringLiteral("rows"), rows);
        break;
    }
    case Block::Type::Rule:
        o.insert(QStringLiteral("type"), QStringLiteral("rule"));
        break;
    case Block::Type::Html:
        o.insert(QStringLiteral("type"), QStringLiteral("html"));
        o.insert(QStringLiteral("text"), b.text);
        break;
    }
    return o;
}

QJsonArray blocksToJson(const QList<Block> &blocks) {
    QJsonArray arr;
    for (const Block &b : blocks) arr.append(blockToJson(b));
    return arr;
}

} // namespace

QString decodeEntities(const QString &s) {
    if (!s.contains(u'&')) return s;
    static const QRegularExpression re(QStringLiteral(R"(&(#\d{1,7}|#[xX][0-9a-fA-F]{1,6}|[A-Za-z][A-Za-z0-9]{1,31});)"));
    QString out;
    qsizetype last = 0;
    for (auto it = re.globalMatch(s); it.hasNext();) {
        const auto m = it.next();
        out += s.mid(last, m.capturedStart() - last);
        out += decodeSingleEntity(m.captured(0));
        last = m.capturedEnd();
    }
    if (last == 0) return s;
    out += s.mid(last);
    return out;
}

LinkKind classifyLink(const QString &href, QString *id) {
    if (id) id->clear();
    static const QRegularExpression noteRe(QStringLiteral(R"(^ivy://note/([A-Za-z0-9_-]{8,64})$)"));
    static const QRegularExpression resRe(QStringLiteral(R"(^ivy://res/([A-Za-z0-9_-]{8,64})$)"));
    static const QRegularExpression urlRe(QStringLiteral(R"(^(?:https?:|mailto:|tel:))"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression schemeRe(QStringLiteral(R"(^[a-z][a-z0-9+.-]*:)"), QRegularExpression::CaseInsensitiveOption);
    if (const auto m = noteRe.match(href); m.hasMatch()) {
        if (id) *id = m.captured(1);
        return LinkKind::Note;
    }
    if (const auto m = resRe.match(href); m.hasMatch()) {
        if (id) *id = m.captured(1);
        return LinkKind::Res;
    }
    if (urlRe.match(href).hasMatch()) return LinkKind::Url;
    if (schemeRe.match(href).hasMatch()) return LinkKind::Unsafe;
    return LinkKind::Other;
}

QString plainText(const QList<Inline> &nodes) {
    QString out;
    for (const Inline &n : nodes) {
        switch (n.type) {
        case Inline::Type::Text:
        case Inline::Type::Code:
        case Inline::Type::Mark:
            out += n.text;
            break;
        case Inline::Type::Strong:
        case Inline::Type::Em:
        case Inline::Type::Del:
        case Inline::Type::Link:
            out += plainText(n.children);
            break;
        case Inline::Type::Wiki:
            out += n.alias.isEmpty() ? n.target : n.alias;
            break;
        case Inline::Type::Image:
            out += n.alt;
            break;
        case Inline::Type::Break:
            out += u'\n';
            break;
        case Inline::Type::Html:
        case Inline::Type::Due:
            break;
        }
    }
    return out;
}

QString slug(const QString &text) {
    static const QRegularExpression tags(QStringLiteral("<[^>]+>"));
    static const QRegularExpression spaces(QStringLiteral(R"(\s+)"));
    QString s = text.toLower().trimmed();
    s.remove(tags);
    QString kept;
    kept.reserve(s.size());
    for (char32_t c : s.toUcs4()) {
        if (QChar::isLetterOrNumber(c) || QChar::isSpace(c) || c == U'-')
            kept += QString::fromUcs4(&c, 1);
    }
    kept.replace(spaces, QStringLiteral("-"));
    return kept;
}

Frontmatter parseFrontmatter(const QString &src) {
    static const QRegularExpression openRe(QStringLiteral(R"(^---[ \t]*\r?\n)"));
    static const QRegularExpression closeRe(QStringLiteral(R"(^(?:---|\.\.\.)[ \t]*\r?$)"));
    static const QRegularExpression itemRe(QStringLiteral(R"(^\s*-\s+(.*)$)"));
    static const QRegularExpression kvRe(QStringLiteral(R"(^([^\s:#][^:]*?)\s*:(?:\s+(.*))?$)"));
    if (!openRe.match(src).hasMatch()) return {};
    const QStringList lines = src.split(u'\n');
    qsizetype end = -1;
    const qsizetype limit = std::min<qsizetype>(lines.size(), 300);
    for (qsizetype i = 1; i < limit; ++i) {
        if (closeRe.match(lines[i]).hasMatch()) {
            end = i;
            break;
        }
    }
    if (end < 0) return {};

    QHash<QString, QStringList> listVals;
    QHash<QString, QString> scalarVals;
    QHash<QString, bool> isList;
    QStringList keys;
    QString current;

    for (qsizetype i = 1; i < end; ++i) {
        QString line = lines[i];
        if (line.endsWith(u'\r')) line.chop(1);
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(u'#')) continue;
        if (const auto im = itemRe.match(line); im.hasMatch() && !current.isEmpty()) {
            if (!isList.value(current)) {
                QStringList arr;
                const QString prev = scalarVals.value(current);
                if (!prev.isEmpty()) arr << prev;
                listVals[current] = arr;
                isList[current] = true;
            }
            listVals[current] << scalarProp(im.captured(1));
            continue;
        }
        const auto km = kvRe.match(line);
        if (!km.hasMatch()) continue;
        current = km.captured(1).trimmed();
        const QString raw = km.captured(2).trimmed();
        if (!keys.contains(current)) keys << current;
        if (raw.startsWith(u'[') && raw.endsWith(u']')) {
            isList[current] = true;
            listVals[current] = listProp(raw);
        } else {
            isList[current] = false;
            scalarVals[current] = raw.isEmpty() ? QString() : scalarProp(raw);
        }
    }

    Frontmatter fm;
    fm.found = true;
    for (const QString &k : keys) {
        const QString val = isList.value(k) ? listVals.value(k).join(QStringLiteral(", ")) : scalarVals.value(k);
        fm.properties.append(Property{k, val});
    }
    qsizetype to = 0;
    for (qsizetype i = 0; i <= end; ++i) to += lines[i].size() + 1;
    fm.bodyOffset = std::min(to, src.size());
    return fm;
}

// The md4c dialect of parseNote; taskLines must parse the same way.
constexpr unsigned kParseFlags = MD_FLAG_PERMISSIVEAUTOLINKS | MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_WIKILINKS;

Doc parseNote(const QString &src) {
    if (notelock::isEncrypted(src)) {
        Doc d;
        d.version = kVersion;
        d.locked = true;
        return d;
    }
    const Frontmatter fm = parseFrontmatter(src);
    QString body = fm.found ? src.mid(fm.bodyOffset) : src;
    body.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    body.replace(u'\r', u'\n');
    body = md::separateTables(body);

    const QByteArray utf8 = body.toUtf8();
    Builder builder;
    builder.srcBuf = utf8.constData();
    builder.srcSize = utf8.size();
    builder.doc.version = kVersion;
    builder.doc.properties = fm.properties;

    MD_PARSER parser{};
    parser.flags = kParseFlags;
    parser.enter_block = [](MD_BLOCKTYPE t, void *d, void *u) { return static_cast<Builder *>(u)->enterBlock(t, d); };
    parser.leave_block = [](MD_BLOCKTYPE t, void *d, void *u) { return static_cast<Builder *>(u)->leaveBlock(t, d); };
    parser.enter_span = [](MD_SPANTYPE t, void *d, void *u) { return static_cast<Builder *>(u)->enterSpan(t, d); };
    parser.leave_span = [](MD_SPANTYPE t, void *d, void *u) { return static_cast<Builder *>(u)->leaveSpan(t, d); };
    parser.text = [](MD_TEXTTYPE t, const MD_CHAR *s, MD_SIZE n, void *u) { return static_cast<Builder *>(u)->text(t, s, n); };

    md_parse(utf8.constData(), MD_SIZE(utf8.size()), &parser, &builder);
    return std::move(builder.doc);
}

QList<int> taskLines(const QString &src) {
    if (notelock::isEncrypted(src)) return {};
    // Parse exactly what parseNote parses, then map lines back to the note.
    QString text = src;
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(u'\r', u'\n');
    const Frontmatter fm = parseFrontmatter(text);
    const int fmLines = fm.found ? int(text.left(fm.bodyOffset).count(u'\n')) : 0;
    const QString body = fm.found ? text.mid(fm.bodyOffset) : text;
    const QString parsed = md::separateTables(body);

    // separateTables only inserts empty lines (before a table that follows a
    // paragraph), so a greedy walk maps each parsed line to its body line.
    const QStringList from = body.split(u'\n'), to = parsed.split(u'\n');
    QList<int> lineOf;
    lineOf.reserve(to.size());
    for (qsizetype j = 0, i = 0; j < to.size(); ++j) {
        if (i < from.size() && (!to[j].isEmpty() || from[i].isEmpty())) lineOf << int(i++);
        else lineOf << int(std::min(i, from.size() - 1));
    }

    struct Found { QList<qsizetype> offsets; } found;
    MD_PARSER parser{};
    parser.flags = kParseFlags;
    parser.enter_block = [](MD_BLOCKTYPE type, void *detail, void *data) -> int {
        if (type == MD_BLOCK_LI) {
            const auto &li = *static_cast<MD_BLOCK_LI_DETAIL *>(detail);
            if (li.is_task) static_cast<Found *>(data)->offsets << qsizetype(li.task_mark_offset);
        }
        return 0;
    };
    parser.leave_block = [](MD_BLOCKTYPE, void *, void *) { return 0; };
    parser.enter_span = [](MD_SPANTYPE, void *, void *) { return 0; };
    parser.leave_span = [](MD_SPANTYPE, void *, void *) { return 0; };
    parser.text = [](MD_TEXTTYPE, const MD_CHAR *, MD_SIZE, void *) { return 0; };
    const QByteArray utf8 = parsed.toUtf8();
    md_parse(utf8.constData(), MD_SIZE(utf8.size()), &parser, &found);

    QList<int> out;
    out.reserve(found.offsets.size());
    qsizetype at = 0;
    int line = 0;
    for (const qsizetype offset : found.offsets) {
        // Offsets come in source order (parents before their children).
        for (; at < offset && at < utf8.size(); ++at)
            if (utf8[at] == '\n') ++line;
        out << fmLines + lineOf.value(line, line);
    }
    return out;
}

QJsonObject toJson(const Doc &doc) {
    QJsonObject o;
    o.insert(QStringLiteral("type"), QStringLiteral("doc"));
    o.insert(QStringLiteral("version"), doc.version);
    if (doc.locked) o.insert(QStringLiteral("locked"), true);
    if (!doc.locked && !doc.properties.isEmpty()) {
        QJsonArray props;
        for (const Property &p : doc.properties) {
            QJsonObject po;
            po.insert(QStringLiteral("key"), p.key);
            po.insert(QStringLiteral("value"), p.value);
            props.append(po);
        }
        o.insert(QStringLiteral("properties"), props);
    }
    o.insert(QStringLiteral("children"), blocksToJson(doc.children));
    return o;
}

} // namespace ast
