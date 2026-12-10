#include "ui/imageviewer.h"

#include "core/i18n.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include "ui/remoteimages.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QUrl>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QResizeEvent>
#include <QWheelEvent>
#include <cmath>

namespace {

constexpr qreal kMinZoom = 0.02;
constexpr qreal kMaxZoom = 16.0;
constexpr int kMargin = 72; // around a fitted picture, room for the bar included

QToolButton *barButton(QWidget *parent, const QString &icon, const QString &text, const QString &tip) {
    auto *b = new QToolButton(parent);
    if (!icon.isEmpty()) {
        b->setIcon(icons::icon(icon, QColor(255, 255, 255, 230)));
        b->setIconSize(QSize(18, 18));
    } else {
        b->setText(text);
    }
    b->setToolTip(tip);
    b->setCursor(Qt::PointingHandCursor);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setStyleSheet(QStringLiteral("QToolButton{color:rgba(255,255,255,230);background:transparent;border:0;border-radius:8px;"
                                    "padding:5px 8px;font-size:13px;}"
                                    "QToolButton:hover{background:rgba(255,255,255,40);}"
                                    "QToolButton:pressed{background:rgba(255,255,255,64);}"));
    return b;
}

} // namespace

QString imageview::keyForSource(const QString &src) {
    if (RemoteImages::isRemote(src)) return src;
    const QUrl url(src);
    if (url.scheme() == QLatin1String("ivy") && url.host() == QLatin1String("res")) return url.path().mid(1);
    return {};
}

bool imageview::imageAt(QTextDocument *doc, const QPointF &point, QString *key, QRectF *rect) {
    if (!doc) return false;
    QAbstractTextDocumentLayout *layout = doc->documentLayout();
    const int hit = layout->hitTest(point, Qt::FuzzyHit);
    if (hit < 0) return false;
    const QTextBlock block = doc->findBlock(hit);
    const QTextLayout *tl = block.layout();
    if (!block.isValid() || !tl) return false;
    const QRectF br = layout->blockBoundingRect(block);
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment frag = it.fragment();
        if (!frag.charFormat().isImageFormat()) continue;
        const QTextImageFormat img = frag.charFormat().toImageFormat();
        const QString k = keyForSource(img.name());
        if (k.isEmpty()) continue;
        QSizeF size(img.width(), img.height());
        if (size.width() <= 0 || size.height() <= 0) {
            const QVariant res = doc->resource(QTextDocument::ImageResource, QUrl(img.name()));
            QSizeF natural;
            if (res.canConvert<QImage>()) {
                const QImage i = res.value<QImage>();
                natural = QSizeF(i.size()) / std::max<qreal>(1.0, i.devicePixelRatio());
            } else if (res.canConvert<QPixmap>()) {
                const QPixmap pm = res.value<QPixmap>();
                natural = QSizeF(pm.size()) / std::max<qreal>(1.0, pm.devicePixelRatio());
            }
            if (natural.isEmpty()) continue;
            // One given side scales the other.
            if (size.width() > 0) size = QSizeF(size.width(), natural.height() * size.width() / natural.width());
            else if (size.height() > 0) size = QSizeF(natural.width() * size.height() / natural.height(), size.height());
            else size = natural;
        }
        // Each image is one character of its fragment, sitting on the baseline.
        for (int pos = frag.position(); pos < frag.position() + frag.length(); ++pos) {
            const QTextLine line = tl->lineForTextPosition(pos - block.position());
            if (!line.isValid()) continue;
            const qreal x = line.cursorToX(pos - block.position());
            const QRectF r(br.left() + x, br.top() + line.y() + line.ascent() - size.height(), size.width(), size.height());
            if (r.contains(point)) {
                if (key) *key = k;
                if (rect) *rect = r;
                return true;
            }
        }
    }
    return false;
}

ImageViewer *ImageViewer::open(QWidget *anchor, const QImage &image, const QString &caption) {
    QWidget *window = anchor ? anchor->window() : nullptr;
    if (!window) return nullptr;
    auto *v = new ImageViewer(window);
    v->m_caption->setText(caption);
    v->m_caption->setVisible(!caption.isEmpty());
    v->setImage(image);
    v->show();
    v->raise();
    v->setFocus(Qt::OtherFocusReason);
    rise(v, 140);
    return v;
}

