#include <nexus.h>

#include "../concordia.h"

/*
The edits never write into an array the profile already has: they build a new
one, so that a copy of a ConcordiaProfile made before an edit stays as it was.
*/

/* Summary: a copy of text in the arena; NULL stays NULL. */
static const char *c_profile_text_copy(NexusDataArena *arena, const char *text) {
  if (text == NULL) {
    return NULL;
  }

  return nexus_data_arena_text_copy(arena, text, nexus_strings_string_length_get(text));
}

/* Summary: TRUE when both are NULL or both the same text. */
static boolean c_profile_text_equals(const char *left, const char *right) {
  if (left == NULL || right == NULL) {
    return left == right;
  }

  return nexus_strings_string_equals(left, right);
}

static boolean c_profile_override_equals(const ConcordiaOverride *left, const ConcordiaOverride *right) {
  return left->kind == right->kind && c_profile_text_equals(left->subject, right->subject) && c_profile_text_equals(left->other, right->other);
}

void concordia_profile_enable(NexusDataArena *arena, ConcordiaProfile *profile, const char *identifier, const char *version) {
  ConcordiaReference *enabled;
  uint32              count;
  uint32              at;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && identifier != NULL, "concordia_profile_enable: NULL argument");

  for (at = 0U; at < profile->enabled_count; at++) {
    if (nexus_strings_string_equals(profile->enabled[at].identifier, identifier)) {
      break;
    }
  }

  count   = at == profile->enabled_count ? profile->enabled_count + 1U : profile->enabled_count;
  enabled = (ConcordiaReference *)nexus_data_arena_allocate(arena, (uint_large)count * NEXUS_SIZEOF(*enabled));

  if (profile->enabled_count > 0U) {
    nexus_memory_bytes_copy(profile->enabled, enabled, (uint_large)profile->enabled_count * NEXUS_SIZEOF(*enabled));
  }

  enabled[at].identifier = c_profile_text_copy(arena, identifier);
  enabled[at].version    = c_profile_text_copy(arena, version);

  profile->enabled       = enabled;
  profile->enabled_count = count;
}

void concordia_profile_disable(NexusDataArena *arena, ConcordiaProfile *profile, const char *identifier) {
  ConcordiaReference *enabled;
  uint32              count = 0U;
  uint32              i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && identifier != NULL, "concordia_profile_disable: NULL argument");

  enabled = (ConcordiaReference *)nexus_data_arena_allocate(arena, (uint_large)profile->enabled_count * NEXUS_SIZEOF(*enabled));

  for (i = 0U; i < profile->enabled_count; i++) {
    if (!nexus_strings_string_equals(profile->enabled[i].identifier, identifier)) {
      enabled[count++] = profile->enabled[i];
    }
  }

  profile->enabled       = enabled;
  profile->enabled_count = count;
}

void concordia_profile_override_add(NexusDataArena *arena, ConcordiaProfile *profile, const ConcordiaOverride *override) {
  ConcordiaOverride *overrides;
  uint32             i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && override != NULL && override->subject != NULL,
                             "concordia_profile_override_add: NULL argument");

  for (i = 0U; i < profile->override_count; i++) {
    if (c_profile_override_equals(&profile->overrides[i], override)) {
      return;
    }
  }

  overrides = (ConcordiaOverride *)nexus_data_arena_allocate(arena, (uint_large)(profile->override_count + 1U) * NEXUS_SIZEOF(*overrides));

  if (profile->override_count > 0U) {
    nexus_memory_bytes_copy(profile->overrides, overrides, (uint_large)profile->override_count * NEXUS_SIZEOF(*overrides));
  }

  overrides[profile->override_count].kind    = override->kind;
  overrides[profile->override_count].subject = c_profile_text_copy(arena, override->subject);
  overrides[profile->override_count].other   = c_profile_text_copy(arena, override->other);

  profile->overrides = overrides;
  profile->override_count++;
}

void concordia_profile_override_remove(NexusDataArena *arena, ConcordiaProfile *profile, const ConcordiaOverride *override) {
  ConcordiaOverride *overrides;
  uint32             count = 0U;
  uint32             i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && override != NULL && override->subject != NULL,
                             "concordia_profile_override_remove: NULL argument");

  overrides = (ConcordiaOverride *)nexus_data_arena_allocate(arena, (uint_large)profile->override_count * NEXUS_SIZEOF(*overrides));

  for (i = 0U; i < profile->override_count; i++) {
    if (!c_profile_override_equals(&profile->overrides[i], override)) {
      overrides[count++] = profile->overrides[i];
    }
  }

  profile->overrides      = overrides;
  profile->override_count = count;
}
