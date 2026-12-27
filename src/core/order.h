// The manual order of notes (guide 6.13, web order.ts). Each note carries one
// number, `sort`; a note nobody has placed yet stands at minus its creation
// time, so new notes open the list without anything being written. Moving a
// note gives it a number between its new neighbours, so as a rule only that
// note is synced. Every client must compute this the same way.
#pragma once

#include <QHash>
#include <QList>
#include <QString>

struct Note;

double orderKey(const Note &n);
// < 0 when a comes before b; ids settle ties.
int compareManual(const Note &a, const Note &b);

// The numbers to write so that `moved` lands at `index` of `list`: the whole
// branch in its manual order, which may contain the moved notes or not. Pinned
// notes stay above the others. Empty when nothing has to change.
QHash<QString, double> placeNotes(const QList<const Note *> &list, const QList<const Note *> &moved, int index);

// Where a note goes when moved one place up (-1) or down (1), as an index for
// placeNotes; -1 at the end of the line.
int stepIndex(const QList<const Note *> &list, const QString &id, int by);
