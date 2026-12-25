#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

#define C_TEST_MODS_MAXIMUM 4U

/* A memory package: its identifier and its one patch file. */
typedef struct CTestMod {
  const char *identifier;
  const char *patches;
} CTestMod;

/* Summary: the data of memory packages, which load in the order of their identifiers. */
static const ConcordiaData *c_test_data_compute(NexusDataArena *arena, const CTestMod *mods, uint32 count) {
  ConcordiaProfile  profile = {NULL, NULL, 0U, NULL, 0U};
  ConcordiaCatalog *catalog = concordia_catalog_create(arena);
  char              manifest[256];
  uint32            i;

  for (i = 0U; i < count; i++) {
    (void)nexus_strings_string_format_with_truncation(manifest, NEXUS_SIZEOF(manifest),
                                                      "{\"concordia\":1,\"id\":\"%s\",\"name\":\"M\",\"version\":\"1.0.0\"}", mods[i].identifier);
    NEXUS_PROGRAM_CHECK(concordia_catalog_memory_add(catalog, manifest, mods[i].patches));
    concordia_profile_enable(arena, &profile, mods[i].identifier, NULL);
  }

  C_TEST_REQUIRE(concordia_catalog_package_count(catalog) == count);

  return concordia_data_compute(arena, catalog, concordia_plan_compute(arena, catalog, &profile), NULL);
}

/* Summary: requires a value to be written as expected; "none" for no value. */
static void c_test_value_expect(const NexusJson *value, const char *expected, int line) {
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(0U);
  NexusJsonWriter    writer  = nexus_json_writer_create(&builder);
  const char        *written = "none";

  if (value != NULL) {
    nexus_json_writer_value(&writer, value);
    NEXUS_PROGRAM_CHECK(nexus_json_writer_finish(&writer));
    written = nexus_strings_string_builder_string_get(&builder);
  }

  if (!nexus_strings_string_equals(written, expected)) {
    c_test_failure_report(__FILE__, line, written);
  }

  nexus_strings_string_builder_destroy(&builder);
}

#define C_TEST_ADD_RECORD(type, record, value) "{\"op\":\"add-record\",\"type\":\"" type "\",\"record\":\"" record "\",\"value\":" value "}"

/* Summary: added records are listed by type and name, in the order of their bytes. */
static void c_test_add_record(NexusDataArena *arena) {
  static const CTestMod mods[] = {
      {"a", "[" C_TEST_ADD_RECORD("weapon", "sword", "{\"damage\":10,\"tags\":[\"iron\"]}") "," C_TEST_ADD_RECORD("armor", "helm", "{}") "]"},
      {"b", "[" C_TEST_ADD_RECORD("weapon", "axe", "{\"damage\":12}") "]"}};

  const ConcordiaData *data = c_test_data_compute(arena, mods, 2U);

  C_TEST_REQUIRE(concordia_data_issues_get(data).count == 0U);
  C_TEST_REQUIRE(concordia_data_type_count(data) == 2U);

  if (concordia_data_type_count(data) != 2U) {
    return;
  }

  C_TEST_REQUIRE(nexus_strings_string_equals(concordia_data_type_get(data, 0U), "armor"));
  C_TEST_REQUIRE(nexus_strings_string_equals(concordia_data_type_get(data, 1U), "weapon"));
  C_TEST_REQUIRE(concordia_data_record_count(data, "weapon") == 2U);
  C_TEST_REQUIRE(concordia_data_record_count(data, "potion") == 0U);
  C_TEST_REQUIRE(nexus_strings_string_equals(concordia_data_record_name_get(data, "weapon", 0U), "axe"));
  C_TEST_REQUIRE(nexus_strings_string_equals(concordia_data_record_name_get(data, "weapon", 1U), "sword"));
  c_test_value_expect(concordia_data_record_get(data, "weapon", "sword"), "{\"damage\":10,\"tags\":[\"iron\"]}", __LINE__);
  c_test_value_expect(concordia_data_record_get(data, "armor", "helm"), "{}", __LINE__);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "axe", "damage"), "12", __LINE__);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "axe", "weight"), "none", __LINE__);
  c_test_value_expect(concordia_data_record_get(data, "weapon", "bow"), "none", __LINE__);
  c_test_value_expect(concordia_data_record_get(data, "potion", "bow"), "none", __LINE__);
}

#define C_TEST_FIELD(op, record, field, value)                                                                                                       \
  "{\"op\":\"" op "\",\"type\":\"weapon\",\"record\":\"" record "\",\"field\":\"" field "\",\"value\":" value "}"