ImageViewer::ImageViewer(QWidget *window) : QWidget(window) {
    setObjectName(QStringLiteral("imageViewer"));
    setAttribute(Qt::WA_DeleteOnClose);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setCursor(Qt::OpenHandCursor);
    setGeometry(window->rect());
    window->installEventFilter(this);

    m_bar = new QWidget(this);
    m_bar->setObjectName(QStringLiteral("imageViewerBar"));
    m_bar->setAttribute(Qt::WA_StyledBackground);
    m_bar->setStyleSheet(QStringLiteral("#imageViewerBar{background:rgba(24,24,24,200);border-radius:12px;}"
                                        "QLabel{color:rgba(255,255,255,230);font-size:13px;}"));
    m_bar->setCursor(Qt::ArrowCursor);
    auto *row = new QHBoxLayout(m_bar);
    row->setContentsMargins(6, 4, 6, 4);
    row->setSpacing(2);
    auto *out = barButton(m_bar, QStringLiteral("zoom-out"), {}, T("缩小") + QStringLiteral(" (-)"));
    out->setObjectName(QStringLiteral("imageViewerZoomOut"));
    m_percent = new QLabel(m_bar);
    m_percent->setObjectName(QStringLiteral("imageViewerPercent"));
    m_percent->setAlignment(Qt::AlignCenter);
    m_percent->setMinimumWidth(52);
    auto *in = barButton(m_bar, QStringLiteral("zoom-in"), {}, T("放大") + QStringLiteral(" (+)"));
    in->setObjectName(QStringLiteral("imageViewerZoomIn"));
    auto *fitButton = barButton(m_bar, {}, T("适应窗口"), T("适应窗口") + QStringLiteral(" (0)"));
    fitButton->setObjectName(QStringLiteral("imageViewerFit"));
    auto *actual = barButton(m_bar, {}, QStringLiteral("1:1"), T("原始大小") + QStringLiteral(" (1)"));
    actual->setObjectName(QStringLiteral("imageViewerActual"));
    auto *closeButton = barButton(m_bar, QStringLiteral("x"), {}, T("关闭") + QStringLiteral(" (Esc)"));
    closeButton->setObjectName(QStringLiteral("imageViewerClose"));
    row->addWidget(out);
    row->addWidget(m_percent);
    row->addWidget(in);
    row->addSpacing(6);
    row->addWidget(fitButton);
    row->addWidget(actual);
    row->addSpacing(6);
    row->addWidget(closeButton);
    connect(out, &QToolButton::clicked, this, [this] { zoomBy(1 / 1.25, middle()); });
    connect(in, &QToolButton::clicked, this, [this] { zoomBy(1.25, middle()); });
    connect(fitButton, &QToolButton::clicked, this, &ImageViewer::fit);
    connect(actual, &QToolButton::clicked, this, &ImageViewer::actualSize);
    connect(closeButton, &QToolButton::clicked, this, &ImageViewer::close);

    m_caption = new QLabel(this);
    m_caption->setStyleSheet(QStringLiteral("color:rgba(255,255,255,190);font-size:13px;"));
    m_caption->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_caption->hide();
}

void ImageViewer::setImage(const QImage &image) {
    if (image.isNull()) return;
    if (!m_image.isNull() && !m_natural.isEmpty() && image.size() != m_natural) {
        // The same picture at another resolution: keep what is on screen.
        const qreal s = qreal(image.width()) / m_natural.width();
        m_center *= s;
        m_zoom /= s;
    } else if (m_image.isNull()) {
        m_center = QPointF(image.width() / 2.0, image.height() / 2.0);
    }
    m_image = image;
    m_natural = image.size();
    if (m_fit) fit();
    else {
        clampPan();
        updateBar();
        update();
    }
}

qreal ImageViewer::fitZoom() const {
    if (m_natural.isEmpty()) return 1.0;
    const qreal w = std::max(1, width() - 2 * kMargin);
    const qreal h = std::max(1, height() - 2 * kMargin);
    // Fitted, a small picture keeps its own size.
    return std::min({1.0, w / m_natural.width(), h / m_natural.height()});
}

QRectF ImageViewer::imageRect() const {
    const QPointF topLeft = middle() - m_center * m_zoom;
    return QRectF(topLeft, QSizeF(m_natural) * m_zoom);
}

void ImageViewer::fit() {
    m_fit = true;
    m_zoom = fitZoom();
    m_center = QPointF(m_natural.width() / 2.0, m_natural.height() / 2.0);
    updateBar();
    update();
}

void ImageViewer::actualSize() {
    zoomTo(1.0, middle());
}

void ImageViewer::zoomBy(qreal factor, const QPointF &around) { zoomTo(m_zoom * factor, around); }

void ImageViewer::zoomTo(qreal zoom, const QPointF &around) {
    if (m_natural.isEmpty()) return;
    zoom = std::clamp(zoom, std::min(kMinZoom, fitZoom()), kMaxZoom);
    // The point under `around` stays under it.
    const QRectF r = imageRect();
    const QPointF at = (around - r.topLeft()) / m_zoom;
    m_zoom = zoom;
    m_center = at - (around - middle()) / m_zoom;
    m_fit = false;
    clampPan();
    updateBar();
    update();
}

void ImageViewer::clampPan() {
    // A picture smaller than the view stays centered; a larger one cannot be
    // dragged past its edges.
    const qreal viewW = width() / m_zoom, viewH = height() / m_zoom;
    auto clamp = [](qreal c, qreal view, qreal size) {
        if (size <= view) return size / 2.0;
        return std::clamp(c, view / 2.0, size - view / 2.0);
    };
    m_center.setX(clamp(m_center.x(), viewW, m_natural.width()));
    m_center.setY(clamp(m_center.y(), viewH, m_natural.height()));
}

