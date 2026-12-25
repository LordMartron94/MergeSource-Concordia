#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

/*
A proposal as text: the status, one line per change, then one per issue. A
proposed profile is also planned here: everything it enables must load.
*/

#define C_TEST_SEED           466U
#define C_TEST_SETS           150U
#define C_TEST_NAMES          5U
#define C_TEST_PACKAGES       (C_TEST_NAMES * 2U)
#define C_TEST_OVERRIDE_LIMIT 64U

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

  NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append(&builder, c_test_statuses[proposal->status]));

  for (i = 0U; i < proposal->change_count; i++) {
    const ConcordiaChange *change = &proposal->changes[i];

    NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, "\n%s %s", c_test_changes[change->kind], change->subject));

    if (change->from != NULL) {
      NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, " from %s", change->from));
    }

    if (change->to != NULL) {
      NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, " to %s", change->to));
    }
  }

  for (i = 0U; i < proposal->issues.count; i++) {
    NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, "\n%s", concordia_issue_format(arena, &proposal->issues.items[i])));
  }

  described = nexus_data_arena_text_copy(arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);

  return described;
}

/* Summary: the catalog of a case's packages, added in their order or the reverse of it, and its profile. */
static ConcordiaCatalog *c_test_case_load(const NexusPath *root, NexusDataArena *arena, const char *name, const CTestCase *test, boolean is_reversed,
                                          ConcordiaProfile *out_profile) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaCatalog           *catalog;
  NexusPath                   directory;
  NexusPath                   package_path;
  uint32                      i;

  directory = c_test_path(root, name);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&directory));
  catalog = concordia_catalog_create(arena);

  for (i = 0U; i < test->package_count; i++) {
    package_path = c_test_members_write(&directory, &test->packages[is_reversed ? test->package_count - 1U - i : i]);
    NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &package_path, &trust));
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

/* Summary: TRUE when each override change is, kind and all, one the proposed profile has. */
static boolean c_test_overrides_named(const ConcordiaProposal *proposal) {
  uint32 i;
  uint32 at;

  for (i = 0U; i < proposal->change_count; i++) {
    const ConcordiaChange *change = &proposal->changes[i];

    for (at = 0U; change->kind == CCK_OVERRIDE && at < proposal->profile.override_count; at++) {
      const ConcordiaOverride *override = &proposal->profile.overrides[at];

      if (override->kind == change->override_kind && nexus_strings_string_equals(override->subject, change->subject) &&
          nexus_strings_string_equals_nullable(override->other, change->to)) {
        break;
      }
    }

    if (change->kind == CCK_OVERRIDE && at == proposal->profile.override_count) {
      return FALSE;
    }
  }

  return TRUE;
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

  if (proposal->status == CPS_PROPOSED && !c_test_overrides_named(proposal)) {
    c_test_failure_report(__FILE__, line, "an override change does not name its override");
  }
}

#define C_TEST_PROPOSE(name, test, expected) c_test_propose(root, arena, name, &(test), expected, __LINE__)

/* A case of every package and reference in the two arrays; the rest is zeroed. */
#define C_TEST_CASE(test, set, references)                                                                                                           \
  do {                                                                                                                                               \
    nexus_memory_bytes_clear(&(test), NEXUS_SIZEOF(test));                                                                                           \
    (test).packages      = (set);                                                                                                                    \
    (test).package_count = C_TEST_COUNT(set);                                                                                                        \
    (test).enabled       = (references);                                                                                                             \
    (test).enabled_count = C_TEST_COUNT(references);                                                                                                 \
  } while (0)

/* Summary: a profile that holds is unchanged; one that lacks requirements has them enabled. */
static void c_test_requirements(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage packages[] = {
      {"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}, {"b", "1.0.0", "\"requires\":[{\"id\":\"c\"}]"}, {"c", "1.0.0", ""}, {"d", "1.0.0", ""}};
  static const ConcordiaReference holding[] = {{"c", NULL}};
  static const ConcordiaReference broken[]  = {{"a", NULL}};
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

/* Summary: where each requirement could be met alone but not all together, the issues are the requirements. */
static void c_test_impossible_together(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"b", "1.0.0", "\"requires\":[{\"id\":\"e\",\"version\":\"^1.0.0\"},{\"id\":\"ui\"}]"},
                                                {"e", "1.0.0", ""},
                                                {"e", "2.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference enabled[]  = {{"b", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  C_TEST_PROPOSE("together", test,
                 "impossible\nPackage b requires another version of e: ^1.0.0."
                 "\nPackage b requires ui, which is missing: it cannot load with the rest.");
}