#define C_TEST_REMOVE(record, field) "{\"op\":\"remove\",\"type\":\"weapon\",\"record\":\"" record "\",\"field\":\"" field "\"}"
#define C_TEST_REMOVE_RECORD(record) "{\"op\":\"remove-record\",\"type\":\"weapon\",\"record\":\"" record "\"}"
#define C_TEST_SWORD(value)          C_TEST_ADD_RECORD("weapon", "sword", value)

/* Summary: each field operation, applied in plan order. */
static void c_test_field_operations(NexusDataArena *arena) {
  static const CTestMod mods[] = {
      {"a", "[" C_TEST_SWORD("{\"damage\":10,\"name\":\"Iron\",\"cost\":5}") "," C_TEST_ADD_RECORD("weapon", "stick", "{}") "]"},
      {"b", "[" C_TEST_FIELD("add", "sword", "damage", "5") "," C_TEST_FIELD("set", "sword", "name",
                                                                             "\"Steel\"") "," C_TEST_FIELD("set", "sword", "reach", "[1,2]") "]"},
      {"c", "[" C_TEST_FIELD("multiply", "sword", "damage", "3") "," C_TEST_REMOVE("sword", "cost") "," C_TEST_REMOVE_RECORD("stick") "]"}};

  const ConcordiaData *data = c_test_data_compute(arena, mods, 3U);

  C_TEST_REQUIRE(concordia_data_issues_get(data).count == 0U);
  c_test_value_expect(concordia_data_record_get(data, "weapon", "sword"), "{\"damage\":45,\"name\":\"Steel\",\"reach\":[1,2]}", __LINE__);
  c_test_value_expect(concordia_data_record_get(data, "weapon", "stick"), "none", __LINE__);
  C_TEST_REQUIRE(concordia_data_record_count(data, "weapon") == 1U);
}

/* Summary: two whole numbers stay exact; a fraction or an exponent gives a double, which stays one. */
static void c_test_numbers(NexusDataArena *arena) {
  static const CTestMod mods[] = {
      {"a", "[" C_TEST_SWORD("{\"exact\":9007199254740993,\"large\":3000000000,\"real\":1.5,\"whole\":2.5,\"exponent\":1e3}") "]"},
      {"b", "[" C_TEST_FIELD("add", "sword", "exact", "2") "," C_TEST_FIELD("multiply", "sword", "large",
                                                                            "-3000000000") "," C_TEST_FIELD("add", "sword", "real", "1") "]"},
      {"c", "[" C_TEST_FIELD("multiply", "sword", "whole", "4") "," C_TEST_FIELD("add", "sword", "exponent", "1") "]"}};

  const ConcordiaData *data = c_test_data_compute(arena, mods, 3U);

  C_TEST_REQUIRE(concordia_data_issues_get(data).count == 0U);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "exact"), "9007199254740995", __LINE__);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "large"), "-9000000000000000000", __LINE__);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "real"), "2.5", __LINE__);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "whole"), "10.0", __LINE__);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "exponent"), "1001.0", __LINE__);
}

/* One step as the tests expect it. */
typedef struct CTestStep {
  const char        *package;
  uint32             index;
  ConcordiaOperation operation;
  const char        *operand;
  const char        *result;
  boolean            is_superseded;
} CTestStep;

static void c_test_history_expect(const ConcordiaData *data, const char *record, const char *field, const CTestStep *expected, uint32 count,
                                  int line) {
  const ConcordiaStep *steps;
  uint32               step_count = 0U;
  uint32               i;

  steps = concordia_data_history_get(data, "weapon", record, field, &step_count);

  if (step_count != count) {
    c_test_failure_report(__FILE__, line, "another number of steps");

    return;
  }

  for (i = 0U; i < count; i++) {
    if (!nexus_strings_string_equals(steps[i].package, expected[i].package) || steps[i].patch_file != NULL || steps[i].index != expected[i].index ||
        steps[i].operation != expected[i].operation || steps[i].is_superseded != expected[i].is_superseded) {
      c_test_failure_report(__FILE__, line, expected[i].package);
    }

    c_test_value_expect(steps[i].operand, expected[i].operand, line);
    c_test_value_expect(steps[i].result, expected[i].result, line);
  }
}

