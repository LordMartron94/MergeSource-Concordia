#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_PROFILE_MEMBER_ENABLED   "enabled"
#define C_PROFILE_MEMBER_OVERRIDES "overrides"
#define C_PROFILE_MEMBER_KIND      "kind"
#define C_PROFILE_MEMBER_SUBJECT   "subject"
#define C_PROFILE_MEMBER_OTHER     "other"

/* The override kinds as a profile file names them, in the order of ConcordiaOverrideKind. */
static const char *const c_profile_kinds[] = {"ignore-incompatibility", "ignore-version", "ignore-resolver", "choose-provider", "order-after"};

#define C_PROFILE_KIND_COUNT ((uint32)(NEXUS_SIZEOF(c_profile_kinds) / NEXUS_SIZEOF(c_profile_kinds[0])))

static const CMember c_profile_reference_members[] = {
    {C_MEMBER_ID, CMK_TEXT, TRUE, NULL}, {C_MEMBER_VERSION, CMK_TEXT, FALSE, NULL}, {NULL, CMK_TEXT, FALSE, NULL}};

static const CMember c_profile_override_members[] = {{C_PROFILE_MEMBER_KIND, CMK_TEXT, TRUE, NULL},
                                                     {C_PROFILE_MEMBER_SUBJECT, CMK_TEXT, TRUE, NULL},
                                                     {C_PROFILE_MEMBER_OTHER, CMK_TEXT, FALSE, NULL},
                                                     {NULL, CMK_TEXT, FALSE, NULL}};

static const CMember c_profile_members[] = {{C_MEMBER_FORMAT, CMK_FORMAT, TRUE, NULL},
                                            {C_MEMBER_NAME, CMK_TEXT, FALSE, NULL},
                                            {C_PROFILE_MEMBER_ENABLED, CMK_OBJECTS, FALSE, c_profile_reference_members},
                                            {C_PROFILE_MEMBER_OVERRIDES, CMK_OBJECTS, FALSE, c_profile_override_members},
                                            {NULL, CMK_TEXT, FALSE, NULL}};

/* Summary: TRUE for the kinds that mean nothing without "other". */
static boolean c_profile_other_is_needed(ConcordiaOverrideKind kind) {
  return kind == COK_IGNORE_VERSION || kind == COK_CHOOSE_PROVIDER || kind == COK_ORDER_AFTER;
}

/*
The edits never write into an array the profile already has: they build a new
one, so that a copy of a ConcordiaProfile made before an edit stays as it was.
*/

static boolean c_profile_override_equals(const ConcordiaOverride *left, const ConcordiaOverride *right) {
  return left->kind == right->kind && nexus_strings_string_equals_nullable(left->subject, right->subject) &&
         nexus_strings_string_equals_nullable(left->other, right->other);
}

boolean c_profile_override_check(const ConcordiaProfile *profile, ConcordiaOverrideKind kind, const char *subject, const char *other) {
  uint32 i;

  for (i = 0U; i < profile->override_count; i++) {
    const ConcordiaOverride *override = &profile->overrides[i];

    if (override->kind == kind && nexus_strings_string_equals(override->subject, subject) &&
        (other == NULL || (override->other != NULL && nexus_strings_string_equals(override->other, other)))) {
      return TRUE;
    }
  }

  return FALSE;
}

/* Summary: the profile's references as a list to edit; the profile's own array stays as it was. */
static NexusDataList *c_profile_enabled_copy(NexusDataArena *arena, const ConcordiaProfile *profile) {
  NexusDataList *enabled = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaReference), (uint_large)profile->enabled_count + 1U);
  uint32         i;

  for (i = 0U; i < profile->enabled_count; i++) {
    (void)nexus_data_list_append(enabled, &profile->enabled[i]);
  }

  return enabled;
}

static void c_profile_enabled_set(ConcordiaProfile *profile, const NexusDataList *enabled) {
  profile->enabled       = (const ConcordiaReference *)nexus_data_list_data_get_const(enabled);
  profile->enabled_count = (uint32)nexus_data_list_length_get(enabled);
}

static void c_profile_overrides_set(ConcordiaProfile *profile, const NexusDataList *overrides) {
  profile->overrides      = (const ConcordiaOverride *)nexus_data_list_data_get_const(overrides);
  profile->override_count = (uint32)nexus_data_list_length_get(overrides);
}

void concordia_profile_enable(NexusDataArena *arena, ConcordiaProfile *profile, const char *identifier, const char *version) {
  NexusDataList     *enabled;
  ConcordiaReference reference;
  uint32             at;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && identifier != NULL, "concordia_profile_enable: NULL argument");

  for (at = 0U; at < profile->enabled_count; at++) {
    if (nexus_strings_string_equals(profile->enabled[at].identifier, identifier)) {
      break;
    }
  }

  reference.identifier = nexus_data_arena_string_copy(arena, identifier);
  reference.version    = nexus_data_arena_string_copy(arena, version);
  enabled              = c_profile_enabled_copy(arena, profile);

  if (at < profile->enabled_count) {
    *(ConcordiaReference *)nexus_data_list_at(enabled, at) = reference;
  } else {
    (void)nexus_data_list_append(enabled, &reference);
  }

  c_profile_enabled_set(profile, enabled);
}

