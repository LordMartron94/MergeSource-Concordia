#include <unistd.h> /* symlink: Nexus cannot make a link */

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
  static const CTestManifest cases[] = {
      {"{", "not valid JSON", __LINE__},
      {"[]", "not an object", __LINE__},
      {"{" C_TEST_HEAD ",\"colour\":1}", "unknown member \"colour\"", __LINE__},
      {"{" C_TEST_HEAD ",\"binary\":\"a.so\"}", "\"a.so\" is not among \"files\"", __LINE__},
      {"{" C_TEST_HEAD ",\"patches\":[\"a.json\"]}", "\"a.json\" is not among \"files\"", __LINE__},
      {"{" C_TEST_HEAD ",\"files\":{\"a\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}", "\"a\" is missing", __LINE__}};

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

/* Summary: each subdirectory loads without a signature or hashes, unless it names a binary or holds a link. */
static void c_test_local_add(const NexusPath *root, NexusDataArena *arena) {
  ConcordiaCatalog       *catalog;
  const ConcordiaPackage *package;
  ConcordiaIssues         issues;
  NexusPath               local;
  NexusPath               path;

  local = c_test_path(root, "local");
  /* What a copy of a sealed package leaves behind is not held against it. */
  c_test_file_write(&local, "a_data/concordia.json",
                    "{\"concordia\":1,\"id\":\"mine\",\"name\":\"Mine\",\"version\":\"1.0.0\",\"patches\":[\"p.json\"],"
                    "\"files\":{\"p.json\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}");
  c_test_file_write(&local, "a_data/concordia.sig", "not a signature");
  c_test_file_write(&local, "a_data/p.json", "[]");
  c_test_file_write(&local, "a_data/notes.txt", "unlisted");
  c_test_file_write(&local, "b_code/concordia.json", "{\"concordia\":1,\"id\":\"code\",\"name\":\"C\",\"version\":\"1.0.0\",\"binary\":\"c.so\"}");
  c_test_file_write(&local, "b_code/c.so", "code");
  c_test_file_write(&local, "c_unpatched/concordia.json",
                    "{\"concordia\":1,\"id\":\"holes\",\"name\":\"H\",\"version\":\"1.0.0\",\"patches\":[\"none.json\"]}");
  c_test_file_write(&local, "d_linked/concordia.json", "{\"concordia\":1,\"id\":\"linked\",\"name\":\"L\",\"version\":\"1.0.0\"}");
  path = c_test_path(&local, "d_linked/out");
  C_TEST_REQUIRE(symlink(root->buffer, path.buffer) == 0);
  c_test_file_write(&local, "note.txt", "not a package");

  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_local_add(catalog, &local));
  issues = concordia_catalog_issues_get(catalog);
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);
  C_TEST_REQUIRE(issues.count == 3U);

  if (concordia_catalog_package_count(catalog) != 1U || issues.count != 3U) {
    return;
  }

  package = concordia_catalog_package_get(catalog, 0U);
  C_TEST_REQUIRE(nexus_strings_string_equals(package->identifier, "mine"));
  C_TEST_REQUIRE(nexus_strings_string_ends_with(package->directory, "/a_data"));
  C_TEST_REQUIRE(!package->has_binary && !package->is_signed);

  C_TEST_REQUIRE(issues.items[0].kind == CIK_REJECTED_MANIFEST && !issues.items[0].is_warning);
  C_TEST_REQUIRE(nexus_strings_string_equals(issues.items[0].package, "code"));
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[0].detail, "binary") != NULL);
  C_TEST_REQUIRE(nexus_strings_string_equals(issues.items[1].package, "holes"));
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[1].detail, "\"none.json\"") != NULL);
  C_TEST_REQUIRE(nexus_strings_string_equals(issues.items[2].package, "d_linked") ||
                 nexus_strings_string_ends_with(issues.items[2].package, "/d_linked"));
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[2].detail, "\"out\" is a link") != NULL);

  path = c_test_path(root, "absent");
  C_TEST_REQUIRE(concordia_catalog_local_add(catalog, &path)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
}

