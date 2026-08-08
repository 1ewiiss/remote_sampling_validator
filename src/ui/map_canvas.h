#ifndef SRC_UI_MAP_CANVAS_H_
#define SRC_UI_MAP_CANVAS_H_

#include "src/core/core_types.h"
#include "src/core/map_display_types.h"

#include <functional>

#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtWidgets/QGraphicsView>

class QMouseEvent;
class QPaintEvent;

QT_BEGIN_NAMESPACE
class QGraphicsItem;
class QGraphicsItemGroup;
class QGraphicsPathItem;
class QGraphicsPixmapItem;
class QGraphicsScene;
class QPainterPath;
class QResizeEvent;
QT_END_NAMESPACE

enum class MapLayerType {
    kClassificationMap,
    kStudyArea,
    kSamplePoints,
};

class MapCanvas : public QGraphicsView {
public:
    explicit MapCanvas(QWidget* parent = nullptr);

    // 成功时替换原分类图；失败时保留原分类图。
    bool SetRasterLayer(
        const sampling::RasterDisplayData& data,
        QString* error_message = nullptr);

    // 成功时替换原研究区；失败时保留原研究区。
    bool SetStudyAreaLayer(
        const sampling::StudyAreaDisplayData& data,
        QString* error_message = nullptr);

    // 成功时替换原样本点；失败时保留原样本点。
    bool SetSamplePoints(
        const QVector<sampling::Sample>& samples,
        QString* error_message = nullptr);

    using SampleSelectedCallback =
        std::function<void(int sample_index)>;

    void SetSampleSelectedCallback(
        SampleSelectedCallback callback);

    void SelectSample(int sample_index);

    // 只清空指定业务图层，不影响其他成功图层。
    void ClearLayer(MapLayerType layer_type);

    // 清空所有业务图层并恢复初始地图状态。
    void ClearAllLayers();

    void SetLayerVisible(
        MapLayerType layer_type,
        bool visible);

    void SetActiveLayer(MapLayerType layer_type);
    MapLayerType active_layer() const;

    void SetPanEnabled(bool enabled);

    void ZoomIn();
    void ZoomOut();

    void FitToLayer(MapLayerType layer_type);
    void FitToVisibleLayers();

    bool HasLayer(MapLayerType layer_type) const;

protected:
    void mousePressEvent(
        QMouseEvent* event) override;

    void paintEvent(
        QPaintEvent* event) override;

    void resizeEvent(
        QResizeEvent* event) override;

private:
    enum class FitMode {
        kNone,
        kVisibleLayers,
        kClassificationMap,
        kStudyArea,
        kSamplePoints,
    };

    static bool IsExtentValid(
        const sampling::MapExtent& extent);

    static QPointF ToScenePoint(
        const QPointF& map_point);

    static QRectF ToSceneRect(
        const sampling::MapExtent& extent);

    static QTransform ToSceneTransform(
        const QTransform& image_to_map_transform);

    static bool AppendRingToPath(
        const sampling::MapRing& ring,
        QPainterPath* path);

    QGraphicsItem* ItemForLayer(
        MapLayerType layer_type) const;

    bool LayerVisible(
        MapLayerType layer_type) const;

    QRectF LoadedLayersExtent() const;
    QRectF VisibleLayersExtent() const;
    QRectF ExtentForLayer(
        MapLayerType layer_type) const;

    void ApplyZoom(qreal factor);
    void FitToRect(const QRectF& scene_rect);
    void ApplyCurrentFitMode();
    void UpdateSceneRect();

    static constexpr qreal kZoomFactor = 1.25;
    static constexpr qreal kRasterZValue = 0.0;
    static constexpr qreal kStudyAreaZValue = 10.0;
    static constexpr qreal kSamplePointsZValue = 20.0;

    static constexpr int kMinimumZoomSteps = -20;
    static constexpr int kMaximumZoomSteps = 40;

    QGraphicsScene* scene_ = nullptr;

    // 三个顶层图层只创建一次。
    QGraphicsPixmapItem* raster_item_ = nullptr;
    QGraphicsPathItem* study_area_item_ = nullptr;
    QGraphicsItemGroup* sample_points_item_ = nullptr;

    QRectF raster_extent_;
    QRectF study_area_extent_;
    QRectF sample_points_extent_;

    bool raster_visible_ = true;
    bool study_area_visible_ = true;
    bool sample_points_visible_ = true;

    MapLayerType active_layer_ =
        MapLayerType::kClassificationMap;

    FitMode fit_mode_ = FitMode::kVisibleLayers;
    int zoom_steps_ = 0;

    int selected_sample_index_ = -1;
    SampleSelectedCallback sample_selected_callback_;
};

#endif  // SRC_UI_MAP_CANVAS_H_