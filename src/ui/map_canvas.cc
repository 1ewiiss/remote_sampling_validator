#include "src/ui/map_canvas.h"
#include "src/ui/ui_theme.h"
#include <algorithm>
#include <cmath>
#include <utility>

#include <QtGui/QBrush>
#include <QtGui/QColor>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QPixmap>
#include <QtGui/QResizeEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QPaintEvent>
#include <QtGui/QPalette>
#include <QtWidgets/QGraphicsEllipseItem>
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

    constexpr int kSampleIndexDataKey = 0;
    constexpr int kReviewStatusDataKey = 1;

    void ApplySampleItemStyle(
        QGraphicsEllipseItem* item,
        sampling::ReviewStatus review_status,
        bool selected,
        bool compact) {
        if (item == nullptr) {
            return;
        }

        if (compact) {
            // 紧凑模式只服务于地类评估地图：亮红实心、白色细边，
            // 选中时仅当前点略放大并加粗白边、提高层级。
            const qreal radius = selected ? 3.35 : 3.0;
            item->setRect(
                QRectF(-radius, -radius, radius * 2.0, radius * 2.0));

            QPen pen(QColor(255, 255, 255));
            pen.setWidthF(selected ? 2.0 : 1.2);
            pen.setCosmetic(true);
            item->setPen(pen);
            item->setBrush(
                QBrush(QColor(255, 0, 0), Qt::SolidPattern));
            item->setZValue(selected ? 1.0 : 0.0);
            return;
        }

        // 旧样本确认模式沿用 10px 状态符号；从紧凑模式切回时恢复尺寸。
        item->setRect(QRectF(-5.0, -5.0, 10.0, 10.0));

        QColor outline_color =
            UiTheme::Color(
                UiTheme::ColorRole::
                kMapSamplePendingOutline);

        QBrush brush(Qt::NoBrush);

        switch (review_status) {
        case sampling::ReviewStatus::kAccepted:
            outline_color =
                UiTheme::Color(
                    UiTheme::ColorRole::
                    kMapSampleAcceptedOutline);

            // 接受：稳定的实心填充。
            brush = QBrush(
                UiTheme::Color(
                    UiTheme::ColorRole::
                    kMapSampleAcceptedFill),
                Qt::SolidPattern);
            break;

        case sampling::ReviewStatus::kRejected:
            outline_color =
                UiTheme::Color(
                    UiTheme::ColorRole::
                    kMapSampleRejectedOutline);

            // 拒绝：密集网点填充，不再只依赖红色。
            brush = QBrush(
                UiTheme::Color(
                    UiTheme::ColorRole::
                    kMapSampleRejectedFill),
                Qt::Dense4Pattern);
            break;

        case sampling::ReviewStatus::kUncertain:
            outline_color =
                UiTheme::Color(
                    UiTheme::ColorRole::
                    kMapSampleUncertainOutline);

            // 不确定：斜线填充。
            brush = QBrush(
                UiTheme::Color(
                    UiTheme::ColorRole::
                    kMapSampleUncertainFill),
                Qt::BDiagPattern);
            break;

        case sampling::ReviewStatus::kPending:
        default:
            // 待确认：空心圆。
            break;
        }

        QPen pen(
            selected
            ? UiTheme::Color(
                UiTheme::ColorRole::kMapSelection)
            : outline_color);

        pen.setWidthF(selected ? 3.0 : 1.8);
        pen.setCosmetic(true);

        item->setPen(pen);
        item->setBrush(brush);

        // 选中点只提高层级和轮廓宽度，不放大点符号，
        // 避免遮挡附近样本。
        item->setZValue(selected ? 1.0 : 0.0);
    }

}  // namespace

