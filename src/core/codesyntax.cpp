#include "core/codesyntax.h"

#include <QSet>

namespace code {

namespace {

enum class CommentStyle { Slash, Hash, Dash, None, Unknown };

CommentStyle commentStyle(const QString &lang) {
    static const QSet<QString> hash{"python", "py", "sh", "bash", "zsh", "shell", "console", "fish", "ruby", "rb", "yaml", "yml",
                                    "toml", "perl", "pl", "r", "makefile", "make", "cmake", "dockerfile", "docker", "ini", "conf",
                                    "powershell", "ps1", "nim", "elixir", "ex", "julia", "coffee", "properties", "gitignore", "nginx"};
    static const QSet<QString> dash{"sql", "lua", "haskell", "hs", "elm", "ada", "vhdl"};
    static const QSet<QString> none{"text", "txt", "plain", "plaintext", "md", "markdown", "html", "xml", "svg", "csv", "diff", "json"};
    if (lang.isEmpty()) return CommentStyle::Unknown;
    if (hash.contains(lang)) return CommentStyle::Hash;
    if (dash.contains(lang)) return CommentStyle::Dash;
    if (none.contains(lang)) return CommentStyle::None;
    return CommentStyle::Slash;
}

bool plainLanguage(const QString &lang) {
    static const QSet<QString> plain{"text", "txt", "plain", "plaintext", "md", "markdown", "csv", "diff", "log"};
    return plain.contains(lang);
}

bool markupLanguage(const QString &lang) {
    static const QSet<QString> markup{"html", "xml", "svg", "vue", "jsx", "tsx"};
    return markup.contains(lang);
}

const QSet<QString> &keywords() {
    static const QSet<QString> k{
        // C family, Java, C#, JavaScript, TypeScript, Go, Rust, Swift, Kotlin, PHP
        "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return", "goto", "try", "catch",
        "finally", "throw", "throws", "new", "delete", "class", "struct", "enum", "union", "interface", "namespace", "using",
        "public", "private", "protected", "static", "const", "constexpr", "consteval", "volatile", "virtual", "override", "final",
        "extern", "inline", "template", "typename", "typedef", "operator", "friend", "explicit", "mutable", "this", "self", "super",
        "import", "export", "from", "package", "module", "extends", "implements", "abstract", "sealed", "async", "await", "yield",
        "function", "func", "fn", "fun", "def", "lambda", "let", "var", "val", "mut", "impl", "trait", "pub", "crate", "use", "mod",
        "match", "where", "as", "in", "is", "of", "instanceof", "typeof", "sizeof", "decltype", "auto", "go", "defer", "chan",
        "select", "type", "true", "false", "null", "nullptr", "nil", "None", "True", "False", "undefined", "NaN", "and", "or", "not",
        "elif", "except", "raise", "with", "pass", "global", "nonlocal", "assert", "del", "print", "echo", "then", "fi", "esac",
        "done", "end", "begin", "unless", "until", "loop", "local", "require", "include", "define", "ifdef", "ifndef", "endif",
        "pragma", "signals", "slots", "emit", "Q_OBJECT", "when", "object", "companion", "data", "suspend", "guard", "init",
        "deinit", "extension", "protocol", "some", "any", "readonly", "declare", "keyof", "satisfies", "unsafe", "dyn", "ref",
        "move", "static_cast", "dynamic_cast", "reinterpret_cast", "const_cast", "noexcept", "co_await", "co_return", "co_yield",
        // SQL (matched case-insensitively below)
        "select", "insert", "update", "into", "values", "set", "where", "join", "left", "right", "inner", "outer", "on", "group",
        "order", "by", "having", "limit", "offset", "create", "table", "drop", "alter", "index", "primary", "key", "foreign",
        "references", "distinct", "union", "all", "exists", "between", "like", "asc", "desc", "count", "view", "returning"};
    return k;
}

const QSet<QString> &builtinTypes() {
    static const QSet<QString> t{"int", "long", "short", "char", "float", "double", "void", "bool", "boolean", "byte", "string",
                                 "String", "str", "unsigned", "signed", "size_t", "ssize_t", "qreal", "qint64", "quint32",
                                 "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t", "i8",
                                 "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32", "u64", "u128", "usize", "f32", "f64",
                                 "uint", "rune", "error", "object", "number", "bigint", "symbol", "never", "unknown", "list",
                                 "dict", "tuple", "Vec", "Option", "Result", "Box", "Some", "Ok", "Err", "integer", "varchar",
                                 "text", "real", "Int", "Double", "Float", "Bool", "Any", "Unit"};
    return t;
}

bool identStart(QChar c) { return c.isLetter() || c == u'_' || c == u'$'; }
bool identPart(QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u'$'; }

} // namespace

QString fenceLanguage(const QString &fenceLine) {
    QString s = fenceLine.trimmed();
    int i = 0;
    while (i < s.size() && (s[i] == u'`' || s[i] == u'~')) ++i;
    s = s.mid(i).trimmed();
    if (s.startsWith(u'{')) s = s.mid(1);
    int end = 0;
    while (end < s.size() && !s[end].isSpace() && s[end] != u'{' && s[end] != u'}' && s[end] != u',') ++end;
    s = s.left(end).toLower();
    if (s.startsWith(QLatin1String("language-"))) s = s.mid(9);
    if (s.startsWith(u'.')) s = s.mid(1);
    return s;
}

QList<Span> tokenize(const QString &line, const QString &lang) {
    QList<Span> out;
    if (line.isEmpty() || plainLanguage(lang)) return out;
    const CommentStyle comments = commentStyle(lang);
    const bool markup = markupLanguage(lang);
    const bool sql = lang == QLatin1String("sql");
    const bool json = lang == QLatin1String("json") || lang == QLatin1String("jsonc");
    const int n = int(line.size());
    auto push = [&](int s, int len, Token t) {
        if (len > 0) out.append({s, len, t});
    };
    int i = 0;
    while (i < n) {
        const QChar c = line[i];
        // Comments run to the end of the line.
        const bool lineStart = line.left(i).trimmed().isEmpty();
        const bool slash = c == u'/' && i + 1 < n && line[i + 1] == u'/' && (i == 0 || line[i - 1] != u':');
        if ((comments == CommentStyle::Slash || comments == CommentStyle::Unknown) && slash) {
            push(i, n - i, Comment);
            break;
        }
        if ((comments == CommentStyle::Slash || comments == CommentStyle::Unknown) && c == u'/' && i + 1 < n && line[i + 1] == u'*') {
            const int close = int(line.indexOf(QLatin1String("*/"), i + 2));
            const int end = close < 0 ? n : close + 2;
            push(i, end - i, Comment);
            i = end;
            continue;
        }
        if (comments == CommentStyle::Slash && lineStart && c == u'*' &&
            (i + 1 >= n || line[i + 1] == u' ' || line[i + 1] == u'/')) {
            // The middle lines of a /* … */ block.
            push(i, n - i, Comment);
            break;
        }
        if (c == u'#' && (comments == CommentStyle::Hash || (comments == CommentStyle::Unknown && lineStart)) &&
            (i == 0 || line[i - 1].isSpace())) {
            push(i, n - i, Comment);
            break;
        }
        if (comments == CommentStyle::Dash && c == u'-' && i + 1 < n && line[i + 1] == u'-') {
            push(i, n - i, Comment);
            break;
        }
        if (markup && c == u'<' && line.mid(i, 4) == QLatin1String("<!--")) {
            const int close = int(line.indexOf(QLatin1String("-->"), i + 4));
            const int end = close < 0 ? n : close + 3;
            push(i, end - i, Comment);
            i = end;
            continue;
        }
        // Strings: a quote with its closing partner on the same line.
        if (c == u'"' || c == u'\'' || c == u'`') {
            int j = i + 1;
            bool closed = false;
            while (j < n) {
                if (line[j] == u'\\') {
                    j += 2;
                    continue;
                }
                if (line[j] == c) {
                    closed = true;
                    break;
                }
                ++j;
            }
            // A lone apostrophe (don't, Rust lifetimes) is not a string.
            if (closed && !(c == u'\'' && i > 0 && line[i - 1].isLetterOrNumber())) {
                push(i, j + 1 - i, String);
                i = j + 1;
                continue;
            }
            ++i;
            continue;
        }
        if (c.isDigit() && (i == 0 || !identPart(line[i - 1]))) {
            int j = i + 1;
            while (j < n && (line[j].isLetterOrNumber() || line[j] == u'.' || line[j] == u'_' ||
                             ((line[j] == u'+' || line[j] == u'-') && (line[j - 1] == u'e' || line[j - 1] == u'E'))))
                ++j;
            if (j > i + 1 && line[j - 1] == u'.') --j;
            push(i, j - i, Number);
            i = j;
            continue;
        }
        if (markup && c == u'<') {
            int j = i + 1;
            if (j < n && (line[j] == u'/' || line[j] == u'!' || line[j] == u'?')) ++j;
            const int nameStart = j;
            while (j < n && (identPart(line[j]) || line[j] == u'-' || line[j] == u':' || line[j] == u'.')) ++j;
            if (j > nameStart) {
                push(nameStart, j - nameStart, Keyword);
                i = j;
                continue;
            }
        }
        if (identStart(c)) {
            int j = i + 1;
            while (j < n && identPart(line[j])) ++j;
            const QString word = line.mid(i, j - i);
            int k = j;
            while (k < n && line[k] == u' ') ++k;
            const bool call = k < n && line[k] == u'(';
            if (markup) {
                // Attribute names inside tags.
                if (k < n && line[k] == u'=') push(i, j - i, Type);
            } else if (json) {
                if (word == QLatin1String("true") || word == QLatin1String("false") || word == QLatin1String("null")) push(i, j - i, Keyword);
            } else if (keywords().contains(word) || (sql && keywords().contains(word.toLower()))) {
                push(i, j - i, Keyword);
            } else if (builtinTypes().contains(word)) {
                push(i, j - i, Type);
            } else if (call) {
                push(i, j - i, Function);
            } else if (word.size() > 1 && word[0].isUpper() && word.size() < 40) {
                bool lower = false;
                for (QChar ch : word)
                    if (ch.isLower()) lower = true;
                if (lower) push(i, j - i, Type);
            } else if (i > 0 && line[i - 1] == u'@') {
                push(i - 1, j - i + 1, Type); // decorators and annotations
            }
            i = j;
            continue;
        }
        ++i;
    }
    return out;
}

const char *cssClass(Token t) {
    switch (t) {
    case Keyword: return "sx-k";
    case Type: return "sx-t";
    case String: return "sx-s";
    case Number: return "sx-n";
    case Comment: return "sx-c";
    case Function: return "sx-f";
    case Plain: break;
    }
    return "";
}

QString highlightHtml(const QString &line, const QString &lang) {
    const QList<Span> spans = tokenize(line, lang);
    if (spans.isEmpty()) return line.toHtmlEscaped();
    QString out;
    int at = 0;
    for (const Span &s : spans) {
        if (s.start < at) continue;
        out += line.mid(at, s.start - at).toHtmlEscaped();
        out += QStringLiteral("<span class=\"%1\">%2</span>").arg(QLatin1String(cssClass(s.token)), line.mid(s.start, s.length).toHtmlEscaped());
        at = s.start + s.length;
    }
    out += line.mid(at).toHtmlEscaped();
    return out;
}

} // namespace code
