#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

#define C_TEST_TABLE_FILE "data/table.txt"

#define C_TEST_LISTED_FILE "sub/data.txt"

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
  c_test_file_write(&directory, C_TEST_MANIFEST_FILE, C_TEST_MANIFEST);

  catalog = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));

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
static void c_test_refused(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust, ConcordiaIssueKind kind, const char *fault,
                           int line) {
  ConcordiaCatalog *catalog;
  ConcordiaIssues   issues;

  catalog = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, directory, trust));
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
  static const CTestManifest  cases[] = {{"{", "not valid JSON", __LINE__},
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
                                         {"{" C_TEST_HEAD ",\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"warns\","
                                          "\"parties\":[{\"id\":\"a\"}],\"reason\":\"r\"}]}",
                                          "two or more", __LINE__},
                                         {"{" C_TEST_HEAD ",\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"breaks\","
                                          "\"parties\":[{\"id\":\"a\",\"version\":\"^1.0.0\"},{\"id\":\"a\"}],\"reason\":\"r\"}]}",
                                          "two or more", __LINE__},
                                         {"{" C_TEST_HEAD ",\"exclusive\":true}", "\"exclusive\"", __LINE__},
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
  static const ConcordiaTrust trust   = {NULL, 0U, TRUE};
  NexusPath                   directory;
  uint32                      i;

  directory = c_test_path(root, "malformed");

  for (i = 0U; i < NEXUS_SIZEOF(cases) / NEXUS_SIZEOF(cases[0]); i++) {
    c_test_file_write(&directory, C_TEST_MANIFEST_FILE, cases[i].text);
    c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, cases[i].fault, cases[i].line);
  }

  directory = c_test_path(root, "empty");
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&directory));
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "no concordia.json", __LINE__);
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
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));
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
  NEXUS_PROGRAM_CHECK(nexus_hash_sha256(C_TEST_DATA, nexus_strings_string_length_get(C_TEST_DATA), digest));
  nexus_hash_digest_format(digest, NEXUS_SIZEOF(digest), hex, NEXUS_SIZEOF(hex));
  (void)nexus_strings_string_format_with_truncation(manifest, NEXUS_SIZEOF(manifest), "{" C_TEST_HEAD ",\"files\":{\"sub/data.txt\":\"%s\"}}", hex);
  c_test_file_write(&directory, C_TEST_MANIFEST_FILE, manifest);
  c_test_file_write(&directory, C_TEST_LISTED_FILE, C_TEST_DATA);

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
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);

  directory = c_test_listing_create(root, "changed");
  c_test_file_write(&directory, C_TEST_LISTED_FILE, "datb");
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/data.txt\" differs from its hash", __LINE__);

  directory = c_test_listing_create(root, "missing");
  path      = c_test_path(&directory, C_TEST_LISTED_FILE);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_delete(&path));
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/data.txt\" is missing", __LINE__);

  directory = c_test_listing_create(root, "unlisted");
  c_test_file_write(&directory, "sub/extra.txt", "x");
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/extra.txt\" is not listed", __LINE__);

  /* A listed file replaced by a link to the same bytes outside the package. */
  directory = c_test_listing_create(root, "linked_file");
  c_test_file_write(root, "outside.txt", C_TEST_DATA);
  path   = c_test_path(&directory, C_TEST_LISTED_FILE);
  target = c_test_path(root, "outside.txt");
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_delete(&path));
  C_TEST_REQUIRE(nexus_filesystem_symlink_create(&target, &path)->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"sub/data.txt\" is a link", __LINE__);

  /* A link to a directory, and a manifest that is itself a link. */
  directory = c_test_listing_create(root, "linked_directory");
  path      = c_test_path(&directory, "out");
  C_TEST_REQUIRE(nexus_filesystem_symlink_create(root, &path)->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"out\" is a link", __LINE__);

  directory = c_test_listing_create(root, "linked_manifest");
  path      = c_test_path(&directory, C_TEST_MANIFEST_FILE);
  target    = c_test_path(root, "outside.json");
  NEXUS_PROGRAM_CHECK(nexus_filesystem_path_rename(&path, &target));
  C_TEST_REQUIRE(nexus_filesystem_symlink_create(&target, &path)->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"concordia.json\" is a link", __LINE__);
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
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));
  c_test_file_write(&directory, C_TEST_MANIFEST_FILE, "{}");
  c_test_file_write(&directory, C_TEST_LISTED_FILE, "other");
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