MapCanvas::MapCanvas(QWidget* parent)
    : QGraphicsView(parent),
    scene_(new QGraphicsScene(this)) {
    setScene(scene_);

    setAlignment(Qt::AlignCenter);
    setBackgroundBrush(
        UiTheme::Color(
            UiTheme::ColorRole::kMapBackground));
    setFrameShape(QFrame::StyledPanel);

    setMinimumSize(280, 220);
    setSizePolicy(
        QSizePolicy::Expanding,
        QSizePolicy::Expanding);

    setRenderHint(
        QPainter::Antialiasing,
        true);

    // 分类图是离散类别栅格，禁止颜色插值。
    // 矢量边界和样本点仍由 Antialiasing 保持平滑。
    setRenderHint(
        QPainter::SmoothPixmapTransform,
        false);

    // 避免 fitInView 引起滚动条显示状态反复变化。
    // 平移仍然由 QGraphicsView 内部滚动位置完成。
    setHorizontalScrollBarPolicy(
        Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(
        Qt::ScrollBarAlwaysOff);

    setTransformationAnchor(
        QGraphicsView::AnchorViewCenter);
    setResizeAnchor(
        QGraphicsView::AnchorViewCenter);

    setDragMode(QGraphicsView::NoDrag);
    setViewportUpdateMode(
        QGraphicsView::BoundingRectViewportUpdate);

    // 三个图层只在构造函数中创建一次。
    study_area_item_ =
        scene_->addPath(QPainterPath());
    study_area_item_->setZValue(
        kStudyAreaZValue);
    study_area_item_->setAcceptedMouseButtons(
        Qt::NoButton);
    study_area_item_->setVisible(false);

    QPen study_area_pen(
        UiTheme::Color(
            UiTheme::ColorRole::
            kMapStudyAreaOutline));

    study_area_pen.setWidthF(2.0);

    // 屏幕像素宽度保持不变，
    // 放大缩小时边界仍然清楚。
    study_area_pen.setCosmetic(true);
    study_area_item_->setPen(
        study_area_pen);

    study_area_item_->setBrush(
        QBrush(
            UiTheme::Color(
                UiTheme::ColorRole::
                kMapStudyAreaFill)));

    sample_points_item_ =
        new QGraphicsItemGroup();

    scene_->addItem(sample_points_item_);

    sample_points_item_->setZValue(
        kSamplePointsZValue);

    sample_points_item_->setVisible(
        sample_points_visible_);
}

void MapCanvas::paintEvent(
    QPaintEvent* event) {
    QGraphicsView::paintEvent(event);

    const bool has_map_content =
        HasLayer(
            MapLayerType::kClassificationMap) ||
        HasLayer(
            MapLayerType::kStudyArea) ||
        HasLayer(
            MapLayerType::kSamplePoints);

    if (has_map_content) {
        return;
    }

    const QRect content_rect =
        viewport()->rect().adjusted(
            32,
            32,
            -32,
            -32);

    if (content_rect.isEmpty()) {
        return;
    }

    QPainter painter(viewport());

    painter.setRenderHint(
        QPainter::TextAntialiasing,
        true);

    QFont title_font = font();
    title_font.setPixelSize(16);
    title_font.setWeight(
        QFont::DemiBold);

    QFont hint_font = font();
    hint_font.setPixelSize(12);

    const int title_height =
        QFontMetrics(title_font).height();

    const int hint_height =
        QFontMetrics(hint_font)
        .lineSpacing() * 2;

    constexpr int kTextGap = 8;

    const int total_height =
        title_height +
        kTextGap +
        hint_height;

    const int top =
        content_rect.center().y() -
        total_height / 2;

    const QRect title_rect(
        content_rect.left(),
        top,
        content_rect.width(),
        title_height);

    const QRect hint_rect(
        content_rect.left(),
        top + title_height + kTextGap,
        content_rect.width(),
        hint_height);

    painter.setFont(title_font);
    painter.setPen(
        palette().color(
            QPalette::Text));

    painter.drawText(
        title_rect,
        Qt::AlignHCenter |
        Qt::AlignVCenter,
        tr("暂无地图数据"));

    painter.setFont(hint_font);
    painter.setPen(
        palette().color(
            QPalette::Disabled,
            QPalette::Text));

    painter.drawText(
        hint_rect,
        Qt::AlignHCenter |
        Qt::AlignTop |
        Qt::TextWordWrap,
        accessibleDescription().isEmpty()
            ? tr("请从工具栏添加分类图，或使用“数据”菜单导入数据。")
            : accessibleDescription());
}

bool MapCanvas::SetRasterLayer(
    const QString& layer_id,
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
    QGraphicsPixmapItem* item =
        EnsureRasterItem(layer_id);
    item->setPixmap(candidate_pixmap);
    item->setTransform(candidate_transform);
    item->setVisible(
        raster_visibility_.value(layer_id, true));

    raster_extents_[layer_id] =
        ToSceneRect(data.extent);

    UpdateSceneRect();
    FitToVisibleLayers();
    scene_->update();

    return true;
}

bool MapCanvas::UpdateRasterLayerImage(
    const sampling::RasterDisplayData& data,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    if (data.preview.isNull()) {
        SetErrorMessage(
            error_message,
            QStringLiteral("分类图预览为空。"));
        return false;
    }

    if (!IsExtentValid(data.extent)) {
        SetErrorMessage(
            error_message,
            QStringLiteral("分类图数值范围无效。"));
        return false;
    }

    if (!data.image_to_map_transform.isInvertible()) {
        SetErrorMessage(
            error_message,
            QStringLiteral("分类图的像素到地图坐标变换不可逆。"));
        return false;
    }

    const QPixmap candidate_pixmap =
        QPixmap::fromImage(data.preview);
    if (candidate_pixmap.isNull()) {
        SetErrorMessage(
            error_message,
            QStringLiteral("无法将分类图预览从 QImage 转换为 QPixmap。"));
        return false;
    }

    QGraphicsPixmapItem* item =
        raster_items_.value(QString(), nullptr);
    if (item == nullptr || item->pixmap().isNull()) {
        SetErrorMessage(
            error_message,
            QStringLiteral("分类图图层尚未加载。"));
        return false;
    }

    const QTransform candidate_transform =
        ToSceneTransform(data.image_to_map_transform);

    item->setPixmap(candidate_pixmap);
    item->setTransform(candidate_transform);
    scene_->update();
    return true;
}

bool MapCanvas::SetRasterLayer(
    const sampling::RasterDisplayData& data,
    QString* error_message) {
    return SetRasterLayer(QString(), data, error_message);
}

bool MapCanvas::RemoveRasterLayer(
    const QString& layer_id) {
    QGraphicsPixmapItem* item =
        raster_items_.take(layer_id);

    if (item != nullptr) {
        scene_->removeItem(item);
        delete item;
    }

    raster_extents_.remove(layer_id);
    raster_visibility_.remove(layer_id);

    UpdateSceneRect();
    scene_->update();
    return true;
}

void MapCanvas::SetRasterLayerVisible(
    const QString& layer_id,
    bool visible) {
    raster_visibility_.insert(layer_id, visible);

    QGraphicsPixmapItem* item =
        raster_items_.value(layer_id, nullptr);

    if (item != nullptr) {
        item->setVisible(visible);
    }

    if (fit_mode_ == FitMode::kVisibleLayers) {
        ApplyCurrentFitMode();
    }

    scene_->update();
}

bool MapCanvas::HasRasterLayer(
    const QString& layer_id) const {
    const QGraphicsPixmapItem* item =
        raster_items_.value(layer_id, nullptr);
    const QRectF extent =
        raster_extents_.value(layer_id, QRectF());

    return item != nullptr &&
        !item->pixmap().isNull() &&
        extent.isValid() &&
        !extent.isEmpty();
}

QGraphicsPixmapItem* MapCanvas::EnsureRasterItem(
    const QString& layer_id) {
    QGraphicsPixmapItem* item =
        raster_items_.value(layer_id, nullptr);

    if (item != nullptr) {
        return item;
    }

    item = scene_->addPixmap(QPixmap());
    item->setTransformationMode(
        Qt::FastTransformation);
    item->setAcceptedMouseButtons(Qt::NoButton);
    item->setZValue(
        layer_id.isEmpty()
        ? kRasterZValue
        : next_overlay_z_value_++);
    raster_items_.insert(layer_id, item);
    raster_visibility_.insert(layer_id, true);
    return item;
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

bool MapCanvas::SetSamplePoints(
    const QVector<sampling::Sample>& samples,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    const bool had_sample_layer =
        HasLayer(MapLayerType::kSamplePoints);

    bool has_valid_point = false;
    int invalid_coordinate_count = 0;

    qreal min_x = 0.0;
    qreal min_y = 0.0;
    qreal max_x = 0.0;
    qreal max_y = 0.0;

    // 无效坐标只跳过，不能拒绝整批样本。
    for (const sampling::Sample& sample : samples) {
        if (!std::isfinite(sample.x) ||
            !std::isfinite(sample.y)) {
            ++invalid_coordinate_count;
            continue;
        }

        const QPointF scene_point =
            ToScenePoint(QPointF(sample.x, sample.y));

        if (!has_valid_point) {
            min_x = scene_point.x();
            max_x = scene_point.x();
            min_y = scene_point.y();
            max_y = scene_point.y();
            has_valid_point = true;
            continue;
        }

        min_x = std::min(min_x, scene_point.x());
        max_x = std::max(max_x, scene_point.x());
        min_y = std::min(min_y, scene_point.y());
        max_y = std::max(max_y, scene_point.y());
    }

    QRectF candidate_extent;

    if (has_valid_point) {
        qreal reference_span = 1.0;

        const QRectF combined_raster_extent =
            CombinedRasterExtent(false);

        if (combined_raster_extent.isValid() &&
            !combined_raster_extent.isEmpty()) {
            reference_span =
                std::max(
                    combined_raster_extent.width(),
                    combined_raster_extent.height());
        }
        else if (study_area_extent_.isValid() &&
            !study_area_extent_.isEmpty()) {
            reference_span =
                std::max(
                    study_area_extent_.width(),
                    study_area_extent_.height());
        }

        const qreal minimum_span =
            std::max(
                reference_span * 0.01,
                0.000001);

        if (min_x == max_x) {
            min_x -= minimum_span * 0.5;
            max_x += minimum_span * 0.5;
        }

        if (min_y == max_y) {
            min_y -= minimum_span * 0.5;
            max_y += minimum_span * 0.5;
        }

        candidate_extent =
            QRectF(
                QPointF(min_x, min_y),
                QPointF(max_x, max_y))
            .normalized();
    }

    const QList<QGraphicsItem*> old_items =
        sample_points_item_->childItems();

    for (QGraphicsItem* old_item : old_items) {
        scene_->removeItem(old_item);
        delete old_item;
    }

    for (int sample_index = 0;
        sample_index < samples.size();
        ++sample_index) {
        const sampling::Sample& sample =
            samples.at(sample_index);

        if (!std::isfinite(sample.x) ||
            !std::isfinite(sample.y)) {
            continue;
        }

        auto* sample_item =
            new QGraphicsEllipseItem(
                -5.0,
                -5.0,
                10.0,
                10.0,
                sample_points_item_);

        sample_item->setPos(
            ToScenePoint(
                QPointF(sample.x, sample.y)));

        sample_item->setFlag(
            QGraphicsItem::ItemIgnoresTransformations,
            true);

        sample_item->setData(
            kSampleIndexDataKey,
            sample_index);

        sample_item->setData(
            kReviewStatusDataKey,
            static_cast<int>(sample.review_status));

        sample_item->setAcceptedMouseButtons(
            Qt::LeftButton);

        ApplySampleItemStyle(
            sample_item,
            sample.review_status,
            sample_index == selected_sample_index_,
            compact_sample_style_);
    }

    sample_points_extent_ = candidate_extent;

    sample_points_item_->setVisible(
        sample_points_visible_);

    if (invalid_coordinate_count > 0 &&
        error_message != nullptr) {
        *error_message =
            QStringLiteral(
                "已跳过 %1 个无效坐标样本；"
                "这些样本仍保留在样本表中。")
            .arg(invalid_coordinate_count);
    }

    UpdateSceneRect();

    // 首次加载才自动缩放。保存确认后刷新颜色时不能跳走。
    if (!had_sample_layer && has_valid_point) {
        FitToVisibleLayers();
    }

    scene_->update();
    return true;
}

void MapCanvas::SetCompactSampleStyle(bool enabled) {
    compact_sample_style_ = enabled;

    const QList<QGraphicsItem*> items =
        sample_points_item_->childItems();
    for (QGraphicsItem* item : items) {
        auto* sample_item =
            dynamic_cast<QGraphicsEllipseItem*>(item);
        if (sample_item == nullptr) {
            continue;
        }

        const int item_sample_index =
            sample_item->data(kSampleIndexDataKey).toInt();
        const auto review_status =
            static_cast<sampling::ReviewStatus>(
                sample_item->data(kReviewStatusDataKey).toInt());
        ApplySampleItemStyle(
            sample_item,
            review_status,
            item_sample_index == selected_sample_index_,
            compact_sample_style_);
    }

    scene_->update();
}

void MapCanvas::SetLayersChangedCallback(std::function<void()> callback) {
    layers_changed_ = std::move(callback);
}

void MapCanvas::SetSampleSelectedCallback(
    SampleSelectedCallback callback) {
    sample_selected_callback_ =
        std::move(callback);
}

void MapCanvas::SelectSample(
    int sample_index) {
    selected_sample_index_ = sample_index;

    const QList<QGraphicsItem*> items =
        sample_points_item_->childItems();

    for (QGraphicsItem* item : items) {
        auto* sample_item =
            dynamic_cast<QGraphicsEllipseItem*>(item);

        if (sample_item == nullptr) {
            continue;
        }

        const int item_sample_index =
            sample_item->data(
                kSampleIndexDataKey).toInt();

        const auto review_status =
            static_cast<sampling::ReviewStatus>(
                sample_item->data(
                    kReviewStatusDataKey).toInt());

        ApplySampleItemStyle(
            sample_item,
            review_status,
            item_sample_index == sample_index,
            compact_sample_style_);
    }

    scene_->update();
}

void MapCanvas::mousePressEvent(
    QMouseEvent* event) {
    if (event != nullptr &&
        event->button() == Qt::LeftButton &&
        dragMode() == QGraphicsView::NoDrag &&
        sample_points_visible_) {
        QGraphicsItem* clicked_item =
            itemAt(event->pos());

        if (clicked_item != nullptr) {
            const QVariant index_data =
                clicked_item->data(
                    kSampleIndexDataKey);

            if (index_data.isValid()) {
                const int sample_index =
                    index_data.toInt();

                SelectSample(sample_index);

                if (sample_selected_callback_) {
                    sample_selected_callback_(
                        sample_index);
                }

                event->accept();
                return;
            }
        }
    }

    QGraphicsView::mousePressEvent(event);
}
void MapCanvas::ClearLayer(
    MapLayerType layer_type) {
    switch (layer_type) {
    case MapLayerType::kClassificationMap: {
        const QList<QGraphicsPixmapItem*> items =
            raster_items_.values();

        for (QGraphicsPixmapItem* item : items) {
            scene_->removeItem(item);
            delete item;
        }

        raster_items_.clear();
        raster_extents_.clear();
        raster_visibility_.clear();
        next_overlay_z_value_ = 1.0;
        break;
    }

    case MapLayerType::kStudyArea:
        if (study_area_item_ != nullptr) {
            study_area_item_->setPath(QPainterPath());
            study_area_item_->setVisible(false);
        }
        study_area_extent_ = QRectF();
        break;

    case MapLayerType::kSamplePoints:
        if (sample_points_item_ != nullptr) {
            const QList<QGraphicsItem*> child_items =
                sample_points_item_->childItems();

            for (QGraphicsItem* child_item : child_items) {
                scene_->removeItem(child_item);
                delete child_item;
            }

            sample_points_item_->setVisible(false);
        }

        sample_points_extent_ = QRectF();
        selected_sample_index_ = -1;
        break;
    }

    UpdateSceneRect();

    if (fit_mode_ == FitMode::kVisibleLayers) {
        ApplyCurrentFitMode();
    }

    scene_->update();
}

void MapCanvas::ClearAllLayers() {
    const QList<QGraphicsPixmapItem*> raster_items =
        raster_items_.values();

    for (QGraphicsPixmapItem* item : raster_items) {
        scene_->removeItem(item);
        delete item;
    }

    raster_items_.clear();
    raster_extents_.clear();
    raster_visibility_.clear();
    next_overlay_z_value_ = 1.0;

    if (study_area_item_ != nullptr) {
        study_area_item_->setPath(QPainterPath());
        study_area_item_->setVisible(false);
    }

    if (sample_points_item_ != nullptr) {
        const QList<QGraphicsItem*> child_items =
            sample_points_item_->childItems();

        for (QGraphicsItem* child_item :
            child_items) {
            scene_->removeItem(child_item);
            delete child_item;
        }

        sample_points_item_->setVisible(false);
    }

    study_area_extent_ = QRectF();
    sample_points_extent_ = QRectF();

    study_area_visible_ = true;
    sample_points_visible_ = true;

    active_layer_ =
        MapLayerType::kClassificationMap;

    fit_mode_ = FitMode::kVisibleLayers;
    zoom_steps_ = 0;
    selected_sample_index_ = -1;

    resetTransform();
    scene_->setSceneRect(QRectF());
    scene_->update();
    if (layers_changed_) layers_changed_();
}

void MapCanvas::SetLayerVisible(
    MapLayerType layer_type,
    bool visible) {
    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        raster_visibility_.insert(QString(), visible);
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
        for (auto iterator = raster_items_.begin();
             iterator != raster_items_.end();
             ++iterator) {
            const QRectF extent =
                raster_extents_.value(iterator.key(), QRectF());

            if (!iterator.value()->pixmap().isNull() &&
                extent.isValid() &&
                !extent.isEmpty()) {
                return true;
            }
        }
        return false;

    case MapLayerType::kStudyArea:
        return study_area_item_ != nullptr &&
            !study_area_item_->path().isEmpty() &&
            study_area_extent_.isValid() &&
            !study_area_extent_.isEmpty();

    case MapLayerType::kSamplePoints:
        return sample_points_item_ != nullptr &&
            !sample_points_item_->childItems().isEmpty() &&
            sample_points_extent_.isValid() &&
            !sample_points_extent_.isEmpty();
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
        return raster_items_.value(QString(), nullptr);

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
        return raster_visibility_.value(QString(), true);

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
        add_extent(CombinedRasterExtent(false));
    }

    if (HasLayer(MapLayerType::kStudyArea)) {
        add_extent(study_area_extent_);
    }

    if (HasLayer(MapLayerType::kSamplePoints)) {
        add_extent(sample_points_extent_);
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

    if (HasLayer(
        MapLayerType::kClassificationMap)) {
        add_extent(CombinedRasterExtent(true));
    }

    if (LayerVisible(
        MapLayerType::kStudyArea) &&
        HasLayer(MapLayerType::kStudyArea)) {
        add_extent(study_area_extent_);
    }

    if (LayerVisible(
        MapLayerType::kSamplePoints) &&
        HasLayer(MapLayerType::kSamplePoints)) {
        add_extent(sample_points_extent_);
    }

    return combined_extent;
}

QRectF MapCanvas::ExtentForLayer(
    MapLayerType layer_type) const {
    switch (layer_type) {
    case MapLayerType::kClassificationMap:
        return CombinedRasterExtent(false);

    case MapLayerType::kStudyArea:
        return study_area_extent_;

    case MapLayerType::kSamplePoints:
        return sample_points_extent_;
    }

    return QRectF();
}

QRectF MapCanvas::CombinedRasterExtent(
    bool only_visible) const {
    QRectF combined_extent;
    bool has_extent = false;

    for (auto iterator = raster_extents_.begin();
         iterator != raster_extents_.end();
         ++iterator) {
        if (only_visible &&
            !raster_visibility_.value(iterator.key(), true)) {
            continue;
        }

        const QRectF& extent = iterator.value();

        if (!extent.isValid() || extent.isEmpty()) {
            continue;
        }

        if (!has_extent) {
            combined_extent = extent;
            has_extent = true;
            continue;
        }

        combined_extent = combined_extent.united(extent);
    }

    return combined_extent;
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
            FitToRect(CombinedRasterExtent(false));
        }
        return;

    case FitMode::kStudyArea:
        if (HasLayer(MapLayerType::kStudyArea)) {
            FitToRect(study_area_extent_);
        }
        return;

    case FitMode::kSamplePoints:
        if (HasLayer(MapLayerType::kSamplePoints)) {
            FitToRect(sample_points_extent_);
        }
        return;
    }
}

void MapCanvas::UpdateSceneRect() {
    if (layers_changed_) layers_changed_();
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