/* Summary: a created local package loads, plans like any other and lists its patch file. */
static void c_test_local_create(const NexusPath *root, NexusDataArena *arena) {
  ConcordiaProfile        profile = {NULL, NULL, 0U, NULL, 0U};
  ConcordiaCatalog       *catalog;
  const ConcordiaPackage *package;
  const ConcordiaPlan    *plan;
  const NexusJson        *patches;
  NexusPath               local;
  NexusPath               directory;
  NexusPath               path;
  char                    long_identifier[129];
  char                   *text       = NULL;
  boolean                 is_present = TRUE;

  local     = c_test_path(root, "created");
  directory = c_test_path(&local, "com.me.mine");
  c_test_succeed(concordia_package_local_create(&directory, "com.me.mine"));

  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_local_add(catalog, &local));
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 0U);
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);

  if (concordia_catalog_package_count(catalog) != 1U) {
    return;
  }

  package = concordia_catalog_package_get(catalog, 0U);
  C_TEST_REQUIRE(nexus_strings_string_equals(package->identifier, "com.me.mine"));
  C_TEST_REQUIRE(nexus_strings_string_equals(package->name, "com.me.mine"));
  C_TEST_REQUIRE(package->version == nexus_version_pack(0, 1, 0, 0));
  patches = nexus_json_member_get(package->manifest, "patches");
  C_TEST_REQUIRE(patches != NULL && patches->count == 1U && nexus_strings_string_equals(patches->items[0]->text, "patches/local.json"));

  path = c_test_path(&directory, "patches/local.json");
  c_test_succeed(nexus_filesystem_text_read_allocated(&path, &text, NULL));
  C_TEST_REQUIRE(nexus_strings_string_equals(text, "[]"));
  nexus_memory_deallocate(text);

  concordia_profile_enable(arena, &profile, "com.me.mine", NULL);
  plan = concordia_plan_compute(arena, catalog, &profile);
  C_TEST_REQUIRE(plan->count == 1U && plan->order[0] == 0U && plan->issues.count == 0U);

  /* A package that is there is not written over. */
  path = c_test_path(&directory, "patches/local.json");
  c_test_file_write(&directory, "patches/local.json", "[1]");
  C_TEST_REQUIRE(concordia_package_local_create(&directory, "other")->code != GLOBAL_NEXUS_ERROR_SUCCESS);
  c_test_succeed(nexus_filesystem_text_read_allocated(&path, &text, NULL));
  C_TEST_REQUIRE(nexus_strings_string_equals(text, "[1]"));
  nexus_memory_deallocate(text);

  /* Nor is a patch file without a manifest. */
  directory = c_test_path(&local, "half");
  c_test_file_write(&directory, "patches/local.json", "[2]");
  c_test_succeed(concordia_package_local_create(&directory, "half"));
  path = c_test_path(&directory, "patches/local.json");
  c_test_succeed(nexus_filesystem_text_read_allocated(&path, &text, NULL));
  C_TEST_REQUIRE(nexus_strings_string_equals(text, "[2]"));
  nexus_memory_deallocate(text);

  /* An identifier no manifest may hold leaves nothing behind. */
  nexus_memory_bytes_set(long_identifier, 'a', NEXUS_SIZEOF(long_identifier) - 1U);
  long_identifier[128] = '\0';
  directory            = c_test_path(&local, "refused");
  C_TEST_REQUIRE(concordia_package_local_create(&directory, "")->code == GLOBAL_NEXUS_JSON_ERROR_REFUSED);
  C_TEST_REQUIRE(concordia_package_local_create(&directory, long_identifier)->code == GLOBAL_NEXUS_JSON_ERROR_REFUSED);
  c_test_succeed(nexus_filesystem_path_exists(&directory, &is_present, FALSE));
  C_TEST_REQUIRE(!is_present);
}

/* Summary: writes a manifest of identifier and name below root's directory_name. */
static NexusPath c_test_manifest_write(const NexusPath *root, const char *directory_name, const char *identifier, const char *name) {
  char      manifest[256];
  NexusPath directory = c_test_path(root, directory_name);

  (void)nexus_strings_string_format_with_truncation(manifest, NEXUS_SIZEOF(manifest),
                                                    "{\"concordia\":1,\"id\":\"%s\",\"name\":\"%s\",\"version\":\"1.0.0\"}", identifier, name);
  c_test_file_write(&directory, "concordia.json", manifest);

  return directory;
}

/* Summary: TRUE when the newest package of identifier has this name. */
static boolean c_test_is_named(const ConcordiaCatalog *catalog, const char *identifier, const char *name) {
  const ConcordiaPackage *package = concordia_catalog_package_find(catalog, identifier, NULL);

  return package != NULL && nexus_strings_string_equals(package->name, name);
}