/* Summary: a package of identifier below root that has a manifest alone. */
static NexusPath c_test_package_create(const NexusPath *root, const char *directory_name, const char *identifier, const char *version) {
  NexusPath directory = c_test_path(root, directory_name);

  c_test_manifest_write(&directory, identifier, "Base", version, "");

  return directory;
}

/* Summary: a signer of identifiers holding the public half of seed. */
static ConcordiaSigner c_test_signer(const byte *seed, const char *identifiers) {
  ConcordiaSigner signer;

  signer.identifiers = identifiers;
  NEXUS_PROGRAM_CHECK(nexus_signature_ed25519_public_key_get(seed, signer.public_key));

  return signer;
}

/* Summary: a sealed package is trusted under its signer, and nothing else passes for it. */
static void c_test_trust(const NexusPath *root, NexusDataArena *arena) {
  static const byte other[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE] = {2U};
  ConcordiaSigner   signers[2];
  ConcordiaTrust    trust  = {NULL, 0U, FALSE};
  ConcordiaTrust    no_one = {NULL, 0U, FALSE};
  ConcordiaTrust    anyone = {NULL, 0U, TRUE};

  ConcordiaCatalog *catalog;
  NexusPath         directory;
  NexusPath         path;
  char             *text = NULL;
  char             *letter;
  uint32            i;

  static const char *const covering[] = {"acme.tools.saw", "acme.*", "acme.tools.*"};
  static const char *const outside[]  = {"acme.tools", "acme.tools.saw.*", "acme.tool", "other.*"};

  trust.signers      = signers;
  trust.signer_count = 1U;

  directory = c_test_package_create(root, "sealed", "acme.tools.saw", "1.0.0");
  c_test_file_write(&directory, C_TEST_TABLE_FILE, C_TEST_DATA);
  NEXUS_PROGRAM_CHECK(concordia_package_seal(NULL, &directory, c_test_seed));

  for (i = 0U; i < NEXUS_SIZEOF(covering) / NEXUS_SIZEOF(covering[0]); i++) {
    signers[0] = c_test_signer(c_test_seed, covering[i]);
    catalog    = concordia_catalog_create(arena);
    NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));
    C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 0U);
    C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U && concordia_catalog_package_get(catalog, 0U)->is_signed);
  }

  /* A second signer that covers the package is found after one that does not. */
  signers[0]         = c_test_signer(other, "acme.*");
  signers[1]         = c_test_signer(c_test_seed, "acme.*");
  trust.signer_count = 2U;
  catalog            = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);
  trust.signer_count = 1U;

  for (i = 0U; i < NEXUS_SIZEOF(outside) / NEXUS_SIZEOF(outside[0]); i++) {
    signers[0] = c_test_signer(c_test_seed, outside[i]);
    c_test_refused(arena, &directory, &trust, CIK_UNTRUSTED, "not trusted for \"acme.tools.saw\"", __LINE__);
  }

  signers[0] = c_test_signer(other, "acme.*");
  c_test_refused(arena, &directory, &trust, CIK_UNTRUSTED, "no trusted key", __LINE__);
  c_test_refused(arena, &directory, &no_one, CIK_UNTRUSTED, "no trusted key", __LINE__);
  /* allow_unsigned accepts a package without a signature, not one whose signature nobody vouches for. */
  c_test_refused(arena, &directory, &anyone, CIK_UNTRUSTED, "no trusted key", __LINE__);

  signers[0] = c_test_signer(c_test_seed, "acme.*");

  /* One byte of a file, then of the manifest, then of the signature. */
  c_test_file_write(&directory, C_TEST_TABLE_FILE, "datA");
  c_test_refused(arena, &directory, &trust, CIK_REJECTED_MANIFEST, "\"data/table.txt\" differs from its hash", __LINE__);
  c_test_file_write(&directory, C_TEST_TABLE_FILE, C_TEST_DATA);

  /* The manifest reads as before but for one letter of the name. */
  path = c_test_path(&directory, C_TEST_MANIFEST_FILE);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_text_read_allocated(&path, &text, NULL));
  letter    = text + (nexus_strings_string_find(text, "Base") - text);
  letter[0] = 'C';
  c_test_file_write(&directory, C_TEST_MANIFEST_FILE, text);
  nexus_memory_deallocate(text);
  c_test_refused(arena, &directory, &trust, CIK_UNTRUSTED, "no trusted key", __LINE__);

  NEXUS_PROGRAM_CHECK(concordia_package_seal(NULL, &directory, other));
  signers[0] = c_test_signer(c_test_seed, "acme.*");
  c_test_refused(arena, &directory, &trust, CIK_UNTRUSTED, "no trusted key", __LINE__);

  NEXUS_PROGRAM_CHECK(concordia_package_seal(NULL, &directory, c_test_seed));
  path = c_test_path(&directory, C_TEST_SIGNATURE_FILE);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_bytes_write(&path, c_test_seed, NEXUS_SIZEOF(c_test_seed)));
  c_test_refused(arena, &directory, &trust, CIK_UNTRUSTED, "not a 64-byte signature", __LINE__);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_delete(&path));
  c_test_refused(arena, &directory, &trust, CIK_UNTRUSTED, "not signed", __LINE__);
  catalog = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &anyone));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U && !concordia_catalog_package_get(catalog, 0U)->is_signed);
}

