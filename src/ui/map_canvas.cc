#include "stdafx.h"

#include "src/ui/map_canvas.h"

#include <cmath>

#include <QtGui/QBrush>
#include <QtGui/QColor>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QPixmap>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QGraphicsItem>
#include <QtWidgets/QGraphicsItemGroup>
#include <QtWidgets/QGraphicsPathItem>
#include <QtWidgets/QGraphicsPixmapItem>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QSizePolicy>

namespace {

    void SetErrorMessage(
        QString* error_message,
        const QString& message) {
        if (error_message != nullptr) {
            *error_message = message;
        }
    }

}  // namespace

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

    setRenderHint(QPainter::Antialiasing, true);
    setRenderHint(QPainter::SmoothPixmapTransform, true);

    // 避免 fitInView 引起滚动条显示状态反复变化。
    // 平移仍然由 QGraphicsView 内部滚动位置完成。
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    setTransformationAnchor(
        QGraphicsView::AnchorViewCenter);
    setResizeAnchor(
        QGraphicsView::AnchorViewCenter);

    setDragMode(QGraphicsView::NoDrag);
    setViewportUpdateMode(
        QGraphicsView::BoundingRectViewportUpdate);

    // 三个图层只在构造函数中创建一次。
    raster_item_ = scene_->addPixmap(QPixmap());
    raster_item_->setZValue(kRasterZValue);
    raster_item_->setTransformationMode(
        Qt::SmoothTransformation);
    raster_item_->setAcceptedMouseButtons(Qt::NoButton);
    raster_item_->setVisible(false);

    study_area_item_ =
        scene_->addPath(QPainterPath());
    study_area_item_->setZValue(kStudyAreaZValue);
    study_area_item_->setAcceptedMouseButtons(Qt::NoButton);
    study_area_item_->setVisible(false);

    QPen study_area_pen(QColor(220, 90, 20));
    study_area_pen.setWidthF(2.0);

    // 屏幕像素宽度保持不变，放大缩小时边界仍然清楚。
    study_area_pen.setCosmetic(true);

    study_area_item_->setPen(study_area_pen);

    // Alpha=70，半透明填充。
    study_area_item_->setBrush(
        QBrush(QColor(255, 170, 40, 70)));

    sample_points_item_ =
        new QGraphicsItemGroup();
    scene_->addItem(sample_points_item_);
    sample_points_item_->setZValue(
        kSamplePointsZValue);
    sample_points_item_->setVisible(
        sample_points_visible_);
}

bool MapCanvas::SetRasterLayer(
    const sampling::RasterDisplayData& data,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    // 所有校验和临时对象创建完成后，才能修改正式图层。
    if (data.preview.isNull()) {
        SetErrorMessage(
            error_message,
            QStringLiteral("B 返回的分类图预览为空。"));
        return false;
    }

    if (!IsExtentValid(data.extent)) {
        SetErrorMessage(
            error_message,
            QStringLiteral("B 返回的分类图数值范围无效。"));
        return false;
    }

    if (!data.image_to_map_transform.isInvertible()) {
        SetErrorMessage(
            error_message,
            QStringLiteral(
                "B 返回的像素到地图坐标变换不可逆。"));
        return false;
    }

    const QPixmap candidate_pixmap =
        QPixmap::fromImage(data.preview);

    if (candidate_pixmap.isNull()) {
        SetErrorMessage(
            error_message,
            QStringLiteral(
                "无法将分类图预览从 QImage 转换为 QPixmap。"));
        return false;
    }

    const QTransform candidate_transform =
        ToSceneTransform(
            data.image_to_map_transform);

    // 到这里才开始修改原有效图层。
    raster_item_->setPixmap(candidate_pixmap);
    raster_item_->setTransform(candidate_transform);
    raster_item_->setVisible(raster_visible_);

    raster_extent_ = ToSceneRect(data.extent);

    UpdateSceneRect();
    FitToVisibleLayers();
    scene_->update();

    return true;
}

