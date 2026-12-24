#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

/* What the walk of one directory gathers. */
typedef struct CFilesWalk {
  NexusDataArena *arena;
  CFiles         *files;
  uint_large      prefix_length; /* of the walked directory and its separator */
} CFilesWalk;

static NexusError *c_files_entry_add(const NexusPath *entry_path, NexusPathType entry_type, void *user_data) {
  CFilesWalk *walk = (CFilesWalk *)user_data;
  CFile       file;

  file.path = nexus_data_arena_text_copy(walk->arena, entry_path->buffer + walk->prefix_length, entry_path->path_length - walk->prefix_length);
  file.type = entry_type;
  c_list_append(walk->arena, (void **)&walk->files->items, &walk->files->count, &walk->files->capacity, &file, NEXUS_SIZEOF(file));

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *c_files_collect(NexusDataArena *arena, const NexusPath *directory, boolean is_recursive, CFiles *out_files) {
  CFilesWalk     walk;
  NexusDataArray view;
  NexusError    *error;

  nexus_memory_bytes_clear(out_files, NEXUS_SIZEOF(*out_files));
  walk.arena         = arena;
  walk.files         = out_files;
  walk.prefix_length = (uint_large)directory->path_length + 1U;

  error = nexus_filesystem_directory_walk(directory, is_recursive, c_files_entry_add, &walk);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (out_files->count > 1U) {
    view = nexus_data_array_view_create(out_files->items, NEXUS_SIZEOF(out_files->items[0]), out_files->count);
    nexus_data_array_sort(&view, c_path_compare, NULL);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *c_files_read(NexusDataArena *arena, const NexusPath *directory, const char *relative, byte **out_bytes, uint_large *out_size) {
  NexusFileHandle *file = NULL;
  NexusPath        path;
  NexusError      *error;
  NexusError      *close_error;
  uint_large       size        = 0U;
  uint_large       read        = 0U;
  boolean          reached_eof = FALSE;

  path = *directory;
  nexus_filesystem_path_join(&path, relative);
  /* Follows no link, also one put in place since the directory was walked. */
  error = nexus_filesystem_file_open_beneath(directory, &path, &file, NULL);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_filesystem_file_size_get(file, &size);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    *out_bytes = (byte *)nexus_data_arena_allocate(arena, size + 1U);

    if (size > 0U) {
      error = nexus_filesystem_file_read(file, *out_bytes, size, &read, &reached_eof);
    }
  }

  close_error = nexus_filesystem_file_close(file);
  *out_size   = read;

  return error->code != GLOBAL_NEXUS_ERROR_SUCCESS ? error : close_error;
}
