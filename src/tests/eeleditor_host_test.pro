TEMPLATE = app
TARGET = eeleditor_host_test
QT += core gui widgets testlib dbus xml network
CONFIG += console c++20 link_pkgconfig
CONFIG -= app_bundle
DEFINES += HAS_JDSP_DRIVER JDSP_TEST_HOOKS EELEDITOR_TEST_HOOKS NDEBUG
PKGCONFIG += glib-2.0 gobject-2.0 libpipewire-0.3 libspa-0.2
isEmpty(DSP_LIB_DIR): error("DSP_LIB_DIR requires qualified native archive")
isEmpty(EELEDITOR_SOURCE_DIR): error("EELEDITOR_SOURCE_DIR requires matching editor candidate")
INCLUDEPATH += $$PWD/../audio/pipewire $$PWD/.. $$PWD/../audio/base $$PWD/../../libjamesdsp $$PWD/../../libjamesdsp/subtree/Main/libjamesdsp/jni/jamesdsp/jdsp
SOURCES += $$PWD/eeleditor_host_test.cpp $$PWD/../audio/base/DspHost.cpp $$PWD/../audio/base/BenchmarkWorker.cpp $$PWD/../audio/base/Utils.cpp \
 $$PWD/../config/AppConfig.cpp $$PWD/../config/ConfigContainer.cpp $$PWD/../config/ConfigIO.cpp $$PWD/../utils/Log.cpp $$PWD/../utils/AutoStartManager.cpp \
 $$PWD/../data/PresetManager.cpp $$PWD/../data/SafeFileOperations.cpp $$PWD/../data/model/PresetListModel.cpp \
 $$PWD/../data/model/RouteListModel.cpp $$PWD/../data/model/PresetRuleTableModel.cpp
HEADERS += $$PWD/../audio/base/IAppManager.h $$PWD/../utils/AutoStartManager.h $$PWD/../audio/base/IAudioService.h $$PWD/../audio/base/DspHost.h $$PWD/../audio/base/BenchmarkWorker.h \
 $$PWD/../config/AppConfig.h $$PWD/../config/DspConfig.h $$PWD/../data/PresetManager.h $$PWD/../data/model/PresetListModel.h \
 $$PWD/../data/model/RouteListModel.h $$PWD/../data/model/PresetRuleTableModel.h
include($$PWD/../audio/base/LiveprogControl.pri)
include($$EELEDITOR_SOURCE_DIR/src/EELEditor.pri)
RESOURCES += $$PWD/../../resources/resources.qrc
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl -lpthread -lxcb
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a
QMAKE_CXXFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
QMAKE_LFLAGS += -fsanitize=address,undefined