bool MapCanvas::SetStudyAreaLayer(
    const sampling::StudyAreaDisplayData& data,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    if (!IsExtentValid(data.extent)) {
        SetErrorMessage(
            error_message,
            QStringLiteral("B 返回的研究区数值范围无效。"));
        return false;
    }

    if (data.polygons.isEmpty()) {
        SetErrorMessage(
            error_message,
            QStringLiteral("B 返回的研究区几何为空。"));
        return false;
    }

    // 先构建候选路径，失败时不动旧图层。
    QPainterPath candidate_path;
    candidate_path.setFillRule(Qt::OddEvenFill);

    for (const sampling::MapPolygon& polygon :
        data.polygons) {
        if (!AppendRingToPath(
            polygon.exterior_ring,
            &candidate_path)) {
            SetErrorMessage(
                error_message,
                QStringLiteral(
                    "研究区存在无效外环，外环至少需要三个有效点。"));
            return false;
        }

        for (const sampling::MapRing& interior_ring :
            polygon.interior_rings) {
            if (!AppendRingToPath(
                interior_ring,
                &candidate_path)) {
                SetErrorMessage(
                    error_message,
                    QStringLiteral(
                        "研究区存在无效内环，内环至少需要三个有效点。"));
                return false;
            }
        }
    }

    if (candidate_path.isEmpty()) {
        SetErrorMessage(
            error_message,
            QStringLiteral(
                "无法从 B 返回的研究区数据构建绘制路径。"));
        return false;
    }

    // 到这里才替换旧研究区。
    study_area_item_->setPath(candidate_path);
    study_area_item_->setVisible(
        study_area_visible_);

    study_area_extent_ = ToSceneRect(data.extent);

    UpdateSceneRect();
    FitToVisibleLayers();
    scene_->update();

    return true;
}

void MapCanvas::SetLayerVisible(
    MapLayerType layer_type,
    bool visible) {
    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        raster_visible_ = visible;
        break;

    case MapLayerType::kStudyArea:
        study_area_visible_ = visible;
        break;

    case MapLayerType::kSamplePoints:
        sample_points_visible_ = visible;
        break;
    }

    QGraphicsItem* item =
        ItemForLayer(layer_type);

    if (item != nullptr) {
        item->setVisible(visible);
    }

    if (fit_mode_ == FitMode::kVisibleLayers) {
        ApplyCurrentFitMode();
    }

    scene_->update();
}

void MapCanvas::SetActiveLayer(
    MapLayerType layer_type) {
    active_layer_ = layer_type;
}

MapLayerType MapCanvas::active_layer() const {
    return active_layer_;
}

void MapCanvas::SetPanEnabled(bool enabled) {
    setDragMode(
        enabled
        ? QGraphicsView::ScrollHandDrag
        : QGraphicsView::NoDrag);

    // 用户准备进行手动平移后，窗口 resize 时不能自动 fit。
    if (enabled) {
        fit_mode_ = FitMode::kNone;
    }
}

void MapCanvas::ZoomIn() {
    ApplyZoom(kZoomFactor);
}

void MapCanvas::ZoomOut() {
    ApplyZoom(1.0 / kZoomFactor);
}

void MapCanvas::FitToLayer(
    MapLayerType layer_type) {
    if (!HasLayer(layer_type)) {
        return;
    }

    const QRectF layer_extent =
        ExtentForLayer(layer_type);

    if (!layer_extent.isValid() ||
        layer_extent.isEmpty()) {
        return;
    }

    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        fit_mode_ = FitMode::kClassificationMap;
        break;

    case MapLayerType::kStudyArea:
        fit_mode_ = FitMode::kStudyArea;
        break;

    case MapLayerType::kSamplePoints:
        fit_mode_ = FitMode::kSamplePoints;
        break;
    }

    FitToRect(layer_extent);
}

void MapCanvas::FitToVisibleLayers() {
    const QRectF visible_extent =
        VisibleLayersExtent();

    if (!visible_extent.isValid() ||
        visible_extent.isEmpty()) {
        return;
    }

    fit_mode_ = FitMode::kVisibleLayers;
    FitToRect(visible_extent);
}

bool MapCanvas::HasLayer(
    MapLayerType layer_type) const {
    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        return raster_item_ != nullptr &&
            !raster_item_->pixmap().isNull() &&
            raster_extent_.isValid() &&
            !raster_extent_.isEmpty();

    case MapLayerType::kStudyArea:
        return study_area_item_ != nullptr &&
            !study_area_item_->path().isEmpty() &&
            study_area_extent_.isValid() &&
            !study_area_extent_.isEmpty();

    case MapLayerType::kSamplePoints:
        return sample_points_item_ != nullptr &&
            !sample_points_item_->childItems().isEmpty();
    }

    return false;
}

