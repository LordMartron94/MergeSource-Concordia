#pragma once

#include <nexus.h>
#include <proteus_plugin_api.h>

/* What the session tests' host offers its plugins: it keeps what they report. */
#define C_TEST_JOURNAL_FUNCTIONS(F, I) F(I, void, note, const char *, event)
PROTEUS_INTERFACE_DEFINE(CTestJournal, "test.journal", 1, 0, C_TEST_JOURNAL_FUNCTIONS, PROTEUS_NO_TYPES)

/* What one plugin provides and another requires; no host here declares it. */
#define C_TEST_GREETING_FUNCTIONS(F, I) F(I, int32, build)
PROTEUS_INTERFACE_DEFINE(CTestGreeting, "test.greeting", 1, 0, C_TEST_GREETING_FUNCTIONS, PROTEUS_NO_TYPES)

/* How the host sees through a consumer: the build of its greeting's provider, or -1. */
#define C_TEST_PROBE_FUNCTIONS(F, I) F(I, int32, greeting_build)
PROTEUS_INTERFACE_DEFINE(CTestProbe, "test.probe", 1, 0, C_TEST_PROBE_FUNCTIONS, PROTEUS_NO_TYPES)

/* Exported by the test program; every test plugin's constructor calls it. */
extern void c_session_tests_mark(void);

/* How the host asks a reader to report one value: its text, or "none". */
#define C_TEST_READER_FUNCTIONS(F, I) F(I, void, report, const char *, type, const char *, record, const char *, field)
PROTEUS_INTERFACE_DEFINE(CTestReader, "test.reader", 1, 0, C_TEST_READER_FUNCTIONS, PROTEUS_NO_TYPES)
