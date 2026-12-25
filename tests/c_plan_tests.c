#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

#define C_TEST_SEED        463U
#define C_TEST_SETS        60U
#define C_TEST_ORDERS      4U
#define C_TEST_SET_SIZE    7U
#define C_TEST_ENABLED_MAX 8U

/* Summary: a plan as text: the order as "id@version", then one line per issue. */
static const char *c_test_plan_describe(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaPlan *plan) {
  NexusStringBuilder      builder = nexus_strings_string_builder_create_growable(0U);
  const ConcordiaPackage *package;
  const char             *described;
  uint32                  i;

  for (i = 0U; i < plan->count; i++) {
    package = concordia_catalog_package_get(catalog, plan->order[i]);
    NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, "%s%s@%s", i == 0U ? "" : " ", package->identifier,
                                                                      nexus_json_member_text_get(package->manifest, "version")));
  }

  for (i = 0U; i < plan->issues.count; i++) {
    NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, "\n%s", concordia_issue_format(arena, &plan->issues.items[i])));
  }

  described = nexus_data_arena_text_copy(arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);

  return described;
}

/*
Summary: adds the packages to a catalog, enables the references and requires the
  plan to read as expected.
*/
static void c_test_plan(const NexusPath *root, NexusDataArena *arena, const char *name, const CTestPackage *packages, uint32 package_count,
                        const ConcordiaReference *enabled, uint32 enabled_count, const ConcordiaOverride *overrides, uint32 override_count,
                        const char *expected, int line) {
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  ConcordiaProfile            profile;
  ConcordiaCatalog           *catalog;
  NexusPath                   directory;
  NexusPath                   package_path;
  const char                 *described;
  uint32                      i;

  directory = c_test_path(root, name);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&directory));
  catalog = concordia_catalog_create(arena);

  for (i = 0U; i < package_count; i++) {
    package_path = c_test_members_write(&directory, &packages[i]);
    NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &package_path, &trust));
  }

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));

  for (i = 0U; i < enabled_count; i++) {
    concordia_profile_enable(arena, &profile, enabled[i].identifier, enabled[i].version);
  }

  for (i = 0U; i < override_count; i++) {
    concordia_profile_override_add(arena, &profile, &overrides[i]);
  }

  described = c_test_plan_describe(arena, catalog, concordia_plan_compute(arena, catalog, &profile));

  if (!nexus_strings_string_equals(described, expected)) {
    c_test_failure_report(__FILE__, line, described);
  }
}

#define C_TEST_PLAN(name, packages, enabled, expected)                                                                                               \
  c_test_plan(root, arena, name, packages, C_TEST_COUNT(packages), enabled, C_TEST_COUNT(enabled), NULL, 0U, expected, __LINE__)
#define C_TEST_PLAN_OVERRIDDEN(name, packages, enabled, overrides, expected)                                                                         \
  c_test_plan(root, arena, name, packages, C_TEST_COUNT(packages), enabled, C_TEST_COUNT(enabled), overrides, C_TEST_COUNT(overrides), expected,     \
              __LINE__)

/* Summary: a package follows what it requires, ties go by identifier and only enabled packages are planned. */
static void c_test_order(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage packages[] = {
      {"alpha", "1.0.0", "\"requires\":[{\"id\":\"zeta\"}]"}, {"mid", "1.0.0", ""}, {"zeta", "1.0.0", ""}, {"idle", "1.0.0", ""}};
  static const ConcordiaReference enabled[]  = {{"zeta", NULL}, {"alpha", NULL}, {"mid", NULL}};
  static const CTestPackage       versions[] = {{"a", "1.0.0", ""}, {"a", "2.0.0", ""}, {"a", "1.5.0", ""}};
  static const ConcordiaReference newest[]   = {{"a", NULL}};
  static const ConcordiaReference chosen[]   = {{"a", "1.0.0"}};
  ConcordiaProfile                empty;
  const ConcordiaPlan            *plan;

  C_TEST_PLAN("order", packages, enabled, "mid@1.0.0 zeta@1.0.0 alpha@1.0.0");
  C_TEST_PLAN("newest", versions, newest, "a@2.0.0");
  C_TEST_PLAN("chosen", versions, chosen, "a@1.0.0");

  nexus_memory_bytes_clear(&empty, NEXUS_SIZEOF(empty));
  plan = concordia_plan_compute(arena, concordia_catalog_create(arena), &empty);
  C_TEST_REQUIRE(plan->count == 0U && plan->issues.count == 0U);
}

/* Summary: a missing requirement leaves the package out, and what requires it names the root cause. */
static void c_test_missing(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       chain[]    = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
                                                {"c", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"},
                                                {"d", "1.0.0", "\"requires\":[{\"id\":\"c\"}]"}};
  static const ConcordiaReference chained[]  = {{"a", NULL}, {"c", NULL}, {"d", NULL}};
  static const CTestPackage       ranged[]   = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\"^1.0.0\"}]"}};
  static const ConcordiaReference only_a[]   = {{"a", NULL}};
  static const CTestPackage       disabled[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}, {"b", "1.0.0", ""}};
  static const ConcordiaReference absent[]   = {{"ghost", NULL}, {"a", "9.0.0"}};
  ConcordiaProfile                uninstalled;
  const ConcordiaPlan            *plan;

  C_TEST_PLAN("chain", chain, chained,
              "\nPackage a requires b, which is missing."
              "\nPackage c was left out because a was left out."
              "\nPackage d was left out because c was left out, starting with a.");
  C_TEST_PLAN("ranged", ranged, only_a, "\nPackage a requires b, which is missing: ^1.0.0.");
  C_TEST_PLAN("disabled", disabled, only_a, "\nPackage a requires b, which is missing: it is installed but not enabled.");
  C_TEST_PLAN("absent", ranged, absent,
              "\nPackage a is enabled and missing: version 9.0.0 is not installed."
              "\nPackage ghost is enabled and missing: it is not installed.");

  nexus_memory_bytes_clear(&uninstalled, NEXUS_SIZEOF(uninstalled));
  concordia_profile_enable(arena, &uninstalled, "ghost", NULL);
  plan = concordia_plan_compute(arena, concordia_catalog_create(arena), &uninstalled);
  C_TEST_REQUIRE(plan->issues.count == 1U && plan->issues.items[0].kind == CIK_NOT_INSTALLED);
}

/* Summary: a requirement at another version leaves the package out; a used one only warns. */
static void c_test_wrong_version(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       required[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\"^2.0.0\"}]"},
                                                {"b", "1.0.0", ""},
                                                {"b", "2.0.0", ""},
                                                {"c", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}};
  static const ConcordiaReference old[]      = {{"a", NULL}, {"b", "1.0.0"}, {"c", NULL}};
  static const CTestPackage       used[] = {{"a", "1.0.0", "\"uses\":[{\"id\":\"b\",\"version\":\"^2.0.0\"},{\"id\":\"gone\"}]"}, {"b", "1.0.0", ""}};
  static const ConcordiaReference both[] = {{"a", NULL}, {"b", NULL}};

  C_TEST_PLAN("required", required, old,
              "b@1.0.0"
              "\nPackage a requires another version of b: ^2.0.0."
              "\nPackage c was left out because a was left out.");
  C_TEST_PLAN("used", used, both, "a@1.0.0 b@1.0.0\nPackage a uses b at a version it does not accept, so it loads without it: ^2.0.0.");
}

/* Summary: uses, after and before are honoured, and dropped without an issue when they would close a cycle. */
static void c_test_preferences(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       honoured[] = {{"a", "1.0.0", "\"uses\":[{\"id\":\"z\"}],\"after\":[\"y\",\"nobody\"]"},
                                                {"x", "1.0.0", "\"before\":[\"a\",\"nobody\"]"},
                                                {"y", "1.0.0", ""},
                                                {"z", "1.0.0", ""}};
  static const ConcordiaReference four[]     = {{"a", NULL}, {"x", NULL}, {"y", NULL}, {"z", NULL}};
  static const CTestPackage       mutual[]   = {{"a", "1.0.0", "\"after\":[\"b\"]"}, {"b", "1.0.0", "\"after\":[\"a\"]"}};
  static const CTestPackage       required[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}, {"b", "1.0.0", "\"after\":[\"a\"]"}};
  static const CTestPackage       used[]     = {{"a", "1.0.0", "\"after\":[\"b\"]"}, {"b", "1.0.0", "\"uses\":[{\"id\":\"a\"}]"}};
  static const ConcordiaReference both[]     = {{"b", NULL}, {"a", NULL}};

  C_TEST_PLAN("honoured", honoured, four, "x@1.0.0 y@1.0.0 z@1.0.0 a@1.0.0");
  C_TEST_PLAN("mutual", mutual, both, "b@1.0.0 a@1.0.0");
  C_TEST_PLAN("required_wins", required, both, "b@1.0.0 a@1.0.0");
  C_TEST_PLAN("uses_wins", used, both, "a@1.0.0 b@1.0.0");
}

