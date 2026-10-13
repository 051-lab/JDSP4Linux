TEMPLATE = subdirs

SUBDIRS += \
    libjamesdsp \
    src

contains(CONFIG, BUILD_NATIVE_TESTS) {
    !contains(DEFINES, JDSP_TEST_HOOKS): error("BUILD_NATIVE_TESTS requires DEFINES+=JDSP_TEST_HOOKS")
    SUBDIRS += liveprog_tests
    liveprog_tests.subdir = libjamesdsp/tests
    liveprog_tests.depends = libjamesdsp
}
src.depends = libjamesdsp
