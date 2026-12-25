#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

/* Summary: TRUE when reference index names identifier at version; version may be NULL. */
static boolean c_test_reference_is(const ConcordiaProfile *profile, uint32 index, const char *identifier, const char *version) {
  const ConcordiaReference *reference;

  if (index >= profile->enabled_count) {
    return FALSE;
  }

  reference = &profile->enabled[index];

  if (!nexus_strings_string_equals(reference->identifier, identifier)) {
    return FALSE;
  }

  if (version == NULL) {
    return reference->version == NULL;
  }

  return reference->version != NULL && nexus_strings_string_equals(reference->version, version);
}

/* Summary: a zeroed profile is edited; the edits copy what they are given and leave an older copy as it was. */
static void c_test_enabled(NexusDataArena *arena) {
  ConcordiaProfile profile;
  ConcordiaProfile before;
  char             name[8] = "alice";

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));
  concordia_profile_disable(arena, &profile, "alice");
  C_TEST_REQUIRE(profile.enabled_count == 0U);

  concordia_profile_enable(arena, &profile, name, NULL);
  name[0] = 'x';
  concordia_profile_enable(arena, &profile, "bob", "1.0.0");
  C_TEST_REQUIRE(profile.enabled_count == 2U);
  C_TEST_REQUIRE(c_test_reference_is(&profile, 0U, "alice", NULL));
  C_TEST_REQUIRE(c_test_reference_is(&profile, 1U, "bob", "1.0.0"));

  before = profile;
  concordia_profile_enable(arena, &profile, "alice", "2.0.0");
  C_TEST_REQUIRE(profile.enabled_count == 2U);
  C_TEST_REQUIRE(c_test_reference_is(&profile, 0U, "alice", "2.0.0"));
  C_TEST_REQUIRE(c_test_reference_is(&before, 0U, "alice", NULL));

  concordia_profile_disable(arena, &profile, "alice");
  C_TEST_REQUIRE(profile.enabled_count == 1U);
  C_TEST_REQUIRE(c_test_reference_is(&profile, 0U, "bob", "1.0.0"));
  C_TEST_REQUIRE(before.enabled_count == 2U);
  C_TEST_REQUIRE(c_test_reference_is(&before, 0U, "alice", NULL));
}

/* Summary: an override is there once, and removing takes the one that is equal in kind, subject and other. */
static void c_test_overrides(NexusDataArena *arena) {
  ConcordiaProfile  profile;
  ConcordiaOverride after  = {COK_ORDER_AFTER, "a", "b"};
  ConcordiaOverride ignore = {COK_IGNORE_RESOLVER, "a", NULL};
  ConcordiaOverride other  = {COK_ORDER_AFTER, "a", "c"};

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));
  concordia_profile_override_remove(arena, &profile, &after);
  C_TEST_REQUIRE(profile.override_count == 0U);

  concordia_profile_override_add(arena, &profile, &after);
  concordia_profile_override_add(arena, &profile, &ignore);
  concordia_profile_override_add(arena, &profile, &after);
  concordia_profile_override_add(arena, &profile, &ignore);
  concordia_profile_override_add(arena, &profile, &other);
  C_TEST_REQUIRE(profile.override_count == 3U);

  concordia_profile_override_remove(arena, &profile, &after);
  C_TEST_REQUIRE(profile.override_count == 2U);

  if (profile.override_count != 2U) {
    return;
  }

  C_TEST_REQUIRE(profile.overrides[0].kind == COK_IGNORE_RESOLVER && profile.overrides[0].other == NULL);
  C_TEST_REQUIRE(nexus_strings_string_equals(profile.overrides[1].other, "c"));

  concordia_profile_override_remove(arena, &profile, &ignore);
  C_TEST_REQUIRE(profile.override_count == 1U);
}

static boolean c_test_text_is(const char *text, const char *expected) {
  if (text == NULL || expected == NULL) {
    return text == expected;
  }

  return nexus_strings_string_equals(text, expected);
}

