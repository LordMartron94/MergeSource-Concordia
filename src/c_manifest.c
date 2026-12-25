#include <nexus.h>
#include <proteus_plugin_api.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_FAULT_NOT_AMONG  "\"%s\" is not among \"files\""
#define C_FAULT_ABSENT     "there is no \"%s\""
#define C_FAULT_UNKNOWN    "unknown member \"%s\""
#define C_FAULT_WRONG_FORM "\"%s\" has the wrong form"
#define C_FAULT_NO_DIGEST  "\"%s\" has no SHA-256 digest"
#define C_FAULT_LEAVES     "the path \"%s\" leaves the package directory"
#define C_FAULT_FORMAT     "the format number \"concordia\" is not 1"
#define C_FAULT_NOT_OBJECT "concordia.json is not an object"
#define C_FAULT_PARTIES    "the incompatibility \"%s\" needs parties of two or more different identifiers"

#define C_IDENTIFIER_LENGTH_MAX PROTEUS_PLUGIN_IDENTIFIER_LENGTH_MAX
#define C_SEVERITY_WARNS        "warns"
#define C_PATH_PART_HERE        "."
#define C_PATH_PART_PARENT      ".."

static const CMember c_reference_members[] = {
    {C_MEMBER_ID, CMK_IDENTIFIER, TRUE, NULL}, {C_MEMBER_VERSION, CMK_RANGE, FALSE, NULL}, {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_provision_members[] = {
    {C_MEMBER_NAME, CMK_IDENTIFIER, TRUE, NULL}, {C_MEMBER_EXCLUSIVE, CMK_BOOLEAN, FALSE, NULL}, {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_incompatibility_members[] = {
    {C_MEMBER_ID, CMK_IDENTIFIER, TRUE, NULL},     {C_MEMBER_VERSION, CMK_VERSION, TRUE, NULL},
    {C_MEMBER_SEVERITY, CMK_SEVERITY, TRUE, NULL}, {C_MEMBER_PARTIES, CMK_OBJECTS, TRUE, c_reference_members},
    {C_MEMBER_REASON, CMK_STRING, TRUE, NULL},     {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_hook_members[] = {
    {C_MEMBER_POINT, CMK_STRING, TRUE, NULL}, {C_MEMBER_REPLACES, CMK_BOOLEAN, FALSE, NULL}, {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_manifest_members[] = {{C_MEMBER_FORMAT, CMK_FORMAT, TRUE, NULL},
                                             {C_MEMBER_ID, CMK_IDENTIFIER, TRUE, NULL},
                                             {C_MEMBER_NAME, CMK_STRING, TRUE, NULL},
                                             {C_MEMBER_VERSION, CMK_VERSION, TRUE, NULL},
                                             {C_MEMBER_BINARY, CMK_STRING, FALSE, NULL},
                                             {C_MEMBER_REQUIRES, CMK_OBJECTS, FALSE, c_reference_members},
                                             {C_MEMBER_USES, CMK_OBJECTS, FALSE, c_reference_members},
                                             {C_MEMBER_AFTER, CMK_STRINGS, FALSE, NULL},
                                             {C_MEMBER_BEFORE, CMK_STRINGS, FALSE, NULL},
                                             {C_MEMBER_PROVIDES, CMK_OBJECTS, FALSE, c_provision_members},
                                             {C_MEMBER_EXCLUSIVE, CMK_STRINGS, FALSE, NULL},
                                             {C_MEMBER_INCOMPATIBILITIES, CMK_OBJECTS, FALSE, c_incompatibility_members},
                                             {C_MEMBER_RESOLVES, CMK_OBJECTS, FALSE, c_reference_members},
                                             {C_MEMBER_PATCHES, CMK_STRINGS, FALSE, NULL},
                                             {C_MEMBER_DECLARES, CMK_STRINGS, FALSE, NULL},
                                             {C_MEMBER_HOOKS, CMK_OBJECTS, FALSE, c_hook_members},
                                             {C_MEMBER_INTERFACES, CMK_TABLE, FALSE, NULL},
                                             {C_MEMBER_FILES, CMK_HASHES, FALSE, NULL},
                                             {NULL, CMK_STRING, FALSE, NULL}};

/* Summary: TRUE when path names something below the directory it is relative to. */
static boolean c_manifest_path_is_inside(const char *path) {
  uint_large first = 0U;
  uint_large at;
  uint_large length;

  for (at = 0U;; at++) {
    if (path[at] != '/' && path[at] != '\0') {
      continue;
    }

    length = at - first;

    if (length == 0U || (length == 1U && path[first] == C_PATH_PART_HERE[0]) ||
        (length == 2U && path[first] == C_PATH_PART_PARENT[0] && path[first + 1U] == C_PATH_PART_PARENT[1])) {
      return FALSE;
    }

    if (path[at] == '\0') {
      break;
    }

    first = at + 1U;
  }

  return TRUE;
}

/* Summary: what is wrong with one member's value, or NULL. */
static const char *c_manifest_value_check(NexusDataArena *arena, const NexusJson *value, const CMember *member) {
  NexusSemanticVersion version;
  byte                 digest[NEXUS_HASH_SHA256_SIZE];
  const char          *fault;
  boolean              is_valid = FALSE;
  boolean              holds;
  uint32               i;

  switch (member->kind) {
  case CMK_FORMAT:
    if (value->kind != NJK_NUMBER || value->integer != C_FORMAT_NUMBER) {
      return C_FAULT_FORMAT;
    }

    return NULL;
  case CMK_TEXT:
    is_valid = value->kind == NJK_STRING;
    break;
  case CMK_STRING:
    is_valid = value->kind == NJK_STRING && value->text[0] != '\0';
    break;
  case CMK_IDENTIFIER:
    is_valid = value->kind == NJK_STRING && value->text[0] != '\0' && nexus_strings_string_length_get(value->text) <= C_IDENTIFIER_LENGTH_MAX;
    break;
  case CMK_VERSION:
    is_valid = value->kind == NJK_STRING && c_version_parse(value->text, &version);
    break;
  case CMK_RANGE:
    is_valid = value->kind == NJK_STRING && c_version_range_parse(value->text, 0U, &holds);
    break;
  case CMK_BOOLEAN:
    is_valid = value->kind == NJK_BOOLEAN;
    break;
  case CMK_SEVERITY:
    is_valid = value->kind == NJK_STRING &&
               (nexus_strings_string_equals(value->text, C_SEVERITY_BREAKS) || nexus_strings_string_equals(value->text, C_SEVERITY_WARNS));
    break;
  case CMK_STRINGS:
    is_valid = value->kind == NJK_ARRAY;

    for (i = 0U; is_valid && i < value->count; i++) {
      is_valid = value->items[i]->kind == NJK_STRING && value->items[i]->text[0] != '\0';
    }

    break;
  case CMK_OBJECTS:
    is_valid = value->kind == NJK_ARRAY;

    for (i = 0U; is_valid && i < value->count; i++) {
      is_valid = value->items[i]->kind == NJK_OBJECT;

      if (is_valid) {
        fault = c_manifest_form_check(arena, value->items[i], member->members);

        if (fault != NULL) {
          return fault;
        }
      }
    }

    break;
  case CMK_TABLE:
    is_valid = value->kind == NJK_OBJECT;
    break;
  case CMK_ANY:
    return NULL;
  case CMK_HASHES:
    is_valid = value->kind == NJK_OBJECT;

    for (i = 0U; is_valid && i < value->count; i++) {
      if (!c_manifest_path_is_inside(value->keys[i])) {
        return nexus_data_arena_string_format(arena, C_FAULT_LEAVES, value->keys[i]);
      }

      if (value->items[i]->kind != NJK_STRING || !nexus_hash_digest_parse(value->items[i]->text, digest, NEXUS_SIZEOF(digest))) {
        return nexus_data_arena_string_format(arena, C_FAULT_NO_DIGEST, value->keys[i]);
      }
    }

    break;
  default:
    NEXUS_PROGRAM_PANIC("unknown CMemberKind %u", (uint32)member->kind);
  }

  return is_valid ? NULL : nexus_data_arena_string_format(arena, C_FAULT_WRONG_FORM, member->name);
}

const char *c_manifest_form_check(NexusDataArena *arena, const NexusJson *object, const CMember *members) {
  const NexusJson *value;
  const CMember   *member;
  const char      *fault;
  uint32           i;

  for (i = 0U; i < object->count; i++) {
    for (member = members; member->name != NULL; member++) {
      if (nexus_strings_string_equals(member->name, object->keys[i])) {
        break;
      }
    }

    if (member->name == NULL) {
      return nexus_data_arena_string_format(arena, C_FAULT_UNKNOWN, object->keys[i]);
    }
  }

  for (member = members; member->name != NULL; member++) {
    value = nexus_json_member_get(object, member->name);

    if (value == NULL) {
      if (member->is_required) {
        return nexus_data_arena_string_format(arena, C_FAULT_ABSENT, member->name);
      }

      continue;
    }

    fault = c_manifest_value_check(arena, value, member);

    if (fault != NULL) {
      return fault;
    }
  }

  return NULL;
}

/* Summary: names the first incompatibility of a checked manifest that has one party only, or NULL. */
static const char *c_manifest_parties_check(NexusDataArena *arena, const NexusJson *manifest) {
  const NexusJson *entries = nexus_json_member_get(manifest, C_MEMBER_INCOMPATIBILITIES);
  const NexusJson *parties;
  uint32           i;
  uint32           at;

  for (i = 0U; entries != NULL && i < entries->count; i++) {
    parties = nexus_json_member_get(entries->items[i], C_MEMBER_PARTIES);

    for (at = 1U; at < parties->count; at++) {
      if (!nexus_strings_string_equals(nexus_json_member_text_get(parties->items[at], C_MEMBER_ID),
                                       nexus_json_member_text_get(parties->items[0], C_MEMBER_ID))) {
        break;
      }
    }

    if (at >= parties->count) {
      return nexus_data_arena_string_format(arena, C_FAULT_PARTIES, nexus_json_member_text_get(entries->items[i], C_MEMBER_ID));
    }
  }

  return NULL;
}

const char *c_manifest_check(NexusDataArena *arena, const NexusJson *manifest) {
  const char *fault;

  if (manifest->kind != NJK_OBJECT) {
    return C_FAULT_NOT_OBJECT;
  }

  fault = c_manifest_form_check(arena, manifest, c_manifest_members);

  return fault != NULL ? fault : c_manifest_parties_check(arena, manifest);
}

const char *c_manifest_references_check(NexusDataArena *arena, const NexusJson *manifest, const char *const *files, uint32 file_count) {
  const NexusJson *binary  = nexus_json_member_get(manifest, C_MEMBER_BINARY);
  const NexusJson *patches = nexus_json_member_get(manifest, C_MEMBER_PATCHES);
  const char      *named;
  uint32           named_count;
  uint32           i;
  uint32           file;

  named_count = (patches == NULL ? 0U : patches->count) + (binary == NULL ? 0U : 1U);

  for (i = 0U; i < named_count; i++) {
    named = patches != NULL && i < patches->count ? patches->items[i]->text : binary->text;

    for (file = 0U; file < file_count; file++) {
      if (nexus_strings_string_equals(named, files[file])) {
        break;
      }
    }

    if (file == file_count) {
      return nexus_data_arena_string_format(arena, C_FAULT_NOT_AMONG, named);
    }
  }

  return NULL;
}

const NexusJson *c_manifest_provision_find(const ConcordiaPackage *package, const char *name) {
  const NexusJson *entries = nexus_json_member_get(package->manifest, C_MEMBER_PROVIDES);
  uint32           i;

  for (i = 0U; entries != NULL && i < entries->count; i++) {
    if (nexus_strings_string_equals(nexus_json_member_text_get(entries->items[i], C_MEMBER_NAME), name)) {
      return entries->items[i];
    }
  }

  return NULL;
}

boolean c_manifest_exclusive_check(const ConcordiaPackage *package, const char *name) {
  const NexusJson *names = nexus_json_member_get(package->manifest, C_MEMBER_EXCLUSIVE);
  uint32           i;

  for (i = 0U; names != NULL && i < names->count; i++) {
    if (nexus_strings_string_equals(names->items[i]->text, name)) {
      return TRUE;
    }
  }

  return FALSE;
}