/* Summary: a cycle of requirements leaves its members out, and what requires one of them. */
static void c_test_cycles(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       pair[]    = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"},
                                               {"c", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"},
                                               {"d", "1.0.0", ""}};
  static const ConcordiaReference four[]    = {{"a", NULL}, {"b", NULL}, {"c", NULL}, {"d", NULL}};
  static const CTestPackage       tangle[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"},{\"id\":\"c\"}]"},
                                               {"c", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}};
  static const ConcordiaReference three[]   = {{"a", NULL}, {"b", NULL}, {"c", NULL}};
  static const CTestPackage       itself[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}};
  static const ConcordiaReference only_a[]  = {{"a", NULL}};
  static const CTestPackage       refused[] = {{"a", "1.0.0", ""}, {"bad", "1.0.0", "\"colour\":1"}};

  C_TEST_PLAN("pair", pair, four,
              "d@1.0.0"
              "\nPackage a is part of a dependency cycle: a, b, a."
              "\nPackage b is part of a dependency cycle: a, b, a."
              "\nPackage c was left out because a was left out.");
  C_TEST_PLAN("tangle", tangle, three,
              "\nPackage a is part of a dependency cycle: a, b, a."
              "\nPackage b is part of a dependency cycle: a, b, a."
              "\nPackage c is part of a dependency cycle: tangled with a, b, a.");
  C_TEST_PLAN("itself", itself, only_a, "\nPackage a is part of a dependency cycle: a, a.");
  C_TEST_PLAN("refused", refused, only_a, "a@1.0.0\nPackage bad was rejected: unknown member \"colour\".");
}

