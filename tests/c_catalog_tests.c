#include <unistd.h> /* symlink: Nexus cannot make a link */

#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

#define C_TEST_DIGEST   "0000000000000000000000000000000000000000000000000000000000000000"
#define C_TEST_DATA     "data"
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

/*
Summary: writes files into a new directory below root, adds it and requires one
  issue of kind whose detail contains fault, and no package.
*/
static void c_test_refused(const NexusPath *root, NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust,
                           ConcordiaIssueKind kind, const char *fault, int line) {
  ConcordiaCatalog *catalog;
  ConcordiaIssues   issues;

  (void)root;
  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_package_add(catalog, directory, trust));
  issues = concordia_catalog_issues_get(catalog);

  if (concordia_catalog_package_count(catalog) != 0U || issues.count != 1U || issues.items[0].kind != kind || issues.items[0].is_warning ||
      issues.items[0].detail == NULL || nexus_strings_string_find(issues.items[0].detail, fault) == NULL) {
    c_test_failure_report(__FILE__, line, fault);

    if (issues.count > 0U && issues.items[0].detail != NULL) {
      c_test_failure_report(__FILE__, line, issues.items[0].detail);
    }
  }
}

#define C_TEST_HEAD "\"concordia\":1,\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.0.0\""

typedef struct CTestManifest {
  const char *text;
  const char *fault;
  int         line;
} CTestManifest;

/* Summary: each malformed manifest is an issue that says what is wrong. */
static void c_test_manifests(const NexusPath *root, NexusDataArena *arena) {
  static const CTestManifest cases[] = {
      {"{", "not valid JSON", __LINE__},
      {"[]", "not an object", __LINE__},
      {"{\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.0.0\"}", "\"concordia\"", __LINE__},
      {"{\"concordia\":2,\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.0.0\"}", "format number", __LINE__},
      {"{\"concordia\":\"1\",\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.0.0\"}", "format number", __LINE__},
      {"{" C_TEST_HEAD ",\"colour\":1}", "unknown member \"colour\"", __LINE__},
      {"{\"concordia\":1,\"name\":\"Base\",\"version\":\"1.0.0\"}", "no \"id\"", __LINE__},
      {"{\"concordia\":1,\"id\":\"base\",\"version\":\"1.0.0\"}", "no \"name\"", __LINE__},
      {"{\"concordia\":1,\"id\":\"base\",\"name\":\"Base\"}", "no \"version\"", __LINE__},
      {"{\"concordia\":1,\"id\":\"\",\"name\":\"Base\",\"version\":\"1.0.0\"}", "\"id\"", __LINE__},
      {"{\"concordia\":1,\"id\":7,\"name\":\"Base\",\"version\":\"1.0.0\"}", "\"id\"", __LINE__},
      {"{\"concordia\":1,\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.0\"}", "\"version\"", __LINE__},
      {"{\"concordia\":1,\"id\":\"base\",\"name\":\"Base\",\"version\":\"1.0.65536\"}", "\"version\"", __LINE__},
      {"{\"concordia\":1,\"id\":\"base\",\"name\":\"Base\",\"version\":\"01.0.0\"}", "\"version\"", __LINE__},
      {"{" C_TEST_HEAD ",\"requires\":{}}", "\"requires\"", __LINE__},
      {"{" C_TEST_HEAD ",\"requires\":[1]}", "\"requires\"", __LINE__},
      {"{" C_TEST_HEAD ",\"requires\":[{\"version\":\"*\"}]}", "no \"id\"", __LINE__},
      {"{" C_TEST_HEAD ",\"uses\":[{\"id\":\"a\",\"optional\":true}]}", "unknown member \"optional\"", __LINE__},
      {"{" C_TEST_HEAD ",\"after\":[1]}", "\"after\"", __LINE__},
      {"{" C_TEST_HEAD ",\"provides\":[{\"name\":\"ui\",\"exclusive\":1}]}", "\"exclusive\"", __LINE__},
      {"{" C_TEST_HEAD ",\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"hurts\","
       "\"parties\":[{\"id\":\"a\"}],\"reason\":\"r\"}]}",
       "\"severity\"", __LINE__},
      {"{" C_TEST_HEAD ",\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"warns\","
       "\"reason\":\"r\"}]}",
       "no \"parties\"", __LINE__},
      {"{" C_TEST_HEAD ",\"hooks\":[{\"replaces\":false}]}", "no \"point\"", __LINE__},
      {"{" C_TEST_HEAD ",\"interfaces\":[]}", "\"interfaces\"", __LINE__},
      {"{" C_TEST_HEAD ",\"patches\":[\"a.json\"]}", "\"a.json\" is not among \"files\"", __LINE__},
      {"{" C_TEST_HEAD ",\"binary\":\"a.so\"}", "\"a.so\" is not among \"files\"", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":[]}", "\"files\"", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":{\"a\":\"abc\"}}", "SHA-256", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":{\"../a\":\"" C_TEST_DIGEST "\"}}", "leaves the package", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":{\"/etc/passwd\":\"" C_TEST_DIGEST "\"}}", "leaves the package", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":{\"a/../../b\":\"" C_TEST_DIGEST "\"}}", "leaves the package", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":{\"a//b\":\"" C_TEST_DIGEST "\"}}", "leaves the package", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":{\"./a\":\"" C_TEST_DIGEST "\"}}", "leaves the package", __LINE__}};
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  NexusPath                   directory;
  uint32                      i;

  directory = c_test_path(root, "malformed");

  for (i = 0U; i < NEXUS_SIZEOF(cases) / NEXUS_SIZEOF(cases[0]); i++) {
    c_test_file_write(&directory, "concordia.json", cases[i].text);
    c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, cases[i].fault, cases[i].line);
  }

  directory = c_test_path(root, "empty");
  c_test_succeed(nexus_filesystem_directory_create(&directory));
  c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, "no concordia.json", __LINE__);
}

