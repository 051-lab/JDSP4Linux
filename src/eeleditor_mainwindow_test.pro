# Full application UI with a test-local hardware-facing service.
include(src.pro)
SOURCES -= main.cpp
SOURCES += $$PWD/tests/eeleditor_host_test.cpp
TARGET = eeleditor_mainwindow_test
QT += testlib
DEFINES += JDSP_TEST_HOOKS EELEDITOR_TEST_HOOKS MAINWINDOW_TEST NDEBUG
isEmpty(DSP_LIB_DIR): error("DSP_LIB_DIR requires qualified native archive")
isEmpty(EELEDITOR_SOURCE_DIR): error("EELEDITOR_SOURCE_DIR requires matching editor candidate")
for(item, SOURCES): contains(item, .*/subprojects/EELEditor/.*): SOURCES -= $$item
for(item, HEADERS): contains(item, .*/subprojects/EELEditor/.*): HEADERS -= $$item
for(item, FORMS): contains(item, .*/subprojects/EELEditor/.*): FORMS -= $$item
for(item, RESOURCES): contains(item, .*/subprojects/EELEditor/.*): RESOURCES -= $$item
for(item, INCLUDEPATH): contains(item, .*/subprojects/EELEditor/.*): INCLUDEPATH -= $$item
for(item, DEPENDPATH): contains(item, .*/subprojects/EELEditor/.*): DEPENDPATH -= $$item
include($$EELEDITOR_SOURCE_DIR/src/EELEditor.pri)
INCLUDEPATH += $$PWD
LIBS -= -L$$OUT_PWD/../libjamesdsp -llibjamesdsp
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -lpthread -lxcb
PRE_TARGETDEPS -= $$OUT_PWD/../libjamesdsp/liblibjamesdsp.a
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a
QMAKE_CFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
QMAKE_LFLAGS += -fsanitize=address,undefined
