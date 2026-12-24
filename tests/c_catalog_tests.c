#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

#define C_TEST_MANIFEST "{\"concordia\":1,\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.2.3\"}"

/* Summary: a package is added and listed. */
static void c_test_package_add(const NexusPath *root, NexusDataArena *arena) {
  ConcordiaTrust          trust = {NULL, 0U, TRUE};
  ConcordiaCatalog       *catalog;
  const ConcordiaPackage *package;
  NexusPath               directory;

  directory = c_test_path(root, "base");
  c_test_file_write(&directory, "concordia.json", C_TEST_MANIFEST);

  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_package_add(catalog, &directory, &trust));

  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 0U);
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);

  if (concordia_catalog_package_count(catalog) != 1U) {
    return;
  }

  package = concordia_catalog_package_get(catalog, 0U);
  C_TEST_REQUIRE(nexus_strings_string_equals(package->identifier, "base"));
  C_TEST_REQUIRE(nexus_strings_string_equals(package->name, "Base"));
  C_TEST_REQUIRE(package->version == nexus_version_pack(0, 1, 2, 3));
  C_TEST_REQUIRE(!package->has_binary && !package->is_signed);
  C_TEST_REQUIRE(nexus_strings_string_equals(nexus_json_member_text_get(package->manifest, "id"), "base"));
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  c_test_succeed(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_package_add(&root, &arena);

  c_test_succeed(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
