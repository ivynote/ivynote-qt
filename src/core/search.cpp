#include "core/search.h"

#include "core/markdown.h"
#include "core/models.h"
#include "core/notelock.h"

#include <QHash>
#include <QRegularExpression>
#include <algorithm>
#include <optional>
#include <utility>

namespace {

int occurrences(const QString &s, const QString &t) {
    int n = 0;
    for (qsizetype i = s.indexOf(t); i >= 0; i = s.indexOf(t, i + t.size())) n++;
    return n;
}

struct CachedText {
    QString title, body; // the note's own strings, to tell when they change
    QString lowerTitle, lowerBody;
    bool sealed = false;
    std::optional<std::pair<QString, QString>> plain; // excerpt and its lower case, built on demand
};

// True when both strings share one buffer: the note's text has not been
// replaced since it was cached (the cache holds a reference, so the buffer
// cannot be freed and reused).
bool sameData(const QString &a, const QString &b) {
    return a.size() == b.size() && (a.constData() == b.constData() || a == b);
}

void snippetFor(const QString &plain, const QString &lower, const QStringList &terms, SearchHit &hit) {
    const int width = 80;
    qsizetype pos = -1;
    for (const QString &t : terms) {
        const qsizetype i = lower.indexOf(t);
        if (i >= 0 && (pos < 0 || i < pos)) pos = i;
    }
    const qsizetype start = pos < 0 ? 0 : std::max<qsizetype>(0, pos - 20);
    QString s = plain.mid(start, width);
    if (start > 0) s.prepend(QStringLiteral("…"));
    if (start + width < plain.size()) s.append(QStringLiteral("…"));
    const QString sl = s.toLower();
    for (const QString &t : terms)
        for (qsizetype i = sl.indexOf(t); i >= 0; i = sl.indexOf(t, i + t.size()))
            hit.marks.append({int(i), int(i + t.size())});
    std::sort(hit.marks.begin(), hit.marks.end());
    hit.snippet = s;
}

} // namespace

QList<SearchHit> searchNotes(const QList<const Note *> &notes, const QString &query, qint64 now, int limit) {
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    const QStringList terms = query.toLower().split(ws, Qt::SkipEmptyParts);
    QList<SearchHit> hits;
    if (terms.isEmpty()) return hits;
    // Search runs on every keystroke: lower-cased text is cached per note and
    // reused while the note's title and body are unchanged, and entries for
    // notes that are gone drop out on the next search.
    static QHash<QString, CachedText> cache;
    QHash<QString, CachedText> next;
    next.reserve(notes.size());
    for (const Note *n : notes) {
        if (n->trashed() || n->deleted) continue;
        CachedText c = cache.take(n->id);
        if (!sameData(c.title, n->title) || !sameData(c.body, n->body)) {
            c.title = n->title;
            c.body = n->body;
            c.lowerTitle = n->title.toLower();
            // A protected note's body is ciphertext: search matches its title only.
            c.sealed = notelock::isEncrypted(n->body);
            c.lowerBody = c.sealed ? QString() : n->body.toLower();
            c.plain.reset();
        }
        const QString &title = c.lowerTitle;
        const QString &body = c.lowerBody;
        double score = 0;
        bool ok = true;
        for (const QString &t : terms) {
            const bool inTitle = title.contains(t);
            const bool inBody = !body.isEmpty() && body.contains(t);
            if (!inTitle && !inBody) {
                ok = false;
                break;
            }
            if (inTitle) score += title == t ? 12 : title.startsWith(t) ? 8 : 5;
            if (inBody) score += 1 + std::min(3.0, occurrences(body, t) / 2.0);
        }
        if (ok) {
            score += std::max(0.0, 1.0 - double(now - n->updatedAt) / (365.0 * 86400000.0));
            SearchHit hit;
            hit.note = n;
            hit.score = score;
            hits << hit;
        }
        next.insert(n->id, std::move(c));
    }
    cache = std::move(next);
    std::sort(hits.begin(), hits.end(), [](const SearchHit &a, const SearchHit &b) {
        if (a.score != b.score) return a.score > b.score;
        return a.note->updatedAt > b.note->updatedAt;
    });
    if (hits.size() > limit) hits.resize(limit);
    // Snippets need the markdown stripped, which is the costly part: only the
    // hits that are shown get one, and the stripped text is cached too.
    for (SearchHit &hit : hits) {
        CachedText &c = cache[hit.note->id];
        if (c.sealed) continue;
        if (!c.plain) {
            const QString plain = md::excerpt(c.body, -1);
            c.plain = std::make_pair(plain, plain.toLower());
        }
        snippetFor(c.plain->first, c.plain->second, terms, hit);
    }
    return hits;
}
