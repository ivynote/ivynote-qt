// Conformance tests for the shared Markdown AST v1 (spec/render/fixtures/).
#include "core/markdownast.h"
#include "render_tokens.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QtTest>

namespace {

QString jsonTypeName(QJsonValue::Type t) {
    switch (t) {
    case QJsonValue::Null: return QStringLiteral("null");
    case QJsonValue::Bool: return QStringLiteral("bool");
    case QJsonValue::Double: return QStringLiteral("number");
    case QJsonValue::String: return QStringLiteral("string");
    case QJsonValue::Array: return QStringLiteral("array");
    case QJsonValue::Object: return QStringLiteral("object");
    case QJsonValue::Undefined: return QStringLiteral("undefined");
    }
    return QStringLiteral("unknown");
}

QString compactValue(const QJsonValue &v) {
    if (v.isObject()) return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
    if (v.isArray()) return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
    if (v.isString()) return QStringLiteral("\"%1\"").arg(v.toString());
    if (v.isBool()) return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isDouble()) return QString::number(v.toDouble());
    if (v.isNull()) return QStringLiteral("null");
    return QStringLiteral("<undefined>");
}

// Deep JSON equality returning the first differing path (empty when equal).
QString firstJsonDiff(const QJsonValue &actual, const QJsonValue &expected, const QString &path = QString()) {
    const auto p = [&](const QString &seg) { return path.isEmpty() ? seg : path + seg; };
    if (actual.type() != expected.type()) {
        return QStringLiteral("%1: type mismatch (actual %2 = %3, expected %4 = %5)")
            .arg(path.isEmpty() ? QStringLiteral("<root>") : path, jsonTypeName(actual.type()), compactValue(actual),
                 jsonTypeName(expected.type()), compactValue(expected));
    }
    switch (actual.type()) {
    case QJsonValue::Null:
    case QJsonValue::Undefined:
        return {};
    case QJsonValue::Bool:
        if (actual.toBool() != expected.toBool())
            return QStringLiteral("%1: actual=%2 expected=%3").arg(path, compactValue(actual), compactValue(expected));
        return {};
    case QJsonValue::Double:
        if (!qFuzzyCompare(actual.toDouble() + 1.0, expected.toDouble() + 1.0))
            return QStringLiteral("%1: actual=%2 expected=%3").arg(path, compactValue(actual), compactValue(expected));
        return {};
    case QJsonValue::String:
        if (actual.toString() != expected.toString())
            return QStringLiteral("%1: actual=%2 expected=%3").arg(path, compactValue(actual), compactValue(expected));
        return {};
    case QJsonValue::Array: {
        const QJsonArray a = actual.toArray();
        const QJsonArray e = expected.toArray();
        const qsizetype n = std::min(a.size(), e.size());
        for (qsizetype i = 0; i < n; ++i) {
            const QString d = firstJsonDiff(a[i], e[i], p(QStringLiteral("[%1]").arg(i)));
            if (!d.isEmpty()) return d;
        }
        if (a.size() != e.size()) {
            return QStringLiteral("%1: array length actual=%2 expected=%3")
                .arg(path.isEmpty() ? QStringLiteral("<root>") : path)
                .arg(a.size())
                .arg(e.size());
        }
        return {};
    }
    case QJsonValue::Object: {
        const QJsonObject a = actual.toObject();
        const QJsonObject e = expected.toObject();
        QStringList keys = e.keys();
        for (const QString &k : a.keys())
            if (!e.contains(k)) keys.append(k);
        std::sort(keys.begin(), keys.end());
        for (const QString &k : keys) {
            const QString next = path.isEmpty() ? k : path + u'.' + k;
            if (!a.contains(k))
                return QStringLiteral("%1: missing in actual (expected %2)").arg(next, compactValue(e.value(k)));
            if (!e.contains(k))
                return QStringLiteral("%1: unexpected in actual (%2)").arg(next, compactValue(a.value(k)));
            const QString d = firstJsonDiff(a.value(k), e.value(k), next);
            if (!d.isEmpty()) return d;
        }
        return {};
    }
    }
    return {};
}

} // namespace

