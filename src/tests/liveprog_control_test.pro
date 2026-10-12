TEMPLATE = app
TARGET = liveprog_control_test
QT = core testlib
CONFIG += console c++17
CONFIG -= app_bundle
DEFINES += NDEBUG JDSP_TEST_HOOKS
isEmpty(DSP_LIB_DIR): error("DSP_LIB_DIR required")
INCLUDEPATH += $$PWD/../audio/base $$PWD/../../libjamesdsp $$PWD/../../libjamesdsp/subtree/Main/libjamesdsp/jni/jamesdsp/jdsp
SOURCES += $$PWD/liveprog_control_test.cpp
HEADERS += $$PWD/../audio/base/LiveprogControl.h $$PWD/../audio/base/LiveprogCompletion.h
SOURCES += $$PWD/../audio/base/LiveprogControl.cpp
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl -lpthread
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a
QMAKE_CXXFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
QMAKE_LFLAGS += -fsanitize=address,undefined
