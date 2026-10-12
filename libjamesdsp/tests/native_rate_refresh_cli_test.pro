isEmpty(DSP_LIB_DIR): DSP_LIB_DIR = $$clean_path($$OUT_PWD/..)
TEMPLATE = app
TARGET = native_rate_refresh_cli_test
CONFIG += console sanitizer sanitize_address sanitize_undefined
CONFIG -= app_bundle

QT += core
DEFINES += JDSP_TEST_HOOKS

INCLUDEPATH += $$PWD/../subtree/Main/libjamesdsp/jni/jamesdsp/jdsp
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl -lpthread
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a

SOURCES += native_rate_refresh_cli_test.c

INCLUDEPATH += $$PWD/..
