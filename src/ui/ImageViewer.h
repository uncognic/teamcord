#pragma once

#include "model/Types.h"

#include <QPixmap>
#include <QWidget>

class QLabel;
class QToolButton;

namespace tc {

// a picture someone posted: an image attachment, or the big picture of a link preview
struct ViewImage {
    QString url;      // the original, for saving and the browser
    QString proxyUrl; // discord's resizing copy, what's shown
    QString name;
    int width = 0;
    int height = 0;
};

// the pictures of a message in the order they're shown. defined with the chat view, which
// hit tests them in the same order
QList<ViewImage> viewImages(const Message &m);

// a window with one picture at a time: fitted to the window, wheel zooms around the pointer, drag
// pans, double click toggles fit and actual size, left and right go through the message's others
class ImageViewer : public QWidget
{
    Q_OBJECT
public:
    ImageViewer(const QList<ViewImage> &images, int index, QWidget *parent = nullptr);

    void showImage(int index);

protected:
    void paintEvent(QPaintEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    // the picture at the size we show it at most: the screen, never more than the original
    QString shownUrl() const;
    void reload();
    void updateInfo();
    // the picture's rect in the canvas at the current zoom and pan
    QRectF imageRect() const;
    qreal fitZoom() const;
    void setZoom(qreal z, const QPointF &around);
    void save();
    void copy();
    QRect canvas() const;

    QList<ViewImage> images;
    int at = 0;
    QPixmap pm;
    qreal zoom = 1;
    bool fit = true;
    QPointF pan; // offset of the picture's center from the canvas center
    QPoint dragFrom;
    bool dragging = false;
    QWidget *bar;
    QLabel *info;
    QToolButton *prevBtn;
    QToolButton *nextBtn;
};

} // namespace tc
