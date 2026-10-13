TEMPLATE = app
TARGET = eeleditor_workflow_test
CONFIG += console c++17
CONFIG -= app_bundle
QT += core gui widgets testlib

isEmpty(EELEDITOR_SOURCE_DIR): EELEDITOR_SOURCE_DIR = $$PWD/../subprojects/EELEditor
INCLUDEPATH += $$EELEDITOR_SOURCE_DIR/src \
    $$EELEDITOR_SOURCE_DIR/3rdparty/QCodeEditor/include \
    $$EELEDITOR_SOURCE_DIR/3rdparty/docking-system/src

SOURCES += eeleditor_workflow_test.cpp

isEmpty(EELEDITOR_LIB_DIR): error("EELEDITOR_LIB_DIR requires the matching built editor candidate")
!exists($$EELEDITOR_LIB_DIR/libeeleditor.a): error("Missing matching libeeleditor.a in EELEDITOR_LIB_DIR")
LIBS += -L$$EELEDITOR_LIB_DIR -leeleditor
LIBS += -lxcb
QMAKE_CXXFLAGS += -fsanitize=address,undefined -fno-omit-frame-pointer
QMAKE_LFLAGS += -fsanitize=address,undefined
DEFINES += EELEDITOR_TEST_HOOKS NDEBUG
QMAKE_CXXFLAGS += -fno-sanitize-recover=all -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
