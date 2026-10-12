isEmpty(DSP_LIB_DIR): DSP_LIB_DIR = $$clean_path($$OUT_PWD/..)
TEMPLATE = app
TARGET = liveprog_reload_lock_test
CONFIG += console sanitizer sanitize_address sanitize_undefined
CONFIG -= app_bundle
DEFINES += JDSP_TEST_HOOKS
QMAKE_CFLAGS += -std=c11 -D_DEFAULT_SOURCE

INCLUDEPATH += $$PWD/../subtree/Main/libjamesdsp/jni/jamesdsp/jdsp
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl -lpthread
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a

SOURCES += liveprog_reload_lock_test.c

INCLUDEPATH += $$PWD/..
