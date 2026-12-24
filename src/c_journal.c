#include <nexus.h>
#include <proteus_plugin_api.h>

#include "../concordia.h"

/* The journal is the identifier of the package that is starting, or empty. */

NexusError *concordia_journal_read(NexusDataArena *arena, const NexusPath *journal, const char **out_identifier) {
  NexusError *error;
  byte        identifier[PROTEUS_PLUGIN_IDENTIFIER_LENGTH_MAX];
  uint_large  length = 0U;
  boolean     exists = FALSE;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && journal != NULL && out_identifier != NULL, "concordia_journal_read: NULL argument");

  *out_identifier = NULL;
  error           = nexus_filesystem_path_exists(journal, &exists, TRUE);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || !exists) {
    return error;
  }

  error = nexus_filesystem_bytes_read_into(journal, identifier, NEXUS_SIZEOF(identifier), &length);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && length > 0U) {
    *out_identifier = nexus_data_arena_text_copy(arena, (const char *)identifier, length);
  }

  return error;
}
