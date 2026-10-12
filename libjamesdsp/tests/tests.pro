isEmpty(DSP_LIB_DIR): DSP_LIB_DIR = $$clean_path($$OUT_PWD/..)
TEMPLATE = app
TARGET = liveprog_runtime_test
CONFIG += console
CONFIG -= app_bundle
CONFIG += sanitizer sanitize_address sanitize_undefined
DEFINES += JDSP_TEST_HOOKS

QT += core

INCLUDEPATH += $$PWD/../subtree/Main/libjamesdsp/jni/jamesdsp/jdsp
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl -lpthread

SOURCES += liveprog_runtime_test.c

INCLUDEPATH += $$PWD/..
