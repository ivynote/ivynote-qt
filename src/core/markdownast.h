// Ivynote Markdown AST v1 (spec/render/README.md).
// Built directly from md4c's event stream and normalized to match the shared
// fixtures in spec/render/fixtures/.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

namespace ast {

inline constexpr int kVersion = 1;

enum class Align { None, Left, Center, Right };
enum class LinkKind { Url, Note, Res, Other, Unsafe };
enum class DueKind { Date, Repeat, Done };

struct Inline {
    enum class Type { Text, Strong, Em, Del, Mark, Code, Break, Html, Link, Wiki, Image, Due };

    Type type = Type::Text;
    QString text; // Text, Mark, Code, Html
    QList<Inline> children; // Strong, Em, Del, Link

    // Link
    LinkKind linkKind = LinkKind::Other;
    QString href;
    QString id;    // Note / Res id
    QString title; // Link / Image optional title

    // Wiki
    QString target;
    QString heading;
    QString alias;

    // Image
    QString src;
    QString alt;
    QString res; // ivy://res/<id> id

    // Due
    DueKind dueKind = DueKind::Date;
    QString date;
    QString time;
    QString rule;
};

struct Block;

struct Item {
    bool isTask = false;
    bool checked = false;
    int taskIndex = -1;
    QList<Block> children;
};

struct Block {
    enum class Type { Heading, Paragraph, Blockquote, List, Code, Table, Rule, Html };

    Type type = Type::Paragraph;
    int level = 1; // Heading 1-6
    QString slug;  // Heading
    QList<Inline> inlines; // Heading, Paragraph
    QList<Block> children; // Blockquote

    // List
    bool ordered = false;
    int start = 1;
    bool tight = true;
    QList<Item> items;

    // Code / Html
    QString lang;
    QString text;

    // Table
    QList<Align> align;
    QList<QList<Inline>> head;
    QList<QList<QList<Inline>>> rows;
};

struct Property {
    QString key;
    QString value;
};

struct Doc {
    int version = kVersion;
    bool locked = false;
    QList<Property> properties;
    QList<Block> children;
};

struct Frontmatter {
    QList<Property> properties;
    qsizetype bodyOffset = 0;
    bool found = false;
};

// Parses YAML front matter (spec §2.1 / properties.ts subset).
Frontmatter parseFrontmatter(const QString &src);

// Parses a note body into the normalized Ivynote AST v1.
Doc parseNote(const QString &src);

// The 0-based source line of each task, in taskIndex order (spec §2.4.7).
// Lines count from the top of the whole note, front matter included, so a
// toggle by index edits the line the AST numbered.
QList<int> taskLines(const QString &src);

// Serializes the AST to the spec's canonical JSON shape (spec §2).
QJsonObject toJson(const Doc &doc);

// Plain text of inline nodes (slug source and image alt text).
QString plainText(const QList<Inline> &nodes);

// Heading anchor slug (spec §2.4 rule 9).
QString slug(const QString &text);

// Classifies a link href and extracts the note/res id when applicable.
LinkKind classifyLink(const QString &href, QString *id = nullptr);

// Decodes numeric and named HTML character references (spec §2.4 rule 4).
QString decodeEntities(const QString &s);

} // namespace ast