/* Summary: a requirement or use of a provided name is met by any provider, and follows every one of them. */
static void c_test_provided(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       several[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"y", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\",\"exclusive\":false}]"}};
  static const ConcordiaReference three[]   = {{"a", NULL}, {"z", NULL}, {"y", NULL}};
  static const CTestPackage       broken[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"y", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference two[]     = {{"a", NULL}, {"y", NULL}};
  static const ConcordiaReference only_a[]  = {{"a", NULL}};
  static const CTestPackage       looped[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference pair[]    = {{"a", NULL}, {"b", NULL}};
  static const CTestPackage       ranged[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\",\"version\":\"*\"}]"},
                                               {"b", "1.0.0", "\"uses\":[{\"id\":\"ui\",\"version\":\"^1.0.0\"}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const CTestPackage       used[]    = {{"a", "1.0.0", "\"uses\":[{\"id\":\"ui\"}]"}, {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference a_z[]     = {{"a", NULL}, {"z", NULL}};
  static const ConcordiaReference a_b_z[]   = {{"a", NULL}, {"b", NULL}, {"z", NULL}};

  C_TEST_PLAN("several", several, three, "y@1.0.0 z@1.0.0 a@1.0.0");
  C_TEST_PLAN("one_broken", broken, three,
              "z@1.0.0 a@1.0.0"
              "\nPackage y requires gone, which is missing.");
  C_TEST_PLAN("all_broken", broken, two,
              "\nPackage y requires gone, which is missing."
              "\nPackage a was left out because y was left out.");
  C_TEST_PLAN("unprovided", several, only_a, "\nPackage a requires ui, which is missing: it is installed but not enabled.");
  C_TEST_PLAN("loop_avoided", looped, a_b_z, "z@1.0.0 a@1.0.0 b@1.0.0");
  C_TEST_PLAN("loop", looped, pair,
              "\nPackage a is part of a dependency cycle: a, b, a."
              "\nPackage b is part of a dependency cycle: a, b, a.");
  C_TEST_PLAN("ranged_name", ranged, a_b_z,
              "b@1.0.0 z@1.0.0"
              "\nPackage a gives a version range for ui, but a provided name takes none."
              "\nPackage b gives a version range for ui, but a provided name takes none.");
  C_TEST_PLAN("used_name", used, a_z, "z@1.0.0 a@1.0.0");
}

/* One incompatibility of two parties at any version; the arguments are string literals. */
#define C_TEST_CLASH(id, version, severity, first, second)                                                                                           \
  "\"incompatibilities\":[{\"id\":\"" id "\",\"version\":\"" version "\",\"severity\":\"" severity "\",\"reason\":\"r\","                            \
  "\"parties\":[{\"id\":\"" first "\"},{\"id\":\"" second "\"}]}]"

/* Summary: of the parties to a "breaks" incompatibility the one enabled later is left out; a "warns" one leaves nothing out. */
static void c_test_incompatible(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage pair[] = {
      {"a", "1.0.0", ""}, {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "breaks", "a", "b")}, {"c", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}};
  static const ConcordiaReference b_a[]     = {{"b", NULL}, {"a", NULL}, {"c", NULL}};
  static const ConcordiaReference a_b[]     = {{"a", NULL}, {"b", NULL}, {"c", NULL}};
  static const CTestPackage       warned[]  = {{"a", "1.0.0", ""}, {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "warns", "a", "b")}};
  static const ConcordiaReference both[]    = {{"a", NULL}, {"b", NULL}};
  static const CTestPackage       third[]   = {{"a", "1.0.0", ""},
                                               {"b", "1.0.0", ""},
                                               {"b", "2.0.0", ""},
                                               {"z", "1.0.0",
                                                "\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"breaks\",\"reason\":\"r\","
                                                "\"parties\":[{\"id\":\"a\"},{\"id\":\"b\",\"version\":\"^2.0.0\"}]}]"}};
  static const ConcordiaReference newer[]   = {{"a", NULL}, {"b", NULL}, {"z", NULL}};
  static const ConcordiaReference older[]   = {{"a", NULL}, {"b", "1.0.0"}, {"z", NULL}};
  static const ConcordiaReference silent[]  = {{"a", NULL}, {"b", NULL}};
  static const CTestPackage       broken[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"gone\"}]"},
                                               {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "breaks", "a", "b")}};
  static const CTestPackage       chain[]   = {{"a", "1.0.0", C_TEST_CLASH("x", "1.0.0", "breaks", "a", "b")},
                                               {"b", "1.0.0", C_TEST_CLASH("y", "1.0.0", "breaks", "b", "c")},
                                               {"c", "1.0.0", ""}};
  static const ConcordiaReference abc[]     = {{"a", NULL}, {"b", NULL}, {"c", NULL}};
  static const CTestPackage       revised[] = {{"a", "1.0.0", C_TEST_CLASH("x", "1.0.0", "breaks", "a", "b")},
                                               {"b", "1.0.0", C_TEST_CLASH("x", "1.1.0", "warns", "a", "b")}};

  C_TEST_PLAN("later_a", pair, b_a,
              "b@1.0.0"
              "\nPackage a was left out because it is incompatible with b (x): r."
              "\nPackage c was left out because a was left out.");
  C_TEST_PLAN("later_b", pair, a_b, "a@1.0.0 c@1.0.0\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN("warns", warned, both, "a@1.0.0 b@1.0.0\nPackage b is incompatible with a (x): r.");
  C_TEST_PLAN("third_party", third, newer, "a@1.0.0 z@1.0.0\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN("out_of_range", third, older, "a@1.0.0 b@1.0.0 z@1.0.0");
  C_TEST_PLAN("undeclared", third, silent, "a@1.0.0 b@2.0.0");
  C_TEST_PLAN("party_left_out", broken, both, "b@1.0.0\nPackage a requires gone, which is missing.");
  C_TEST_PLAN("chain_of_clashes", chain, abc, "a@1.0.0 c@1.0.0\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN("newest_record", revised, both, "a@1.0.0 b@1.0.0\nPackage b is incompatible with a (x): r.");
}

/*
Summary: a package that loads and resolves an incompatibility lets every party
  load, within its version range and until the profile switches it off.
*/
static void c_test_resolved(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       patched[] = {{"a", "1.0.0", ""},
                                               {"b", "1.0.0", C_TEST_CLASH("x", "1.2.0", "breaks", "a", "b")},
                                               {"r", "1.0.0", "\"resolves\":[{\"id\":\"x\",\"version\":\"^1.0.0\"}]"},
                                               {"s", "1.0.0", "\"resolves\":[{\"id\":\"x\"}]"}};
  static const ConcordiaReference without[] = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference with[]    = {{"a", NULL}, {"b", NULL}, {"r", NULL}};
  static const ConcordiaReference two[]     = {{"a", NULL}, {"b", NULL}, {"s", NULL}, {"r", NULL}};
  static const ConcordiaOverride  off[]     = {{COK_IGNORE_RESOLVER, "r", NULL}};
  static const CTestPackage       stale[]   = {{"a", "1.0.0", ""},
                                               {"b", "1.0.0", C_TEST_CLASH("x", "2.0.0", "breaks", "a", "b")},
                                               {"r", "1.0.0", "\"resolves\":[{\"id\":\"x\",\"version\":\"^1.0.0\"}]"}};
  static const CTestPackage       broken[]  = {{"a", "1.0.0", ""},
                                               {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "breaks", "a", "b")},
                                               {"r", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"resolves\":[{\"id\":\"x\"}]"}};
  static const CTestPackage       lost[]    = {{"a", "1.0.0", C_TEST_CLASH("y", "1.0.0", "breaks", "a", "r")},
                                               {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "breaks", "a", "b")},
                                               {"r", "1.0.0", "\"resolves\":[{\"id\":\"x\"}]"}};
  static const CTestPackage       warned[]  = {
      {"a", "1.0.0", ""}, {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "warns", "a", "b")}, {"r", "1.0.0", "\"resolves\":[{\"id\":\"x\"}]"}};

  C_TEST_PLAN("clashing", patched, without, "a@1.0.0\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN("resolved", patched, with, "a@1.0.0 b@1.0.0 r@1.0.0\nPackage b is incompatible with a (x), resolved by r: r.");
  C_TEST_PLAN("resolved_twice", patched, two, "a@1.0.0 b@1.0.0 r@1.0.0 s@1.0.0\nPackage b is incompatible with a (x), resolved by r: r.");
  C_TEST_PLAN_OVERRIDDEN("switched_off", patched, with, off, "a@1.0.0 r@1.0.0\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN_OVERRIDDEN("another_resolves", patched, two, off,
                         "a@1.0.0 b@1.0.0 r@1.0.0 s@1.0.0\nPackage b is incompatible with a (x), resolved by s: r.");
  C_TEST_PLAN("stale_resolver", stale, with, "a@1.0.0 r@1.0.0\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN("broken_resolver", broken, with,
              "a@1.0.0"
              "\nPackage r requires gone, which is missing."
              "\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN("losing_resolver", lost, with,
              "a@1.0.0"
              "\nPackage r was left out because it is incompatible with a (y): r."
              "\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN("resolved_warning", warned, with, "a@1.0.0 b@1.0.0 r@1.0.0\nPackage b is incompatible with a (x), resolved by r: r.");
}

/*
Summary: a package that lost a clash loads after all when the one it lost to is
  left out later, once, and what lost the same way in turn follows.
*/
static void c_test_returns(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       record[]    = {{"k", "1.0.0", C_TEST_CLASH("kr", "1.0.0", "breaks", "k", "r")},
                                                 {"l", "1.0.0", C_TEST_CLASH("wl", "1.0.0", "breaks", "w", "l")},
                                                 {"r", "1.0.0", ""},
                                                 {"w", "1.0.0", "\"requires\":[{\"id\":\"r\"}]"}};
  static const ConcordiaReference four[]      = {{"w", NULL}, {"k", NULL}, {"l", NULL}, {"r", NULL}};
  static const CTestPackage       exclusive[] = {{"k", "1.0.0", C_TEST_CLASH("kr", "1.0.0", "breaks", "k", "r")},
                                                 {"r", "1.0.0", ""},
                                                 {"y", "1.0.0", "\"requires\":[{\"id\":\"r\"}],\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"},
                                                 {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference rivals[]    = {{"y", NULL}, {"k", NULL}, {"z", NULL}, {"r", NULL}};

  C_TEST_PLAN("returned_party", record, four,
              "k@1.0.0 l@1.0.0"
              "\nPackage r was left out because it is incompatible with k (kr): r."
              "\nPackage w was left out because r was left out.");
  C_TEST_PLAN("returned_provider", exclusive, rivals,
              "k@1.0.0 z@1.0.0"
              "\nPackage r was left out because it is incompatible with k (kr): r."
              "\nPackage y was left out because r was left out.");
}

/*
Summary: an exclusive name has one provider: the chosen one, else the one enabled
  first, and what requires it then waits for the choice.
*/
static void c_test_exclusive(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       rivals[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"c", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"},
                                               {"y", "1.0.0", "\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"},
                                               {"r", "1.0.0", "\"requires\":[{\"id\":\"ui\"}],\"resolves\":[{\"id\":\"ui\"}]"}};
  static const ConcordiaReference wanted[]  = {{"a", NULL}, {"c", NULL}, {"z", NULL}, {"y", NULL}};
  static const ConcordiaReference bare[]    = {{"z", NULL}, {"y", NULL}};
  static const ConcordiaReference one[]     = {{"a", NULL}, {"y", NULL}};
  static const ConcordiaReference patched[] = {{"a", NULL}, {"z", NULL}, {"y", NULL}, {"r", NULL}};
  static const ConcordiaOverride  chosen[]  = {{COK_CHOOSE_PROVIDER, "ui", "y"}};
  static const ConcordiaOverride  unknown[] = {{COK_CHOOSE_PROVIDER, "ui", "c"}};
  static const CTestPackage       failing[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"y", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference three[]   = {{"a", NULL}, {"y", NULL}, {"z", NULL}};
  static const CTestPackage       lost[]    = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"x", "1.0.0", C_TEST_CLASH("xy", "1.0.0", "breaks", "x", "y")},
                                               {"y", "1.0.0", "\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference four[]    = {{"a", NULL}, {"x", NULL}, {"y", NULL}, {"z", NULL}};
  static const CTestPackage       used[]    = {{"a", "1.0.0", "\"uses\":[{\"id\":\"ui\"}]"},
                                               {"y", "1.0.0", "\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"},
                                               {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};

  C_TEST_PLAN("unchosen", rivals, wanted,
              "z@1.0.0"
              "\nPackage a requires ui, and no provider is chosen among y, z."
              "\nPackage y was left out because it is incompatible with z (ui): only one package may provide ui."
              "\nPackage c was left out because a was left out.");
  C_TEST_PLAN("unrequired", rivals, bare, "z@1.0.0\nPackage y was left out because it is incompatible with z (ui): only one package may provide ui.");
  C_TEST_PLAN("only_one", rivals, one, "y@1.0.0 a@1.0.0");
  C_TEST_PLAN_OVERRIDDEN("chosen_provider", rivals, wanted, chosen,
                         "y@1.0.0 a@1.0.0 c@1.0.0\nPackage z was left out because it is incompatible with y (ui): only one package may provide ui.");
  C_TEST_PLAN_OVERRIDDEN("chosen_nonsense", rivals, wanted, unknown,
                         "z@1.0.0"
                         "\nPackage a requires ui, and no provider is chosen among y, z."
                         "\nPackage y was left out because it is incompatible with z (ui): only one package may provide ui."
                         "\nPackage c was left out because a was left out.");
  C_TEST_PLAN("lifted", rivals, patched,
              "y@1.0.0 z@1.0.0 a@1.0.0 r@1.0.0"
              "\nPackage y is incompatible with z (ui), resolved by r: only one package may provide ui.");
  C_TEST_PLAN_OVERRIDDEN("chosen_fails", failing, three, chosen,
                         "\nPackage y requires gone, which is missing."
                         "\nPackage z was left out because it is incompatible with y (ui): only one package may provide ui."
                         "\nPackage a was left out because y was left out.");
  C_TEST_PLAN_OVERRIDDEN("chosen_loses", lost, four, chosen,
                         "x@1.0.0"
                         "\nPackage y was left out because it is incompatible with x (xy): r."
                         "\nPackage z was left out because it is incompatible with y (ui): only one package may provide ui."
                         "\nPackage a was left out because y was left out.");
  C_TEST_PLAN("used_exclusive", used, three,
              "y@1.0.0 a@1.0.0\nPackage z was left out because it is incompatible with y (ui): only one package may provide ui.");
}

/*
Summary: a package that provides nothing under a name may call it exclusive, as
  the application's own package from memory does.
*/
static void c_test_declared_exclusive(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaTrust trust    = {NULL, 0U, TRUE};
  static const CTestPackage   rivals[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                          {"y", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"},
                                          {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};

  static const char *const base    = "{\"concordia\":1,\"id\":\"app\",\"name\":\"App\",\"version\":\"1.0.0\",\"exclusive\":[\"ui\"]}";
  static const char *const names[] = {"app", "a", "y", "z"};

  ConcordiaCatalog *catalog = concordia_catalog_create(arena);
  ConcordiaOverride chosen  = {COK_CHOOSE_PROVIDER, "ui", "z"};
  ConcordiaProfile  profile;
  NexusPath         directory = c_test_path(root, "declared");
  NexusPath         package_path;
  const char       *described;
  uint32            i;

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&directory));
  NEXUS_PROGRAM_CHECK(concordia_catalog_memory_add(catalog, base, NULL));

  for (i = 0U; i < C_TEST_COUNT(rivals); i++) {
    package_path = c_test_members_write(&directory, &rivals[i]);
    NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &package_path, &trust));
  }

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));

  for (i = 0U; i < C_TEST_COUNT(names); i++) {
    concordia_profile_enable(arena, &profile, names[i], NULL);
  }

  described = c_test_plan_describe(arena, catalog, concordia_plan_compute(arena, catalog, &profile));

  if (!nexus_strings_string_equals(described, "app@1.0.0 y@1.0.0"
                                              "\nPackage a requires ui, and no provider is chosen among y, z."
                                              "\nPackage z was left out because it is incompatible with y (ui): only one package may provide ui.")) {
    c_test_failure_report(__FILE__, __LINE__, described);
  }

  concordia_profile_override_add(arena, &profile, &chosen);
  described = c_test_plan_describe(arena, catalog, concordia_plan_compute(arena, catalog, &profile));

  if (!nexus_strings_string_equals(described, "app@1.0.0 z@1.0.0 a@1.0.0"
                                              "\nPackage y was left out because it is incompatible with z (ui): only one package may provide ui.")) {
    c_test_failure_report(__FILE__, __LINE__, described);
  }
}

/*
Summary: a forced order that runs against one provider of a name among several:
  what then loads is still held against the clashes, and nothing loads whose
  name no package that loads provides.
*/
static void c_test_forced_provider(const NexusPath *root, NexusDataArena *arena) {
#define C_TEST_B_AGAINST_X                                                                                                                           \
  "\"requires\":[{\"id\":\"ui\"}],\"incompatibilities\":[{\"id\":\"bx\",\"version\":\"1.0.0\",\"severity\":\"breaks\",\"reason\":\"r\","             \
  "\"parties\":[{\"id\":\"b\"},{\"id\":\"x\"}]}]"
  static const CTestPackage       spare[]    = {{"b", "1.0.0", C_TEST_B_AGAINST_X},
                                                {"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"},
                                                {"q", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                                {"x", "1.0.0", ""}};
  static const CTestPackage       circular[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                                {"b", "1.0.0", C_TEST_B_AGAINST_X},
                                                {"q", "1.0.0", "\"requires\":[{\"id\":\"a\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                                {"x", "1.0.0", ""}};
  static const CTestPackage       unmet[]    = {{"b", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                                {"p", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                                {"q", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference four[]     = {{"b", NULL}, {"p", NULL}, {"q", NULL}, {"x", NULL}};
  static const ConcordiaReference others[]   = {{"a", NULL}, {"b", NULL}, {"q", NULL}, {"x", NULL}};
  static const ConcordiaReference three[]    = {{"b", NULL}, {"p", NULL}, {"q", NULL}};
  static const ConcordiaOverride  p_after[]  = {{COK_ORDER_AFTER, "p", "b"}};
  static const ConcordiaOverride  a_after[]  = {{COK_ORDER_AFTER, "a", "b"}};

  C_TEST_PLAN_OVERRIDDEN("forced_spare", spare, four, p_after,
                         "b@1.0.0 p@1.0.0"
                         "\nPackage q requires gone, which is missing."
                         "\nPackage x was left out because it is incompatible with b (bx): r."
                         "\nPackage b is part of a dependency cycle, which the profile overrides: p, b, p."
                         "\nPackage p is forced to load after b by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_circular", circular, others, a_after,
                         "b@1.0.0 a@1.0.0 q@1.0.0"
                         "\nPackage x was left out because it is incompatible with b (bx): r."
                         "\nPackage b is part of a dependency cycle, which the profile overrides: a, b, a."
                         "\nPackage a is forced to load after b by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_nobody", unmet, three, p_after,
                         "\nPackage p requires gone, which is missing."
                         "\nPackage q requires gone, which is missing."
                         "\nPackage b was left out because p was left out.");
}

/* Summary: a package meets its own requirement of a name it provides, and still follows the other providers. */
static void c_test_own_provision(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       alone[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}],\"provides\":[{\"name\":\"ui\"}]"}};
  static const CTestPackage       beside[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                              {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const CTestPackage       broken[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}],\"provides\":[{\"name\":\"ui\"}]"},
                                              {"z", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference only_a[] = {{"a", NULL}};
  static const ConcordiaReference both[]   = {{"a", NULL}, {"z", NULL}};

  C_TEST_PLAN("own_provision", alone, only_a, "a@1.0.0");
  C_TEST_PLAN("own_provision_beside", beside, both, "z@1.0.0 a@1.0.0");
  C_TEST_PLAN("own_provision_broken", broken, both, "a@1.0.0\nPackage z requires gone, which is missing.");
}

/*
Summary: of an enabled package and an enabled provider of its identifier, the one
  enabled later is left out. A package that is installed and not enabled leaves
  nothing out: the provider of its identifier gets a warning.
*/
static void c_test_name_taken(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage taken[] = {
      {"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"}, {"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}, {"ui", "1.0.0", ""}};
  static const ConcordiaReference named[]    = {{"a", NULL}, {"ui", NULL}, {"p", NULL}};
  static const ConcordiaReference provider[] = {{"a", NULL}, {"p", NULL}, {"ui", NULL}};
  static const ConcordiaReference disabled[] = {{"a", NULL}, {"p", NULL}};
  static const CTestPackage broken[] = {{"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}, {"ui", "1.0.0", "\"requires\":[{\"id\":\"gone\"}]"}};
  static const ConcordiaReference provider_after[] = {{"ui", NULL}, {"p", NULL}};
  static const CTestPackage       itself[]         = {{"a", "1.0.0", "\"provides\":[{\"name\":\"a\"}]"}};
  static const ConcordiaReference only_a[]         = {{"a", NULL}};

  C_TEST_PLAN("provider_later", taken, named,
              "ui@1.0.0 a@1.0.0\nPackage p was left out because it is incompatible with ui: ui is both a package and a provided name.");
  C_TEST_PLAN("package_later", taken, provider,
              "p@1.0.0"
              "\nPackage ui was left out because it is incompatible with p: ui is both a package and a provided name."
              "\nPackage a was left out because ui was left out.");
  /* The name may not be a package's, whether that one is enabled or only installed. */
  C_TEST_PLAN("package_disabled", taken, disabled,
              "\nPackage p was left out because it is incompatible with ui: ui is both a package and a provided name."
              "\nPackage a was left out because p was left out.");
  C_TEST_PLAN("package_broken", broken, provider_after,
              "\nPackage ui requires gone, which is missing."
              "\nPackage p was left out because it is incompatible with ui: ui is both a package and a provided name.");
  C_TEST_PLAN("own_name", itself, only_a, "\nPackage a was left out because it is incompatible with a: a is both a package and a provided name.");
}

/*
Summary: an ignored version range is reported as overridden where it did not
  hold, and the requirement or use is then met by the version there is.
*/
static void c_test_ignored_version(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       required[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\"^2.0.0\"}]"}, {"b", "1.0.0", ""}};
  static const CTestPackage       used[]     = {{"a", "1.0.0", "\"uses\":[{\"id\":\"b\",\"version\":\"^2.0.0\"}]"}, {"b", "1.0.0", ""}};
  static const CTestPackage       named[]    = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\",\"version\":\"*\"}]"},
                                                {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference both[]     = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference a_z[]      = {{"a", NULL}, {"z", NULL}};
  static const ConcordiaOverride  ignored[]  = {{COK_IGNORE_VERSION, "a", "b"}};
  static const ConcordiaOverride  name[]     = {{COK_IGNORE_VERSION, "a", "ui"}};
  static const ConcordiaOverride  other[]    = {{COK_IGNORE_VERSION, "a", "c"}, {COK_IGNORE_VERSION, "b", "b"}};

  C_TEST_PLAN_OVERRIDDEN("ignored_required", required, both, ignored,
                         "b@1.0.0 a@1.0.0\nPackage a requires another version of b, which the profile overrides: ^2.0.0.");
  C_TEST_PLAN_OVERRIDDEN("ignored_used", used, both, ignored,
                         "b@1.0.0 a@1.0.0\nPackage a uses b at a version it does not accept, which the profile overrides: ^2.0.0.");
  C_TEST_PLAN_OVERRIDDEN("ignored_name", named, a_z, name,
                         "z@1.0.0 a@1.0.0"
                         "\nPackage a gives a version range for ui, but a provided name takes none, and the profile overrides that.");
  C_TEST_PLAN_OVERRIDDEN("ignored_other", required, both, other, "b@1.0.0\nPackage a requires another version of b: ^2.0.0.");
}

/*
Summary: an ignored incompatibility leaves nothing out and is still reported,
  as overridden: at any version, at one, or within a range.
*/
static void c_test_ignored_incompatibility(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage pair[] = {
      {"a", "1.0.0", ""}, {"b", "1.0.0", C_TEST_CLASH("x", "1.2.0", "breaks", "a", "b")}, {"r", "1.0.0", "\"resolves\":[{\"id\":\"x\"}]"}};
  static const CTestPackage       warned[]   = {{"a", "1.0.0", ""}, {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "warns", "a", "b")}};
  static const CTestPackage       rivals[]   = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                                {"y", "1.0.0", "\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"},
                                                {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference both[]     = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference resolved[] = {{"a", NULL}, {"b", NULL}, {"r", NULL}};
  static const ConcordiaReference three[]    = {{"a", NULL}, {"y", NULL}, {"z", NULL}};
  static const ConcordiaOverride  any[]      = {{COK_IGNORE_INCOMPATIBILITY, "x", NULL}};
  static const ConcordiaOverride  one[]      = {{COK_IGNORE_INCOMPATIBILITY, "x", "1.2.0"}};
  static const ConcordiaOverride  range[]    = {{COK_IGNORE_INCOMPATIBILITY, "x", "^1.0.0"}};
  static const ConcordiaOverride  stale[]    = {{COK_IGNORE_INCOMPATIBILITY, "x", "1.0.0"},
                                                {COK_IGNORE_INCOMPATIBILITY, "x", "<1.2.0"},
                                                {COK_IGNORE_INCOMPATIBILITY, "x", "newest"},
                                                {COK_IGNORE_INCOMPATIBILITY, "w", NULL}};
  static const ConcordiaOverride  name[]     = {{COK_IGNORE_INCOMPATIBILITY, "ui", NULL}};

#define C_TEST_IGNORED "a@1.0.0 b@1.0.0\nPackage b is incompatible with a (x), which the profile overrides: r."
  C_TEST_PLAN_OVERRIDDEN("ignored_any", pair, both, any, C_TEST_IGNORED);
  C_TEST_PLAN_OVERRIDDEN("ignored_one", pair, both, one, C_TEST_IGNORED);
  C_TEST_PLAN_OVERRIDDEN("ignored_range", pair, both, range, C_TEST_IGNORED);
  C_TEST_PLAN_OVERRIDDEN("ignored_stale", pair, both, stale, "a@1.0.0\nPackage b was left out because it is incompatible with a (x): r.");
  C_TEST_PLAN_OVERRIDDEN("ignored_resolved", pair, resolved, any,
                         "a@1.0.0 b@1.0.0 r@1.0.0\nPackage b is incompatible with a (x), resolved by r, which the profile overrides: r.");
  C_TEST_PLAN_OVERRIDDEN("ignored_warning", warned, both, any, C_TEST_IGNORED);
  C_TEST_PLAN_OVERRIDDEN("ignored_exclusive", rivals, three, name,
                         "y@1.0.0 z@1.0.0 a@1.0.0"
                         "\nPackage z is incompatible with y (ui), which the profile overrides: only one package may provide ui.");
}

/*
Summary: a forced order beats a preference silently and a requirement by the
  package it names loudly: the requirement no longer orders the two, but must
  still be met.
*/
static void c_test_forced_order(const NexusPath *root, NexusDataArena *arena) {
  static const CTestPackage       loose[]   = {{"a", "1.0.0", ""}, {"b", "1.0.0", "\"after\":[\"a\"]"}};
  static const CTestPackage       needed[]  = {{"a", "1.0.0", ""}, {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}};
  static const CTestPackage       mutual[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}, {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}};
  static const CTestPackage       chained[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"c\"}]"},
                                               {"c", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}};
  static const CTestPackage       broken[]  = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"},{\"id\":\"gone\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"},
                                               {"c", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}};
  static const CTestPackage       through[] = {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"},{\"id\":\"c\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"},
                                               {"c", "1.0.0", "\"requires\":[{\"id\":\"gone\"}]"}};
  static const CTestPackage       named[]   = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}],\"provides\":[{\"name\":\"ui\"}]"}};
  static const CTestPackage       unmet[]   = {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
                                               {"b", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\"}]"}};
  static const ConcordiaReference both[]    = {{"a", NULL}, {"b", NULL}};
  static const ConcordiaReference three[]   = {{"a", NULL}, {"b", NULL}, {"c", NULL}};
  static const ConcordiaOverride  a_after[] = {{COK_ORDER_AFTER, "a", "b"}};
  static const ConcordiaOverride  b_after[] = {{COK_ORDER_AFTER, "b", "a"}};
  static const ConcordiaOverride  a_c[]     = {{COK_ORDER_AFTER, "a", "c"}};
  static const ConcordiaOverride  against[] = {{COK_ORDER_AFTER, "a", "b"}, {COK_ORDER_AFTER, "b", "a"}};
  static const ConcordiaOverride  nothing[] = {{COK_ORDER_AFTER, "a", "a"}, {COK_ORDER_AFTER, "a", "ghost"}, {COK_ORDER_AFTER, "ghost", "a"}};