/* Summary: what is written reads back the same, also for an empty profile. */
static void c_test_round_trip(const NexusPath *root, NexusDataArena *arena) {
  static const ConcordiaReference enabled[]   = {{"b", "1.0.0"}, {"a", NULL}, {"quote\"d", ""}};
  static const ConcordiaOverride  overrides[] = {{COK_IGNORE_INCOMPATIBILITY, "x", NULL}, {COK_IGNORE_INCOMPATIBILITY, "y", "^1.0.0"},
                                                 {COK_IGNORE_VERSION, "a", "b"},          {COK_IGNORE_RESOLVER, "r", NULL},
                                                 {COK_CHOOSE_PROVIDER, "ui", "p"},        {COK_ORDER_AFTER, "a", "b"}};
  static const ConcordiaProfile   given       = {"Mine", enabled, 3U, overrides, 6U};
  ConcordiaProfile                read;
  NexusPath                       path  = c_test_path(root, "profile.json");
  boolean                         found = FALSE;
  uint32                          i;

  NEXUS_PROGRAM_CHECK(concordia_profile_write(&path, &given));
  NEXUS_PROGRAM_CHECK(concordia_profile_read(arena, &path, &read, &found));
  C_TEST_REQUIRE(found);
  C_TEST_REQUIRE(c_test_text_is(read.name, "Mine"));
  C_TEST_REQUIRE(read.enabled_count == 3U && read.override_count == 6U);

  if (read.enabled_count != 3U || read.override_count != 6U) {
    return;
  }

  for (i = 0U; i < 3U; i++) {
    C_TEST_REQUIRE(c_test_reference_is(&read, i, enabled[i].identifier, enabled[i].version));
  }

  for (i = 0U; i < 6U; i++) {
    C_TEST_REQUIRE(read.overrides[i].kind == overrides[i].kind);
    C_TEST_REQUIRE(c_test_text_is(read.overrides[i].subject, overrides[i].subject));
    C_TEST_REQUIRE(c_test_text_is(read.overrides[i].other, overrides[i].other));
  }

  {
    ConcordiaProfile empty;

    nexus_memory_bytes_clear(&empty, NEXUS_SIZEOF(empty));
    NEXUS_PROGRAM_CHECK(concordia_profile_write(&path, &empty));
    NEXUS_PROGRAM_CHECK(concordia_profile_read(arena, &path, &read, &found));
    C_TEST_REQUIRE(found && read.name == NULL && read.enabled_count == 0U && read.override_count == 0U);
  }
}

/* Summary: a missing file is an empty profile and no error. */
static void c_test_absent(const NexusPath *root, NexusDataArena *arena) {
  ConcordiaProfile read;
  NexusPath        path  = c_test_path(root, "nothing.json");
  boolean          found = TRUE;

  read.enabled_count = 7U;
  NEXUS_PROGRAM_CHECK(concordia_profile_read(arena, &path, &read, &found));
  C_TEST_REQUIRE(!found && read.name == NULL && read.enabled_count == 0U && read.override_count == 0U);
}

#define C_TEST_OPENING "{\"concordia\":1,"

/* Summary: a malformed profile, an unknown format number or member and an unreadable path are errors. */
static void c_test_malformed(const NexusPath *root, NexusDataArena *arena) {
  static const char *const texts[] = {"",
                                      "[]",
                                      "{}",
                                      "{\"concordia\":2}",
                                      C_TEST_OPENING "\"colour\":1}",
                                      C_TEST_OPENING "\"name\":1}",
                                      C_TEST_OPENING "\"enabled\":{}}",
                                      C_TEST_OPENING "\"enabled\":[1]}",
                                      C_TEST_OPENING "\"enabled\":[{}]}",
                                      C_TEST_OPENING "\"enabled\":[{\"id\":\"a\",\"colour\":1}]}",
                                      C_TEST_OPENING "\"enabled\":[{\"id\":\"a\",\"version\":1}]}",
                                      C_TEST_OPENING "\"enabled\":[{\"id\":\"a\"},{\"id\":\"b\"},{\"id\":\"a\",\"version\":\"1.0.0\"}]}",
                                      C_TEST_OPENING "\"overrides\":[{\"subject\":\"a\"}]}",
                                      C_TEST_OPENING "\"overrides\":[{\"kind\":\"ignore-resolver\"}]}",
                                      C_TEST_OPENING "\"overrides\":[{\"kind\":\"ignore-trust\",\"subject\":\"a\"}]}",
                                      C_TEST_OPENING "\"overrides\":[{\"kind\":\"ignore-version\",\"subject\":\"a\"}]}",
                                      C_TEST_OPENING "\"overrides\":[{\"kind\":\"choose-provider\",\"subject\":\"a\"}]}",
                                      C_TEST_OPENING "\"overrides\":[{\"kind\":\"order-after\",\"subject\":\"a\"}]}"};
  ConcordiaProfile         read;
  NexusPath                path = c_test_path(root, "bad.json");
  NexusError              *error;
  boolean                  found;
  uint32                   i;

  for (i = 0U; i < (uint32)(NEXUS_SIZEOF(texts) / NEXUS_SIZEOF(texts[0])); i++) {
    c_test_file_write(root, "bad.json", texts[i]);
    error = concordia_profile_read(arena, &path, &read, &found);

    if (error->code != GLOBAL_CONCORDIA_LIBRARY_REFUSED_PROFILE) {
      c_test_failure_report(__FILE__, __LINE__, texts[i]);
    }
  }

  error = concordia_profile_read(arena, root, &read, &found);
  C_TEST_REQUIRE(error->code != GLOBAL_NEXUS_ERROR_SUCCESS);
}

int main(void) {
  NexusDataArena arena;
  NexusPath      root;

  nexus_data_arena_initialize(&arena);
  c_test_enabled(&arena);
  c_test_overrides(&arena);
  NEXUS_PROGRAM_CHECK(nexus_filesystem_directory_temporary_create("concordia-profile", &root));
  c_test_round_trip(&root, &arena);
  c_test_absent(&root, &arena);
  c_test_malformed(&root, &arena);
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
