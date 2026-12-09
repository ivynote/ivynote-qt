// A small, language-tolerant tokenizer for code blocks. The live editor and
// the rendered preview both color code with it, so a block looks the same
// whether the cursor is in it or not. It works line by line and never
// changes text: it only reports spans.
#pragma once

#include <QList>
#include <QString>

namespace code {

enum Token { Plain, Keyword, Type, String, Number, Comment, Function };

struct Span {
    int start = 0;
    int length = 0;
    Token token = Plain;
};

// Language from a fence's info string ("```cpp title" -> "cpp"), lower case.
QString fenceLanguage(const QString &fenceLine);
// Spans of one code line. `lang` is a fence language ("" when unknown).
QList<Span> tokenize(const QString &line, const QString &lang);
// Escaped HTML of one line with <span class="sx-…"> around tokens.
QString highlightHtml(const QString &line, const QString &lang);
const char *cssClass(Token t); // "sx-k", "sx-t", …

} // namespace code
