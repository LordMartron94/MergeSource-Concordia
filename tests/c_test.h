#pragma once

#include <nexus.h>

/*
What Concordia's test programs share. Each program is one translation unit, so
each has its own failure count.
*/

static int c_test_failures = 0;

#define C_TEST_COUNT(array) ((uint32)(NEXUS_SIZEOF(array) / NEXUS_SIZEOF((array)[0])))

#define C_TEST_MANIFEST_FILE  "concordia.json"
#define C_TEST_SIGNATURE_FILE "concordia.sig"

/* The key the tests seal with. */
static NEXUS_MAYBE_UNUSED const byte c_test_seed[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE] = {1U};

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

/* Summary: directory, then relative, as a path. */
static NEXUS_MAYBE_UNUSED NexusPath c_test_path(const NexusPath *directory, const char *relative) {
  NexusPath path = *directory;

  nexus_filesystem_path_join(&path, relative);

  return path;
}

static NEXUS_MAYBE_UNUSED void c_test_file_write(const NexusPath *directory, const char *relative, const char *text) {
  NexusPath path = c_test_path(directory, relative);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_text_write(&path, text, nexus_strings_string_length_get(text)));
}

#define C_TEST_MANIFEST_SIZE 1024U

/* One package of a set; members is what follows "version" in its manifest, or "". */
typedef struct CTestPackage {
  const char *identifier;
  const char *version;
  const char *members;
} CTestPackage;

/* Summary: writes the manifest of a package without a binary into directory; members follows "version", or is "". */
static NEXUS_MAYBE_UNUSED void c_test_manifest_write(const NexusPath *directory, const char *identifier, const char *name, const char *version,
                                                     const char *members) {
  char manifest[C_TEST_MANIFEST_SIZE];

  (void)nexus_strings_string_format_with_truncation(manifest, NEXUS_SIZEOF(manifest),
                                                    "{\"concordia\":1,\"id\":\"%s\",\"name\":\"%s\",\"version\":\"%s\"%s%s}", identifier, name,
                                                    version, members[0] == '\0' ? "" : ",", members);
  c_test_file_write(directory, C_TEST_MANIFEST_FILE, manifest);
}

/* Summary: writes the package into its own directory below root and returns that directory. */
static NEXUS_MAYBE_UNUSED NexusPath c_test_members_write(const NexusPath *root, const CTestPackage *package) {
  char      name[256];
  NexusPath directory;

  (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), "%s-%s", package->identifier, package->version);
  directory = c_test_path(root, name);
  c_test_manifest_write(&directory, package->identifier, "N", package->version, package->members);

  return directory;
}

/* Summary: a number below bound. */
static NEXUS_MAYBE_UNUSED uint32 c_test_random(NexusRandomGenerator *generator, uint32 bound) {
  uint32 value = 0U;

  NEXUS_PROGRAM_CHECK(nexus_random_generator_uint32_bounded_get(generator, bound, &value));

  return value;
}
