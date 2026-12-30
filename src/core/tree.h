// The shelf is one tree flattened into rows: pinned, notebooks with their
// notes, root notes, tags and the trash (guide 11.2, web tree.ts).
#pragma once

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

struct Note;
struct Folder;
struct Tag;

enum class SortBy { Updated, Created, Title, Manual }; // stored as numbers: append only
enum class SortDir { Asc, Desc };

// The order a key starts with: names A to Z, dates newest first.
SortDir defaultSortDir(SortBy by);

struct TreeRow {
    enum Kind { Group, Heading, Create, FolderRow, TagRow, NoteRow, More };
    QString key;    // unique; folders and groups use it as their expansion key
    Kind kind = NoteRow;
    int depth = 0;
    QString parent; // key of the enclosing branch
    QString label;  // group/heading: an i18n source string
    QString icon;
    int count = 0;
    bool expandable = false;
    bool open = false;
    bool gap = false;
    bool trash = false;       // a note row inside the trash
    bool late = false;        // past the first page: loaded while scrolling, shown without a fade
    QString dropFolder;       // notebook a drop files into; "\x01" = not a target
    const Folder *folder = nullptr;
    const Tag *tag = nullptr;
    const Note *note = nullptr;
};

inline const QString kNoDrop = QStringLiteral("\x01");
constexpr int kTreePage = 100; // notes loaded per branch at a time; a More row stands for the rest

struct TreeInput {
    QList<const Folder *> folders;
    QList<const Note *> notes;
    QList<const Tag *> tags;
    QSet<QString> expanded;
    SortBy sortBy = SortBy::Updated;
    SortDir sortDir = SortDir::Desc;
    QHash<QString, int> limits; // branch key -> notes shown
};

QList<const Note *> sortNotes(QList<const Note *> list, SortBy by, SortDir dir, bool trash = false);
// The live notes of a branch of the tree, by its key, in no particular order.
QList<const Note *> branchNotes(const QString &branch, const QList<const Note *> &notes, const QList<const Folder *> &folders);
QList<const Folder *> sortFolders(QList<const Folder *> list);
QHash<QString, int> folderTotals(const QList<const Folder *> &folders, const QList<const Note *> &notes);
QList<TreeRow> buildTree(const TreeInput &in);
// The row to keep still while the tree changes around it: the first visible
// one that moved only as far as most of its neighbours did, so not a note that
// was just edited and jumped to the top. Empty when none is left.
QString anchorRow(const QStringList &before, const QStringList &after, const QStringList &visible);
