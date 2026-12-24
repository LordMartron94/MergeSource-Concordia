#include <nexus.h>
#include <echo.h>

#include "../concordia.h"
#include "./c_session_interfaces.h"
#include "./c_test.h"

#define C_TEST_BINARY "plugin.so"

static const byte c_test_seed[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE] = {1U};

static uint32 c_test_constructed = 0U; /* constructors of test plugins that ran */

void c_session_tests_mark(void) {
  c_test_constructed++;
}

/* The host a plugin loads into. */
typedef struct CTestHost {
  EchoRuntime    *echo;
  ProteusRuntime *proteus;
} CTestHost;

static void c_test_host_create(CTestHost *host) {
  EchoSink *sink = NULL;

  c_test_succeed(echo_runtime_create(NULL, &host->echo));
  c_test_succeed(echo_sink_simple_terminal_create(NULL, NULL, NTP_MILLI_SECOND, &sink));
  c_test_succeed(echo_runtime_sink_register(host->echo, sink));
  c_test_succeed(echo_runtime_start(host->echo));
  host->proteus = proteus_runtime_create(host->echo, NULL);
}

static void c_test_host_destroy(CTestHost *host) {
  proteus_runtime_destroy(host->proteus);
  c_test_succeed(echo_runtime_close(host->echo));
  echo_runtime_destroy(host->echo);
}

/* Summary: a loader with the secure default policy. */
static PPluginLoader *c_test_loader_create(const CTestHost *host) {
  PPluginLoaderConfiguration configuration;

  nexus_memory_object_clear(configuration);

  return proteus_plugin_loader_create(host->proteus, configuration);
}

/* Summary: the signers of a trust are the loader's signers. */
static void c_test_trust_apply(const CTestHost *host) {
  static const byte seed[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE] = {1U};
  ConcordiaSigner   signers[2];
  ConcordiaTrust    trust  = {NULL, 2U, TRUE};
  PPluginLoader    *loader = c_test_loader_create(host);

  signers[0].identifiers = "acme.*";
  signers[1].identifiers = "base";
  c_test_succeed(nexus_signature_ed25519_public_key_get(seed, signers[0].public_key));
  c_test_succeed(nexus_signature_ed25519_public_key_get(seed, signers[1].public_key));
  trust.signers = signers;

  c_test_succeed(concordia_trust_loader_apply(&trust, loader));
  C_TEST_REQUIRE(proteus_plugin_loader_trusted_signer_contains(loader, signers[0].public_key, "acme.*"));
  C_TEST_REQUIRE(proteus_plugin_loader_trusted_signer_contains(loader, signers[1].public_key, "base"));

  /* A key of zeros is nobody's. */
  nexus_memory_bytes_clear(signers[0].public_key, NEXUS_SIZEOF(signers[0].public_key));
  trust.signer_count = 1U;
  C_TEST_REQUIRE(concordia_trust_loader_apply(&trust, loader)->code != GLOBAL_NEXUS_ERROR_SUCCESS);

  proteus_plugin_loader_destroy(loader);
}

static void c_test_file_copy(const char *from, const NexusPath *to) {
  NexusPath  source = nexus_filesystem_path_create(from);
  byte      *bytes  = NULL;
  uint_large size   = 0U;

  c_test_succeed(nexus_filesystem_bytes_read_allocated(&source, &bytes, &size));
  c_test_succeed(nexus_filesystem_bytes_write(to, bytes, size));
  nexus_memory_deallocate(bytes);
}

/* Summary: the text of a package's manifest, in the arena. */
static const char *c_test_manifest_text(NexusDataArena *arena, const NexusPath *directory) {
  NexusPath   path = c_test_path(directory, "concordia.json");
  const char *text;
  byte       *bytes = NULL;
  uint_large  size  = 0U;

  c_test_succeed(nexus_filesystem_bytes_read_allocated(&path, &bytes, &size));
  text = nexus_data_arena_text_copy(arena, (const char *)bytes, size);
  nexus_memory_deallocate(bytes);

  return text;
}

/* Summary: TRUE when there is a file or directory at relative below directory. */
static boolean c_test_exists(const NexusPath *directory, const char *relative) {
  NexusPath path   = c_test_path(directory, relative);
  boolean   exists = FALSE;

  c_test_succeed(nexus_filesystem_path_exists(&path, &exists, FALSE));

  return exists;
}

/*
Summary: writes an unsealed package in root/name holding a plugin's binary.
  members is what the manifest says besides its format, id, name, version and
  binary, each entry beginning with a comma.
*/
static NexusPath c_test_package_write(const NexusPath *root, const char *name, const char *identifier, const char *version, const char *plugin,
                                      const char *members) {
  NexusPath directory = c_test_path(root, name);
  NexusPath binary    = c_test_path(&directory, C_TEST_BINARY);
  char      manifest[1024];

  nexus_strings_string_format_with_truncation(manifest, NEXUS_SIZEOF(manifest),
                                              "{\"concordia\":1,\"id\":\"%s\",\"name\":\"%s\",\"version\":\"%s\",\"binary\":\"" C_TEST_BINARY "\"%s}",
                                              identifier, identifier, version, members);
  c_test_file_write(&directory, "concordia.json", manifest);
  c_test_file_copy(plugin, &binary);

  return directory;
}

