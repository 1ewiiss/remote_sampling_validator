#include "raster_reader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include <cpl_conv.h>
#include <gdal_priv.h>

#include <QtGui/QImage>

#include "gdal_runtime.h"

namespace sampling {
	namespace {

        template <typename Value, typename NoData>
        OperationResult DecodeClassifiedSpan(
            const Value* raw, int count, NoData no_data, bool has_no_data,
            const std::uint8_t* included, int* labels, std::uint8_t* mask) {
            for (int i = 0; i < count; ++i) {
                if (included != nullptr && included[i] == 0) {
                    labels[i] = 0;
                    mask[i] = 1;
                    continue;
                }
                const bool invalid = mask[i] == 0 || (has_no_data
                    && (std::isnan(static_cast<double>(no_data))
                        ? std::isnan(static_cast<double>(raw[i])) : raw[i] == no_data));
                const double value = static_cast<double>(raw[i]);
                const bool is_label = value >= std::numeric_limits<int>::min()
                    && value <= std::numeric_limits<int>::max() && std::trunc(value) == value;
                if (!invalid && !is_label) {
                    return OperationResult::Fail(
                        "Classification value must be an integer in the signed 32-bit range");
                }
                labels[i] = is_label ? static_cast<int>(value) : 0;
                mask[i] = invalid ? 1 : 0;
            }
            return OperationResult::Ok();
        }

		std::array<double, 2> ApplyGeoTransform(const std::array<double, 6>& geo_transform, double first, double second) {
			return {
				geo_transform[0] + first * geo_transform[1] + second * geo_transform[2],
				geo_transform[3] + first * geo_transform[4] + second * geo_transform[5],
			};
		}

		RasterExtent CalculateExtent(const std::array<double, 6>& geo_transform, int width, int height) {
			const std::array<std::array<double, 2>, 4> corners = {
				ApplyGeoTransform(geo_transform, 0.0, 0.0),
				ApplyGeoTransform(geo_transform, static_cast<double>(width), 0.0),
				ApplyGeoTransform(geo_transform, 0.0, static_cast<double>(height)),
				ApplyGeoTransform(geo_transform, static_cast<double>(width), static_cast<double>(height)),
			};

			RasterExtent extent;
			extent.min_x = extent.max_x = corners[0][0];
			extent.min_y = extent.max_y = corners[0][1];

			for (const auto& corner : corners) {
				extent.min_x = std::min(extent.min_x, corner[0]);
				extent.max_x = std::max(extent.max_x, corner[0]);
				extent.min_y = std::min(extent.min_y, corner[1]);
				extent.max_y = std::max(extent.max_y, corner[1]);
			}

			return extent;
		}

        constexpr int kMaxPreviewSize = 2048;

        struct PreviewBandData {
            std::vector<double> values;
            double minimum = 0.0;
            double maximum = 0.0;
            double no_data_value = 0.0;
            bool has_no_data = false;
            bool has_valid_value = false;
        };

        bool IsValidBandValue(
            double value,
            const PreviewBandData& band_data) {
            if (!std::isfinite(value)) {
                return false;
            }

            if (band_data.has_no_data &&
                value == band_data.no_data_value) {
                return false;
            }

            return true;
        }

