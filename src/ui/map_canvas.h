#ifndef SRC_UI_MAP_CANVAS_H_
#define SRC_UI_MAP_CANVAS_H_

#include <QtCore/QString>
#include <QtGui/QImage>
#include <QtWidgets/QGraphicsView>

QT_BEGIN_NAMESPACE
class QGraphicsPixmapItem;
class QGraphicsScene;
class QResizeEvent;
QT_END_NAMESPACE

class MapCanvas : public QGraphicsView {
public:
    explicit MapCanvas(QWidget* parent = nullptr);

    // 接收 B 已经生成好的预览图。
    // image 无效时返回 false，而且不能改变当前有效预览。
    bool SetRasterPreview(
        const QImage& image,
        QString* error_message = nullptr);

    void ZoomIn();
    void ZoomOut();

    bool HasRasterPreview() const;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void FitRasterPreview();

    static constexpr qreal kZoomFactor = 1.25;

    QGraphicsScene* scene_ = nullptr;
    QGraphicsPixmapItem* raster_item_ = nullptr;
};

#endif  // SRC_UI_MAP_CANVAS_H_