/* Summary: the manifest of a package directory, parsed. */
static const NexusJson *c_test_manifest_read(NexusDataArena *arena, const NexusPath *directory) {
  const char      *text     = c_test_manifest_text(arena, directory);
  const NexusJson *manifest = NULL;

  c_test_succeed(nexus_json_parse(arena, text, nexus_strings_string_length_get(text), &manifest));

  return manifest;
}

/* Summary: requires that sealing recorded exactly these interfaces. */
static void c_test_interfaces_expect(const NexusPath *directory, const char *expected, int line) {
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(0U);
  NexusJsonWriter    writer  = nexus_json_writer_create(&builder);
  NexusDataArena     arena;
  const NexusJson   *recorded;

  nexus_data_arena_initialize(&arena);
  recorded = nexus_json_member_get(c_test_manifest_read(&arena, directory), "interfaces");

  if (recorded == NULL) {
    c_test_failure_report(__FILE__, line, "no interfaces recorded");
  } else {
    nexus_json_writer_value(&writer, recorded);
    c_test_succeed(nexus_json_writer_finish(&writer));

    if (!nexus_strings_string_equals(nexus_strings_string_builder_string_get(&builder), expected)) {
      c_test_failure_report(__FILE__, line, nexus_strings_string_builder_string_get(&builder));
    }
  }

  nexus_strings_string_builder_destroy(&builder);
  nexus_data_arena_release(&arena);
}

#define C_TEST_REQUIRED(id) "{\"id\":\"" id "\",\"version\":\"1.0.0\",\"functions\":1,\"optional\":false,\"accepts\":\"^1.0.0\"}"
#define C_TEST_PROVIDED(id) "{\"id\":\"" id "\",\"version\":\"1.0.0\",\"functions\":1}"

/* Summary: sealing records what the binary declares, and refuses a binary that is not the package's. */
static void c_test_seal_binary(const CTestHost *host, const NexusPath *root) {
  NexusPath directory;
  uint32    constructed = c_test_constructed;

  directory = c_test_package_write(root, "sealed-base", "base", "1.0.0", C_TEST_PLUGIN_BASE, "");
  c_test_succeed(concordia_package_seal(host->proteus, &directory, c_test_seed));
  c_test_interfaces_expect(&directory, "{\"requires\":[" C_TEST_REQUIRED("test.journal") "],\"provides\":[" C_TEST_PROVIDED("test.greeting") "]}",
                           __LINE__);

  directory = c_test_package_write(root, "sealed-app", "app", "1.0.0", C_TEST_PLUGIN_APP, "");
  c_test_succeed(concordia_package_seal(host->proteus, &directory, c_test_seed));
  c_test_interfaces_expect(
      &directory,
      "{\"requires\":[" C_TEST_REQUIRED("test.journal") "," C_TEST_REQUIRED("test.greeting") "],\"provides\":[" C_TEST_PROVIDED("test.probe") "]}",
      __LINE__);

  directory = c_test_package_write(root, "misnamed", "wrong", "1.0.0", C_TEST_PLUGIN_BASE, "");
  C_TEST_REQUIRE(concordia_package_seal(host->proteus, &directory, c_test_seed)->code == GLOBAL_NEXUS_JSON_ERROR_REFUSED);
  C_TEST_REQUIRE(!c_test_exists(&directory, "concordia.sig"));

  directory = c_test_package_write(root, "misnumbered", "base", "1.0.1", C_TEST_PLUGIN_BASE, "");
  C_TEST_REQUIRE(concordia_package_seal(host->proteus, &directory, c_test_seed)->code == GLOBAL_NEXUS_JSON_ERROR_REFUSED);

  directory = c_test_package_write(root, "runtimeless", "base", "1.0.0", C_TEST_PLUGIN_BASE, "");
  C_TEST_REQUIRE(concordia_package_seal(NULL, &directory, c_test_seed)->code == GLOBAL_NEXUS_JSON_ERROR_REFUSED);

  C_TEST_REQUIRE(c_test_constructed == constructed);
}

int main(void) {
  NexusPath root;
  CTestHost host;

  c_test_succeed(nexus_filesystem_directory_temporary_create("concordia", &root));
  c_test_host_create(&host);
  c_test_trust_apply(&host);
  c_test_seal_binary(&host, &root);
  c_test_host_destroy(&host);
  c_test_succeed(nexus_filesystem_directory_delete(&root, TRUE));

  return c_test_failures == 0 ? 0 : 1;
}