/* Summary: versions are chosen, the newest where nothing else decides, and a chosen version stays where it can. */
static void c_test_versions(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage packages[] = {
      {"a", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\"^1.0.0\"}]"},  {"b", "1.0.0", ""}, {"b", "1.5.0", ""}, {"b", "2.0.0", ""},
      {"c", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\">=2.0.0\"}]"}, {"c", "0.9.0", ""}};
  static const ConcordiaReference newer[]   = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference pinned[]  = {{"a", NULL}, {"b", "2.0.0"}};
  static const ConcordiaReference enabled[] = {{"a", NULL}};
  static const ConcordiaReference absent[]  = {{"b", "3.0.0"}};
  static const ConcordiaReference both[]    = {{"a", NULL}, {"c", NULL}};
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
  "\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"breaks\",\"reason\":\"r\",\"parties\":[{\"id\":\"a\"},{\"id\":\"b\"}]}" \
  "]"
  static const CTestPackage packages[] = {{"a", "1.0.0", C_TEST_CLASH}, {"b", "1.0.0", ""}};
  static const CTestPackage resolved[] = {
      {"a", "1.0.0", C_TEST_CLASH}, {"b", "1.0.0", ""}, {"c", "1.0.0", "\"resolves\":[{\"id\":\"x\",\"version\":\"^1.0.0\"}]"}};
  static const ConcordiaReference enabled[]  = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference reversed[] = {{"b", NULL}, {"a", NULL}};
  static const ConcordiaOverride  switched[] = {{COK_IGNORE_RESOLVER, "c", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  C_TEST_PROPOSE("clash", test, "impossible\nPackage b was left out because it is incompatible with a (x): r.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("later", test, "proposed\ndisable b from 1.0.0");
  test.enabled = reversed;
  C_TEST_PROPOSE("later_reversed", test, "proposed\ndisable a from 1.0.0");
  test.enabled = enabled;
  test.allowed = CONCORDIA_PROPOSE_IGNORE;
  C_TEST_PROPOSE("ignored", test, "proposed\noverride x\nPackage b is incompatible with a (x), which the profile overrides: r.");
  test.allowed = CONCORDIA_PROPOSE_IGNORE | CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("ignored_not_disabled", test, "proposed\noverride x\nPackage b is incompatible with a (x), which the profile overrides: r.");

  C_TEST_CASE(test, resolved, enabled);
  C_TEST_PROPOSE("resolver", test, "proposed\nenable c to 1.0.0\nPackage b is incompatible with a (x), resolved by c: r.");
  test.overrides      = switched;
  test.override_count = C_TEST_COUNT(switched);
  C_TEST_PROPOSE("switched_off", test, "impossible\nPackage b was left out because it is incompatible with a (x): r.");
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
  C_TEST_PROPOSE("name_range", test, "impossible\nPackage a gives a version range for ui, but a provided name takes none.");
  test.allowed = CONCORDIA_PROPOSE_IGNORE;
  C_TEST_PROPOSE("name_range_ignored", test,
                 "proposed\nenable p to 1.0.0\noverride a to ui\nPackage a gives a version range for ui, but a provided name takes none, "
                 "and the profile overrides that.");
}

/* Summary: a provider is enabled, the chosen one where it can be; an exclusive name records which. */
static void c_test_providers(const NexusPath *root, NexusDataArena *arena) {
#define C_TEST_UI "\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"
  static const CTestPackage packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"}, {"p", "1.0.0", C_TEST_UI}, {"q", "1.0.0", C_TEST_UI}};
  static const CTestPackage broken[]   = {
      {"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"}, {"p", "1.0.0", C_TEST_UI}, {"q", "1.0.0", C_TEST_UI ",\"requires\":[{\"id\":\"gone\"}]"}};
  static const CTestPackage       shared[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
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
  C_TEST_PROPOSE("two_providers", test,
                 "impossible\nPackage q was left out because it is incompatible with p (ui): only one package may provide ui.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("one_disabled", test, "proposed\ndisable q from 1.0.0");
  test.overrides      = chosen;
  test.override_count = C_TEST_COUNT(chosen);
  C_TEST_PROPOSE("chosen_kept", test, "proposed\ndisable p from 1.0.0");
}

/* Summary: a name that a package providing nothing calls exclusive has one provider too, and a chosen one. */
static void c_test_declared_exclusive(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                                {"d", "1.0.0", "\"exclusive\":[\"ui\"]"},
                                                {"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"},
                                                {"q", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference enabled[]  = {{"a", NULL}, {"d", NULL}};
  static const ConcordiaReference every[]    = {{"d", NULL}, {"p", NULL}, {"q", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  C_TEST_PROPOSE("declared_provider", test, "proposed\nenable p to 1.0.0\nprovider ui to p");
  C_TEST_CASE(test, packages, every);
  C_TEST_PROPOSE("declared_two", test, "impossible\nPackage q was left out because it is incompatible with p (ui): only one package may provide ui.");
}

/* Summary: a package and a provided name of one spelling cannot both load. */
static void c_test_name_taken(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       packages[] = {{"a", "1.0.0", "\"provides\":[{\"name\":\"b\"}]"}, {"b", "1.0.0", ""}};
  static const ConcordiaReference enabled[]  = {{"a", NULL}, {"b", NULL}};
  CTestCase                       test;

  C_TEST_CASE(test, packages, enabled);
  test.allowed = CONCORDIA_PROPOSE_IGNORE;
  C_TEST_PROPOSE("taken", test, "impossible\nPackage b was left out because it is incompatible with a: b is both a package and a provided name.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  /* Without b the name is still an installed package's, so the provider is the one to go. */
  C_TEST_PROPOSE("taken_disabled", test, "proposed\ndisable a from 1.0.0");
}

/*
Summary: Ordo's solver ignores ordering: a selection that orders into a cycle is
  excluded and solved again, until the step limit.
*/
static void c_test_cycles(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage pair[]     = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
                                          {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"},
                                          {"c", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}};
  static const CTestPackage versions[] = {
      {"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}, {"b", "1.0.0", ""}, {"b", "2.0.0", "\"requires\":[{\"id\":\"a\"}]"}};
  static const CTestPackage       provided[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                                 {"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}],\"requires\":[{\"id\":\"a\"}]"},
                                                 {"q", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const CTestPackage       plain[]     = {{"a", "1.0.0", ""}, {"b", "1.0.0", ""}};
  static const ConcordiaReference enabled_c[] = {{"c", NULL}};
  static const ConcordiaReference enabled_a[] = {{"a", NULL}};
  static const ConcordiaReference both[]      = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaOverride  forced[]    = {{COK_ORDER_AFTER, "a", "b"}, {COK_ORDER_AFTER, "b", "a"}};
  CTestCase                       test;

  C_TEST_CASE(test, pair, enabled_c);
  C_TEST_PROPOSE("pair", test, "impossible\nPackage a is part of a dependency cycle: a, b, a.\nPackage b is part of a dependency cycle: a, b, a.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("pair_disabled", test, "proposed\ndisable c from 1.0.0");

  C_TEST_CASE(test, versions, enabled_a);
  C_TEST_PROPOSE("cycle_version", test, "proposed\nenable b to 1.0.0");
  test.step_limit = 1U;
  C_TEST_PROPOSE("cycle_gave_up", test, "gave up\nPackage a requires b, which is missing: it is installed but not enabled.");

  C_TEST_CASE(test, provided, enabled_a);
  C_TEST_PROPOSE("cycle_provider", test, "proposed\nenable q to 1.0.0");

  C_TEST_CASE(test, plain, both);
  test.overrides      = forced;
  test.override_count = C_TEST_COUNT(forced);
  C_TEST_PROPOSE("forced", test, "impossible\nPackage a is part of a dependency cycle: a, b, a.\nPackage b is part of a dependency cycle: a, b, a.");
  test.allowed = CONCORDIA_PROPOSE_DISABLE;
  C_TEST_PROPOSE("forced_disabled", test, "proposed\ndisable b from 1.0.0");
}

/* One random set: up to two versions of each name, and what the profile starts from. */
typedef struct CTestSet {
  uint32            versions[C_TEST_NAMES]; /* of each name: 1 or 2 */
  ConcordiaCatalog *catalogs[2];            /* the same packages, added in one order and the reverse */
  ConcordiaProfile  profile;
  ConcordiaOverride ignores[C_TEST_OVERRIDE_LIMIT]; /* every override a proposal could add */
  uint32            ignore_count;
} CTestSet;

static const char *const c_test_names[C_TEST_NAMES] = {"a", "b", "c", "d", "e"};
static const char *const c_test_releases[]          = {"1.0.0", "2.0.0"};

static void c_test_ignore_note(CTestSet *set, ConcordiaOverrideKind kind, const char *subject, const char *other) {
  if (set->ignore_count >= C_TEST_OVERRIDE_LIMIT) {
    c_test_failure_report(__FILE__, __LINE__, "too many overrides");

    return;
  }

  set->ignores[set->ignore_count].kind    = kind;
  set->ignores[set->ignore_count].subject = subject;
  set->ignores[set->ignore_count].other   = other;
  set->ignore_count++;
}

/* Summary: the members of one package: requirements, names, clashes and resolvers, each now and then. */
static const char *c_test_members_create(NexusDataArena *arena, NexusRandomGenerator *generator, CTestSet *set, uint32 name) {
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(0U);
  const char        *members;
  const char        *named;
  const char        *range;
  uint32             count;
  uint32             kind;
  uint32             i;

  NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append(&builder, "\"requires\":["));
  count = c_test_random(generator, 5U) / 2U;

  for (i = 0U; i < count; i++) {
    named = c_test_random(generator, 4U) == 0U ? "ui" : c_test_names[c_test_random(generator, C_TEST_NAMES)];
    kind  = c_test_random(generator, 6U);
    range = "";

    if (kind < 2U) {
      range = kind == 0U ? ",\"version\":\"^2.0.0\"" : ",\"version\":\"^1.0.0\"";
    }

    NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, "%s{\"id\":\"%s\"%s}", i == 0U ? "" : ",", named, range));
    c_test_ignore_note(set, COK_IGNORE_VERSION, c_test_names[name], named);
  }

  NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append(&builder, "]"));
  kind = c_test_random(generator, 12U);

  if (kind < 4U) {
    NEXUS_PROGRAM_CHECK(
        nexus_strings_string_builder_append_formatted(&builder, ",\"provides\":[{\"name\":\"ui\",\"exclusive\":%s}]", kind < 2U ? "true" : "false"));
  } else if (kind == 4U) {
    NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, ",\"provides\":[{\"name\":\"%s\"}]",
                                                                      c_test_names[c_test_random(generator, C_TEST_NAMES)]));
  }

  if (c_test_random(generator, 5U) == 0U) {
    NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(
        &builder,
        ",\"incompatibilities\":[{\"id\":\"x%u\",\"version\":\"%s\",\"severity\":\"%s\",\"reason\":\"r\","
        "\"parties\":[{\"id\":\"%s\"},{\"id\":\"%s\"}]}]",
        c_test_random(generator, 2U), c_test_releases[c_test_random(generator, 2U)], c_test_random(generator, 4U) == 0U ? "warns" : "breaks",
        c_test_names[c_test_random(generator, C_TEST_NAMES)], c_test_names[c_test_random(generator, C_TEST_NAMES)]));
  }

  if (c_test_random(generator, 8U) == 0U) {
    NEXUS_PROGRAM_CHECK(
        nexus_strings_string_builder_append_formatted(&builder, ",\"resolves\":[{\"id\":\"%s\"}]", c_test_random(generator, 3U) == 0U ? "ui" : "x0"));
  }

  members = nexus_data_arena_text_copy(arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);

  return members;
}

static void c_test_set_create(const NexusPath *root, NexusDataArena *arena, NexusRandomGenerator *generator, uint32 number, CTestSet *set) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  NexusPath                   directories[C_TEST_PACKAGES];
  NexusPath                   directory;
  char                        label[32];
  ConcordiaOverride           override;
  uint32                      package_count = 0U;
  uint32                      name;
  uint32                      i;

  nexus_memory_bytes_clear(set, NEXUS_SIZEOF(*set));
  (void)nexus_strings_string_format_with_truncation(label, NEXUS_SIZEOF(label), "random%u", number);
  directory = c_test_path(root, label);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&directory));

  for (name = 0U; name < C_TEST_NAMES; name++) {
    set->versions[name] = c_test_random(generator, 3U) == 0U ? 2U : 1U;

    for (i = 0U; i < set->versions[name]; i++) {
      CTestPackage package;

      package.identifier           = c_test_names[name];
      package.version              = c_test_releases[i];
      package.members              = c_test_members_create(arena, generator, set, name);
      directories[package_count++] = c_test_members_write(&directory, &package);
    }
  }

  for (i = 0U; i < 2U; i++) {
    set->catalogs[i] = concordia_catalog_create(arena);

    for (name = 0U; name < package_count; name++) {
      NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(set->catalogs[i], &directories[i == 0U ? name : package_count - 1U - name], &trust));
    }
  }

  c_test_ignore_note(set, COK_IGNORE_INCOMPATIBILITY, "x0", NULL);
  c_test_ignore_note(set, COK_IGNORE_INCOMPATIBILITY, "x1", NULL);
  c_test_ignore_note(set, COK_IGNORE_INCOMPATIBILITY, "ui", NULL);

  for (i = 0U; i < C_TEST_NAMES; i++) {
    name = c_test_random(generator, C_TEST_NAMES);

    if (c_test_random(generator, 2U) == 0U) {
      concordia_profile_enable(arena, &set->profile, c_test_names[name],
                               c_test_random(generator, 3U) == 0U ? c_test_releases[c_test_random(generator, set->versions[name])] : NULL);
    }
  }

  override.subject = c_test_names[c_test_random(generator, C_TEST_NAMES)];
  override.other   = c_test_names[c_test_random(generator, C_TEST_NAMES)];
  override.kind    = COK_ORDER_AFTER;

  if (c_test_random(generator, 3U) == 0U) {
    concordia_profile_override_add(arena, &set->profile, &override);
  }

  override.kind    = COK_CHOOSE_PROVIDER;
  override.subject = "ui";

  if (c_test_random(generator, 4U) == 0U) {
    concordia_profile_override_add(arena, &set->profile, &override);
  }

  override.kind    = COK_IGNORE_RESOLVER;
  override.subject = override.other;
  override.other   = NULL;

  if (c_test_random(generator, 4U) == 0U) {
    concordia_profile_override_add(arena, &set->profile, &override);
  }
}

static boolean c_test_enabled_check(const ConcordiaProfile *profile, const char *identifier) {
  uint32 i;

  for (i = 0U; i < profile->enabled_count; i++) {
    if (nexus_strings_string_equals(profile->enabled[i].identifier, identifier)) {
      break;
    }
  }

  return i < profile->enabled_count;
}

/*
Summary: TRUE when some choice of versions holds, searched through the public
  calls. With keeps_all, everything the profile enables stays. With ignores,
  every override is added: ignoring more never stops a package from loading.
*/
static boolean c_test_exhaustive_check(const CTestSet *set, boolean keeps_all, boolean ignores) {
  NexusDataArena arena;
  boolean        is_found = FALSE;
  uint32         selection;
  uint32         name;
  uint32         i;

  nexus_data_arena_initialize(&arena);

  /* A digit to the base three for each name: absent, or one of the versions. */
  for (selection = 0U; selection < 243U && !is_found; selection++) {
    ConcordiaProfile profile    = set->profile;
    boolean          is_allowed = TRUE;
    uint32           rest       = selection;

    profile.enabled       = NULL;
    profile.enabled_count = 0U;

    for (name = 0U; name < C_TEST_NAMES; name++) {
      uint32 digit = rest % 3U;

      rest /= 3U;
      is_allowed =
          is_allowed && digit <= set->versions[name] && !(keeps_all && digit == 0U && c_test_enabled_check(&set->profile, c_test_names[name]));

      if (digit != 0U && digit <= set->versions[name]) {
        concordia_profile_enable(&arena, &profile, c_test_names[name], c_test_releases[digit - 1U]);
      }
    }

    for (i = 0U; ignores && i < set->ignore_count; i++) {
      concordia_profile_override_add(&arena, &profile, &set->ignores[i]);
    }

    is_found = is_allowed && c_test_profile_holds(&arena, set->catalogs[0], &profile);
  }

  nexus_data_arena_release(&arena);

  return is_found;
}

/*
Summary: random sets against exhaustive search: what is proposed holds and does
  only what is allowed, "impossible" is never said when some profile holds, and
  the order of adding does not show.
*/
static void c_test_random_sets(const NexusPath *root, NexusDataArena *arena) {
  NexusRandomGenerator     generator;
  ConcordiaProposalOptions options;
  uint32                   counts[4] = {0U, 0U, 0U, 0U};
  uint32                   number;
  uint32                   i;

  nexus_random_generator_initialize_pcg32(&generator, C_TEST_SEED, 1U);

  for (number = 0U; number < C_TEST_SETS; number++) {
    CTestSet set;

    c_test_set_create(root, arena, &generator, number, &set);
    options.step_limit = 0U;

    for (options.allowed = 0U; options.allowed <= (CONCORDIA_PROPOSE_DISABLE | CONCORDIA_PROPOSE_IGNORE); options.allowed++) {
      const ConcordiaProposal *proposal    = concordia_proposal_compute(arena, set.catalogs[0], &set.profile, &options);
      const ConcordiaProposal *again       = concordia_proposal_compute(arena, set.catalogs[1], &set.profile, &options);
      const char              *described   = c_test_proposal_describe(arena, proposal);
      boolean                  may_disable = (options.allowed & CONCORDIA_PROPOSE_DISABLE) != 0U;
      boolean                  may_ignore  = (options.allowed & CONCORDIA_PROPOSE_IGNORE) != 0U;
      boolean                  is_right    = TRUE;

      counts[proposal->status]++;
      is_right = nexus_strings_string_equals(described, c_test_proposal_describe(arena, again)) && proposal->status != CPS_GAVE_UP;

      if (proposal->status == CPS_UNCHANGED) {
        is_right = is_right && c_test_profile_holds(arena, set.catalogs[0], &set.profile);
      } else if (proposal->status == CPS_IMPOSSIBLE) {
        is_right = is_right && !may_disable && proposal->issues.count > 0U && !c_test_exhaustive_check(&set, TRUE, may_ignore);
      } else {
        boolean disables = FALSE;

        for (i = 0U; i < proposal->change_count; i++) {
          disables = disables || proposal->changes[i].kind == CCK_DISABLE;
          is_right = is_right && (may_ignore || proposal->changes[i].kind != CCK_OVERRIDE);
        }

        for (i = 0U; i < set.profile.enabled_count; i++) {
          is_right = is_right && (may_disable || c_test_enabled_check(&proposal->profile, set.profile.enabled[i].identifier));
        }

        is_right = is_right && c_test_profile_holds(arena, set.catalogs[0], &proposal->profile) && c_test_overrides_named(proposal);

        /* Nothing is disabled when a profile that keeps everything holds. */
        is_right = is_right && (!disables || !c_test_exhaustive_check(&set, TRUE, may_ignore));
      }

      if (!is_right) {
        char label[64];

        (void)nexus_strings_string_format_with_truncation(label, NEXUS_SIZEOF(label), "random set %u, allowed %u:", number, options.allowed);
        c_test_failure_report(__FILE__, __LINE__, label);
        c_test_failure_report(__FILE__, __LINE__, described);
      }
    }
  }

  /* The sets are of use only when each answer comes up. */
  C_TEST_REQUIRE(counts[CPS_UNCHANGED] > 0U && counts[CPS_PROPOSED] > C_TEST_SETS / 2U && counts[CPS_IMPOSSIBLE] > C_TEST_SETS / 4U);
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_requirements(&root, &arena);
  c_test_impossible(&root, &arena);
  c_test_impossible_together(&root, &arena);
  c_test_versions(&root, &arena);
  c_test_disable(&root, &arena);
  c_test_incompatible(&root, &arena);
  c_test_ignored_version(&root, &arena);
  c_test_providers(&root, &arena);
  c_test_declared_exclusive(&root, &arena);
  c_test_name_taken(&root, &arena);
  c_test_cycles(&root, &arena);
  c_test_random_sets(&root, &arena);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