void MapCanvas::resizeEvent(QResizeEvent* event) {
    QGraphicsView::resizeEvent(event);

    // 只有处于自动适应模式时才重新 fit。
    // 用户手动缩放或平移后，fit_mode_ 为 kNone。
    if (fit_mode_ != FitMode::kNone) {
        ApplyCurrentFitMode();
    }
}

bool MapCanvas::IsExtentValid(
    const sampling::MapExtent& extent) {
    return
        std::isfinite(extent.min_x) &&
        std::isfinite(extent.min_y) &&
        std::isfinite(extent.max_x) &&
        std::isfinite(extent.max_y) &&
        extent.min_x < extent.max_x &&
        extent.min_y < extent.max_y;
}

QPointF MapCanvas::ToScenePoint(
    const QPointF& map_point) {
    // 地图 Y 轴向上，QGraphicsScene Y 轴向下。
    return QPointF(
        map_point.x(),
        -map_point.y());
}

QRectF MapCanvas::ToSceneRect(
    const sampling::MapExtent& extent) {
    return QRectF(
        extent.min_x,
        -extent.max_y,
        extent.max_x - extent.min_x,
        extent.max_y - extent.min_y);
}

QTransform MapCanvas::ToSceneTransform(
    const QTransform& image_to_map_transform) {
    // image_to_map:
    // map_x = m11*x + m21*y + dx
    // map_y = m12*x + m22*y + dy
    //
    // scene_y = -map_y
    return QTransform(
        image_to_map_transform.m11(),
        -image_to_map_transform.m12(),
        image_to_map_transform.m21(),
        -image_to_map_transform.m22(),
        image_to_map_transform.dx(),
        -image_to_map_transform.dy());
}

bool MapCanvas::AppendRingToPath(
    const sampling::MapRing& ring,
    QPainterPath* path) {
    if (path == nullptr ||
        ring.points.size() < 3) {
        return false;
    }

    for (const QPointF& point : ring.points) {
        if (!std::isfinite(point.x()) ||
            !std::isfinite(point.y())) {
            return false;
        }
    }

    path->moveTo(
        ToScenePoint(ring.points.first()));

    for (int i = 1;
        i < ring.points.size();
        ++i) {
        path->lineTo(
            ToScenePoint(ring.points.at(i)));
    }

    path->closeSubpath();
    return true;
}

QGraphicsItem* MapCanvas::ItemForLayer(
    MapLayerType layer_type) const {
    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        return raster_item_;

    case MapLayerType::kStudyArea:
        return study_area_item_;

    case MapLayerType::kSamplePoints:
        return sample_points_item_;
    }

    return nullptr;
}

bool MapCanvas::LayerVisible(
    MapLayerType layer_type) const {
    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        return raster_visible_;

    case MapLayerType::kStudyArea:
        return study_area_visible_;

    case MapLayerType::kSamplePoints:
        return sample_points_visible_;
    }

    return false;
}

QRectF MapCanvas::LoadedLayersExtent() const {
    QRectF combined_extent;
    bool has_extent = false;

    const auto add_extent =
        [&combined_extent, &has_extent](
            const QRectF& extent) {
                if (!extent.isValid() ||
                    extent.isEmpty()) {
                    return;
                }

                if (!has_extent) {
                    combined_extent = extent;
                    has_extent = true;
                    return;
                }

                combined_extent =
                    combined_extent.united(extent);
        };

    if (HasLayer(
        MapLayerType::kClassificationMap)) {
        add_extent(raster_extent_);
    }

    if (HasLayer(MapLayerType::kStudyArea)) {
        add_extent(study_area_extent_);
    }

    if (HasLayer(MapLayerType::kSamplePoints)) {
        add_extent(
            sample_points_item_->sceneBoundingRect());
    }

    return combined_extent;
}