void concordia_profile_disable(NexusDataArena *arena, ConcordiaProfile *profile, const char *identifier) {
  NexusDataList *enabled;
  uint_large     i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && identifier != NULL, "concordia_profile_disable: NULL argument");

  enabled = c_profile_enabled_copy(arena, profile);

  /* From the last, so that a removal moves none that is still to be looked at. */
  for (i = nexus_data_list_length_get(enabled); i > 0U; i--) {
    if (nexus_strings_string_equals(((const ConcordiaReference *)nexus_data_list_at_const(enabled, i - 1U))->identifier, identifier)) {
      nexus_data_list_remove(enabled, i - 1U, NULL);
    }
  }

  c_profile_enabled_set(profile, enabled);
}

void concordia_profile_override_add(NexusDataArena *arena, ConcordiaProfile *profile, const ConcordiaOverride *override) {
  NexusDataList    *overrides;
  ConcordiaOverride added;
  uint32            i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && override != NULL && override->subject != NULL,
                             "concordia_profile_override_add: NULL argument");

  for (i = 0U; i < profile->override_count; i++) {
    if (c_profile_override_equals(&profile->overrides[i], override)) {
      return;
    }
  }

  overrides = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaOverride), (uint_large)profile->override_count + 1U);

  for (i = 0U; i < profile->override_count; i++) {
    (void)nexus_data_list_append(overrides, &profile->overrides[i]);
  }

  added.kind    = override->kind;
  added.subject = nexus_data_arena_string_copy(arena, override->subject);
  added.other   = nexus_data_arena_string_copy(arena, override->other);
  (void)nexus_data_list_append(overrides, &added);
  c_profile_overrides_set(profile, overrides);
}

void concordia_profile_override_remove(NexusDataArena *arena, ConcordiaProfile *profile, const ConcordiaOverride *override) {
  NexusDataList *overrides;
  uint32         i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && profile != NULL && override != NULL && override->subject != NULL,
                             "concordia_profile_override_remove: NULL argument");

  overrides = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaOverride), profile->override_count);

  for (i = 0U; i < profile->override_count; i++) {
    if (!c_profile_override_equals(&profile->overrides[i], override)) {
      (void)nexus_data_list_append(overrides, &profile->overrides[i]);
    }
  }

  c_profile_overrides_set(profile, overrides);
}

/* Summary: fills a zeroed profile from a checked tree; NULL, or what is wrong. */
static const char *c_profile_take(NexusDataArena *arena, const NexusJson *tree, ConcordiaProfile *profile) {
  const NexusJson *enabled   = nexus_json_member_get(tree, C_PROFILE_MEMBER_ENABLED);
  const NexusJson *overrides = nexus_json_member_get(tree, C_PROFILE_MEMBER_OVERRIDES);
  NexusDataList   *references;
  NexusDataList   *taken;
  const char      *kind;
  uint32           count;
  uint32           number;
  uint32           at;
  uint32           i;

  count      = enabled == NULL ? 0U : enabled->count;
  references = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaReference), count);

  for (i = 0U; i < count; i++) {
    ConcordiaReference reference;

    reference.identifier = nexus_json_member_text_get(enabled->items[i], C_MEMBER_ID);
    reference.version    = nexus_json_member_text_get(enabled->items[i], C_MEMBER_VERSION);

    for (at = 0U; at < i; at++) {
      if (nexus_strings_string_equals(((const ConcordiaReference *)nexus_data_list_at_const(references, at))->identifier, reference.identifier)) {
        return nexus_data_arena_string_format(arena, "\"enabled\" names \"%s\" twice", reference.identifier);
      }
    }

    (void)nexus_data_list_append(references, &reference);
  }

  profile->name = nexus_json_member_text_get(tree, C_MEMBER_NAME);
  c_profile_enabled_set(profile, references);

  count = overrides == NULL ? 0U : overrides->count;
  taken = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaOverride), count);

  for (i = 0U; i < count; i++) {
    ConcordiaOverride override;

    kind = nexus_json_member_text_get(overrides->items[i], C_PROFILE_MEMBER_KIND);

    for (number = 0U; number < C_PROFILE_KIND_COUNT; number++) {
      if (nexus_strings_string_equals(kind, c_profile_kinds[number])) {
        break;
      }
    }

    if (number == C_PROFILE_KIND_COUNT) {
      return "there is an override of an unknown kind";
    }

    override.kind    = (ConcordiaOverrideKind)number;
    override.subject = nexus_json_member_text_get(overrides->items[i], C_PROFILE_MEMBER_SUBJECT);
    override.other   = nexus_json_member_text_get(overrides->items[i], C_PROFILE_MEMBER_OTHER);

    if (override.other == NULL && c_profile_other_is_needed(override.kind)) {
      return "there is an override without the \"other\" its kind needs";
    }

    (void)nexus_data_list_append(taken, &override);
  }

  c_profile_overrides_set(profile, taken);

  return NULL;
}