/* Summary: a changed file has no effect until a reload, and a reload that refuses the package can be repeated. */
static void c_test_reload(const NexusPath *root, NexusDataArena *arena) {
  ConcordiaCatalog       *catalog;
  const ConcordiaPackage *before;
  ConcordiaIssues         issues;
  NexusPath               local;
  NexusPath               directory;

  local = c_test_path(root, "reload");
  (void)c_test_manifest_write(&local, "a", "first", "Old");
  (void)c_test_manifest_write(&local, "b", "second", "Kept");
  c_test_file_write(&local, "c/concordia.json", "{");
  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_local_add(catalog, &local));
  before = concordia_catalog_package_find(catalog, "first", NULL);

  (void)c_test_manifest_write(&local, "a", "first", "New");
  C_TEST_REQUIRE(c_test_is_named(catalog, "first", "Old"));
  c_test_succeed(concordia_catalog_package_reload(catalog, "first"));
  C_TEST_REQUIRE(c_test_is_named(catalog, "first", "New"));
  C_TEST_REQUIRE(before != NULL && nexus_strings_string_equals(before->name, "Old"));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 2U);
  C_TEST_REQUIRE(nexus_strings_string_equals(concordia_catalog_package_get(catalog, 0U)->identifier, "first"));
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 1U);

  c_test_file_write(&local, "a/concordia.json", "{}");
  c_test_succeed(concordia_catalog_package_reload(catalog, "first"));
  issues = concordia_catalog_issues_get(catalog);
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);
  C_TEST_REQUIRE(issues.count == 2U && nexus_strings_string_equals(issues.items[0].package, "first"));

  /* The list handed out stays, and the refusal goes once the package holds again. */
  (void)c_test_manifest_write(&local, "a", "first", "Back");
  c_test_succeed(concordia_catalog_package_reload(catalog, "first"));
  C_TEST_REQUIRE(c_test_is_named(catalog, "first", "Back"));
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 1U);
  C_TEST_REQUIRE(issues.count == 2U && nexus_strings_string_equals(issues.items[0].package, "first"));

  /* A directory without an identifier is reloaded by what its issue calls it. */
  directory = c_test_manifest_write(&local, "c", "third", "Third");
  c_test_succeed(concordia_catalog_package_reload(catalog, concordia_catalog_issues_get(catalog).items[0].package));
  C_TEST_REQUIRE(c_test_is_named(catalog, "third", "Third"));
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 0U);

  /* An error leaves the catalog as it was. */
  c_test_succeed(nexus_filesystem_directory_delete(&directory, TRUE));
  C_TEST_REQUIRE(concordia_catalog_package_reload(catalog, "third")->code != GLOBAL_NEXUS_ERROR_SUCCESS);
  C_TEST_REQUIRE(c_test_is_named(catalog, "third", "Third"));
  C_TEST_REQUIRE(concordia_catalog_package_reload(catalog, "none")->code == GLOBAL_NEXUS_JSON_ERROR_REFUSED);

  c_test_succeed(concordia_catalog_memory_add(catalog, "{" C_TEST_HEAD "}", NULL));
  c_test_succeed(concordia_catalog_package_reload(catalog, "base"));
  C_TEST_REQUIRE(c_test_is_named(catalog, "base", "Base"));
}

/* Summary: a sealed package is verified again under the trust it was added with, and another copy takes over from a refused one. */
static void c_test_reload_sealed(const NexusPath *root, NexusDataArena *arena) {
  static const byte seed[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE] = {1U};
  ConcordiaSigner   signer;
  ConcordiaTrust    trust = {NULL, 1U, FALSE};
  ConcordiaCatalog *catalog;
  NexusPath         first;
  NexusPath         second;
  char              identifiers[] = "sealed";

  signer.identifiers = identifiers;
  c_test_succeed(nexus_signature_ed25519_public_key_get(seed, signer.public_key));
  trust.signers = &signer;
  first         = c_test_manifest_write(root, "sealed_first", "sealed", "First");
  second        = c_test_manifest_write(root, "sealed_second", "sealed", "Second");
  c_test_succeed(concordia_package_seal(NULL, &first, seed));
  c_test_succeed(concordia_package_seal(NULL, &second, seed));

  catalog = concordia_catalog_create(arena);
  c_test_succeed(concordia_catalog_package_add(catalog, &first, &trust));
  c_test_succeed(concordia_catalog_package_add(catalog, &second, &trust));
  /* The trust was copied, so what the caller does with it afterwards does not count. */
  nexus_memory_object_clear(signer);
  identifiers[0] = 'x';

  c_test_succeed(concordia_catalog_package_reload(catalog, "sealed"));
  C_TEST_REQUIRE(c_test_is_named(catalog, "sealed", "First"));
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 1U);

  /* Changed without sealing, the first copy is refused and the second takes over. */
  (void)c_test_manifest_write(root, "sealed_first", "sealed", "Edited");
  c_test_succeed(concordia_catalog_package_reload(catalog, "sealed"));
  C_TEST_REQUIRE(c_test_is_named(catalog, "sealed", "Second"));
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 1U);
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).items[0].kind == CIK_UNTRUSTED);

  c_test_succeed(concordia_package_seal(NULL, &first, seed));
  c_test_succeed(concordia_catalog_package_reload(catalog, "sealed"));
  C_TEST_REQUIRE(c_test_is_named(catalog, "sealed", "Edited"));
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  c_test_succeed(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_memory_add(&arena);
  c_test_memory_refused(&arena);
  c_test_local_add(&root, &arena);
  c_test_local_create(&root, &arena);
  c_test_reload(&root, &arena);
  c_test_reload_sealed(&root, &arena);

  c_test_succeed(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
