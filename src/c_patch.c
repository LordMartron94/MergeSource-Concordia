#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_FAULT_NOT_OBJECT "it is not an object"
#define C_FAULT_UNKNOWN    "unknown member \""
#define C_FAULT_OPERATION  "\"op\" is not an operation"
#define C_FAULT_ABSENT     "it needs a \""
#define C_FAULT_UNWANTED   "it takes no \""
#define C_FAULT_NAME       "it needs a name as \""
#define C_FAULT_NO_RECORD  "the \"value\" of a record is not an object"
#define C_FAULT_QUOTE      "\""

/* The members of one operation. */
#define C_MEMBER_OPERATION "op"
#define C_MEMBER_TYPE      "type"
#define C_MEMBER_RECORD    "record"
#define C_MEMBER_FIELD     "field"
#define C_MEMBER_VALUE     "value"

/* Summary: what one operation is called and which members it takes besides "type" and "record". */
typedef struct CPatchForm {
  const char *name;
  boolean     takes_field;
  boolean     takes_value;
} CPatchForm;

/* In the order of ConcordiaOperation. */
static const CPatchForm c_patch_forms[] = {{"add-record", FALSE, TRUE}, {"remove-record", FALSE, FALSE}, {"set", TRUE, TRUE},
                                           {"add", TRUE, TRUE},         {"multiply", TRUE, TRUE},        {"remove", TRUE, FALSE}};

/* Summary: what is wrong with a member that the form takes or does not take, or NULL. */
static const char *c_patch_presence_check(NexusDataArena *arena, const NexusJson *value, const char *member, boolean is_taken) {
  if (is_taken == (value != NULL)) {
    return NULL;
  }

  return c_text_join(arena, is_taken ? C_FAULT_ABSENT : C_FAULT_UNWANTED, member, C_FAULT_QUOTE);
}

const char *c_patch_operation_read(NexusDataArena *arena, const NexusJson *entry, CPatchOperation *out_operation) {
  static const char *const members[] = {C_MEMBER_OPERATION, C_MEMBER_TYPE, C_MEMBER_RECORD, C_MEMBER_FIELD, C_MEMBER_VALUE};

  const CPatchForm *form;
  const char       *name;
  const char       *fault;
  uint32            member;
  uint32            operation;
  uint32            i;

  nexus_memory_bytes_clear(out_operation, NEXUS_SIZEOF(*out_operation));

  if (entry->kind != NJK_OBJECT) {
    return C_FAULT_NOT_OBJECT;
  }

  for (i = 0U; i < entry->count; i++) {
    for (member = 0U; member < NEXUS_SIZEOF(members) / NEXUS_SIZEOF(members[0]); member++) {
      if (nexus_strings_string_equals(entry->keys[i], members[member])) {
        break;
      }
    }

    if (member == NEXUS_SIZEOF(members) / NEXUS_SIZEOF(members[0])) {
      return c_text_join(arena, C_FAULT_UNKNOWN, entry->keys[i], C_FAULT_QUOTE);
    }
  }

  name = nexus_json_member_text_get(entry, C_MEMBER_OPERATION);

  for (operation = 0U; operation < NEXUS_SIZEOF(c_patch_forms) / NEXUS_SIZEOF(c_patch_forms[0]); operation++) {
    if (name != NULL && nexus_strings_string_equals(name, c_patch_forms[operation].name)) {
      break;
    }
  }

  if (operation == NEXUS_SIZEOF(c_patch_forms) / NEXUS_SIZEOF(c_patch_forms[0])) {
    return C_FAULT_OPERATION;
  }

  form                     = &c_patch_forms[operation];
  out_operation->operation = (ConcordiaOperation)operation;
  out_operation->type      = nexus_json_member_text_get(entry, C_MEMBER_TYPE);
  out_operation->record    = nexus_json_member_text_get(entry, C_MEMBER_RECORD);
  out_operation->field     = nexus_json_member_text_get(entry, C_MEMBER_FIELD);
  out_operation->value     = nexus_json_member_get(entry, C_MEMBER_VALUE);

  if (out_operation->type == NULL || out_operation->type[0] == '\0') {
    return c_text_join(arena, C_FAULT_NAME, C_MEMBER_TYPE, C_FAULT_QUOTE);
  }

  if (out_operation->record == NULL || out_operation->record[0] == '\0') {
    return c_text_join(arena, C_FAULT_NAME, C_MEMBER_RECORD, C_FAULT_QUOTE);
  }

  fault = c_patch_presence_check(arena, nexus_json_member_get(entry, C_MEMBER_FIELD), C_MEMBER_FIELD, form->takes_field);

  if (fault == NULL) {
    fault = c_patch_presence_check(arena, out_operation->value, C_MEMBER_VALUE, form->takes_value);
  }

  if (fault != NULL) {
    return fault;
  }

  if (form->takes_field && (out_operation->field == NULL || out_operation->field[0] == '\0')) {
    return c_text_join(arena, C_FAULT_NAME, C_MEMBER_FIELD, C_FAULT_QUOTE);
  }

  if (out_operation->operation == COP_ADD_RECORD && out_operation->value->kind != NJK_OBJECT) {
    return C_FAULT_NO_RECORD;
  }

  return NULL;
}