/* Summary: sealing lists every file, again when repeated, and writes nothing for a package it refuses. */
static void c_test_seal(const NexusPath *root, NexusDataArena *arena) {
  ConcordiaSigner signer;

  ConcordiaTrust          trust = {NULL, 1U, FALSE};
  ConcordiaCatalog       *catalog;
  const ConcordiaPackage *package;
  NexusPath               directory;
  NexusPath               path;
  boolean                 is_present = TRUE;
  uint32                  i;

  static const char *const refused[] = {"{", "{\"concordia\":1}", "{" C_TEST_HEAD ",\"patches\":[\"none.json\"]}",
                                        "{" C_TEST_HEAD ",\"binary\":\"data/table.txt\"}"};

  signer        = c_test_signer(c_test_seed, "base");
  trust.signers = &signer;

  directory = c_test_package_create(root, "resealed", "base", "1.0.0");
  c_test_file_write(&directory, C_TEST_TABLE_FILE, C_TEST_DATA);
  NEXUS_PROGRAM_CHECK(concordia_package_seal(NULL, &directory, c_test_seed));
  c_test_file_write(&directory, "data/more.txt", "more");
  c_test_file_write(&directory, C_TEST_TABLE_FILE, "changed");
  NEXUS_PROGRAM_CHECK(concordia_package_seal(NULL, &directory, c_test_seed));

  catalog = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 1U);

  if (concordia_catalog_package_count(catalog) == 1U) {
    package = concordia_catalog_package_get(catalog, 0U);
    C_TEST_REQUIRE(nexus_json_member_get(package->manifest, "files")->count == 2U);
    C_TEST_REQUIRE(nexus_json_member_get(package->manifest, "interfaces") == NULL);
  }

  for (i = 0U; i < NEXUS_SIZEOF(refused) / NEXUS_SIZEOF(refused[0]); i++) {
    directory = c_test_package_create(root, "unsealable", "base", "1.0.0");
    c_test_file_write(&directory, C_TEST_TABLE_FILE, C_TEST_DATA);
    c_test_file_write(&directory, C_TEST_MANIFEST_FILE, refused[i]);
    C_TEST_REQUIRE(concordia_package_seal(NULL, &directory, c_test_seed)->code == GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST);
    path = c_test_path(&directory, C_TEST_SIGNATURE_FILE);
    NEXUS_PROGRAM_CHECK(nexus_filesystem_path_exists(&path, &is_present, FALSE));
    C_TEST_REQUIRE(!is_present);
  }

  directory = c_test_package_create(root, "seal_link", "base", "1.0.0");
  path      = c_test_path(&directory, "out");
  C_TEST_REQUIRE(nexus_filesystem_symlink_create(root, &path)->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  C_TEST_REQUIRE(concordia_package_seal(NULL, &directory, c_test_seed)->code == GLOBAL_CONCORDIA_LIBRARY_UNSEALABLE_FILE);

  directory = c_test_path(root, "absent");
  C_TEST_REQUIRE(concordia_package_seal(NULL, &directory, c_test_seed)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
}

/* Summary: a directory's subdirectories are added in name order, the first copy kept, and found by version. */
static void c_test_directory(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaCatalog           *catalog;
  const ConcordiaPackage     *package;
  ConcordiaIssues             before;
  ConcordiaIssues             issues;
  NexusPath                   packages;
  NexusPath                   path;
  uint32                      i;

  packages = c_test_path(root, "packages");
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&packages));
  (void)c_test_package_create(&packages, "d_copy", "base", "1.2.0");
  (void)c_test_package_create(&packages, "b_first", "base", "1.2.0");
  (void)c_test_package_create(&packages, "c_newer", "base", "1.10.0");
  (void)c_test_package_create(&packages, "a_other", "other", "3.0.0");
  c_test_file_write(&packages, "e_bad/concordia.json", "{}");
  c_test_file_write(&packages, "note.txt", "not a package");
  path = c_test_path(&packages, "f_link");
  C_TEST_REQUIRE(nexus_filesystem_symlink_create(root, &path)->code == GLOBAL_NEXUS_ERROR_SUCCESS);

  catalog = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_directory_add(catalog, &packages, &trust));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 3U);

  if (concordia_catalog_package_count(catalog) != 3U) {
    return;
  }

  C_TEST_REQUIRE(nexus_strings_string_ends_with(concordia_catalog_package_get(catalog, 0U)->directory, "/a_other"));
  C_TEST_REQUIRE(nexus_strings_string_ends_with(concordia_catalog_package_get(catalog, 1U)->directory, "/b_first"));
  C_TEST_REQUIRE(nexus_strings_string_ends_with(concordia_catalog_package_get(catalog, 2U)->directory, "/c_newer"));

  issues = concordia_catalog_issues_get(catalog);
  C_TEST_REQUIRE(issues.count == 3U);
  C_TEST_REQUIRE(issues.items[0].kind == CIK_DUPLICATE && !issues.items[0].is_warning);
  C_TEST_REQUIRE(nexus_strings_string_equals(issues.items[0].package, "base"));
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[0].detail, "1.2.0") != NULL);
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[0].detail, "/d_copy") != NULL);
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[0].detail, "/b_first") != NULL);
  C_TEST_REQUIRE(issues.items[1].kind == CIK_REJECTED_MANIFEST);
  /* Without an identifier the directory names the package. */
  C_TEST_REQUIRE(nexus_strings_string_ends_with(issues.items[1].package, "/e_bad"));
  /* A link to a directory is not followed, and is said; one to a file would be passed over. */
  C_TEST_REQUIRE(issues.items[2].kind == CIK_REJECTED_MANIFEST && nexus_strings_string_ends_with(issues.items[2].package, "/f_link"));
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[2].detail, "link") != NULL);

  NEXUS_PROGRAM_CHECK(concordia_catalog_package_reload(catalog, issues.items[2].package));
  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == 3U && concordia_catalog_issues_get(catalog).count == 3U);
  issues = concordia_catalog_issues_get(catalog);

  package = concordia_catalog_package_find(catalog, "base", NULL);
  C_TEST_REQUIRE(package != NULL && package->version == nexus_version_pack(0, 1, 10, 0));
  package = concordia_catalog_package_find(catalog, "base", "1.2.0");
  C_TEST_REQUIRE(package == concordia_catalog_package_get(catalog, 1U));
  C_TEST_REQUIRE(concordia_catalog_package_find(catalog, "base", "1.3.0") == NULL);
  C_TEST_REQUIRE(concordia_catalog_package_find(catalog, "base", "1.2") == NULL);
  C_TEST_REQUIRE(concordia_catalog_package_find(catalog, "none", NULL) == NULL);

  /* What was handed out stays as it was through later adds. */
  before = issues;
  path   = c_test_path(&packages, "d_copy");

  for (i = 0U; i < 20U; i++) {
    NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &path, &trust));
  }

  C_TEST_REQUIRE(before.count == 3U && before.items[0].kind == CIK_DUPLICATE);
  C_TEST_REQUIRE(concordia_catalog_issues_get(catalog).count == 23U);
  C_TEST_REQUIRE(package == concordia_catalog_package_get(catalog, 1U));

  path = c_test_path(root, "absent");
  C_TEST_REQUIRE(concordia_catalog_directory_add(catalog, &path, &trust)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
}

