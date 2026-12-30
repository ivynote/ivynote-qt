// Editor and renderer behavior (guide 13, "内容").
#include "ui/editor.h"
#include "ui/imageviewer.h"
#include "ui/notepane.h"
#include "ui/remoteimages.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <cstring>
#include <QBuffer>
#include <QPainter>
#include <QSplitter>
#include <QLabel>
#include <QLineEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QToolButton>
#include "core/i18n.h"
#include "core_version.h"
#include "ui/markdownview.h"
#include "core/markdown.h"
#include <QTextTable>
#include "ui/palette.h"
#include "ui/officialsites.h"
#include "ui/settingsdialog.h"
#include "ui/updater.h"
#include "ui/vaultdialog.h"
#include "storage/localstore.h"
#include "sync/engine.h"
#include "vault/files.h"
#include "vault/vaults.h"
#include <QTemporaryDir>
#include <QTabBar>
#include <QStackedWidget>
#include "ui/backupdialog.h"
#include "ui/diffdialog.h"
#include "ui/mainwindow.h"
#include "ui/panels.h"
#include "ui/render.h"
#include "ui/taskpicker.h"
#include "ui/shelf.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include "vault/backup.h"
#include "vault/session.h"

#include <QApplication>
#include <QCheckBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QGlyphRun>
#include <QClipboard>
#include <QComboBox>
#include <QSystemTrayIcon>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QAbstractTextDocumentLayout>
#include <QTextBlock>
#include <QTextBrowser>
#include <QtTest>

namespace {

class ImageReply : public QNetworkReply {
public:
    ImageReply(const QNetworkRequest &request, QByteArray data, bool fail, QObject *parent)
        : QNetworkReply(parent), m_data(std::move(data)) {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this, fail] {
            if (fail) setError(QNetworkReply::TemporaryNetworkFailureError, QStringLiteral("offline"));
            else emit readyRead();
            setFinished(true);
            emit finished();
        });
    }
    void abort() override {}
    qint64 bytesAvailable() const override { return m_data.size() - m_offset + QNetworkReply::bytesAvailable(); }
protected:
    qint64 readData(char *buffer, qint64 size) override {
        const qint64 n = std::min<qint64>(size, m_data.size() - m_offset);
        if (!n) return -1;
        std::memcpy(buffer, m_data.constData() + m_offset, size_t(n));
        m_offset += n;
        return n;
    }
private:
    QByteArray m_data;
    qint64 m_offset = 0;
};

class ImageNetwork : public QNetworkAccessManager {
public:
    QByteArray png;
    bool fail = true;
    int requests = 0;
protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override {
        ++requests;
        return new ImageReply(request, png, fail, this);
    }
};

class OfficialReply : public QNetworkReply {
public:
    OfficialReply(const QNetworkRequest &request, int status, QByteArray body, bool networkError, QObject *parent)
        : QNetworkReply(parent), m_body(std::move(body)) {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this, status, networkError] {
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
            if (networkError) setError(QNetworkReply::TemporaryNetworkFailureError, QStringLiteral("offline"));
            else emit readyRead();
            setFinished(true);
            emit finished();
        });
    }
    void abort() override {}
    qint64 bytesAvailable() const override { return m_body.size() - m_offset + QNetworkReply::bytesAvailable(); }
protected:
    qint64 readData(char *buffer, qint64 size) override {
        const qint64 n = std::min<qint64>(size, m_body.size() - m_offset);
        if (!n) return -1;
        std::memcpy(buffer, m_body.constData() + m_offset, size_t(n));
        m_offset += n;
        return n;
    }
private:
    QByteArray m_body;
    qint64 m_offset = 0;
};

class OfficialNetwork : public QNetworkAccessManager {
public:
    QList<QNetworkRequest> seen;
    int failCount = 0;
    QByteArray body = QByteArrayLiteral(R"({"update_available":false,"latest":"0.1.0"})");
protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override {
        seen.append(request);
        const bool fail = seen.size() <= failCount;
        return new OfficialReply(request, fail ? 503 : 200, fail ? QByteArray() : body, fail, this);
    }
};

const QString kSample = QStringLiteral(
    "# Title\n\n"
    "Some **bold**, *italic*, `code`, ~~gone~~ and ==marked== text.\n\n"
    "- [ ] open task\n- [x] done task\n- bullet\n1. one\n\n"
    "> quoted line\n\n"
    "![pic](ivy://res/abcdefgh12345678)\n\n"
    "```js\nconst a = '[[not a link]]';\n```\n\n"
    "See [[Other Note|alias]] and [site](https://example.com).\n\n---\n"
    "Before\n| a | **b** |\n|:--|--:|\n| 1 | [[x]] |\n");

} // namespace

class UiTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { Theme::instance()->apply(); }

    void liveRenderingKeepsSourceExact() {
        MarkdownEditor e;
        e.resize(800, 600);
        e.show();
        for (auto mode : {MarkdownHighlighter::Live, MarkdownHighlighter::Source, MarkdownHighlighter::Live}) {
            e.setMode(mode);
            e.setMarkdown(kSample);
            QCOMPARE(e.markdown(), kSample);
            // Moving the cursor around reveals and hides syntax; text stays the same.
            e.setFocus();
            for (int i = 0; i < e.document()->blockCount(); ++i) {
                QTextCursor c(e.document()->findBlockByNumber(i));
                e.setTextCursor(c);
            }
            QCOMPARE(e.markdown(), kSample);
        }
        QVERIFY(!e.document()->isUndoAvailable()); // loading is not an edit
    }

    void remoteTextKeepsCursor() {
        MarkdownEditor e;
        e.setMarkdown(QStringLiteral("alpha\nbeta\ngamma\n"));
        QTextCursor c = e.textCursor();
        c.setPosition(QStringLiteral("alpha\nbeta\nga").size());
        e.setTextCursor(c);
        e.applyRemote(QStringLiteral("INSERTED\nalpha\nbeta\ngamma\n"));
        QCOMPARE(e.markdown(), QStringLiteral("INSERTED\nalpha\nbeta\ngamma\n"));
        QCOMPARE(e.textCursor().position(), int(QStringLiteral("INSERTED\nalpha\nbeta\nga").size()));
    }

    void enterContinuesLists() {
        MarkdownEditor e;
        e.show();
        e.setMarkdown(QStringLiteral("- [x] first"));
        QTextCursor c = e.textCursor();
        c.movePosition(QTextCursor::End);
        e.setTextCursor(c);
        QTest::keyClick(&e, Qt::Key_Return);
        QTest::keyClicks(&e, QStringLiteral("second"));
        QCOMPARE(e.markdown(), QStringLiteral("- [x] first\n- [ ] second"));
        QTest::keyClick(&e, Qt::Key_Return);
        QTest::keyClick(&e, Qt::Key_Return); // an empty item ends the list
        QCOMPARE(e.markdown(), QStringLiteral("- [x] first\n- [ ] second\n"));
        e.setMarkdown(QStringLiteral("9. nine"));
        c = e.textCursor();
        c.movePosition(QTextCursor::End);
        e.setTextCursor(c);
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("9. nine\n10. "));
    }

    void enterWorksOnEmptyLinesAndShiftReturn() {
        MarkdownEditor e;
        e.resize(800, 600);
        e.show();
        e.activateWindow();
        e.setFocus();

        // 1. Blank line between a heading and a fenced code block in Live mode.
        e.setMarkdown(QStringLiteral("## TL;DR\n\n```\n# cmd\n$ last\n```\n"));
        e.setTextCursor(QTextCursor(e.document()->findBlockByNumber(1)));
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("## TL;DR\n\n\n```\n# cmd\n$ last\n```\n"));
        QCOMPARE(e.textCursor().blockNumber(), 2);
        e.undo();
        QCOMPARE(e.markdown(), QStringLiteral("## TL;DR\n\n```\n# cmd\n$ last\n```\n"));
        e.redo();
        QCOMPARE(e.markdown(), QStringLiteral("## TL;DR\n\n\n```\n# cmd\n$ last\n```\n"));

        // 2. Empty line inside a fenced code block and keypad Enter.
        e.setMarkdown(QStringLiteral("```\nline1\n\nline2\n```"));
        e.setTextCursor(QTextCursor(e.document()->findBlockByNumber(2)));
        QTest::keyClick(&e, Qt::Key_Enter, Qt::KeypadModifier);
        QCOMPARE(e.markdown(), QStringLiteral("```\nline1\n\n\nline2\n```"));
        QCOMPARE(e.textCursor().blockNumber(), 3);

        // 3. Brand new empty document & double Return at end of paragraph.
        e.setMarkdown(QString());
        QTest::keyClick(&e, Qt::Key_Return);
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("\n\n"));
        QCOMPARE(e.document()->blockCount(), 3);

        e.setMarkdown(QStringLiteral("hello"));
        e.moveCursor(QTextCursor::End);
        QTest::keyClick(&e, Qt::Key_Return);
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("hello\n\n"));

        // 4. Exiting a list item then pressing Return again inserts a blank line.
        e.setMarkdown(QStringLiteral("- item"));
        e.moveCursor(QTextCursor::End);
        QTest::keyClick(&e, Qt::Key_Return);
        QTest::keyClick(&e, Qt::Key_Return);
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("- item\n\n"));

        // 5. Thematic break "- - -" must not trigger list continuation.
        e.setMarkdown(QStringLiteral("- - -"));
        e.moveCursor(QTextCursor::End);
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("- - -\n"));

        // 6. Shift+Return inserts a real block break (never U+2028) without list continuation.
        e.setMarkdown(QStringLiteral("- item"));
        e.moveCursor(QTextCursor::End);
        QTest::keyClick(&e, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(e.markdown(), QStringLiteral("- item\n"));
        QCOMPARE(e.document()->blockCount(), 2);
        QVERIFY(!e.document()->firstBlock().text().contains(QChar(0x2028)));

        // 7. Source mode blank line Return also works.
        e.setMode(MarkdownHighlighter::Source);
        e.setMarkdown(QStringLiteral("a\n\nb"));
        e.setTextCursor(QTextCursor(e.document()->findBlockByNumber(1)));
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("a\n\n\nb"));
    }

    void editorHitTestingAndCompleterEdgeCases() {
        MarkdownEditor e;
        e.resize(800, 600);
        e.show();
        e.activateWindow();
        e.setFocus();

        // Hovering in empty space to the right of a due-date task or link keeps IBeamCursor,
        // while hovering directly over the due badge or link shows PointingHandCursor.
        e.setMarkdown(QStringLiteral("- [ ] task 📅 2026-12-01\n- [site](https://example.com)\nbottom"));
        e.moveCursor(QTextCursor::End);
        QCoreApplication::processEvents();
        for (int row : {0, 1}) {
            const QRect r = e.cursorRect(QTextCursor(e.document()->findBlockByNumber(row)));
            QTest::mouseMove(e.viewport(), QPoint(e.viewport()->width() - 20, r.center().y()));
            QCoreApplication::processEvents();
            QCOMPARE(e.viewport()->cursor().shape(), Qt::IBeamCursor);
        }
        {
            const QTextBlock b0 = e.document()->findBlockByNumber(0);
            QTextCursor cDue(b0);
            cDue.setPosition(b0.position() + int(b0.text().indexOf(QStringLiteral("2026"))) + 2);
            QTest::mouseMove(e.viewport(), e.cursorRect(cDue).center());
            QCoreApplication::processEvents();
            QCOMPARE(e.viewport()->cursor().shape(), Qt::PointingHandCursor);

            const QTextBlock b1 = e.document()->findBlockByNumber(1);
            QTextCursor cLink(b1);
            cLink.setPosition(b1.position() + int(b1.text().indexOf(QStringLiteral("site"))) + 1);
            QTest::mouseMove(e.viewport(), e.cursorRect(cLink).center());
            QCoreApplication::processEvents();
            QCOMPARE(e.viewport()->cursor().shape(), Qt::PointingHandCursor);
        }

        // Wiki completer is suppressed inside fenced code blocks (e.g. bash [[ ... ]])
        // and does not hijack Return.
        e.setWikiTitles({QStringLiteral("TargetNote")});
        e.setMarkdown(QStringLiteral("```bash\nif \n```"));
        {
            QTextCursor c(e.document()->findBlockByNumber(1));
            c.movePosition(QTextCursor::EndOfBlock);
            e.setTextCursor(c);
        }
        QTest::keyClicks(&e, QStringLiteral("[["));
        QCoreApplication::processEvents();
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->isVisible() && w != &e && w->inherits("QAbstractItemView"))
                QFAIL("Wiki completer should not open inside a fenced code block");
        }
        QTest::keyClick(&e, Qt::Key_Return);
        QCOMPARE(e.markdown(), QStringLiteral("```bash\nif [[\n\n```"));

        // Tab inside a code block on a '- flag' line inserts spaces at cursor instead of list-indenting;
        // Shift+Tab outdents leading tabs too.
        e.setMarkdown(QStringLiteral("```yaml\n- key:\n```"));
        {
            QTextCursor c(e.document()->findBlockByNumber(1));
            c.movePosition(QTextCursor::EndOfBlock);
            e.setTextCursor(c);
        }
        QTest::keyClick(&e, Qt::Key_Tab);
        QCOMPARE(e.markdown(), QStringLiteral("```yaml\n- key:    \n```"));

        e.setMarkdown(QStringLiteral("\tindented"));
        e.setTextCursor(QTextCursor(e.document()->firstBlock()));
        QTest::keyClick(&e, Qt::Key_Backtab);
        QCOMPARE(e.markdown(), QStringLiteral("indented"));
        // Shift+Tab on an unindented line is a no-op (does not push an undo step).
        e.setMarkdown(QStringLiteral("plain"));
        QTest::keyClick(&e, Qt::Key_Backtab);
        QCOMPARE(e.markdown(), QStringLiteral("plain"));
        QVERIFY(!e.document()->isUndoAvailable());
    }

    void formattingShortcuts() {
        MarkdownEditor e;
        e.show();
        e.setMarkdown(QStringLiteral("word"));
        QTextCursor c = e.textCursor();
        c.select(QTextCursor::Document);
        e.setTextCursor(c);
        QTest::keyClick(&e, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(e.markdown(), QStringLiteral("**word**"));
        QTest::keyClick(&e, Qt::Key_B, Qt::ControlModifier); // toggles back
        QCOMPARE(e.markdown(), QStringLiteral("word"));
        e.setHeading(2);
        QCOMPARE(e.markdown(), QStringLiteral("## word"));
        e.setHeading(2);
        QCOMPARE(e.markdown(), QStringLiteral("word"));
        e.toggleList(QStringLiteral("- [ ]"));
        QCOMPARE(e.markdown(), QStringLiteral("- [ ] word"));
    }

    void pasteIsPlainText() {
        MarkdownEditor e;
        e.setMarkdown(QString());
        auto *mime = new QMimeData;
        mime->setHtml(QStringLiteral("<b>rich</b>"));
        mime->setText(QStringLiteral("rich\r\nline"));
        QApplication::clipboard()->setMimeData(mime);
        e.paste();
        QCOMPARE(e.markdown(), QStringLiteral("rich\nline"));
    }

    void modeAndSizeKeepUndo() {
        MarkdownEditor e;
        e.setMarkdown(QStringLiteral("# title\n\ntext"));
        e.moveCursor(QTextCursor::End);
        QTest::keyClicks(&e, QStringLiteral(" added"));
        e.setMode(MarkdownHighlighter::Source);
        e.setFontSize(20);
        e.setMode(MarkdownHighlighter::Live);
        QVERIFY(e.document()->isUndoAvailable());
        e.undo();
        QCOMPARE(e.markdown(), QStringLiteral("# title\n\ntext"));
        e.redo();
        QCOMPARE(e.markdown(), QStringLiteral("# title\n\ntext added"));
    }

    void fencesKeepLiteralContent() {
        const QString body = QStringLiteral("````md\n```\n~~~\n# not a heading\n- [ ] literal\n[[not a link]]\n````\n# Real\n- [ ] real");
        MarkdownEditor e;
        e.setMarkdown(body);
        QCOMPARE(md::outline(body).size(), 1);
        QVERIFY(md::wikiTargets(body).isEmpty());
        QCOMPARE(md::toggleTask(body, 0), QString(body).replace(QStringLiteral("[ ] real"), QStringLiteral("[x] real")));
        for (int i = 1; i <= 5; ++i) {
            const auto *info = static_cast<BlockInfo *>(e.document()->findBlockByNumber(i).userData());
            QVERIFY(info);
            QCOMPARE(info->kind, BlockInfo::Code);
        }
        e.setTextCursor(QTextCursor(e.document()->findBlockByNumber(4)));
        e.moveCursor(QTextCursor::EndOfBlock);
        QTest::keyClick(&e, Qt::Key_Return);
        QVERIFY(e.markdown().contains(QStringLiteral("- [ ] literal\n\n[[")));
    }

    void indentSelectionExcludesNextLine() {
        MarkdownEditor e;
        e.setMarkdown(QStringLiteral("one\ntwo\nthree"));
        QTextCursor c(e.document());
        c.setPosition(4, QTextCursor::KeepAnchor);
        e.setTextCursor(c);
        QTest::keyClick(&e, Qt::Key_Tab);
        QCOMPARE(e.markdown(), QStringLiteral("  one\ntwo\nthree"));
    }

    void highlightDoesNotRewriteAttributesOrCode() {
        const QString html = renderMarkdown(QStringLiteral("[link](https://example.com/==path==) ==mark== `==literal==`"));
        QVERIFY(html.contains(QStringLiteral("href=\"https://example.com/==path==\"")));
        QVERIFY(html.contains(QStringLiteral("<span class=\"mark\">mark</span>")));
        QVERIFY(html.contains(QStringLiteral("<code>==literal==</code>")));
    }

    void previewImagesFollowWidth() {
        MarkdownView view;
        view.image = [](const QString &) { QImage img(1600, 800, QImage::Format_RGB32); img.fill(Qt::green); return img; };
        view.resize(800, 600);
        view.show();
        view.setMarkdown(QStringLiteral("![test](ivy://res/abcdefgh12345678)"), {});
        QTest::qWait(120);
        auto width = [&] { return view.document()->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("ivy://res/abcdefgh12345678"))).value<QImage>().width(); };
        const int wide = width();
        view.resize(320, 600);
        QTest::qWait(180);
        QVERIFY(width() < wide);
        QVERIFY(width() <= view.viewport()->width());
    }

    void imagesParseCommonMarkAndLegacyLinks() {
        const QString url = QStringLiteral("https://example.com/photo(1).png?x=1&y=2");
        for (const QString &markdown : {
                 QStringLiteral("![](<%1>)").arg(url),
                 QStringLiteral("![alt](%1 \"caption\")").arg(url),
                 QStringLiteral("![alt](<%1> 'caption')").arg(url)}) {
            QCOMPARE(md::standaloneImage(markdown).url, url);
            MarkdownEditor editor;
            editor.setMarkdown(markdown + QStringLiteral("\n\ntext"));
            const auto *info = static_cast<BlockInfo *>(editor.document()->begin().userData());
            QVERIFY(info);
            QCOMPARE(info->kind, BlockInfo::Image);
            QCOMPARE(info->imageId, url);
            QCOMPARE(editor.markdown(), markdown + QStringLiteral("\n\ntext"));
        }
        const QString old = QStringLiteral("# [%1](%1)").arg(url);
        QVERIFY(md::standaloneImage(old).legacy);
        RenderOptions opts;
        opts.remoteImages = true;
        const QString html = renderMarkdown(old, opts);
        QVERIFY(html.contains(QStringLiteral("<img src=")));
        QVERIFY(!html.contains(QStringLiteral("<h1>")));
        const QString ordinary = QStringLiteral("[Read the article](https://example.com/photo.png)");
        QVERIFY(md::standaloneImage(ordinary).url.isEmpty());
        QVERIFY(renderMarkdown(ordinary, opts).contains(QStringLiteral("<a href=")));
        QVERIFY(!renderMarkdown(QStringLiteral("```md\n") + old + QStringLiteral("\n```"), opts).contains(QStringLiteral("<img ")));
    }

    void imageParagraphAndReferenceKeepSource() {
        MarkdownEditor editor;
        editor.resize(700, 600);
        editor.image = [](const QString &) { QImage image(400, 200, QImage::Format_RGB32); image.fill(Qt::green); return image; };
        const QString body = QStringLiteral("Text ![alt](ivy://res/abcdefgh12345678) after\n\n![ref][pic]\n\n[pic]: https://example.com/photo.png");
        editor.setMarkdown(body);
        const auto *paragraph = static_cast<BlockInfo *>(editor.document()->begin().userData());
        QVERIFY(paragraph && paragraph->kind == BlockInfo::ImageParagraph);
        QVERIFY(paragraph->imageDocument);
        QVERIFY(paragraph->imageSize.height() >= 200);
        const auto *reference = static_cast<BlockInfo *>(editor.document()->findBlockByNumber(2).userData());
        QVERIFY(reference && reference->kind == BlockInfo::Image);
        QCOMPARE(reference->imageId, QStringLiteral("https://example.com/photo.png"));
        QCOMPARE(editor.markdown(), body);
    }

    void editingImageReferenceUpdatesDisplay() {
        MarkdownEditor editor;
        editor.setMarkdown(QStringLiteral("![ref][pic]\n\n[pic]: https://example.com/first.png"));
        QTest::qWait(150);
        QTextCursor c(editor.document()->lastBlock());
        c.select(QTextCursor::LineUnderCursor);
        c.insertText(QStringLiteral("[pic]: https://example.com/second.png"));
        QTRY_COMPARE(static_cast<BlockInfo *>(editor.document()->begin().userData())->imageId, QStringLiteral("https://example.com/second.png"));
    }

    void remoteImageLoadsAndRetries() {
        ImageNetwork network;
        QImage photo(90, 50, QImage::Format_RGB32);
        photo.fill(QColor(20, 160, 70));
        QBuffer buffer(&network.png);
        buffer.open(QIODevice::WriteOnly);
        QVERIFY(photo.save(&buffer, "PNG"));
        RemoteImages images(nullptr, &network);
        const QString url = QStringLiteral("https://example.test/photo(1).png");
        QVERIFY(images.image(url).isNull());
        QTRY_VERIFY(images.failed(url));
        QCOMPARE(network.requests, 1);
        QVERIFY(images.image(url).isNull());
        QCOMPARE(network.requests, 1); // repaint does not repeatedly retry
        network.fail = false;
        images.retryFailed();
        QTRY_VERIFY(!images.image(url).isNull());
        QCOMPARE(images.image(url).size(), photo.size());
        QCOMPARE(images.image(url).pixelColor(0, 0), photo.pixelColor(0, 0));
        QCOMPARE(network.requests, 2);
    }

    void insertMenuCommandsKeepMarkdown() {
        MarkdownEditor editor;
        editor.setMarkdown(QString());
        editor.insertElement(QStringLiteral("table"));
        QVERIFY(renderMarkdown(editor.markdown()).contains(QStringLiteral("<table")));
        editor.undo();
        QCOMPARE(editor.markdown(), QString());
        editor.setMarkdown(QStringLiteral("a ``` delimiter"));
        editor.selectAll();
        editor.insertElement(QStringLiteral("codeblock"));
        QVERIFY(editor.markdown().startsWith(QStringLiteral("````\na ``` delimiter\n````")));
        editor.setReadOnly(true);
        const QString before = editor.markdown();
        editor.insertElement(QStringLiteral("table"));
        QCOMPARE(editor.markdown(), before);
    }

    void tableCellEditingAndNavigation() {
        MarkdownEditor editor;
        editor.resize(800, 600);
        const QString original = QStringLiteral("Before\n\n| A | B |\n|---|---|\n| one | two |\n\nAfter");
        editor.setMarkdown(original);
        editor.show();
        editor.setTextCursor(QTextCursor(editor.document()->findBlockByNumber(2)));
        QVERIFY(editor.editTableCell(1, 0));
        auto *cell = editor.findChild<QLineEdit *>(QStringLiteral("tableCellEditor"));
        QVERIFY(cell && cell->isVisible());
        QTest::keyClicks(cell, QStringLiteral("a | b"));
        QTest::keyClick(cell, Qt::Key_Tab);
        QVERIFY(editor.markdown().contains(QStringLiteral("a \\| b")));
        QVERIFY(cell->isVisible());
        QCOMPARE(cell->text(), QStringLiteral("two"));
        QTest::keyClick(cell, Qt::Key_Escape);
        QVERIFY(editor.markdown().startsWith(QStringLiteral("Before\n\n")));
        QVERIFY(editor.markdown().endsWith(QStringLiteral("\n\nAfter")));
        editor.undo();
        QCOMPARE(editor.markdown(), original);
        editor.redo();
        QVERIFY(editor.markdown().contains(QStringLiteral("a \\| b")));
        editor.setTextCursor(QTextCursor(editor.document()->findBlockByNumber(2)));
        QVERIFY(editor.editTableCell(1, 1));
        QTest::keyClick(cell, Qt::Key_Tab);
        const auto table = md::parseTable(editor.markdown().section(QStringLiteral("\n\n"), 1, 1));
        QCOMPARE(table.rows.size(), 3);
        QTest::keyClicks(cell, QStringLiteral("new"));
        editor.commitPendingCell(); // save even if a close/flush happens before focus-out
        QVERIFY(editor.markdown().contains(QStringLiteral("new")));
    }

    void closingEditorWithFocusedTableCell() {
        auto *editor = new MarkdownEditor;
        editor->resize(800, 600);
        editor->setMarkdown(QStringLiteral("| A | B |\n|---|---|\n| one | two |"));
        editor->show();
        editor->activateWindow();
        QVERIFY(editor->editTableCell(1, 0));
        QPointer<QLineEdit> cell = editor->findChild<QLineEdit *>(QStringLiteral("tableCellEditor"));
        QVERIFY(cell);
        cell->setFocus();
        QTest::qWait(30);
        QTest::keyClicks(cell, QStringLiteral("saved before closing"));
        delete editor;
        QVERIFY(cell.isNull());
        QCoreApplication::processEvents();
    }

    void tableTypingWritesThroughAndFlushKeepsCellOpen() {
        NotePane pane;
        pane.resize(1000, 700);
        for (QWidget *child : pane.findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) child->setEnabled(true);
        pane.editor()->setReadOnly(false);
        pane.editor()->setMarkdown(QStringLiteral("| A | B |\n|---|---|\n| old | other |"));
        pane.show();
        QVERIFY(pane.editor()->editTableCell(1, 0));
        auto *cell = pane.findChild<QLineEdit *>(QStringLiteral("tableCellEditor"));
        QVERIFY(cell);
        QTest::keyClicks(cell, QStringLiteral("new"));
        QCOMPARE(md::parseTable(pane.editor()->markdown()).rows[1][0], QStringLiteral("new"));
        pane.flush();
        QVERIFY(cell->isVisible());
        // An unrelated remote cell change is kept when editing continues.
        pane.editor()->applyRemote(pane.editor()->markdown().replace(QStringLiteral("other"), QStringLiteral("remote")));
        QTest::keyClicks(cell, QStringLiteral("er"));
        const auto table = md::parseTable(pane.editor()->markdown());
        QCOMPARE(table.rows[1][0], QStringLiteral("newer"));
        QCOMPARE(table.rows[1][1], QStringLiteral("remote"));
    }

    void tableStructureAndSort() {
        MarkdownEditor editor;
        editor.setMarkdown(QStringLiteral("| N |\n|---|\n| 10 |\n| text |\n| 2 |\n| NaN |"));
        QVERIFY(editor.tableAction(QStringLiteral("sort-ascending")));
        auto table = md::parseTable(editor.markdown());
        QCOMPARE(table.rows[1][0], QStringLiteral("2"));
        QCOMPARE(table.rows[2][0], QStringLiteral("10"));
        QVERIFY(editor.tableAction(QStringLiteral("column-after")));
        table = md::parseTable(editor.markdown());
        QCOMPARE(table.align.size(), 2);
        QVERIFY(editor.tableAction(QStringLiteral("center")));
        QCOMPARE(md::parseTable(editor.markdown()).align[0], int(Qt::AlignHCenter));
        editor.setReadOnly(true);
        QVERIFY(!editor.tableAction(QStringLiteral("row-after")));
    }

    void replaceAllIsOneUndoAndDoesNotRescanReplacement() {
        NotePane pane;
        pane.resize(900, 650);
        for (QWidget *child : pane.findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) child->setEnabled(true);
        pane.editor()->setReadOnly(false);
        pane.editor()->setMarkdown(QStringLiteral("alpha Alpha alpha"));
        pane.show();
        pane.showReplace();
        auto *find = pane.findChild<QLineEdit *>(QStringLiteral("noteFindText"));
        auto *replacement = pane.findChild<QLineEdit *>(QStringLiteral("noteReplaceText"));
        auto *all = pane.findChild<QToolButton *>(QStringLiteral("noteReplaceAll"));
        QVERIFY(find && replacement && all);
        find->setText(QStringLiteral("alpha"));
        replacement->setText(QStringLiteral("alphaalpha"));
        QTest::mouseClick(all, Qt::LeftButton);
        QCOMPARE(pane.editor()->markdown(), QStringLiteral("alphaalpha alphaalpha alphaalpha"));
        pane.editor()->undo();
        QCOMPARE(pane.editor()->markdown(), QStringLiteral("alpha Alpha alpha"));
        pane.editor()->setReadOnly(true);
        replacement->setText(QStringLiteral("forbidden"));
        QTest::mouseClick(all, Qt::LeftButton);
        QCOMPARE(pane.editor()->markdown(), QStringLiteral("alpha Alpha alpha"));
    }

    void findInNoteDoesNotEdit() {
        NotePane pane;
        pane.resize(900, 650);
        for (QWidget *child : pane.findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) child->setEnabled(true);
        pane.setEnabled(true);
        pane.editor()->setEnabled(true);
        pane.editor()->setMarkdown(QStringLiteral("alpha Beta alpha"));
        pane.show();
        pane.showFind();
        auto *input = pane.findChild<QLineEdit *>(QStringLiteral("noteFindText"));
        QVERIFY(input);
        input->setText(QStringLiteral("alpha"));
        QCOMPARE(pane.editor()->textCursor().selectedText(), QStringLiteral("alpha"));
        QCOMPARE(pane.editor()->extraSelections().size(), 2);
        const int first = pane.editor()->textCursor().selectionStart();
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(pane.editor()->textCursor().selectionStart() != first);
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(pane.editor()->textCursor().selectionStart(), first);
        QCOMPARE(pane.editor()->markdown(), QStringLiteral("alpha Beta alpha"));
    }

    void variableBackticksStayLiteral() {
        MarkdownEditor e;
        e.setMarkdown(QStringLiteral("``[[literal]] and `tick` and **bold**``"));
        const auto *info = static_cast<BlockInfo *>(e.document()->begin().userData());
        QVERIFY(info);
        QVERIFY(info->links.isEmpty());
        QCOMPARE(e.markdown(), QStringLiteral("``[[literal]] and `tick` and **bold**``"));
    }

    void formattedHeadingAnchors() {
        const QString html = renderMarkdown(QStringLiteral("## **A** & B"));
        QVERIFY(html.contains(QStringLiteral("name=\"a-b\"")));
    }

    void tasksUseSameOrderAsPreview() {
        const QString body = QStringLiteral("中文\n\n    - [ ] code\n\n> - [ ] quoted\n\n- [ ] outer\n  - [x] nested");
        const QString changed = md::toggleTask(body, 0);
        QVERIFY(changed.contains(QStringLiteral("    - [ ] code")));
        QVERIFY(changed.contains(QStringLiteral("> - [x] quoted")));
        QVERIFY(md::toggleTask(body, 2).contains(QStringLiteral("  - [ ] nested")));
    }

    void tableVisualFixture() {
        const QString shots = qEnvironmentVariable("IVY_SHOTS_DIR");
        if (shots.isEmpty()) return;
        MarkdownEditor editor;
        editor.resize(850, 600);
        editor.setMarkdown(QStringLiteral("# 表格编辑\n\n点击单元格编辑，Tab 切换，右键管理行列。\n\n| 项目 | 状态 | 数量 |\n| --- | :---: | ---: |\n| Markdown 编辑器 | 进行中 | 10 |\n| 图片展示 | 已完成 | 2 |\n\n表格后面的文字保持原样。"));
        editor.show();
        editor.setTextCursor(QTextCursor(editor.document()->findBlockByNumber(4)));
        QVERIFY(editor.editTableCell(1, 1));
        QTest::qWait(150);
        editor.grab().save(shots + QStringLiteral("/editable-table.png"));
    }

    void imageVisualFixture() {
        const QString shots = qEnvironmentVariable("IVY_SHOTS_DIR");
        if (shots.isEmpty()) return;
        QImage photo(640, 280, QImage::Format_RGB32);
        photo.fill(QColor("#196c4d"));
        {
            QPainter painter(&photo);
            painter.setPen(Qt::white);
            painter.setFont(Theme::uiFont(32));
            painter.drawText(photo.rect(), Qt::AlignCenter, QStringLiteral("Ivynote · Markdown image"));
        }
        const QString body = QStringLiteral("# 图片展示\n\n![](<ivy://res/abcdefgh12345678> \"caption\")\n\n图文混排 ![示例](ivy://res/abcdefgh12345678) 图片之后的文字。\n\n![reference][pic]\n\n[pic]: ivy://res/abcdefgh12345678\n");
        QSplitter split;
        split.resize(1440, 980);
        auto *editor = new MarkdownEditor(&split);
        auto *preview = new MarkdownView(&split);
        editor->image = [photo](const QString &) { return photo; };
        preview->image = [photo](const QString &) { return photo; };
        editor->setMarkdown(body);
        preview->setMarkdown(body, {});
        split.show();
        preview->setFocus();
        QTest::qWait(200);
        split.grab().save(shots + QStringLiteral("/images-live-preview.png"));
        editor->setMode(MarkdownHighlighter::Source);
        QTest::qWait(100);
        split.grab().save(shots + QStringLiteral("/images-source-preview.png"));
        editor->setMode(MarkdownHighlighter::Live);
        const auto original = Theme::instance()->mode();
        Theme::instance()->setMode(Theme::Dark);
        QTest::qWait(150);
        split.grab().save(shots + QStringLiteral("/images-dark-preview.png"));
        Theme::instance()->setMode(original);
        QCOMPARE(editor->markdown(), body);
    }

    void editorVisualFixture() {
        const QString shots = qEnvironmentVariable("IVY_SHOTS_DIR");
        if (shots.isEmpty()) return;
        MarkdownEditor editor;
        editor.resize(760, 850);
        editor.setMarkdown(kSample);
        editor.show();
        editor.clearFocus();
        QTest::qWait(150);
        editor.grab().save(shots + QStringLiteral("/editor-live.png"));
        editor.setMode(MarkdownHighlighter::Source);
        editor.grab().save(shots + QStringLiteral("/editor-source.png"));
        MarkdownView preview;
        preview.resize(760, 850);
        preview.setMarkdown(kSample, {});
        preview.show();
        QTest::qWait(150);
        preview.grab().save(shots + QStringLiteral("/editor-preview.png"));
    }

    // Builds the dialogs (and saves pictures of them when IVY_SHOTS_DIR is set).
    void dialogsBuild() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        const QString shots = qEnvironmentVariable("IVY_SHOTS_DIR");
        auto save = [&](QWidget *w, const QString &name) {
            w->show();
            QTest::qWait(1600);
            if (!shots.isEmpty()) w->grab().save(shots + u'/' + name + QStringLiteral(".png"));
        };
        VaultDialog choose;
        save(&choose, "vault-choose");
        VaultDialog server(nullptr, true);
        save(&server, "vault-server");
        SettingsDialog settings(nullptr);
        save(&settings, "settings");

        LocalStore store(dir.filePath("v.db"), VaultCipher());
        QCOMPARE(store.open(), LocalStore::OpenResult::Ok);
        VaultFiles files(dir.path(), VaultCipher());
        SyncEngine engine(&store, &files, nullptr, "dev");
        engine.init();
        engine.createNote({.title = "会议记录", .body = "讨论同步协议与冲突副本"});
        engine.createNote({.title = "Sync notes", .body = "merge rules"});
        QWidget host;
        host.resize(900, 640);
        host.show();
        auto *palette = new CommandPalette(&engine, {{"新建笔记", "Ctrl+N", "edit", {}}}, &host);
        palette->open(QStringLiteral("同步"));
        QTest::qWait(300);
        if (!shots.isEmpty()) palette->grab().save(shots + QStringLiteral("/palette.png"));
        palette->close();
    }

    void rendererIsSafe() {
        const QString html = renderMarkdown(QStringLiteral(
            "<script>alert(1)</script>\n\n[x](javascript:alert(1)) <img src=x onerror=alert(1)>\n\n"
            "![remote](https://tracker.example/p.png) [ok](https://example.com) [[Wiki Target#Sec|Alias]]"));
        QVERIFY(!html.contains(QLatin1String("<script")));
        QVERIFY(!html.contains(QLatin1String("javascript:")));
        QVERIFY(!html.contains(QLatin1String("<img src=\"x\"")));
        QVERIFY(!html.contains(QLatin1String("<img src=\"https://tracker")));
        QVERIFY(html.contains(QLatin1String("href=\"https://example.com\"")));
        QVERIFY(html.contains(QLatin1String("href=\"ivy-wiki:Wiki%20Target%23Sec\"")));
        QVERIFY(html.contains(QLatin1String(">Alias</a>")));
        // The view shows remote images; other schemes still never load.
        RenderOptions view;
        view.remoteImages = true;
        const QString shown = renderMarkdown(QStringLiteral("![a](https://img.example/p.png) ![b](file:///etc/passwd)"), view);
        QVERIFY(shown.contains(QLatin1String("<img src=\"https://img.example/p.png\" alt=\"a\">")));
        QVERIFY(!shown.contains(QLatin1String("file:")));
    }

    void rendererTables() {
        // GitHub lets a table follow a paragraph line directly.
        const QString html = renderMarkdown(QStringLiteral("Intro\n| a | b |\n|---|--:|\n| 1 | 2 |"));
        QVERIFY(html.contains(QLatin1String("<table")));
        QVERIFY(html.contains(QLatin1String("<p>Intro</p>")));
    }

    void viewTaskLists() {
        MarkdownView v;
        v.resize(700, 600);
        RenderOptions o;
        o.interactiveTasks = true;
        v.setMarkdown(QStringLiteral("- [ ] a\n- [x] b\n  - [ ] c\n- plain\n\n---\n\n```\nx\n```"), o);
        const RenderScene &sc = v.scene();
        QCOMPARE(sc.taskBoxes.size(), 3);
        QCOMPARE(sc.rules.size(), 1);
        QCOMPARE(sc.frameCards.size(), 1);
        bool saw0 = false, saw1Done = false, saw2 = false;
        for (const auto &tb : sc.taskBoxes) {
            if (tb.taskIndex == 0 && !tb.checked) saw0 = true;
            if (tb.taskIndex == 1 && tb.checked) saw1Done = true;
            if (tb.taskIndex == 2 && !tb.checked) saw2 = true;
        }
        QVERIFY(saw0 && saw1Done && saw2);
        // Plain HTML for the clipboard keeps ordinary lists.
        QVERIFY(renderMarkdown(QStringLiteral("- [x] b")).contains(QLatin1String("<li")));
        QVERIFY(renderMarkdown(QStringLiteral("- [x] b")).contains(QStringLiteral("☑")));
    }

    void viewKeepsLineBreaksAndStylesMarkers() {
        MarkdownView v;
        v.resize(700, 600);
        RenderOptions o;
        // Soft break joins with a space per spec §2.4 rule 2; hard break creates LineSeparator.
        v.setMarkdown(QStringLiteral("one\ntwo\n\na  \nb\n\n> q1\n>\n> > q2\n\n~~gone~~\n\n```cpp\nint x = 1; // n\n```"), o);
        const QString plain = v.document()->toPlainText();
        QVERIFY(plain.contains(QLatin1String("one two")));
        QVERIFY(plain.contains(QLatin1String("a\nb")));
        QVERIFY(v.document()->findBlockByNumber(1).text().contains(QChar::LineSeparator));
        QCOMPARE(v.scene().quotes.size(), 2);
        QCOMPARE(v.scene().frameCards.size(), 1);
        // Switching theme or font size must not re-parse.
        const int parsesBefore = v.parseCount();
        v.setBaseSize(18);
        v.setDarkOverride(1);
        v.setDarkOverride(0);
        QCOMPARE(v.parseCount(), parsesBefore);
        // Clipboard HTML keeps standard markup.
        QVERIFY(!renderMarkdown(QStringLiteral("one\ntwo")).contains(QLatin1String("<br>")));
        QVERIFY(renderMarkdown(QStringLiteral("~~gone~~")).contains(QLatin1String("<del>gone</del>")));
    }

    void liveRenderingLayout() {
        MarkdownEditor e;
        e.resize(900, 700);
        e.show();
        e.setMode(MarkdownHighlighter::Live);
        e.setMarkdown(QStringLiteral("intro\n\n## Heading\n\n> - [x] quoted task\n\n```py\nreturn 1\n```\n\nlong line"));
        auto info = [&](int n) { return static_cast<BlockInfo *>(e.document()->findBlockByNumber(n).userData()); };
        QCOMPARE(info(1)->kind, BlockInfo::Blank);
        // A blank line is a full body line, so the line you are about to
        // type on is the size of the text you will type.
        {
            MarkdownEditor gap;
            gap.resize(900, 400);
            gap.show();
            gap.setMode(MarkdownHighlighter::Live);
            gap.setMarkdown(QStringLiteral("a\n\nb\nc"));
            auto *layout = gap.document()->documentLayout();
            auto top = [&](int n) { return layout->blockBoundingRect(gap.document()->findBlockByNumber(n)).top(); };
            QVERIFY2(qAbs((top(2) - top(1)) - (top(3) - top(2))) < 1.0,
                     qPrintable(QStringLiteral("%1 vs %2").arg(top(2) - top(1)).arg(top(3) - top(2))));
        }
        // Headings show their "## " as source only while being edited, at
        // the heading's own size; rendered, the markers take no room.
        {
            const QTextBlock h = e.document()->findBlockByNumber(2);
            QCOMPARE(h.blockFormat().textIndent(), 0.0);
            auto markX = [&] {
                const QTextLine line = h.layout()->lineAt(0);
                return line.cursorToX(3);
            };
            QVERIFY(markX() < 4);
            e.activateWindow();
            e.setFocus();
            QVERIFY(QTest::qWaitForWindowActive(&e));
            e.setTextCursor(QTextCursor(h));
            QVERIFY(info(2)->active);
            const QTextCharFormat mark = h.layout()->formats().isEmpty() ? QTextCharFormat() : h.layout()->formats().first().format;
            QVERIFY(mark.foreground().color().alpha() > 0);
            QVERIFY(markX() > 10);
            QCOMPARE(e.document()->findBlockByNumber(2).blockFormat().textIndent(), 0.0);
        }
        // Lists inside quotes render as lists.
        QCOMPARE(info(4)->kind, BlockInfo::Quote);
        QCOMPARE(info(4)->tasks.size(), 1);
        QCOMPARE(info(7)->lang, QStringLiteral("py"));
        // Lines fit the text column after the column's margins change.
        e.setColumnWidth(500);
        QCOMPARE(int(e.document()->textWidth()), e.viewport()->width());
        e.resize(1300, 700);
        QCOMPARE(int(e.document()->textWidth()), e.viewport()->width());
        QCOMPARE(e.markdown(), QStringLiteral("intro\n\n## Heading\n\n> - [x] quoted task\n\n```py\nreturn 1\n```\n\nlong line"));
    }

    void imageViewerZoomsAndFits() {
        QWidget window;
        window.resize(1000, 700);
        window.show();
        QImage img(2000, 1000, QImage::Format_RGB32);
        img.fill(Qt::darkGreen);
        QPointer<ImageViewer> v = ImageViewer::open(&window, img, QStringLiteral("photo.png"));
        QVERIFY(v);
        QCOMPARE(v->geometry(), window.rect());
        // Fitted inside the window, never enlarged past its own size.
        QVERIFY(v->fitted());
        QVERIFY(v->zoom() > 0.3 && v->zoom() < 0.6);
        const qreal fit = v->zoom();
        v->zoomBy(2.0, QPointF(500, 350));
        QVERIFY(!v->fitted());
        QVERIFY(qAbs(v->zoom() - fit * 2) < 1e-6);
        // A sharper copy keeps what is on screen.
        QImage big(4000, 2000, QImage::Format_RGB32);
        big.fill(Qt::darkGreen);
        v->setImage(big);
        QCOMPARE(v->image().size(), big.size());
        QVERIFY(qAbs(v->zoom() - fit) < 1e-6);
        QTest::keyClick(v, Qt::Key_1);
        QCOMPARE(v->zoom(), 1.0);
        QTest::keyClick(v, Qt::Key_0);
        QVERIFY(v->fitted());
        // The window resizing keeps a fitted picture fitted.
        window.resize(600, 400);
        QCOMPARE(v->geometry(), window.rect());
        QVERIFY(v->zoom() < fit);
        QTest::keyClick(v, Qt::Key_Escape);
        QTRY_VERIFY(v.isNull());
        // A small picture opens at its own size.
        QImage small(120, 80, QImage::Format_RGB32);
        small.fill(Qt::red);
        QPointer<ImageViewer> s = ImageViewer::open(&window, small);
        QCOMPARE(s->zoom(), 1.0);
        delete s;
    }

    void noteTitleScrollsAndFullWidth() {
        NotePane pane;
        pane.resize(1400, 600);
        QString body;
        for (int i = 0; i < 80; ++i) body += QStringLiteral("line %1\n\n").arg(i);
        pane.editor()->setMarkdown(body);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));
        auto *title = pane.findChild<QLineEdit *>(QStringLiteral("noteTitle"));
        QVERIFY(title);
        QWidget *head = title->parentWidget()->parentWidget();
        QTRY_VERIFY(pane.editor()->topInset() > 0);
        QCOMPARE(pane.editor()->topInset(), head->height());
        // The first line sits below the title.
        const QRectF first = pane.editor()->document()->documentLayout()->blockBoundingRect(pane.editor()->document()->firstBlock());
        QVERIFY(first.top() >= head->height());
        const int y0 = head->y();
        pane.editor()->verticalScrollBar()->setValue(40);
        QCOMPARE(head->y(), y0 - 40);
        pane.editor()->verticalScrollBar()->setValue(0);
        QCOMPARE(head->y(), y0);
        // Full width: the text column runs (almost) edge to edge.
        const int narrow = pane.editor()->textColumn().width();
        pane.setFullWidth(true);
        QVERIFY(pane.editor()->textColumn().width() > narrow);
        QVERIFY(pane.editor()->textColumn().width() > pane.editor()->width() - 200);
        pane.setFullWidth(false);
        QCOMPARE(pane.editor()->textColumn().width(), narrow);
    }

    void themeSwitchReachesViewports() {
        // The app style sheet pins palettes at polish time; the text areas
        // must still follow a theme switch in both directions.
        MarkdownEditor e;
        MarkdownView v;
        e.resize(500, 300);
        v.resize(500, 300);
        e.show();
        v.show();
        const auto original = Theme::instance()->mode();
        for (auto mode : {Theme::Dark, Theme::Light, Theme::Dark}) {
            Theme::instance()->setMode(mode);
            QCoreApplication::processEvents();
            const QColor surface = Theme::t().surface;
            QCOMPARE(e.viewport()->palette().color(QPalette::Base), surface);
            QCOMPARE(v.viewport()->palette().color(QPalette::Base), surface);
            QImage img(e.viewport()->size(), QImage::Format_ARGB32);
            img.fill(Qt::magenta);
            e.viewport()->render(&img);
            QCOMPARE(img.pixelColor(img.width() - 3, img.height() - 3).rgb(), surface.rgb());
        }
        Theme::instance()->setMode(original);
    }

    void hangingIndentFollowsEdits() {
        MarkdownEditor e;
        e.resize(800, 600);
        e.show();
        e.setMode(MarkdownHighlighter::Live);
        e.setMarkdown(QStringLiteral("text"));
        QCOMPARE(e.document()->begin().blockFormat().leftMargin(), 0.0);
        QTextCursor c(e.document());
        e.setTextCursor(c);
        e.insertPlainText(QStringLiteral("> "));
        // Wrapped lines of a quote hang under its text.
        const qreal hang = e.document()->begin().blockFormat().leftMargin();
        QVERIFY(hang > 0);
        QCOMPARE(e.document()->begin().blockFormat().textIndent(), -hang);
        e.undo();
        QCOMPARE(e.markdown(), QStringLiteral("text"));
        QCOMPARE(e.document()->begin().blockFormat().leftMargin(), 0.0);
        e.redo();
        QCOMPARE(e.document()->begin().blockFormat().leftMargin(), hang);
    }

    void liveTableKeepsGridAtCaret() {
        MarkdownEditor e;
        e.resize(800, 600);
        e.show();
        e.setMode(MarkdownHighlighter::Live);
        e.setMarkdown(QStringLiteral("x\n\n| a | b |\n|---|---|\n| 1 | 2 |\n| 3 | 4 |\n\ny"));
        for (int i = 2; i <= 5; ++i) {
            const auto *info = static_cast<BlockInfo *>(e.document()->findBlockByNumber(i).userData());
            QVERIFY(info && info->kind == BlockInfo::Table);
            QCOMPARE(info->tableRow, i - 2);
        }
        e.activateWindow();
        e.setFocus();
        QVERIFY(QTest::qWaitForWindowActive(&e));
        e.setTextCursor(QTextCursor(e.document()->findBlockByNumber(4)));
        // A caret in a live table keeps the grid; cell editing is an overlay.
        for (int i = 2; i <= 5; ++i) QVERIFY(!static_cast<BlockInfo *>(e.document()->findBlockByNumber(i).userData())->active);
        QVERIFY(!static_cast<BlockInfo *>(e.document()->findBlockByNumber(0).userData())->active);
    }

    void rendererTasksAndFiles() {
        RenderOptions o;
        o.interactiveTasks = true;
        o.resourceKind = [](const QString &) { return QStringLiteral("file"); };
        o.resourceName = [](const QString &) { return QStringLiteral("doc.pdf"); };
        const QString html = renderMarkdown(QStringLiteral("- [ ] a\n- [x] b\n\n![doc.pdf](ivy://res/abcdefgh12345678)"), o);
        QVERIFY(html.contains(QLatin1String("ivy-task:0")));
        QVERIFY(html.contains(QLatin1String("ivy-task:1")));
        QVERIFY(html.contains(QLatin1String("class=\"file\"")));
    }

    void aboutShowsCoreVersion() {
        SettingsDialog dlg(nullptr);
        dlg.showAboutTab();
        auto *core = dlg.findChild<QLabel *>(QStringLiteral("aboutCoreVersion"));
        QVERIFY(core);
        QVERIFY(core->text().contains(QStringLiteral(IVY_CORE_DESCRIBE)));
        QVERIFY(QStringLiteral(IVY_CORE_DESCRIBE) != QLatin1String("unknown"));
        QVERIFY(core->toolTip().contains(QStringLiteral(IVY_CORE_COMMIT)));
    }

    void aboutCheckUpdateButton() {
        SettingsDialog dlg(nullptr);
        dlg.showAboutTab();
        auto *button = dlg.findChild<QPushButton *>(QStringLiteral("aboutCheckUpdate"));
        auto *status = dlg.findChild<QLabel *>(QStringLiteral("aboutUpdateStatus"));
        QVERIFY(button);
        QVERIFY(status);
        QVERIFY(status->isHidden());
        QSignalSpy spy(&dlg, &SettingsDialog::checkUpdates);
        button->click();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(dlg.result(), 0);
        QVERIFY(!button->isEnabled());
        QCOMPARE(button->text(), T("正在检查更新…"));
        QVERIFY(status->isHidden());

        const QString doneText = T("没有找到更新的版本，请稍后再试");
        dlg.setUpdateStatus(false, doneText);
        QVERIFY(button->isEnabled());
        QCOMPARE(button->text(), T("检查更新"));
        QVERIFY(!status->isHidden());
        QCOMPARE(status->text(), doneText);
    }

    void manualUpdateShowsCheckingDialog() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString prevRoot = vaults::dataRoot();
        vaults::setDataRoot(tmp.path());
        const auto restoreRoot = qScopeGuard([&] { vaults::setDataRoot(prevRoot); });

        QWidget host;
        updater::check(&host, updater::Reason::Manual);
        auto *progress = host.findChild<QProgressDialog *>(QStringLiteral("updateCheckProgress"), Qt::FindDirectChildrenOnly);
        QVERIFY(progress);
        QCOMPARE(progress->labelText(), T("正在检查更新…"));
        QVERIFY(progress->isVisible());
        auto *cancelBtn = progress->findChild<QPushButton *>();
        QVERIFY(cancelBtn);
        cancelBtn->click();
        QCoreApplication::processEvents();
        QVERIFY(!host.findChild<QObject *>(QStringLiteral("updateCheckSession"), Qt::FindDirectChildrenOnly));
    }

    void aboutAnonymousStatsToggle() {
        QSettings settings;
        const bool hadKey = settings.contains(QStringLiteral("stats/anonymous"));
        const QVariant prevVal = settings.value(QStringLiteral("stats/anonymous"));
        const auto restore = qScopeGuard([&] {
            if (hadKey) settings.setValue(QStringLiteral("stats/anonymous"), prevVal);
            else settings.remove(QStringLiteral("stats/anonymous"));
        });

        settings.remove(QStringLiteral("stats/anonymous"));
        QVERIFY(Prefs::instance()->anonymousStats());

        SettingsDialog dlg(nullptr);
        dlg.showAboutTab();
        auto *cb = dlg.findChild<QCheckBox *>(QStringLiteral("aboutAnonymousStats"));
        QVERIFY(cb);
        QVERIFY(cb->isChecked());

        cb->setChecked(false);
        QVERIFY(!Prefs::instance()->anonymousStats());
        cb->setChecked(true);
        QVERIFY(Prefs::instance()->anonymousStats());
    }

    void updaterUsageStatsAndHeaders() {
        QVERIFY(!updater::isValidInstallId(QStringLiteral("short")));
        QVERIFY(!updater::isValidInstallId(QString(65, u'a')));
        QVERIFY(!updater::isValidInstallId(QStringLiteral("not-hex-zzzzzzzzzzzzzzzz")));
        QVERIFY(!updater::isValidInstallId(QStringLiteral("0123456789abcdef;drop")));
        QVERIFY(updater::isValidInstallId(QStringLiteral("01234567-89ab-4def-8123-456789abcdef")));

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString first = updater::installIdIn(tmp.path());
        QVERIFY(updater::isValidInstallId(first));
        QCOMPARE(updater::installIdIn(tmp.path()), first);

        // Existing uppercase + whitespace id is trimmed and lowercased.
        {
            QFile f(tmp.filePath(QStringLiteral("install-id")));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("  ABCDEF0123456789ABCDEF \n");
        }
        QCOMPARE(updater::installIdIn(tmp.path()), QStringLiteral("abcdef0123456789abcdef"));

        // Corrupted file is replaced with a fresh valid id.
        {
            QFile f(tmp.filePath(QStringLiteral("install-id")));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("corrupted!");
        }
        const QString replaced = updater::installIdIn(tmp.path());
        QVERIFY(updater::isValidInstallId(replaced));
        QVERIFY(replaced != QStringLiteral("abcdef0123456789abcdef"));

        // Unwritable directory (path is a regular file) returns empty rather than an unpersisted id.
        const QString blocker = tmp.filePath(QStringLiteral("not-a-dir"));
        {
            QFile f(blocker);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("x");
        }
        QVERIFY(updater::installIdIn(blocker).isEmpty());
        QVERIFY(updater::installIdIn(QString()).isEmpty());

        // Check path carries reason query param.
        QVERIFY(updater::buildCheckPath(updater::Reason::Startup).contains(QStringLiteral("&reason=startup")));
        QVERIFY(updater::buildCheckPath(updater::Reason::Periodic).contains(QStringLiteral("&reason=periodic")));
        QVERIFY(updater::buildCheckPath(updater::Reason::Manual).contains(QStringLiteral("&reason=manual")));

        // Headers respect opt-out without creating an install-id file.
        QTemporaryDir optOutDir;
        QVERIFY(optOutDir.isValid());
        QVERIFY(updater::checkHeaders(false, optOutDir.path()).isEmpty());
        QVERIFY(!QFileInfo::exists(optOutDir.filePath(QStringLiteral("install-id"))));

        const auto headers = updater::checkHeaders(true, optOutDir.path());
        QCOMPARE(headers.size(), 1);
        QCOMPARE(headers.first().first, QByteArray(updater::kInstallHeader));
        QCOMPARE(QString::fromUtf8(headers.first().second), updater::installIdIn(optOutDir.path()));

        // official::fetch sends headers on primary and fallback sites.
        OfficialNetwork net;
        net.failCount = 1; // force fallback from ivynote.net to ivynote.app
        QObject ctx;
        bool accepted = false;
        const QString path = updater::buildCheckPath(updater::Reason::Startup);
        official::fetch(&net, &ctx, path, [&](const QJsonObject &obj) {
            accepted = obj.contains(QStringLiteral("update_available"));
            return accepted;
        }, {}, headers);
        QTRY_VERIFY(accepted);
        QCOMPARE(net.seen.size(), 2);
        QCOMPARE(net.seen[0].url().toString(), QStringLiteral("https://ivynote.net") + path);
        QCOMPARE(net.seen[1].url().toString(), QStringLiteral("https://ivynote.app") + path);
        QCOMPARE(net.seen[0].rawHeader(updater::kInstallHeader), headers.first().second);
        QCOMPARE(net.seen[1].rawHeader(updater::kInstallHeader), headers.first().second);
    }

    void slashCommandMenuAndPinyin() {
        MarkdownEditor editor;
        editor.resize(700, 500);
        editor.show();
        editor.setMarkdown(QString());
        QTest::keyClicks(&editor, QStringLiteral("/bg"));
        QVERIFY(editor.inlinePopupVisible());
        const QStringList ids = editor.inlinePopupItemIds();
        QVERIFY(!ids.isEmpty());
        QCOMPARE(ids.first(), QStringLiteral("table"));
        QTest::keyClick(&editor, Qt::Key_Return);
        QVERIFY(!editor.inlinePopupVisible());
        QVERIFY(editor.markdown().contains(QStringLiteral("| ")));
        QVERIFY(!editor.markdown().contains(QStringLiteral("/bg")));

        // Suppressed inside fenced code blocks.
        editor.setMarkdown(QStringLiteral("```md\n\n```"));
        editor.setTextCursor(QTextCursor(editor.document()->findBlockByNumber(1)));
        QTest::keyClicks(&editor, QStringLiteral("/bg"));
        QVERIFY(!editor.inlinePopupVisible());

        // showInsertMenu auto-inserts '/' and Escape reverts it.
        editor.setMarkdown(QStringLiteral("hello"));
        editor.moveCursor(QTextCursor::End);
        editor.showInsertMenu();
        QVERIFY(editor.inlinePopupVisible());
        QTest::keyClick(&editor, Qt::Key_Escape);
        QVERIFY(!editor.inlinePopupVisible());
        QCOMPARE(editor.markdown(), QStringLiteral("hello"));
    }

    void atDateCompletionAndTaskRendering() {
        MarkdownEditor editor;
        editor.resize(700, 500);
        editor.show();
        editor.setMarkdown(QStringLiteral("- [ ] 周报 "));
        editor.moveCursor(QTextCursor::End);
        QInputMethodEvent ime;
        ime.setCommitString(QStringLiteral("@明天 9点"));
        QApplication::sendEvent(&editor, &ime);
        QVERIFY(editor.inlinePopupVisible());
        QTest::keyClick(&editor, Qt::Key_Return);
        QVERIFY(!editor.inlinePopupVisible());
        const QString expectedDate = QDate::currentDate().addDays(1).toString(Qt::ISODate);
        QCOMPARE(editor.markdown(), QStringLiteral("- [ ] 周报 📅 %1 09:00").arg(expectedDate));

        // Styled task chips in the native MarkdownView.
        MarkdownView v;
        v.resize(700, 400);
        RenderOptions o;
        v.setMarkdown(
            QStringLiteral("- [ ] standup 📅 %1 09:00 🔁 every day\n- [x] done 📅 2026-01-01 ✅ 2026-01-01").arg(expectedDate), o);
        QCOMPARE(v.scene().taskBoxes.size(), 2);
        QVERIFY(v.scene().objectPlainText.size() >= 4); // due + repeat + done-date + done-stamp chips
    }

    void readModeKeepsUndoAndSupportsFind() {
        NotePane pane;
        pane.resize(900, 650);
        for (QWidget *child : pane.findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) child->setEnabled(true);
        pane.editor()->setReadOnly(false);
        pane.editor()->setMarkdown(QStringLiteral("alpha Beta"));
        pane.editor()->moveCursor(QTextCursor::End);
        QTest::keyClicks(pane.editor(), QStringLiteral(" alpha"));
        QVERIFY(pane.editor()->document()->isUndoAvailable());
        pane.show();

        QSignalSpy spy(&pane, &NotePane::readingChanged);
        pane.setReading(true);
        QVERIFY(pane.isReading());
        QCOMPARE(spy.count(), 1);
        QVERIFY(pane.preview()->isVisible());
        QVERIFY(pane.editor()->isHidden());

        // Find works in Read mode against MarkdownView without modifying source.
        pane.showFind();
        auto *input = pane.findChild<QLineEdit *>(QStringLiteral("noteFindText"));
        QVERIFY(input);
        input->setText(QStringLiteral("alpha"));
        QCOMPARE(pane.preview()->textCursor().selectedText(), QStringLiteral("alpha"));
        QCOMPARE(pane.preview()->extraSelections().size(), 2);

        // Exiting Read mode restores editor with intact undo stack.
        pane.setReading(false);
        QVERIFY(!pane.isReading());
        QVERIFY(pane.editor()->isVisible());
        QVERIFY(pane.editor()->document()->isUndoAvailable());
        pane.editor()->undo();
        QCOMPARE(pane.editor()->markdown(), QStringLiteral("alpha Beta"));
    }

    void shelfReordersByDragAndKeyboard() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        VaultInfo info;
        info.name = QStringLiteral("OrderTest");
        info.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(info, &msg));
        // Opens in the manual order, as chosen before.
        QSettings().setValue(QStringLiteral("vault/%1/sort").arg(info.id), int(SortBy::Manual));
        Session::OpenError err = Session::OpenError::None;
        std::unique_ptr<Session> session(Session::open(info, {}, &err, &msg));
        QVERIFY(session != nullptr);
        SyncEngine *e = session->engine();
        const Folder f = e->createFolder(QStringLiteral("F"));
        QHash<QString, QString> id;
        const QStringList titles{"a", "b", "c", "d"};
        for (int i = 0; i < titles.size(); ++i) id[titles[i]] = e->createNote({.title = titles[i], .createdAt = 1700000000000 - i * 1000}).id;
        const Note inside = e->createNote({.title = "in", .folderId = f.id, .createdAt = 1700000000000});

        Shelf shelf;
        shelf.resize(260, 500);
        shelf.setSession(session.get());
        shelf.show();
        QVERIFY(QTest::qWaitForWindowExposed(&shelf));
        auto *view = shelf.findChild<ShelfView *>();
        QVERIFY(view);
        auto *model = static_cast<ShelfModel *>(view->model());
        auto root = [&] {
            QString s;
            for (const ShelfRow &r : model->rows())
                if (r.kind == TreeRow::NoteRow && r.parent.isEmpty()) s += r.label;
            return s;
        };
        QCOMPARE(root(), QStringLiteral("abcd"));

        auto drop = [&](const QStringList &ids, const QString &on, bool lower) {
            const QRect r = view->visualRect(model->index(model->indexOfKey(on), 0));
            const QPoint pos(r.center().x(), lower ? r.bottom() - 4 : r.top() + 4);
            QMimeData mime;
            mime.setData("application/x-ivynote-note", ids.join(u'\n').toUtf8());
            QDragEnterEvent enter(pos, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &enter);
            QDragMoveEvent over(pos, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &over);
            const QString line = view->delegate()->lineKey;
            QDropEvent ev(pos, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &ev);
            return line;
        };
        QCOMPARE(drop({id["d"]}, "/" + id["a"], true), "/" + id["a"]);
        QCOMPARE(root(), QStringLiteral("adbc"));
        QVERIFY(view->delegate()->lineKey.isEmpty());
        drop({id["a"], id["d"]}, "/" + id["c"], true);
        QCOMPARE(root(), QStringLiteral("bcad"));
        // Next to a note of another notebook: filed and placed in one go.
        shelf.setCurrentNote(inside.id);
        drop({id["b"]}, f.id + "/" + inside.id, false);
        QCOMPARE(root(), QStringLiteral("cad"));
        QCOMPARE(e->note(id["b"])->folderId, f.id);
        QVERIFY(model->indexOfKey(f.id + "/" + id["b"]) < model->indexOfKey(f.id + "/" + inside.id));
        // On a notebook itself a note is only filed, without a line.
        QVERIFY(drop({id["d"]}, f.id, false).isEmpty());
        QCOMPARE(e->note(id["d"])->folderId, f.id);

        shelf.setCurrentNote(id["a"]);
        view->setCurrentIndex(model->index(model->indexOfKey("/" + id["a"]), 0));
        QTest::keyClick(view, Qt::Key_Up, Qt::AltModifier);
        QCOMPARE(root(), QStringLiteral("ac"));
        QCOMPARE(model->row(view->currentIndex().row()).id, id["a"]); // the focus went along
        QTest::keyClick(view, Qt::Key_Up, Qt::AltModifier); // at the top already
        QCOMPARE(root(), QStringLiteral("ac"));
        QTest::keyClick(view, Qt::Key_Down, Qt::AltModifier);
        QCOMPARE(root(), QStringLiteral("ca"));
    }

    void searchOpensNoteDeepInLargeFolder() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        VaultInfo info;
        info.name = QStringLiteral("LargeFolderTest");
        info.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(info, &msg));
        QString folder, target;
        {
            Session::OpenError err = Session::OpenError::None;
            std::unique_ptr<Session> session(Session::open(info, {}, &err, &msg));
            QVERIFY(session != nullptr);
            SyncEngine *e = session->engine();
            folder = e->createFolder(QStringLiteral("Large")).id;
            for (int i = 0; i < 1200; ++i) {
                const Note n = e->createNote({.title = QStringLiteral("note%1x").arg(i), .body = QStringLiteral("body%1x").arg(i), .folderId = folder, .createdAt = 1700000000000 - i * 1000});
                if (i == 1100) target = n.id;
            }
        }
        QSettings().setValue(QStringLiteral("vault/%1/sort").arg(info.id), int(SortBy::Created));
        vaults::setLastOpened(info.id);

        MainWindow window;
        window.resize(1100, 700);
        window.start();
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *shelf = window.findChild<Shelf *>();
        auto *pane = window.findChild<NotePane *>();
        auto *view = window.findChild<ShelfView *>();
        QVERIFY(shelf && pane && view);
        auto *model = static_cast<ShelfModel *>(view->model());

        emit shelf->searchRequested();
        auto *palette = window.findChild<CommandPalette *>();
        QVERIFY(palette);
        auto *input = palette->findChild<QLineEdit *>();
        auto *list = palette->findChild<QListWidget *>();
        QTest::keyClicks(input, QStringLiteral("note1100x"));
        QTRY_COMPARE(list->count(), 1);
        QTest::keyClick(input, Qt::Key_Return);

        // The note is on the page, and picked and in view on the shelf.
        QTRY_COMPARE(pane->noteId(), target);
        QCOMPARE(pane->editor()->markdown(), QStringLiteral("body1100x"));
        QVERIFY(pane->isVisible());
        const int row = model->indexOfKey(folder + u'/' + target);
        QVERIFY(row >= 0);
        QCOMPARE(view->currentIndex().row(), row);
        QVERIFY(view->viewport()->rect().contains(view->visualRect(model->index(row, 0))));
        window.quitApp();
    }

    void shelfLoadsLongBranchesUpToTheOpenNote() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        VaultInfo info;
        info.name = QStringLiteral("LongBranchTest");
        info.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(info, &msg));
        QSettings().setValue(QStringLiteral("vault/%1/sort").arg(info.id), int(SortBy::Created));
        Session::OpenError err = Session::OpenError::None;
        std::unique_ptr<Session> session(Session::open(info, {}, &err, &msg));
        QVERIFY(session != nullptr);
        SyncEngine *e = session->engine();
        const QString folder = e->createFolder(QStringLiteral("F")).id;
        QStringList root, filed;
        for (int i = 0; i < 350; ++i) {
            root << e->createNote({.title = "r", .createdAt = 1700000000000 - i * 1000}).id;
            filed << e->createNote({.title = "f", .folderId = folder, .createdAt = 1700000000000 - i * 1000}).id;
        }
        Shelf shelf;
        shelf.resize(260, 500);
        shelf.setSession(session.get());
        auto *view = shelf.findChild<ShelfView *>();
        auto *model = static_cast<ShelfModel *>(view->model());
        auto left = [&](const QString &branch) {
            const int at = model->indexOfKey(branch + QStringLiteral("/more"));
            return at < 0 ? 0 : model->row(at).count;
        };
        auto current = [&] { return view->currentIndex().isValid() ? model->row(view->currentIndex().row()).id : QString(); };

        // Only the pages it takes, and only in the note's own branch.
        shelf.setCurrentNote(filed[150]);
        QCOMPARE(current(), filed[150]);
        QCOMPARE(left(folder), 150);
        QCOMPARE(left(QString()), 250);
        shelf.setCurrentNote(root[100]);
        QCOMPARE(current(), root[100]);
        QCOMPARE(left(QString()), 150);
        // Going back up keeps what is loaded.
        shelf.setCurrentNote(root[0]);
        QCOMPARE(left(QString()), 150);

        // In the trash as well.
        NotePatch bin;
        bin.trashed = true;
        for (const QString &id : std::as_const(filed)) e->updateNote(id, bin);
        shelf.rebuild();
        QString last;
        for (const Note *n : sortNotes(e->noteList(), SortBy::Created, SortDir::Desc))
            if (n->trashed()) last = n->id;
        shelf.setCurrentNote(last);
        QCOMPARE(current(), last);
        QCOMPARE(left(QStringLiteral("v:trash")), 0);
    }

    void shelfLoadsWhileScrollingAndKeepsThePlace() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        VaultInfo info;
        info.name = QStringLiteral("LazyTest");
        info.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(info, &msg));
        Session::OpenError err = Session::OpenError::None;
        std::unique_ptr<Session> session(Session::open(info, {}, &err, &msg));
        QVERIFY(session != nullptr);
        SyncEngine *e = session->engine();
        const QString folder = e->createFolder(QStringLiteral("F")).id;
        for (int i = 0; i < 450; ++i) e->createNote({.title = QString::number(i), .createdAt = 1700000000000 - i * 1000});
        const Note inside = e->createNote({.title = "in", .folderId = folder, .createdAt = 1700000000000});

        auto shelf = std::make_unique<Shelf>();
        ShelfView *view = nullptr;
        ShelfModel *model = nullptr;
        auto open = [&] {
            shelf->resize(260, 500);
            shelf->setSession(session.get());
            view = shelf->findChild<ShelfView *>();
            model = static_cast<ShelfModel *>(view->model());
        };
        auto show = [&] {
            shelf->show();
            return QTest::qWaitForWindowExposed(shelf.get());
        };
        auto left = [&] {
            const int at = model->indexOfKey(QStringLiteral("/more"));
            return at < 0 ? 0 : model->row(at).count;
        };
        auto topOf = [&](const QString &key) { return view->visualRect(model->index(model->indexOfKey(key), 0)).top(); };
        auto topKey = [&] { return model->row(view->indexAt(QPoint(1, 0)).row()).key; };
        auto focus = [&] { return view->currentIndex().isValid() ? model->row(view->currentIndex().row()).key : QString(); };
        open();
        QVERIFY(show());
        QTest::qWait(30);
        QScrollBar *bar = view->verticalScrollBar();
        QCOMPARE(left(), 350); // far from the end nothing more loads

        // Near the end the next page comes in, under a view that stays put and
        // without taking the keyboard off its row.
        view->setCurrentIndex(model->index(model->indexOfKey(folder), 0));
        bar->setValue(bar->maximum() - 600);
        const QString top = topKey();
        const int y = topOf(top);
        QTRY_COMPARE(left(), 250);
        QTest::qWait(30);
        QCOMPARE(left(), 250);
        QCOMPARE(topKey(), top);
        QCOMPARE(topOf(top), y);
        QCOMPARE(focus(), folder);
        QVERIFY(view->delegate()->fresh.isEmpty());

        // An edit moves the first visible note to the top; the rest stays.
        const int row = view->indexAt(QPoint(1, 0)).row();
        const QString next = model->row(row + 1).key;
        const int nextY = topOf(next);
        NotePatch edit;
        edit.body = QStringLiteral("edited");
        e->updateNote(model->row(row).id, edit);
        shelf->rebuild();
        QCOMPARE(topOf(next), nextY);

        // The place survives closing the vault, with a shelf made anew, and the
        // open note is not scrolled to.
        shelf->setCurrentNote(inside.id);
        bar->setValue(1500);
        const QString place = topKey();
        shelf->setSession(nullptr);
        shelf = std::make_unique<Shelf>();
        open();
        shelf->setCurrentNote(inside.id);
        QVERIFY(show());
        QTest::qWait(30);
        bar = view->verticalScrollBar();
        QCOMPARE(bar->value(), 1500);
        QCOMPARE(topKey(), place);
        QCOMPARE(left(), 250);
        // Opened again it is.
        shelf->setCurrentNote(inside.id);
        QVERIFY(topOf(folder + u'/' + inside.id) >= 0);

        // End goes to the very end.
        QTest::keyClick(view, Qt::Key_End);
        QCOMPARE(left(), 0);
        QCOMPARE(view->currentIndex().row(), model->rowCount() - 1);
        QVERIFY(view->viewport()->rect().contains(view->visualRect(view->currentIndex())));
    }

    void largePasteLaysOutEveryLine_data() {
        QTest::addColumn<int>("before"); // sections in the note already
        QTest::addColumn<int>("after");  // of them, below the cursor
        QTest::addColumn<bool>("settled"); // Qt has finished laying the note out
        for (const int n : {0, 1, 3, 60})
            for (const int below : n < 3 ? QList<int>{0} : QList<int>{0, n / 2})
                for (const bool settled : {false, true})
                    QTest::addRow("%d sections, %d below, %s", n, below, settled ? "settled" : "just opened") << n << below << settled;
    }

    void largePasteLaysOutEveryLine() {
        QFETCH(int, before);
        QFETCH(int, after);
        QFETCH(bool, settled);
        auto sections = [](int n) {
            QString s;
            for (int i = 0; i < n; ++i) {
                s += QStringLiteral("## Section %1\n\nSome text before the table.\n\n| Name | What it says | Then |\n| --- | --- | --- |\n").arg(i);
                for (int r = 0; r < 8; ++r)
                    s += QStringLiteral("| **row %1.%2** | a longer cell that has to wrap in its column to fit the page at all | %2 |\n").arg(i).arg(r);
                s += QStringLiteral("\n- one\n- two\n\n");
            }
            return s;
        };
        MarkdownEditor e;
        e.resize(800, 600);
        e.show();
        QVERIFY(QTest::qWaitForWindowExposed(&e));
        e.setFocus();
        e.setMarkdown(sections(before));
        if (settled) QTest::qWait(300);
        QTextCursor c = e.textCursor();
        c.setPosition(int(sections(before - after).size()));
        e.setTextCursor(c);
        QApplication::clipboard()->setText(sections(60));
        e.paste();
        QTest::qWait(500);

        // Every line has its room: tables are painted over their source lines
        // and would land on top of each other.
        auto collapsed = [&] {
            QAbstractTextDocumentLayout *layout = e.document()->documentLayout();
            QStringList lines;
            qreal last = -1;
            for (QTextBlock b = e.document()->begin(); b.isValid(); b = b.next()) {
                const QRectF r = layout->blockBoundingRect(b);
                if (r.height() <= 0 || r.top() <= last) lines << QString::number(b.blockNumber());
                last = r.top();
            }
            return lines.join(u' ');
        };
        QCOMPARE(collapsed(), QString());
        e.undo();
        QTest::qWait(50);
        QCOMPARE(e.markdown(), sections(before));
        QCOMPARE(collapsed(), QString());
        e.redo();
        QTest::qWait(50);
        QCOMPARE(collapsed(), QString());
    }

    void longTitleShowsItsStart() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        VaultInfo info;
        info.name = QStringLiteral("TitleTest");
        info.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(info, &msg));
        Session::OpenError err = Session::OpenError::None;
        std::unique_ptr<Session> session(Session::open(info, {}, &err, &msg));
        QVERIFY(session != nullptr);
        const QString longTitle = QStringLiteral("开头 ") + QString(200, u'长') + QStringLiteral(" 结尾");
        const Note n = session->engine()->createNote({.title = longTitle, .body = QStringLiteral("body")});

        NotePane pane;
        pane.resize(700, 500);
        pane.setSession(session.get());
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));
        pane.setNote(n.id);
        auto *title = pane.findChild<QLineEdit *>(QStringLiteral("noteTitle"));
        QVERIFY(title);
        QCOMPARE(title->text(), longTitle);
        // Opened: the start is in view, the tail is cut off.
        QCOMPARE(title->cursorPosition(), 0);
        QVERIFY(title->inputMethodQuery(Qt::ImCursorRectangle).toRect().left() < title->width() / 2);

        // After editing at the end, leaving the field goes back to the start.
        pane.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&pane));
        title->setFocus();
        QTRY_VERIFY(title->hasFocus());
        title->end(false);
        QCOMPARE(title->cursorPosition(), int(longTitle.size()));
        pane.editor()->setFocus();
        QTRY_COMPARE(title->cursorPosition(), 0);
    }

    void diffDialogCompareAndAppend() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        VaultInfo info;
        info.name = QStringLiteral("DiffTest");
        info.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(info, &msg));
        Session::OpenError err = Session::OpenError::None;
        std::unique_ptr<Session> session(Session::open(info, {}, &err, &msg));
        QVERIFY(session != nullptr);

        const Note base = session->engine()->createNote({.title = QStringLiteral("周报"), .body = QStringLiteral("line1\nold text\nline3")});
        const Note copy = session->engine()->createNote({.title = QStringLiteral("周报 (冲突副本 2026-05-01)"), .body = QStringLiteral("line1\nnew text\nline3")});

        NoteDiffDialog dlg(session.get(), base.id, QString());
        dlg.show();
        QCoreApplication::processEvents();
        // Auto-picks the conflict counterpart and renders diff HTML.
        auto *browser = dlg.findChild<QTextBrowser *>();
        QVERIFY(browser && browser->isVisible());
        const QString html = browser->toHtml();
        QVERIFY(html.contains(QStringLiteral("old")));
        QVERIFY(html.contains(QStringLiteral("new")));

        // Append right content into base note.
        QPushButton *appendBtn = nullptr;
        for (QPushButton *b : dlg.findChildren<QPushButton *>()) {
            if (b->text() == T("将右侧追加到当前")) {
                appendBtn = b;
                break;
            }
        }
        QVERIFY(appendBtn && appendBtn->isEnabled());
        appendBtn->click();
        QCoreApplication::processEvents();
        const Note *updated = session->engine()->note(base.id);
        QVERIFY(updated);
        QVERIFY(updated->body.contains(QStringLiteral("old text")));
        QVERIFY(updated->body.contains(QStringLiteral("new text")));
        Q_UNUSED(copy);
        session->close();
    }

    void agendaPanelTreeToggleAndBadge() {
        QTemporaryDir dir;
        vaults::setDataRoot(dir.path());
        VaultInfo info;
        info.name = QStringLiteral("AgendaTest");
        info.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(info, &msg));
        Session::OpenError err = Session::OpenError::None;
        std::unique_ptr<Session> session(Session::open(info, {}, &err, &msg));
        QVERIFY(session != nullptr);

        const QString yesterday = QDate::currentDate().addDays(-1).toString(Qt::ISODate);
        const QString today = QDate::currentDate().toString(Qt::ISODate);
        const Note n = session->engine()->createNote({
            .title = QStringLiteral("Tasks"),
            .body = QStringLiteral("- [ ] overdue item 📅 %1\n- [ ] today item 📅 %2\n- [x] finished today 📅 %2 ✅ %2\n").arg(yesterday, today),
        });
        session->engine()->createNote({
            .title = QStringLiteral("Locked"),
            .body = QStringLiteral("```ivy-encrypted\nv: 1\n```"),
        });

        AgendaPanel panel;
        panel.setShowDone(false);
        panel.resize(320, 500);
        panel.show();
        QSignalSpy badgeSpy(&panel, &AgendaPanel::badgeChanged);
        QSignalSpy toggleSpy(&panel, &AgendaPanel::taskToggled);

        panel.setSession(session.get());
        QVERIFY(badgeSpy.count() >= 1);
        QCOMPARE(badgeSpy.last().at(0).toInt(), 2);     // 1 overdue + 1 today
        QCOMPARE(badgeSpy.last().at(1).toBool(), true); // hasOverdue

        auto *list = panel.findChild<QListWidget *>();
        QVERIFY(list);
        const int rowsBefore = list->count();
        // Branches Overdue + Today are open by default: 2 headers + 2 open tasks = 4 rows.
        QCOMPARE(rowsBefore, 4);

        // Clicking the checkbox zone on the first task row (row 1) emits taskToggled.
        const QRect itemRect = list->visualItemRect(list->item(1));
        QTest::mousePress(list->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(itemRect.left() + 18, itemRect.center().y()));
        QCOMPARE(toggleSpy.count(), 1);
        QCOMPARE(toggleSpy.first().at(0).toString(), n.id);
        QCOMPARE(toggleSpy.first().at(1).toInt(), 0);

        // Enabling Show Done reveals the completed-today task (5 rows total).
        panel.setShowDone(true);
        QCOMPARE(list->count(), 5);
        panel.setShowDone(false);
        session->close();
    }

    void defaultOpenModeAndToolbarCleanup() {
        // Slash popup uses native painting/palette (no QSS override on list/scrollbar).
        MarkdownEditor editor;
        auto *popup = editor.findChild<QWidget *>(QStringLiteral("editorInlinePopup"));
        QVERIFY(popup);
        QVERIFY(popup->styleSheet().isEmpty());

        // Read mode and Diff buttons are tucked into More menu instead of top bar.
        NotePane pane;
        QVERIFY(!pane.findChild<QWidget *>(QStringLiteral("readButton")));
        QVERIFY(!pane.findChild<QWidget *>(QStringLiteral("diffButton")));

        // Default open mode setting supports Live (default), Source, Split, and Read.
        const int savedMode = Prefs::instance()->editorMode();
        QSettings().remove(QStringLiteral("ui/editorMode"));
        QCOMPARE(Prefs::instance()->editorMode(), int(OpenMode::Live));

        SettingsDialog dlg(nullptr);
        auto *modeBox = dlg.findChild<QComboBox *>(QStringLiteral("defaultOpenModeBox"));
        QVERIFY(modeBox);
        QCOMPARE(modeBox->count(), 4);
        QCOMPARE(modeBox->currentIndex(), int(OpenMode::Live));
        QCOMPARE(modeBox->itemText(int(OpenMode::Live)), T("所见即所得"));
        QCOMPARE(modeBox->itemText(int(OpenMode::Source)), T("源码"));
        QCOMPARE(modeBox->itemText(int(OpenMode::Split)), T("双栏"));
        QCOMPARE(modeBox->itemText(int(OpenMode::Read)), T("阅读模式"));

        modeBox->setCurrentIndex(int(OpenMode::Read));
        QCOMPARE(Prefs::instance()->editorMode(), int(OpenMode::Read));

        // prepareOpenMode cleanly puts NotePane into Read mode before setNote.
        pane.prepareOpenMode(EditorMode::Live, true);
        QVERIFY(pane.isReading());
        QCOMPARE(pane.editorMode(), EditorMode::Live);

        Prefs::instance()->setEditorMode(savedMode);
    }

    void localBackupDialogAndSettingsVisibility() {
        QTemporaryDir root;
        vaults::setDataRoot(root.path());

        VaultInfo localInfo;
        localInfo.name = QStringLiteral("LocalDiary");
        localInfo.kind = VaultInfo::Local;
        QString msg;
        QVERIFY(vaults::create(localInfo, &msg));
        Session::OpenError err = Session::OpenError::None;
        std::unique_ptr<Session> local(Session::open(localInfo, {}, &err, &msg));
        QVERIFY(local != nullptr);
        local->engine()->createNote({.title = QStringLiteral("First entry"), .body = QStringLiteral("Backup test content")});

        VaultInfo remoteInfo;
        remoteInfo.name = QStringLiteral("RemoteCloud");
        remoteInfo.kind = VaultInfo::Remote;
        remoteInfo.server = QStringLiteral("https://example.invalid");
        remoteInfo.username = QStringLiteral("bob");
        QVERIFY(vaults::create(remoteInfo, &msg));
        std::unique_ptr<Session> remote(Session::open(remoteInfo, {}, &err, &msg));
        QVERIFY(remote != nullptr);

        // SettingsDialog shows local backup group for both local (enabled by default)
        // and remote (disabled by default) vaults, and keeps the vault location link aligned.
        {
            SettingsDialog localSettings(local.get());
            localSettings.showVaultTab();
            localSettings.resize(700, 620);
            localSettings.show();
            QCoreApplication::processEvents();
            QVERIFY(localSettings.findChild<QGroupBox *>(QStringLiteral("localBackupGroup")) != nullptr);
            auto *locLbl = localSettings.findChild<QLabel *>(QStringLiteral("vaultLocationLabel"));
            auto *rowTitle = localSettings.findChild<QLabel *>(QStringLiteral("vaultLocationTitle"));
            auto *typeLbl = localSettings.findChild<QLabel *>(QStringLiteral("vaultTypeLabel"));
            QVERIFY(locLbl && rowTitle && typeLbl);
            QVERIFY2(qAbs(locLbl->y() - rowTitle->y()) <= 4,
                     qPrintable(QStringLiteral("location row misaligned: label y=%1, field y=%2")
                                    .arg(rowTitle->y()).arg(locLbl->y())));
            const int hfw = locLbl->heightForWidth(locLbl->width());
            QVERIFY2(locLbl->height() >= hfw && locLbl->height() <= hfw + 4,
                     qPrintable(QStringLiteral("location label height mismatch: loc=%1x%2, hfw=%3")
                                    .arg(locLbl->width()).arg(locLbl->height()).arg(hfw)));
            // When wide enough to fit on one line, the label shrinks cleanly to single-line height.
            localSettings.resize(1200, 620);
            QCoreApplication::processEvents();
            QVERIFY2(locLbl->height() <= typeLbl->height() + 4,
                     qPrintable(QStringLiteral("single-line location bloated: loc=%1x%2, type=%3x%4, hfw=%5")
                                    .arg(locLbl->width()).arg(locLbl->height())
                                    .arg(typeLbl->width()).arg(typeLbl->height())
                                    .arg(locLbl->heightForWidth(locLbl->width()))));
        }
        {
            SettingsDialog remoteSettings(remote.get());
            remoteSettings.showVaultTab();
            QVERIFY(remoteSettings.findChild<QGroupBox *>(QStringLiteral("localBackupGroup")) != nullptr);
            auto *statusLbl = remoteSettings.findChild<QLabel *>(QStringLiteral("localBackupStatusLabel"));
            QVERIFY(statusLbl != nullptr);
            QVERIFY(statusLbl->text().contains(T("已关闭")));
        }

        // LocalBackupDialog for a remote vault defaults to unchecked and supports manual enable + backup.
        {
            remote->engine()->createNote({.title = QStringLiteral("Remote entry"), .body = QStringLiteral("Cloud note body")});
            LocalBackupManager remoteMgr;
            remoteMgr.setSession(remote.get());
            QTemporaryDir remoteBakDir;
            backup::Config rcfg = remoteMgr.config();
            QVERIFY(!rcfg.enabled);
            rcfg.directory = remoteBakDir.filePath(QStringLiteral("remote_bak"));
            remoteMgr.updateConfig(rcfg);

            LocalBackupDialog rdlg(remote.get(), &remoteMgr, false);
            auto *enCheck = rdlg.findChild<QCheckBox *>(QStringLiteral("backupEnabledCheck"));
            auto *saveBtn = rdlg.findChild<QPushButton *>(QStringLiteral("backupSaveBtn"));
            QVERIFY(enCheck && saveBtn);
            QVERIFY(!enCheck->isChecked());
            enCheck->setChecked(true);
            saveBtn->click();
            QVERIFY(backup::loadConfig(remoteInfo).enabled);

            QSignalSpy rDone(&remoteMgr, &LocalBackupManager::backupFinished);
            remoteMgr.runNow(true);
            QTRY_COMPARE(rDone.count(), 1);
            QVERIFY(QFile::exists(QDir(rcfg.directory).filePath(QStringLiteral("Remote entry.md"))));
            remoteMgr.setSession(nullptr);
        }

        // LocalBackupDialog first-run setup & manual backup run.
        LocalBackupManager mgr;
        mgr.setSession(local.get());
        QTemporaryDir bakDir;
        backup::Config cfg = mgr.config();
        cfg.directory = bakDir.filePath(QStringLiteral("bak"));
        mgr.updateConfig(cfg);

        LocalBackupDialog dlg(local.get(), &mgr, true);
        dlg.show();
        QCoreApplication::processEvents();
        QCOMPARE(dlg.windowTitle(), T("本地笔记自动备份设置"));
        QCOMPARE(dlg.selectedDirectory(), cfg.directory);
        QVERIFY(dlg.currentSpaceCheck().valid);

        auto *dirEdit = dlg.findChild<QLineEdit *>(QStringLiteral("backupDirEdit"));
        auto *spaceLbl = dlg.findChild<QLabel *>(QStringLiteral("backupSpaceLabel"));
        auto *hintLbl = dlg.findChild<QLabel *>(QStringLiteral("backupHintLabel"));
        QVERIFY(dirEdit && spaceLbl && hintLbl);
        QVERIFY2(dirEdit->width() >= 350, qPrintable(QStringLiteral("dirEdit width=%1").arg(dirEdit->width())));
        QVERIFY2(spaceLbl->width() >= 350, qPrintable(QStringLiteral("spaceLbl width=%1").arg(spaceLbl->width())));
        for (QLabel *lbl : {spaceLbl, hintLbl}) {
            const int needed = lbl->heightForWidth(lbl->width());
            QVERIFY2(lbl->height() >= needed,
                     qPrintable(QStringLiteral("%1 clipped: height=%2 < needed=%3 (width=%4)")
                                    .arg(lbl->objectName()).arg(lbl->height()).arg(needed).arg(lbl->width())));
        }

        auto *backupNowBtn = dlg.findChild<QPushButton *>(QStringLiteral("backupNowBtn"));
        auto *historyList = dlg.findChild<QListWidget *>(QStringLiteral("backupHistoryList"));
        QVERIFY(backupNowBtn && historyList);
        QSignalSpy doneSpy(&mgr, &LocalBackupManager::backupFinished);
        backupNowBtn->click();
        QTRY_COMPARE(doneSpy.count(), 1);
        QVERIFY(QFile::exists(QDir(cfg.directory).filePath(QStringLiteral("First entry.md"))));
        QVERIFY(QFile::exists(QDir(cfg.directory).filePath(QString::fromLatin1(backup::kManifestFileName))));
        QCOMPARE(historyList->count(), 1);

        mgr.setSession(nullptr);
        local->close();
        remote->close();
        backup::removeConfig(localInfo.id);
        backup::removeConfig(remoteInfo.id);
    }

    void vaultDialogCustomLocationAndOpenExisting() {
        QTemporaryDir root;
        vaults::setDataRoot(root.path());

        // Prepare an existing local vault on disk (unregistered) for OpenExisting verification.
        QTemporaryDir external;
        const QString existingDir = external.filePath(QStringLiteral("ExistingNotes"));
        QString err;
        VaultInfo seed;
        seed.name = QStringLiteral("ExistingNotes");
        seed.kind = VaultInfo::Local;
        seed.path = existingDir;
        QVERIFY2(vaults::create(seed, &err), qPrintable(err));
        {
            Session::OpenError oe = Session::OpenError::None;
            std::unique_ptr<Session> s(Session::open(seed, {}, &oe, &err));
            QVERIFY(s != nullptr);
            s->engine()->createNote({.title = QStringLiteral("Old Entry"), .body = QStringLiteral("Still here")});
            s->engine()->persistNow();
            s->close();
        }
        vaults::remove(seed.id, false);
        QVERIFY(vaults::list().isEmpty());

        // 1. Choose page has 3 cards; Local create page has collapsed-by-default advanced location box.
        {
            VaultDialog dlg;
            dlg.show();
            QCoreApplication::processEvents();
            QVERIFY(dlg.findChild<QToolButton *>(QStringLiteral("cardCreateLocal")) != nullptr);
            QVERIFY(dlg.findChild<QToolButton *>(QStringLiteral("cardOpenExisting")) != nullptr);
            QVERIFY(dlg.findChild<QToolButton *>(QStringLiteral("cardConnectServer")) != nullptr);

            dlg.showLocalCreate();
            QCoreApplication::processEvents();
            auto *advToggle = dlg.findChild<QToolButton *>(QStringLiteral("localAdvancedToggle"));
            auto *advBox = dlg.findChild<QWidget *>(QStringLiteral("localAdvancedBox"));
            QVERIFY(advToggle && advBox);
            QVERIFY(!advToggle->isChecked());
            QVERIFY(advBox->isHidden());

            advToggle->click();
            QCoreApplication::processEvents();
            QVERIFY(advToggle->isChecked());
            QVERIFY(!advBox->isHidden());
            QVERIFY(dlg.findChild<QLineEdit *>(QStringLiteral("localPathEdit")) != nullptr);
            QVERIFY(dlg.findChild<QPushButton *>(QStringLiteral("localBrowseBtn")) != nullptr);
            QVERIFY(dlg.findChild<QPushButton *>(QStringLiteral("localResetPathBtn")) != nullptr);
        }

        // 2. OpenExisting page verifies candidate folders live and attaches a valid local vault.
        {
            VaultDialog dlg;
            dlg.show();
            dlg.showOpenExisting();
            QCoreApplication::processEvents();
            auto *pathEdit = dlg.findChild<QLineEdit *>(QStringLiteral("existingPathEdit"));
            auto *statusLbl = dlg.findChild<QLabel *>(QStringLiteral("existingStatusLabel"));
            auto *openBtn = dlg.findChild<QToolButton *>(QStringLiteral("openExistingBtn"));
            QVERIFY(pathEdit && statusLbl && openBtn);
            QVERIFY(!openBtn->isEnabled());

            const QString invalidDir = external.filePath(QStringLiteral("EmptyDir"));
            QVERIFY(QDir().mkpath(invalidDir));
            pathEdit->setText(invalidDir);
            QCoreApplication::processEvents();
            QVERIFY(!openBtn->isEnabled());
            QVERIFY(!statusLbl->isHidden());

            pathEdit->setText(existingDir);
            QCoreApplication::processEvents();
            QVERIFY(openBtn->isEnabled());
            QVERIFY(statusLbl->text().contains(QStringLiteral("ExistingNotes")));

            openBtn->click();
            QCoreApplication::processEvents();
            QCOMPARE(dlg.result(), int(QDialog::Accepted));
            QVERIFY(!dlg.vaultId().isEmpty());
            QCOMPARE(vaults::find(dlg.vaultId()).dir(), QDir::cleanPath(existingDir));
        }

        // 3. SettingsDialog does not expose relocating an existing vault.
        {
            const VaultInfo localInfo = vaults::list().first();
            Session::OpenError oe = Session::OpenError::None;
            std::unique_ptr<Session> local(Session::open(localInfo, {}, &oe, &err));
            QVERIFY(local != nullptr);

            SettingsDialog localSettings(local.get());
            localSettings.showVaultTab();
            QVERIFY(localSettings.findChild<QPushButton *>(QStringLiteral("changeVaultLocationBtn")) == nullptr);
            local->close();
        }
    }

    void manyCachedImagesOpenLazilyWithoutBlocking() {
        QTemporaryDir root;
        vaults::setDataRoot(root.path());

        VaultInfo info;
        info.name = QStringLiteral("PhotoHeavy");
        info.kind = VaultInfo::Local;
        QString err;
        QVERIFY2(vaults::create(info, &err), qPrintable(err));
        Session::OpenError oe = Session::OpenError::None;
        std::unique_ptr<Session> session(Session::open(info, {}, &oe, &err));
        QVERIFY(session != nullptr);

        // Create one realistic photo encoded as JPEG and store 84 attachments in the vault.
        QImage photo(1600, 1200, QImage::Format_RGB32);
        photo.fill(QColor(36, 120, 88));
        {
            QPainter p(&photo);
            p.setPen(QPen(Qt::white, 6));
            p.drawLine(0, 0, 1600, 1200);
        }
        QByteArray jpeg;
        {
            QBuffer buf(&jpeg);
            buf.open(QIODevice::WriteOnly);
            QVERIFY(photo.save(&buf, "JPEG", 85));
        }

        constexpr int kImages = 84;
        QStringList ids;
        ids.reserve(kImages);
        for (int i = 0; i < kImages; ++i) {
            // Insert a valid 6-byte JPEG COM marker right after SOI (FF D8) so every attachment is unique.
            QByteArray uniqueJpeg = jpeg;
            const char com[6] = {'\xff', '\xfe', '\x00', '\x04', char((i >> 8) & 0xff), char(i & 0xff)};
            uniqueJpeg.insert(2, com, 6);
            bool done = false;
            session->engine()->addFile(uniqueJpeg, QStringLiteral("photo_%1.jpg").arg(i), QStringLiteral("image/jpeg"),
                                       [&](AddedFile f) {
                                           QVERIFY(f.ok);
                                           ids << f.id;
                                           done = true;
                                       });
            QTRY_VERIFY(done);
        }
        QCOMPARE(QSet<QString>(ids.begin(), ids.end()).size(), kImages);

        // Build a note mixing standalone image lines and multi-image paragraphs.
        QString body = QStringLiteral("# 活动记录\n\n");
        for (int i = 0; i < kImages; ++i) {
            if (i % 6 == 2 && i + 1 < kImages) {
                body += QStringLiteral("图文段落 %1 ![p%1](ivy://res/%2) 和 ![p%3](ivy://res/%4)\n\n")
                            .arg(i).arg(ids[i]).arg(i + 1).arg(ids[i + 1]);
                ++i;
            } else {
                body += QStringLiteral("![p%1](ivy://res/%2)\n\n").arg(i).arg(ids[i]);
            }
        }
        const Note heavy = session->engine()->createNote({.title = QStringLiteral("84张图片笔记"), .body = body});
        const Note light = session->engine()->createNote({.title = QStringLiteral("普通笔记"), .body = QStringLiteral("hello")});

        NotePane pane;
        pane.resize(900, 700);
        pane.setSession(session.get());
        pane.show();
        QCoreApplication::processEvents();

        // 1. Live mode: opening the 84-image note must NOT synchronously decode offscreen images.
        QElapsedTimer timer;
        timer.start();
        pane.setNote(heavy.id);
        const qint64 firstOpenMs = timer.elapsed();
        qInfo() << "84-image note first open (Live):" << firstOpenMs << "ms";
        QVERIFY2(firstOpenMs < 500, qPrintable(QStringLiteral("first open took %1 ms").arg(firstOpenMs)));
        QVERIFY(session->cachedImage(ids.last(), false).isNull());

        // Trigger paint so visible images at the top start async decoding on the worker pool.
        pane.editor()->viewport()->repaint();
        QTRY_VERIFY(!session->cachedImage(ids.first(), false).isNull());
        // Offscreen bottom image still has not been decoded.
        QVERIFY(session->cachedImage(ids.last(), false).isNull());

        // Scrolling to the bottom triggers lazy loading of the bottom image.
        pane.editor()->verticalScrollBar()->setValue(pane.editor()->verticalScrollBar()->maximum());
        pane.editor()->viewport()->repaint();
        QTRY_VERIFY(!session->cachedImage(ids.last(), false).isNull());

        // 2. Re-opening the note (switching away and back) stays fast.
        pane.setNote(light.id);
        timer.restart();
        pane.setNote(heavy.id);
        const qint64 secondOpenMs = timer.elapsed();
        qInfo() << "84-image note second open (Live):" << secondOpenMs << "ms";
        QVERIFY2(secondOpenMs < 500, qPrintable(QStringLiteral("second open took %1 ms").arg(secondOpenMs)));

        // 3. Read mode (MarkdownView) also opens fast and loads visible images asynchronously without decoding offscreen ones.
        timer.restart();
        pane.setReading(true);
        const qint64 readOpenMs = timer.elapsed();
        qInfo() << "84-image note Read mode open:" << readOpenMs << "ms";
        QVERIFY2(readOpenMs < 500, qPrintable(QStringLiteral("read mode open took %1 ms").arg(readOpenMs)));
        pane.preview()->viewport()->repaint();
        QTRY_VERIFY(!session->cachedImage(ids.first(), false).isNull());
        // Middle offscreen image (never scrolled to) stays unloaded in RAM.
        QVERIFY(session->cachedImage(ids[kImages / 2], false).isNull());

        pane.setSession(nullptr);
        session->close();
    }

    void closeToTraySettingAndFallback() {
        QSettings settings;
        const QVariant prev = settings.value(QStringLiteral("window/closeToTray"));
        const auto restore = qScopeGuard([&] {
            if (prev.isValid()) settings.setValue(QStringLiteral("window/closeToTray"), prev);
            else settings.remove(QStringLiteral("window/closeToTray"));
        });
        // Default: close keeps the app in the tray.
        settings.remove(QStringLiteral("window/closeToTray"));
        QVERIFY(Prefs::instance()->closeToTray());

        {
            SettingsDialog dlg(nullptr);
            auto *box = dlg.findChild<QComboBox *>(QStringLiteral("closeActionBox"));
            QVERIFY(box);
            QCOMPARE(box->count(), 2);
            QCOMPARE(box->currentIndex(), 0);
            auto *noteLabel = dlg.findChild<QLabel *>(QStringLiteral("closeActionNote"));
            QVERIFY(noteLabel);
            QVERIFY(!noteLabel->text().isEmpty());
            box->setCurrentIndex(1);
            QVERIFY(!Prefs::instance()->closeToTray());
            box->setCurrentIndex(0);
            QVERIFY(Prefs::instance()->closeToTray());
        }

        // Without a tray (offscreen here) closing must still quit, never strand
        // an invisible window.
        if (!QSystemTrayIcon::isSystemTrayAvailable()) {
            MainWindow window;
            window.show();
            QVERIFY(!window.closeHidesToTray());
            QVERIFY(window.close());
            QVERIFY(!window.isVisible());
            QVERIFY(!window.isHiddenToTray());
        }

        // "Quit" setting: closing quits.
        Prefs::instance()->setCloseToTray(false);
        {
            MainWindow window;
            window.show();
            QVERIFY(!window.closeHidesToTray());
            QVERIFY(window.close());
            QVERIFY(!window.isHiddenToTray());
        }

        // The Quit action always quits, even with the tray on, and can run twice.
        Prefs::instance()->setCloseToTray(true);
        {
            MainWindow window;
            window.show();
            window.quitApp();
            QVERIFY(!window.isVisible());
            QVERIFY(!window.closeHidesToTray());
            window.quitApp();
            // Once quitting, it cannot be brought back from the tray.
            window.showAndRaise();
            QVERIFY(!window.isVisible());
        }
    }

    void shortcutHintsAndMenuRoles() {
        QVERIFY(shortcutText(QString()).isEmpty());
#ifdef Q_OS_MACOS
        QCOMPARE(replaceShortcutPortable(), QStringLiteral("Ctrl+Alt+F"));
        QVERIFY(!shortcutText(QStringLiteral("Ctrl+K")).contains(QStringLiteral("Ctrl+")));
#else
        QCOMPARE(replaceShortcutPortable(), QStringLiteral("Ctrl+H"));
        QCOMPARE(shortcutText(QStringLiteral("Ctrl+K")), QStringLiteral("Ctrl+K"));
        QCOMPARE(shortcutText(QStringLiteral("Ctrl+Shift+D")), QStringLiteral("Ctrl+Shift+D"));
#endif

        MainWindow window;
        bool hasPrefs = false;
        bool hasAbout = false;
        bool hasQuit = false;
        for (QAction *menuAction : window.menuBar()->actions()) {
#ifdef Q_OS_MACOS
            QVERIFY(!menuAction->text().contains(u'&'));
            QVERIFY(!menuAction->text().contains(QStringLiteral("(")));
#endif
            if (QMenu *menu = menuAction->menu()) {
                for (QAction *a : menu->actions()) {
                    if (a->menuRole() == QAction::PreferencesRole) hasPrefs = true;
                    if (a->menuRole() == QAction::AboutRole) hasAbout = true;
                    if (a->menuRole() == QAction::QuitRole) hasQuit = true;
                }
            }
        }
        QVERIFY(hasPrefs);
        QVERIFY(hasAbout);
        QVERIFY(hasQuit);
    }

    void typographySettingsAndCalibratedLayout() {
        QSettings settings;
        const QVariant prevFs = settings.value(QStringLiteral("ui/fontSize"));
        const QVariant prevLh = settings.value(QStringLiteral("ui/lineHeight"));
        const QVariant prevLs = settings.value(QStringLiteral("ui/letterSpacing"));
        const QVariant prevEw = settings.value(QStringLiteral("ui/editorWidth"));
        const auto restore = qScopeGuard([&] {
            auto put = [&](const QString &k, const QVariant &v) {
                if (v.isValid()) settings.setValue(k, v);
                else settings.remove(k);
            };
            put(QStringLiteral("ui/fontSize"), prevFs);
            put(QStringLiteral("ui/lineHeight"), prevLh);
            put(QStringLiteral("ui/letterSpacing"), prevLs);
            put(QStringLiteral("ui/editorWidth"), prevEw);
        });

        settings.remove(QStringLiteral("ui/fontSize"));
        settings.remove(QStringLiteral("ui/lineHeight"));
        settings.remove(QStringLiteral("ui/letterSpacing"));
        settings.remove(QStringLiteral("ui/editorWidth"));

        Prefs *p = Prefs::instance();
        QCOMPARE(p->fontSize(), Prefs::kDefaultFontSize);
        QCOMPARE(p->lineHeight(), Prefs::kDefaultLineHeight);
        QCOMPARE(p->letterSpacing(), Prefs::kDefaultLetterSpacing);
        QCOMPARE(p->editorWidth(), Prefs::kDefaultEditorWidth);

        SettingsDialog dlg(nullptr);
        auto *fsSpin = dlg.findChild<QSpinBox *>(QStringLiteral("fontSizeSpin"));
        auto *lhSpin = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("lineHeightSpin"));
        auto *lsSpin = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("letterSpacingSpin"));
        auto *ewSpin = dlg.findChild<QSpinBox *>(QStringLiteral("editorWidthSpin"));
        auto *resetBtn = dlg.findChild<QPushButton *>(QStringLiteral("resetTypographyBtn"));
        QVERIFY(fsSpin && lhSpin && lsSpin && ewSpin && resetBtn);

        fsSpin->setValue(14);
        lhSpin->setValue(1.40);
        lsSpin->setValue(1.2);
        ewSpin->setValue(840);
        QCOMPARE(p->fontSize(), 14);
        QCOMPARE(p->lineHeight(), 1.40);
        QCOMPARE(p->letterSpacing(), 1.2);
        QCOMPARE(p->editorWidth(), 840);

        resetBtn->click();
        QCOMPARE(p->fontSize(), Prefs::kDefaultFontSize);
        QCOMPARE(p->lineHeight(), Prefs::kDefaultLineHeight);
        QCOMPARE(p->letterSpacing(), Prefs::kDefaultLetterSpacing);
        QCOMPARE(p->editorWidth(), Prefs::kDefaultEditorWidth);
        QCOMPARE(fsSpin->value(), Prefs::kDefaultFontSize);
        QCOMPARE(lhSpin->value(), Prefs::kDefaultLineHeight);
        QCOMPARE(lsSpin->value(), Prefs::kDefaultLetterSpacing);
        QCOMPARE(ewSpin->value(), Prefs::kDefaultEditorWidth);

        // Calibrated CSS-em line height: default 15px / 1.65 stays compact (not 175% CJK ballooning).
        MarkdownEditor e;
        e.resize(900, 600);
        e.show();
        e.setMarkdown(QStringLiteral("第一行文字\n第二行文字\n## 二级标题\n第三行文字\n```\ncode1\ncode2\n```"));
        auto *layout = e.document()->documentLayout();
        const qreal bodyStepDefault = layout->blockBoundingRect(e.document()->findBlockByNumber(1)).top() -
                                      layout->blockBoundingRect(e.document()->findBlockByNumber(0)).top();
        QVERIFY2(bodyStepDefault < 31.0, qPrintable(QStringLiteral("body step too sparse: %1").arg(bodyStepDefault)));

        // Adjusting lineHeight and letterSpacing updates block layout and font metrics cleanly.
        e.setTypography(15, 1.30, 0.0);
        const qreal tightLh = e.document()->firstBlock().blockFormat().lineHeight();
        e.setTypography(15, 2.00, 2.0);
        const qreal looseLh = e.document()->firstBlock().blockFormat().lineHeight();
        QVERIFY(looseLh > tightLh);
        QCOMPARE(e.document()->defaultFont().letterSpacingType(), QFont::AbsoluteSpacing);
        QCOMPARE(e.document()->defaultFont().letterSpacing(), 2.0);

        // Undo stack stays intact across typography changes.
        e.moveCursor(QTextCursor::End);
        QTest::keyClick(&e, Qt::Key_Return);
        QTest::keyClicks(&e, QStringLiteral("more"));
        e.setTypography(14, 1.50, 0.4);
        e.undo();
        QVERIFY(!e.markdown().endsWith(QStringLiteral("more")));

        // NotePane propagates typography & column width to both editor and preview.
        NotePane pane;
        pane.resize(1000, 700);
        pane.setTypography(14, 1.50, 0.6, 820);
        QCOMPARE(pane.editor()->fontSize(), 14);
        QCOMPARE(pane.editor()->lineHeight(), 1.50);
        QCOMPARE(pane.editor()->letterSpacing(), 0.6);
        QCOMPARE(pane.editor()->columnWidth(), 820);
        QCOMPARE(pane.preview()->document()->defaultFont().pixelSize(), 14);
        // QFont stores letter spacing in 26.6 fixed point (1/64 px).
        QVERIFY(qAbs(pane.preview()->document()->defaultFont().letterSpacing() - 0.6) < 0.02);
    }

    void nativeRendererInteractionsAndCopy() {
        MarkdownView v;
        v.resize(776, 600);
        RenderOptions opts;
        opts.interactiveTasks = true;
        opts.resourceKind = [](const QString &id) { return id.startsWith(QLatin1String("file")) ? QStringLiteral("file") : QStringLiteral("image"); };
        v.setMarkdown(QStringLiteral(
                          "Text with `code` and ==mark== and [doc](ivy://res/file000001).\n\n"
                          "- [ ] buy milk 📅 2026-12-20 🔁 every week\n"
                          "- [x] done item ✅ 2026-12-10\n"),
                      opts);
        v.show();
        QCoreApplication::processEvents();

        // Plain-text copy strips inline code/mark spacers and keeps chip/card text cleanly.
        v.selectAll();
        v.copy();
        const QString copied = QApplication::clipboard()->text();
        QVERIFY(!copied.contains(QChar::ObjectReplacementCharacter));
        QVERIFY(copied.contains(QStringLiteral("Text with code and mark and 📎 doc.")));
        QVERIFY(copied.contains(QStringLiteral("buy milk")));

        // Image scaling: scales down, never up, and caps at maxHeight.
        QCOMPARE(scaledImageSize(QSize(200, 100), 680, 420), QSize(200, 100));
        QCOMPARE(scaledImageSize(QSize(1360, 400), 680, 420), QSize(680, 200));
        QCOMPARE(scaledImageSize(QSize(600, 1000), 680, 400), QSize(240, 400));

        // Spec §5.8: images are block-level even when mixed with text or other small images.
        {
            MarkdownView iv;
            iv.resize(776, 600);
            QImage small(100, 60, QImage::Format_RGB32);
            small.fill(Qt::darkGreen);
            iv.image = [small](const QString &) { return small; };
            iv.cachedImage = iv.image;
            iv.setMarkdown(QStringLiteral("before ![a](ivy://res/abcdefgh12) ![b](ivy://res/abcdefgh34) after"), opts);
            QCOMPARE(iv.document()->blockCount(), 4);
            QCOMPARE(iv.document()->findBlockByNumber(0).text(), QStringLiteral("before"));
            QCOMPARE(iv.document()->findBlockByNumber(1).blockFormat().topMargin(), 20.0);
            QCOMPARE(iv.document()->findBlockByNumber(2).blockFormat().topMargin(), 20.0);
            QCOMPARE(iv.document()->findBlockByNumber(3).text(), QStringLiteral("after"));
            QCOMPARE(iv.document()->findBlockByNumber(3).blockFormat().topMargin(), 20.0);
        }

        // Clicking an interactive checkbox flips visual state immediately and emits ivy-task:0.
        QSignalSpy anchorSpy(&v, &QTextBrowser::anchorClicked);
        int task0Block = -1;
        for (auto it = v.scene().taskBoxes.constBegin(); it != v.scene().taskBoxes.constEnd(); ++it) {
            if (it->taskIndex == 0) {
                task0Block = it.key();
                break;
            }
        }
        QVERIFY(task0Block >= 0);
        const auto &tb = v.scene().taskBoxes.value(task0Block);
        const QTextBlock b = v.document()->findBlockByNumber(task0Block);
        const QRectF br = v.document()->documentLayout()->blockBoundingRect(b);
        const qreal rootLeft = v.document()->rootFrame()->frameFormat().leftMargin();
        const qreal boxSize = render_tokens::specFor(v.variant()).task.box.px(render_tokens::kProse.base.size);
        const QPoint clickPt(int(rootLeft + tb.x + boxSize / 2.0), int(br.center().y() + 2));
        QTest::mouseClick(v.viewport(), Qt::LeftButton, Qt::NoModifier, clickPt);
        QCOMPARE(anchorSpy.count(), 1);
        QCOMPARE(anchorSpy.at(0).at(0).toUrl().toString(), QStringLiteral("ivy-task:0"));
        QVERIFY(v.scene().taskBoxes.value(task0Block).checked);

        // In-place theme switch updates link/quote/table colors without re-parsing,
        // and in-place font-size switch scales headings while keeping italic styling.
        {
            MarkdownView tv;
            tv.resize(776, 600);
            tv.show();
            tv.setDarkOverride(0);
            tv.setMarkdown(QStringLiteral("# Title *em*\n\n[link](https://ivynote.app)\n\n> quote\n\n| A |\n|---|\n| 1 |\n"), opts);
            QCoreApplication::processEvents();
            const int tvParses = tv.parseCount();
            auto linkColor = [&]() -> QColor {
                QImage buf(tv.viewport()->size(), QImage::Format_ARGB32_Premultiplied);
                tv.viewport()->render(&buf);
                for (QTextBlock tb2 = tv.document()->begin(); tb2.isValid(); tb2 = tb2.next()) {
                    for (auto it = tb2.begin(); !it.atEnd(); ++it) {
                        if (it.fragment().charFormat().anchorHref() == QLatin1String("https://ivynote.app")) {
                            const int pos = it.fragment().position();
                            for (const QTextEdit::ExtraSelection &es : tv.extraSelections()) {
                                if (es.cursor.selectionStart() <= pos && pos < es.cursor.selectionEnd())
                                    return es.format.foreground().color();
                            }
                        }
                    }
                }
                return {};
            };
            QCOMPARE(linkColor(), render_tokens::kLight.ivy.color());
            tv.setDarkOverride(1);
            QCoreApplication::processEvents();
            QCOMPARE(tv.parseCount(), tvParses);
            QCOMPARE(linkColor(), render_tokens::kDark.ivy.color());
            tv.setBaseSize(20);
            QCoreApplication::processEvents();
            QCOMPARE(tv.parseCount(), tvParses);
            QCOMPARE(tv.document()->defaultFont().pixelSize(), 20);
            bool sawItalicHeading = false;
            int headingPx = 0;
            for (auto it = tv.document()->begin().begin(); !it.atEnd(); ++it) {
                if (it.fragment().text() == QLatin1String("em")) {
                    sawItalicHeading = it.fragment().charFormat().fontItalic();
                    headingPx = it.fragment().charFormat().property(QTextFormat::FontPixelSize).toInt();
                }
            }
            QVERIFY(sawItalicHeading);
            QCOMPARE(headingPx, qRound(20.0 * 1.6));

            // Serif headings (h1-h3) and blockquotes resolve token weights for both Latin and CJK.
            tv.setBaseSize(16);
            tv.setMarkdown(QStringLiteral("# 常青笔记\n\n## Second level\n\n### Third level\n\n> A quote. 中文引用\n"), opts);
            QCoreApplication::processEvents();
            QImage shot(tv.viewport()->size(), QImage::Format_ARGB32_Premultiplied);
            tv.viewport()->render(&shot);
            const QTextBlock h1Blk = tv.document()->findBlockByNumber(0);
            const QTextBlock h2Blk = tv.document()->findBlockByNumber(1);
            const QTextBlock h3Blk = tv.document()->findBlockByNumber(2);
            const QTextBlock qBlk = tv.document()->findBlockByNumber(3);
            const QFontInfo h2Info(h2Blk.begin().fragment().charFormat().font().resolve(tv.document()->defaultFont()));
            QVERIFY2(h2Info.weight() >= QFont::DemiBold, qPrintable(QStringLiteral("h2 resolved weight=%1 family=%2 style=%3")
                                                                        .arg(int(h2Info.weight())).arg(h2Info.family(), h2Info.styleName())));
            const QFontInfo h3Info(h3Blk.begin().fragment().charFormat().font().resolve(tv.document()->defaultFont()));
            QVERIFY(h3Info.weight() >= QFont::DemiBold);
            const QFontInfo quoteInfo(qBlk.begin().fragment().charFormat().font().resolve(tv.document()->defaultFont()));
            QCOMPARE(quoteInfo.weight(), QFont::Normal);
            // Also verify actual shaped glyph runs carry SemiBold/Bold on CJK H1 & Latin H2, and Regular on quote.
            auto checkGlyphRuns = [](const QTextBlock &blk, int minWeight, int maxWeight, bool requireBoldFace) {
                const QTextLayout *tl = blk.layout();
                QVERIFY(tl && tl->lineCount() > 0);
                const auto runs = tl->lineAt(0).glyphRuns();
                QVERIFY(!runs.isEmpty());
                for (const QGlyphRun &gr : runs) {
                    const QRawFont rf = gr.rawFont();
                    if (!requireBoldFace && minWeight > QFont::Normal) {
                        bool hasHeavyStyle = false;
                        for (const QString &st : QFontDatabase::styles(rf.familyName())) {
                            if (QFontDatabase::weight(rf.familyName(), st) >= QFont::DemiBold) {
                                hasHeavyStyle = true;
                                break;
                            }
                        }
                        if (!hasHeavyStyle) continue;
                    }
                    const int w = int(rf.weight());
                    QVERIFY2(w >= minWeight && w <= maxWeight,
                             qPrintable(QStringLiteral("block '%1' run family=%2 style=%3 weight=%4")
                                            .arg(blk.text(), rf.familyName(), rf.styleName()).arg(w)));
                }
            };
            checkGlyphRuns(h1Blk, QFont::DemiBold, QFont::Bold, false);
            checkGlyphRuns(h2Blk, QFont::DemiBold, QFont::Bold, true);
            checkGlyphRuns(h3Blk, QFont::DemiBold, QFont::Bold, true);
            checkGlyphRuns(qBlk, QFont::Normal, QFont::Normal, true);
        }

        // Scroll position is preserved across theme switch and text update.
        QStringList many;
        for (int i = 0; i < 120; ++i) many << QStringLiteral("Paragraph line %1 with content.").arg(i);
        v.setMarkdown(many.join(QStringLiteral("\n\n")), opts);
        QCoreApplication::processEvents();
        const int midScroll = v.verticalScrollBar()->maximum() / 2;
        QVERIFY(midScroll > 100);
        v.verticalScrollBar()->setValue(midScroll);
        const int parses = v.parseCount();
        v.setDarkOverride(1);
        QCOMPARE(v.parseCount(), parses);
        QCOMPARE(v.verticalScrollBar()->value(), midScroll);
        v.setBaseSize(18);
        QCOMPARE(v.parseCount(), parses);
        QCOMPARE(v.verticalScrollBar()->value(), midScroll);
    }

    void tenThousandLineNoteBenchmark() {
        // Build a realistic 10,000-line note mixing headings, paragraphs, lists,
        // tasks with due chips, blockquotes, code blocks, and tables.
        QStringList lines;
        lines.reserve(10500);
        for (int sec = 0; sec < 530; ++sec) {
            lines << QStringLiteral("## Section %1").arg(sec);
            lines << QString();
            lines << QStringLiteral("A paragraph in section %1 with **bold**, *italic*, `code_%1`, ==mark== and [link](https://ivynote.app/%1).").arg(sec);
            lines << QString();
            lines << QStringLiteral("- [ ] Task %1a 📅 2026-12-20 🔁 every week").arg(sec);
            lines << QStringLiteral("- [x] Task %1b ✅ 2026-12-10").arg(sec);
            lines << QStringLiteral("- Plain item %1").arg(sec);
            lines << QString();
            lines << QStringLiteral("> Quote line in section %1 with some extra text to wrap nicely.").arg(sec);
            lines << QString();
            lines << QStringLiteral("```js");
            lines << QStringLiteral("const x_%1 = %1;").arg(sec);
            lines << QStringLiteral("console.log(x_%1);").arg(sec);
            lines << QStringLiteral("```");
            lines << QString();
            if (sec % 5 == 0) {
                lines << QStringLiteral("| Col A | Col B | Col C |");
                lines << QStringLiteral("|:---|:---:|---:|");
                lines << QStringLiteral("| Row %1 | `val` | 42 |").arg(sec);
                lines << QString();
            } else {
                lines << QStringLiteral("Extra filler paragraph A for section %1.").arg(sec);
                lines << QString();
                lines << QStringLiteral("Extra filler paragraph B for section %1.").arg(sec);
                lines << QString();
            }
        }
        const QString bigMd = lines.join(u'\n');
        QVERIFY(bigMd.count(u'\n') >= 10000);

        QElapsedTimer t;
        t.start();
        const ast::Doc parsed = ast::parseNote(bigMd);
        const qint64 parseMs = t.elapsed();
        QVERIFY(!parsed.children.isEmpty());

        MarkdownView v;
        v.resize(776, 800);
        v.show();
        RenderOptions opts;
        opts.interactiveTasks = true;

        t.restart();
        v.setMarkdown(bigMd, opts);
        QCoreApplication::processEvents();
        const qint64 openMs = t.elapsed();

        const int parsesAfterOpen = v.parseCount();
        t.restart();
        v.setDarkOverride(1);
        QCoreApplication::processEvents();
        const qint64 themeMs = t.elapsed();
        QCOMPARE(v.parseCount(), parsesAfterOpen);

        t.restart();
        v.setBaseSize(18);
        QCoreApplication::processEvents();
        const qint64 fontMs = t.elapsed();
        QCOMPARE(v.parseCount(), parsesAfterOpen);

        // Warm one initial viewport paint, then measure steady-state wheel scroll (30 frames).
        const int maxScroll = v.verticalScrollBar()->maximum();
        QVERIFY(maxScroll > 1000);
        QImage frameBuf(v.viewport()->size(), QImage::Format_ARGB32_Premultiplied);
        v.viewport()->render(&frameBuf);

        qint64 wheelMaxMs = 0;
        qint64 wheelTotalMs = 0;
        constexpr int kWheelSteps = 30;
        for (int i = 1; i <= kWheelSteps; ++i) {
            const int y = std::min(maxScroll, i * 240);
            t.restart();
            v.verticalScrollBar()->setValue(y);
            v.viewport()->render(&frameBuf);
            const qint64 dt = t.elapsed();
            wheelTotalMs += dt;
            wheelMaxMs = std::max(wheelMaxMs, dt);
        }

        // Also measure 10 full-document jumps across the entire 10k-line document.
        qint64 jumpTotalMs = 0;
        constexpr int kJumps = 10;
        for (int i = 0; i < kJumps; ++i) {
            const int y = int(qint64(maxScroll) * i / (kJumps - 1));
            t.restart();
            v.verticalScrollBar()->setValue(y);
            v.viewport()->render(&frameBuf);
            jumpTotalMs += t.elapsed();
        }

        qInfo("10,000-line benchmark (%lld lines): parse=%lld ms, open=%lld ms, theme-relayout=%lld ms, font-relayout=%lld ms, wheel-scroll-avg=%.2f ms (max=%lld ms), jump-scroll-avg=%.2f ms",
              static_cast<long long>(bigMd.count(u'\n') + 1),
              static_cast<long long>(parseMs),
              static_cast<long long>(openMs),
              static_cast<long long>(themeMs),
              static_cast<long long>(fontMs),
              double(wheelTotalMs) / kWheelSteps,
              static_cast<long long>(wheelMaxMs),
              double(jumpTotalMs) / kJumps);

        QVERIFY2(parseMs < 100, qPrintable(QStringLiteral("parse took %1 ms").arg(parseMs)));
        QVERIFY2(wheelMaxMs < 33, qPrintable(QStringLiteral("max wheel scroll frame took %1 ms").arg(wheelMaxMs)));
    }
};

QTEST_MAIN(UiTest)
#include "test_ui.moc"
