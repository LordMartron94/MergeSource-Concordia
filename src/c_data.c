#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

/* How a JSON number that is not a whole one is written. */
#define C_NUMBER_FRACTION_ZERO ".0"

/* One field a patch touched. Absent after its removal; its steps stay. */
typedef struct CDataField {
  const char      *name;
  const NexusJson *value; /* NULL when absent */
  NexusDataList   *steps; /* ConcordiaStep, oldest first */
} CDataField;

/* The name comes first, for nexus_strings_string_pointer_compare. A removed record stays for its history. */
typedef struct CDataRecord {
  const char    *name;
  boolean        is_present;
  NexusDataList *fields; /* CDataField, in the order first touched */

  const NexusJson *value; /* the record after all patches; NULL when it is not present */
} CDataRecord;

/* The name comes first, for nexus_strings_string_pointer_compare. */
typedef struct CDataType {
  const char    *name;
  NexusDataList *records;       /* CDataRecord, sorted by name */
  NexusDataList *present_names; /* const char *, of the records that are there, sorted */
} CDataType;

struct ConcordiaData {
  NexusDataArena *arena;

  NexusDataList *types;  /* CDataType, sorted by name */
  NexusDataList *listed; /* const CDataType *, the types that have a record */
  NexusDataList *issues; /* ConcordiaIssue, in the order of the operations */
};

/*
Summary: finds the element of a name in a list sorted by name, whose elements
  begin with it. NULL when there is none, and out_index is then where one goes.
*/
static void *c_data_named_find(NexusDataList *list, const char *name, uint_large *out_index) {
  NexusDataArray view;

  *out_index = 0U;

  if (nexus_data_list_length_get(list) == 0U) {
    return NULL;
  }

  view = nexus_data_array_view_create(nexus_data_list_data_get(list), nexus_data_list_element_size_get(list), nexus_data_list_length_get(list));

  if (!nexus_data_array_binary_search(&view, (const void *)&name, nexus_strings_string_pointer_compare, NULL, out_index)) {
    return NULL;
  }

  return nexus_data_list_at(list, *out_index);
}

static CDataRecord *c_data_record_find(const ConcordiaData *data, const char *type_name, const char *record_name) {
  const CDataType *type;
  uint_large       index;

  type = (const CDataType *)c_data_named_find(data->types, type_name, &index);

  if (type == NULL) {
    return NULL;
  }

  return (CDataRecord *)c_data_named_find(type->records, record_name, &index);
}

/* Summary: the record of this type and name, which is made, not present, when there is none. */
static CDataRecord *c_data_record_get(ConcordiaData *data, const char *type_name, const char *record_name) {
  CDataType   *type;
  CDataRecord *record;
  uint_large   index;

  type = (CDataType *)c_data_named_find(data->types, type_name, &index);

  if (type == NULL) {
    CDataType added;

    added.name          = type_name;
    added.records       = nexus_data_list_create_in_arena(data->arena, NEXUS_SIZEOF(CDataRecord), 0U);
    added.present_names = nexus_data_list_create_in_arena(data->arena, NEXUS_SIZEOF(const char *), 0U);
    nexus_data_list_insert(data->types, index, &added);
    type = (CDataType *)nexus_data_list_at(data->types, index);
  }

  record = (CDataRecord *)c_data_named_find(type->records, record_name, &index);

  if (record == NULL) {
    CDataRecord added;

    nexus_memory_bytes_clear(&added, NEXUS_SIZEOF(added));
    added.name   = record_name;
    added.fields = nexus_data_list_create_in_arena(data->arena, NEXUS_SIZEOF(CDataField), 0U);
    nexus_data_list_insert(type->records, index, &added);
    record = (CDataRecord *)nexus_data_list_at(type->records, index);
  }

  return record;
}

static CDataField *c_data_field_find(const CDataRecord *record, const char *name) {
  uint_large i;

  for (i = 0U; i < nexus_data_list_length_get(record->fields); i++) {
    CDataField *field = (CDataField *)nexus_data_list_at(record->fields, i);

    if (nexus_strings_string_equals(field->name, name)) {
      return field;
    }
  }

  return NULL;
}

