QT += core gui widgets
CONFIG += c++17 no_batch
CONFIG -= app_bundle
QMAKE_CXXFLAGS += /utf-8

TARGET = remote_sampling_validator
TEMPLATE = app

VCPKG_ROOT = D:/vcpkg
VCPKG_INSTALLED = $$VCPKG_ROOT/installed/x64-windows

INCLUDEPATH += .
INCLUDEPATH += $$VCPKG_INSTALLED/include

LIBS += -L$$VCPKG_INSTALLED/lib
LIBS += -lgdal
LIBS += -lproj

SOURCES += \
    src/app/main.cc \
    src/ui/remote_sampling_validator.cc \
    src/ui/map_canvas.cc \
    src/core/core_types.cc \
    src/core/environment_checker.cc

HEADERS += \
    src/ui/remote_sampling_validator.h \
    src/ui/map_canvas.h \
    stdafx.h \
    src/core/core_types.h \
    src/core/environment_checker.h

FORMS += src/ui/remote_sampling_validator.ui
RESOURCES += src/resources/remote_sampling_validator.qrc