#define C_TEST_WAIVED(order, package, cycle) order "\nPackage " package " is part of a dependency cycle, which the profile overrides: " cycle "."
  C_TEST_PLAN_OVERRIDDEN("forced_loose", loose, both, a_after,
                         "b@1.0.0 a@1.0.0"
                         "\nPackage a is forced to load after b by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_absent", loose, both, nothing, "a@1.0.0 b@1.0.0");
  C_TEST_PLAN_OVERRIDDEN("forced_needed", needed, both, a_after,
                         C_TEST_WAIVED("b@1.0.0 a@1.0.0", "b", "a, b, a") "\nPackage a is forced to load after b by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_mutual", mutual, both, a_after,
                         C_TEST_WAIVED("b@1.0.0 a@1.0.0", "b", "a, b, a") "\nPackage a is forced to load after b by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_other", mutual, both, b_after,
                         C_TEST_WAIVED("a@1.0.0 b@1.0.0", "a", "b, a, b") "\nPackage b is forced to load after a by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_long", chained, three, a_c,
                         C_TEST_WAIVED("c@1.0.0 b@1.0.0 a@1.0.0", "c", "a, c, a") "\nPackage a is forced to load after c by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_broken", broken, three, a_after,
                         "\nPackage a requires gone, which is missing."
                         "\nPackage b was left out because a was left out."
                         "\nPackage c was left out because b was left out, starting with a.");
  C_TEST_PLAN_OVERRIDDEN("forced_through", through, three, a_after,
                         "\nPackage c requires gone, which is missing."
                         "\nPackage a was left out because b was left out, starting with c."
                         "\nPackage b was left out because a was left out, starting with c.");
  C_TEST_PLAN_OVERRIDDEN("forced_name", named, both, b_after,
                         C_TEST_WAIVED("a@1.0.0 b@1.0.0", "a", "b, a, b") "\nPackage b is forced to load after a by the profile.");
  C_TEST_PLAN_OVERRIDDEN("forced_unmet", unmet, both, b_after,
                         "\nPackage b requires gone, which is missing."
                         "\nPackage a was left out because b was left out.");
  C_TEST_PLAN_OVERRIDDEN("forced_against", loose, both, against,
                         "\nPackage a is part of a dependency cycle: a, b, a."
                         "\nPackage b is part of a dependency cycle: a, b, a.");
}