class AstTest : public QObject {
    Q_OBJECT
private slots:
    void fixturesMatchGoldenAst() {
        const QDir dir(QStringLiteral(IVY_SPEC_DIR "/fixtures"));
        QVERIFY2(dir.exists(), qPrintable(QStringLiteral("Spec fixtures dir missing: ") + dir.path()));
        QStringList mdFiles = dir.entryList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
        QVERIFY(!mdFiles.isEmpty());

        for (const QString &file : mdFiles) {
            const QString base = file.chopped(3);
            QFile mdFile(dir.filePath(file));
            QVERIFY2(mdFile.open(QIODevice::ReadOnly), qPrintable(file));
            const QString src = QString::fromUtf8(mdFile.readAll());

            QFile jsonFile(dir.filePath(base + QStringLiteral(".ast.json")));
            QVERIFY2(jsonFile.open(QIODevice::ReadOnly), qPrintable(jsonFile.fileName()));
            QJsonParseError err;
            const QJsonDocument expectedDoc = QJsonDocument::fromJson(jsonFile.readAll(), &err);
            QVERIFY2(err.error == QJsonParseError::NoError, qPrintable(err.errorString()));
            QVERIFY(expectedDoc.isObject());

            const ast::Doc parsed = ast::parseNote(src);
            const QJsonObject actual = ast::toJson(parsed);
            const QString diff = firstJsonDiff(actual, expectedDoc.object());
            QVERIFY2(diff.isEmpty(), qPrintable(QStringLiteral("%1: %2").arg(file, diff)));
        }
    }

    void generatedTokensSanity() {
        QCOMPARE(render_tokens::kVersion, 1);
        QCOMPARE(render_tokens::kProse.base.size, 16.0);
        QCOMPARE(render_tokens::kProse.base.lineHeight, 1.85);
        QCOMPARE(render_tokens::kReading.base.lineHeight, 1.9);
        QCOMPARE(render_tokens::kCompact.base.size, 15.0);
        QCOMPARE(render_tokens::kLight.ivy.color(), QColor(0x28, 0x7a, 0x52));
        QCOMPARE(render_tokens::kDark.ivy.color(), QColor(0x56, 0xb4, 0x82));
        const QColor bar = render_tokens::kProse.blockquote.barColor.resolve(false);
        QCOMPARE(bar.red(), 0x28);
        QVERIFY(std::abs(bar.alphaF() - 0.35) < 0.01);
    }

    void edgeCasesNormalization() {
        // Escaped highlight stays literal.
        const ast::Doc esc = ast::parseNote(QStringLiteral(R"(\==not marked==)"));
        QCOMPARE(esc.children.size(), 1);
        QCOMPARE(esc.children[0].inlines.size(), 1);
        QCOMPARE(esc.children[0].inlines[0].type, ast::Inline::Type::Text);
        QCOMPARE(esc.children[0].inlines[0].text, QStringLiteral("==not marked=="));

        // CRLF normalization.
        const ast::Doc crlf = ast::parseNote(QStringLiteral("line1\r\nline2\r\n"));
        QCOMPARE(crlf.children.size(), 1);
        QCOMPARE(crlf.children[0].inlines.size(), 1);
        QCOMPARE(crlf.children[0].inlines[0].text, QStringLiteral("line1\nline2"));

        // Table directly after paragraph.
        const ast::Doc tbl = ast::parseNote(QStringLiteral("Intro\n| a | b |\n|---|--:|\n| 1 | 2 |"));
        QCOMPARE(tbl.children.size(), 2);
        QCOMPARE(tbl.children[0].type, ast::Block::Type::Paragraph);
        QCOMPARE(tbl.children[1].type, ast::Block::Type::Table);
    }
};

QTEST_MAIN(AstTest)
#include "test_ast.moc"
