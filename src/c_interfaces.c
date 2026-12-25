#include <nexus.h>
#include <proteus.h>
#include <proteus_plugin_api.h>

#include "./c_internal.h"

#define C_INTERFACES_REQUIRES "requires"
#define C_INTERFACES_PROVIDES "provides"

#define C_INTERFACES_FUNCTIONS "functions"
#define C_INTERFACES_OPTIONAL  "optional"
#define C_INTERFACES_ACCEPTS   "accepts"
#define C_INTERFACES_EXCLUDES  "excludes"

#define C_INTERFACES_VERSION "%u.%u.%u"
#define C_INTERFACES_EXACT   "=%s"
#define C_INTERFACES_MINIMUM ">=%s"
#define C_INTERFACES_SAME    "^%s"
#define C_INTERFACES_BETWEEN ">=%s <=%s"

#define C_INTERFACES_VERSION_CAPACITY 24U /* "65535.65535.65535" and more */
#define C_INTERFACES_RANGE_CAPACITY   64U

static void c_interfaces_version_format(NexusSemanticVersion version, char out_text[C_INTERFACES_VERSION_CAPACITY]) {
  uint16 variant;
  uint16 major;
  uint16 minor;
  uint16 patch;

  nexus_version_unpack(version, &variant, &major, &minor, &patch);
  nexus_strings_string_format_with_truncation(out_text, C_INTERFACES_VERSION_CAPACITY, C_INTERFACES_VERSION, major, minor, patch);
}

/* Summary: the constraint in the manifest's version ranges, and what it excludes. */
static void c_interfaces_constraint_write(NexusJsonWriter *writer, const ProteusVersionConstraint *constraint) {
  char   range[C_INTERFACES_RANGE_CAPACITY];
  char   minimum[C_INTERFACES_VERSION_CAPACITY];
  char   maximum[C_INTERFACES_VERSION_CAPACITY];
  uint32 i;

  c_interfaces_version_format(constraint->minimum, minimum);
  c_interfaces_version_format(constraint->maximum, maximum);

  switch (constraint->form) {
  case PVF_COMPATIBLE:
    nexus_strings_string_format_with_truncation(range, NEXUS_SIZEOF(range), C_INTERFACES_SAME, minimum);
    break;
  case PVF_EXACT:
    nexus_strings_string_format_with_truncation(range, NEXUS_SIZEOF(range), C_INTERFACES_EXACT, minimum);
    break;
  case PVF_MINIMUM:
    nexus_strings_string_format_with_truncation(range, NEXUS_SIZEOF(range), C_INTERFACES_MINIMUM, minimum);
    break;
  case PVF_RANGE:
    nexus_strings_string_format_with_truncation(range, NEXUS_SIZEOF(range), C_INTERFACES_BETWEEN, minimum, maximum);
    break;
  default:
    NEXUS_PROGRAM_PANIC("an admitted image has the unknown constraint form %u", constraint->form);
  }

  nexus_json_writer_key(writer, C_INTERFACES_ACCEPTS);
  nexus_json_writer_string(writer, range);

  if (constraint->excluded_count == 0U) {
    return;
  }

  nexus_json_writer_key(writer, C_INTERFACES_EXCLUDES);
  nexus_json_writer_array_begin(writer);

  for (i = 0U; i < constraint->excluded_count; i++) {
    c_interfaces_version_format(constraint->excluded[i], minimum);
    nexus_json_writer_string(writer, minimum);
  }

  nexus_json_writer_array_end(writer);
}

void c_interfaces_write(NexusJsonWriter *writer, PPluginLoader *loader, PPlugin *plugin) {
  static const char *const               members[]    = {C_INTERFACES_REQUIRES, C_INTERFACES_PROVIDES};
  static const ProteusInterfaceDirection directions[] = {PROTEUS_INTERFACE_REQUIRES, PROTEUS_INTERFACE_PROVIDES};

  ProteusPluginInterface declared;
  char                   version[C_INTERFACES_VERSION_CAPACITY];
  uint32                 count = proteus_plugin_loader_plugin_interface_count_get(loader, plugin);
  uint32                 direction;
  uint32                 i;

  nexus_json_writer_object_begin(writer);

  for (direction = 0U; direction < NEXUS_SIZEOF(directions) / NEXUS_SIZEOF(directions[0]); direction++) {
    nexus_json_writer_key(writer, members[direction]);
    nexus_json_writer_array_begin(writer);

    for (i = 0U; i < count; i++) {
      declared = proteus_plugin_loader_plugin_interface_get(loader, plugin, i);

      if (declared.direction != directions[direction]) {
        continue;
      }

      c_interfaces_version_format(declared.declaration.version, version);
      nexus_json_writer_object_begin(writer);
      nexus_json_writer_key(writer, C_MEMBER_ID);
      nexus_json_writer_string(writer, declared.declaration.identifier);
      nexus_json_writer_key(writer, C_MEMBER_VERSION);
      nexus_json_writer_string(writer, version);
      nexus_json_writer_key(writer, C_INTERFACES_FUNCTIONS);
      nexus_json_writer_uint64(writer, declared.declaration.function_count);

      if (declared.direction == PROTEUS_INTERFACE_REQUIRES) {
        nexus_json_writer_key(writer, C_INTERFACES_OPTIONAL);
        nexus_json_writer_boolean(writer, declared.presence == PROTEUS_OPTIONAL);
        c_interfaces_constraint_write(writer, &declared.constraint);
      }

      nexus_json_writer_object_end(writer);
    }

    nexus_json_writer_array_end(writer);
  }

  nexus_json_writer_object_end(writer);
}

const char *c_interfaces_identity_check(PPluginLoader *loader, PPlugin *plugin, const char *identifier, NexusSemanticVersion version) {
  ProteusPluginMetadata metadata = proteus_plugin_loader_plugin_metadata_get(loader, plugin);

  if (!nexus_strings_string_equals(metadata.plugin_identifier, identifier) || metadata.plugin_version != version) {
    return C_FAULT_IDENTITY;
  }

  return NULL;
}
