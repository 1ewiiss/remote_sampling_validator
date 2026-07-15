#ifndef SRC_CORE_MAP_DISPLAY_TYPES_H_
#define SRC_CORE_MAP_DISPLAY_TYPES_H_

#include <QtCore/QMetaType>
#include <QtCore/QPointF>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QImage>
#include <QtGui/QTransform>

namespace sampling {

    // 使用 min/max，避免 QRectF 的 y/height 语义与地图坐标混淆。
    struct MapExtent {
        double min_x = 0.0;
        double min_y = 0.0;
        double max_x = 0.0;
        double max_y = 0.0;
    };

    struct MapRing {
        QVector<QPointF> points;
    };

    struct MapPolygon {
        MapRing exterior_ring;
        QVector<MapRing> interior_rings;
    };

    struct RasterDisplayData {
        // B 已经完成颜色表、灰度或 RGB 转换，并且已经降采样。
        QImage preview;

        // 数值地图范围。
        MapExtent extent;

        // 把 preview 的像素坐标转换成统一地图坐标。
        // 必须与 preview 的尺寸对应，不能仍然对应原始影像尺寸。
        QTransform image_to_map_transform;

        // A 只显示，不进行比较或转换。
        QString coordinate_system;
    };

    struct StudyAreaDisplayData {
        // B 保证这些点已经统一到分类图坐标系。
        QVector<MapPolygon> polygons;

        MapExtent extent;

        // A 只显示，不进行比较或转换。
        QString coordinate_system;
    };

}  // namespace sampling

Q_DECLARE_METATYPE(sampling::RasterDisplayData)
Q_DECLARE_METATYPE(sampling::StudyAreaDisplayData)

#endif  // SRC_CORE_MAP_DISPLAY_TYPES_H_