QRectF MapCanvas::VisibleLayersExtent() const {
    QRectF combined_extent;
    bool has_extent = false;

    const auto add_extent =
        [&combined_extent, &has_extent](
            const QRectF& extent) {
                if (!extent.isValid() ||
                    extent.isEmpty()) {
                    return;
                }

                if (!has_extent) {
                    combined_extent = extent;
                    has_extent = true;
                    return;
                }

                combined_extent =
                    combined_extent.united(extent);
        };

    if (LayerVisible(
        MapLayerType::kClassificationMap) &&
        HasLayer(
            MapLayerType::kClassificationMap)) {
        add_extent(raster_extent_);
    }

    if (LayerVisible(MapLayerType::kStudyArea) &&
        HasLayer(MapLayerType::kStudyArea)) {
        add_extent(study_area_extent_);
    }

    if (LayerVisible(
        MapLayerType::kSamplePoints) &&
        HasLayer(MapLayerType::kSamplePoints)) {
        add_extent(
            sample_points_item_->sceneBoundingRect());
    }

    return combined_extent;
}

QRectF MapCanvas::ExtentForLayer(
    MapLayerType layer_type) const {
    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        return raster_extent_;

    case MapLayerType::kStudyArea:
        return study_area_extent_;

    case MapLayerType::kSamplePoints:
        if (sample_points_item_ != nullptr) {
            return sample_points_item_->
                sceneBoundingRect();
        }
        break;
    }

    return QRectF();
}

void MapCanvas::ApplyZoom(qreal factor) {
    if (!HasLayer(
        MapLayerType::kClassificationMap) &&
        !HasLayer(MapLayerType::kStudyArea) &&
        !HasLayer(MapLayerType::kSamplePoints)) {
        return;
    }

    if (factor > 1.0) {
        if (zoom_steps_ >= kMaximumZoomSteps) {
            return;
        }

        ++zoom_steps_;
    }
    else {
        if (zoom_steps_ <= kMinimumZoomSteps) {
            return;
        }

        --zoom_steps_;
    }

    fit_mode_ = FitMode::kNone;
    scale(factor, factor);
}

void MapCanvas::FitToRect(
    const QRectF& scene_rect) {
    if (!scene_rect.isValid() ||
        scene_rect.isEmpty() ||
        viewport()->width() <= 0 ||
        viewport()->height() <= 0) {
        return;
    }

    const qreal horizontal_padding =
        scene_rect.width() * 0.05;
    const qreal vertical_padding =
        scene_rect.height() * 0.05;

    const QRectF padded_rect =
        scene_rect.adjusted(
            -horizontal_padding,
            -vertical_padding,
            horizontal_padding,
            vertical_padding);

    // fitInView 要求目标范围位于 sceneRect 内。
    if (!scene_->sceneRect().contains(
        padded_rect)) {
        scene_->setSceneRect(
            scene_->sceneRect().united(
                padded_rect));
    }

    resetTransform();
    fitInView(
        padded_rect,
        Qt::KeepAspectRatio);

    zoom_steps_ = 0;
}

void MapCanvas::ApplyCurrentFitMode() {
    switch (fit_mode_) {
    case FitMode::kNone:
        return;

    case FitMode::kVisibleLayers:
        FitToRect(VisibleLayersExtent());
        return;

    case FitMode::kClassificationMap:
        if (HasLayer(
            MapLayerType::kClassificationMap)) {
            FitToRect(raster_extent_);
        }
        return;

    case FitMode::kStudyArea:
        if (HasLayer(MapLayerType::kStudyArea)) {
            FitToRect(study_area_extent_);
        }
        return;

    case FitMode::kSamplePoints:
        if (HasLayer(MapLayerType::kSamplePoints)) {
            FitToRect(
                sample_points_item_->
                sceneBoundingRect());
        }
        return;
    }
}

void MapCanvas::UpdateSceneRect() {
    const QRectF loaded_extent =
        LoadedLayersExtent();

    if (!loaded_extent.isValid() ||
        loaded_extent.isEmpty()) {
        return;
    }

    const qreal horizontal_padding =
        loaded_extent.width() * 0.05;
    const qreal vertical_padding =
        loaded_extent.height() * 0.05;

    scene_->setSceneRect(
        loaded_extent.adjusted(
            -horizontal_padding,
            -vertical_padding,
            horizontal_padding,
            vertical_padding));
}