/* Summary: the field of this name, which is made, absent, when there is none. */
static CDataField *c_data_field_get(ConcordiaData *data, CDataRecord *record, const char *name) {
  CDataField  added;
  CDataField *field = c_data_field_find(record, name);

  if (field != NULL) {
    return field;
  }

  nexus_memory_bytes_clear(&added, NEXUS_SIZEOF(added));
  added.name  = name;
  added.steps = nexus_data_list_create_in_arena(data->arena, NEXUS_SIZEOF(ConcordiaStep), 0U);

  return (CDataField *)nexus_data_list_append(record->fields, &added);
}

/* Summary: a warning about a package's patches, which leaves the package in. */
static void c_data_issue_add(ConcordiaData *data, ConcordiaIssueKind kind, const char *package, const char *other, const char *detail) {
  ConcordiaIssue issue = c_issue_create(kind, package, other, detail);

  issue.is_warning = TRUE;
  (void)nexus_data_list_append(data->issues, &issue);
}

/* Summary: warns when a set discards what another package set. */
static void c_data_set_check(ConcordiaData *data, const CDataField *field, const CPatchOperation *operation, const char *package) {
  const char *described;
  uint_large  i;

  for (i = 0U; i < nexus_data_list_length_get(field->steps); i++) {
    const ConcordiaStep *earlier = (const ConcordiaStep *)nexus_data_list_at_const(field->steps, i);

    if (earlier->operation != COP_SET || earlier->is_superseded || nexus_strings_string_equals(earlier->package, package)) {
      continue;
    }

    described = nexus_data_arena_string_format(data->arena, "%s/%s/%s", operation->type, operation->record, operation->field);
    c_data_issue_add(data, CIK_FIELD_SET_TWICE, package, earlier->package, described);
  }
}

/*
Summary: records a step on a field, which leaves it at result. Every operation
  but add and multiply discards the steps before it.
*/
static void c_data_step_add(CDataField *field, const ConcordiaStep *step) {
  uint_large i;

  if (step->operation != COP_ADD && step->operation != COP_MULTIPLY) {
    for (i = 0U; i < nexus_data_list_length_get(field->steps); i++) {
      ((ConcordiaStep *)nexus_data_list_at(field->steps, i))->is_superseded = TRUE;
    }
  }

  (void)nexus_data_list_append(field->steps, step);
  field->value = step->result;
}

/*
Summary: adds or multiplies two numbers. Two whole numbers give their exact
  result, else a double does, written so that it reads as one again. NULL when
  the result does not fit.
*/
static const NexusJson *c_data_number_compute(NexusDataArena *arena, ConcordiaOperation operation, const NexusJson *left, const NexusJson *right) {
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(0U);
  NexusJsonWriter    writer  = nexus_json_writer_create(&builder);
  const NexusJson   *result  = NULL;
  boolean            is_whole;
  boolean            fits = TRUE;
  NexusInt128        exact;
  int64              integer = 0;
  real64             real;
  NexusError        *error;

  is_whole = nexus_json_number_is_integer(left) && nexus_json_number_is_integer(right);

  if (is_whole) {
    fits = operation == COP_ADD ? nexus_int128_add(nexus_int128_from_int64(left->integer), nexus_int128_from_int64(right->integer), &exact)
                                : nexus_int128_multiply(nexus_int128_from_int64(left->integer), nexus_int128_from_int64(right->integer), &exact);
    fits = fits && nexus_int128_to_int64(exact, &integer);
    nexus_json_writer_int64(&writer, integer);
  } else {
    real = operation == COP_ADD ? left->real + right->real : left->real * right->real;
    nexus_json_writer_real64(&writer, real);
  }

  /* An infinity is the writer's to refuse. */
  error = nexus_json_writer_finish(&writer);
  fits  = fits && error->code == GLOBAL_NEXUS_ERROR_SUCCESS;

  if (fits && !is_whole) {
    NexusJson written;

    nexus_memory_bytes_clear(&written, NEXUS_SIZEOF(written));
    written.kind = NJK_NUMBER;
    written.text = nexus_strings_string_builder_string_get(&builder);

    if (nexus_json_number_is_integer(&written)) {
      error = nexus_strings_string_builder_append(&builder, C_NUMBER_FRACTION_ZERO);
      fits  = error->code == GLOBAL_NEXUS_ERROR_SUCCESS;
    }
  }

  if (fits) {
    error = nexus_json_parse(arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder), &result);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      NEXUS_PROGRAM_PANIC_ERROR(error);
    }
  }

  nexus_strings_string_builder_destroy(&builder);

  return result;
}

