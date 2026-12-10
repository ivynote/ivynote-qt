// A full-window image viewer: the picture on a dim backdrop, zoomed with
// the wheel (around the pointer), panned by dragging, fitted or shown at its
// pixel size. Opened from the zoom button that appears over an image in
// the editor and the preview (ImageZoomButton).
#pragma once

#include <QImage>
#include <QPointF>
#include <QToolButton>
#include <QWidget>

class QLabel;
class QTextDocument;

namespace imageview {
// The attachment id ("ivy://res/<id>") or remote URL an <img> source names;
// empty for anything else (checkbox glyphs and the like).
QString keyForSource(const QString &src);
// The image drawn at `point` (document coordinates) and its rectangle.
bool imageAt(QTextDocument *doc, const QPointF &point, QString *key, QRectF *rect);
} // namespace imageview

class ImageViewer : public QWidget {
    Q_OBJECT
public:
    // Covers `anchor`'s window and takes the keyboard until closed.
    static ImageViewer *open(QWidget *anchor, const QImage &image, const QString &caption = {});
    // A sharper copy of the same picture (the original file once it is
    // read): the view keeps what it shows.
    void setImage(const QImage &image);
    QImage image() const { return m_image; }

    qreal zoom() const { return m_zoom; }
    bool fitted() const { return m_fit; }
    void zoomBy(qreal factor, const QPointF &around);
    void zoomTo(qreal zoom, const QPointF &around);
    void fit();
    void actualSize();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    explicit ImageViewer(QWidget *window);
    qreal fitZoom() const;
    QPointF middle() const { return {width() / 2.0, height() / 2.0}; }
    QRectF imageRect() const;
    void clampPan();
    void updateBar();
    void close();

    QImage m_image;
    QSize m_natural;    // the picture's own size, whatever copy is shown
    qreal m_zoom = 1.0; // screen pixels per natural pixel
    bool m_fit = true;  // follows the window while true
    QPointF m_center;   // natural-pixel point at the middle of the view
    QPoint m_press;
    QPointF m_pressCenter;
    bool m_dragging = false;
    bool m_moved = false;
    QWidget *m_bar = nullptr;
    QLabel *m_percent = nullptr;
    QLabel *m_caption = nullptr;
};

// The small round button laid over the image under the pointer.
class ImageZoomButton : public QToolButton {
    Q_OBJECT
public:
    explicit ImageZoomButton(QWidget *viewport);
    // Shows the button at the top-right corner of `imageRect` (viewport
    // coordinates) for `id`, or hides it for an empty id.
    void showFor(const QString &id, const QRect &imageRect);
    QString imageId() const { return m_id; }

signals:
    void zoomRequested(const QString &id);

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    QString m_id;
    bool m_hover = false;
};
