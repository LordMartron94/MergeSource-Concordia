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
    c_test_succeed(concordia_catalog_memory_add(catalog, manifest, mods[i].patches));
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
    c_test_succeed(nexus_json_writer_finish(&writer));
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
#define C_TEST_REMOVE(record, field)  "{\"op\":\"remove\",\"type\":\"weapon\",\"record\":\"" record "\",\"field\":\"" field "\"}"
#define C_TEST_REMOVE_RECORD(record)  "{\"op\":\"remove-record\",\"type\":\"weapon\",\"record\":\"" record "\"}"
#define C_TEST_SWORD(value)           C_TEST_ADD_RECORD("weapon", "sword", value)

/* Summary: each field operation, applied in plan order. */
static void c_test_field_operations(NexusDataArena *arena) {
  static const CTestMod mods[] = {
      {"a", "[" C_TEST_SWORD("{\"damage\":10,\"name\":\"Iron\",\"cost\":5}") "," C_TEST_ADD_RECORD("weapon", "stick", "{}") "]"},
      {"b", "[" C_TEST_FIELD("add", "sword", "damage", "5") "," C_TEST_FIELD("set", "sword", "name", "\"Steel\"") ","
                C_TEST_FIELD("set", "sword", "reach", "[1,2]") "]"},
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
      {"a", "[" C_TEST_SWORD("{\"exact\":9007199254740993,\"large\":3000000000,\"real\":1.5,\"whole\":2.5,\"exponent\":1e3}") ","
                C_TEST_FIELD("add", "sword", "exact", "2") "," C_TEST_FIELD("multiply", "sword", "large", "-3000000000") ","
                C_TEST_FIELD("add", "sword", "real", "1") "," C_TEST_FIELD("multiply", "sword", "whole", "4") ","
                C_TEST_FIELD("add", "sword", "exponent", "1") "]"}};

  const ConcordiaData *data = c_test_data_compute(arena, mods, 1U);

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
  static const CTestMod mods[] = {
      {"a", "[" C_TEST_SWORD("{\"damage\":10}") "," C_TEST_FIELD("set", "sword", "damage", "11") "," C_TEST_FIELD("set", "sword", "damage", "12") "]"},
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

int main(void) {
  NexusDataArena arena;

  nexus_data_arena_initialize(&arena);

  c_test_add_record(&arena);
  c_test_field_operations(&arena);
  c_test_numbers(&arena);
  c_test_history(&arena);
  c_test_set_twice(&arena);

  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