/*
Summary: a package whose tree goes deeper than a path holds is refused, and the
  others are added. Only a rename can make such a tree.
*/
static void c_test_deep(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaCatalog           *catalog;
  ConcordiaIssues             issues;

  NexusPath packages;
  NexusPath deep;
  NexusPath half;
  NexusPath moved;
  NexusPath grafted;

  char   name[251];
  uint32 i;

  for (i = 0U; i < 250U; i++) {
    name[i] = 'n';
  }

  name[250] = '\0';
  packages  = c_test_path(root, "deep-packages");
  deep      = c_test_package_create(&packages, "a_deep", "deep", "1.0.0");
  (void)c_test_package_create(&packages, "b_good", "good", "1.0.0");
  grafted = deep;

  for (i = 0U; i < 14U; i++) {
    nexus_filesystem_path_join(&grafted, name);
  }

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create_parents(&grafted));
  nexus_filesystem_path_join(&grafted, "half");

  moved = c_test_path(root, "half");
  half  = moved;

  for (i = 0U; i < 5U; i++) {
    nexus_filesystem_path_join(&half, name);
  }

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create_parents(&half));
  NEXUS_PROGRAM_CHECK(nexus_filesystem_path_rename(&moved, &grafted));

  c_test_refused(arena, &deep, &trust, CIK_REJECTED_MANIFEST, "a path in it is too long", __LINE__);
  catalog = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_directory_add(catalog, &packages, &trust));
  issues = concordia_catalog_issues_get(catalog);
  C_TEST_REQUIRE(issues.count == 1U && concordia_catalog_package_count(catalog) == 1U);
  C_TEST_REQUIRE(concordia_package_seal(NULL, &deep, (const byte *)name)->code == GLOBAL_NEXUS_FILESYSTEM_ERROR_PATH_TOO_LONG);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_path_rename(&grafted, &moved));
}