        OperationResult ReadPreviewBand(
            GDALDataset* dataset,
            const RasterInfo& info,
            int band_number,
            int preview_width,
            int preview_height,
            PreviewBandData* output) {
            if (dataset == nullptr || output == nullptr) {
                return OperationResult::Fail(
                    "Raster preview output is null");
            }

            GDALRasterBand* band =
                dataset->GetRasterBand(band_number);

            if (band == nullptr) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "Cannot read raster band %1 for preview")
                    .arg(band_number));
            }

            PreviewBandData next_band;

            int has_no_data = 0;
            next_band.no_data_value =
                band->GetNoDataValue(&has_no_data);
            next_band.has_no_data = has_no_data != 0;

            const std::size_t pixel_count =
                static_cast<std::size_t>(preview_width) *
                static_cast<std::size_t>(preview_height);

            next_band.values.resize(pixel_count);

            const CPLErr read_result = band->RasterIO(
                GF_Read,
                0,
                0,
                info.width,
                info.height,
                next_band.values.data(),
                preview_width,
                preview_height,
                GDT_Float64,
                0,
                0,
                nullptr);

            if (read_result != CE_None) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "Cannot create preview from raster band %1")
                    .arg(band_number));
            }

            double minimum =
                std::numeric_limits<double>::max();

            double maximum =
                std::numeric_limits<double>::lowest();

            for (double value : next_band.values) {
                if (!IsValidBandValue(value, next_band)) {
                    continue;
                }

                minimum = std::min(minimum, value);
                maximum = std::max(maximum, value);
                next_band.has_valid_value = true;
            }

            if (!next_band.has_valid_value) {
                return OperationResult::Fail(
                    QStringLiteral(
                        "Raster band %1 contains no valid preview values")
                    .arg(band_number));
            }

            next_band.minimum = minimum;
            next_band.maximum = maximum;

            *output = std::move(next_band);
            return OperationResult::Ok();
        }

        int StretchToByte(
            double value,
            const PreviewBandData& band_data) {
            if (band_data.maximum <= band_data.minimum) {
                return 127;
            }

            const double normalized =
                (value - band_data.minimum) /
                (band_data.maximum - band_data.minimum);

            const double limited =
                std::clamp(normalized, 0.0, 1.0);

            return static_cast<int>(
                std::lround(limited * 255.0));
        }

        OperationResult BuildRasterPreview(
            GDALDataset* dataset,
            const RasterInfo& info,
            QImage* preview) {
            if (dataset == nullptr || preview == nullptr) {
                return OperationResult::Fail(
                    "Raster preview output is null");
            }

            if (info.width <= 0 ||
                info.height <= 0 ||
                info.band_count <= 0) {
                return OperationResult::Fail(
                    "Raster metadata is invalid for preview");
            }

            const int maximum_dimension =
                std::max(info.width, info.height);

            const double preview_scale =
                std::min(
                    1.0,
                    static_cast<double>(kMaxPreviewSize) /
                    static_cast<double>(maximum_dimension));

            const int preview_width =
                std::max(
                    1,
                    static_cast<int>(
                        std::lround(
                            static_cast<double>(info.width) *
                            preview_scale)));

            const int preview_height =
                std::max(
                    1,
                    static_cast<int>(
                        std::lround(
                            static_cast<double>(info.height) *
                            preview_scale)));

            QImage next_preview(
                preview_width,
                preview_height,
                QImage::Format_ARGB32);

            if (next_preview.isNull()) {
                return OperationResult::Fail(
                    "Cannot allocate raster preview image");
            }

            next_preview.fill(Qt::transparent);

            if (info.band_count >= 3) {
                PreviewBandData red_band;
                PreviewBandData green_band;
                PreviewBandData blue_band;

                OperationResult read_result =
                    ReadPreviewBand(
                        dataset,
                        info,
                        1,
                        preview_width,
                        preview_height,
                        &red_band);

                if (!read_result.ok) {
                    return read_result;
                }

                read_result =
                    ReadPreviewBand(
                        dataset,
                        info,
                        2,
                        preview_width,
                        preview_height,
                        &green_band);

                if (!read_result.ok) {
                    return read_result;
                }

                read_result =
                    ReadPreviewBand(
                        dataset,
                        info,
                        3,
                        preview_width,
                        preview_height,
                        &blue_band);

                if (!read_result.ok) {
                    return read_result;
                }

                for (int row = 0;
                    row < preview_height;
                    ++row) {
                    auto* output_row =
                        reinterpret_cast<QRgb*>(
                            next_preview.scanLine(row));

                    for (int column = 0;
                        column < preview_width;
                        ++column) {
                        const std::size_t index =
                            static_cast<std::size_t>(row) *
                            static_cast<std::size_t>(
                                preview_width) +
                            static_cast<std::size_t>(column);

                        const double red_value =
                            red_band.values[index];

                        const double green_value =
                            green_band.values[index];

                        const double blue_value =
                            blue_band.values[index];

                        if (!IsValidBandValue(
                            red_value,
                            red_band) ||
                            !IsValidBandValue(
                                green_value,
                                green_band) ||
                            !IsValidBandValue(
                                blue_value,
                                blue_band)) {
                            output_row[column] =
                                qRgba(0, 0, 0, 0);
                            continue;
                        }

                        output_row[column] = qRgba(
                            StretchToByte(
                                red_value,
                                red_band),
                            StretchToByte(
                                green_value,
                                green_band),
                            StretchToByte(
                                blue_value,
                                blue_band),
                            255);
                    }
                }
            }
            else {
                PreviewBandData band_data;

                const OperationResult read_result =
                    ReadPreviewBand(
                        dataset,
                        info,
                        1,
                        preview_width,
                        preview_height,
                        &band_data);

                if (!read_result.ok) {
                    return read_result;
                }

                GDALRasterBand* first_band =
                    dataset->GetRasterBand(1);

                const GDALColorTable* color_table =
                    first_band == nullptr
                    ? nullptr
                    : first_band->GetColorTable();

                for (int row = 0;
                    row < preview_height;
                    ++row) {
                    auto* output_row =
                        reinterpret_cast<QRgb*>(
                            next_preview.scanLine(row));

                    for (int column = 0;
                        column < preview_width;
                        ++column) {
                        const std::size_t index =
                            static_cast<std::size_t>(row) *
                            static_cast<std::size_t>(
                                preview_width) +
                            static_cast<std::size_t>(column);

                        const double value =
                            band_data.values[index];

                        if (!IsValidBandValue(
                            value,
                            band_data)) {
                            output_row[column] =
                                qRgba(0, 0, 0, 0);
                            continue;
                        }

                        if (color_table != nullptr) {
                            const int color_index =
                                static_cast<int>(
                                    std::lround(value));

                            const GDALColorEntry* color_entry =
                                color_table->GetColorEntry(
                                    color_index);

                            if (color_entry != nullptr) {
                                output_row[column] = qRgba(
                                    std::clamp(
                                        static_cast<int>(
                                            color_entry->c1),
                                        0,
                                        255),
                                    std::clamp(
                                        static_cast<int>(
                                            color_entry->c2),
                                        0,
                                        255),
                                    std::clamp(
                                        static_cast<int>(
                                            color_entry->c3),
                                        0,
                                        255),
                                    std::clamp(
                                        static_cast<int>(
                                            color_entry->c4),
                                        0,
                                        255));
                                continue;
                            }
                        }

                        const int gray_value =
                            StretchToByte(
                                value,
                                band_data);

                        output_row[column] =
                            qRgba(
                                gray_value,
                                gray_value,
                                gray_value,
                                255);
                    }
                }
            }

            *preview = std::move(next_preview);
            return OperationResult::Ok();
        }

	}  // namespace

	RasterReader::~RasterReader() {
		Close();
	}

    RasterReader::RasterReader(RasterReader&& other) noexcept
        : dataset_(other.dataset_),
          first_band_(other.first_band_),
          read_operation_count_(other.read_operation_count_),
          info_(std::move(other.info_)),
          display_data_(std::move(other.display_data_)) {
        other.dataset_ = nullptr;
        other.first_band_ = nullptr;
        other.read_operation_count_ = 0;
        other.info_ = RasterInfo();
        other.display_data_ = RasterDisplayData();
    }

    RasterReader& RasterReader::operator=(RasterReader&& other) noexcept {
        if (this != &other) {
            Close();
            dataset_ = other.dataset_;
            first_band_ = other.first_band_;
            read_operation_count_ = other.read_operation_count_;
            info_ = std::move(other.info_);
            display_data_ = std::move(other.display_data_);
            other.dataset_ = nullptr;
            other.first_band_ = nullptr;
            other.read_operation_count_ = 0;
            other.info_ = RasterInfo();
            other.display_data_ = RasterDisplayData();
        }
        return *this;
    }

	OperationResult RasterReader::Open(
        const QString& file_path,
        const RasterOpenOptions& options) {
		Close();

		EnsureGdalInitialized();
		dataset_ = GDALOpenEx(file_path.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY, nullptr, nullptr, nullptr);
		if (dataset_ == nullptr) {
			return OperationResult::Fail("Cannot open raster file: " + file_path);
		}

		GDALDataset* dataset = static_cast<GDALDataset*>(dataset_);
		if (dataset->GetRasterCount() <= 0) {
			char** subdatasets = dataset->GetMetadata("SUBDATASETS");
			if (subdatasets != nullptr) {
				QString first_subdataset;
				for (int index = 0; subdatasets[index] != nullptr; ++index) {
					const QString entry =
						QString::fromUtf8(subdatasets[index]);
					const int equals = entry.indexOf('=');
					const QString key =
						equals >= 0 ? entry.left(equals) : entry;
					if (key.endsWith(QLatin1String("_NAME"))) {
						first_subdataset =
							equals >= 0 ? entry.mid(equals + 1) : QString();
						break;
					}
				}
				CSLDestroy(subdatasets);
				if (!first_subdataset.isEmpty()) {
					Close();
					dataset_ = GDALOpenEx(
						first_subdataset.toUtf8().constData(),
						GDAL_OF_RASTER | GDAL_OF_READONLY,
						nullptr,
						nullptr,
						nullptr);
					if (dataset_ == nullptr) {
						return OperationResult::Fail(
							"Cannot open raster subdataset: " +
							first_subdataset);
					}
					dataset = static_cast<GDALDataset*>(dataset_);
				}
			}
		}

		RasterInfo next_info;
		next_info.file_path = file_path;
		next_info.width = dataset->GetRasterXSize();
		next_info.height = dataset->GetRasterYSize();
		next_info.band_count = dataset->GetRasterCount();

		if (next_info.width <= 0 || next_info.height <= 0) {
			Close();
			return OperationResult::Fail("Raster size is invalid: " + file_path);
		}

		if (next_info.band_count <= 0) {
			Close();
			return OperationResult::Fail("Raster has no bands: " + file_path);
		}

		GDALRasterBand* first_band = dataset->GetRasterBand(1);
		if (first_band == nullptr) {
			Close();
			return OperationResult::Fail("Cannot read first raster band: " + file_path);
		}

		next_info.data_type = first_band->GetRasterDataType();
		next_info.data_type_name = QString::fromUtf8(GDALGetDataTypeName(next_info.data_type));

        const char* projection =
            dataset->GetProjectionRef();

        const QString projection_definition =
            projection == nullptr
            ? QString()
            : QString::fromUtf8(projection);

        next_info.crs_info =
            CrsService::ParseDefinition(
                projection_definition);

        if (!next_info.crs_info.has_crs) {
            next_info.crs_info =
                CrsService::ParseDefinition(
                    QStringLiteral("EPSG:4326"));
            next_info.projection_wkt =
                next_info.crs_info.normalized_wkt;
            next_info.warnings.push_back(
                QStringLiteral(
                    "Raster has no CRS; assumed EPSG:4326 "
                    "pixel coordinates"));
        } else if (!next_info.crs_info.is_parseable ||
                   next_info.crs_info.normalized_wkt
                       .isEmpty()) {
            Close();
            return OperationResult::Fail(
                "Raster CRS is invalid: " + file_path);
        } else {
            next_info.projection_wkt =
                next_info.crs_info.normalized_wkt;
        }

        double raw_geo_transform[6] = {
    0.0, 0.0, 0.0, 0.0, 0.0, 0.0
        };

        if (dataset->GetGeoTransform(
            raw_geo_transform) != CE_None) {
            Close();
            return OperationResult::Fail(
                "Raster has no geotransform: " +
                file_path);
        }

        if (!std::all_of(
                std::begin(raw_geo_transform),
                std::end(raw_geo_transform),
                [](double value) { return std::isfinite(value); })) {
            Close();
            return OperationResult::Fail(
                "Raster geotransform contains a non-finite coefficient");
        }

        double inverse_geo_transform[6] = {};
        if (!GDALInvGeoTransform(
                raw_geo_transform, inverse_geo_transform)) {
            Close();
            return OperationResult::Fail(
                "Raster geotransform is not invertible");
        }

        std::copy(
            std::begin(raw_geo_transform),
            std::end(raw_geo_transform),
            next_info.geo_transform.begin());

        next_info.has_geo_transform = true;

        next_info.extent =
            CalculateExtent(
                next_info.geo_transform,
                next_info.width,
                next_info.height);

        RasterDisplayData next_display_data;
        if (options.build_preview) {
            const OperationResult preview_result =
                BuildRasterPreview(
                    dataset,
                    next_info,
                    &next_display_data.preview);

            if (!preview_result.ok) {
                Close();
                return preview_result;
            }

            next_display_data.extent = {
                next_info.extent.min_x,
                next_info.extent.min_y,
                next_info.extent.max_x,
                next_info.extent.max_y,
            };

            next_display_data.coordinate_system =
                next_info.projection_wkt;

            const double column_scale =
                static_cast<double>(next_info.width) /
                static_cast<double>(
                    next_display_data.preview.width());

            const double row_scale =
                static_cast<double>(next_info.height) /
                static_cast<double>(
                    next_display_data.preview.height());

            const auto& transform =
                next_info.geo_transform;

            next_display_data.image_to_map_transform =
                QTransform(
                    transform[1] * column_scale,
                    transform[4] * column_scale,
                    transform[2] * row_scale,
                    transform[5] * row_scale,
                    transform[0],
                    transform[3]);

            if (!next_display_data
                .image_to_map_transform
                .isInvertible()) {
                Close();
                return OperationResult::Fail(
                    "Raster image-to-map transform is not invertible");
            }
        }

        info_ = std::move(next_info);
        first_band_ = first_band;
        read_operation_count_ = 0;
        display_data_ =
            std::move(next_display_data);

        return OperationResult::Ok(
            "Raster opened successfully");
	}

    void RasterReader::Close() {
        if (dataset_ != nullptr) {
            GDALClose(dataset_);
            dataset_ = nullptr;
        }

        first_band_ = nullptr;
        read_operation_count_ = 0;
        info_ = RasterInfo();
        display_data_ = RasterDisplayData();
    }

	OperationResult RasterReader::PixelToGeo(double column, double row, double* x, double* y) const {
		if (dataset_ == nullptr) {
			return OperationResult::Fail("Raster is not open");
		}
		if (!info_.has_geo_transform) {
			return OperationResult::Fail("Raster has no geotransform");
		}
		if (x == nullptr || y == nullptr) {
			return OperationResult::Fail("Coordinate output is null");
		}

		const std::array<double, 2> coordinate = ApplyGeoTransform(info_.geo_transform, column, row);
		*x = coordinate[0];
		*y = coordinate[1];
		return OperationResult::Ok();
	}

	OperationResult RasterReader::GeoToPixel(double x, double y, double* column, double* row) const {
		if (dataset_ == nullptr) {
			return OperationResult::Fail("Raster is not open");
		}
		if (!info_.has_geo_transform) {
			return OperationResult::Fail("Raster has no geotransform");
		}
		if (column == nullptr || row == nullptr) {
			return OperationResult::Fail("Pixel coordinate output is null");
		}

		std::array<double, 6> inverse_geo_transform;
		if (!GDALInvGeoTransform(info_.geo_transform.data(), inverse_geo_transform.data())) {
			return OperationResult::Fail("Raster geotransform is not invertible");
		}

		const std::array<double, 2> pixel = ApplyGeoTransform(inverse_geo_transform, x, y);
		*column = pixel[0];
		*row = pixel[1];
		return OperationResult::Ok();
	}

	OperationResult RasterReader::GetValue(double x, double y, int* classified_label) const {
		if (dataset_ == nullptr) {
			return OperationResult::Fail("Raster is not open");
		}
		if (classified_label == nullptr) {
			return OperationResult::Fail("Classification value output is null");
		}

		double column = 0.0;
		double row = 0.0;
		const OperationResult coordinate_result = GeoToPixel(x, y, &column, &row);
		if (!coordinate_result.ok) {
			return coordinate_result;
		}
		if (!std::isfinite(column) || !std::isfinite(row)) {
			return OperationResult::Fail("Coordinate is not finite");
		}

		if (column < 0.0 || column >= info_.width || row < 0.0 || row >= info_.height) {
			return OperationResult::Fail("Pixel coordinate is outside raster extent");
		}

		const int pixel_column = static_cast<int>(std::floor(column));
		const int pixel_row = static_cast<int>(std::floor(row));
		return GetPixelValue(pixel_column, pixel_row, classified_label);
	}

    OperationResult RasterReader::GetPixelValue(
        int column,
        int row,
        int* classified_label) const {
        if (classified_label == nullptr) {
            return OperationResult::Fail("Classification value output is null");
        }

        int value = 0;
        bool is_no_data = false;
        const OperationResult result =
            GetPixelValue(column, row, &value, &is_no_data);
        if (!result.ok) {
            return result;
        }
        if (is_no_data) {
            return OperationResult::Fail("Pixel is NoData");
        }
        *classified_label = value;
        return result;
    }

    OperationResult RasterReader::GetPixelValue(
        int column,
        int row,
        int* classified_label,
        bool* is_no_data) const {
        if (dataset_ == nullptr) {
            return OperationResult::Fail("Raster is not open");
        }
        if (classified_label == nullptr) {
            return OperationResult::Fail("Classification value output is null");
        }
        if (column < 0 || column >= info_.width || row < 0 || row >= info_.height) {
            return OperationResult::Fail("Pixel coordinate is outside raster extent");
        }

        int label = 0;
        std::uint8_t no_data = 0;
        const auto result = ReadClassifiedSpan(column, row, 1, nullptr, &label, &no_data);
        if (result.ok) {
            *classified_label = label;
            if (is_no_data != nullptr) {
                *is_no_data = no_data != 0;
            }
        }
        return result;
    }

    OperationResult RasterReader::ReadRow(
        int row,
        std::vector<int>* classified_labels,
        std::vector<std::uint8_t>* is_no_data) const {
        return ReadRowWindow(0, row, info_.width, nullptr, classified_labels, is_no_data);
    }

    OperationResult RasterReader::ReadRowWindow(
        int column, int row, int count, const std::uint8_t* included,
        std::vector<int>* classified_labels, std::vector<std::uint8_t>* is_no_data) const {
        if (dataset_ == nullptr || first_band_ == nullptr) {
            return OperationResult::Fail("Raster is not open");
        }
        if (classified_labels == nullptr || is_no_data == nullptr) {
            return OperationResult::Fail("Raster row output is null");
        }
        if (row < 0 || row >= info_.height) {
            return OperationResult::Fail("Raster row is outside raster extent");
        }

        if (column < 0 || column >= info_.width || count <= 0 || count > info_.width - column) {
            return OperationResult::Fail("Raster row window is outside raster extent");
        }

        std::vector<int> next_labels(static_cast<std::size_t>(count));
        std::vector<std::uint8_t> next_no_data(next_labels.size());
        const auto result = ReadClassifiedSpan(
            column, row, count, included, next_labels.data(), next_no_data.data());
        if (result.ok) {
            *classified_labels = std::move(next_labels);
            *is_no_data = std::move(next_no_data);
        }
        return result;
    }

    OperationResult RasterReader::CollectClassCounts(QMap<int, qint64>* class_counts,
        int max_classes, const std::atomic_bool* cancelled) const {
        if (class_counts == nullptr) {
            return OperationResult::Fail("Class count output is null");
        }
        if (dataset_ == nullptr || first_band_ == nullptr) {
            return OperationResult::Fail("Raster is not open");
        }

        constexpr int kChunkPixels = 64 * 1024;
        QMap<int, qint64> next_counts;
        for (int row = 0; row < info_.height; ++row) {
            for (int column = 0; column < info_.width;) {
                if (cancelled && cancelled->load()) {
                    return OperationResult::Fail(QStringLiteral("已取消分类图扫描。"));
                }
                const int count = std::min(kChunkPixels, info_.width - column);
                std::vector<int> labels;
                std::vector<std::uint8_t> is_no_data;
                const OperationResult result = ReadRowWindow(
                    column, row, count, nullptr, &labels, &is_no_data);
                if (!result.ok) {
                    return result;
                }
                for (int index = 0; index < count; ++index) {
                    if (is_no_data[static_cast<std::size_t>(index)] == 0) {
                        ++next_counts[labels[static_cast<std::size_t>(index)]];
                        if (max_classes > 0 && next_counts.size() > max_classes) {
                            return OperationResult::Fail(QStringLiteral(
                                "有效地类数超过 %1，无法在目标样点上限内覆盖全部地类。请确认选择了分类栅格。").arg(max_classes));
                        }
                    }
                }
                column += count;
            }
        }

        *class_counts = std::move(next_counts);
        return OperationResult::Ok();
    }

    QMap<int, QColor> RasterReader::EmbeddedClassColors() const {
        QMap<int, QColor> colors;
        auto* band = static_cast<GDALRasterBand*>(first_band_);
        if (dataset_ == nullptr || band == nullptr) {
            return colors;
        }

        const GDALColorTable* color_table = band->GetColorTable();
        if (color_table == nullptr) {
            return colors;
        }

        const int entry_count = color_table->GetColorEntryCount();
        for (int code = 0; code < entry_count; ++code) {
            const GDALColorEntry* entry = color_table->GetColorEntry(code);
            if (entry == nullptr) {
                continue;
            }
            colors.insert(
                code,
                QColor(
                    std::clamp(static_cast<int>(entry->c1), 0, 255),
                    std::clamp(static_cast<int>(entry->c2), 0, 255),
                    std::clamp(static_cast<int>(entry->c3), 0, 255),
                    std::clamp(static_cast<int>(entry->c4), 0, 255)));
        }
        return colors;
    }

    OperationResult RasterReader::ApplyClassPalette(const QMap<int, QColor>& palette) {
        if (dataset_ == nullptr || first_band_ == nullptr) {
            return OperationResult::Fail("Raster is not open");
        }
        if (display_data_.preview.isNull()) {
            return OperationResult::Fail("Raster preview is not initialized");
        }

        const int preview_width = display_data_.preview.width();
        const int preview_height = display_data_.preview.height();
        if (preview_width <= 0 || preview_height <= 0 ||
            info_.width <= 0 || info_.height <= 0) {
            return OperationResult::Fail("Raster preview dimensions are invalid");
        }

        auto* band = static_cast<GDALRasterBand*>(first_band_);
        if (band == nullptr) {
            return OperationResult::Fail("Cannot read first raster band");
        }
        if (GDALDataTypeIsComplex(band->GetRasterDataType())) {
            return OperationResult::Fail("Classification raster must contain real values");
        }

        const std::size_t pixel_count =
            static_cast<std::size_t>(preview_width) *
            static_cast<std::size_t>(preview_height);
        if (pixel_count > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            return OperationResult::Fail("Raster preview is too large");
        }

        std::vector<int> labels(pixel_count, 0);
        std::vector<std::uint8_t> is_no_data(pixel_count, 255);
        if (!(band->GetMaskFlags() & GMF_ALL_VALID)) {
            auto* mask_band = band->GetMaskBand();
            if (mask_band == nullptr) {
                return OperationResult::Fail("Cannot access raster validity mask");
            }
            if (mask_band->RasterIO(
                    GF_Read, 0, 0, info_.width, info_.height,
                    is_no_data.data(), preview_width, preview_height,
                    GDT_Byte, 0, 0, nullptr) != CE_None) {
                return OperationResult::Fail(
                    "Cannot read raster validity mask for classification preview");
            }
        }

        const auto read_values =
            [&](auto* raw, GDALDataType buffer_type, auto no_data,
                bool has_no_data) -> OperationResult {
                if (band->RasterIO(
                        GF_Read, 0, 0, info_.width, info_.height,
                        raw, preview_width, preview_height,
                        buffer_type, 0, 0, nullptr) != CE_None) {
                    return OperationResult::Fail(
                        "Cannot read raster classification values for preview");
                }
                return DecodeClassifiedSpan(
                    raw, static_cast<int>(pixel_count), no_data, has_no_data,
                    nullptr, labels.data(), is_no_data.data());
            };

        const GDALDataType type = band->GetRasterDataType();
        int has_no_data = 0;
        OperationResult decode_result;
        if (type == GDT_Int64) {
            const auto no_data = band->GetNoDataValueAsInt64(&has_no_data);
            std::vector<std::int64_t> raw(pixel_count);
            decode_result = read_values(
                raw.data(), GDT_Int64, no_data, has_no_data != 0);
        } else if (type == GDT_UInt64) {
            const auto no_data = band->GetNoDataValueAsUInt64(&has_no_data);
            std::vector<std::uint64_t> raw(pixel_count);
            decode_result = read_values(
                raw.data(), GDT_UInt64, no_data, has_no_data != 0);
        } else {
            const double no_data = band->GetNoDataValue(&has_no_data);
            std::vector<double> raw(pixel_count);
            decode_result = read_values(
                raw.data(), GDT_Float64, no_data, has_no_data != 0);
        }
        if (!decode_result.ok) {
            return decode_result;
        }

        QImage next_preview(
            preview_width, preview_height, QImage::Format_ARGB32);
        if (next_preview.isNull()) {
            return OperationResult::Fail("Cannot allocate raster preview image");
        }
        next_preview.fill(Qt::transparent);

        for (int row = 0; row < preview_height; ++row) {
            auto* output_row =
                reinterpret_cast<QRgb*>(next_preview.scanLine(row));
            for (int column = 0; column < preview_width; ++column) {
                const std::size_t index =
                    static_cast<std::size_t>(row) *
                        static_cast<std::size_t>(preview_width) +
                    static_cast<std::size_t>(column);
                if (is_no_data[index] != 0) {
                    continue;
                }
                const auto color = palette.constFind(labels[index]);
                if (color == palette.constEnd() || !color.value().isValid()) {
                    continue;
                }
                output_row[column] = color.value().rgba();
            }
        }

        display_data_.preview = std::move(next_preview);
        return OperationResult::Ok();
    }

    OperationResult RasterReader::ReadClassifiedSpan(
        int column, int row, int count, const std::uint8_t* included,
        int* labels, std::uint8_t* mask) const {
        auto* band = static_cast<GDALRasterBand*>(first_band_);
        if (band == nullptr) {
            return OperationResult::Fail("Cannot read first raster band");
        }
        const GDALDataType type = band->GetRasterDataType();
        if (GDALDataTypeIsComplex(type)) {
            return OperationResult::Fail("Classification raster must contain real values");
        }
        std::fill_n(mask, count, 255);
        if (!(band->GetMaskFlags() & GMF_ALL_VALID)) {
            auto* mask_band = band->GetMaskBand();
            if (mask_band == nullptr) {
                return OperationResult::Fail("Cannot access raster validity mask");
            }
            ++read_operation_count_;
            if (mask_band->RasterIO(GF_Read, column, row, count, 1,
                    mask, count, 1, GDT_Byte, 0, 0, nullptr) != CE_None) {
                return OperationResult::Fail("Cannot read raster validity mask");
            }
        }

        const auto read = [&](auto* raw, GDALDataType buffer_type, auto no_data, bool has_no_data) {
            ++read_operation_count_;
            if (band->RasterIO(GF_Read, column, row, count, 1,
                    raw, count, 1, buffer_type, 0, 0, nullptr) != CE_None) {
                return OperationResult::Fail("Cannot read raster classification values");
            }
            return DecodeClassifiedSpan(raw, count, no_data, has_no_data, included, labels, mask);
        };
        int has_no_data = 0;
        if (type == GDT_Int64) {
            const auto no_data = band->GetNoDataValueAsInt64(&has_no_data);
            std::vector<std::int64_t> raw(count);
            return read(raw.data(), GDT_Int64, no_data, has_no_data != 0);
        }
        if (type == GDT_UInt64) {
            const auto no_data = band->GetNoDataValueAsUInt64(&has_no_data);
            std::vector<std::uint64_t> raw(count);
            return read(raw.data(), GDT_UInt64, no_data, has_no_data != 0);
        }
        const double no_data = band->GetNoDataValue(&has_no_data);
        if (!GDALDataTypeIsConversionLossy(type, GDT_Int32)) {
            return read(labels, GDT_Int32, no_data, has_no_data != 0);
        }
        std::vector<double> raw(count);
        return read(raw.data(), GDT_Float64, no_data, has_no_data != 0);
    }

    void RasterReader::ResetReadOperationCount() const {
        read_operation_count_ = 0;
    }

    long long RasterReader::ReadOperationCount() const {
        return read_operation_count_;
    }

	bool RasterReader::IsOpen() const {
		return dataset_ != nullptr;
	}

	const RasterInfo& RasterReader::info() const {
		return info_;
	}

    const RasterDisplayData&
        RasterReader::display_data() const {
        return display_data_;
    }

}  // namespace sampling
