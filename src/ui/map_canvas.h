#ifndef SRC_UI_MAP_CANVAS_H_
#define SRC_UI_MAP_CANVAS_H_

#include "src/core/core_types.h"
#include "src/core/map_display_types.h"

#include <functional>

#include <QtCore/QHash>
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

/**
 * @brief Displays raster, study-area, and sample overlays in one map CRS.
 *
 * Input display structures are copied into graphics items; the caller retains
 * ownership. Map coordinates are converted to Qt scene coordinates by flipping
 * the y axis. All methods and callbacks run on the GUI thread.
 */
class MapCanvas : public QGraphicsView {
public:
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    explicit MapCanvas(QWidget* parent = nullptr);

    // 成功时替换原分类图；失败时保留原分类图。
    /**
     * @brief Updates raster layer and its dependent state.
     */
    bool SetRasterLayer(
        const sampling::RasterDisplayData& data,
        QString* error_message = nullptr);

    bool SetRasterLayer(
        const QString& layer_id,
        const sampling::RasterDisplayData& data,
        QString* error_message = nullptr);

    /**
     * @brief Replaces the existing classification preview without refitting.
     *
     * Only the pixmap and its scene transform are replaced. The scene extent,
     * fit mode, zoom, pan position and layer visibility are left untouched.
     * The previous image is retained when validation or pixmap conversion fails.
     */
    bool UpdateRasterLayerImage(
        const sampling::RasterDisplayData& data,
        QString* error_message = nullptr);

    bool RemoveRasterLayer(const QString& layer_id);

    void SetRasterLayerVisible(
        const QString& layer_id,
        bool visible);

    bool HasRasterLayer(const QString& layer_id) const;

    // 成功时替换原研究区；失败时保留原研究区。
    /**
     * @brief Updates study area layer and its dependent state.
     */
    bool SetStudyAreaLayer(
        const sampling::StudyAreaDisplayData& data,
        QString* error_message = nullptr);

    // 成功时替换原样本点；失败时保留原样本点。
    /**
     * @brief Updates sample points and its dependent state.
     */
    bool SetSamplePoints(
        const QVector<sampling::Sample>& samples,
        QString* error_message = nullptr);

    /**
     * @brief Switches samples between review-state colors and compact red dots.
     *
     * In compact mode every sample is a bright red filled dot with a thin white
     * edge, about 6-7 screen pixels across. Only the selected sample receives
     * the emphasized outline and higher stacking. Disabling the mode restores
     * the original review-status-dependent styling.
     */
    void SetCompactSampleStyle(bool enabled);

    void SetLayersChangedCallback(std::function<void()> callback);

    using SampleSelectedCallback =
        std::function<void(int sample_index)>;

    /**
     * @brief Updates sample selected callback and its dependent state.
     */
    void SetSampleSelectedCallback(
        SampleSelectedCallback callback);

    /**
     * @brief Selects sample and synchronizes dependent views.
     */
    void SelectSample(int sample_index);

    // 只清空指定业务图层，不影响其他成功图层。
    /**
     * @brief Clears layer and invalidates dependent state.
     */
    void ClearLayer(MapLayerType layer_type);

    // 清空所有业务图层并恢复初始地图状态。
    /**
     * @brief Clears all layers and invalidates dependent state.
     */
    void ClearAllLayers();

    /**
     * @brief Updates layer visible and its dependent state.
     */
    void SetLayerVisible(
        MapLayerType layer_type,
        bool visible);

    /**
     * @brief Updates active layer and its dependent state.
     */
    void SetActiveLayer(MapLayerType layer_type);
    /**
     * @brief Provides the active_layer interface contract.
     */
    MapLayerType active_layer() const;

    /**
     * @brief Updates pan enabled and its dependent state.
     */
    void SetPanEnabled(bool enabled);

    /**
     * @brief Increases map scale around the current viewport center within zoom limits.
     */
    void ZoomIn();
    /**
     * @brief Decreases map scale around the current viewport center within zoom limits.
     */
    void ZoomOut();