/*
One issue a user silences: the packages, all enabled in this order, the issue by
its kind and package, and the plan once its override is saved and read back.
silenced is NULL where no override can silence the issue.
*/
typedef struct CTestSilence {
  const char        *name;
  const CTestPackage packages[3];
  uint32             package_count;
  ConcordiaIssueKind kind;
  const char        *package;
  const char        *silenced;
} CTestSilence;

static const ConcordiaIssue *c_test_issue_find(const ConcordiaPlan *plan, ConcordiaIssueKind kind, const char *package) {
  uint32 i;

  for (i = 0U; i < plan->issues.count; i++) {
    if (plan->issues.items[i].kind == kind && nexus_strings_string_equals(plan->issues.items[i].package, package)) {
      return &plan->issues.items[i];
    }
  }

  return NULL;
}

/*
Summary: the override an issue gives silences it: saved and read back after a
  restart, the plan loads the package.
*/
static void c_test_silenced(const NexusPath *root, NexusDataArena *arena) {
  static const CTestSilence cases[] = {
      {"version",
       {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\",\"version\":\"^2.0.0\"}]"}, {"b", "1.0.0", ""}},
       2U,
       CIK_WRONG_VERSION,
       "a",
       "b@1.0.0 a@1.0.0\nPackage a requires another version of b, which the profile overrides: ^2.0.0."},
      {"breaks",
       {{"a", "1.0.0", ""}, {"b", "1.0.0", C_TEST_CLASH("x", "1.0.0", "breaks", "a", "b")}},
       2U,
       CIK_INCOMPATIBLE,
       "b",
       "a@1.0.0 b@1.0.0\nPackage b is incompatible with a (x), which the profile overrides: r."},
      {"exclusive",
       {{"y", "1.0.0", "\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"}, {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}},
       2U,
       CIK_INCOMPATIBLE,
       "z",
       "y@1.0.0 z@1.0.0\nPackage z is incompatible with y (ui), which the profile overrides: only one package may provide ui."},
      {"unchosen",
       {{"a", "1.0.0", "\"requires\":[{\"id\":\"ui\"}]"},
        {"b", "1.0.0", "\"requires\":[{\"id\":\"gone\"}],\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"},
        {"z", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}},
       3U,
       CIK_PROVIDER_UNCHOSEN,
       "a",
       "z@1.0.0 a@1.0.0\nPackage b requires gone, which is missing."},
      {"cycle",
       {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}, {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}},
       2U,
       CIK_CYCLE,
       "a",
       "a@1.0.0 b@1.0.0\nPackage a is part of a dependency cycle, which the profile overrides: b, a, b.\nPackage b is forced to load after a by the "
       "profile."},
      {"long_cycle",
       {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
        {"b", "1.0.0", "\"requires\":[{\"id\":\"c\"}]"},
        {"c", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}},
       3U,
       CIK_CYCLE,
       "b",
       "b@1.0.0 a@1.0.0 c@1.0.0\nPackage b is part of a dependency cycle, which the profile overrides: c, b, c.\nPackage c is forced to load after b "
       "by the profile."},
      {"off_the_cycle",
       {{"a", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"},
        {"b", "1.0.0", "\"requires\":[{\"id\":\"a\"},{\"id\":\"c\"}]"},
        {"c", "1.0.0", "\"requires\":[{\"id\":\"b\"}]"}},
       3U,
       CIK_CYCLE,
       "c",
       NULL},
      {"itself", {{"a", "1.0.0", "\"requires\":[{\"id\":\"a\"}]"}}, 1U, CIK_CYCLE, "a", NULL},
      {"taken", {{"p", "1.0.0", "\"provides\":[{\"name\":\"ui\"}]"}, {"ui", "1.0.0", ""}}, 2U, CIK_INCOMPATIBLE, "ui", NULL}};
  static const ConcordiaTrust trust = {NULL, 0U, TRUE};
  uint32                      i;
  uint32                      at;

  for (i = 0U; i < C_TEST_COUNT(cases); i++) {
    const CTestSilence   *test = &cases[i];
    const ConcordiaPlan  *plan;
    const ConcordiaIssue *issue;
    ConcordiaCatalog     *catalog = concordia_catalog_create(arena);
    ConcordiaProfile      profile;
    ConcordiaProfile      restarted;
    ConcordiaOverride     override;
    NexusPath             directory = c_test_path(root, test->name);
    NexusPath             saved;
    const char           *described;
    boolean               found = FALSE;
    boolean               is_silenceable;

    NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&directory));
    nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));

    for (at = 0U; at < test->package_count; at++) {
      NexusPath package_path = c_test_members_write(&directory, &test->packages[at]);

      NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &package_path, &trust));
      concordia_profile_enable(arena, &profile, test->packages[at].identifier, NULL);
    }

    plan  = concordia_plan_compute(arena, catalog, &profile);
    issue = c_test_issue_find(plan, test->kind, test->package);

    if (issue == NULL) {
      c_test_failure_report(__FILE__, __LINE__, test->name);
      continue;
    }

    is_silenceable = concordia_issue_override_get(issue, &override);

    if (is_silenceable != (test->silenced != NULL)) {
      c_test_failure_report(__FILE__, __LINE__, test->name);
    }

    if (!is_silenceable || test->silenced == NULL) {
      continue;
    }

    /* The override names the version of an incompatibility; an exclusive name has none. */
    if (override.kind == COK_IGNORE_INCOMPATIBILITY) {
      C_TEST_REQUIRE(nexus_strings_string_equals_nullable(override.other, issue->incompatibility_version));
      C_TEST_REQUIRE((override.other == NULL) == nexus_strings_string_equals(override.subject, "ui"));
    }

    concordia_profile_override_add(arena, &profile, &override);
    saved = c_test_path(&directory, "profile.json");
    NEXUS_PROGRAM_CHECK(concordia_profile_write(&saved, &profile));
    NEXUS_PROGRAM_CHECK(concordia_profile_read(arena, &saved, &restarted, &found));
    described = c_test_plan_describe(arena, catalog, concordia_plan_compute(arena, catalog, &restarted));

    if (!found || !nexus_strings_string_equals(described, test->silenced)) {
      c_test_failure_report(__FILE__, __LINE__, described);
    }
  }
}

