QT += core gui widgets
CONFIG += c++17 no_batch
CONFIG -= app_bundle
QMAKE_CXXFLAGS += /utf-8

TARGET = remote_sampling_validator
TEMPLATE = app

VCPKG_ROOT = D:/vcpkg
VCPKG_INSTALLED = $$(LOCALAPPDATA)/vcpkg/remote_sampling_validator/x64-windows-v142

INCLUDEPATH += .
INCLUDEPATH += $$VCPKG_INSTALLED/include

CONFIG(debug, debug|release) {
    LIBS += -L$$VCPKG_INSTALLED/debug/lib
} else {
    LIBS += -L$$VCPKG_INSTALLED/lib
}
LIBS += -lgdal
LIBS += -lproj

SOURCES += \
    src/app/main.cc \
    src/ui/remote_sampling_validator.cc \
    src/ui/map_canvas.cc \
    src/core/batch_sampler.cc \
    src/core/cluster_layer.cc \
    src/core/cluster_sampling.cc \
    src/core/core_types.cc \
    src/core/data_service.cc \
    src/core/environment_checker.cc \
    src/core/project_file.cc \
    src/core/raster_reader.cc \
    src/core/sample_io.cc \
    src/core/sampling_engine.cc \
    src/core/sampling_factory.cc \
    src/core/simple_random_sampling.cc \
    src/core/strata_layer.cc \
    src/core/stratified_sampling.cc \
    src/core/systematic_sampling.cc \
    src/core/vector_reader.cc

HEADERS += \
    src/ui/remote_sampling_validator.h \
    src/ui/map_canvas.h \
    stdafx.h \
    src/core/batch_sampler.h \
    src/core/cluster_layer.h \
    src/core/cluster_sampling.h \
    src/core/core_types.h \
    src/core/data_service.h \
    src/core/environment_checker.h \
    src/core/map_display_types.h \
    src/core/project_file.h \
    src/core/raster_reader.h \
    src/core/sample_io.h \
    src/core/sampling_engine.h \
    src/core/sampling_factory.h \
    src/core/simple_random_sampling.h \
    src/core/strata_layer.h \
    src/core/stratified_sampling.h \
    src/core/systematic_sampling.h \
    src/core/vector_reader.h

FORMS += src/ui/remote_sampling_validator.ui
RESOURCES += src/resources/remote_sampling_validator.qrc