    /**
     * @brief Fits the viewport to to layer while preserving aspect ratio.
     */
    void FitToLayer(MapLayerType layer_type);
    /**
     * @brief Fits the viewport to to visible layers while preserving aspect ratio.
     */
    void FitToVisibleLayers();

    /**
     * @brief Reports whether has layer is currently true.
     */
    bool HasLayer(MapLayerType layer_type) const;

protected:
    /**
     * @brief Provides the mouse press event interface contract.
     */
    void mousePressEvent(
        QMouseEvent* event) override;

    /**
     * @brief Provides the paint event interface contract.
     */
    void paintEvent(
        QPaintEvent* event) override;

    /**
     * @brief Provides the resize event interface contract.
     */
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

    /**
     * @brief Reports whether is extent valid is currently true.
     */
    static bool IsExtentValid(
        const sampling::MapExtent& extent);

    /**
     * @brief Provides the to scene point interface contract.
     */
    static QPointF ToScenePoint(
        const QPointF& map_point);

    /**
     * @brief Provides the to scene rect interface contract.
     */
    static QRectF ToSceneRect(
        const sampling::MapExtent& extent);

    /**
     * @brief Provides the to scene transform interface contract.
     */
    static QTransform ToSceneTransform(
        const QTransform& image_to_map_transform);

    /**
     * @brief Provides the append ring to path interface contract.
     */
    static bool AppendRingToPath(
        const sampling::MapRing& ring,
        QPainterPath* path);

    /**
     * @brief Provides the item for layer interface contract.
     */
    QGraphicsItem* ItemForLayer(
        MapLayerType layer_type) const;

    /**
     * @brief Provides the layer visible interface contract.
     */
    bool LayerVisible(
        MapLayerType layer_type) const;

    /**
     * @brief Loads layers extent and replaces current state only after validation succeeds.
     */
    QRectF LoadedLayersExtent() const;
    /**
     * @brief Provides the visible layers extent interface contract.
     */
    QRectF VisibleLayersExtent() const;
    /**
     * @brief Provides the extent for layer interface contract.
     */
    QRectF ExtentForLayer(
        MapLayerType layer_type) const;

    QRectF CombinedRasterExtent(
        bool only_visible) const;

    QGraphicsPixmapItem* EnsureRasterItem(
        const QString& layer_id);

    /**
     * @brief Applies zoom after validating all required invariants.
     */
    void ApplyZoom(qreal factor);
    /**
     * @brief Fits the viewport to to rect while preserving aspect ratio.
     */
    void FitToRect(const QRectF& scene_rect);
    /**
     * @brief Applies current fit mode after validating all required invariants.
     */
    void ApplyCurrentFitMode();
    /**
     * @brief Updates scene rect to match current model state.
     */
    void UpdateSceneRect();

    static constexpr qreal kZoomFactor = 1.25;
    static constexpr qreal kRasterZValue = 0.0;
    static constexpr qreal kStudyAreaZValue = 10.0;
    static constexpr qreal kSamplePointsZValue = 20.0;

    static constexpr int kMinimumZoomSteps = -20;
    static constexpr int kMaximumZoomSteps = 40;

    QGraphicsScene* scene_ = nullptr;

    // 三个顶层图层只创建一次。
    QGraphicsPathItem* study_area_item_ = nullptr;
    QGraphicsItemGroup* sample_points_item_ = nullptr;

    QHash<QString, QGraphicsPixmapItem*> raster_items_;
    QHash<QString, QRectF> raster_extents_;
    QHash<QString, bool> raster_visibility_;
    qreal next_overlay_z_value_ = 1.0;

    QRectF study_area_extent_;
    QRectF sample_points_extent_;

    bool study_area_visible_ = true;
    bool sample_points_visible_ = true;

    MapLayerType active_layer_ =
        MapLayerType::kClassificationMap;

    FitMode fit_mode_ = FitMode::kVisibleLayers;
    int zoom_steps_ = 0;

    int selected_sample_index_ = -1;
    bool compact_sample_style_ = false;
    std::function<void()> layers_changed_;
    SampleSelectedCallback sample_selected_callback_;
};

#endif  // SRC_UI_MAP_CANVAS_H_