typedef struct CTestRange {
  const char *range;
  const char *version;
  boolean     holds;
  int         line;
} CTestRange;

static const CTestRange  ranges[]    = {{"*", "0.0.1", TRUE, __LINE__},
                                        {"^1.2.3", "1.2.3", TRUE, __LINE__},
                                        {"^1.2.3", "1.9.0", TRUE, __LINE__},
                                        {"^1.2.3", "1.2.2", FALSE, __LINE__},
                                        {"^1.2.3", "2.0.0", FALSE, __LINE__},
                                        {"^0.2.0", "0.3.0", TRUE, __LINE__},
                                        {"=1.2.3", "1.2.3", TRUE, __LINE__},
                                        {"=1.2.3", "1.2.4", FALSE, __LINE__},
                                        {">1.2.3", "1.2.3", FALSE, __LINE__},
                                        {">1.2.3", "1.2.4", TRUE, __LINE__},
                                        {">=1.2.3", "1.2.3", TRUE, __LINE__},
                                        {">=1.2.3", "1.2.2", FALSE, __LINE__},
                                        {"<1.0.0", "0.9.9", TRUE, __LINE__},
                                        {"<1.0.0", "1.0.0", FALSE, __LINE__},
                                        {"<=1.0.0", "1.0.0", TRUE, __LINE__},
                                        {"<=1.0.0", "1.0.1", FALSE, __LINE__},
                                        {">=1.0.0 <2.0.0", "1.5.0", TRUE, __LINE__},
                                        {">=1.0.0 <2.0.0", "2.0.0", FALSE, __LINE__},
                                        {">=1.0.0 <2.0.0", "0.9.0", FALSE, __LINE__},
                                        {">=1.0.0   <2.0.0", "1.0.0", TRUE, __LINE__}};
static const char *const malformed[] = {"1.0.0",    "^1.0",     ">= 1.0.0",       "~1.0.0",        "* ",      "^1.0.0 <2.0.0",
                                        " >=1.0.0", ">=1.0.0 ", ">=1.0.0 *",      "==1.0.0",       "=>1.0.0", "^",
                                        ">",        ">=01.0.0", ">=1.0.0,<2.0.0", ">=1.0.0<2.0.0", "latest"};
static const char *const places[]    = {"\"requires\":[{\"id\":\"b\",\"version\":\"%s\"}]", "\"uses\":[{\"id\":\"b\",\"version\":\"%s\"}]",
                                        "\"resolves\":[{\"id\":\"b\",\"version\":\"%s\"}]",
                                        ("\"incompatibilities\":[{\"id\":\"x\",\"version\":\"1.0.0\",\"severity\":\"warns\",\"reason\":\"r\","
                                         "\"parties\":[{\"id\":\"b\",\"version\":\"%s\"}]}]")};