/* Summary: applies add-record or remove-record, which touch every field of the record. */
static const char *c_data_record_apply(ConcordiaData *data, const CPatchOperation *operation, ConcordiaStep *step) {
  CDataRecord *record     = c_data_record_find(data, operation->type, operation->record);
  boolean      is_present = record != NULL && record->is_present;
  uint32       i;
  uint_large   at;

  if (operation->operation == COP_ADD_RECORD) {
    if (is_present) {
      return "there is such a record already";
    }

    record             = c_data_record_get(data, operation->type, operation->record);
    record->is_present = TRUE;

    for (i = 0U; i < operation->value->count; i++) {
      step->operand = operation->value->items[i];
      step->result  = operation->value->items[i];
      c_data_step_add(c_data_field_get(data, record, operation->value->keys[i]), step);
    }

    return NULL;
  }

  if (!is_present) {
    return "there is no such record";
  }

  record->is_present = FALSE;

  for (at = 0U; at < nexus_data_list_length_get(record->fields); at++) {
    CDataField *field = (CDataField *)nexus_data_list_at(record->fields, at);

    if (field->value != NULL) {
      c_data_step_add(field, step);
    }
  }

  return NULL;
}

/* Summary: applies set, add, multiply or remove, which touch one field. */
static const char *c_data_field_apply(ConcordiaData *data, const CPatchOperation *operation, ConcordiaStep *step) {
  CDataRecord *record = c_data_record_find(data, operation->type, operation->record);
  CDataField  *field;
  boolean      is_computed = operation->operation == COP_ADD || operation->operation == COP_MULTIPLY;
  boolean      is_present;

  if (record == NULL || !record->is_present) {
    return "there is no such record";
  }

  field      = c_data_field_find(record, operation->field);
  is_present = field != NULL && field->value != NULL;

  /* Only a set makes a field. */
  if (!is_present && operation->operation != COP_SET) {
    return "there is no such field";
  }

  step->operand = operation->value;
  step->result  = operation->value; /* none for a removal */

  if (is_computed) {
    if (field->value->kind != NJK_NUMBER) {
      return "the field is not a number";
    }

    step->result = c_data_number_compute(data->arena, operation->operation, field->value, operation->value);

    if (step->result == NULL) {
      return "the result does not fit a number";
    }
  }

  if (field == NULL) {
    field = c_data_field_get(data, record, operation->field);
  } else if (operation->operation == COP_SET) {
    c_data_set_check(data, field, operation, step->package);
  }

  c_data_step_add(field, step);

  return NULL;
}

/*
Summary: applies one operation, whose step carries the package, file and index.
  NULL, or why it was skipped.
*/
static const char *c_data_operation_apply(ConcordiaData *data, const CPatchOperation *operation, ConcordiaStep *step) {
  step->operation = operation->operation;

  if (operation->operation == COP_ADD_RECORD || operation->operation == COP_REMOVE_RECORD) {
    return c_data_record_apply(data, operation, step);
  }

  return c_data_field_apply(data, operation, step);
}

/*
Summary: reports what of a patch file was skipped: the whole file when
  operation_number is NULL, else one of its operations.
*/
static void c_data_patch_report(ConcordiaData *data, const char *package, const CPatch *patch, const uint32 *operation_number, const char *fault) {
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(0U);
  NexusError        *error   = NEXUS_PROGRAM_ERROR_SUCCESS();
  const char        *detail;

  if (patch->path != NULL) {
    error = nexus_strings_string_builder_append_formatted(&builder, "%s: ", patch->path);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && operation_number != NULL) {
    error = nexus_strings_string_builder_append_formatted(&builder, "operation %u: ", *operation_number);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_strings_string_builder_append(&builder, fault);
  }

  /* A growable builder has no failure. */
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  detail =
      nexus_data_arena_text_copy(data->arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);
  c_data_issue_add(data, CIK_INVALID_PATCH, package, NULL, detail);
}

