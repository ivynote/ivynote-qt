#include "core/order.h"

#include "core/models.h"

#include <QSet>
#include <algorithm>
#include <optional>

namespace {

// The smallest gap left between two notes; below it the neighbours move apart.
constexpr double kMinGap = 1.0 / 1024;

void spread(const QList<const Note *> &rest, const QList<const Note *> &run, int at, QHash<QString, double> *out) {
    QList<const Note *> line;
    if (at > 0) line << rest[at - 1];
    line << run;
    if (at < rest.size()) line << rest[at];
    bool placed = true;
    for (int i = 1; placed && i < line.size(); ++i) placed = compareManual(*line[i - 1], *line[i]) < 0;
    if (placed) return;

    int l = at - 1;
    int r = at;
    QList<const Note *> block = run;
    for (bool left = true;; left = !left) {
        std::optional<double> lo, hi;
        if (l >= 0) lo = orderKey(*rest[l]);
        if (r < rest.size()) hi = orderKey(*rest[r]);
        const int n = int(block.size());
        if (!lo || !hi || (*hi - *lo) / (n + 1) >= kMinGap) {
            const double first = lo ? *lo : orderKey(*block[0]) - 1;
            for (int i = 0; i < n; ++i) {
                double key;
                if (lo && hi) key = *lo + ((*hi - *lo) / (n + 1)) * (i + 1);
                else if (hi) key = *hi - (n - i);
                else key = first + 1 + i;
                // 0 means "never placed"; anything this close to it sorts the same.
                out->insert(block[i]->id, key != 0 ? key : kMinGap / 4);
            }
            return;
        }
        // No room, as between notes imported with one and the same date: the
        // neighbours join in, from either side in turn, until there is.
        if (left) block.prepend(rest[l--]);
        else block.append(rest[r++]);
    }
}

} // namespace

double orderKey(const Note &n) { return n.sort != 0 ? n.sort : -double(n.createdAt); }

int compareManual(const Note &a, const Note &b) {
    const double x = orderKey(a), y = orderKey(b);
    if (x != y) return x < y ? -1 : 1;
    return a.id.compare(b.id);
}

QHash<QString, double> placeNotes(const QList<const Note *> &list, const QList<const Note *> &moved, int index) {
    QHash<QString, double> out;
    QSet<QString> ids;
    for (const Note *n : moved) ids.insert(n->id);
    for (const bool pinned : {true, false}) {
        QList<const Note *> run, rest;
        for (const Note *n : moved)
            if (n->pinned == pinned) run << n;
        if (run.isEmpty()) continue;
        std::sort(run.begin(), run.end(), [](const Note *a, const Note *b) { return compareManual(*a, *b) < 0; });
        int at = 0;
        for (int i = 0; i < list.size(); ++i) {
            if (list[i]->pinned != pinned || ids.contains(list[i]->id)) continue;
            rest << list[i];
            if (i < index) at++;
        }
        spread(rest, run, at, &out);
    }
    return out;
}

int stepIndex(const QList<const Note *> &list, const QString &id, int by) {
    for (int i = 0; i < list.size(); ++i) {
        if (list[i]->id != id) continue;
        const int o = i + by;
        if (o < 0 || o >= list.size() || list[o]->pinned != list[i]->pinned) return -1;
        return by < 0 ? i - 1 : i + 2;
    }
    return -1;
}
