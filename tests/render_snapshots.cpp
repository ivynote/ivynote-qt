// Offscreen snapshot renderer for spec/render/fixtures/*.md.
// Renders every fixture in light and dark mode at 2x scale with a 680px text
// column inside 40px vertical / 48px horizontal padding (776px total width),
// matching client/spec/render/tools/reference.mjs.
//
// Usage:
//   QT_QPA_PLATFORM=offscreen ./render_snapshots [output-dir]

#include "ui/markdownview.h"

#include <QApplication>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QTextStream>
#include <cmath>

namespace {

// Exact mock picture from client/spec/render/tools/page.ts (480x240 logical,
// rendered at 2x for crisp HiDPI scaling).
QImage makeReferencePicture() {
    QImage img(960, 480, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor(0x9e, 0xc9, 0xb0));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x28, 0x7a, 0x52));
    p.drawEllipse(QPointF(240, 240), 120, 120);
    p.end();
    img.setDevicePixelRatio(2.0);
    return img;
}

} // namespace

int main(int argc, char *argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));

    QApplication app(argc, argv);

    const QDir fixturesDir(QStringLiteral(IVY_SPEC_DIR "/fixtures"));
    if (!fixturesDir.exists()) {
        QTextStream(stderr) << "Missing fixtures directory: " << fixturesDir.path() << "\n";
        return 1;
    }

    const QString outPath = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral(IVY_SPEC_DIR "/qt");
    QDir outDir(outPath);
    if (!outDir.exists() && !outDir.mkpath(QStringLiteral("."))) {
        QTextStream(stderr) << "Failed to create output directory: " << outPath << "\n";
        return 1;
    }

    const QImage pic = makeReferencePicture();
    const QStringList mdFiles = fixturesDir.entryList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
    if (mdFiles.isEmpty()) {
        QTextStream(stderr) << "No fixture .md files found\n";
        return 1;
    }

    constexpr int kColumnWidth = 680;
    constexpr int kPadH = 48;
    constexpr int kPadV = 40;
    constexpr int kTotalWidth = kColumnWidth + 2 * kPadH; // 776px
    constexpr qreal kDpr = 2.0;

    RenderOptions opts;
    opts.resourceKind = [](const QString &id) {
        return id.startsWith(QLatin1String("file")) ? QStringLiteral("file") : QStringLiteral("image");
    };
    opts.resolveTitle = [](const QString &t) {
        return (t == QStringLiteral("附件存储方案") || t == QStringLiteral("Wiki")) ? QStringLiteral("note00001") : QString();
    };
    opts.interactiveTasks = true;
    opts.remoteImages = true;
    opts.showProperties = true;

    MarkdownView view;
    view.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view.setLanguageOverride(1); // zh-CN, matching page.ts
    view.setClockOverride(QDate::currentDate());
    view.setViewportHeightHint(600);
    view.setPadding(kPadH, kPadV);
    view.image = [pic](const QString &) { return pic; };
    view.cachedImage = [pic](const QString &) { return pic; };
    view.imageMeta = [pic](const QString &) { return pic.deviceIndependentSize().toSize(); };

    QTextStream out(stdout);
    for (const QString &file : mdFiles) {
        const QString name = file.chopped(3);
        QFile f(fixturesDir.filePath(file));
        if (!f.open(QIODevice::ReadOnly)) {
            QTextStream(stderr) << "Failed to open " << file << "\n";
            return 1;
        }
        const QString src = QString::fromUtf8(f.readAll());

        for (int dark = 0; dark <= 1; ++dark) {
            view.setDarkOverride(dark);
            view.resize(kTotalWidth, 600);
            view.setMarkdown(src, opts);
            view.document()->setTextWidth(kTotalWidth);
            const int logicalH = std::max(1, int(std::ceil(view.document()->size().height())));
            view.resize(kTotalWidth, logicalH);

            QImage canvas(QSize(int(kTotalWidth * kDpr), int(logicalH * kDpr)), QImage::Format_ARGB32_Premultiplied);
            canvas.setDevicePixelRatio(kDpr);
            canvas.fill(Qt::transparent);
            QPainter painter(&canvas);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::TextAntialiasing, true);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            view.paintDocumentTo(&painter, QRectF(0, 0, kTotalWidth, logicalH), kDpr);
            painter.end();

            const QString outFile = outDir.filePath(QStringLiteral("%1.%2.png").arg(name, dark ? QStringLiteral("dark") : QStringLiteral("light")));
            if (!canvas.save(outFile, "PNG")) {
                QTextStream(stderr) << "Failed to save " << outFile << "\n";
                return 1;
            }
            out << name << "." << (dark ? "dark" : "light") << ".png  " << logicalH << "px\n";
        }
    }
    return 0;
}
