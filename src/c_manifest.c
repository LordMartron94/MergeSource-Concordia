#include <nexus.h>
#include <proteus_plugin_api.h>

#include "./c_internal.h"

#define C_FAULT_FORMAT      "the format number \"concordia\" is not 1"
#define C_FAULT_LEAVES      "\" leaves the package directory"
#define C_FAULT_NO_DIGEST   "\" has no SHA-256 digest"
#define C_FAULT_WRONG_FORM  "\" has the wrong form"
#define C_FAULT_PATH_BEFORE "the path \""
#define C_FAULT_UNKNOWN     "unknown member \""
#define C_FAULT_ABSENT      "there is no \""
#define C_FAULT_NOT_OBJECT  "concordia.json is not an object"
#define C_FAULT_NOT_AMONG   "\" is not among \"files\""
#define C_QUOTE             "\""

#define C_FORMAT_NUMBER         1
#define C_IDENTIFIER_LENGTH_MAX PROTEUS_PLUGIN_IDENTIFIER_LENGTH_MAX
#define C_SEVERITY_BREAKS       "breaks"
#define C_SEVERITY_WARNS        "warns"
#define C_PATH_PART_HERE        "."
#define C_PATH_PART_PARENT      ".."

typedef enum CMemberKind {
  CMK_FORMAT,     /* the format number */
  CMK_STRING,     /* not empty */
  CMK_IDENTIFIER, /* a string no longer than a plugin identifier */
  CMK_VERSION,
  CMK_RANGE, /* a version range */
  CMK_BOOLEAN,
  CMK_SEVERITY,
  CMK_STRINGS, /* an array of strings */
  CMK_OBJECTS, /* an array of objects of the listed members */
  CMK_TABLE,   /* any object */
  CMK_HASHES   /* an object of paths and SHA-256 digests */
} CMemberKind;

typedef struct CMember CMember;

struct CMember {
  const char    *name;
  CMemberKind    kind;
  boolean        is_required;
  const CMember *members; /* CMK_OBJECTS, ended by a NULL name */
};

static const CMember c_reference_members[] = {
    {C_MEMBER_ID, CMK_IDENTIFIER, TRUE, NULL}, {C_MEMBER_VERSION, CMK_RANGE, FALSE, NULL}, {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_provision_members[] = {
    {"name", CMK_IDENTIFIER, TRUE, NULL}, {"exclusive", CMK_BOOLEAN, FALSE, NULL}, {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_incompatibility_members[] = {{C_MEMBER_ID, CMK_IDENTIFIER, TRUE, NULL}, {C_MEMBER_VERSION, CMK_VERSION, TRUE, NULL},
                                                    {"severity", CMK_SEVERITY, TRUE, NULL},    {"parties", CMK_OBJECTS, TRUE, c_reference_members},
                                                    {"reason", CMK_STRING, TRUE, NULL},        {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_hook_members[] = {{"point", CMK_STRING, TRUE, NULL}, {"replaces", CMK_BOOLEAN, FALSE, NULL}, {NULL, CMK_STRING, FALSE, NULL}};

static const CMember c_manifest_members[] = {{"concordia", CMK_FORMAT, TRUE, NULL},
                                             {C_MEMBER_ID, CMK_IDENTIFIER, TRUE, NULL},
                                             {C_MEMBER_NAME, CMK_STRING, TRUE, NULL},
                                             {C_MEMBER_VERSION, CMK_VERSION, TRUE, NULL},
                                             {C_MEMBER_BINARY, CMK_STRING, FALSE, NULL},
                                             {C_MEMBER_REQUIRES, CMK_OBJECTS, FALSE, c_reference_members},
                                             {C_MEMBER_USES, CMK_OBJECTS, FALSE, c_reference_members},
                                             {C_MEMBER_AFTER, CMK_STRINGS, FALSE, NULL},
                                             {C_MEMBER_BEFORE, CMK_STRINGS, FALSE, NULL},
                                             {C_MEMBER_PROVIDES, CMK_OBJECTS, FALSE, c_provision_members},
                                             {"incompatibilities", CMK_OBJECTS, FALSE, c_incompatibility_members},
                                             {"resolves", CMK_OBJECTS, FALSE, c_reference_members},
                                             {C_MEMBER_PATCHES, CMK_STRINGS, FALSE, NULL},
                                             {"declares", CMK_STRINGS, FALSE, NULL},
                                             {"hooks", CMK_OBJECTS, FALSE, c_hook_members},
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

static const char *c_manifest_object_check(NexusDataArena *arena, const NexusJson *object, const CMember *members);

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
        fault = c_manifest_object_check(arena, value->items[i], member->members);

        if (fault != NULL) {
          return fault;
        }
      }
    }

    break;
  case CMK_TABLE:
    is_valid = value->kind == NJK_OBJECT;
    break;
  case CMK_HASHES:
    is_valid = value->kind == NJK_OBJECT;

    for (i = 0U; is_valid && i < value->count; i++) {
      if (!c_manifest_path_is_inside(value->keys[i])) {
        return c_text_join(arena, C_FAULT_PATH_BEFORE, value->keys[i], C_FAULT_LEAVES);
      }

      if (value->items[i]->kind != NJK_STRING || !nexus_hash_digest_parse(value->items[i]->text, digest, NEXUS_SIZEOF(digest))) {
        return c_text_join(arena, C_QUOTE, value->keys[i], C_FAULT_NO_DIGEST);
      }
    }

    break;
  default:
    NEXUS_PROGRAM_PANIC("unknown CMemberKind %u", (uint32)member->kind);
  }

  return is_valid ? NULL : c_text_join(arena, C_QUOTE, member->name, C_FAULT_WRONG_FORM);
}

static const char *c_manifest_object_check(NexusDataArena *arena, const NexusJson *object, const CMember *members) {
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
      return c_text_join(arena, C_FAULT_UNKNOWN, object->keys[i], C_QUOTE);
    }
  }

  for (member = members; member->name != NULL; member++) {
    value = nexus_json_member_get(object, member->name);

    if (value == NULL) {
      if (member->is_required) {
        return c_text_join(arena, C_FAULT_ABSENT, member->name, C_QUOTE);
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

const char *c_manifest_check(NexusDataArena *arena, const NexusJson *manifest) {
  if (manifest->kind != NJK_OBJECT) {
    return C_FAULT_NOT_OBJECT;
  }

  return c_manifest_object_check(arena, manifest, c_manifest_members);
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
      return c_text_join(arena, C_QUOTE, named, C_FAULT_NOT_AMONG);
    }
  }

  return NULL;
}
