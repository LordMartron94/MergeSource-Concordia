#include <nexus.h>
#include <echo.h>
#include <proteus.h>
#include <proteus_plugin_api.h>

#include "../concordia.h"
#include "./c_session_interfaces.h"
#include "./c_test.h"

#define C_TEST_PATCH_FILE "p.json"

#define C_TEST_BINARY "plugin.so"
#define C_TEST_DIE    "die" /* the argument of the run that is to die */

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

  NEXUS_PROGRAM_CHECK(echo_runtime_create(NULL, &host->echo));
  NEXUS_PROGRAM_CHECK(echo_sink_simple_terminal_create(NULL, NULL, NTP_MILLI_SECOND, &sink));
  NEXUS_PROGRAM_CHECK(echo_runtime_sink_register(host->echo, sink));
  NEXUS_PROGRAM_CHECK(echo_runtime_start(host->echo));
  host->proteus = proteus_runtime_create(host->echo, NULL);
}

static void c_test_host_destroy(CTestHost *host) {
  proteus_runtime_destroy(host->proteus);
  NEXUS_PROGRAM_CHECK(echo_runtime_close(host->echo));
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
  ConcordiaSigner signers[2];
  ConcordiaTrust  trust  = {NULL, 2U, TRUE};
  PPluginLoader  *loader = c_test_loader_create(host);

  signers[0].identifiers = "acme.*";
  signers[1].identifiers = "base";
  NEXUS_PROGRAM_CHECK(nexus_signature_ed25519_public_key_get(c_test_seed, signers[0].public_key));
  NEXUS_PROGRAM_CHECK(nexus_signature_ed25519_public_key_get(c_test_seed, signers[1].public_key));
  trust.signers = signers;

  NEXUS_PROGRAM_CHECK(concordia_trust_loader_apply(&trust, loader));
  C_TEST_REQUIRE(proteus_plugin_loader_trusted_signer_contains(loader, signers[0].public_key, "acme.*"));
  C_TEST_REQUIRE(proteus_plugin_loader_trusted_signer_contains(loader, signers[1].public_key, "base"));

  /* A key of zeros is nobody's. */
  nexus_memory_bytes_clear(signers[0].public_key, NEXUS_SIZEOF(signers[0].public_key));
  trust.signer_count = 1U;
  C_TEST_REQUIRE(concordia_trust_loader_apply(&trust, loader)->code != GLOBAL_NEXUS_ERROR_SUCCESS);

  proteus_plugin_loader_destroy(loader);
}

static void c_test_file_copy(const char *from, const NexusPath *target) {
  NexusPath source = nexus_filesystem_path_create(from);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_copy(&source, target));
}

/* Summary: the text of a package's manifest, in the arena. */
static const char *c_test_manifest_text(NexusDataArena *arena, const NexusPath *directory) {
  NexusPath   path = c_test_path(directory, C_TEST_MANIFEST_FILE);
  const char *text;
  byte       *bytes = NULL;
  uint_large  size  = 0U;

  NEXUS_PROGRAM_CHECK(nexus_filesystem_bytes_read_allocated(&path, &bytes, &size));
  text = nexus_data_arena_text_copy(arena, (const char *)bytes, size);
  nexus_memory_deallocate(bytes);

  return text;
}

/* Summary: TRUE when there is a file or directory at relative below directory. */
static boolean c_test_exists(const NexusPath *directory, const char *relative) {
  NexusPath path   = c_test_path(directory, relative);
  boolean   exists = FALSE;

  NEXUS_PROGRAM_CHECK(nexus_filesystem_path_exists(&path, &exists, FALSE));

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
  c_test_file_write(&directory, C_TEST_MANIFEST_FILE, manifest);
  c_test_file_copy(plugin, &binary);

  return directory;
}

/* Summary: the manifest of a package directory, parsed. */
static const NexusJson *c_test_manifest_read(NexusDataArena *arena, const NexusPath *directory) {
  const char      *text     = c_test_manifest_text(arena, directory);
  const NexusJson *manifest = NULL;

  NEXUS_PROGRAM_CHECK(nexus_json_parse(arena, text, nexus_strings_string_length_get(text), &manifest));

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
    NEXUS_PROGRAM_CHECK(nexus_json_writer_finish(&writer));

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
  NEXUS_PROGRAM_CHECK(concordia_package_seal(host->proteus, &directory, c_test_seed));
  c_test_interfaces_expect(&directory, "{\"requires\":[" C_TEST_REQUIRED("test.journal") "],\"provides\":[" C_TEST_PROVIDED("test.greeting") "]}",
                           __LINE__);

  directory = c_test_package_write(root, "sealed-app", "app", "1.0.0", C_TEST_PLUGIN_APP, "");
  NEXUS_PROGRAM_CHECK(concordia_package_seal(host->proteus, &directory, c_test_seed));
  c_test_interfaces_expect(
      &directory,
      "{\"requires\":[" C_TEST_REQUIRED("test.journal") "," C_TEST_REQUIRED("test.greeting") "],\"provides\":[" C_TEST_PROVIDED("test.probe") "]}",
      __LINE__);

  directory = c_test_package_write(root, "misnamed", "wrong", "1.0.0", C_TEST_PLUGIN_BASE, "");
  C_TEST_REQUIRE(concordia_package_seal(host->proteus, &directory, c_test_seed)->code == GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST);
  C_TEST_REQUIRE(!c_test_exists(&directory, C_TEST_SIGNATURE_FILE));

  directory = c_test_package_write(root, "misnumbered", "base", "1.0.1", C_TEST_PLUGIN_BASE, "");
  C_TEST_REQUIRE(concordia_package_seal(host->proteus, &directory, c_test_seed)->code == GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST);

  directory = c_test_package_write(root, "runtimeless", "base", "1.0.0", C_TEST_PLUGIN_BASE, "");
  C_TEST_REQUIRE(concordia_package_seal(NULL, &directory, c_test_seed)->code == GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST);

  C_TEST_REQUIRE(c_test_constructed == constructed);
}

#define C_TEST_PACKAGES_MAXIMUM 8U

/* One application run over some packages: what its plugins report, and a loader. */
typedef struct CTestRun {
  NexusDataArena    arena;
  ConcordiaCatalog *catalog;
  ConcordiaProfile  profile;
  PPluginLoader    *loader;
  CTestJournal      journal;
  CTestProbe        probe;
  CTestReader       reader;
  CTestChain        chain;

  char       written[512]; /* What the plugins reported, in order. */
  uint_large length;

  const NexusPath *journal_path;  /* when set, read at each report */
  char             starting[256]; /* what the journal then named */

  const NexusPath *journal_to_block; /* when set, made a directory at the next report */
} CTestRun;

static void c_test_run_note(void *context, const char *event) {
  CTestRun  *run  = (CTestRun *)context;
  uint_large size = nexus_strings_string_length_get(event);

  NEXUS_PROGRAM_PRECONDITION_ALWAYS(run->length + size < NEXUS_SIZEOF(run->written), "the journal is full");
  nexus_memory_bytes_copy(event, run->written + run->length, size);
  run->length += size;

  if (run->journal_to_block != NULL) {
    NEXUS_PROGRAM_CHECK(nexus_filesystem_file_delete(run->journal_to_block));
    NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(run->journal_to_block));
    run->journal_to_block = NULL;
  }

  if (run->journal_path != NULL) {
    const char *identifier = NULL;

    NEXUS_PROGRAM_CHECK(concordia_journal_read(&run->arena, run->journal_path, &identifier));
    nexus_strings_string_format_with_truncation(run->starting + nexus_strings_string_length_get(run->starting),
                                                NEXUS_SIZEOF(run->starting) - nexus_strings_string_length_get(run->starting), "%s;",
                                                identifier == NULL ? "-" : identifier);
  }
}

/* Summary: a run that offers the journal and can look at a plugin's probe. */
static void c_test_run_create(const CTestHost *host, CTestRun *run, PPluginLoader *loader) {
  nexus_memory_object_clear(*run);
  nexus_data_arena_initialize(&run->arena);
  run->catalog         = concordia_catalog_create(&run->arena);
  run->loader          = loader != NULL ? loader : c_test_loader_create(host);
  run->journal.context = run;
  run->journal.note    = c_test_run_note;
  PROTEUS_PROVIDE(run->loader, CTestJournal, &run->journal);
  PROTEUS_REQUIRE(run->loader, CTestProbe, NULL, PROTEUS_OPTIONAL);
  PROTEUS_REQUIRE(run->loader, CTestReader, NULL, PROTEUS_OPTIONAL);
  PROTEUS_REQUIRE(run->loader, CTestChain, NULL, PROTEUS_OPTIONAL);
}

static void c_test_run_destroy(CTestRun *run) {
  proteus_plugin_loader_destroy(run->loader);
  nexus_data_arena_release(&run->arena);
}

/* Summary: adds a written package to the run's catalog and enables it. */
static void c_test_run_add(CTestRun *run, const NexusPath *directory, const char *identifier) {
  ConcordiaSigner signer;
  ConcordiaTrust  trust = {NULL, 1U, TRUE};

  signer.identifiers = identifier;
  NEXUS_PROGRAM_CHECK(nexus_signature_ed25519_public_key_get(c_test_seed, signer.public_key));
  trust.signers = &signer;
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(run->catalog, directory, &trust));
  C_TEST_REQUIRE(concordia_catalog_issues_get(run->catalog).count == 0U);
  concordia_profile_enable(&run->arena, &run->profile, identifier, NULL);
}

/* Summary: writes root/scenario/identifier around a plugin, or as data alone when plugin is NULL, seals and adds it. */
static NexusPath c_test_run_package(const CTestHost *host, CTestRun *run, const NexusPath *root, const char *identifier, const char *plugin,
                                    const char *members) {
  NexusPath directory;
  char      manifest[1024];

  if (plugin != NULL) {
    directory = c_test_package_write(root, identifier, identifier, "1.0.0", plugin, members);
  } else {
    directory = c_test_path(root, identifier);
    nexus_strings_string_format_with_truncation(
        manifest, NEXUS_SIZEOF(manifest), "{\"concordia\":1,\"id\":\"%s\",\"name\":\"%s\",\"version\":\"1.0.0\"%s}", identifier, identifier, members);
    c_test_file_write(&directory, C_TEST_MANIFEST_FILE, manifest);
  }

  NEXUS_PROGRAM_CHECK(concordia_package_seal(host->proteus, &directory, c_test_seed));
  c_test_run_add(run, &directory, identifier);

  return directory;
}

static ConcordiaSession *c_test_run_start(CTestRun *run, const NexusPath *journal) {
  const ConcordiaPlan *plan    = concordia_plan_compute(&run->arena, run->catalog, &run->profile);
  ConcordiaSession    *session = NULL;

  NEXUS_PROGRAM_CHECK(concordia_session_start(run->catalog, plan, run->loader, journal, &session));

  return session;
}

/* Summary: what the greeting that reached a started consumer answers. */
static int32 c_test_run_probe(CTestRun *run, const ConcordiaSession *session, const char *identifier) {
  PPlugin *plugin = concordia_session_plugin_get(session, identifier);

  if (plugin == NULL) {
    return -2;
  }

  NEXUS_PROGRAM_CHECK(PROTEUS_BIND(run->loader, plugin, CTestProbe, &run->probe));

  return run->probe.greeting_build == NULL ? -3 : run->probe.greeting_build(run->probe.context);
}

static void c_test_run_written_expect(CTestRun *run, const char *expected, int line) {
  if (!nexus_strings_string_equals(run->written, expected)) {
    c_test_failure_report(__FILE__, line, run->written);
  }
}

#define C_TEST_REQUIRES(id) ",\"requires\":[{\"id\":\"" id "\"}]"

/* Summary: plugins start in plan order and stop in reverse; content alone has nothing to start. */
static void c_test_session(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "session");
  ConcordiaSession *session;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "app", C_TEST_PLUGIN_APP, C_TEST_REQUIRES("base"));
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");
  c_test_run_package(host, &run, &directory, "content", NULL, C_TEST_REQUIRES("app"));

  session = c_test_run_start(&run, NULL);
  c_test_run_written_expect(&run, "base+ app+ ", __LINE__);
  C_TEST_REQUIRE(concordia_session_issues_get(session).count == 0U);
  C_TEST_REQUIRE(concordia_session_plugin_get(session, "base") != NULL);
  C_TEST_REQUIRE(concordia_session_plugin_get(session, "content") == NULL);
  C_TEST_REQUIRE(concordia_session_plugin_get(session, "absent") == NULL);

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_written_expect(&run, "base+ app+ app- base- ", __LINE__);
  c_test_run_destroy(&run);
}

/*
Summary: a requirement that a forced order runs against does not leave the
  package out: both plugins start, in the forced order.
*/
static void c_test_forced_order(const CTestHost *host, const NexusPath *root) {
  static const ConcordiaOverride forced    = {COK_ORDER_AFTER, "app", "base"};
  NexusPath                      directory = c_test_path(root, "forced-order");
  ConcordiaSession              *session;
  CTestRun                       run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "app", C_TEST_PLUGIN_APP, C_TEST_REQUIRES("base"));
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, C_TEST_REQUIRES("app"));
  concordia_profile_override_add(&run.arena, &run.profile, &forced);

  session = c_test_run_start(&run, NULL);
  c_test_run_written_expect(&run, "base+ app+ ", __LINE__);
  C_TEST_REQUIRE(concordia_session_issues_get(session).count == 0U);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

static int32 c_test_host_greeting_build(void *context) {
  (void)context;

  return 9;
}

/* Summary: a consumer is connected to what it requires or uses, the last in load order of several. */
static void c_test_connection(const CTestHost *host, const NexusPath *root) {
  static const char *const names[]   = {"connect-uses", "connect-requires", "connect-named"};
  static const char *const members[] = {C_TEST_REQUIRES("base") ",\"uses\":[{\"id\":\"other\"}]",
                                        C_TEST_REQUIRES("other") ",\"uses\":[{\"id\":\"base\"}]", C_TEST_REQUIRES("base")};
  static const int32       answers[] = {2, 2, 1};

  ConcordiaSession *session;
  CTestGreeting     greeting = {NULL, c_test_host_greeting_build};
  NexusPath         directory;
  CTestRun          run;
  uint32            i;

  /* "other" loads after "base" by its identifier; in the last case nothing names it. */
  for (i = 0U; i < NEXUS_SIZEOF(members) / NEXUS_SIZEOF(members[0]); i++) {
    directory = c_test_path(root, names[i]);
    c_test_run_create(host, &run, NULL);
    c_test_run_package(host, &run, &directory, "app", C_TEST_PLUGIN_APP, members[i]);
    c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");
    c_test_run_package(host, &run, &directory, "other", C_TEST_PLUGIN_OTHER, "");
    session = c_test_run_start(&run, NULL);
    C_TEST_REQUIRE(c_test_run_probe(&run, session, "app") == answers[i]);
    NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
    c_test_run_destroy(&run);
  }

  /* What the host offers is not connected to a plugin. */
  directory = c_test_path(root, "connect-host");
  c_test_run_create(host, &run, NULL);
  PROTEUS_PROVIDE(run.loader, CTestGreeting, &greeting);
  c_test_run_package(host, &run, &directory, "app", C_TEST_PLUGIN_APP, C_TEST_REQUIRES("base"));
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");
  session = c_test_run_start(&run, NULL);
  C_TEST_REQUIRE(c_test_run_probe(&run, session, "app") == 9);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

#define C_TEST_GREETER ",\"provides\":[{\"name\":\"greeter\"}]"

/* Summary: a requirement of a provided name connects to who provides it. */
static void c_test_connection_by_name(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "connect-name");
  ConcordiaSession *session;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "app", C_TEST_PLUGIN_APP, C_TEST_REQUIRES("greeter"));
  c_test_run_package(host, &run, &directory, "other", C_TEST_PLUGIN_OTHER, C_TEST_GREETER);
  session = c_test_run_start(&run, NULL);
  C_TEST_REQUIRE(c_test_run_probe(&run, session, "app") == 2);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/* Summary: requires that the issue at index is of kind and names package, other and cause; other and cause may be NULL. */
static void c_test_issue_expect(ConcordiaIssues issues, uint32 index, ConcordiaIssueKind kind, const char *package, const char *other,
                                const char *cause, int line) {
  const ConcordiaIssue *issue;

  if (index >= issues.count) {
    c_test_failure_report(__FILE__, line, package);

    return;
  }

  issue = &issues.items[index];

  if (issue->kind != kind || issue->is_warning || !nexus_strings_string_equals(issue->package, package) ||
      (other == NULL ? issue->other != NULL : issue->other == NULL || !nexus_strings_string_equals(issue->other, other)) ||
      (cause == NULL ? issue->cause != NULL : issue->cause == NULL || !nexus_strings_string_equals(issue->cause, cause))) {
    c_test_failure_report(__FILE__, line, issue->package);
  }
}

static void c_test_detail_expect(ConcordiaIssues issues, uint32 index, const char *fault, int line) {
  const char *detail = index < issues.count && issues.items[index].detail != NULL ? issues.items[index].detail : "no detail";

  if (nexus_strings_string_find(detail, fault) == NULL) {
    c_test_failure_report(__FILE__, line, detail);
  }
}

/* Summary: a plugin that fails to start is skipped with what requires it, and the rest load. */
static void c_test_failure(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "failure");
  ConcordiaSession *session;
  ConcordiaIssues   issues;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");
  c_test_run_package(host, &run, &directory, "failing", C_TEST_PLUGIN_FAILING, "");
  c_test_run_package(host, &run, &directory, "needs", NULL, C_TEST_REQUIRES("failing"));
  c_test_run_package(host, &run, &directory, "onward", NULL, C_TEST_REQUIRES("needs"));
  c_test_run_package(host, &run, &directory, "app", C_TEST_PLUGIN_APP, C_TEST_REQUIRES("base") ",\"uses\":[{\"id\":\"failing\"}]");

  session = c_test_run_start(&run, NULL);
  c_test_run_written_expect(&run, "base+ failing+ app+ ", __LINE__);
  issues = concordia_session_issues_get(session);
  C_TEST_REQUIRE(issues.count == 3U);
  c_test_issue_expect(issues, 0U, CIK_LOAD_FAILED, "failing", NULL, NULL, __LINE__);
  c_test_issue_expect(issues, 1U, CIK_REQUIREMENT_LEFT_OUT, "needs", "failing", "failing", __LINE__);
  c_test_issue_expect(issues, 2U, CIK_REQUIREMENT_LEFT_OUT, "onward", "needs", "failing", __LINE__);
  c_test_detail_expect(issues, 0U, "failed during initialization: cannot start", __LINE__);
  C_TEST_REQUIRE(concordia_session_plugin_get(session, "failing") == NULL);
  C_TEST_REQUIRE(c_test_run_probe(&run, session, "app") == 1);

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_written_expect(&run, "base+ failing+ app+ app- base- ", __LINE__);
  c_test_run_destroy(&run);
}

/* Summary: replaces the first from in a sealed manifest and drops the signature, which no longer fits. */
static void c_test_manifest_change(const NexusPath *directory, const char *from, const char *replacement) {
  NexusDataArena arena;
  NexusPath      signature = c_test_path(directory, C_TEST_SIGNATURE_FILE);
  const char    *text;
  const char    *found;
  char           changed[2048];

  nexus_data_arena_initialize(&arena);
  text  = c_test_manifest_text(&arena, directory);
  found = nexus_strings_string_find(text, from);
  NEXUS_PROGRAM_PRECONDITION_ALWAYS(found != NULL, "the manifest does not say what is to change");
  nexus_strings_string_format_with_truncation(changed, NEXUS_SIZEOF(changed), "%.*s%s%s", (int32)(found - text), text, replacement,
                                              found + nexus_strings_string_length_get(from));
  c_test_file_write(directory, C_TEST_MANIFEST_FILE, changed);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_delete(&signature));
  nexus_data_arena_release(&arena);
}

/* Summary: a loader that loads anything, so that only Concordia can refuse. */
static PPluginLoader *c_test_open_loader_create(const CTestHost *host) {
  PPluginLoaderConfiguration configuration;

  nexus_memory_object_clear(configuration);
  configuration.security_policy.allow_unauthenticated = TRUE;

  return proteus_plugin_loader_create(host->proteus, configuration);
}

/* How a package comes to differ from its binary. */
typedef struct CTestMismatch {
  const char *scenario;
  const char *from; /* replaced in the sealed manifest; NULL: a byte is added to the binary */
  const char *to;
  const char *identifier;
  const char *fault;
  boolean     is_open; /* whether the loader would load anything */
  int         line;
} CTestMismatch;

/* Summary: a binary that is not what its manifest says is refused before any of its code runs. */
static void c_test_mismatches(const CTestHost *host, const NexusPath *root) {
  static const CTestMismatch cases[] = {
      {"changed-binary", NULL, NULL, "base", "differs from its hash", TRUE, __LINE__},
      {"other-identifier", "\"id\":\"base\"", "\"id\":\"wrong\"", "wrong", "another identifier or version", TRUE, __LINE__},
      {"other-version", "\"version\":\"1.0.0\"", "\"version\":\"1.0.1\"", "base", "another identifier or version", TRUE, __LINE__},
      {"unknown-identifier", "\"id\":\"base\"", "\"id\":\"wrong\"", "wrong", "base@", FALSE, __LINE__},
      {"other-interfaces", "test.greeting", "test.greetinx", "base", "interfaces differ", FALSE, __LINE__}};

  ConcordiaSession *session;
  ConcordiaIssues   issues;
  NexusPath         scenario;
  NexusPath         directory;
  NexusPath         binary;
  CTestRun          run;
  uint32            constructed;
  uint32            i;

  for (i = 0U; i < NEXUS_SIZEOF(cases) / NEXUS_SIZEOF(cases[0]); i++) {
    scenario  = c_test_path(root, cases[i].scenario);
    directory = c_test_package_write(&scenario, "package", "base", "1.0.0", C_TEST_PLUGIN_BASE, "");
    NEXUS_PROGRAM_CHECK(concordia_package_seal(host->proteus, &directory, c_test_seed));

    if (cases[i].from != NULL) {
      c_test_manifest_change(&directory, cases[i].from, cases[i].to);
    }

    c_test_run_create(host, &run, cases[i].is_open ? c_test_open_loader_create(host) : NULL);
    c_test_run_add(&run, &directory, cases[i].identifier);

    if (cases[i].from == NULL) {
      binary = c_test_path(&directory, C_TEST_BINARY);
      NEXUS_PROGRAM_CHECK(nexus_filesystem_bytes_append(&binary, (const byte *)"x", 1U));
    }

    constructed = c_test_constructed;
    session     = c_test_run_start(&run, NULL);
    issues      = concordia_session_issues_get(session);

    if (c_test_constructed != constructed || issues.count != 1U || run.length != 0U ||
        concordia_session_plugin_get(session, cases[i].identifier) != NULL) {
      c_test_failure_report(__FILE__, cases[i].line, cases[i].scenario);
    }

    c_test_issue_expect(issues, 0U, CIK_LOAD_FAILED, cases[i].identifier, NULL, NULL, cases[i].line);
    c_test_detail_expect(issues, 0U, cases[i].fault, cases[i].line);
    NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
    c_test_run_destroy(&run);
  }
}

/* Summary: writes and adds a package whose one patch file adds a record named as the package is. */
static void c_test_patched_package(const CTestHost *host, CTestRun *run, const NexusPath *root, const char *identifier, const char *plugin,
                                   const char *members) {
  NexusPath directory = c_test_path(root, identifier);
  char      text[256];

  (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text),
                                                    "[{\"op\":\"add-record\",\"type\":\"mod\",\"record\":\"%s\",\"value\":{}}]", identifier);
  c_test_file_write(&directory, C_TEST_PATCH_FILE, text);
  (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), ",\"patches\":[\"p.json\"]%s", members);
  c_test_run_package(host, run, root, identifier, plugin, text);
}

/* Summary: with a session, a package that did not start patches nothing; without one, every planned package does. */
static void c_test_data(const CTestHost *host, const NexusPath *root) {
  NexusPath            directory = c_test_path(root, "data");
  const ConcordiaData *data;
  const ConcordiaPlan *plan;
  ConcordiaSession    *session;
  CTestRun             run;

  c_test_run_create(host, &run, NULL);
  c_test_patched_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");
  c_test_patched_package(host, &run, &directory, "failing", C_TEST_PLUGIN_FAILING, "");
  c_test_patched_package(host, &run, &directory, "needy", NULL, C_TEST_REQUIRES("failing"));
  plan    = concordia_plan_compute(&run.arena, run.catalog, &run.profile);
  session = c_test_run_start(&run, NULL);

  data = concordia_data_compute(&run.arena, run.catalog, plan, session);
  C_TEST_REQUIRE(concordia_data_record_count(data, "mod") == 1U);
  C_TEST_REQUIRE(concordia_data_record_get(data, "mod", "base") != NULL);

  data = concordia_data_compute(&run.arena, run.catalog, plan, NULL);
  C_TEST_REQUIRE(concordia_data_record_count(data, "mod") == 3U);

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/* Summary: writes and adds a content package with one patch file, p.json. */
static void c_test_content_package(const CTestHost *host, CTestRun *run, const NexusPath *root, const char *identifier, const char *patches,
                                   const char *members) {
  NexusPath directory = c_test_path(root, identifier);
  char      text[256];

  c_test_file_write(&directory, C_TEST_PATCH_FILE, patches);
  (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), ",\"patches\":[\"p.json\"]%s", members);
  c_test_run_package(host, run, root, identifier, NULL, text);
}

#define C_TEST_SWORD_ADD    "[{\"op\":\"add-record\",\"type\":\"weapon\",\"record\":\"sword\",\"value\":{\"damage\":10}}]"
#define C_TEST_SWORD_SET(n) "[{\"op\":\"set\",\"type\":\"weapon\",\"record\":\"sword\",\"field\":\"damage\",\"value\":" n "}]"

/*
Summary: a plugin reads nothing while it loads. Once started it reads what
  another package patched, nothing from one that failed, and nothing for a
  type, record or field that is not there.
*/
static void c_test_values(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "values");
  ConcordiaSession *session;
  PPlugin          *plugin;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_content_package(host, &run, &directory, "weapons", C_TEST_SWORD_ADD, "");
  c_test_content_package(host, &run, &directory, "rebalance", C_TEST_SWORD_SET("12"), C_TEST_REQUIRES("weapons"));
  c_test_patched_package(host, &run, &directory, "failing", C_TEST_PLUGIN_FAILING, "");
  c_test_run_package(host, &run, &directory, "reader", C_TEST_PLUGIN_READER, "");
  session = c_test_run_start(&run, NULL);
  plugin  = concordia_session_plugin_get(session, "reader");
  C_TEST_REQUIRE(plugin != NULL);
  C_TEST_REQUIRE(nexus_strings_string_equals(run.written, "failing+ reader+ none "));

  if (plugin != NULL) {
    NEXUS_PROGRAM_CHECK(PROTEUS_BIND(run.loader, plugin, CTestReader, &run.reader));
    run.length = 0U;
    nexus_memory_bytes_clear(run.written, NEXUS_SIZEOF(run.written));
    CTestReader_report(&run.reader, "weapon", "sword", "damage");
    CTestReader_report(&run.reader, "mod", "failing", "damage");
    CTestReader_report(&run.reader, "armour", "sword", "damage");
    CTestReader_report(&run.reader, "weapon", "axe", "damage");
    CTestReader_report(&run.reader, "weapon", "sword", "weight");
    C_TEST_REQUIRE(nexus_strings_string_equals(run.written, "12none none none none "));
  }

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/* Summary: what the chain of the started owner answers. */
static int32 c_test_run_damage(CTestRun *run, const ConcordiaSession *session, const char *identifier) {
  PPlugin *plugin = concordia_session_plugin_get(session, identifier);

  if (plugin == NULL) {
    return -2;
  }

  NEXUS_PROGRAM_CHECK(PROTEUS_BIND(run->loader, plugin, CTestChain, &run->chain));

  return run->chain.damage == NULL ? -3 : CTestChain_damage(&run->chain);
}

/* What a package with a hook says of it. */
#define C_TEST_DECLARES        ",\"declares\":[\"" C_TEST_POINT "\"]"
#define C_TEST_HOOKS           ",\"hooks\":[{\"point\":\"" C_TEST_POINT "\"}]"
#define C_TEST_HOOKS_OF(owner) C_TEST_REQUIRES(owner) C_TEST_HOOKS

/* Summary: a hook changes what the owner's chain answers, and the later plugin in load order is called first. */
static void c_test_hook_chain(const CTestHost *host, const NexusPath *root) {
  static const char *const names[]   = {"chain", "chain-reordered"};
  static const char *const members[] = {C_TEST_HOOKS_OF("owner"), C_TEST_HOOKS_OF("owner") ",\"after\":[\"second\"]"};
  static const int32       answers[] = {123, 132};

  ConcordiaSession *session;
  NexusPath         directory;
  CTestRun          run;
  uint32            i;

  for (i = 0U; i < NEXUS_SIZEOF(members) / NEXUS_SIZEOF(members[0]); i++) {
    directory = c_test_path(root, names[i]);
    c_test_run_create(host, &run, NULL);
    c_test_run_package(host, &run, &directory, "second", C_TEST_PLUGIN_SECOND, C_TEST_HOOKS_OF("owner"));
    c_test_run_package(host, &run, &directory, "first", C_TEST_PLUGIN_FIRST, members[i]);
    c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
    session = c_test_run_start(&run, NULL);
    C_TEST_REQUIRE(concordia_session_issues_get(session).count == 0U);
    C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == answers[i]);
    NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
    c_test_run_destroy(&run);
  }
}

/*
Summary: a hook on a point that nothing declared is refused, which is a warning
  about its package; the package still loads.
*/
static void c_test_hook_undeclared(const CTestHost *host, const NexusPath *root) {
  NexusPath             directory = c_test_path(root, "hook-undeclared");
  const ConcordiaIssue *issue;
  ConcordiaSession     *session;
  ConcordiaIssues       issues;
  CTestRun              run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "first", C_TEST_PLUGIN_FIRST, C_TEST_HOOKS);
  session = c_test_run_start(&run, NULL);
  c_test_run_written_expect(&run, "first+ no ", __LINE__);
  C_TEST_REQUIRE(concordia_session_plugin_get(session, "first") != NULL);
  issues = concordia_session_issues_get(session);
  C_TEST_REQUIRE(issues.count == 1U);

  if (issues.count == 1U) {
    issue = &issues.items[0];
    C_TEST_REQUIRE(issue->kind == CIK_HOOK_REFUSED && issue->is_warning);
    C_TEST_REQUIRE(nexus_strings_string_equals(concordia_issue_format(&run.arena, issue),
                                               "Package first has a hook that was not added, on " C_TEST_POINT ": no such point is declared."));
  }

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

#define C_TEST_REPLACES_OF(owner) C_TEST_REQUIRES(owner) ",\"hooks\":[{\"point\":\"" C_TEST_POINT "\",\"replaces\":true}]"

/*
Summary: a replacement answers in place of the links before it, and a later hook
  still runs around it. Of two replacements the later wins, with a warning that
  names both packages.
*/
static void c_test_hook_replacement(const CTestHost *host, const NexusPath *root) {
  NexusPath             directory = c_test_path(root, "hook-replaced");
  const ConcordiaIssue *issue;
  ConcordiaSession     *session;
  ConcordiaIssues       issues;
  CTestRun              run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "first", C_TEST_PLUGIN_FIRST, C_TEST_HOOKS_OF("owner"));
  c_test_run_package(host, &run, &directory, "replacer", C_TEST_PLUGIN_REPLACER, C_TEST_REPLACES_OF("owner"));
  c_test_run_package(host, &run, &directory, "second", C_TEST_PLUGIN_SECOND, C_TEST_HOOKS_OF("owner"));
  session = c_test_run_start(&run, NULL);
  C_TEST_REQUIRE(concordia_session_issues_get(session).count == 0U);
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == 43);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);

  directory = c_test_path(root, "hook-replaced-twice");
  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "replacer", C_TEST_PLUGIN_REPLACER, C_TEST_REPLACES_OF("owner"));
  c_test_run_package(host, &run, &directory, "usurper", C_TEST_PLUGIN_USURPER, C_TEST_REPLACES_OF("owner"));
  session = c_test_run_start(&run, NULL);
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == 5);
  issues = concordia_session_issues_get(session);
  C_TEST_REQUIRE(issues.count == 1U);

  if (issues.count == 1U) {
    issue = &issues.items[0];
    C_TEST_REQUIRE(issue->kind == CIK_HOOK_REPLACED_TWICE && issue->is_warning);
    C_TEST_REQUIRE(nexus_strings_string_equals(concordia_issue_format(&run.arena, issue),
                                               "Package usurper replaces a hook point that replacer also replaces: " C_TEST_POINT "."));
  }

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/* Summary: a plugin that fails to start leaves no point and no hook behind. */
static void c_test_hook_failure(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "hook-failed");
  ConcordiaSession *session;
  ConcordiaIssues   issues;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "broken", C_TEST_PLUGIN_BROKEN, C_TEST_REPLACES_OF("owner"));
  c_test_run_package(host, &run, &directory, "replacer", C_TEST_PLUGIN_REPLACER, C_TEST_REPLACES_OF("owner"));
  c_test_run_package(host, &run, &directory, "second", C_TEST_PLUGIN_SECOND, C_TEST_HOOKS_OF("owner"));
  session = c_test_run_start(&run, NULL);
  issues  = concordia_session_issues_get(session);
  C_TEST_REQUIRE(issues.count == 1U);
  c_test_issue_expect(issues, 0U, CIK_LOAD_FAILED, "broken", NULL, NULL, __LINE__);
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == 43);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);

  directory = c_test_path(root, "owner-failed");
  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "fallen", C_TEST_PLUGIN_FALLEN, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "first", C_TEST_PLUGIN_FIRST, C_TEST_HOOKS_OF("owner"));
  session = c_test_run_start(&run, NULL);
  C_TEST_REQUIRE(concordia_session_issues_get(session).count == 1U);
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == 12);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/*
Summary: a chain loses a plugin's hooks as that plugin unloads, so an owner
  that calls its point while it unloads reaches no unloaded code.
*/
static void c_test_hook_stop(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "hook-stop");
  ConcordiaSession *session;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "first", C_TEST_PLUGIN_FIRST, C_TEST_HOOKS_OF("owner"));
  c_test_run_package(host, &run, &directory, "second", C_TEST_PLUGIN_SECOND, C_TEST_HOOKS_OF("owner"));
  session    = c_test_run_start(&run, NULL);
  run.length = 0U;
  nexus_memory_bytes_clear(run.written, NEXUS_SIZEOF(run.written));
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_written_expect(&run, "second- first- original owner- ", __LINE__);
  c_test_run_destroy(&run);
}

/* How a manifest or the moment keeps a point or a hook from being taken. */
typedef struct CTestUnlisted {
  const char *scenario;
  const char *owner; /* what the owner's manifest says */
  const char *hooker;
  const char *detail; /* of the one issue */
  int32       answer; /* of the owner's chain */
  int         line;
} CTestUnlisted;

/*
Summary: a hook is added only as its manifest lists it, and only by a package
  that requires or uses the point's owner.
*/
static void c_test_hook_unlisted(const CTestHost *host, const NexusPath *root) {
  static const CTestUnlisted cases[] = {
      {"hook-unlisted", C_TEST_DECLARES, C_TEST_REQUIRES("owner"), "its manifest lists no hook on this point", 1, __LINE__},
      {"hook-stranger", C_TEST_DECLARES, C_TEST_HOOKS ",\"after\":[\"owner\"]", "neither requires nor uses", 1, __LINE__}};

  ConcordiaSession *session;
  ConcordiaIssues   issues;
  NexusPath         directory;
  CTestRun          run;
  uint32            i;

  for (i = 0U; i < NEXUS_SIZEOF(cases) / NEXUS_SIZEOF(cases[0]); i++) {
    directory = c_test_path(root, cases[i].scenario);
    c_test_run_create(host, &run, NULL);
    c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, cases[i].owner);
    c_test_run_package(host, &run, &directory, "first", C_TEST_PLUGIN_FIRST, cases[i].hooker);
    session = c_test_run_start(&run, NULL);
    c_test_run_written_expect(&run, "owner+ unready first+ no ", cases[i].line);
    issues = concordia_session_issues_get(session);

    if (issues.count != 1U || c_test_run_damage(&run, session, "owner") != cases[i].answer) {
      c_test_failure_report(__FILE__, cases[i].line, cases[i].scenario);
    }

    if (issues.count == 1U && (issues.items[0].kind != CIK_HOOK_REFUSED || !issues.items[0].is_warning)) {
      c_test_failure_report(__FILE__, cases[i].line, cases[i].scenario);
    }

    c_test_detail_expect(issues, 0U, cases[i].detail, cases[i].line);
    NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
    c_test_run_destroy(&run);
  }
}

/* Summary: requires a warning of kind about package, on point, whose sentence holds fault. */
static void c_test_warning_expect(NexusDataArena *arena, ConcordiaIssues issues, uint32 index, ConcordiaIssueKind kind, const char *package,
                                  const char *fault, int line) {
  const ConcordiaIssue *issue;

  if (index >= issues.count) {
    c_test_failure_report(__FILE__, line, package);

    return;
  }

  issue = &issues.items[index];

  if (issue->kind != kind || !issue->is_warning || !nexus_strings_string_equals(issue->package, package) ||
      nexus_strings_string_find(concordia_issue_format(arena, issue), fault) == NULL) {
    c_test_failure_report(__FILE__, line, concordia_issue_format(arena, issue));
  }
}

/*
Summary: a point keeps the function of the package that declared it first, which
  the second is told, and it gets no chain. A hook added once every plugin has
  started is refused.
*/
static void c_test_hook_taken(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "hook-taken");
  ConcordiaSession *session;
  ConcordiaIssues   issues;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "rival", C_TEST_PLUGIN_RIVAL, C_TEST_REQUIRES("owner") C_TEST_DECLARES);
  session = c_test_run_start(&run, NULL);
  issues  = concordia_session_issues_get(session);
  C_TEST_REQUIRE(issues.count == 1U);
  c_test_warning_expect(&run.arena, issues, 0U, CIK_HOOK_POINT_REFUSED, "rival",
                        "Package rival has a hook point that was refused, " C_TEST_POINT ": another package declared it first.", __LINE__);
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "rival") == -1);
  C_TEST_REQUIRE(!CTestChain_hook_late(&run.chain));
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == 1);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/* Summary: a point that its owner's manifest does not list is refused, and so is a hook on it. */
static void c_test_point_unlisted(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "point-unlisted");
  ConcordiaSession *session;
  ConcordiaIssues   issues;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, "");
  c_test_run_package(host, &run, &directory, "first", C_TEST_PLUGIN_FIRST, C_TEST_HOOKS_OF("owner"));
  session = c_test_run_start(&run, NULL);
  c_test_run_written_expect(&run, "owner+ unready first+ no ", __LINE__);
  issues = concordia_session_issues_get(session);
  C_TEST_REQUIRE(issues.count == 2U);
  c_test_warning_expect(&run.arena, issues, 0U, CIK_HOOK_POINT_REFUSED, "owner", "its manifest does not declare it", __LINE__);
  c_test_warning_expect(&run.arena, issues, 1U, CIK_HOOK_REFUSED, "first", "no such point is declared", __LINE__);
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == -1);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/*
Summary: what a plugin's table registers is that plugin's: a call into it while
  another plugin starts is credited to neither, and refused.
*/
static void c_test_hook_proxied(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "hook-proxied");
  ConcordiaSession *session;
  ConcordiaIssues   issues;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  c_test_run_package(host, &run, &directory, "proxy", C_TEST_PLUGIN_PROXY, C_TEST_HOOKS_OF("owner") ",\"declares\":[\"" C_TEST_LATE_POINT "\"]");
  session = c_test_run_start(&run, NULL);
  c_test_run_written_expect(&run, "owner+ unready proxy+ no ", __LINE__);
  issues = concordia_session_issues_get(session);
  C_TEST_REQUIRE(issues.count == 2U);
  c_test_warning_expect(&run.arena, issues, 0U, CIK_HOOK_REFUSED, "owner", "outside its own load", __LINE__);
  c_test_warning_expect(&run.arena, issues, 1U, CIK_HOOK_POINT_REFUSED, "owner", "outside its own load", __LINE__);
  C_TEST_REQUIRE(c_test_run_damage(&run, session, "owner") == 1);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/* Summary: a package that requires a name it alone provides loads in a session too. */
static void c_test_session_own_provision(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "own-provision");
  ConcordiaSession *session;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, ",\"requires\":[{\"id\":\"ui\"}],\"provides\":[{\"name\":\"ui\"}]");
  session = c_test_run_start(&run, NULL);
  C_TEST_REQUIRE(concordia_session_issues_get(session).count == 0U);
  C_TEST_REQUIRE(concordia_session_plugin_get(session, "base") != NULL);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/*
Summary: a start that fails and then cannot unload a plugin says both, and leaves
  the session to stop again.
*/
static void c_test_start_stuck(const CTestHost *host, const NexusPath *root) {
  NexusPath            directory = c_test_path(root, "stuck");
  NexusPath            journal   = c_test_path(root, "stuck-journal");
  const ConcordiaPlan *plan;
  ConcordiaSession    *session = NULL;
  NexusError          *error;
  CTestRun             run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "stuck", C_TEST_PLUGIN_STUCK, "");
  plan                 = concordia_plan_compute(&run.arena, run.catalog, &run.profile);
  run.journal_to_block = &journal;
  error                = concordia_session_start(run.catalog, plan, run.loader, &journal, &session);
  C_TEST_REQUIRE(error->code == GLOBAL_PROTEUS_LIBRARY_UNLOAD_FAILURE);
  C_TEST_REQUIRE(error->contained_error != NULL && error->contained_error->code != GLOBAL_PROTEUS_LIBRARY_UNLOAD_FAILURE);
  C_TEST_REQUIRE(session != NULL);

  if (session != NULL) {
    NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  }

  c_test_run_destroy(&run);
}

/* Summary: a loader given the plugin of a written package refuses it for a missing interface. */
static void c_test_offer_missing_expect(PPluginLoader *loader, const NexusPath *directory, int line) {
  NexusPath   binary = c_test_path(directory, C_TEST_BINARY);
  PPlugin    *plugin = NULL;
  NexusError *error  = proteus_plugin_loader_plugin_load(loader, &binary, &plugin);

  if (error->code != GLOBAL_PROTEUS_LIBRARY_MISSING_INTERFACE) {
    c_test_failure_report(__FILE__, line, error->message);
  }

  if (plugin != NULL) {
    NEXUS_PROGRAM_CHECK(proteus_plugin_loader_plugin_destroy(loader, plugin));
  }
}

/*
Summary: a session that stopped, or that failed to start, no longer offers
  concordia.values and concordia.hooks on the loader, and the next one offers
  them again.
*/
static void c_test_offers_withdrawn(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "withdrawn");
  NexusPath         reader;
  NexusPath         owner;
  ConcordiaSession *session;
  CTestRun          run;
  uint32            i;

  c_test_run_create(host, &run, c_test_open_loader_create(host));
  reader = c_test_run_package(host, &run, &directory, "reader", C_TEST_PLUGIN_READER, "");
  owner  = c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);

  for (i = 0U; i < 2U; i++) {
    session = c_test_run_start(&run, NULL);
    C_TEST_REQUIRE(concordia_session_issues_get(session).count == 0U);
    C_TEST_REQUIRE(concordia_session_plugin_get(session, "reader") != NULL);
    C_TEST_REQUIRE(concordia_session_plugin_get(session, "owner") != NULL);
    NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
    c_test_offer_missing_expect(run.loader, &reader, __LINE__);
    c_test_offer_missing_expect(run.loader, &owner, __LINE__);
  }

  /* A directory is no journal file, so this start fails. */
  session = NULL;
  C_TEST_REQUIRE(
      concordia_session_start(run.catalog, concordia_plan_compute(&run.arena, run.catalog, &run.profile), run.loader, &directory, &session)->code !=
      GLOBAL_NEXUS_ERROR_SUCCESS);
  C_TEST_REQUIRE(session == NULL);
  c_test_offer_missing_expect(run.loader, &reader, __LINE__);
  c_test_offer_missing_expect(run.loader, &owner, __LINE__);
  c_test_run_destroy(&run);
}

/*
Summary: a second session on a loader is refused while one runs, which keeps the
  first one's offers; once that stopped the loader takes another.
*/
static void c_test_second_session(const CTestHost *host, const NexusPath *root) {
  NexusPath            directory = c_test_path(root, "second-session");
  NexusPath            reader;
  const ConcordiaPlan *plan;
  ConcordiaSession    *session;
  ConcordiaSession    *second;
  PPlugin             *own = NULL;
  NexusError          *error;
  CTestRun             run;

  c_test_run_create(host, &run, c_test_open_loader_create(host));
  reader  = c_test_run_package(host, &run, &directory, "reader", C_TEST_PLUGIN_READER, "");
  session = c_test_run_start(&run, NULL);
  plan    = concordia_plan_compute(&run.arena, run.catalog, &run.profile);
  second  = session;
  error   = concordia_session_start(run.catalog, plan, run.loader, NULL, &second);
  C_TEST_REQUIRE(error->code == GLOBAL_CONCORDIA_LIBRARY_LOADER_TAKEN);
  C_TEST_REQUIRE(second == NULL);

  reader = c_test_path(&reader, C_TEST_BINARY);
  error  = proteus_plugin_loader_plugin_admit(run.loader, &reader, &own);
  C_TEST_REQUIRE(error->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  C_TEST_REQUIRE(proteus_plugin_loader_interface_is_offered(run.loader, CONCORDIA_VALUES_IDENTIFIER));
  NEXUS_PROGRAM_CHECK(proteus_plugin_loader_plugin_destroy(run.loader, own));

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  NEXUS_PROGRAM_CHECK(concordia_session_stop(c_test_run_start(&run, NULL)));
  c_test_run_destroy(&run);
}

/* Summary: a plugin of a written package, loaded by the application itself and not by a session. */
static PPlugin *c_test_own_load(CTestRun *run, const NexusPath *directory) {
  NexusPath binary = c_test_path(directory, C_TEST_BINARY);
  PPlugin  *plugin = NULL;

  NEXUS_PROGRAM_CHECK(proteus_plugin_loader_plugin_load(run->loader, &binary, &plugin));

  return plugin;
}

/*
Summary: a plugin that the application loaded while a session ran keeps its
  tables when the session stops, and gets nothing through them.
*/
static void c_test_tables_after_stop(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "outlived");
  NexusPath         reader_directory;
  NexusPath         owner_directory;
  ConcordiaSession *session;
  PPlugin          *reader;
  PPlugin          *owner;
  CTestRun          run;

  c_test_run_create(host, &run, c_test_open_loader_create(host));
  c_test_content_package(host, &run, &directory, "weapons", C_TEST_SWORD_ADD, "");
  reader_directory = c_test_run_package(host, &run, &directory, "reader", C_TEST_PLUGIN_READER, "");
  owner_directory  = c_test_run_package(host, &run, &directory, "owner", C_TEST_PLUGIN_OWNER, C_TEST_DECLARES);
  session          = c_test_run_start(&run, NULL);
  reader           = c_test_own_load(&run, &reader_directory);
  owner            = c_test_own_load(&run, &owner_directory);
  NEXUS_PROGRAM_CHECK(PROTEUS_BIND(run.loader, reader, CTestReader, &run.reader));
  NEXUS_PROGRAM_CHECK(PROTEUS_BIND(run.loader, owner, CTestChain, &run.chain));

  run.length = 0U;
  nexus_memory_bytes_clear(run.written, NEXUS_SIZEOF(run.written));
  CTestReader_report(&run.reader, "weapon", "sword", "damage");
  C_TEST_REQUIRE(CTestChain_damage(&run.chain) == 1);
  c_test_run_written_expect(&run, "10", __LINE__);

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));

  run.length = 0U;
  nexus_memory_bytes_clear(run.written, NEXUS_SIZEOF(run.written));
  CTestReader_report(&run.reader, "weapon", "sword", "damage");
  c_test_run_written_expect(&run, "none ", __LINE__);
  C_TEST_REQUIRE(CTestChain_damage(&run.chain) == -1);
  C_TEST_REQUIRE(!CTestChain_hook_late(&run.chain));
  CTestChain_declare_late(&run.chain);

  run.length = 0U;
  nexus_memory_bytes_clear(run.written, NEXUS_SIZEOF(run.written));
  NEXUS_PROGRAM_CHECK(proteus_plugin_loader_plugin_destroy(run.loader, owner));
  NEXUS_PROGRAM_CHECK(proteus_plugin_loader_plugin_destroy(run.loader, reader));
  c_test_run_destroy(&run);
}

/* Summary: the loader trusts a binary's hash only for as long as its admission takes. */
static void c_test_hash_trust(const CTestHost *host, const NexusPath *root) {
  static const byte other[NEXUS_HASH_SHA256_SIZE] = {7U};
  NexusPath         directory                     = c_test_path(root, "hash-trust");
  ConcordiaSession *session;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");
  proteus_plugin_loader_trusted_hash_add(run.loader, other, "base", PROTEUS_VERSION(1, 0, 0));
  session = c_test_run_start(&run, NULL);
  C_TEST_REQUIRE(concordia_session_plugin_get(session, "base") != NULL);
  C_TEST_REQUIRE(proteus_plugin_loader_trusted_hash_count_get(run.loader, "base", PROTEUS_VERSION(1, 0, 0)) == 1U);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));
  c_test_run_destroy(&run);
}

/* Summary: the journal names the package that is starting, and nothing once all have started. */
static void c_test_journal(const CTestHost *host, const NexusPath *root) {
  NexusPath         directory = c_test_path(root, "journal");
  NexusPath         journal   = c_test_path(root, "journal-file");
  ConcordiaSession *session   = NULL;
  const char       *identifier;
  CTestRun          run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "app", C_TEST_PLUGIN_APP, C_TEST_REQUIRES("base"));
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");

  identifier = "unset";
  NEXUS_PROGRAM_CHECK(concordia_journal_read(&run.arena, &journal, &identifier));
  C_TEST_REQUIRE(identifier == NULL);

  run.journal_path = &journal;
  session          = c_test_run_start(&run, &journal);
  run.journal_path = NULL;
  C_TEST_REQUIRE(nexus_strings_string_equals(run.starting, "base;app;"));

  identifier = "unset";
  NEXUS_PROGRAM_CHECK(concordia_journal_read(&run.arena, &journal, &identifier));
  C_TEST_REQUIRE(identifier == NULL);
  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));

  /* A journal that cannot be written fails the start, and no plugin runs. */
  run.length = 0U;
  nexus_memory_bytes_clear(run.written, NEXUS_SIZEOF(run.written));
  session = NULL;
  C_TEST_REQUIRE(
      concordia_session_start(run.catalog, concordia_plan_compute(&run.arena, run.catalog, &run.profile), run.loader, &directory, &session)->code !=
      GLOBAL_NEXUS_ERROR_SUCCESS);
  C_TEST_REQUIRE(session == NULL && run.length == 0U);
  c_test_run_destroy(&run);
}

/* Summary: what the run that dies does: it starts a plugin that brings the process down. */
static void c_test_dying_run(const CTestHost *host, const NexusPath *root) {
  NexusPath directory = c_test_path(root, "dying");
  NexusPath journal   = c_test_path(root, "dying-journal");
  CTestRun  run;

  c_test_run_create(host, &run, NULL);
  c_test_run_package(host, &run, &directory, "base", C_TEST_PLUGIN_BASE, "");
  c_test_run_package(host, &run, &directory, "crashing", C_TEST_PLUGIN_CRASHING, C_TEST_REQUIRES("base"));
  (void)c_test_run_start(&run, &journal);
}

/* Summary: after a run that died, the journal names the package that was starting. */
static void c_test_journal_after_death(const char *program, const NexusPath *root) {
  const char              *argv[] = {NULL, C_TEST_DIE, NULL, NULL};
  NexusProcessSpawnOptions options;
  NexusProcessExitStatus   status;
  NexusProcess            *process    = NULL;
  NexusPath                journal    = c_test_path(root, "dying-journal");
  const char              *identifier = NULL;
  boolean                  has_exited = FALSE;
  NexusDataArena           arena;

  argv[0] = program;
  argv[2] = root->buffer;
  nexus_memory_object_clear(options);
  options.argv = argv;
  NEXUS_PROGRAM_CHECK(nexus_process_spawn(&options, &process));
  NEXUS_PROGRAM_CHECK(nexus_process_wait(process, -1, &status, &has_exited));
  C_TEST_REQUIRE(has_exited && (status.kind == NEXUS_PROCESS_EXIT_SIGNALED || status.detail != 0));
  nexus_process_destroy(process);

  nexus_data_arena_initialize(&arena);
  NEXUS_PROGRAM_CHECK(concordia_journal_read(&arena, &journal, &identifier));
  C_TEST_REQUIRE(identifier != NULL && nexus_strings_string_equals(identifier, "crashing"));
  nexus_data_arena_release(&arena);
}

int main(int argc, char **argv) {
  NexusPath root;
  CTestHost host;

  if (argc == 3 && nexus_strings_string_equals(argv[1], C_TEST_DIE)) {
    root = nexus_filesystem_path_create(argv[2]);
    c_test_host_create(&host);
    c_test_dying_run(&host, &root);

    /* Only reached when the plugin did not bring the process down. */
    return 0;
  }

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_temporary_create("concordia", &root));
  c_test_host_create(&host);
  c_test_trust_apply(&host);
  c_test_seal_binary(&host, &root);
  c_test_session(&host, &root);
  c_test_connection(&host, &root);
  c_test_forced_order(&host, &root);
  c_test_connection_by_name(&host, &root);
  c_test_failure(&host, &root);
  c_test_data(&host, &root);
  c_test_values(&host, &root);
  c_test_offers_withdrawn(&host, &root);
  c_test_second_session(&host, &root);
  c_test_tables_after_stop(&host, &root);
  c_test_hook_chain(&host, &root);
  c_test_hook_undeclared(&host, &root);
  c_test_hook_unlisted(&host, &root);
  c_test_hook_taken(&host, &root);
  c_test_point_unlisted(&host, &root);
  c_test_hook_proxied(&host, &root);
  c_test_session_own_provision(&host, &root);
  c_test_start_stuck(&host, &root);
  c_test_hook_replacement(&host, &root);
  c_test_hook_failure(&host, &root);
  c_test_hook_stop(&host, &root);
  c_test_mismatches(&host, &root);
  c_test_hash_trust(&host, &root);
  c_test_journal(&host, &root);
  c_test_journal_after_death(argv[0], &root);
  c_test_host_destroy(&host);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_delete(&root, TRUE));

  return c_test_failures == 0 ? 0 : 1;
}