void ImageViewer::updateBar() {
    m_percent->setText(QStringLiteral("%1%").arg(qRound(m_zoom * 100)));
    m_bar->adjustSize();
    m_bar->move((width() - m_bar->width()) / 2, height() - m_bar->height() - 20);
    m_bar->raise();
    if (!m_caption->isHidden()) {
        m_caption->adjustSize();
        m_caption->setFixedWidth(std::min(m_caption->sizeHint().width(), width() - 48));
        m_caption->move((width() - m_caption->width()) / 2, 16);
    }
}

void ImageViewer::close() {
    window()->removeEventFilter(this);
    QWidget::close(); // deletes it (WA_DeleteOnClose)
}

void ImageViewer::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), QColor(10, 10, 10, 224));
    if (m_image.isNull()) return;
    const QRectF r = imageRect();
    // Smooth while reducing or mildly enlarging; crisp pixels up close.
    p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom * m_natural.width() / m_image.width() < 4.0);
    p.drawImage(r, m_image);
}

void ImageViewer::resizeEvent(QResizeEvent *) {
    if (m_fit) fit();
    else {
        clampPan();
        updateBar();
    }
}

void ImageViewer::wheelEvent(QWheelEvent *e) {
    const QPoint delta = e->angleDelta();
    if (delta.y() == 0) return;
    zoomBy(std::pow(1.0015, delta.y()), e->position());
    e->accept();
}

void ImageViewer::mousePressEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton) return;
    m_dragging = true;
    m_moved = false;
    m_press = e->pos();
    m_pressCenter = m_center;
    setCursor(Qt::ClosedHandCursor);
}

void ImageViewer::mouseMoveEvent(QMouseEvent *e) {
    if (!m_dragging) return;
    const QPoint d = e->pos() - m_press;
    if (d.manhattanLength() > 3) m_moved = true;
    if (!m_moved) return;
    m_center = m_pressCenter - QPointF(d) / m_zoom;
    m_fit = false;
    clampPan();
    update();
}

void ImageViewer::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton || !m_dragging) return;
    m_dragging = false;
    setCursor(Qt::OpenHandCursor);
    // A click beside the picture closes the viewer.
    if (!m_moved && !imageRect().contains(e->position())) close();
}

void ImageViewer::mouseDoubleClickEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton) return;
    if (!imageRect().contains(e->position())) return;
    // Fitted → a closer look where clicked; otherwise back to fit.
    if (m_fit) zoomTo(fitZoom() < 1.0 ? 1.0 : 2.0, e->position());
    else fit();
}

void ImageViewer::keyPressEvent(QKeyEvent *e) {
    switch (e->key()) {
    case Qt::Key_Escape: close(); return;
    case Qt::Key_Plus:
    case Qt::Key_Equal: zoomBy(1.25, middle()); return;
    case Qt::Key_Minus: zoomBy(1 / 1.25, middle()); return;
    case Qt::Key_0: fit(); return;
    case Qt::Key_1: actualSize(); return;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const qreal step = 60 / m_zoom;
        m_center += QPointF(e->key() == Qt::Key_Left ? -step : e->key() == Qt::Key_Right ? step : 0,
                            e->key() == Qt::Key_Up ? -step : e->key() == Qt::Key_Down ? step : 0);
        m_fit = false;
        clampPan();
        update();
        return;
    }
    default: break;
    }
    // The viewer is modal for the keyboard: nothing reaches the note.
    e->accept();
}

bool ImageViewer::eventFilter(QObject *watched, QEvent *e) {
    if (watched == window() && e->type() == QEvent::Resize) setGeometry(window()->rect());
    return QWidget::eventFilter(watched, e);
}

ImageZoomButton::ImageZoomButton(QWidget *viewport) : QToolButton(viewport) {
    setObjectName(QStringLiteral("imageZoomButton"));
    setFixedSize(30, 30);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setToolTip(T("放大查看"));
    hide();
    connect(this, &QToolButton::clicked, this, [this] {
        if (!m_id.isEmpty()) emit zoomRequested(m_id);
    });
}

void ImageZoomButton::showFor(const QString &id, const QRect &imageRect) {
    // Too small a picture has no room for it (and little to gain).
    if (id.isEmpty() || imageRect.width() < 64 || imageRect.height() < 48) {
        m_id.clear();
        hide();
        return;
    }
    m_id = id;
    move(imageRect.right() - width() - 8, imageRect.top() + 8);
    if (!isVisible()) show();
    raise();
}

void ImageZoomButton::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(20, 20, 20, m_hover ? 200 : 140));
    p.drawRoundedRect(QRectF(rect()), 8, 8);
    const QPixmap pm = icons::pixmap(QStringLiteral("maximize"), QColor(255, 255, 255, 235), 16, devicePixelRatioF());
    p.drawPixmap(QPointF((width() - 16) / 2.0, (height() - 16) / 2.0), pm);
}

void ImageZoomButton::enterEvent(QEnterEvent *e) {
    m_hover = true;
    update();
    QToolButton::enterEvent(e);
}

void ImageZoomButton::leaveEvent(QEvent *e) {
    m_hover = false;
    update();
    QToolButton::leaveEvent(e);
}