/* Summary: every step on a field is kept, and those a later one discards are marked. */
static void c_test_history(NexusDataArena *arena) {
  static const CTestMod mods[] = {
      {"a", "[" C_TEST_SWORD("{\"damage\":10}") "]"},
      {"b", "[" C_TEST_FIELD("add", "sword", "damage", "5") "]"},
      {"c", "[" C_TEST_FIELD("set", "sword", "damage", "20") "," C_TEST_FIELD("multiply", "sword", "damage", "2") "]"},
      {"d", "[" C_TEST_REMOVE_RECORD("sword") "," C_TEST_SWORD("{\"damage\":1}") "," C_TEST_REMOVE("sword", "damage") "]"}};
  static const CTestStep before_removal[] = {{"a", 0U, COP_ADD_RECORD, "10", "10", TRUE},
                                             {"b", 0U, COP_ADD, "5", "15", TRUE},
                                             {"c", 0U, COP_SET, "20", "20", FALSE},
                                             {"c", 1U, COP_MULTIPLY, "2", "40", FALSE}};
  static const CTestStep all[]            = {{"a", 0U, COP_ADD_RECORD, "10", "10", TRUE},
                                             {"b", 0U, COP_ADD, "5", "15", TRUE},
                                             {"c", 0U, COP_SET, "20", "20", TRUE},
                                             {"c", 1U, COP_MULTIPLY, "2", "40", TRUE},
                                             {"d", 0U, COP_REMOVE_RECORD, "none", "none", TRUE},
                                             {"d", 1U, COP_ADD_RECORD, "1", "1", TRUE},
                                             {"d", 2U, COP_REMOVE, "none", "none", FALSE}};

  const ConcordiaData *data  = c_test_data_compute(arena, mods, 3U);
  uint32               count = 1U;

  c_test_history_expect(data, "sword", "damage", before_removal, 4U, __LINE__);
  C_TEST_REQUIRE(concordia_data_history_get(data, "weapon", "sword", "weight", &count) == NULL && count == 0U);
  C_TEST_REQUIRE(concordia_data_history_get(data, "potion", "sword", "damage", &count) == NULL && count == 0U);

  data = c_test_data_compute(arena, mods, 4U);
  c_test_history_expect(data, "sword", "damage", all, 7U, __LINE__);
}

/* Summary: a set that discards another package's set warns with both names. */
static void c_test_set_twice(NexusDataArena *arena) {
  static const CTestMod mods[] = {{"a", "[" C_TEST_SWORD("{\"damage\":10}") "," C_TEST_FIELD("set", "sword", "damage", "11") "," C_TEST_FIELD(
                                            "set", "sword", "damage", "12") "]"},
                                  {"b", "[" C_TEST_FIELD("add", "sword", "damage", "1") "," C_TEST_FIELD("set", "sword", "damage", "20") "]"},
                                  {"c", "[" C_TEST_FIELD("set", "sword", "damage", "30") "]"},
                                  /* What a removal discarded is not set twice. */
                                  {"d", "[" C_TEST_REMOVE("sword", "damage") "," C_TEST_FIELD("set", "sword", "damage", "40") "]"}};

  const ConcordiaData *data   = c_test_data_compute(arena, mods, 4U);
  ConcordiaIssues      issues = concordia_data_issues_get(data);
  uint32               i;

  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "damage"), "40", __LINE__);
  C_TEST_REQUIRE(issues.count == 2U);

  if (issues.count != 2U) {
    return;
  }

  for (i = 0U; i < 2U; i++) {
    C_TEST_REQUIRE(issues.items[i].kind == CIK_FIELD_SET_TWICE && issues.items[i].is_warning && !issues.items[i].is_overridden);
    C_TEST_REQUIRE(nexus_strings_string_equals(issues.items[i].detail, "weapon/sword/damage"));
  }

  C_TEST_REQUIRE(nexus_strings_string_equals(issues.items[0].package, "b") && nexus_strings_string_equals(issues.items[0].other, "a"));
  C_TEST_REQUIRE(nexus_strings_string_equals(issues.items[1].package, "c") && nexus_strings_string_equals(issues.items[1].other, "b"));
}

/* One operation that does not apply, and what its issue says. */
typedef struct CTestInvalid {
  const char *operation;
  const char *fault;
  int         line;
} CTestInvalid;