NexusError *concordia_profile_read(NexusDataArena *arena, const NexusPath *path, ConcordiaProfile *out_profile, boolean *out_found) {
  NexusError      *error;
  const NexusJson *tree;
  const char      *fault;
  ConcordiaProfile profile;
  byte            *bytes  = NULL;
  uint_large       size   = 0U;
  boolean          exists = FALSE;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && path != NULL && out_profile != NULL && out_found != NULL, "concordia_profile_read: NULL argument");

  nexus_memory_bytes_clear(out_profile, NEXUS_SIZEOF(*out_profile));
  *out_found = FALSE;
  error      = nexus_filesystem_path_exists(path, &exists, TRUE);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || !exists) {
    return error;
  }

  error = nexus_filesystem_bytes_read_allocated(path, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* The tree is in the arena and keeps nothing of the bytes. */
  error = nexus_json_parse(arena, (const char *)bytes, size, &tree);
  nexus_memory_deallocate(bytes);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_PROFILE, "'%s': %s", path->buffer, "it is not valid JSON");
  }

  fault = tree->kind == NJK_OBJECT ? c_manifest_form_check(arena, tree, c_profile_members) : "it is not an object";

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));

  if (fault == NULL) {
    fault = c_profile_take(arena, tree, &profile);
  }

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_PROFILE, "'%s': %s", path->buffer, fault);
  }

  *out_profile = profile;
  *out_found   = TRUE;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Summary: writes a member whose value is a string; nothing when the text is NULL. */
static void c_profile_member_write(NexusJsonWriter *writer, const char *key, const char *text) {
  if (text == NULL) {
    return;
  }

  nexus_json_writer_key(writer, key);
  nexus_json_writer_string(writer, text);
}

NexusError *concordia_profile_write(const NexusPath *path, const ConcordiaProfile *profile) {
  NexusStringBuilder builder;
  NexusJsonWriter    writer;
  NexusError        *error;
  uint32             i;

  NEXUS_PROGRAM_PRECONDITION(path != NULL && profile != NULL, "concordia_profile_write: NULL argument");

  builder = nexus_strings_string_builder_create_growable(0U);
  writer  = nexus_json_writer_create(&builder);
  nexus_json_writer_object_begin(&writer);
  nexus_json_writer_key(&writer, C_MEMBER_FORMAT);
  nexus_json_writer_int64(&writer, C_FORMAT_NUMBER);
  c_profile_member_write(&writer, C_MEMBER_NAME, profile->name);
  nexus_json_writer_key(&writer, C_PROFILE_MEMBER_ENABLED);
  nexus_json_writer_array_begin(&writer);

  for (i = 0U; i < profile->enabled_count; i++) {
    NEXUS_PROGRAM_PRECONDITION(profile->enabled[i].identifier != NULL, "concordia_profile_write: a reference has no identifier");

    nexus_json_writer_object_begin(&writer);
    c_profile_member_write(&writer, C_MEMBER_ID, profile->enabled[i].identifier);
    c_profile_member_write(&writer, C_MEMBER_VERSION, profile->enabled[i].version);
    nexus_json_writer_object_end(&writer);
  }

  nexus_json_writer_array_end(&writer);
  nexus_json_writer_key(&writer, C_PROFILE_MEMBER_OVERRIDES);
  nexus_json_writer_array_begin(&writer);

  for (i = 0U; i < profile->override_count; i++) {
    const ConcordiaOverride *override = &profile->overrides[i];

    NEXUS_PROGRAM_PRECONDITION((uint32) override->kind < C_PROFILE_KIND_COUNT && override->subject != NULL &&
                                   (override->other != NULL || !c_profile_other_is_needed(override->kind)),
                               "concordia_profile_write: an override is incomplete");

    nexus_json_writer_object_begin(&writer);
    c_profile_member_write(&writer, C_PROFILE_MEMBER_KIND, c_profile_kinds[override->kind]);
    c_profile_member_write(&writer, C_PROFILE_MEMBER_SUBJECT, override->subject);
    c_profile_member_write(&writer, C_PROFILE_MEMBER_OTHER, override->other);
    nexus_json_writer_object_end(&writer);
  }

  nexus_json_writer_array_end(&writer);
  nexus_json_writer_object_end(&writer);
  error = nexus_json_writer_finish(&writer);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_text_write(path, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  }

  nexus_strings_string_builder_destroy(&builder);

  return error;
}
