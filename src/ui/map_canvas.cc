#include "stdafx.h"

#include "src/ui/map_canvas.h"

#include <QtGui/QColor>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QGraphicsPixmapItem>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QSizePolicy>

MapCanvas::MapCanvas(QWidget* parent)
    : QGraphicsView(parent),
    scene_(new QGraphicsScene(this)) {
    setScene(scene_);

    setAlignment(Qt::AlignCenter);
    setBackgroundBrush(QColor(245, 245, 245));
    setFrameShape(QFrame::StyledPanel);

    setMinimumSize(560, 400);
    setSizePolicy(
        QSizePolicy::Expanding,
        QSizePolicy::Expanding);

    setRenderHint(QPainter::SmoothPixmapTransform, true);

    // 固定关闭滚动条，避免 resizeEvent 中调用 fitInView
    // 时因滚动条出现/消失而递归触发尺寸变化。
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    setTransformationAnchor(QGraphicsView::AnchorViewCenter);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
}

bool MapCanvas::SetRasterPreview(
    const QImage& image,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    // 必须先校验新图，不能提前清除旧图。
    if (image.isNull()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("B 返回的预览图像为空。");
        }
        return false;
    }

    // 先在局部变量中完成转换。
    // 转换失败时 raster_item_ 仍然保持原来的 pixmap。
    const QPixmap candidate_pixmap =
        QPixmap::fromImage(image);

    if (candidate_pixmap.isNull()) {
        if (error_message != nullptr) {
            *error_message =
                QStringLiteral("无法将预览 QImage 转换为 QPixmap。");
        }
        return false;
    }

    if (raster_item_ == nullptr) {
        // 第一次加载时只创建一个图元。
        raster_item_ = scene_->addPixmap(candidate_pixmap);
        raster_item_->setTransformationMode(
            Qt::SmoothTransformation);
    }
    else {
        // 后续加载只替换原图元内容，不向场景继续 addPixmap。
        raster_item_->setPixmap(candidate_pixmap);
    }

    scene_->setSceneRect(raster_item_->boundingRect());
    FitRasterPreview();
    return true;
}

void MapCanvas::ZoomIn() {
    if (!HasRasterPreview()) {
        return;
    }

    scale(kZoomFactor, kZoomFactor);
}

void MapCanvas::ZoomOut() {
    if (!HasRasterPreview()) {
        return;
    }

    scale(1.0 / kZoomFactor, 1.0 / kZoomFactor);
}

bool MapCanvas::HasRasterPreview() const {
    return raster_item_ != nullptr &&
        !raster_item_->pixmap().isNull();
}

void MapCanvas::resizeEvent(QResizeEvent* event) {
    QGraphicsView::resizeEvent(event);
    FitRasterPreview();
}

void MapCanvas::FitRasterPreview() {
    if (!HasRasterPreview()) {
        return;
    }

    if (viewport()->width() <= 0 ||
        viewport()->height() <= 0) {
        return;
    }

    resetTransform();
    fitInView(raster_item_, Qt::KeepAspectRatio);
}