/* Summary: applies the operations of one patch file of a package. */
static void c_data_patch_apply(ConcordiaData *data, const char *package, const CPatch *patch) {
  CPatchOperation  operation;
  ConcordiaStep    step;
  const NexusJson *entries = NULL;
  const char      *fault;
  NexusError      *error;
  uint32           i;

  error = nexus_json_parse(data->arena, patch->text, patch->size, &entries);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    fault = nexus_data_arena_string_format(data->arena, "not valid JSON (%s)", error->message);
    c_data_patch_report(data, package, patch, NULL, fault);

    return;
  }

  if (entries->kind != NJK_ARRAY) {
    c_data_patch_report(data, package, patch, NULL, "not an array of operations");

    return;
  }

  for (i = 0U; i < entries->count; i++) {
    nexus_memory_bytes_clear(&step, NEXUS_SIZEOF(step));
    step.package    = package;
    step.patch_file = patch->path;
    step.index      = i;

    fault = c_patch_operation_read(data->arena, entries->items[i], &operation);

    if (fault == NULL) {
      fault = c_data_operation_apply(data, &operation, &step);
    }

    if (fault != NULL) {
      c_data_patch_report(data, package, patch, &i, fault);
    }
  }
}

/* Summary: the fields of a present record as one object, in the arena. */
static const NexusJson *c_data_record_build(ConcordiaData *data, const CDataRecord *record) {
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(0U);
  NexusJsonWriter    writer  = nexus_json_writer_create(&builder);
  const NexusJson   *value   = NULL;
  NexusError        *error;
  uint_large         i;

  nexus_json_writer_object_begin(&writer);

  for (i = 0U; i < nexus_data_list_length_get(record->fields); i++) {
    const CDataField *field = (const CDataField *)nexus_data_list_at_const(record->fields, i);

    if (field->value != NULL) {
      nexus_json_writer_key(&writer, field->name);
      nexus_json_writer_value(&writer, field->value);
    }
  }

  nexus_json_writer_object_end(&writer);
  error = nexus_json_writer_finish(&writer);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error =
        nexus_json_parse(data->arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder), &value);
  }

  /* Every value came from a patch file, no deeper than a record holds it. */
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  nexus_strings_string_builder_destroy(&builder);

  return value;
}

/* Summary: builds what the accessors give, once every patch is applied. */
static void c_data_list(ConcordiaData *data) {
  uint_large i;
  uint_large other;

  for (i = 0U; i < nexus_data_list_length_get(data->types); i++) {
    const CDataType *type = (const CDataType *)nexus_data_list_at_const(data->types, i);

    for (other = 0U; other < nexus_data_list_length_get(type->records); other++) {
      CDataRecord *record = (CDataRecord *)nexus_data_list_at(type->records, other);

      if (record->is_present) {
        record->value = c_data_record_build(data, record);
        (void)nexus_data_list_append_pointer(type->present_names, record->name);
      }
    }

    if (nexus_data_list_length_get(type->present_names) > 0U) {
      (void)nexus_data_list_append_pointer(data->listed, type);
    }
  }
}

ConcordiaData *concordia_data_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaPlan *plan,
                                      const ConcordiaSession *session) {
  ConcordiaData *data;
  uint32         i;
  uint_large     patch;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && catalog != NULL && plan != NULL, "concordia_data_compute: NULL argument");

  data         = (ConcordiaData *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*data));
  data->arena  = arena;
  data->types  = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(CDataType), 0U);
  data->listed = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(const CDataType *), 0U);
  data->issues = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaIssue), 0U);

  for (i = 0U; i < plan->count; i++) {
    /* The public part comes first in the catalog's packages. */
    const CPackage *package = (const CPackage *)concordia_catalog_package_get(catalog, plan->order[i]);

    if (session != NULL && c_session_package_is_left_out(session, package->package.identifier)) {
      continue;
    }

    for (patch = 0U; patch < nexus_data_list_length_get(package->patches); patch++) {
      c_data_patch_apply(data, package->package.identifier, (const CPatch *)nexus_data_list_at_const(package->patches, patch));
    }
  }

  c_data_list(data);

  return data;
}