/* Summary: an invalid operation is reported and skipped, and the operations around it apply. */
static void c_test_invalid_operations(NexusDataArena *arena) {
  static const char         base[]  = "[" C_TEST_SWORD("{\"damage\":10,\"name\":\"Iron\",\"large\":9223372036854775807,\"huge\":1e308}") "]";
  static const CTestInvalid cases[] = {
      {"1", "not an object", __LINE__},
      {"{\"op\":\"set\",\"colour\":1}", "unknown member \"colour\"", __LINE__},
      {"{}", "\"op\" is not an operation", __LINE__},
      {"{\"op\":\"divide\",\"type\":\"weapon\",\"record\":\"sword\"}", "\"op\" is not an operation", __LINE__},
      {"{\"op\":\"remove-record\",\"record\":\"sword\"}", "name as \"type\"", __LINE__},
      {"{\"op\":\"remove-record\",\"type\":\"weapon\",\"record\":\"\"}", "name as \"record\"", __LINE__},
      {"{\"op\":\"remove-record\",\"type\":\"weapon\",\"record\":\"sword\",\"value\":1}", "takes no \"value\"", __LINE__},
      {"{\"op\":\"add-record\",\"type\":\"weapon\",\"record\":\"bow\"}", "needs a \"value\"", __LINE__},
      {"{\"op\":\"set\",\"type\":\"weapon\",\"record\":\"sword\",\"value\":1}", "needs a \"field\"", __LINE__},
      {C_TEST_FIELD("set", "sword", "", "1"), "name as \"field\"", __LINE__},
      {C_TEST_ADD_RECORD("weapon", "bow", "3"), "not an object", __LINE__},
      {C_TEST_SWORD("{}"), "there is such a record already", __LINE__},
      {C_TEST_REMOVE_RECORD("bow"), "there is no such record", __LINE__},
      {C_TEST_FIELD("set", "bow", "damage", "1"), "there is no such record", __LINE__},
      {C_TEST_REMOVE("sword", "weight"), "there is no such field", __LINE__},
      {C_TEST_FIELD("add", "sword", "weight", "1"), "there is no such field", __LINE__},
      {C_TEST_FIELD("add", "sword", "name", "1"), "not a number", __LINE__},
      {C_TEST_FIELD("multiply", "sword", "damage", "\"2\""), "not a number", __LINE__},
      {C_TEST_FIELD("add", "sword", "large", "1"), "does not fit", __LINE__},
      {C_TEST_FIELD("multiply", "sword", "large", "2"), "does not fit", __LINE__},
      {C_TEST_FIELD("multiply", "sword", "huge", "10.0"), "does not fit", __LINE__}};

  CTestMod             mods[2];
  const ConcordiaData *data;
  ConcordiaIssues      issues;
  uint32               count = 0U;
  char                 patches[512];
  uint32               i;

  mods[0].identifier = "a";
  mods[0].patches    = base;
  mods[1].identifier = "b";
  mods[1].patches    = patches;

  for (i = 0U; i < NEXUS_SIZEOF(cases) / NEXUS_SIZEOF(cases[0]); i++) {
    (void)nexus_strings_string_format_with_truncation(patches, NEXUS_SIZEOF(patches), "[%s," C_TEST_FIELD("set", "sword", "after", "true") "]",
                                                      cases[i].operation);
    data   = c_test_data_compute(arena, mods, 2U);
    issues = concordia_data_issues_get(data);

    if (issues.count != 1U || issues.items[0].kind != CIK_INVALID_PATCH || !issues.items[0].is_warning ||
        !nexus_strings_string_equals(issues.items[0].package, "b") || !nexus_strings_string_starts_with(issues.items[0].detail, "operation 0: ") ||
        nexus_strings_string_find(issues.items[0].detail, cases[i].fault) == NULL) {
      c_test_failure_report(__FILE__, cases[i].line, issues.count == 1U ? issues.items[0].detail : "not one issue");
    }

    c_test_value_expect(concordia_data_record_get(data, "weapon", "sword"),
                        "{\"damage\":10,\"name\":\"Iron\",\"large\":9223372036854775807,\"huge\":1e308,\"after\":true}", cases[i].line);
    C_TEST_REQUIRE(concordia_data_record_count(data, "weapon") == 1U);
    (void)concordia_data_history_get(data, "weapon", "sword", "damage", &count);
    C_TEST_REQUIRE(count == 1U);
  }
}

