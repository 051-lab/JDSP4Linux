#ifndef JDSP_EEL_BYTECODE_ACCESS_H
#define JDSP_EEL_BYTECODE_ACCESS_H
/* Include after ns-eel.h supplies EEL_BC_TYPE and INT_PTR.
 * Bytecode operands and byte stack entries are not naturally aligned. */
#include <string.h>
typedef float (*eel_bc_fn1)(float);
typedef float (*eel_bc_fn2)(float, float);
typedef float *(*eel_bc_generic_p1)(void *, float *);
typedef float *(*eel_bc_generic_p2)(void *, float *, float *);
typedef float *(*eel_bc_generic_p3)(void *, float *, float *, float *);
typedef float (*eel_bc_generic_f1)(void *, float *);
typedef float (*eel_bc_generic_f2)(void *, float *, float *);
typedef float (*eel_bc_generic_f3)(void *, float *, float *, float *);
static inline EEL_BC_TYPE eel_bc_read_opcode(const void *address) {
    EEL_BC_TYPE value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_opcode(void *address, EEL_BC_TYPE value) {
    memcpy(address, &value, sizeof(value));
}
static inline INT_PTR eel_bc_read_intptr(const void *address) {
    INT_PTR value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_intptr(void *address, INT_PTR value) {
    memcpy(address, &value, sizeof(value));
}
static inline int32_t eel_bc_read_i32(const void *address) {
    int32_t value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_i32(void *address, int32_t value) {
    memcpy(address, &value, sizeof(value));
}
static inline float eel_bc_read_float(const void *address) {
    float value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_float(void *address, float value) {
    memcpy(address, &value, sizeof(value));
}
static inline float * eel_bc_read_float_ptr(const void *address) {
    float * value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_float_ptr(void *address, float * value) {
    memcpy(address, &value, sizeof(value));
}
static inline void * eel_bc_read_void_ptr(const void *address) {
    void * value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_void_ptr(void *address, void * value) {
    memcpy(address, &value, sizeof(value));
}
static inline char * eel_bc_read_char_ptr(const void *address) {
    char * value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_char_ptr(void *address, char * value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_fn1 eel_bc_read_fn1(const void *address) {
    eel_bc_fn1 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_fn1(void *address, eel_bc_fn1 value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_fn2 eel_bc_read_fn2(const void *address) {
    eel_bc_fn2 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_fn2(void *address, eel_bc_fn2 value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_generic_p1 eel_bc_read_generic_p1(const void *address) {
    eel_bc_generic_p1 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_generic_p1(void *address, eel_bc_generic_p1 value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_generic_p2 eel_bc_read_generic_p2(const void *address) {
    eel_bc_generic_p2 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_generic_p2(void *address, eel_bc_generic_p2 value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_generic_p3 eel_bc_read_generic_p3(const void *address) {
    eel_bc_generic_p3 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_generic_p3(void *address, eel_bc_generic_p3 value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_generic_f1 eel_bc_read_generic_f1(const void *address) {
    eel_bc_generic_f1 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_generic_f1(void *address, eel_bc_generic_f1 value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_generic_f2 eel_bc_read_generic_f2(const void *address) {
    eel_bc_generic_f2 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_generic_f2(void *address, eel_bc_generic_f2 value) {
    memcpy(address, &value, sizeof(value));
}
static inline eel_bc_generic_f3 eel_bc_read_generic_f3(const void *address) {
    eel_bc_generic_f3 value; memcpy(&value, address, sizeof(value)); return value;
}
static inline void eel_bc_write_generic_f3(void *address, eel_bc_generic_f3 value) {
    memcpy(address, &value, sizeof(value));
}
#endif