/* Summary: a manifest with every member is accepted. */
static void c_test_manifest_complete(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaCatalog           *catalog;
  NexusPath                   directory;

  directory = c_test_path(root, "complete");
  c_test_file_write(&directory, "concordia.json",
                    "{" C_TEST_HEAD ",\"requires\":[{\"id\":\"a\",\"version\":\">=1.0.0 <2.0.0\"}],\"uses\":[{\"id\":\"b\"}],"
                    "\"after\":[\"c\"],\"before\":[],\"provides\":[{\"name\":\"ui\",\"exclusive\":true}],"
                    "\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"breaks\","
                    "\"parties\":[{\"id\":\"base\",\"version\":\"*\"},{\"id\":\"d\"}],\"reason\":\"r\"}],"
                    "\"resolves\":[{\"id\":\"y\",\"version\":\"^1.0.0\"}],\"patches\":[],\"declares\":[\"m.cast\"],"
                    "\"hooks\":[{\"point\":\"c.damage\",\"replaces\":false}],\"interfaces\":{},\"files\":{}}");

  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_package_add(catalog, &directory, &trust));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 0U);
}

/* Summary: a fresh package below root whose manifest lists data.txt, holding "data", with its real hash. */
static NexusPath c_test_listing_create(const NexusPath *root, const char *name) {
  byte      digest[NEXUS_HASH_SHA256_SIZE];
  char      hex[NEXUS_HASH_HEX_BUFFER_SIZE(NEXUS_HASH_SHA256_SIZE)];
  char      manifest[512];
  NexusPath directory;

  directory = c_test_path(root, name);
  c_test_succeed(nexus_hash_sha256(C_TEST_DATA, nexus_strings_string_length_get(C_TEST_DATA), digest));
  nexus_hash_digest_format(digest, sizeof(digest), hex, sizeof(hex));
  (void)nexus_strings_string_format_with_truncation(manifest, sizeof(manifest), "{" C_TEST_HEAD ",\"files\":{\"sub/data.txt\":\"%s\"}}", hex);
  c_test_file_write(&directory, "concordia.json", manifest);
  c_test_file_write(&directory, "sub/data.txt", C_TEST_DATA);

  return directory;
}

/* Summary: a file that differs, is missing or is not listed, and a link, each reject the package. */
static void c_test_files(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaCatalog           *catalog;
  NexusPath                   directory;
  NexusPath                   path;
  NexusPath                   target;

  directory = c_test_listing_create(root, "listed");
  catalog   = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_package_add(catalog, &directory, &trust));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);

  directory = c_test_listing_create(root, "changed");
  c_test_file_write(&directory, "sub/data.txt", "datb");
  c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/data.txt\" differs from its hash", __LINE__);

  directory = c_test_listing_create(root, "missing");
  path      = c_test_path(&directory, "sub/data.txt");
  c_test_succeed(nexus_filesystem_file_delete(&path));
  c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/data.txt\" is missing", __LINE__);

  directory = c_test_listing_create(root, "unlisted");
  c_test_file_write(&directory, "sub/extra.txt", "x");
  c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/extra.txt\" is not listed", __LINE__);

  /* A listed file replaced by a link to the same bytes outside the package. */
  directory = c_test_listing_create(root, "linked_file");
  c_test_file_write(root, "outside.txt", C_TEST_DATA);
  path   = c_test_path(&directory, "sub/data.txt");
  target = c_test_path(root, "outside.txt");
  c_test_succeed(nexus_filesystem_file_delete(&path));
  C_TEST_REQUIRE(symlink(target.buffer, path.buffer) == 0);
  c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/data.txt\" is a link", __LINE__);

  /* A link to a directory, and a manifest that is itself a link. */
  directory = c_test_listing_create(root, "linked_directory");
  path      = c_test_path(&directory, "out");
  C_TEST_REQUIRE(symlink(root->buffer, path.buffer) == 0);
  c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"out\" is a link", __LINE__);

  directory = c_test_listing_create(root, "linked_manifest");
  path      = c_test_path(&directory, "concordia.json");
  target    = c_test_path(root, "outside.json");
  c_test_succeed(nexus_filesystem_path_rename(&path, &target));
  C_TEST_REQUIRE(symlink(target.buffer, path.buffer) == 0);
  c_test_refused(root, arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"concordia.json\" is a link", __LINE__);
}

/* Summary: what the catalog holds does not follow the files, and a directory that cannot be read is an error. */
static void c_test_retention(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaCatalog           *catalog;
  const ConcordiaPackage     *package;
  NexusPath                   directory;
  NexusPath                   absent;

  directory = c_test_listing_create(root, "kept");
  catalog   = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_package_add(catalog, &directory, &trust));
  c_test_file_write(&directory, "concordia.json", "{}");
  c_test_file_write(&directory, "sub/data.txt", "other");
  package = concordia_catalog_package_get(catalog, 0U);
  C_TEST_REQUIRE(nexus_strings_string_equals(package->name, "Base"));
  C_TEST_REQUIRE(nexus_strings_string_equals(nexus_json_member_text_get(package->manifest, "name"), "Base"));
  C_TEST_REQUIRE(nexus_strings_string_ends_with(package->directory, "/kept"));

  absent = c_test_path(root, "absent");
  C_TEST_REQUIRE(concordia_catalog_package_add(catalog, &absent, &trust)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
  absent = c_test_path(root, "outside.txt");
  C_TEST_REQUIRE(concordia_catalog_package_add(catalog, &absent, &trust)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 0U);
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  c_test_succeed(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_package_add(&root, &arena);
  c_test_manifests(&root, &arena);
  c_test_manifest_complete(&root, &arena);
  c_test_files(&root, &arena);
  c_test_retention(&root, &arena);

  c_test_succeed(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
