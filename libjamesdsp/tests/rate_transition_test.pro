isEmpty(DSP_LIB_DIR): DSP_LIB_DIR = $$clean_path($$OUT_PWD/..)
QT += core
CONFIG += console c11
contains(CONFIG, DEBUG_TSAN) {
    QMAKE_CFLAGS += -fsanitize=thread -fno-omit-frame-pointer
    QMAKE_LFLAGS += -fsanitize=thread
} else {
    CONFIG += sanitizer sanitize_address sanitize_undefined
}
TEMPLATE = app
TARGET = rate_transition_test
DEFINES += JDSP_TEST_HOOKS
INCLUDEPATH += .. ../subtree/Main/libjamesdsp/jni/jamesdsp/jdsp
SOURCES += rate_transition_test.c
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl
