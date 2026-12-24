#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

/*
A proposal as text: the status, one line per change, then one per issue. A
proposed profile is also planned here: everything it enables must load.
*/

#define C_TEST_COUNT(array) ((uint32)(NEXUS_SIZEOF(array) / NEXUS_SIZEOF((array)[0])))

static const char *const c_test_statuses[] = {"unchanged", "proposed", "impossible", "gave up"};
static const char *const c_test_changes[]  = {"enable", "disable", "version", "provider", "override"};

/* What a case starts from and what its proposal may do; a zeroed member is empty. */
typedef struct CTestCase {
  const CTestPackage       *packages;
  uint32                    package_count;
  const ConcordiaReference *enabled;
  uint32                    enabled_count;
  const ConcordiaOverride  *overrides;
  uint32                    override_count;
  uint32                    allowed;
  uint64                    step_limit;
} CTestCase;

/* Summary: TRUE when every package the profile enables is in its plan. */
static boolean c_test_profile_holds(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaProfile *profile) {
  return concordia_plan_compute(arena, catalog, profile)->count == profile->enabled_count;
}

static const char *c_test_proposal_describe(NexusDataArena *arena, const ConcordiaProposal *proposal) {
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(0U);
  const char        *described;
  uint32             i;

  c_test_succeed(nexus_strings_string_builder_append(&builder, c_test_statuses[proposal->status]));

  for (i = 0U; i < proposal->change_count; i++) {
    const ConcordiaChange *change = &proposal->changes[i];

    c_test_succeed(nexus_strings_string_builder_append_formatted(&builder, "\n%s %s", c_test_changes[change->kind], change->subject));

    if (change->from != NULL) {
      c_test_succeed(nexus_strings_string_builder_append_formatted(&builder, " from %s", change->from));
    }

    if (change->to != NULL) {
      c_test_succeed(nexus_strings_string_builder_append_formatted(&builder, " to %s", change->to));
    }
  }

  for (i = 0U; i < proposal->issues.count; i++) {
    c_test_succeed(nexus_strings_string_builder_append_formatted(&builder, "\n%s", concordia_issue_format(arena, &proposal->issues.items[i])));
  }

  described = nexus_data_arena_text_copy(arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);

  return described;
}

/* Summary: the catalog of a case's packages, added in their order or the reverse of it, and its profile. */
static ConcordiaCatalog *c_test_case_load(const NexusPath *root, NexusDataArena *arena, const char *name, const CTestCase *test,
                                          boolean is_reversed, ConcordiaProfile *out_profile) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaCatalog           *catalog;
  NexusPath                   directory;
  NexusPath                   package_path;
  uint32                      i;

  directory = c_test_path(root, name);
  c_test_succeed(nexus_filesystem_directory_create(&directory));
  catalog = concordia_catalog_create(arena);

  for (i = 0U; i < test->package_count; i++) {
    package_path = c_test_package_write(&directory, &test->packages[is_reversed ? test->package_count - 1U - i : i]);
    c_test_succeed(concordia_catalog_package_add(catalog, &package_path, &trust));
  }

  nexus_memory_bytes_clear(out_profile, NEXUS_SIZEOF(*out_profile));

  for (i = 0U; i < test->enabled_count; i++) {
    concordia_profile_enable(arena, out_profile, test->enabled[i].identifier, test->enabled[i].version);
  }

  for (i = 0U; i < test->override_count; i++) {
    concordia_profile_override_add(arena, out_profile, &test->overrides[i]);
  }

  return catalog;
}

static void c_test_propose(const NexusPath *root, NexusDataArena *arena, const char *name, const CTestCase *test, const char *expected, int line) {
  const ConcordiaProposal *proposal;
  ConcordiaProposalOptions options;
  ConcordiaProfile         profile;
  ConcordiaCatalog        *catalog;
  const char              *described;

  catalog            = c_test_case_load(root, arena, name, test, FALSE, &profile);
  options.allowed    = test->allowed;
  options.step_limit = test->step_limit;
  proposal           = concordia_proposal_compute(arena, catalog, &profile, &options);
  described          = c_test_proposal_describe(arena, proposal);

  if (!nexus_strings_string_equals(described, expected)) {
    c_test_failure_report(__FILE__, line, described);
  }

  if (proposal->status == CPS_PROPOSED && !c_test_profile_holds(arena, catalog, &proposal->profile)) {
    c_test_failure_report(__FILE__, line, "the proposed profile does not hold");
  }
}

#define C_TEST_PROPOSE(name, test, expected) c_test_propose(root, arena, name, &(test), expected, __LINE__)

/* Summary: a profile that holds is unchanged; one that lacks requirements has them enabled. */
static void c_test_requirements(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
                                                {"b", "1.0.0", "\"requires\":[{\"id\":\"c\"}]"},
                                                {"c", "1.0.0", ""},
                                                {"d", "1.0.0", ""}};
  static const ConcordiaReference holding[]  = {{"c", NULL}};
  static const ConcordiaReference broken[]   = {{"a", NULL}};
  CTestCase                       test;

  nexus_memory_bytes_clear(&test, NEXUS_SIZEOF(test));
  test.packages      = packages;
  test.package_count = C_TEST_COUNT(packages);
  test.enabled       = holding;
  test.enabled_count = C_TEST_COUNT(holding);
  C_TEST_PROPOSE("holding", test, "unchanged");

  test.enabled       = broken;
  test.enabled_count = C_TEST_COUNT(broken);
  C_TEST_PROPOSE("broken", test, "proposed\nenable b to 1.0.0\nenable c to 1.0.0");
}

/* Summary: what nothing can meet is impossible, and the issues say why. */
static void c_test_impossible(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"gone\"}]"}};
  static const ConcordiaReference broken[]   = {{"a", NULL}};
  static const ConcordiaReference ghost[]    = {{"ghost", NULL}};
  CTestCase                       test;

  nexus_memory_bytes_clear(&test, NEXUS_SIZEOF(test));
  test.packages      = packages;
  test.package_count = C_TEST_COUNT(packages);
  test.enabled       = broken;
  test.enabled_count = C_TEST_COUNT(broken);
  C_TEST_PROPOSE("missing", test, "impossible\nPackage a requires gone, which is missing.");

  test.enabled = ghost;
  C_TEST_PROPOSE("ghost", test, "impossible\nPackage ghost is enabled and missing: it is not installed.");
}

/* Summary: versions are chosen, the newest where nothing else decides, and a chosen version stays where it can. */
static void c_test_versions(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\"^1.0.0\"}]"},
                                                {"b", "1.0.0", ""},
                                                {"b", "1.5.0", ""},
                                                {"b", "2.0.0", ""},
                                                {"c", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\">=2.0.0\"}]"},
                                                {"c", "0.9.0", ""}};
  static const ConcordiaReference newer[]    = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference pinned[]   = {{"a", NULL}, {"b", "2.0.0"}};
  static const ConcordiaReference enabled[]  = {{"a", NULL}};
  static const ConcordiaReference absent[]   = {{"b", "3.0.0"}};
  static const ConcordiaReference both[]     = {{"a", NULL}, {"c", NULL}};
  CTestCase                       test;

  nexus_memory_bytes_clear(&test, NEXUS_SIZEOF(test));
  test.packages      = packages;
  test.package_count = C_TEST_COUNT(packages);
  test.enabled       = newer;
  test.enabled_count = C_TEST_COUNT(newer);
  C_TEST_PROPOSE("older", test, "proposed\nversion b from 2.0.0 to 1.5.0");

  test.enabled = pinned;
  C_TEST_PROPOSE("pinned", test, "proposed\nversion b from 2.0.0 to 1.5.0");

  test.enabled       = enabled;
  test.enabled_count = C_TEST_COUNT(enabled);
  C_TEST_PROPOSE("enabled", test, "proposed\nenable b to 1.5.0");

  test.enabled = absent;
  C_TEST_PROPOSE("absent", test, "proposed\nversion b from 3.0.0 to 2.0.0");

  /* Keeping c enabled, at an older version, ranks above the newer one. */
  test.enabled       = both;
  test.enabled_count = C_TEST_COUNT(both);
  C_TEST_PROPOSE("kept", test, "proposed\nversion c from 1.0.0 to 0.9.0\nenable b to 1.5.0");
}

/* A case of every package and reference in the two arrays; the rest is zeroed. */
#define C_TEST_CASE(test, set, references)                                                                                                           \
  do {                                                                                                                                               \
    nexus_memory_bytes_clear(&(test), NEXUS_SIZEOF(test));                                                                                           \
    (test).packages      = (set);                                                                                                                    \
    (test).package_count = C_TEST_COUNT(set);                                                                                                        \
    (test).enabled       = (references);                                                                                                             \
    (test).enabled_count = C_TEST_COUNT(references);                                                                                                 \
  } while (0)

/* Summary: nothing is disabled unless allowed, and then only what has to be. */
static void c_test_disable(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"gone\"}]"}, {"b", "1.0.0", ""}};
  static const ConcordiaReference enabled[]  = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference ghost[]    = {{"ghost", NULL}, {"b", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  C_TEST_PROPOSE("kept", test, "impossible\nPackage a requires gone, which is missing.");
  test.allowed = CONCORDIA_PROPOSE_IGNORE;
  C_TEST_PROPOSE("unignorable", test, "impossible\nPackage a requires gone, which is missing.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("disabled", test, "proposed\ndisable a from 1.0.0");
  test.enabled = ghost;
  C_TEST_PROPOSE("disabled_ghost", test, "proposed\ndisable ghost");
}

/* Summary: of two that break each other the later goes, or with leave the clash is ignored, or a resolver is enabled. */
static void c_test_incompatible(const NexusPath *root, NexusDataArena *arena) {
#define C_TEST_CLASH                                                                                                                                 \
  "\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"breaks\",\"reason\":\"r\",\"parties\":[{\"id\":\"a\"},{\"id\":\"b\"}]}]"
  static const CTestPackage packages[] = {{"a", "1.0.0", C_TEST_CLASH}, {"b", "1.0.0", ""}};
  static const CTestPackage resolved[] = {
      {"a", "1.0.0", C_TEST_CLASH}, {"b", "1.0.0", ""}, {"c", "1.0.0", "\"resolves\":[{\"id\":\"x\",\"version\":\"^1.0.0\"}]"}};
  static const ConcordiaReference enabled[]    = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference reversed[]   = {{"b", NULL}, {"a", NULL}};
  static const ConcordiaOverride  switched[]   = {{COK_IGNORE_RESOLVER, "c", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  C_TEST_PROPOSE("clash", test, "impossible\nPackage b is incompatible with a (x): r.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("later", test, "proposed\ndisable b from 1.0.0");
  test.enabled = reversed;
  C_TEST_PROPOSE("later_reversed", test, "proposed\ndisable a from 1.0.0");
  test.enabled = enabled;
  test.allowed = CONCORDIA_PROPOSE_IGNORE;
  C_TEST_PROPOSE("ignored", test, "proposed\noverride x\nPackage b is incompatible with a (x), which the profile overrides: r.");
  test.allowed = CONCORDIA_PROPOSE_IGNORE | CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("ignored_not_disabled", test,
                 "proposed\noverride x\nPackage b is incompatible with a (x), which the profile overrides: r.");

  C_TEST_CASE(test, resolved, enabled);
  C_TEST_PROPOSE("resolver", test, "proposed\nenable c to 1.0.0\nPackage b is incompatible with a (x), resolved by c: r.");
  test.overrides      = switched;
  test.override_count = C_TEST_COUNT(switched);
  C_TEST_PROPOSE("switched_off", test, "impossible\nPackage b is incompatible with a (x): r.");
}

/* Summary: a version range is ignored only with leave, and before a package is disabled. */
static void c_test_ignored_version(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\"^2.0.0\"}]"}, {"b", "1.0.0", ""}};
  static const CTestPackage       named[]    = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\",\"version\":\"*\"}]"},
                                                {"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference enabled[]  = {{"a", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  C_TEST_PROPOSE("range", test, "impossible\nPackage a requires another version of b: ^2.0.0.");
  test.allowed = CONCORDIA_PROPOSE_IGNORE | CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("range_ignored", test,
                 "proposed\nenable b to 1.0.0\noverride a to b\nPackage a requires another version of b, which the profile overrides: ^2.0.0.");

  C_TEST_CASE(test, named, enabled);
  C_TEST_PROPOSE("name_range", test, "impossible\nPackage a requires another version of ui: a provided name takes no version range.");
  test.allowed = CONCORDIA_PROPOSE_IGNORE;
  C_TEST_PROPOSE("name_range_ignored", test,
                 "proposed\nenable p to 1.0.0\noverride a to ui\nPackage a requires another version of ui, which the profile overrides: "
                 "a provided name takes no version range.");
}

/* Summary: a provider is enabled, the chosen one where it can be; an exclusive name records which. */
static void c_test_providers(const NexusPath *root, NexusDataArena *arena) {
#define C_TEST_UI "\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"
  static const CTestPackage packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"}, {"p", "1.0.0", C_TEST_UI}, {"q", "1.0.0", C_TEST_UI}};
  static const CTestPackage broken[]   = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                          {"p", "1.0.0", C_TEST_UI},
                                          {"q", "1.0.0", C_TEST_UI ",\"requires\":[{\"id\":\"gone\"}]"}};
  static const CTestPackage shared[]   = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                          {"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"},
                                          {"q", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference enabled[] = {{"a", NULL}};
  static const ConcordiaReference three[]   = {{"a", NULL}, {"p", NULL}, {"q", NULL}};
  static const ConcordiaOverride  chosen[]  = {{COK_CHOOSE_PROVIDER, "ui", "q"}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  C_TEST_PROPOSE("first_provider", test, "proposed\nenable p to 1.0.0\nprovider ui to p");
  test.overrides      = chosen;
  test.override_count = C_TEST_COUNT(chosen);
  C_TEST_PROPOSE("chosen_provider", test, "proposed\nenable q to 1.0.0");

  C_TEST_CASE(test, broken, enabled);
  test.overrides      = chosen;
  test.override_count = C_TEST_COUNT(chosen);
  C_TEST_PROPOSE("other_provider", test, "proposed\nenable p to 1.0.0\nprovider ui from q to p");

  C_TEST_CASE(test, shared, enabled);
  C_TEST_PROPOSE("shared_name", test, "proposed\nenable p to 1.0.0");

  C_TEST_CASE(test, packages, three);
  C_TEST_PROPOSE("two_providers", test, "impossible\nPackage q is incompatible with p (ui): only one package may provide ui.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("one_disabled", test, "proposed\ndisable q from 1.0.0");
  test.overrides      = chosen;
  test.override_count = C_TEST_COUNT(chosen);
  C_TEST_PROPOSE("chosen_kept", test, "proposed\ndisable p from 1.0.0");
}

/* Summary: a package and a provided name of one spelling cannot both load. */
static void c_test_name_taken(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"provides\":[{\"name\":\"b\"}]"}, {"b", "1.0.0", ""}};
  static const ConcordiaReference enabled[]  = {{"a", NULL}, {"b", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  test.allowed = CONCORDIA_PROPOSE_IGNORE;
  C_TEST_PROPOSE("taken", test, "impossible\nPackage b is incompatible with a: b is both a package and a provided name.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("taken_disabled", test, "proposed\ndisable b from 1.0.0");
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  c_test_succeed(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_requirements(&root, &arena);
  c_test_impossible(&root, &arena);
  c_test_versions(&root, &arena);
  c_test_disable(&root, &arena);
  c_test_incompatible(&root, &arena);
  c_test_ignored_version(&root, &arena);
  c_test_providers(&root, &arena);
  c_test_name_taken(&root, &arena);

  c_test_succeed(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
