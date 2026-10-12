isEmpty(DSP_LIB_DIR): DSP_LIB_DIR = $$clean_path($$OUT_PWD/..)
TARGET = liveprog_publication_test
TEMPLATE = app
CONFIG += console c++17
CONFIG -= app_bundle
DEFINES += JDSP_TEST_HOOKS
INCLUDEPATH += $$PWD/../subtree/Main/libjamesdsp/jni/jamesdsp/jdsp
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl -lpthread
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a
SOURCES += liveprog_publication_test.cpp

QT = core testlib
DEFINES += NDEBUG
INCLUDEPATH += $$PWD/.. $$PWD/../../src/audio/base
include($$PWD/../../src/audio/base/LiveprogControl.pri)
QMAKE_CXXFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
QMAKE_LFLAGS += -fsanitize=address,undefined