/* Summary: a patch file that is not an array of operations is one issue, and the other packages patch. */
static void c_test_invalid_files(NexusDataArena *arena) {
  static const CTestMod mods[] = {{"a", "{"}, {"b", "{}"}, {"c", "[" C_TEST_SWORD("{}") "]"}, {"d", NULL}};

  const ConcordiaData *data   = c_test_data_compute(arena, mods, 4U);
  ConcordiaIssues      issues = concordia_data_issues_get(data);

  C_TEST_REQUIRE(concordia_data_record_count(data, "weapon") == 1U);
  C_TEST_REQUIRE(issues.count == 2U);

  if (issues.count != 2U) {
    return;
  }

  C_TEST_REQUIRE(issues.items[0].kind == CIK_INVALID_PATCH && nexus_strings_string_equals(issues.items[0].package, "a"));
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[0].detail, "not valid JSON") != NULL);
  C_TEST_REQUIRE(issues.items[1].kind == CIK_INVALID_PATCH && nexus_strings_string_equals(issues.items[1].package, "b"));
  C_TEST_REQUIRE(nexus_strings_string_find(issues.items[1].detail, "not an array") != NULL);
}

/* Summary: a number or other value parsed from text. */
static const NexusJson *c_test_json(NexusDataArena *arena, const char *text) {
  const NexusJson *value = NULL;

  NEXUS_PROGRAM_CHECK(nexus_json_parse(arena, text, nexus_strings_string_length_get(text), &value));

  return value;
}

static void c_test_file_expect(const NexusPath *path, const char *expected, int line) {
  char *text = NULL;

  NEXUS_PROGRAM_CHECK(nexus_filesystem_text_read_allocated(path, &text, NULL));

  if (!nexus_strings_string_equals(text, expected)) {
    c_test_failure_report(__FILE__, line, text);
  }

  nexus_memory_deallocate(text);
}

/* Summary: an appended operation is in the file, applies after a reload and names the file in its history. */
static void c_test_append(const NexusPath *root, NexusDataArena *arena) {
  ConcordiaProfile     profile = {NULL, NULL, 0U, NULL, 0U};
  ConcordiaCatalog    *catalog;
  const ConcordiaData *data;
  const ConcordiaStep *steps;
  uint32               count     = 0U;
  NexusPath            local     = c_test_path(root, "local");
  NexusPath            directory = c_test_path(&local, "mine");
  NexusPath            file      = c_test_path(&directory, "patches/local.json");

  NEXUS_PROGRAM_CHECK(concordia_package_local_create(&directory, "mine"));
  catalog = concordia_catalog_create(arena);
  NEXUS_PROGRAM_CHECK(concordia_catalog_memory_add(catalog, "{\"concordia\":1,\"id\":\"base\",\"name\":\"B\",\"version\":\"1.0.0\"}",
                                                   "[" C_TEST_SWORD("{\"damage\":10}") "]"));
  NEXUS_PROGRAM_CHECK(concordia_catalog_local_add(catalog, &local));
  concordia_profile_enable(arena, &profile, "base", NULL);
  concordia_profile_enable(arena, &profile, "mine", NULL);

  NEXUS_PROGRAM_CHECK(concordia_patch_append(&file, COP_MULTIPLY, "weapon", "sword", "damage", c_test_json(arena, "1.5")));
  c_test_file_expect(&file, "[{\"op\":\"multiply\",\"type\":\"weapon\",\"record\":\"sword\",\"field\":\"damage\",\"value\":1.5}]", __LINE__);
  NEXUS_PROGRAM_CHECK(concordia_patch_append(&file, COP_ADD_RECORD, "weapon", "axe", NULL, c_test_json(arena, "{\"damage\":7,\"rust\":1}")));
  NEXUS_PROGRAM_CHECK(concordia_patch_append(&file, COP_SET, "weapon", "axe", "name", c_test_json(arena, "\"Old\"")));
  NEXUS_PROGRAM_CHECK(concordia_patch_append(&file, COP_ADD, "weapon", "axe", "damage", c_test_json(arena, "1")));
  NEXUS_PROGRAM_CHECK(concordia_patch_append(&file, COP_REMOVE, "weapon", "axe", "rust", NULL));
  NEXUS_PROGRAM_CHECK(concordia_patch_append(&file, COP_ADD_RECORD, "weapon", "stick", NULL, c_test_json(arena, "{}")));
  NEXUS_PROGRAM_CHECK(concordia_patch_append(&file, COP_REMOVE_RECORD, "weapon", "stick", NULL, NULL));

  /* Nothing changes until the package is read again. */
  data = concordia_data_compute(arena, catalog, concordia_plan_compute(arena, catalog, &profile), NULL);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "damage"), "10", __LINE__);

  NEXUS_PROGRAM_CHECK(concordia_catalog_package_reload(catalog, "mine"));
  data = concordia_data_compute(arena, catalog, concordia_plan_compute(arena, catalog, &profile), NULL);
  C_TEST_REQUIRE(concordia_data_issues_get(data).count == 0U);
  C_TEST_REQUIRE(concordia_data_record_count(data, "weapon") == 2U);
  c_test_value_expect(concordia_data_field_get(data, "weapon", "sword", "damage"), "15.0", __LINE__);
  c_test_value_expect(concordia_data_record_get(data, "weapon", "axe"), "{\"damage\":8,\"name\":\"Old\"}", __LINE__);

  steps = concordia_data_history_get(data, "weapon", "sword", "damage", &count);
  C_TEST_REQUIRE(count == 2U && nexus_strings_string_equals(steps[1].package, "mine") && steps[1].index == 0U &&
                 nexus_strings_string_equals(steps[1].patch_file, "patches/local.json"));
}

