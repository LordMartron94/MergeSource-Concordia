#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

#define C_TEST_HEAD "\"concordia\":1,\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.2.3\""

/* Summary: a memory package is listed without a directory, from copies of what was given. */
static void c_test_memory_add(NexusDataArena *arena) {
  ConcordiaCatalog       *catalog;
  const ConcordiaPackage *package;
  char                    manifest[] = "{" C_TEST_HEAD "}";
  char                    patches[]  = "[]";

  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_memory_add(catalog, manifest, patches));
  nexus_memory_bytes_clear(manifest, NEXUS_SIZEOF(manifest) - 1U);

  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 0U);
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);

  if (concordia_catalog_package_count(catalog) != 1U) {
    return;
  }

  package = concordia_catalog_package_get(catalog, 0U);
  C_TEST_REQUIRE(nexus_strings_string_equals(package->identifier, "base"));
  C_TEST_REQUIRE(nexus_strings_string_equals(package->name, "Base"));
  C_TEST_REQUIRE(package->version == nexus_version_pack(0, 1, 2, 3));
  C_TEST_REQUIRE(package->directory == NULL);
  C_TEST_REQUIRE(!package->has_binary && !package->is_signed);
  C_TEST_REQUIRE(nexus_strings_string_equals(nexus_json_member_text_get(package->manifest, "name"), "Base"));

  /* A second copy is a duplicate, also without a directory to name. */
  c_test_succeed(concordia_catalog_memory_add(catalog, "{" C_TEST_HEAD "}", NULL));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 1U);
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).items[0].kind == CIK_DUPLICATE);
}

typedef struct CTestManifest {
  const char *text;
  const char *fault;
  int         line;
} CTestManifest;

/* Summary: a bad in-memory manifest is an issue that says what is wrong. */
static void c_test_memory_refused(NexusDataArena *arena) {
  static const CTestManifest cases[] = {{"{", "not valid JSON", __LINE__},
                                        {"[]", "not an object", __LINE__},
                                        {"{" C_TEST_HEAD ",\"colour\":1}", "unknown member \"colour\"", __LINE__},
                                        {"{" C_TEST_HEAD ",\"binary\":\"a.so\"}", "\"a.so\" is not among \"files\"", __LINE__},
                                        {"{" C_TEST_HEAD ",\"patches\":[\"a.json\"]}", "\"a.json\" is not among \"files\"", __LINE__},
                                        {"{" C_TEST_HEAD ",\"files\":{\"a\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}",
                                         "\"a\" is missing", __LINE__}};

  ConcordiaCatalog *catalog;
  ConcordiaIssues   issues;
  uint32            i;

  for (i = 0U; i < NEXUS_SIZEOF(cases) / NEXUS_SIZEOF(cases[0]); i++) {
    catalog = concordia_catalog_create(arena);
    c_test_succeed(concordia_catalog_memory_add(catalog, cases[i].text, NULL));
    issues = concordia_catalog_issues_get(catalog);

    if (concordia_catalog_package_count(catalog) != 0U || issues.count != 1U || issues.items[0].kind != CIK_REJECTED_MANIFEST ||
        issues.items[0].package == NULL || nexus_strings_string_find(issues.items[0].detail, cases[i].fault) == NULL) {
      c_test_failure_report(__FILE__, cases[i].line, cases[i].fault);
    }
  }
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  c_test_succeed(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_memory_add(&arena);
  c_test_memory_refused(&arena);

  c_test_succeed(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