/* Summary: which versions a range accepts, and which ranges reject their manifest. */
static void c_test_ranges(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaReference both[] = {{"a", NULL}, {"b", NULL}};
  CTestPackage                    packages[2];
  char                            members[512];
  char                            expected[256];
  char                            name[32];
  uint32                          i;

  for (i = 0U; i < C_TEST_COUNT(ranges); i++) {
    (void)nexus_strings_string_format_with_truncation(members, NEXUS_SIZEOF(members), places[0], ranges[i].range);
    packages[0].identifier = "a";
    packages[0].version    = "1.0.0";
    packages[0].members    = members;
    packages[1].identifier = "b";
    packages[1].version    = ranges[i].version;
    packages[1].members    = "";

    if (ranges[i].holds) {
      (void)nexus_strings_string_format_with_truncation(expected, NEXUS_SIZEOF(expected), "b@%s a@1.0.0", ranges[i].version);
    } else {
      (void)nexus_strings_string_format_with_truncation(expected, NEXUS_SIZEOF(expected), "b@%s\nPackage a requires another version of b: %s.",
                                                        ranges[i].version, ranges[i].range);
    }

    (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), "range%u", i);
    c_test_plan(root, arena, name, packages, 2U, both, 2U, NULL, 0U, expected, ranges[i].line);
  }

  for (i = 0U; i < C_TEST_COUNT(malformed) * C_TEST_COUNT(places); i++) {
    (void)nexus_strings_string_format_with_truncation(members, NEXUS_SIZEOF(members), places[i % C_TEST_COUNT(places)],
                                                      malformed[i / C_TEST_COUNT(places)]);
    packages[0].identifier = "a";
    packages[0].version    = "1.0.0";
    packages[0].members    = members;
    (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), "malformed%u", i);
    c_test_plan(root, arena, name, packages, 1U, both, 0U, NULL, 0U, "\nPackage a was rejected: \"version\" has the wrong form.", __LINE__);
  }
}

/* Summary: the numbers 0 to count - 1 in a random order. */
static void c_test_shuffle(NexusRandomGenerator *generator, uint32 *numbers, uint32 count) {
  NexusDataArray view = nexus_data_array_view_create(numbers, NEXUS_SIZEOF(numbers[0]), count);
  uint32         i;

  for (i = 0U; i < count; i++) {
    numbers[i] = i;
  }

  NEXUS_PROGRAM_CHECK(nexus_data_array_shuffle(&view, generator));
}

/*
Summary: random sets with requirements, uses and orderings give the same plan in
  any order of adding and enabling, and no package loads before what it requires.
*/
static void c_test_random_sets(const NexusPath *root, NexusDataArena *arena) {
  static const char *const    names[C_TEST_SET_SIZE] = {"a", "b", "c", "d", "e", "f", "g"};
  static const ConcordiaTrust trust                  = {NULL, 0U, TRUE};
  NexusRandomGenerator        generator;
  NexusStringBuilder          builder;
  NexusPath                   directories[C_TEST_SET_SIZE];
  NexusPath                   set_directory;
  char                        name[32];
  CTestPackage                package;

  ConcordiaProfile     profile;
  ConcordiaCatalog    *catalog;
  const ConcordiaPlan *plan;
  const char          *first = NULL;
  const char          *described;

  boolean requires_first[C_TEST_SET_SIZE][C_TEST_SET_SIZE];
  uint32  order[C_TEST_SET_SIZE];
  uint32  position[C_TEST_SET_SIZE];

  uint32 set;
  uint32 turn;
  uint32 i;
  uint32 j;

  nexus_random_generator_initialize_pcg32(&generator, C_TEST_SEED, 1U);

  for (set = 0U; set < C_TEST_SETS; set++) {
    (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), "set%u", set);
    set_directory = c_test_path(root, name);
    NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&set_directory));

    for (i = 0U; i < C_TEST_SET_SIZE; i++) {
      uint32 target = c_test_random(&generator, C_TEST_SET_SIZE);

      builder = nexus_strings_string_builder_create_growable(0U);
      nexus_memory_bytes_clear(requires_first[i], NEXUS_SIZEOF(requires_first[i]));
      requires_first[i][target] = c_test_random(&generator, 3U) == 0U;

      if (requires_first[i][target]) {
        NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(&builder, "\"requires\":[{\"id\":\"%s\"}],", names[target]));
      }

      NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(
          &builder, "\"uses\":[{\"id\":\"%s\"}],\"after\":[\"%s\"],\"before\":[\"%s\"]", names[c_test_random(&generator, C_TEST_SET_SIZE)],
          names[c_test_random(&generator, C_TEST_SET_SIZE)], names[c_test_random(&generator, C_TEST_SET_SIZE)]));

      package.identifier = names[i];
      package.version    = "1.0.0";
      package.members    = nexus_strings_string_builder_string_get(&builder);
      directories[i]     = c_test_members_write(&set_directory, &package);
      nexus_strings_string_builder_destroy(&builder);
    }

    for (turn = 0U; turn < C_TEST_ORDERS; turn++) {
      catalog = concordia_catalog_create(arena);
      nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));
      c_test_shuffle(&generator, order, C_TEST_SET_SIZE);

      for (i = 0U; i < C_TEST_SET_SIZE; i++) {
        NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directories[order[i]], &trust));
      }

      c_test_shuffle(&generator, order, C_TEST_SET_SIZE);

      for (i = 0U; i < C_TEST_SET_SIZE; i++) {
        concordia_profile_enable(arena, &profile, names[order[i]], NULL);
      }

      plan      = concordia_plan_compute(arena, catalog, &profile);
      described = c_test_plan_describe(arena, catalog, plan);

      if (turn == 0U) {
        first = described;
      } else if (!nexus_strings_string_equals(described, first)) {
        c_test_failure_report(__FILE__, __LINE__, described);
      }

      for (i = 0U; i < C_TEST_SET_SIZE; i++) {
        position[i] = C_TEST_SET_SIZE;
      }

      for (i = 0U; i < plan->count; i++) {
        const char *identifier = concordia_catalog_package_get(catalog, plan->order[i])->identifier;

        position[identifier[0] - 'a'] = i;
      }

      for (i = 0U; i < C_TEST_SET_SIZE; i++) {
        for (j = 0U; j < C_TEST_SET_SIZE; j++) {
          if (requires_first[i][j] && position[i] != C_TEST_SET_SIZE) {
            C_TEST_REQUIRE(position[j] < position[i]);
          }
        }
      }
    }
  }
}