/* Summary: what would not be a patch operation is refused, and the file is left as it was. */
static void c_test_append_refused(const NexusPath *root, NexusDataArena *arena) {
  NexusPath file    = c_test_path(root, "refused.json");
  NexusPath missing = c_test_path(root, "none.json");

  c_test_file_write(root, "refused.json", "[]");
  C_TEST_REQUIRE(concordia_patch_append(&file, COP_ADD, "weapon", "sword", "damage", c_test_json(arena, "\"1\""))->code ==
                 GLOBAL_CONCORDIA_LIBRARY_REFUSED_PATCH);
  C_TEST_REQUIRE(concordia_patch_append(&file, COP_ADD_RECORD, "weapon", "sword", NULL, c_test_json(arena, "1"))->code ==
                 GLOBAL_CONCORDIA_LIBRARY_REFUSED_PATCH);
  C_TEST_REQUIRE(concordia_patch_append(&file, COP_SET, "", "sword", "damage", c_test_json(arena, "1"))->code == GLOBAL_CONCORDIA_LIBRARY_REFUSED_PATCH);
  c_test_file_expect(&file, "[]", __LINE__);

  c_test_file_write(root, "refused.json", "{}");
  C_TEST_REQUIRE(concordia_patch_append(&file, COP_REMOVE_RECORD, "weapon", "sword", NULL, NULL)->code == GLOBAL_CONCORDIA_LIBRARY_REFUSED_PATCH);
  c_test_file_expect(&file, "{}", __LINE__);
  C_TEST_REQUIRE(concordia_patch_append(&missing, COP_REMOVE_RECORD, "weapon", "sword", NULL, NULL)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
}

/*
Summary: a patch file of a package that is sealed, signed or listing its files,
  is refused and left as it was, at any depth below the package.
*/
static void c_test_append_sealed(const NexusPath *root) {
  NexusPath package = c_test_path(root, "sealed");
  NexusPath nested  = c_test_path(&package, "patches/more/deep.json");
  NexusPath listed  = c_test_path(root, "listed/p.json");

  c_test_file_write(&package, "patches/more/deep.json", "[]");
  c_test_manifest_write(&package, "sealed", "N", "1.0.0", "\"patches\":[\"patches/more/deep.json\"]");
  NEXUS_PROGRAM_CHECK(concordia_package_seal(NULL, &package, c_test_seed));
  C_TEST_REQUIRE(concordia_patch_append(&nested, COP_REMOVE_RECORD, "weapon", "sword", NULL, NULL)->code ==
                 GLOBAL_CONCORDIA_LIBRARY_SEALED_PACKAGE);
  c_test_file_expect(&nested, "[]", __LINE__);

  c_test_file_write(root, "listed/p.json", "[]");
  c_test_file_write(root, "listed/concordia.json", "{\"files\":{}}");
  C_TEST_REQUIRE(concordia_patch_append(&listed, COP_REMOVE_RECORD, "weapon", "sword", NULL, NULL)->code ==
                 GLOBAL_CONCORDIA_LIBRARY_SEALED_PACKAGE);
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_temporary_create("concordia", &root));

  c_test_add_record(&arena);
  c_test_field_operations(&arena);
  c_test_numbers(&arena);
  c_test_history(&arena);
  c_test_set_twice(&arena);
  c_test_invalid_operations(&arena);
  c_test_invalid_files(&arena);
  c_test_append(&root, &arena);
  c_test_append_refused(&root, &arena);
  c_test_append_sealed(&root);

  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_delete(&root, TRUE));
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
