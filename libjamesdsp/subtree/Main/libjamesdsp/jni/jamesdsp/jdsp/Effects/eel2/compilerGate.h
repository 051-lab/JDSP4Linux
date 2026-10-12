#ifndef JDSP_COMPILER_GATE_H
#define JDSP_COMPILER_GATE_H
/* Private compiler ownership, not a VM execution or lifetime lock.
 * Every successful entry (including nested entry) requires a leave.
 * Never surround user execution or worker joins with this gate. */
void JDSPCompilerGateEnter(void);
void JDSPCompilerGateLeave(void);
#ifdef JDSP_TEST_HOOKS
/* Set/clear only at quiescence; callbacks run under outermost ownership. */
void JDSPCompilerGateSetObserverForTests(void (*observer)(int entered, void *context), void *context);
int JDSPCompilerGateTryEnterForTests(void);
#endif
#endif