/*
Summary: random sets that require provided names and break one another give the
  same plan in any order of adding and enabling. No two parties to a clash load,
  an exclusive name has one provider and a requirement of a name follows one.
*/
static void c_test_random_clashes(const NexusPath *root, NexusDataArena *arena) {
  static const char *const    names[C_TEST_SET_SIZE] = {"a", "b", "c", "d", "e", "f", "g"};
  static const ConcordiaTrust trust                  = {NULL, 0U, TRUE};
  NexusRandomGenerator        generator;
  NexusStringBuilder          builder;
  NexusPath                   directories[C_TEST_SET_SIZE];
  NexusPath                   set_directory;
  char                        name[32];
  CTestPackage                package;

  ConcordiaProfile     profile;
  ConcordiaCatalog    *catalog;
  const ConcordiaPlan *plan;
  const char          *first = NULL;
  const char          *described;

  uint32  order[C_TEST_SET_SIZE];
  uint32  enabled_order[C_TEST_SET_SIZE];
  uint32  position[C_TEST_SET_SIZE];
  uint32  rival[C_TEST_SET_SIZE];
  boolean is_provider[C_TEST_SET_SIZE];
  boolean is_requirer[C_TEST_SET_SIZE];

  uint32 set;
  uint32 turn;
  uint32 providers;
  uint32 earlier;
  uint32 i;
  uint32 j;

  nexus_random_generator_initialize_pcg32(&generator, C_TEST_SEED, 2U);

  for (set = 0U; set < C_TEST_SETS; set++) {
    (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), "clashes%u", set);
    set_directory = c_test_path(root, name);
    NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&set_directory));

    for (i = 0U; i < C_TEST_SET_SIZE; i++) {
      is_provider[i] = c_test_random(&generator, 3U) == 0U;
      is_requirer[i] = !is_provider[i] && c_test_random(&generator, 3U) == 0U;
      rival[i]       = (i + 1U + c_test_random(&generator, C_TEST_SET_SIZE - 1U)) % C_TEST_SET_SIZE;
      builder        = nexus_strings_string_builder_create_growable(0U);
      NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(
          &builder,
          "\"incompatibilities\":[{\"id\":\"%s\",\"version\":\"1.0.0\",\"severity\":\"breaks\",\"reason\":\"r\","
          "\"parties\":[{\"id\":\"%s\"},{\"id\":\"%s\"}]}]",
          names[i], names[i], names[rival[i]]));

      if (is_provider[i]) {
        NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append(&builder, ",\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"));
      }

      if (is_requirer[i]) {
        NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append(&builder, ",\"requires\":[{\"id\":\"ui\"}]"));
      }

      package.identifier = names[i];
      package.version    = "1.0.0";
      package.members    = nexus_strings_string_builder_string_get(&builder);
      directories[i]     = c_test_members_write(&set_directory, &package);
      nexus_strings_string_builder_destroy(&builder);
    }

    /* The order of enabling decides who loses, so it stays; the order of adding does not. */
    c_test_shuffle(&generator, enabled_order, C_TEST_SET_SIZE);

    for (turn = 0U; turn < C_TEST_ORDERS; turn++) {
      catalog = concordia_catalog_create(arena);
      nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));
      c_test_shuffle(&generator, order, C_TEST_SET_SIZE);

      for (i = 0U; i < C_TEST_SET_SIZE; i++) {
        NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directories[order[i]], &trust));
      }

      for (i = 0U; i < C_TEST_SET_SIZE; i++) {
        concordia_profile_enable(arena, &profile, names[enabled_order[i]], NULL);
        position[i] = C_TEST_SET_SIZE;
      }

      plan      = concordia_plan_compute(arena, catalog, &profile);
      described = c_test_plan_describe(arena, catalog, plan);

      if (turn == 0U) {
        first = described;
      } else if (!nexus_strings_string_equals(described, first)) {
        c_test_failure_report(__FILE__, __LINE__, described);
      }

      for (i = 0U; i < plan->count; i++) {
        position[concordia_catalog_package_get(catalog, plan->order[i])->identifier[0] - 'a'] = i;
      }

      providers = 0U;
      earlier   = C_TEST_SET_SIZE;

      for (i = 0U; i < C_TEST_SET_SIZE; i++) {
        C_TEST_REQUIRE(position[i] == C_TEST_SET_SIZE || position[rival[i]] == C_TEST_SET_SIZE);

        if (is_provider[i] && position[i] != C_TEST_SET_SIZE) {
          providers++;
          earlier = position[i];
        }
      }

      C_TEST_REQUIRE(providers <= 1U);

      for (j = 0U; j < C_TEST_SET_SIZE; j++) {
        if (is_requirer[j] && position[j] != C_TEST_SET_SIZE) {
          C_TEST_REQUIRE(earlier < position[j]);
        }
      }
    }
  }
}

/* Summary: TRUE when the plan still has this issue in effect. */
static boolean c_test_issue_stands(const ConcordiaPlan *plan, const ConcordiaIssue *issue) {
  uint32 i;

  for (i = 0U; i < plan->issues.count; i++) {
    const ConcordiaIssue *found = &plan->issues.items[i];

    if (found->kind == issue->kind && !found->is_overridden && found->resolved_by == NULL &&
        nexus_strings_string_equals(found->package, issue->package) && found->other != NULL && issue->other != NULL &&
        nexus_strings_string_equals(found->other, issue->other) &&
        (issue->incompatibility == NULL || nexus_strings_string_equals(found->incompatibility, issue->incompatibility))) {
      return TRUE;
    }
  }

  return FALSE;
}

/*
Summary: random sets with cycles, ranges, clashes and exclusive names: whatever
  override an issue gives, adding it silences that issue, and adding them one
  after another comes to an end.
*/
static void c_test_random_overrides(const NexusPath *root, NexusDataArena *arena) {
  static const char *const    names[C_TEST_SET_SIZE] = {"a", "b", "c", "d", "e", "f", "g"};
  static const ConcordiaTrust trust                  = {NULL, 0U, TRUE};
  NexusRandomGenerator        generator;
  NexusStringBuilder          builder;
  NexusPath                   set_directory;
  NexusPath                   directory;
  char                        name[32];
  CTestPackage                package;

  uint32 silenced = 0U;
  uint32 set;
  uint32 turn;
  uint32 i;

  nexus_random_generator_initialize_pcg32(&generator, C_TEST_SEED, 3U);

  for (set = 0U; set < C_TEST_SETS; set++) {
    ConcordiaCatalog *catalog = concordia_catalog_create(arena);
    ConcordiaProfile  profile;

    (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), "overrides%u", set);
    set_directory = c_test_path(root, name);
    NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_create(&set_directory));
    nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));

    for (i = 0U; i < C_TEST_SET_SIZE; i++) {
      builder = nexus_strings_string_builder_create_growable(0U);
      NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(
          &builder, "\"requires\":[{\"id\":\"%s\",\"version\":\"%s\"}%s]", names[c_test_random(&generator, C_TEST_SET_SIZE)],
          c_test_random(&generator, 4U) == 0U ? "^2.0.0" : "*", c_test_random(&generator, 4U) == 0U ? ",{\"id\":\"ui\"}" : ""));

      if (c_test_random(&generator, 3U) == 0U) {
        NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append(&builder, ",\"provides\":[{\"name\":\"ui\",\"exclusive\":true}]"));
      }

      if (c_test_random(&generator, 3U) == 0U) {
        NEXUS_PROGRAM_CHECK(nexus_strings_string_builder_append_formatted(
            &builder,
            ",\"incompatibilities\":[{\"id\":\"%s\",\"version\":\"1.0.0\",\"severity\":\"breaks\",\"reason\":\"r\","
            "\"parties\":[{\"id\":\"%s\"},{\"id\":\"%s\"}]}]",
            names[i], names[i], names[c_test_random(&generator, C_TEST_SET_SIZE)]));
      }

      package.identifier = names[i];
      package.version    = "1.0.0";
      package.members    = nexus_strings_string_builder_string_get(&builder);
      directory          = c_test_members_write(&set_directory, &package);
      NEXUS_PROGRAM_CHECK(concordia_catalog_package_add(catalog, &directory, &trust));
      concordia_profile_enable(arena, &profile, names[i], NULL);
      nexus_strings_string_builder_destroy(&builder);
    }

    /* Each turn silences one issue, the first that has an override. */
    for (turn = 0U; turn < C_TEST_SET_SIZE * C_TEST_SET_SIZE; turn++) {
      const ConcordiaPlan *plan = concordia_plan_compute(arena, catalog, &profile);
      ConcordiaIssue       issue;
      ConcordiaOverride    override;
      uint32               before = profile.override_count;

      for (i = 0U; i < plan->issues.count; i++) {
        issue = plan->issues.items[i];

        if (!issue.is_overridden && issue.resolved_by == NULL && concordia_issue_override_get(&issue, &override)) {
          break;
        }
      }

      if (i == plan->issues.count) {
        break;
      }

      concordia_profile_override_add(arena, &profile, &override);
      plan = concordia_plan_compute(arena, catalog, &profile);

      if (profile.override_count == before || c_test_issue_stands(plan, &issue)) {
        c_test_failure_report(__FILE__, __LINE__, c_test_plan_describe(arena, catalog, plan));
        break;
      }

      silenced++;
    }

    C_TEST_REQUIRE(turn < C_TEST_SET_SIZE * C_TEST_SET_SIZE);
  }

  C_TEST_REQUIRE(silenced > C_TEST_SETS);
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_order(&root, &arena);
  c_test_missing(&root, &arena);
  c_test_wrong_version(&root, &arena);
  c_test_preferences(&root, &arena);
  c_test_cycles(&root, &arena);
  c_test_provided(&root, &arena);
  c_test_own_provision(&root, &arena);
  c_test_incompatible(&root, &arena);
  c_test_resolved(&root, &arena);
  c_test_exclusive(&root, &arena);
  c_test_returns(&root, &arena);
  c_test_declared_exclusive(&root, &arena);
  c_test_ignored_version(&root, &arena);
  c_test_ignored_incompatibility(&root, &arena);
  c_test_forced_order(&root, &arena);
  c_test_forced_provider(&root, &arena);
  c_test_silenced(&root, &arena);
  c_test_random_overrides(&root, &arena);
  c_test_name_taken(&root, &arena);
  c_test_ranges(&root, &arena);
  c_test_random_sets(&root, &arena);
  c_test_random_clashes(&root, &arena);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