/* Summary: a seal whose signature cannot be written leaves the manifest as it was. */
static void c_test_seal_interrupted(const NexusPath *root) {
  NexusPath directory;
  NexusPath manifest;
  NexusPath signature;
  char     *before = NULL;
  char     *after  = NULL;

  directory = c_test_package_create(root, "interrupted", "base", "1.0.0");
  manifest  = c_test_path(&directory, C_TEST_MANIFEST_FILE);
  signature = c_test_path(&directory, C_TEST_SIGNATURE_FILE);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&signature));
  NEXUS_PROGRAM_CHECK(nexus_filesystem_text_read_allocated(&manifest, &before, NULL));
  C_TEST_REQUIRE(concordia_package_seal(NULL, &directory, c_test_seed)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_text_read_allocated(&manifest, &after, NULL));
  C_TEST_REQUIRE(nexus_strings_string_equals(before, after));
  nexus_memory_deallocate(before);
  nexus_memory_deallocate(after);
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_package_add(&root, &arena);
  c_test_manifests(&root, &arena);
  c_test_manifest_complete(&root, &arena);
  c_test_files(&root, &arena);
  c_test_retention(&root, &arena);
  c_test_trust(&root, &arena);
  c_test_seal(&root, &arena);
  c_test_directory(&root, &arena);
  c_test_deep(&root, &arena);
  c_test_seal_interrupted(&root);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
