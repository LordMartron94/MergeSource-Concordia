#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_FAULT_NOT_OBJECT "it is not an object"
#define C_FAULT_UNKNOWN    "unknown member \""
#define C_FAULT_OPERATION  "\"op\" is not an operation"
#define C_FAULT_ABSENT     "it needs a \""
#define C_FAULT_UNWANTED   "it takes no \""
#define C_FAULT_NAME       "it needs a name as \""
#define C_FAULT_NOT_RECORD "the \"value\" of a record is not an object"
#define C_FAULT_QUOTE      "\""
#define C_FAULT_NOT_NUMBER "the \"value\" is not a number"
#define C_APPEND_REFUSAL   "'%s': %s"
#define C_FAULT_NOT_ARRAY  "not an array of operations"

/* What a patch file is written as before it takes the file's place. */
#define C_PATCH_PART_SUFFIX ".part"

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
    return C_FAULT_NOT_RECORD;
  }

  if ((out_operation->operation == COP_ADD || out_operation->operation == COP_MULTIPLY) && out_operation->value->kind != NJK_NUMBER) {
    return C_FAULT_NOT_NUMBER;
  }

  return NULL;
}

/* Summary: writes the entries of a patch file, then the new operation. */
static NexusError *c_patch_entries_write(const NexusJson *entries, const CPatchOperation *operation, NexusStringBuilder *builder) {
  NexusJsonWriter writer = nexus_json_writer_create(builder);
  uint32          i;

  nexus_json_writer_array_begin(&writer);

  for (i = 0U; i < entries->count; i++) {
    nexus_json_writer_value(&writer, entries->items[i]);
  }

  nexus_json_writer_object_begin(&writer);
  nexus_json_writer_key(&writer, C_MEMBER_OPERATION);
  nexus_json_writer_string(&writer, c_patch_forms[operation->operation].name);
  nexus_json_writer_key(&writer, C_MEMBER_TYPE);
  nexus_json_writer_string(&writer, operation->type);
  nexus_json_writer_key(&writer, C_MEMBER_RECORD);
  nexus_json_writer_string(&writer, operation->record);

  if (operation->field != NULL) {
    nexus_json_writer_key(&writer, C_MEMBER_FIELD);
    nexus_json_writer_string(&writer, operation->field);
  }

  if (operation->value != NULL) {
    nexus_json_writer_key(&writer, C_MEMBER_VALUE);
    nexus_json_writer_value(&writer, operation->value);
  }

  nexus_json_writer_object_end(&writer);
  nexus_json_writer_array_end(&writer);

  return nexus_json_writer_finish(&writer);
}

/*
Summary: builds the patch file with the operation at its end, and refuses it
  when the file is no array or the operation is none that could apply.
*/
static NexusError *c_patch_file_build(NexusDataArena *arena, const NexusPath *patch_file, const CPatchOperation *operation,
                                      NexusStringBuilder *builder) {
  const NexusJson *entries = NULL;
  const NexusJson *written = NULL;
  CPatchOperation  checked;
  const char      *fault;
  NexusError      *error;
  byte            *bytes = NULL;
  uint_large       size  = 0U;

  error = nexus_filesystem_bytes_read_allocated(patch_file, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_json_parse(arena, (const char *)bytes, size, &entries);
  nexus_memory_deallocate(bytes);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (entries->kind != NJK_ARRAY) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_JSON_ERROR_REFUSED, C_APPEND_REFUSAL, patch_file->buffer, C_FAULT_NOT_ARRAY);
  }

  error = c_patch_entries_write(entries, operation, builder);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* What is written must read back, which a value built by hand may not. */
    error = nexus_json_parse(arena, nexus_strings_string_builder_string_get(builder), nexus_strings_string_builder_length_get(builder), &written);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  fault = c_patch_operation_read(arena, written->items[entries->count], &checked);

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_JSON_ERROR_REFUSED, C_APPEND_REFUSAL, patch_file->buffer, fault);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *concordia_patch_append(const NexusPath *patch_file, ConcordiaOperation operation, const char *type, const char *record, const char *field,
                                   const NexusJson *value) {
  NexusDataArena     arena;
  NexusStringBuilder builder;
  CPatchOperation    appended;
  NexusPath          part;
  NexusError        *error;

  NEXUS_PROGRAM_PRECONDITION(patch_file != NULL && type != NULL && record != NULL, "concordia_patch_append: NULL argument");
  NEXUS_PROGRAM_PRECONDITION((uint32)operation < NEXUS_SIZEOF(c_patch_forms) / NEXUS_SIZEOF(c_patch_forms[0]),
                             "concordia_patch_append: unknown operation");
  NEXUS_PROGRAM_PRECONDITION(c_patch_forms[operation].takes_field == (field != NULL), "concordia_patch_append: a field the operation does not take");
  NEXUS_PROGRAM_PRECONDITION(c_patch_forms[operation].takes_value == (value != NULL), "concordia_patch_append: a value the operation does not take");

  appended.operation = operation;
  appended.type      = type;
  appended.record    = record;
  appended.field     = field;
  appended.value     = value;

  nexus_data_arena_initialize(&arena);
  builder = nexus_strings_string_builder_create_growable(0U);
  error   = c_patch_file_build(&arena, patch_file, &appended, &builder);

  /* A run that dies while writing leaves the file as it was. */
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    part  = nexus_filesystem_path_create(c_text_join(&arena, patch_file->buffer, C_PATCH_PART_SUFFIX, ""));
    error = nexus_filesystem_text_write(&part, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = nexus_filesystem_path_rename(&part, patch_file);
    }
  }

  nexus_strings_string_builder_destroy(&builder);
  nexus_data_arena_release(&arena);

  return error;
}
