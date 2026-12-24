#pragma once

#include <nexus.h>

/*
What Concordia's test programs share. Each program is one translation unit, so
each has its own failure count.
*/

static int c_test_failures = 0;

static NEXUS_MAYBE_UNUSED void c_test_failure_report(const char *file, int line, const char *condition) {
  NexusError *error;

  error = nexus_stdio_stderr_write_formatted("%s:%d: %s\n", file, line, condition);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  c_test_failures++;
}

#define C_TEST_REQUIRE(condition)                                                                                                                    \
  do {                                                                                                                                               \
    if (!(condition)) {                                                                                                                              \
      c_test_failure_report(__FILE__, __LINE__, #condition);                                                                                         \
    }                                                                                                                                                \
  } while (0)

/* Summary: stops the program on an error that no test expects. */
static NEXUS_MAYBE_UNUSED void c_test_succeed(NexusError *error) {
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }
}

/* Summary: directory, then relative, as a path. */
static NEXUS_MAYBE_UNUSED NexusPath c_test_path(const NexusPath *directory, const char *relative) {
  NexusPath path = *directory;

  nexus_filesystem_path_join(&path, relative);

  return path;
}

static NEXUS_MAYBE_UNUSED void c_test_file_write(const NexusPath *directory, const char *relative, const char *text) {
  NexusPath path = c_test_path(directory, relative);

  c_test_succeed(nexus_filesystem_text_write(&path, text, nexus_strings_string_length_get(text)));
}