ConcordiaIssues concordia_data_issues_get(const ConcordiaData *data) {
  ConcordiaIssues issues;

  NEXUS_PROGRAM_PRECONDITION(data != NULL, "concordia_data_issues_get: NULL data");

  issues.items = (const ConcordiaIssue *)nexus_data_list_data_get_const(data->issues);
  issues.count = (uint32)nexus_data_list_length_get(data->issues);

  return issues;
}

uint32 concordia_data_type_count(const ConcordiaData *data) {
  NEXUS_PROGRAM_PRECONDITION(data != NULL, "concordia_data_type_count: NULL data");

  return (uint32)nexus_data_list_length_get(data->listed);
}

const char *concordia_data_type_get(const ConcordiaData *data, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(data != NULL && index < nexus_data_list_length_get(data->listed), "concordia_data_type_get: no such type");

  return ((const CDataType *)nexus_data_list_pointer_at(data->listed, index))->name;
}

uint32 concordia_data_record_count(const ConcordiaData *data, const char *type) {
  const CDataType *found;
  uint_large       index;

  NEXUS_PROGRAM_PRECONDITION(data != NULL && type != NULL, "concordia_data_record_count: NULL argument");

  found = (const CDataType *)c_data_named_find(data->types, type, &index);

  return found == NULL ? 0U : (uint32)nexus_data_list_length_get(found->present_names);
}

const char *concordia_data_record_name_get(const ConcordiaData *data, const char *type, uint32 index) {
  const CDataType *found;
  uint_large       at;

  NEXUS_PROGRAM_PRECONDITION(data != NULL && type != NULL, "concordia_data_record_name_get: NULL argument");

  found = (const CDataType *)c_data_named_find(data->types, type, &at);
  NEXUS_PROGRAM_PRECONDITION(found != NULL && index < nexus_data_list_length_get(found->present_names),
                             "concordia_data_record_name_get: no such record");

  return (const char *)nexus_data_list_pointer_at(found->present_names, index);
}

const NexusJson *concordia_data_record_get(const ConcordiaData *data, const char *type, const char *record) {
  const CDataRecord *found;

  NEXUS_PROGRAM_PRECONDITION(data != NULL && type != NULL && record != NULL, "concordia_data_record_get: NULL argument");

  found = c_data_record_find(data, type, record);

  return found == NULL ? NULL : found->value;
}

const NexusJson *concordia_data_field_get(const ConcordiaData *data, const char *type, const char *record, const char *field) {
  const CDataRecord *found_record;
  const CDataField  *found;

  NEXUS_PROGRAM_PRECONDITION(data != NULL && type != NULL && record != NULL && field != NULL, "concordia_data_field_get: NULL argument");

  found_record = c_data_record_find(data, type, record);

  /* A removed record's fields are absent too. */
  if (found_record == NULL) {
    return NULL;
  }

  found = c_data_field_find(found_record, field);

  return found == NULL ? NULL : found->value;
}

const ConcordiaStep *concordia_data_history_get(const ConcordiaData *data, const char *type, const char *record, const char *field,
                                                uint32 *out_count) {
  const CDataRecord *found_record;
  const CDataField  *found = NULL;

  NEXUS_PROGRAM_PRECONDITION(data != NULL && type != NULL && record != NULL && field != NULL && out_count != NULL,
                             "concordia_data_history_get: NULL argument");

  found_record = c_data_record_find(data, type, record);

  if (found_record != NULL) {
    found = c_data_field_find(found_record, field);
  }

  *out_count = found == NULL ? 0U : (uint32)nexus_data_list_length_get(found->steps);

  return found == NULL ? NULL : (const ConcordiaStep *)nexus_data_list_data_get_const(found->steps);
}
