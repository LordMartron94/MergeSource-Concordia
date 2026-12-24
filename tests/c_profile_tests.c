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

int main(void) {
  NexusDataArena arena;

  nexus_data_arena_initialize(&arena);
  c_test_enabled(&arena);
  c_test_overrides(&arena);
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
